/**
 * @file af_portal.c
 * @brief 配网热点的通配 DNS 应答器与内置配网页面。
 *
 * DNS 应答器（原理见 af_portal.h 顶注）：
 *   - 监听 UDP 53，对任何查询回一条 A 记录 192.168.4.1（AP 网关地址）
 *   - 只实现最小解析：跳过 QNAME 后原样回显问题段 + 固定答案，畸形报文直接丢弃
 *   - 接收带 500ms 超时，stop 后任务 0.5s 内自删，不占资源
 */

#include "af_portal.h"

#include <stdint.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "unistd.h"

static const char *TAG = "AF_PORTAL";

static volatile bool s_dns_run   = false;
static TaskHandle_t  s_dns_task  = NULL;
static char          s_dns_rx[512];
static char          s_dns_tx[560];

/* ========================================================================== */
/* 通配 DNS 应答器                                                            */
/* ========================================================================== */

static void dns_server_task(void *arg)
{
    (void)arg;
    const int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) {
        ESP_LOGE(TAG, "dns socket failed");
        s_dns_task = NULL;
        vTaskDelete(NULL);
        return;
    }

    struct sockaddr_in local = { 0 };
    local.sin_family      = AF_INET;
    local.sin_port        = htons(53);
    local.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr *)&local, sizeof(local)) < 0) {
        ESP_LOGE(TAG, "dns bind :53 failed");
        (void)close(fd);
        s_dns_task = NULL;
        vTaskDelete(NULL);
        return;
    }

    /* 接收超时 500ms：让循环有机会看到停止标志并退出 */
    struct timeval tv = { .tv_sec = 0, .tv_usec = 500 * 1000 };
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ESP_LOGI(TAG, "wildcard DNS responder on :53");

    while (s_dns_run) {
        struct sockaddr_in from = { 0 };
        socklen_t fromlen = sizeof(from);
        const int n = recvfrom(fd, s_dns_rx, sizeof(s_dns_rx), 0,
                               (struct sockaddr *)&from, &fromlen);
        if (n < 12) {
            continue; ///< 超时或不足 DNS 头（ID/标志/计数共 12 字节）
        }

        /* 定位问题段末尾：QNAME 是"长度前缀标签"序列，以 0 字节结束，
           其后跟 QTYPE(2) + QCLASS(2) */
        int qend = 12;
        while ((qend < n) && (s_dns_rx[qend] != 0)) {
            qend += (int)(unsigned char)s_dns_rx[qend] + 1;
        }
        if (qend + 5 > n) {
            continue; ///< 畸形报文
        }
        qend += 5;

        /* 构造应答：头(12B，回显 ID 与问题数，ANCOUNT=1)
           + 原样回显问题段 + 一条指针型 A 记录 */
        memcpy(s_dns_tx, s_dns_rx, 12);
        s_dns_tx[2] = 0x84; ///< QR=1（应答）AA=1（权威）
        s_dns_tx[3] = 0x00; ///< RCODE=0 无错误
        s_dns_tx[4] = s_dns_rx[4]; ///< QDCOUNT 回显
        s_dns_tx[5] = s_dns_rx[5];
        s_dns_tx[6] = 0; s_dns_tx[7] = 1;  ///< ANCOUNT=1
        s_dns_tx[8] = 0; s_dns_tx[9] = 0; s_dns_tx[10] = 0; s_dns_tx[11] = 0;
        size_t out = 12;
        memcpy(s_dns_tx + out, s_dns_rx + 12, (size_t)(qend - 12));
        out += (size_t)(qend - 12);

        /* 答案：0xC00C 指向偏移 12 的 QNAME + TYPE=A + CLASS=IN
           + TTL=60s + RDLENGTH=4 + 192.168.4.1（AP 网关默认地址） */
        static const uint8_t answer[16] = {
            0xC0, 0x0C, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00,
            0x00, 0x3C, 0x00, 0x04, 192, 168, 4, 1
        };
        memcpy(s_dns_tx + out, answer, sizeof(answer));
        out += sizeof(answer);

        (void)sendto(fd, s_dns_tx, out, 0, (struct sockaddr *)&from, fromlen);
    }

    (void)close(fd);
    s_dns_task = NULL;
    ESP_LOGI(TAG, "wildcard DNS responder stopped");
    vTaskDelete(NULL);
}

