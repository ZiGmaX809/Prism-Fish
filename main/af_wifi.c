/**
 * @file af_wifi.c
 * @brief WiFi STA/配网热点 + mDNS + Web 投喂 API（纯 C，编译开关 CONFIG_AF_WIFI_ENABLE）。
 *
 * WiFi 凭据与配网流程（免烧录配置的核心）：
 *   1. 开机读 NVS（"af_cfg"/wifi_ssid,wifi_pass）→ 读不到退回 menuconfig 值；
 *   2. 都没有 → 自动进入【配网模式】：开热点 "ASCII-Fish-Setup"，手机连接后
 *      自动弹出配网页（通配 DNS + 302 跳转，见 af_portal.c），页面上扫描
 *      选择 SSID、输入密码 → POST /api/wifi → 保存 NVS → 关热点切 STA 连网；
 *   3. STA 连续失败 5 次（密码错/AP 掉线）→ 自动重开配网热点，无需接电脑。
 *   凭据修改入口（永久保存 NVS，重启生效、无需重烧固件）：
 *   - 串口 CLI：wifi <ssid> [password] / wifi off / wifi（查看状态）
 *   - 网页：POST /api/wifi?ssid=...&pass=...（URL 编码，%XX 自动解码）
 *
 * HTTP 接口一览（全部带 CORS 允许跨域）：
 *   GET  /            STA 模式=控制页（场景切换+投喂）；配网模式=配网页
 *   GET  /api/feed    投喂，参数可选：?x=像素&y=像素&count=1..10（POST 同）
 *   GET  /api/status  JSON 状态（鱼/鱼粮/泡泡/粒子/帧数/内存/IP/联网/场景）
 *   GET  /api/scene   查询当前场景 {"ok":true,"scene":"ocean"|"xmas"}
 *   POST /api/scene   切换场景 ?scene=ocean|xmas（经命令队列，下帧生效）
 *   GET  /api/scan    配网模式下扫描附近 WiFi（RSSI 降序，最多 15 个）
 *   POST /api/wifi    修改 WiFi 凭据（校验 → 存 NVS → 应用并连接）
 *
 * 架构约束见 af_wifi.h 顶注：HTTP 任务绝不直接碰海洋引擎，一切操作经命令
 * 队列交给主循环执行；状态经单写快照 + 临界区拷贝发布。
 */

#include "af_wifi.h"

#if CONFIG_AF_WIFI_ENABLE

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "af_portal.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "mdns.h"
#include "nvs.h"

static const char *TAG = "AF_WIFI";

/** 配网热点的名称（开放网络，连接后自动弹配网页） */
#define AF_AP_SSID "ASCII-Fish-Setup"

/** STA 连续失败多少次后重开配网热点 */
#define AF_STA_FAIL_REOPEN_SETUP 5

/* ========================================================================== */
/* 命令队列（HTTP 任务 → 主循环）                                             */
/* ========================================================================== */

#define AF_WEB_CMD_QUEUE_LEN 8 ///< 排队上限；满了说明主循环卡住，HTTP 直接回 503

static QueueHandle_t s_cmd_queue = NULL;

bool af_web_pop_cmd(af_web_cmd_t *out)
{
    if ((s_cmd_queue == NULL) || (out == NULL)) {
        return false;
    }
    return (xQueueReceive(s_cmd_queue, out, 0) == pdTRUE);
}

/* ========================================================================== */
/* 状态快照（主循环单写者 → HTTP 任务读）                                      */
/* ========================================================================== */

static portMUX_TYPE  s_stats_mux = portMUX_INITIALIZER_UNLOCKED;
static af_web_stats_t s_stats_snapshot;

void af_web_publish_stats(const af_web_stats_t *stats)
{
    portENTER_CRITICAL(&s_stats_mux);
    s_stats_snapshot = *stats;
    portEXIT_CRITICAL(&s_stats_mux);
}

static af_web_stats_t af_web_copy_stats(void)
{
    af_web_stats_t copy;
    portENTER_CRITICAL(&s_stats_mux);
    copy = s_stats_snapshot;
    portEXIT_CRITICAL(&s_stats_mux);
    return copy;
}

/* ========================================================================== */
/* 连接状态（事件任务写，串口/HTTP 任务读；32 位读写天然原子）                 */
/* ========================================================================== */

