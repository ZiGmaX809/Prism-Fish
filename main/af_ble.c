/**
 * @file af_ble.c
 * @brief ESP32-S3 / ESP32-C3 通用 BLE（NimBLE）控制服务：GATT 表、连接事件、状态 Notify。
 *        手机写入的指令由 af_ble_cmd.c 解析后放进命令队列，这里负责建队与取出。
 *
 * GATT Service UUID（标准 128-bit 字符串，小程序侧一致）：
 *   Service : 41460001-6669-7368-626c-653030303031
 *   CMD     : 41460002-6669-7368-626c-653030303031 (Write / Write Without Resp)
 *   STATE   : 41460003-6669-7368-626c-653030303031 (Read / Notify)
 *
 * 指令格式（UTF-8 JSON 或简短纯文本，完整列表见 af_ble_cmd.c）：
 *   {"cmd":"scene","scene":"ocean"} | {"cmd":"feed","n":3} | {"cmd":"add_fish"}
 *   {"cmd":"kelp","growth":0|1} | {"cmd":"ktrim","h":60}
 *   {"cmd":"fish_swap","old":<入缸序号>} | {"cmd":"fish_drop"} | {"cmd":"fish"}
 *   纯文本简写：ocean / xmas / feed / status / kelp_on / kelp_off / ktrim / fish
 *
 * STATE 特征上下行两种 JSON，手机按键名区分：
 *   1) 状态（Read 和每次 Notify 都有）：
 *      {"s":0,"f":5,"fd":3,"b":8,"p":4,"hp":180,"tk":1234,"as":0,"lf":0,"lr":0,"ls":2,
 *       "rp":0,"kg":1,"kh":42,"fm":8,"pd":0,"rc":0}
 *      f=鱼数量 kg=水草生长开关 kh=水草平均高度（格，满 106 格）
 *      fm=鱼缸容量上限 pd=有一条新鱼等用户确认替换 rc=建议放生的鱼的入缸序号
 *      as/lf/lr/ls/rp=最近一次抽鱼的结果（pd=1 时 lf/ls 就是等待确认的新鱼）
 *   2) 鱼群列表（连接后、以及名单每次变化时额外推一条）：
 *      {"fsh":[[入缸序号,物种,阶段],...]}   按入缸先后排列，最多 8 条
 *      单独成一条消息是因为 8 条鱼拼进状态 JSON 会超过 iPhone 协商到的 MTU。
 */

#include "af_ble.h"

#if CONFIG_AF_BLE_ENABLE

#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "af_ble_internal.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "host/ble_att.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "os/os_mbuf.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

static const char *TAG = "AF_BLE";

#define AF_BLE_CMD_QUEUE_LEN     8
#define AF_BLE_STATE_BUF_MAX     192
#define AF_BLE_FISH_BUF_MAX      192 ///< 鱼群列表 JSON 缓冲：8 条 × 约 13 字节 + 外壳
#define AF_BLE_BUBU_BUF_MAX      96  ///< 卜卜乐园配置 JSON 缓冲：{"bb":{"m":0,"l":[0,1,2,3,4]}}
#define AF_BLE_NOTIFY_MS         2000LL
#define AF_BLE_NOTIFY_MIN_MS     200LL   ///< 连点命令时的最短 Notify 间隔（防塞爆 mbuf）
#define AF_BLE_NOTIFY_TASK_STACK 3584U
#define AF_BLE_NOTIFY_TASK_PRIO  2U

/* ========================================================================== */
/* 128-bit UUID（NimBLE 小端字节序，对应 4146000x-6669-7368-626c-653030303031） */
/* ========================================================================== */

static const ble_uuid128_t s_svc_uuid = BLE_UUID128_INIT(
    0x31, 0x30, 0x30, 0x30, 0x30, 0x65, 0x6c, 0x62,
    0x68, 0x73, 0x69, 0x66, 0x01, 0x00, 0x46, 0x41);

static const ble_uuid128_t s_cmd_uuid = BLE_UUID128_INIT(
    0x31, 0x30, 0x30, 0x30, 0x30, 0x65, 0x6c, 0x62,
    0x68, 0x73, 0x69, 0x66, 0x02, 0x00, 0x46, 0x41);

