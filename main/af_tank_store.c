/**
 * @file af_tank_store.c
 * @brief 鱼缸存档的 NVS 读写实现（接口说明见 af_tank_store.h）。
 *
 * 存档采用紧凑的二进制 blob（不存 JSON：省空间，读写也快），格式如下。
 * 带一个格式版本字节，将来要加字段时可以识别并平滑升级旧存档：
 *
 *   "fish"   [版本=0x01] [条数 N]  [物种 阶段] x N      长度 = 2 + 2N
 *   "kelp_h" [版本=0x01] [高度] x 10                      长度 = 11
 *
 * 读取时逐项校验（版本、长度、每个条目的取值范围），任何一项对不上都当作
 * "没有存档"处理 —— 停电、Flash 损坏或旧固件残留都可能留下半截数据，
 * 宁可回到出厂鱼群，也不能让越界的物种编号进到渲染层去查精灵表。
 */

#include "af_tank_store.h"

#include <string.h>

#include "esp_log.h"
#include "nvs.h"

static const char *TAG = "AF_TANK";

#define AF_TANK_NS          "af_cfg"   ///< 与屏幕方向、场景等设置共用同一个命名空间
#define AF_TANK_KEY_FISH    "fish"
#define AF_TANK_KEY_KELP    "kelp_h"
#define AF_TANK_FMT_VERSION 0x01U

/* 鱼名单 blob 的最大长度：版本 1 字节 + 条数 1 字节 + 每条 2 字节 */
#define AF_TANK_FISH_BLOB_MAX (2U + 2U * AF_TANK_FISH_MAX)
/* 水草 blob 的固定长度：版本 1 字节 + 每株 1 字节 */
#define AF_TANK_KELP_BLOB_LEN (1U + AF_TANK_KELP_COLS)

/* 水草最矮格数：再矮就只剩一个点，不像水草了（与引擎 trim 的下限一致） */
#define AF_TANK_KELP_MIN_CELLS 4U

/** 单条鱼是否合法：物种编号在范围内，阶段是 1/2/3 之一 */
static bool fish_entry_valid(const af_tank_fish_t *f) {
    return (f->species < AF_TANK_SPECIES_COUNT) && (f->stage >= 1U) && (f->stage <= 3U);
}

/** 打开命名空间读一个 blob 到栈上缓冲。
 *  @return ESP_OK / ESP_ERR_NVS_NOT_FOUND（从没存过）/ 其它错误；actual_len 带回实际长度 */
static esp_err_t read_blob(const char *key, uint8_t *buf, size_t buf_cap, size_t *actual_len) {
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(AF_TANK_NS, NVS_READONLY, &h);
    if (err != ESP_OK) {
        /* 命名空间不存在只说明设备从没保存过任何设置，不算故障 */
        if (err != ESP_ERR_NVS_NOT_FOUND) {
            ESP_LOGW(TAG, "nvs_open \"%s\" failed: %s", AF_TANK_NS, esp_err_to_name(err));
        }
        return err;
    }
    *actual_len = buf_cap;
    err = nvs_get_blob(h, key, buf, actual_len);
    nvs_close(h); /* 句柄用完立刻关：NVS 句柄是全局有限资源 */
    return err;
}

/** 整份覆盖写入一个 blob。失败时打警告：这意味着断电后这次修改会丢 */
static esp_err_t write_blob(const char *key, const void *data, size_t len) {
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(AF_TANK_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "nvs_open \"%s\" failed: %s", AF_TANK_NS, esp_err_to_name(err));
        return err;
    }
    err = nvs_set_blob(h, key, data, len);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "save \"%s\" failed: %s (change will be lost on power off)",
                 key, esp_err_to_name(err));
    }
    return err;
}

size_t af_tank_load_fish(af_tank_fish_t *out, size_t max_count) {
    if ((out == NULL) || (max_count == 0U)) {
        return 0U;
    }

    uint8_t buf[AF_TANK_FISH_BLOB_MAX];
    size_t len = 0U;
    const esp_err_t err = read_blob(AF_TANK_KEY_FISH, buf, sizeof(buf), &len);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return 0U; /* 从没存过：调用方保留出厂鱼群 */
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "read fish save failed: %s", esp_err_to_name(err));
        return 0U;
    }
    /* 先确认至少有头两个字节，后面才能放心读 buf[0]、buf[1] */
    if ((len < 2U) || (buf[0] != AF_TANK_FMT_VERSION)) {
        ESP_LOGW(TAG, "fish save ignored: bad header (len=%u)", (unsigned)len);
        return 0U;
    }

    const size_t count = buf[1];
    if ((count == 0U) || (count > AF_TANK_FISH_MAX) || (len != 2U + 2U * count)) {
        ESP_LOGW(TAG, "fish save ignored: count=%u len=%u mismatch",
                 (unsigned)count, (unsigned)len);
        return 0U;
    }

    /* 先整份校验，再决定取哪几条：半截或被改写过的存档不能部分采信 */
    for (size_t i = 0U; i < count; ++i) {
        const af_tank_fish_t entry = {
            .species = buf[2U + 2U * i],
            .stage   = buf[3U + 2U * i],
        };
        if (!fish_entry_valid(&entry)) {
            ESP_LOGW(TAG, "fish save ignored: bad entry %u (species=%u stage=%u)",
                     (unsigned)i, (unsigned)entry.species, (unsigned)entry.stage);
            return 0U;
        }
    }

    /* 存档比当前容量还长（例如以后把鱼缸上限调小）：保留入缸时间最新的几条，
       与"满了先放生最早入缸的鱼"是同一个规则 */
    const size_t first = (count > max_count) ? (count - max_count) : 0U;
    for (size_t i = first; i < count; ++i) {
        out[i - first].species = buf[2U + 2U * i];
        out[i - first].stage   = buf[3U + 2U * i];
    }
    return count - first;
}