static char          s_ip_str[16]    = "";  ///< "255.255.255.255" 最长 15+1
static char          s_ssid_str[33]  = "";  ///< 当前配置的 SSID（上限 32 字节）
static volatile bool s_connected     = false;
static volatile bool s_in_setup      = false; ///< true=配网热点模式
static uint8_t       s_fail_count    = 0;     ///< STA 连续失败计数
static bool          s_web_started   = false;
static bool          s_mdns_started  = false;
static bool          s_wifi_inited   = false; ///< 协议栈已初始化（一次性）
static bool          s_radio_on      = false; ///< 射频已 esp_wifi_start()
static bool          s_have_creds    = false; ///< NVS/编译期存在可用凭据

const char *af_web_get_ip_str(void)
{
    return s_ip_str;
}

const char *af_wifi_get_ssid_str(void)
{
    return s_ssid_str;
}

bool af_wifi_is_connected(void)
{
    return s_connected;
}

bool af_wifi_in_setup(void)
{
    return s_in_setup;
}

/* ========================================================================== */
/* WiFi 凭据的 NVS 存取（免烧录配置的核心）                                    */
/* ========================================================================== */

#define AF_NVS_NS       "af_cfg"     ///< 与 main.cpp 的 orient 存储共用命名空间
#define AF_NVS_KEY_SSID "wifi_ssid"
#define AF_NVS_KEY_PASS "wifi_pass"