static const ble_uuid128_t s_state_uuid = BLE_UUID128_INIT(
    0x31, 0x30, 0x30, 0x30, 0x30, 0x65, 0x6c, 0x62,
    0x68, 0x73, 0x69, 0x66, 0x03, 0x00, 0x46, 0x41);

/* ========================================================================== */
/* 模块状态                                                                   */
/* ========================================================================== */

static QueueHandle_t s_cmd_queue = NULL;
static portMUX_TYPE  s_state_mux = portMUX_INITIALIZER_UNLOCKED;
static af_ble_stats_t s_stats_snapshot;

static uint8_t  s_own_addr_type = BLE_OWN_ADDR_PUBLIC;
static uint16_t s_conn_handle   = BLE_HS_CONN_HANDLE_NONE;
static uint16_t s_state_val_handle = 0;
static bool     s_subscribed    = false;
static bool     s_notify_pending = false;
/* 鱼群列表是否需要重发：初值 true 保证每次新连接/订阅后的第一包就带上列表，
   之后名单每变一次（fish_rev 变化）再置位 */
static bool     s_fish_list_stale = true;
static bool     s_bubu_state_stale = true;
static int64_t  s_last_notify_us = 0;
static bool     s_started       = false;
static TaskHandle_t s_notify_task = NULL;

static char s_dev_name[24] = "Prism-Cube";
static char s_addr_str[18] = "";

/* ========================================================================== */
/* 对外查询与队列                                                             */
/* ========================================================================== */

bool af_ble_pop_cmd(af_ble_cmd_t *out)
{
    if ((s_cmd_queue == NULL) || (out == NULL)) {
        return false;
    }
    return (xQueueReceive(s_cmd_queue, out, 0) == pdTRUE);
}

bool af_ble_is_connected(void)
{
    bool conn = false;
    portENTER_CRITICAL(&s_state_mux);
    conn = (s_conn_handle != BLE_HS_CONN_HANDLE_NONE);
    portEXIT_CRITICAL(&s_state_mux);
    return conn;
}

const char *af_ble_get_name(void)
{
    return s_dev_name;
}

const char *af_ble_get_addr_str(void)
{
    return s_addr_str;
}

uint32_t af_ble_get_notify_stack_hwm(void)
{
    if (s_notify_task == NULL) {
        return 0U;
    }
    return (uint32_t)uxTaskGetStackHighWaterMark(s_notify_task);
}

static af_ble_stats_t copy_stats(void)
{
    af_ble_stats_t copy;
    portENTER_CRITICAL(&s_state_mux);
    copy = s_stats_snapshot;
    portEXIT_CRITICAL(&s_state_mux);
    return copy;
}

/** 状态 JSON（固件 -> 小程序）。现实中最长约 160 字节（帧数/抽鱼序号都到 10 位数时），
 *  小于 iPhone 协商出的单条 Notify 载荷 182 字节。
 *  @return JSON 长度；缓冲不够装下完整 JSON 时返回 -1（宁可不发，也不发半截） */
static int format_state_json(char *buf, size_t cap)
{
    const af_ble_stats_t st = copy_stats();
    const uint32_t heap_kb = st.heap_free / 1024U;
    const int used = snprintf(buf, cap,
                    "{\"s\":%u,\"f\":%" PRIu32 ",\"fd\":%" PRIu32
                    ",\"b\":%" PRIu32 ",\"p\":%" PRIu32
                    ",\"fw\":%" PRIu32 ",\"hp\":%" PRIu32 ",\"tk\":%" PRIu32
                    ",\"as\":%" PRIu32 ",\"lf\":%u,\"lr\":%u,\"ls\":%u,\"rp\":%u"
                    ",\"kg\":%u,\"kh\":%u,\"fm\":%u,\"pd\":%u,\"rc\":%" PRIu32 "}",
                    (unsigned)st.scene, st.fish, st.food,
                    st.bubbles, st.particles, st.fireworks, heap_kb, st.tick,
                    st.add_seq, (unsigned)st.last_fish_id,
                    (unsigned)st.last_fish_rarity, (unsigned)st.last_fish_stage,
                    (unsigned)st.last_fish_replaced,
                    (unsigned)st.kelp_growth, (unsigned)st.kelp_height,
                    (unsigned)st.fish_max, (unsigned)st.fish_pending,
                    st.release_suggest);
    /* 缓冲不够时 snprintf 返回"本应写入的长度"(>= cap)，buf 里只是半截 JSON。
     * 不能把这个长度往外传：调用方会按它发 Notify，等于越界读栈后面的内存 */
    return ((used > 0) && ((size_t)used < cap)) ? used : -1;
}

