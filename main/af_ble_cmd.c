/**
 * @file af_ble_cmd.c
 * @brief BLE 指令解析：把手机小程序写进 CMD 特征的 JSON / 纯文本指令翻译成 af_ble_cmd_t，
 *        放进命令队列等主循环（30 FPS 渲染任务）取出执行。
 *
 * 这里运行在 NimBLE Host 任务上，所以只做"解析 + 入队"，绝不直接碰引擎或屏幕。
 * 解析器是手写的轻量实现（零堆分配）：只认 "键":值 这种扁平 JSON，
 * 够用且省内存，不需要引入 cJSON。
 *
 * 支持的指令（详见 af_ble.c 文件头的协议说明）：
 *   {"cmd":"scene","scene":"ocean"|"xmas"|0|1}   切换场景
 *   {"cmd":"feed","n":3,"x":-1,"y":18}            投喂
 *   {"cmd":"firework","n":1,"x":-1}               发射烟花
 *   {"cmd":"add_fish"}                            按稀有度随机抽一条鱼
 *   {"cmd":"kelp","growth":0|1}                   水草自动生长开关
 *   {"cmd":"ktrim","h":60}                        全部水草剪到 h 格
 *   {"cmd":"fish_swap","old":<入缸序号>}          满缸确认替换：放生 old，放入刚抽到的新鱼
 *   {"cmd":"fish_drop"}                           放弃刚抽到的新鱼（不放入鱼缸）
 *   {"cmd":"fish"}                                请求重发鱼群列表
 *   {"cmd":"status"}                              请求立即推送一次状态
 *   纯文本简写：ocean / xmas / feed / firework / add_fish / kelp_on / kelp_off / ktrim / fish / status
 */

#include "af_ble_internal.h"

#if CONFIG_AF_BLE_ENABLE

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"

static const char *TAG = "AF_BLE";
static const char *skip_ws(const char *p)
{
    while ((*p != '\0') && isspace((unsigned char)*p)) {
        ++p;
    }
    return p;
}

static const char *find_json_key(const char *json, const char *key)
{
    char pat[24];
    const int n = snprintf(pat, sizeof(pat), "\"%s\"", key);
    if (n <= 0 || (size_t)n >= sizeof(pat)) {
        return NULL;
    }
    const char *search = json;
    while (true) {
        const char *p = strstr(search, pat);
        if (p == NULL) {
            return NULL;
        }
        /* 确保匹配到的是 JSON 键名（前一个非空白字符是 '{' 或 ','），
           避免像 {"cmd":"scene","scene":"xmas"} 错配到值里的 "scene" */
        const char *prev = p;
        while (prev > json && isspace((unsigned char)prev[-1])) {
            --prev;
        }
        const bool key_start_ok = (prev > json) && (prev[-1] == '{' || prev[-1] == ',');
        const char *after = skip_ws(p + n);
        if (key_start_ok && (*after == ':')) {
            return skip_ws(after + 1);
        }
        search = p + (size_t)n;
    }
}

static bool parse_json_str(const char *json, const char *key, char *out, size_t cap)
{
    const char *p = find_json_key(json, key);
    if (p == NULL || *p != '"') {
        return false;
    }
    ++p;
    size_t i = 0;
    while (*p != '\0' && *p != '"' && (i + 1) < cap) {
        out[i++] = *p++;
    }
    out[i] = '\0';
    return (i > 0);
}

static bool parse_json_int(const char *json, const char *key, int *out)
{
    const char *p = find_json_key(json, key);
    if (p == NULL) {
        return false;
    }
    if (*p == '"') {
        ++p;
    }
    char *endp = NULL;
    long v = strtol(p, &endp, 10);
    if (endp == p) {
        return false;
    }
    *out = (int)v;
    return true;
}

/* ---------- 鱼群相关指令（满缸确认替换 / 放弃新鱼 / 请求列表） ---------- */

/** 纯文本 "fish"：请求设备重发一次鱼群列表。@return true 表示已处理 */
static bool handle_fish_text_cmd(const char *s)
{
    if (strcmp(s, "fish") != 0) {
        return false;
    }
    af_ble_request_fish_list();
    return true;
}

/** JSON 鱼群指令：fish_swap / fish_drop / fish。
 *  @return true 表示这是鱼群指令并已处理（入队或直接响应）；false 表示不是，交给后续分支 */