/** @return true 表示 NVS 里有完整凭据（且 SSID 非空） */
static bool creds_load(char *ssid, size_t ssid_cap, char *pass, size_t pass_cap)
{
    nvs_handle_t h = 0;
    if (nvs_open(AF_NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    size_t len_ssid = ssid_cap;
    size_t len_pass = pass_cap;
    const bool ok = (nvs_get_str(h, AF_NVS_KEY_SSID, ssid, &len_ssid) == ESP_OK) &&
                    (nvs_get_str(h, AF_NVS_KEY_PASS, pass, &len_pass) == ESP_OK) &&
                    (ssid[0] != '\0');
    nvs_close(h);
    return ok;
}

static esp_err_t creds_save(const char *ssid, const char *pass)
{
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(AF_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_str(h, AF_NVS_KEY_SSID, ssid);
    if (err == ESP_OK) {
        err = nvs_set_str(h, AF_NVS_KEY_PASS, pass);
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

static void creds_erase(void)
{
    nvs_handle_t h = 0;
    if (nvs_open(AF_NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    /* 单个 key 不存在不算错误，忽略返回值 */
    (void)nvs_erase_key(h, AF_NVS_KEY_SSID);
    (void)nvs_erase_key(h, AF_NVS_KEY_PASS);
    (void)nvs_commit(h);
    nvs_close(h);
}

/* ========================================================================== */
/* mDNS 与 IP（拿到 IP 后启动）                                               */
/* ========================================================================== */

static void start_mdns_once(void)
{
    if (s_mdns_started) {
        return;
    }
    /* mDNS 让局域网设备可以直接访问 http://ascii-fish.local，
       用户自建网页就不用关心 DHCP 分配的 IP 会不会变 */
    if (mdns_init() != ESP_OK) {
        ESP_LOGW(TAG, "mDNS init failed");
        return;
    }
    (void)mdns_hostname_set("ascii-fish");
    (void)mdns_instance_name_set("ASCII Fish Aquarium");
    (void)mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
    s_mdns_started = true;
    ESP_LOGI(TAG, "mDNS ready: http://ascii-fish.local");
}

/* ========================================================================== */
/* HTTP 工具函数                                                              */
/* ========================================================================== */

/** 所有响应统一带上 CORS 头：用户自己的网页（任意来源）都能直接 fetch */
static void set_cors(httpd_req_t *req)
{
    (void)httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
}

static esp_err_t send_json(httpd_req_t *req, const char *status_line, const char *json)
{
    (void)httpd_resp_set_type(req, "application/json");
    if (status_line != NULL) {
        (void)httpd_resp_set_status(req, status_line);
    }
    set_cors(req);
    return httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
}

/** 从 URL 查询串里读一个整型参数；缺省/解析失败返回 *out_default */
static int32_t query_int(httpd_req_t *req, const char *key,
                         int32_t def_val, int32_t lo, int32_t hi)
{
    char qbuf[96];
    if (httpd_req_get_url_query_str(req, qbuf, sizeof(qbuf)) != ESP_OK) {
        return def_val;
    }
    char val[16] = "";
    if (httpd_query_key_value(qbuf, key, val, sizeof(val)) != ESP_OK) {
        return def_val;
    }
    /* atoi 对非数字串返回 0，正好落入夹取范围，无需额外容错 */
    const int32_t v = (int32_t)atoi(val);
    return (v < lo) ? lo : (v > hi) ? hi : v;
}

/** 原地 %XX 百分号解码（自建网页用 encodeURIComponent 时空格会变成 %20） */
static void url_decode_inplace(char *s)
{
    char *w = s;
    for (char *r = s; *r != '\0'; ++r) {
        if ((r[0] == '%') && (isxdigit((unsigned char)r[1])) &&
            (isxdigit((unsigned char)r[2]))) {
            const char hex[3] = { r[1], r[2], '\0' };
            *w++ = (char)strtol(hex, NULL, 16);
            r += 2;
        } else {
            *w++ = *r;
        }
    }
    *w = '\0';
}

/** JSON 字符串转义：双引号/反斜杠/控制字符（SSID 可能含任意字符） */
static void json_escape_into(char *dst, size_t cap, const char *src)
{
    size_t o = 0;
    for (size_t i = 0; src[i] != '\0'; ++i) {
        const unsigned char c = (unsigned char)src[i];
        char tmp[8];
        size_t n = 0;
        if ((c == '"') || (c == '\\')) {
            tmp[n++] = '\\';
            tmp[n++] = (char)c;
        } else if (c < 0x20U) {
            n = (size_t)snprintf(tmp, sizeof(tmp), "\\u%04X", (unsigned)c);
        } else {
            tmp[n++] = (char)c;
        }
        if ((o + n) >= cap) {
            break; ///< 目标缓冲耗尽则截断
        }
        memcpy(dst + o, tmp, n);
        o += n;
    }
    dst[o] = '\0';
}

/* ========================================================================== */
/* HTTP 处理函数                                                              */
/* ========================================================================== */

static esp_err_t api_feed_handler(httpd_req_t *req)
{
    /* 参数语义与串口 CLI 完全一致：x 缺省 -1（随机），y 缺省 18（水面附近） */
    const int32_t x = query_int(req, "x", -1, -1, 239);
    const int32_t y = query_int(req, "y", 18, 0, 239);
    const int32_t n = query_int(req, "count", 3, 1, 10);

    af_web_cmd_t cmd = {
        .type  = AF_WEB_CMD_FEED,
        .x     = (int16_t)x,
        .y     = (int16_t)y,
        .count = (uint8_t)n,
    };
    if (xQueueSend(s_cmd_queue, &cmd, 0) != pdTRUE) {
        return send_json(req, "503 Service Unavailable",
                         "{\"ok\":false,\"error\":\"busy\"}");
    }

    char buf[96];
    (void)snprintf(buf, sizeof(buf),
                   "{\"ok\":true,\"x\":%" PRId32 ",\"y\":%" PRId32 ",\"count\":%" PRId32 "}",
                   x, y, n);
    return send_json(req, NULL, buf);
}

static esp_err_t api_status_handler(httpd_req_t *req)
{
    const af_web_stats_t st = af_web_copy_stats();
    char buf[256];
    (void)snprintf(buf, sizeof(buf),
                   "{\"ok\":true,\"ip\":\"%s\",\"connected\":%s"
                   ",\"fish\":%" PRIu32 ",\"food\":%" PRIu32
                   ",\"bubbles\":%" PRIu32 ",\"particles\":%" PRIu32
                   ",\"tick\":%" PRIu32 ",\"frames\":%" PRIu32
                   ",\"heap\":%" PRIu32 ",\"scene\":\"%s\"}",
                   s_ip_str, s_connected ? "true" : "false",
                   st.fish, st.food, st.bubbles, st.particles,
                   st.tick, st.frames, st.heap_free,
                   (st.scene == 1U) ? "xmas" : "ocean");
    return send_json(req, NULL, buf);
}

/** GET/POST /api/scene —— 查询/切换显示场景（ocean=鱼缸，xmas=圣诞树） */
static esp_err_t api_scene_handler(httpd_req_t *req)
{
    if (req->method == HTTP_GET) {
        const af_web_stats_t st = af_web_copy_stats();
        char buf[48];
        (void)snprintf(buf, sizeof(buf), "{\"ok\":true,\"scene\":\"%s\"}",
                       (st.scene == 1U) ? "xmas" : "ocean");
        return send_json(req, NULL, buf);
    }

    /* POST：?scene=ocean|xmas（也接受 0/1）；塞命令队列，主循环下一帧执行 */
    char qbuf[96];
    char val[16] = "";
    if ((httpd_req_get_url_query_str(req, qbuf, sizeof(qbuf)) != ESP_OK) ||
        (httpd_query_key_value(qbuf, "scene", val, sizeof(val)) != ESP_OK)) {
        return send_json(req, "400 Bad Request",
                         "{\"ok\":false,\"error\":\"scene=ocean|xmas required\"}");
    }
    uint8_t scene;
    if ((strcmp(val, "ocean") == 0) || (strcmp(val, "0") == 0)) {
        scene = 0U;
    } else if ((strcmp(val, "xmas") == 0) || (strcmp(val, "1") == 0)) {
        scene = 1U;
    } else {
        return send_json(req, "400 Bad Request",
                         "{\"ok\":false,\"error\":\"unknown scene\"}");
    }
    af_web_cmd_t cmd = {
        .type  = AF_WEB_CMD_SCENE,
        .x     = 0,
        .y     = 0,
        .count = 0,
        .scene = scene,
    };
    if (xQueueSend(s_cmd_queue, &cmd, 0) != pdTRUE) {
        return send_json(req, "503 Service Unavailable",
                         "{\"ok\":false,\"error\":\"busy\"}");
    }
    return send_json(req, NULL,
                     "{\"ok\":true,\"note\":\"scene switch queued, saves to NVS\"}");
}

/** GET /api/scan —— 配网模式下扫描附近 WiFi（RSSI 降序，最多 15 个） */
static char s_scan_json[4096];

static esp_err_t api_scan_handler(httpd_req_t *req)
{
    if (!s_in_setup) {
        return send_json(req, "403 Forbidden",
                         "{\"ok\":false,\"error\":\"scan only available in setup mode\"}");
    }
    wifi_scan_config_t scan_cfg = { 0 };
    const esp_err_t err = esp_wifi_scan_start(&scan_cfg, true); ///< 阻塞约 1.5~2s
    if (err != ESP_OK) {
        return send_json(req, "503 Service Unavailable",
                         "{\"ok\":false,\"error\":\"scan busy, retry\"}");
    }
    uint16_t num = 0;
    (void)esp_wifi_scan_get_ap_num(&num);
    wifi_ap_record_t recs[15];
    num = (num > 15U) ? 15U : num;
    if (esp_wifi_scan_get_ap_records(&num, recs) != ESP_OK) {
        num = 0;
    }

    size_t o = (size_t)snprintf(s_scan_json, sizeof(s_scan_json),
                                "{\"ok\":true,\"list\":[");
    for (uint16_t i = 0; (i < num) && ((o + 96U) < sizeof(s_scan_json)); ++i) {
        char ssid_esc[32 * 6 + 2];
        recs[i].ssid[32] = '\0'; ///< 驱动不保证 NUL 结尾，手动兜底
        json_escape_into(ssid_esc, sizeof(ssid_esc), (const char *)recs[i].ssid);
        o += (size_t)snprintf(s_scan_json + o, sizeof(s_scan_json) - o,
                              "%s{\"ssid\":\"%s\",\"rssi\":%d,\"open\":%s}",
                              (i == 0) ? "" : ",", ssid_esc,
                              (int)recs[i].rssi,
                              (recs[i].authmode == WIFI_AUTH_OPEN) ? "true" : "false");
    }
    (void)snprintf(s_scan_json + o, sizeof(s_scan_json) - o, "]}");
    return send_json(req, NULL, s_scan_json);
}

/** POST /api/wifi —— 修改 WiFi 凭据（串口 wifi 命令的网页等价入口） */
static esp_err_t api_wifi_handler(httpd_req_t *req)
{
    char qbuf[512];
    if (httpd_req_get_url_query_str(req, qbuf, sizeof(qbuf)) != ESP_OK) {
        return send_json(req, "400 Bad Request",
                         "{\"ok\":false,\"error\":\"missing query parameters\"}");
    }
    char ssid[40]  = "";
    char pass[130] = "";
    if (httpd_query_key_value(qbuf, "ssid", ssid, sizeof(ssid)) != ESP_OK) {
        return send_json(req, "400 Bad Request",
                         "{\"ok\":false,\"error\":\"ssid required\"}");
    }
    url_decode_inplace(ssid);
    if (httpd_query_key_value(qbuf, "pass", pass, sizeof(pass)) == ESP_OK) {
        url_decode_inplace(pass);
    }

    const esp_err_t err = af_wifi_set_credentials(ssid, pass);
    if (err != ESP_OK) {
        return send_json(req, "400 Bad Request",
                         "{\"ok\":false,\"error\":\"invalid credentials:"
                         " ssid 1..32 chars; password empty or 8..64 chars\"}");
    }
    return send_json(req, NULL,
                     "{\"ok\":true,\"note\":\"saved to NVS, connecting in a few seconds\"}");
}

/** CORS 预检（OPTIONS）应答：告诉浏览器允许 GET/POST 与 Content-Type 头 */
static esp_err_t api_options_handler(httpd_req_t *req)
{
    (void)httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    (void)httpd_resp_set_hdr(req, "Access-Control-Allow-Methods", "GET, POST, OPTIONS");
    (void)httpd_resp_set_hdr(req, "Access-Control-Allow-Headers", "Content-Type");
    (void)httpd_resp_set_hdr(req, "Access-Control-Max-Age", "600");
    return httpd_resp_send(req, NULL, 0);
}

/* STA 模式的控制页（配网模式下 "/" 由 af_portal 的配网页替代）：
   两大场景卡片（鱼缸/圣诞树）+ 投喂按钮 + 状态轮询。
   JS 一律用单引号避免和 C 字符串转义打架；中文直接内嵌（页面带 utf-8 声明）。 */
static const char kCtrlHtml[] =
    "<!doctype html><html lang=\"zh\"><head><meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
    "<title>ASCII Fish 控制台</title></head>"
    "<body style=\"margin:0 auto;max-width:430px;padding:22px;background:#000;"
    "color:#7df9ff;font-family:monospace\">"
    "<h2 style=\"margin:0 0 14px\">&#128031; ASCII Fish 控制台</h2>"
    "<p style=\"margin:4px 0 10px\">选择屏幕上显示的场景：</p>"
    "<div>"
    "<button id=\"b_ocean\" onclick=\"setScene('ocean')\" "
    "style=\"width:48%;padding:14px 0;font-size:1.05em;border-radius:12px;"
    "border:1px solid #369;background:#112;color:#7df9ff\">&#128031; 鱼缸</button>"
    "<button id=\"b_xmas\" onclick=\"setScene('xmas')\" "
    "style=\"width:48%;margin-left:2%;padding:14px 0;font-size:1.05em;"
    "border-radius:12px;border:1px solid #369;background:#112;color:#7df9ff\">"
    "&#127876; 圣诞树</button>"
    "</div>"
    "<button id=\"b_feed\" onclick=\"feed()\" "
    "style=\"width:100%;margin-top:14px;padding:16px 0;font-size:1.4em;border:0;"
    "border-radius:12px;background:#7df9ff;color:#000\">投 喂</button>"
    "<p id=\"st\" style=\"margin-top:14px\">&#8230;</p>"
    "<script>"
    "var T=document.getElementById('st');"
    "function paint(j){"
    "document.getElementById('b_ocean').style.background="
    "(j.scene=='ocean')?'#7df9ff':'#112';"
    "document.getElementById('b_ocean').style.color="
    "(j.scene=='ocean')?'#000':'#7df9ff';"
    "document.getElementById('b_xmas').style.background="
    "(j.scene=='xmas')?'#7df9ff':'#112';"
    "document.getElementById('b_xmas').style.color="
    "(j.scene=='xmas')?'#000':'#7df9ff';"
    "document.getElementById('b_feed').style.display="
    "(j.scene=='ocean')?'block':'none';"
    "T.textContent='场景 '+j.scene+' \\u00b7 鱼 '+j.fish+' \\u00b7 鱼粮 '+j.food"
    "+' \\u00b7 内存 '+j.heap+' B'}"
    "function refresh(){fetch('/api/status').then(function(r){return r.json()})"
    ".then(paint).catch(function(){})}"
    "function setScene(s){"
    "document.getElementById('b_'+s).style.opacity='0.6';"
    "fetch('/api/scene?scene='+s,{method:'POST'})"
    ".then(function(r){return r.json()}).then(function(j){"
    "document.getElementById('b_'+s).style.opacity='1';"
    "if(!j.ok){T.textContent='切换失败: '+j.error}else{refresh()}})"
    ".catch(function(){T.textContent='请求失败';"
    "document.getElementById('b_'+s).style.opacity='1'})}"
    "function feed(){fetch('/api/feed').then(refresh).catch(function(){})}"
    "refresh();setInterval(refresh,3000);"
    "</script></body></html>";

static esp_err_t index_handler(httpd_req_t *req)
{
    (void)httpd_resp_set_type(req, "text/html");
    const char *page = s_in_setup ? af_portal_setup_page() : kCtrlHtml;
    return httpd_resp_send(req, page, HTTPD_RESP_USE_STRLEN);
}

/** 配网模式下把一切未知请求 302 到配网页 → 手机系统检测到后自动弹窗 */
static esp_err_t captive_404_handler(httpd_req_t *req, httpd_err_code_t err)
{
    (void)err;
    if (!s_in_setup) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
    }
    (void)httpd_resp_set_status(req, "302 Found");
    (void)httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    return httpd_resp_send(req, NULL, 0);
}

static void start_web_server_once(void)
{
    if (s_web_started) {
        return;
    }
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size       = 6144; ///< 默认 4096 偏紧，加大留余量
    cfg.max_uri_handlers = 16;   ///< 本模块共 12 个注册项，放宽防溢出
    cfg.lru_purge_enable = true; ///< 连接数耗尽时自动淘汰最久未用会话

    httpd_handle_t server = NULL;
    if (httpd_start(&server, &cfg) != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start failed");
        return;
    }

    /* 同一 URI 可按方法分别注册；GET 便于浏览器地址栏/手机直接测试 */
    static const httpd_uri_t uris[] = {
        { .uri = "/",           .method = HTTP_GET,     .handler = index_handler },
        { .uri = "/api/feed",   .method = HTTP_GET,     .handler = api_feed_handler },
        { .uri = "/api/feed",   .method = HTTP_POST,    .handler = api_feed_handler },
        { .uri = "/api/feed",   .method = HTTP_OPTIONS, .handler = api_options_handler },
        { .uri = "/api/status", .method = HTTP_GET,     .handler = api_status_handler },
        { .uri = "/api/status", .method = HTTP_OPTIONS, .handler = api_options_handler },
        { .uri = "/api/scene",  .method = HTTP_GET,     .handler = api_scene_handler },
        { .uri = "/api/scene",  .method = HTTP_POST,    .handler = api_scene_handler },
        { .uri = "/api/scene",  .method = HTTP_OPTIONS, .handler = api_options_handler },
        { .uri = "/api/wifi",   .method = HTTP_POST,    .handler = api_wifi_handler },
        { .uri = "/api/wifi",   .method = HTTP_OPTIONS, .handler = api_options_handler },
        { .uri = "/api/scan",   .method = HTTP_GET,     .handler = api_scan_handler },
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); ++i) {
        if (httpd_register_uri_handler(server, &uris[i]) != ESP_OK) {
            ESP_LOGE(TAG, "register %s (%d) failed", uris[i].uri, uris[i].method);
        }
    }
    (void)httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, captive_404_handler);
    s_web_started = true;
    ESP_LOGI(TAG, "Web API ready: /api/feed /api/status /api/scene /api/wifi /api/scan");
}

/* ========================================================================== */
/* 配网模式进出（热点 "ASCII-Fish-Setup" + 自动弹窗门户）                      */
/* ========================================================================== */

static esp_timer_handle_t s_reconnect_timer = NULL;

static void enter_setup_mode(const char *reason)
{
    if (s_in_setup) {
        return;
    }
    s_in_setup   = true;
    s_fail_count = 0;
    ESP_LOGW(TAG, "entering setup mode (%s): connect phone to WiFi \"%s\", "
                  "portal at http://192.168.4.1", reason, AF_AP_SSID);

    wifi_config_t ap_cfg = { 0 };
    strlcpy((char *)ap_cfg.ap.ssid, AF_AP_SSID, sizeof(ap_cfg.ap.ssid));
    ap_cfg.ap.ssid_len      = strlen(AF_AP_SSID);
    ap_cfg.ap.channel       = 1;
    ap_cfg.ap.max_connection = 4;
    ap_cfg.ap.authmode      = WIFI_AUTH_OPEN; ///< 开放热点：手机连接无需密码
    (void)esp_wifi_set_config(WIFI_IF_AP, &ap_cfg);

    const esp_err_t err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "set APSTA failed: %s", esp_err_to_name(err));
        return;
    }
    if (!s_radio_on) {
        if (esp_wifi_start() != ESP_OK) {
            ESP_LOGE(TAG, "esp_wifi_start failed in setup mode");
            return;
        }
        s_radio_on = true;
    }
    af_portal_start_dns();       ///< 通配 DNS：手机连上热点后自动弹配网页
    start_web_server_once();
}

/** 配网成功：关热点切 STA，立即用新凭据连接 */
static esp_err_t exit_setup_and_connect(const char *ssid, const char *pass)
{
    s_in_setup   = false;
    s_fail_count = 0;
    af_portal_stop_dns();

    wifi_config_t sta_cfg = { 0 };
    strlcpy((char *)sta_cfg.sta.ssid, ssid, sizeof(sta_cfg.sta.ssid));
    strlcpy((char *)sta_cfg.sta.password, pass, sizeof(sta_cfg.sta.password));
    sta_cfg.sta.threshold.authmode = (pass[0] != '\0') ? WIFI_AUTH_WPA2_PSK
                                                       : WIFI_AUTH_OPEN;
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_wifi_set_mode(WIFI_MODE_STA); ///< 关闭热点与 AP DHCP，手机自动断开
    if (err != ESP_OK) {
        return err;
    }
    ESP_LOGI(TAG, "left setup mode, connecting to \"%s\" ...", ssid);
    err = esp_wifi_connect(); ///< STA_START 事件也会触发连接，这里是双保险
    if (err != ESP_OK) {
        (void)esp_timer_start_once(s_reconnect_timer, 5ULL * 1000ULL * 1000ULL);
    }
    return ESP_OK;
}

/* ========================================================================== */
/* WiFi 事件与生命周期                                                        */
/* ========================================================================== */

/** 断线后由一次性定时器触发重连；延迟重连避免 AP 掉线时狂转 */
static void reconnect_cb(void *arg)
{
    (void)arg;
    if (!s_have_creds || s_in_setup) {
        return; ///< 凭据已清除或已进入配网模式时，挂起的重连请求作废
    }
    ESP_LOGI(TAG, "reconnecting...");
    (void)esp_wifi_connect();
}

static void wifi_ip_event_handler(void *arg, esp_event_base_t base,
                                  int32_t id, void *data)
{
    (void)arg;
    if ((base == WIFI_EVENT) && (id == WIFI_EVENT_STA_START)) {
        (void)esp_wifi_connect();
        return;
    }
    if ((base == WIFI_EVENT) && (id == WIFI_EVENT_STA_DISCONNECTED)) {
        s_connected = false;
        s_ip_str[0] = '\0';
        if (s_in_setup || !s_have_creds) {
            return; ///< 配网模式/无凭据时 STA 本就不该连接，忽略
        }
        ++s_fail_count;
        if (s_fail_count >= AF_STA_FAIL_REOPEN_SETUP) {
            /* 密码错或路由器没了：重开配网热点，让用户网页重新配，不必接电脑 */
            enter_setup_mode("5 failed attempts");
            return;
        }
        ESP_LOGI(TAG, "disconnected (%u/%u, wrong password or AP down?), retry in 5s",
                 (unsigned)s_fail_count, (unsigned)AF_STA_FAIL_REOPEN_SETUP);
        (void)esp_timer_start_once(s_reconnect_timer, 5ULL * 1000ULL * 1000ULL);
        return;
    }
    if ((base == IP_EVENT) && (id == IP_EVENT_STA_GOT_IP)) {
        const ip_event_got_ip_t *evt = (const ip_event_got_ip_t *)data;
        (void)snprintf(s_ip_str, sizeof(s_ip_str), IPSTR, IP2STR(&evt->ip_info.ip));
        s_connected   = true;
        s_fail_count  = 0;
        wifi_config_t cur = { 0 };
        if (esp_wifi_get_config(WIFI_IF_STA, &cur) == ESP_OK) {
            (void)strlcpy(s_ssid_str, (const char *)cur.sta.ssid, sizeof(s_ssid_str));
        }
        ESP_LOGI(TAG, "connected to \"%s\", IP=%s", s_ssid_str, s_ip_str);
        start_web_server_once();
        start_mdns_once();
    }
}

/** 把凭据应用到 WiFi 驱动；射频未开则启动并自动连接，已开则断开重连 */
static esp_err_t radio_apply_and_start(const char *ssid, const char *pass)
{
    wifi_config_t sta_cfg = { 0 };
    /* 调用方已校验长度：SSID ≤32、密码 ≤64（strlcpy 再兜底截断保护） */
    strlcpy((char *)sta_cfg.sta.ssid, ssid, sizeof(sta_cfg.sta.ssid));
    strlcpy((char *)sta_cfg.sta.password, pass, sizeof(sta_cfg.sta.password));
    /* 有密码按 WPA2 走；留空则按开放网络（家用路由器基本都是前者） */
    sta_cfg.sta.threshold.authmode = (pass[0] != '\0') ? WIFI_AUTH_WPA2_PSK
                                                       : WIFI_AUTH_OPEN;

    if (!s_radio_on) {
        esp_err_t err = esp_wifi_set_mode(WIFI_MODE_STA);
        if (err != ESP_OK) {
            return err;
        }
        err = esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "wifi config invalid: %s", esp_err_to_name(err));
            return err;
        }
        err = esp_wifi_start(); ///< STA_START 事件里发起首次连接
        if (err != ESP_OK) {
            return err;
        }
        s_radio_on = true;
        ESP_LOGI(TAG, "WiFi radio on, connecting to \"%s\" ...", ssid);
    } else {
        /* 已在运行：更新配置后主动断开，断线定时器 5 秒后用新配置重连 */
        esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
        if (err != ESP_OK) {
            return err;
        }
        (void)esp_wifi_disconnect();
        ESP_LOGI(TAG, "credentials updated, reconnecting to \"%s\" in ~5s ...", ssid);
    }
    return ESP_OK;
}