/** 鱼群列表 JSON：{"fsh":[[入缸序号,物种,阶段],...]}，按入缸先后排列。
 *  条数超过数组容量时只发前 AF_BLE_FISH_LIST_MAX 条（防御性截断，正常不会发生）。
 *  @return JSON 长度；缓冲不够装下完整 JSON 时返回 -1（宁可不发，也不发半截） */
static int format_fish_list_json(char *buf, size_t cap)
{
    const af_ble_stats_t st = copy_stats();
    int used = snprintf(buf, cap, "{\"fsh\":[");
    size_t n = st.fish_list_len;
    if (n > AF_BLE_FISH_LIST_MAX) {
        n = AF_BLE_FISH_LIST_MAX;
    }
    for (size_t i = 0U; (i < n) && (used > 0) && ((size_t)used < cap); ++i) {
        used += snprintf(&buf[used], cap - (size_t)used, "%s[%" PRIu32 ",%u,%u]",
                         (i == 0U) ? "" : ",", st.fish_list[i].id,
                         (unsigned)st.fish_list[i].species,
                         (unsigned)st.fish_list[i].stage);
    }
    if ((used > 0) && ((size_t)used < cap)) {
        used += snprintf(&buf[used], cap - (size_t)used, "]}");
    }
    return ((used > 0) && ((size_t)used < cap)) ? used : -1;
}

static int format_bubu_state_json(char *buf, size_t cap)
{
    const af_ble_stats_t st = copy_stats();
    int used = snprintf(buf, cap, "{\"bb\":{\"m\":%u,\"l\":[", (unsigned)st.bubu_mode);
    size_t n = st.bubu_count;
    if (n > AF_BLE_BUBU_LIST_MAX) {
        n = AF_BLE_BUBU_LIST_MAX;
    }
    for (size_t i = 0U; (i < n) && (used > 0) && ((size_t)used < cap); ++i) {
        used += snprintf(&buf[used], cap - (size_t)used, "%s%u",
                         (i == 0U) ? "" : ",", (unsigned)st.bubu_list[i]);
    }
    if ((used > 0) && ((size_t)used < cap)) {
        used += snprintf(&buf[used], cap - (size_t)used, "]}}");
    }
    return ((used > 0) && ((size_t)used < cap)) ? used : -1;
}

static void request_notify(void)
{
    portENTER_CRITICAL(&s_state_mux);
    s_notify_pending = true;
    portEXIT_CRITICAL(&s_state_mux);
}

/** 把一段已格式化好的 JSON 通过 STATE 特征 Notify 给手机 */
static void send_json_notify(uint16_t conn_handle, uint16_t val_handle,
                             const char *json, int len)
{
    if ((len <= 0) || (conn_handle == BLE_HS_CONN_HANDLE_NONE) || (val_handle == 0)) {
        return;
    }
    struct os_mbuf *om = ble_hs_mbuf_from_flat(json, (uint16_t)len);
    if (om == NULL) {
        ESP_LOGD(TAG, "notify skip: no mbuf");
        return;
    }
    /* ble_gatts_notify_custom 接管并负责释放 om */
    const int rc = ble_gatts_notify_custom(conn_handle, val_handle, om);
    if (rc != 0) {
        ESP_LOGD(TAG, "notify rc=%d", rc);
    }
}

static void send_state_notify(uint16_t conn_handle, uint16_t val_handle)
{
    char json[AF_BLE_STATE_BUF_MAX];
    send_json_notify(conn_handle, val_handle, json, format_state_json(json, sizeof(json)));
}