static bool handle_fish_json_cmd(const char *cmd_name, const char *json)
{
    if (strcmp(cmd_name, "fish_swap") == 0) {
        /* 满缸确认替换：{"cmd":"fish_swap","old":<入缸序号>}
           放生 old 这条鱼，把之前抽到、还没入缸的新鱼放进去。
           入缸序号从 1 开始，所以 0 或负数一律视为无效指令忽略；
           "当前是否真的有一条等着的鱼"由主循环执行时再判断 */
        int old_id = 0;
        if (!parse_json_int(json, "old", &old_id)) {
            (void)parse_json_int(json, "id", &old_id);
        }
        if ((old_id > 0) && (old_id <= INT32_MAX)) {
            af_ble_cmd_t cmd = {
                .type    = AF_BLE_CMD_FISH_SWAP,
                .fish_id = (uint32_t)old_id,
            };
            af_ble_enqueue_cmd(&cmd);
        } else {
            ESP_LOGW(TAG, "fish_swap ignored: bad old id %d", old_id);
        }
        return true;
    }
    if ((strcmp(cmd_name, "fish_drop") == 0) || (strcmp(cmd_name, "fish_cancel") == 0)) {
        /* 放弃刚抽到的新鱼：鱼缸保持原样（这次抽鱼机会作废，不退还冷却） */
        af_ble_cmd_t cmd = { .type = AF_BLE_CMD_FISH_DROP };
        af_ble_enqueue_cmd(&cmd);
        return true;
    }
    if ((strcmp(cmd_name, "fish") == 0) || (strcmp(cmd_name, "fish_list") == 0)) {
        af_ble_request_fish_list(); /* 手机怀疑漏收列表时的兜底 */
        return true;
    }
    return false;
}

/* ---------- 卜卜乐园指令（添加/移除吉祥物 / 动作模式 / 一键触发 / 恢复默认 / 查询） ---------- */

static bool handle_bubu_json_cmd(const char *cmd_name, const char *json)
{
    if (strcmp(cmd_name, "bubu_add") == 0) {
        int kind = -1;
        if (!parse_json_int(json, "kind", &kind)) {
            (void)parse_json_int(json, "k", &kind);
        }
        if (kind >= 0 && kind <= 4) {
            af_ble_cmd_t cmd = {
                .type     = AF_BLE_CMD_BUBU_ADD,
                .bubu_arg = (uint8_t)kind,
            };
            af_ble_enqueue_cmd(&cmd);
        }
        return true;
    }
    if (strcmp(cmd_name, "bubu_del") == 0) {
        int idx = -1;
        if (!parse_json_int(json, "idx", &idx)) {
            (void)parse_json_int(json, "i", &idx);
        }
        if (idx >= 0 && idx < (int)AF_BLE_BUBU_LIST_MAX) {
            af_ble_cmd_t cmd = {
                .type     = AF_BLE_CMD_BUBU_DEL,
                .bubu_arg = (uint8_t)idx,
            };
            af_ble_enqueue_cmd(&cmd);
        }
        return true;
    }
    if (strcmp(cmd_name, "bubu_mode") == 0) {
        int mode = -1;
        if (!parse_json_int(json, "mode", &mode)) {
            (void)parse_json_int(json, "m", &mode);
        }
        if (mode >= 0 && mode <= 4) {
            af_ble_cmd_t cmd = {
                .type     = AF_BLE_CMD_BUBU_MODE,
                .bubu_arg = (uint8_t)mode,
            };
            af_ble_enqueue_cmd(&cmd);
        }
        return true;
    }
    if (strcmp(cmd_name, "bubu_act") == 0) {
        int act = 3;
        if (!parse_json_int(json, "act", &act)) {
            (void)parse_json_int(json, "a", &act);
        }
        if (act >= 1 && act <= 3) {
            af_ble_cmd_t cmd = {
                .type     = AF_BLE_CMD_BUBU_ACT,
                .bubu_arg = (uint8_t)act,
            };
            af_ble_enqueue_cmd(&cmd);
        }
        return true;
    }
    if (strcmp(cmd_name, "bubu_reset") == 0) {
        af_ble_cmd_t cmd = { .type = AF_BLE_CMD_BUBU_RESET };
        af_ble_enqueue_cmd(&cmd);
        return true;
    }
    if (strcmp(cmd_name, "bubu") == 0) {
        af_ble_request_bubu_state();
        return true;
    }
    return false;
}