esp_err_t af_wifi_start(void)
{
    if (s_wifi_inited) {
        return ESP_OK; ///< 串口 wifi 命令冷启动路径会重复进入，幂等处理
    }
    s_wifi_inited = true;

    /* 命令队列必须先于 HTTP 服务存在：HTTP 处理函数要往里塞指令 */
    s_cmd_queue = xQueueCreate(AF_WEB_CMD_QUEUE_LEN, sizeof(af_web_cmd_t));
    if (s_cmd_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }

    const esp_timer_create_args_t timer_args = {
        .callback        = &reconnect_cb,
        .arg             = NULL,
        .dispatch_method = ESP_TIMER_TASK,
        .name            = "af_wifi_reconn",
    };
    esp_err_t err = esp_timer_create(&timer_args, &s_reconnect_timer);
    if (err != ESP_OK) {
        return err;
    }

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    (void)esp_netif_create_default_wifi_sta(); ///< STA 网卡，句柄无需保存
    (void)esp_netif_create_default_wifi_ap();  ///< 配网热点网卡（默认 192.168.4.1）

    wifi_init_config_t wifi_cfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&wifi_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_init failed: %s", esp_err_to_name(err));
        return err;
    }

    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                               &wifi_ip_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                               &wifi_ip_event_handler, NULL));

    /* 凭据优先级：NVS（串口/网页写入） > menuconfig 编译期值 */
    char ssid[33];
    char pass[65];
    if (creds_load(ssid, sizeof(ssid), pass, sizeof(pass))) {
        s_have_creds = true;
        (void)strlcpy(s_ssid_str, ssid, sizeof(s_ssid_str));
        return radio_apply_and_start(ssid, pass);
    }
    if (strlen(CONFIG_AF_WIFI_SSID) > 0U) {
        s_have_creds = true;
        (void)strlcpy(s_ssid_str, CONFIG_AF_WIFI_SSID, sizeof(s_ssid_str));
        return radio_apply_and_start(CONFIG_AF_WIFI_SSID, CONFIG_AF_WIFI_PASSWORD);
    }

    /* 无凭据：自动开配网热点，等用户网页配置或串口 wifi 命令 */
    enter_setup_mode("no credentials yet");
    return ESP_OK;
}