static void send_fish_list_notify(uint16_t conn_handle, uint16_t val_handle)
{
    char json[AF_BLE_FISH_BUF_MAX];
    send_json_notify(conn_handle, val_handle, json, format_fish_list_json(json, sizeof(json)));
}

static void send_bubu_state_notify(uint16_t conn_handle, uint16_t val_handle)
{
    char json[AF_BLE_BUBU_BUF_MAX];
    send_json_notify(conn_handle, val_handle, json, format_bubu_state_json(json, sizeof(json)));
}

void af_ble_publish_stats(const af_ble_stats_t *stats)
{
    if (stats == NULL) {
        return;
    }
    /* 主循环仅做快照拷贝，不在 render 任务上调用 snprintf/NimBLE */
    portENTER_CRITICAL(&s_state_mux);
    const bool seq_changed = (stats->add_seq != s_stats_snapshot.add_seq);
    const bool fish_changed = (stats->fish_rev != s_stats_snapshot.fish_rev);
    const bool bubu_changed = (stats->bubu_rev != s_stats_snapshot.bubu_rev);
    s_stats_snapshot = *stats;
    if (seq_changed) {
        s_notify_pending = true;
    }
    if (fish_changed) {
        s_fish_list_stale = true; /* 名单变了：下次推送时带上新的列表 */
    }
    if (bubu_changed) {
        s_bubu_state_stale = true;
        s_notify_pending = true;
    }
    portEXIT_CRITICAL(&s_state_mux);
}

void af_ble_request_notify(void)
{
    request_notify();
}

void af_ble_request_fish_list(void)
{
    portENTER_CRITICAL(&s_state_mux);
    s_fish_list_stale = true;
    s_notify_pending = true;
    portEXIT_CRITICAL(&s_state_mux);
}

void af_ble_request_bubu_state(void)
{
    portENTER_CRITICAL(&s_state_mux);
    s_bubu_state_stale = true;
    s_notify_pending = true;
    portEXIT_CRITICAL(&s_state_mux);
}

static void ble_notify_task(void *arg)
{
    (void)arg;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(60));

        uint16_t conn_handle = BLE_HS_CONN_HANDLE_NONE;
        uint16_t val_handle = 0;
        bool subscribed = false;
        bool pending = false;
        bool list_stale = false;
        bool bubu_stale = false;

        portENTER_CRITICAL(&s_state_mux);
        conn_handle = s_conn_handle;
        val_handle = s_state_val_handle;
        subscribed = s_subscribed;
        pending = s_notify_pending;
        list_stale = s_fish_list_stale;
        bubu_stale = s_bubu_state_stale;
        portEXIT_CRITICAL(&s_state_mux);

        if (!subscribed || (conn_handle == BLE_HS_CONN_HANDLE_NONE) || (val_handle == 0)) {
            continue;
        }

        const int64_t now_us = esp_timer_get_time();
        const int64_t elapsed_ms = (now_us - s_last_notify_us) / 1000LL;
        const bool due_pending = pending && (elapsed_ms >= AF_BLE_NOTIFY_MIN_MS);
        const bool due_periodic = (elapsed_ms >= AF_BLE_NOTIFY_MS);
        if (!due_pending && !due_periodic) {
            continue;
        }

        /* 清"待发"标记必须发生在发送之前：这样标记清掉之后到达的任何变化
           都会再次置位并触发下一轮推送，不会漏掉 */
        portENTER_CRITICAL(&s_state_mux);
        s_notify_pending = false;
        if (list_stale) {
            s_fish_list_stale = false;
        }
        if (bubu_stale) {
            s_bubu_state_stale = false;
        }
        portEXIT_CRITICAL(&s_state_mux);

        s_last_notify_us = now_us;
        /* 先推列表、再推状态：手机收到"鱼缸已满，请确认替换"的状态时，
           手里的列表已经是最新的，可以直接拿出来让用户选 */
        if (list_stale) {
            send_fish_list_notify(conn_handle, val_handle);
        }
        if (bubu_stale) {
            send_bubu_state_notify(conn_handle, val_handle);
        }
        send_state_notify(conn_handle, val_handle);
    }
}