void af_portal_start_dns(void)
{
    if (s_dns_task != NULL) {
        return; ///< 已在运行（幂等）
    }
    s_dns_run = true;
    if (xTaskCreate(dns_server_task, "af_dns", 3584, NULL, 2, &s_dns_task) != pdPASS) {
        s_dns_run = false;
        s_dns_task = NULL;
        ESP_LOGE(TAG, "dns task create failed");
    }
}

void af_portal_stop_dns(void)
{
    s_dns_run = false; ///< 任务在下一个接收超时（≤0.5s）后自行退出
}

/* ========================================================================== */
/* 内置配网页面                                                               */
/* ========================================================================== */

static const char kSetupHtml[] =
    "<!doctype html><html lang=\"zh\"><head><meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
    "<title>Prism Fish 配网</title></head>"
    "<body style=\"margin:0 auto;max-width:430px;padding:22px;background:#000;"
    "color:#7df9ff;font-family:monospace\">"
    "<h2>&gt;&lt;(((o&gt; 配网</h2>"
    "<p>① 扫描并点选你的 WiFi（也可手动输入名称）<br>"
    "② 输入密码<br>③ 保存后设备自动关闭热点并连接</p>"
    "<button onclick=\"scan()\" style=\"padding:8px 14px;background:#123;"
    "color:#7df9ff;border:1px solid #369;border-radius:8px\">扫描附近 WiFi</button>"
    "<div id=\"list\" style=\"margin:8px 0\"></div>"
    "<p>WiFi 名称<br><input id=\"ssid\" autocomplete=\"off\" "
    "style=\"width:100%;box-sizing:border-box;padding:8px;background:#012;"
    "color:#fff;border:1px solid #369;border-radius:8px\"></p>"
    "<p>密码<br><input id=\"pass\" type=\"password\" "
    "style=\"width:100%;box-sizing:border-box;padding:8px;background:#012;"
    "color:#fff;border:1px solid #369;border-radius:8px\"></p>"
    "<button onclick=\"save()\" style=\"font-size:1.2em;padding:10px 18px;"
    "background:#7df9ff;color:#000;border:0;border-radius:10px\">保存并连接</button>"
    "<p id=\"st\">&#8230;</p>"
    "<script>"
    "var L=document.getElementById('list'),S=document.getElementById('ssid'),"
    "P=document.getElementById('pass'),T=document.getElementById('st');"
    "function scan(){T.textContent='扫描中(约2秒)...';"
    "fetch('/api/scan').then(function(r){return r.json()}).then(function(j){"
    "T.textContent='';L.innerHTML='';"
    "j.list.forEach(function(a){var b=document.createElement('button');"
    "b.textContent=a.ssid+' ('+a.rssi+'dBm'+(a.open?',开放':'')+')';"
    "b.onclick=function(){S.value=a.ssid;P.focus()};"
    "b.style.cssText='display:block;width:100%;margin:4px 0;padding:8px;"
    "text-align:left;background:#112;color:#7df9ff;border:1px solid #369;"
    "border-radius:8px';L.appendChild(b)})})"
    ".catch(function(){T.textContent='扫描失败，请重试'})}"
    "function save(){if(!S.value){T.textContent='请先选择或输入 WiFi 名称';return}"
    "T.textContent='保存中...';"
    "fetch('/api/wifi?ssid='+encodeURIComponent(S.value)"
    "+'&pass='+encodeURIComponent(P.value),{method:'POST'})"
    ".then(function(r){return r.json()}).then(function(j){"
    "if(!j.ok){T.textContent=j.error;return}"
    "T.textContent='已保存，正在连接 WiFi，热点即将关闭...';"
    "var n=0,iv=setInterval(function(){"
    "fetch('/api/status').then(function(r){return r.json()}).then(function(s){"
    "if(s.connected){clearInterval(iv);"
    "T.textContent='已连接! IP='+s.ip+'；之后用 http://prism-fish.local 投喂'}"
    "else if(++n>20){clearInterval(iv);"
    "T.textContent='连接超时，请检查密码/信号后重试'}}).catch(function(){})"
    "},2000)})"
    ".catch(function(){T.textContent='请求失败'})}"
    "</script></body></html>";

const char *af_portal_setup_page(void)
{
    return kSetupHtml;
}