esp_err_t af_wifi_set_credentials(const char *ssid, const char *pass)
{
    if ((ssid == NULL) || (pass == NULL)) {
        return ESP_ERR_INVALID_ARG;
    }
    const size_t ssid_len = strlen(ssid);
    const size_t pass_len = strlen(pass);
    if ((ssid_len == 0U) || (ssid_len > 32U)) {
        return ESP_ERR_INVALID_SIZE;
    }
    /* WPA2 要求 8..64 字符；空密码按开放网络处理 */
    if ((pass_len != 0U) && ((pass_len < 8U) || (pass_len > 64U))) {
        return ESP_ERR_INVALID_SIZE;
    }

    /* 先落 NVS：即使本次启动失败，重启后凭据也已生效 */
    esp_err_t err = creds_save(ssid, pass);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS save failed: %s", esp_err_to_name(err));
        return err;
    }
    s_have_creds = true;
    (void)strlcpy(s_ssid_str, ssid, sizeof(s_ssid_str));

    if (!s_wifi_inited) {
        return af_wifi_start(); ///< 冷启动：内部读回刚保存的凭据并连接
    }
    if (s_in_setup) {
        return exit_setup_and_connect(ssid, pass); ///< 从配网页提交：关热点连 WiFi
    }
    return radio_apply_and_start(ssid, pass);
}

esp_err_t af_wifi_clear_credentials(void)
{
    s_have_creds = false;
    creds_erase();
    if (s_radio_on && !s_in_setup) {
        (void)esp_timer_stop(s_reconnect_timer); ///< 别让挂起的重连定时器再连
        (void)esp_wifi_disconnect();
        (void)esp_wifi_stop(); ///< 关射频；下次设置凭据时会重新 start
        s_radio_on = false;
    }
    s_ssid_str[0] = '\0';
    s_ip_str[0]   = '\0';
    s_connected   = false;
    ESP_LOGI(TAG, "WiFi credentials cleared%s", s_in_setup ? " (setup portal keeps running)"
                                                           : ", radio off");
    return ESP_OK;
}

#else /* CONFIG_AF_WIFI_ENABLE == 0：整个模块编译为空 */

/* ISO C 不允许空翻译单元，留一个占位类型 */
typedef int af_wifi_disabled_placeholder_t;

#endif /* CONFIG_AF_WIFI_ENABLE */