void af_ble_enqueue_cmd(const af_ble_cmd_t *cmd)
{
    if (s_cmd_queue == NULL) {
        return;
    }
    if (xQueueSend(s_cmd_queue, cmd, 0) != pdTRUE) {
        ESP_LOGW(TAG, "cmd queue full, drop type=%u", (unsigned)cmd->type);
    }
    /* 通知后台任务推送最新状态（带最短间隔限流） */
    request_notify();
}

/* ========================================================================== */
/* GATT 服务回调                                                              */
/* ========================================================================== */

static int gatt_cmd_access_cb(uint16_t conn_handle, uint16_t attr_handle,
                              struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn_handle;
    (void)attr_handle;
    (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) {
        return BLE_ATT_ERR_UNLIKELY;
    }

    char buf[AF_BLE_CMD_BUF_MAX];
    uint16_t len = 0;
    const int rc = ble_hs_mbuf_to_flat(ctxt->om, buf, sizeof(buf) - 1, &len);
    if (rc != 0) {
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }
    buf[len] = '\0';
    af_ble_cmd_handle(buf, len);
    return 0;
}

static int gatt_state_access_cb(uint16_t conn_handle, uint16_t attr_handle,
                                struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn_handle;
    (void)attr_handle;
    (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) {
        return BLE_ATT_ERR_UNLIKELY;
    }

    char json[AF_BLE_STATE_BUF_MAX];
    const int len = format_state_json(json, sizeof(json));
    if (len <= 0) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    const int rc = os_mbuf_append(ctxt->om, json, (uint16_t)len);
    return (rc == 0) ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static const struct ble_gatt_svc_def s_gatt_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &s_svc_uuid.u,
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                .uuid      = &s_cmd_uuid.u,
                .access_cb = gatt_cmd_access_cb,
                .flags     = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
            },
            {
                .uuid       = &s_state_uuid.u,
                .access_cb  = gatt_state_access_cb,
                .val_handle = &s_state_val_handle,
                .flags      = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
            },
            { 0 },
        },
    },
    { 0 },
};

/* ========================================================================== */
/* GAP 广播与连接事件                                                         */
/* ========================================================================== */

static void start_advertising(void);

static int gap_event_cb(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            portENTER_CRITICAL(&s_state_mux);
            s_conn_handle = event->connect.conn_handle;
            s_subscribed = false;
            s_notify_pending = false;
            s_fish_list_stale = true; /* 新连接的手机还没有任何列表 */
            s_bubu_state_stale = true;
            portEXIT_CRITICAL(&s_state_mux);
            ESP_LOGI(TAG, "connected handle=%u", (unsigned)event->connect.conn_handle);
        } else {
            ESP_LOGW(TAG, "connect failed status=%d, restart adv", event->connect.status);
            start_advertising();
        }
        return 0;

    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "disconnected reason=%d, restart adv", event->disconnect.reason);
        portENTER_CRITICAL(&s_state_mux);
        s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
        s_subscribed = false;
        s_notify_pending = false;
        s_fish_list_stale = true;
        s_bubu_state_stale = true;
        portEXIT_CRITICAL(&s_state_mux);
        start_advertising();
        return 0;

    case BLE_GAP_EVENT_ADV_COMPLETE:
        start_advertising();
        return 0;

    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == s_state_val_handle) {
            const bool en = (event->subscribe.cur_notify != 0);
            portENTER_CRITICAL(&s_state_mux);
            s_subscribed = en;
            if (en) {
                s_notify_pending = true;
                s_fish_list_stale = true; /* 刚订阅：第一包先把列表补上 */
                s_bubu_state_stale = true;
            }
            portEXIT_CRITICAL(&s_state_mux);
            ESP_LOGI(TAG, "state notify %s", en ? "enabled" : "disabled");
        }
        return 0;

    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "mtu updated=%u", (unsigned)event->mtu.value);
        return 0;

    default:
        return 0;
    }
}