esp_err_t af_tank_save_fish(const af_tank_fish_t *fish, size_t count) {
    if ((fish == NULL) || (count == 0U) || (count > AF_TANK_FISH_MAX)) {
        return ESP_ERR_INVALID_ARG;
    }
    for (size_t i = 0U; i < count; ++i) {
        if (!fish_entry_valid(&fish[i])) {
            return ESP_ERR_INVALID_ARG; /* 坏数据不落盘：免得重启后整份存档被拒 */
        }
    }

    uint8_t buf[AF_TANK_FISH_BLOB_MAX];
    buf[0] = AF_TANK_FMT_VERSION;
    buf[1] = (uint8_t)count;
    for (size_t i = 0U; i < count; ++i) {
        buf[2U + 2U * i] = fish[i].species;
        buf[3U + 2U * i] = fish[i].stage;
    }
    return write_blob(AF_TANK_KEY_FISH, buf, 2U + 2U * count);
}

bool af_tank_load_kelp(uint8_t *out_cells, size_t max_count) {
    if ((out_cells == NULL) || (max_count == 0U)) {
        return false;
    }

    uint8_t buf[AF_TANK_KELP_BLOB_LEN];
    size_t len = 0U;
    const esp_err_t err = read_blob(AF_TANK_KEY_KELP, buf, sizeof(buf), &len);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return false; /* 从没修剪过：保留出厂水草 */
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "read kelp save failed: %s", esp_err_to_name(err));
        return false;
    }
    if ((len != sizeof(buf)) || (buf[0] != AF_TANK_FMT_VERSION)) {
        ESP_LOGW(TAG, "kelp save ignored: bad header (len=%u)", (unsigned)len);
        return false;
    }
    for (size_t i = 0U; i < AF_TANK_KELP_COLS; ++i) {
        if ((buf[1U + i] < AF_TANK_KELP_MIN_CELLS) ||
            (buf[1U + i] > AF_TANK_KELP_MAX_CELLS)) {
            ESP_LOGW(TAG, "kelp save ignored: stalk %u height=%u out of range",
                     (unsigned)i, (unsigned)buf[1U + i]);
            return false;
        }
    }

    const size_t n = (max_count < AF_TANK_KELP_COLS) ? max_count : AF_TANK_KELP_COLS;
    memcpy(out_cells, &buf[1], n);
    return true;
}

esp_err_t af_tank_save_kelp(const uint8_t *cells, size_t count) {
    /* 水草固定 10 株，必须整份保存：缺了任何一株都无法构成一份完整存档 */
    if ((cells == NULL) || (count != AF_TANK_KELP_COLS)) {
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t buf[AF_TANK_KELP_BLOB_LEN];
    buf[0] = AF_TANK_FMT_VERSION;
    for (size_t i = 0U; i < AF_TANK_KELP_COLS; ++i) {
        if ((cells[i] < AF_TANK_KELP_MIN_CELLS) || (cells[i] > AF_TANK_KELP_MAX_CELLS)) {
            return ESP_ERR_INVALID_ARG;
        }
        buf[1U + i] = cells[i];
    }
    return write_blob(AF_TANK_KEY_KELP, buf, sizeof(buf));
}

esp_err_t af_tank_erase(void) {
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(AF_TANK_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "nvs_open \"%s\" failed: %s", AF_TANK_NS, esp_err_to_name(err));
        return err;
    }

    /* 两个键都要尝试删除：其中一个本来就不存在不算错误，真正失败才上报 */
    static const char *const keys[] = {AF_TANK_KEY_FISH, AF_TANK_KEY_KELP};
    esp_err_t result = ESP_OK;
    for (size_t i = 0U; i < (sizeof(keys) / sizeof(keys[0])); ++i) {
        const esp_err_t e = nvs_erase_key(h, keys[i]);
        if ((e != ESP_OK) && (e != ESP_ERR_NVS_NOT_FOUND)) {
            ESP_LOGW(TAG, "erase \"%s\" failed: %s", keys[i], esp_err_to_name(e));
            result = e;
        }
    }
    if (result == ESP_OK) {
        result = nvs_commit(h);
    }
    nvs_close(h);
    return result;
}