void af_ble_cmd_handle(const char *raw, size_t len)
{
    char buf[AF_BLE_CMD_BUF_MAX];
    if (len == 0) {
        return;
    }
    if (len >= sizeof(buf)) {
        len = sizeof(buf) - 1;
    }
    memcpy(buf, raw, len);
    buf[len] = '\0';

    /* 去掉首尾空白 */
    char *s = (char *)skip_ws(buf);
    size_t slen = strlen(s);
    while (slen > 0 && isspace((unsigned char)s[slen - 1])) {
        s[--slen] = '\0';
    }
    if (slen == 0) {
        return;
    }

    ESP_LOGD(TAG, "rx cmd: %s", s);

    /* 简短纯文本兼容（便于 nRF Connect 等工具手测） */
    if (strcmp(s, "ocean") == 0) {
        af_ble_cmd_t cmd = { .type = AF_BLE_CMD_SCENE, .x = 0, .y = 0, .count = 0, .scene = 0 };
        af_ble_enqueue_cmd(&cmd);
        return;
    }
    if (strcmp(s, "xmas") == 0) {
        af_ble_cmd_t cmd = { .type = AF_BLE_CMD_SCENE, .x = 0, .y = 0, .count = 0, .scene = 1 };
        af_ble_enqueue_cmd(&cmd);
        return;
    }
    if (strcmp(s, "bubu") == 0) {
        af_ble_cmd_t cmd = { .type = AF_BLE_CMD_SCENE, .x = 0, .y = 0, .count = 0, .scene = 2 };
        af_ble_enqueue_cmd(&cmd);
        return;
    }
    if (strcmp(s, "feed") == 0) {
        af_ble_cmd_t cmd = { .type = AF_BLE_CMD_FEED, .x = -1, .y = 18, .count = 3, .scene = 0 };
        af_ble_enqueue_cmd(&cmd);
        return;
    }
    if (strcmp(s, "firework") == 0 || strcmp(s, "fw") == 0) {
        af_ble_cmd_t cmd = { .type = AF_BLE_CMD_FIREWORK, .x = -1, .y = 0, .count = 1, .scene = 1 };
        af_ble_enqueue_cmd(&cmd);
        return;
    }
    if (strcmp(s, "add_fish") == 0 || strcmp(s, "addfish") == 0) {
        af_ble_cmd_t cmd = { .type = AF_BLE_CMD_ADD_FISH, .x = -1, .y = 0, .count = 1, .scene = 0 };
        af_ble_enqueue_cmd(&cmd);
        return;
    }
    /* 水草控制简写：kelp_on / kelp_off / ktrim（默认剪到 43 格） */
    if (strcmp(s, "kelp_on") == 0 || strcmp(s, "kelp_off") == 0) {
        af_ble_cmd_t cmd = {
            .type = AF_BLE_CMD_KELP_GROWTH,
            .growth = (strcmp(s, "kelp_on") == 0) ? 1u : 0u,
        };
        af_ble_enqueue_cmd(&cmd);
        return;
    }
    if (strcmp(s, "ktrim") == 0) {
        af_ble_cmd_t cmd = { .type = AF_BLE_CMD_KELP_TRIM, .target_cells = 0 };
        af_ble_enqueue_cmd(&cmd);
        return;
    }
    if (strcmp(s, "status") == 0) {
        af_ble_request_notify();
        return;
    }
    if (handle_fish_text_cmd(s)) {
        return;
    }

    /* JSON 指令 */
    char cmd_name[16] = { 0 };
    if (!parse_json_str(s, "cmd", cmd_name, sizeof(cmd_name))) {
        ESP_LOGW(TAG, "ignore invalid cmd");
        return;
    }

    /* 鱼群 / 卜卜乐园相关指令单独成组，处理完就返回 */
    if (handle_fish_json_cmd(cmd_name, s) || handle_bubu_json_cmd(cmd_name, s)) {
        return;
    }

    if (strcmp(cmd_name, "scene") == 0) {
        char sc_str[16] = { 0 };
        int sc_num = -1;
        if (parse_json_str(s, "scene", sc_str, sizeof(sc_str))) {
            if (strcmp(sc_str, "bubu") == 0 || strcmp(sc_str, "2") == 0) {
                sc_num = 2;
            } else if (strcmp(sc_str, "xmas") == 0 || strcmp(sc_str, "1") == 0) {
                sc_num = 1;
            } else if (strcmp(sc_str, "ocean") == 0 || strcmp(sc_str, "0") == 0) {
                sc_num = 0;
            }
        } else if (parse_json_int(s, "scene", &sc_num)) {
            if (sc_num < 0 || sc_num > 2) {
                sc_num = -1;
            }
        }
        if (sc_num >= 0) {
            af_ble_cmd_t cmd = {
                .type  = AF_BLE_CMD_SCENE,
                .x     = 0,
                .y     = 0,
                .count = 0,
                .scene = (uint8_t)sc_num,
            };
            af_ble_enqueue_cmd(&cmd);
        }
    } else if (strcmp(cmd_name, "feed") == 0) {
        int x = -1;
        int y = 18;
        int n = 3;
        (void)parse_json_int(s, "x", &x);
        (void)parse_json_int(s, "y", &y);
        if (!parse_json_int(s, "n", &n)) {
            (void)parse_json_int(s, "count", &n);
        }
        if (n < 1)  n = 1;
        if (n > 10) n = 10;
        if (x < -1) x = -1;
        if (x > 240) x = 240;
        if (y < 0)  y = 0;
        if (y > 240) y = 240;
        af_ble_cmd_t cmd = {
            .type  = AF_BLE_CMD_FEED,
            .x     = (int16_t)x,
            .y     = (int16_t)y,
            .count = (uint8_t)n,
            .scene = 0,
        };
        af_ble_enqueue_cmd(&cmd);
    } else if (strcmp(cmd_name, "firework") == 0 || strcmp(cmd_name, "fw") == 0) {
        int x = -1;
        int n = 1;
        (void)parse_json_int(s, "x", &x);
        if (!parse_json_int(s, "n", &n)) {
            (void)parse_json_int(s, "count", &n);
        }
        if (n < 1) n = 1;
        if (n > 5) n = 5;
        if (x < -1) x = -1;
        if (x > 240) x = 240;
        af_ble_cmd_t cmd = {
            .type  = AF_BLE_CMD_FIREWORK,
            .x     = (int16_t)x,
            .y     = 0,
            .count = (uint8_t)n,
            .scene = 1,
        };
        af_ble_enqueue_cmd(&cmd);
    } else if (strcmp(cmd_name, "add_fish") == 0 || strcmp(cmd_name, "addfish") == 0) {
        af_ble_cmd_t cmd = {
            .type  = AF_BLE_CMD_ADD_FISH,
            .x     = -1,
            .y     = 0,
            .count = 1,
            .scene = 0,
        };
        af_ble_enqueue_cmd(&cmd);
    } else if (strcmp(cmd_name, "kelp") == 0) {
        /* 水草自动生长开关：{"cmd":"kelp","growth":0|1}（也接受 on/off 文本） */
        int growth = -1;
        char g_str[8] = { 0 };
        if (parse_json_int(s, "growth", &growth) || parse_json_int(s, "on", &growth)) {
            if (growth != 0 && growth != 1) {
                growth = -1;
            }
        } else if (parse_json_str(s, "growth", g_str, sizeof(g_str))) {
            growth = (strcmp(g_str, "on") == 0 || strcmp(g_str, "1") == 0) ? 1 : 0;
        }
        if (growth == 0 || growth == 1) {
            af_ble_cmd_t cmd = {
                .type   = AF_BLE_CMD_KELP_GROWTH,
                .growth = (uint8_t)growth,
            };
            af_ble_enqueue_cmd(&cmd);
        }
    } else if (strcmp(cmd_name, "ktrim") == 0) {
        /* 全部水草修剪：{"cmd":"ktrim","h":60}，h 为目标高度格数（4..106，缺省 43） */
        int h = 43;
        if (!parse_json_int(s, "h", &h)) {
            (void)parse_json_int(s, "height", &h);
        }
        if (h < 4)   h = 4;
        if (h > 106) h = 106;
        af_ble_cmd_t cmd = {
            .type        = AF_BLE_CMD_KELP_TRIM,
            .target_cells = (uint8_t)h,
        };
        af_ble_enqueue_cmd(&cmd);
    } else if (strcmp(cmd_name, "status") == 0) {
        af_ble_request_notify();
    } else {
        ESP_LOGW(TAG, "unknown cmd: %s", cmd_name);
    }
}

#endif /* CONFIG_AF_BLE_ENABLE */