static void start_advertising(void)
{
    /* 主广播包放 Flags(3B) + 128-bit Service UUID(18B) = 21B（<= 31B） */
    struct ble_hs_adv_fields adv_fields;
    memset(&adv_fields, 0, sizeof(adv_fields));
    adv_fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    adv_fields.uuids128 = (ble_uuid128_t *)&s_svc_uuid;
    adv_fields.num_uuids128 = 1;
    adv_fields.uuids128_is_complete = 1;

    int rc = ble_gap_adv_set_fields(&adv_fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "adv set fields failed rc=%d", rc);
        return;
    }

    /* 扫描响应包放完整设备名 "Prism-Cube-XXXX"（<= 31B） */
    struct ble_hs_adv_fields rsp_fields;
    memset(&rsp_fields, 0, sizeof(rsp_fields));
    rsp_fields.name = (uint8_t *)s_dev_name;
    rsp_fields.name_len = (uint8_t)strlen(s_dev_name);
    rsp_fields.name_is_complete = 1;

    rc = ble_gap_adv_rsp_set_fields(&rsp_fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "adv rsp set fields failed rc=%d", rc);
        return;
    }

    struct ble_gap_adv_params adv_params;
    memset(&adv_params, 0, sizeof(adv_params));
    adv_params.conn_mode = BLE_GAP_CONN_MODE_UND;
    adv_params.disc_mode = BLE_GAP_DISC_MODE_GEN;

    rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER,
                           &adv_params, gap_event_cb, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "adv start failed rc=%d", rc);
        return;
    }
    ESP_LOGI(TAG, "advertising as \"%s\" (%s)", s_dev_name, s_addr_str);
}

static void on_ble_reset(int reason)
{
    ESP_LOGW(TAG, "host reset reason=%d", reason);
}

static void on_ble_sync(void)
{
    int rc = ble_hs_util_ensure_addr(0);
    if (rc != 0) {
        ESP_LOGE(TAG, "ensure addr failed rc=%d", rc);
        return;
    }
    rc = ble_hs_id_infer_auto(0, &s_own_addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "infer addr type failed rc=%d", rc);
        return;
    }

    uint8_t addr[6] = { 0 };
    rc = ble_hs_id_copy_addr(s_own_addr_type, addr, NULL);
    if (rc == 0) {
        snprintf(s_addr_str, sizeof(s_addr_str), "%02X:%02X:%02X:%02X:%02X:%02X",
                 addr[5], addr[4], addr[3], addr[2], addr[1], addr[0]);
        snprintf(s_dev_name, sizeof(s_dev_name), "Prism-Cube-%02X%02X", addr[1], addr[0]);
    } else {
        snprintf(s_dev_name, sizeof(s_dev_name), "Prism-Cube");
    }
    (void)ble_svc_gap_device_name_set(s_dev_name);

    start_advertising();
}

static void nimble_host_task(void *arg)
{
    (void)arg;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

/* ========================================================================== */
/* 启动入口                                                                   */
/* ========================================================================== */

esp_err_t af_ble_start(void)
{
    if (s_started) {
        return ESP_OK;
    }

    s_cmd_queue = xQueueCreate(AF_BLE_CMD_QUEUE_LEN, sizeof(af_ble_cmd_t));
    if (s_cmd_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init failed: %s", esp_err_to_name(err));
        return err;
    }

    ble_hs_cfg.reset_cb = on_ble_reset;
    ble_hs_cfg.sync_cb  = on_ble_sync;

    (void)ble_att_set_preferred_mtu(247);
    ble_svc_gap_init();
    ble_svc_gatt_init();

    int rc = ble_gatts_count_cfg(s_gatt_svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gatts_count_cfg failed rc=%d", rc);
        return ESP_FAIL;
    }
    rc = ble_gatts_add_svcs(s_gatt_svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gatts_add_svcs failed rc=%d", rc);
        return ESP_FAIL;
    }

    if (s_notify_task == NULL) {
        if (xTaskCreate(ble_notify_task, "af_ble_ntf", AF_BLE_NOTIFY_TASK_STACK,
                        NULL, AF_BLE_NOTIFY_TASK_PRIO, &s_notify_task) != pdPASS) {
            ESP_LOGW(TAG, "failed to create notify task");
        }
    }

    nimble_port_freertos_init(nimble_host_task);
    s_started = true;
    return ESP_OK;
}

#endif /* CONFIG_AF_BLE_ENABLE */