/**
 * @file af_display.c
 * @brief Implementation of ping-pong strip-DMA ST7789V display driver for ascii-fish.
 */

#include "af_display.h"

#include <inttypes.h>
#include <string.h>
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "af_panel_priv.h"

/* ========================================================================== */
/* Constants & Internal Context                                               */
/* ========================================================================== */

static const char *const TAG = "AF_DISP";

#define AF_DISP_SPI_HOST    SPI2_HOST ///< IOMUX SPI master host
#define AF_DISP_TRANS_QUEUE 8U        ///< Max queued LCD transactions
#define AF_DISP_DMA_DEAD_STRIKES 60U  ///< Consecutive frame-start DMA reclaim timeouts before self-recovery restart (~6s)

typedef struct {
    bool                      initialized;     ///< True after `af_display_init()`
    bool                      in_frame;        ///< True inside `begin_frame()`..`end_frame()`
    bool                      frame_aborted;   ///< True after DMA timeout inside current frame
    bool                      dma_inflight;    ///< True while last submitted DMA TX is pending
    uint32_t                  dma_dead_strikes;///< Consecutive frame-start DMA reclaim timeouts
    bool                      spi_bus_owned;   ///< True if `spi_bus_initialize()` succeeded
    int                       isr_core;        ///< Core of the SPI ISR; render tasks must be pinned to it
    const af_panel_ops_t     *ops;             ///< Active panel vtable
    esp_lcd_panel_io_handle_t io;              ///< SPI LCD panel IO handle
    esp_lcd_panel_handle_t    panel;           ///< LCD panel handle
    SemaphoreHandle_t         dma_sem;         ///< Binary semaphore signaled by DMA TX ISR
    StaticSemaphore_t         dma_sem_buf;     ///< Static storage for `dma_sem`
    uint16_t                 *dma_buf_a;       ///< Ping-pong DMA strip buffer A
    uint16_t                 *dma_buf_b;       ///< Ping-pong DMA strip buffer B
    af_orient_e               orient;          ///< Active orientation preset
    af_display_info_t         info;            ///< Immutable panel geometry
    af_display_stats_t        stats;           ///< Telemetry counters
    int64_t                   frame_start_us;  ///< Frame start monotonic timestamp (us)
    uint32_t                  frame_dma_us;    ///< Accumulated DMA wait in current frame (us)
    uint16_t                  frame_strips;    ///< Strips submitted in current frame
} af_display_ctx_t;

static StaticSemaphore_t s_frame_mtx_buf;
static SemaphoreHandle_t s_frame_mtx = NULL;
static af_display_ctx_t  s_disp;

/* ========================================================================== */
/* Internal Helpers & DMA ISR                                                 */
/* ========================================================================== */

static SemaphoreHandle_t get_frame_mutex(void)
{
    if (s_frame_mtx == NULL) {
        vTaskSuspendAll();
        if (s_frame_mtx == NULL) {
            s_frame_mtx = xSemaphoreCreateMutexStatic(&s_frame_mtx_buf);
        }
        (void)xTaskResumeAll();
    }
    return s_frame_mtx;
}

static bool IRAM_ATTR on_lcd_color_trans_done(esp_lcd_panel_io_handle_t panel_io,
                                              esp_lcd_panel_io_event_data_t *edata,
                                              void *user_ctx)
{
    (void)panel_io;
    (void)edata;
    af_display_ctx_t *ctx = (af_display_ctx_t *)user_ctx;
    BaseType_t high_task_woken = pdFALSE;
    if ((ctx != NULL) && (ctx->dma_sem != NULL)) {
        (void)xSemaphoreGiveFromISR(ctx->dma_sem, &high_task_woken);
    }
    return (high_task_woken == pdTRUE);
}

static uint32_t sat_add_u32(uint32_t a, uint32_t b)
{
    if (a > (UINT32_MAX - b)) {
        return UINT32_MAX;
    }
    return a + b;
}

static uint32_t elapsed_us_u32(int64_t end_us, int64_t start_us)
{
    if (end_us <= start_us) {
        return 0U;
    }
    const uint64_t diff = (uint64_t)end_us - (uint64_t)start_us;
    return (diff > (uint64_t)UINT32_MAX) ? UINT32_MAX : (uint32_t)diff;
}

static esp_err_t drain_dma_locked(uint32_t timeout_ms, uint32_t *out_wait_us)
{
    if (out_wait_us != NULL) {
        *out_wait_us = 0U;
    }
    if (!s_disp.dma_inflight) {
        return ESP_OK;
    }
    if (s_disp.dma_sem == NULL) {
        s_disp.dma_inflight = false;
        return ESP_ERR_INVALID_STATE;
    }

    const int64_t t0 = esp_timer_get_time();
    const TickType_t ticks = (timeout_ms == UINT32_MAX)
                             ? portMAX_DELAY : pdMS_TO_TICKS(timeout_ms);
    if (xSemaphoreTake(s_disp.dma_sem, ticks) != pdTRUE) {
        s_disp.stats.dma_timeouts = sat_add_u32(s_disp.stats.dma_timeouts, 1U);
        const uint32_t to = s_disp.stats.dma_timeouts;
        if ((to <= 5U) || ((to % 20U) == 0U)) {
            ESP_LOGW(TAG, "dma_sem timeout #%" PRIu32 " (frames=%" PRIu32
                          ", strips=%" PRIu16 ", draw_err=%" PRIu32 ")",
                     to, s_disp.stats.frames_rendered,
                     s_disp.frame_strips, s_disp.stats.draw_errors);
        }
        return ESP_ERR_TIMEOUT;
    }
    const int64_t t1 = esp_timer_get_time();
    s_disp.dma_inflight = false;
    if (out_wait_us != NULL) {
        *out_wait_us = elapsed_us_u32(t1, t0);
    }
    return ESP_OK;
}

static esp_err_t apply_orient_locked(af_orient_e orient)
{
    af_panel_orient_params_t params;
    esp_err_t err = s_disp.ops->get_orient_params(orient, &params);
    if (err != ESP_OK) {
        return err;
    }

    err = drain_dma_locked(500U, NULL);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_lcd_panel_swap_xy(s_disp.panel, params.swap_xy);
    if (err == ESP_OK) {
        err = esp_lcd_panel_mirror(s_disp.panel, params.mirror_x, params.mirror_y);
    }
    if (err == ESP_OK) {
        err = esp_lcd_panel_set_gap(s_disp.panel, (int)params.x_gap, (int)params.y_gap);
    }

    if (err == ESP_OK) {
        s_disp.orient = orient;
        ESP_LOGI(TAG, "Orient=%" PRIu32 " (mx=%" PRIu32 " my=%" PRIu32 " xy=%" PRIu32 " gap=%" PRId32 ",%" PRId32 ")",
                 (uint32_t)orient,
                 params.mirror_x ? 1U : 0U,
                 params.mirror_y ? 1U : 0U,
                 params.swap_xy ? 1U : 0U,
                 params.x_gap,
                 params.y_gap);
    }
    return err;
}

static esp_err_t clear_locked(uint16_t rgb565_be)
{
    const uint16_t w = s_disp.info.disp_w_px;
    uint16_t strip_h = s_disp.info.strip_h_px;
    if (((uint32_t)w * (uint32_t)strip_h) > s_disp.info.max_strip_pixels) {
        strip_h = (uint16_t)(s_disp.info.max_strip_pixels / w);
    }
    if (strip_h == 0U) {
        return ESP_ERR_INVALID_SIZE;
    }

    const uint32_t fill_px = (uint32_t)w * (uint32_t)strip_h;
    for (uint32_t i = 0U; i < fill_px; i++) {
        s_disp.dma_buf_a[i] = rgb565_be;
    }

    esp_err_t err = ESP_OK;
    for (uint16_t y = 0U; y < s_disp.info.disp_h_px; y = (uint16_t)(y + strip_h)) {
        const uint16_t rem = (uint16_t)(s_disp.info.disp_h_px - y);
        const uint16_t h = (rem < strip_h) ? rem : strip_h;
        const uint32_t y_end = (uint32_t)y + (uint32_t)h;

        err = drain_dma_locked(500U, NULL);
        if (err != ESP_OK) {
            break;
        }
        (void)xSemaphoreTake(s_disp.dma_sem, 0); /* 与 submit_strip 相同：清掉意外残留信号量 */
        s_disp.dma_inflight = true;
        err = esp_lcd_panel_draw_bitmap(s_disp.panel, 0, (int)y, (int)w, (int)y_end,
                                        s_disp.dma_buf_a);
        if (err != ESP_OK) {
            s_disp.stats.draw_errors = sat_add_u32(s_disp.stats.draw_errors, 1U);
            (void)xSemaphoreTake(s_disp.dma_sem, 0);
            s_disp.dma_inflight = false;
            break;
        }
    }

    const esp_err_t drain_err = drain_dma_locked(500U, NULL);
    return (err != ESP_OK) ? err : drain_err;
}

static void cleanup_resources_locked(void)
{
    if (s_disp.dma_sem != NULL) {
        (void)drain_dma_locked(500U, NULL);
    }
    if (s_disp.panel != NULL) {
        if ((s_disp.ops != NULL) && (s_disp.ops->set_sleep != NULL)) {
            (void)s_disp.ops->set_sleep(s_disp.panel, true);
        }
        (void)esp_lcd_panel_del(s_disp.panel);
        s_disp.panel = NULL;
    }
    if (s_disp.io != NULL) {
        (void)esp_lcd_panel_io_del(s_disp.io);
        s_disp.io = NULL;
    }
    if (s_disp.spi_bus_owned) {
        (void)spi_bus_free(AF_DISP_SPI_HOST);
        s_disp.spi_bus_owned = false;
    }
    if (s_disp.dma_sem != NULL) {
        vSemaphoreDelete(s_disp.dma_sem);
        s_disp.dma_sem = NULL;
    }
    if (s_disp.dma_buf_a != NULL) {
        heap_caps_free(s_disp.dma_buf_a);
        s_disp.dma_buf_a = NULL;
    }
    if (s_disp.dma_buf_b != NULL) {
        heap_caps_free(s_disp.dma_buf_b);
        s_disp.dma_buf_b = NULL;
    }
    memset(&s_disp, 0, sizeof(s_disp));
}

/* ========================================================================== */
/* Public API: Lifecycle                                                      */
/* ========================================================================== */

esp_err_t af_display_init(const af_display_config_t *config)
{
    af_orient_e target_orient = AF_ORIENT_DEFAULT;
    if ((config != NULL) && config->use_custom_orient) {
        if ((uint32_t)config->initial_orient >= (uint32_t)AF_ORIENT_COUNT) {
            return ESP_ERR_INVALID_ARG;
        }
        target_orient = config->initial_orient;
    }

    const uint32_t spi_hz = ((config != NULL) && (config->spi_hz > 0U))
                            ? config->spi_hz : AF_BOARD_LCD_SPI_HZ;

    SemaphoreHandle_t mtx = get_frame_mutex();
    if (mtx == NULL) {
        return ESP_ERR_NO_MEM;
    }

    (void)xSemaphoreTake(mtx, portMAX_DELAY);
    if (s_disp.initialized) {
        (void)xSemaphoreGive(mtx);
        return ESP_OK;
    }

    memset(&s_disp, 0, sizeof(s_disp));
    s_disp.ops = af_panel_st7789_get_ops();
    s_disp.info = (af_display_info_t){
        .panel_name        = s_disp.ops->name,
        .disp_w_px         = AF_BOARD_LCD_W_PX,
        .disp_h_px         = AF_BOARD_LCD_H_PX,
        .phys_w_um         = AF_BOARD_LCD_PHYS_W_UM,
        .phys_h_um         = AF_BOARD_LCD_PHYS_H_UM,
        .strip_h_px        = AF_BOARD_LCD_STRIP_H_PX,
        .max_strip_pixels  = AF_BOARD_LCD_MAX_STRIP_PX,
        .rgb565_big_endian = true,
    };

    s_disp.dma_sem = xSemaphoreCreateBinaryStatic(&s_disp.dma_sem_buf);
    if (s_disp.dma_sem == NULL) {
        cleanup_resources_locked();
        (void)xSemaphoreGive(mtx);
        return ESP_ERR_NO_MEM;
    }
    s_disp.dma_inflight = false;

    const size_t strip_bytes = (size_t)s_disp.info.max_strip_pixels * sizeof(uint16_t);
    s_disp.dma_buf_a = (uint16_t *)heap_caps_malloc(strip_bytes,
                                                    MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    s_disp.dma_buf_b = (uint16_t *)heap_caps_malloc(strip_bytes,
                                                    MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if ((s_disp.dma_buf_a == NULL) || (s_disp.dma_buf_b == NULL)) {
        cleanup_resources_locked();
        (void)xSemaphoreGive(mtx);
        return ESP_ERR_NO_MEM;
    }
    memset(s_disp.dma_buf_a, 0, strip_bytes);
    memset(s_disp.dma_buf_b, 0, strip_bytes);

    const spi_bus_config_t bus_cfg = {
        .mosi_io_num     = AF_BOARD_PIN_LCD_MOSI,
        .miso_io_num     = -1,
        .sclk_io_num     = AF_BOARD_PIN_LCD_SCLK,
        .quadwp_io_num   = -1,
        .quadhd_io_num   = -1,
        .max_transfer_sz = (int)(strip_bytes + 64U),
    };
    esp_err_t err = spi_bus_initialize(AF_DISP_SPI_HOST, &bus_cfg, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SPI bus init failed: 0x%" PRIx32, (uint32_t)err);
        cleanup_resources_locked();
        (void)xSemaphoreGive(mtx);
        return err;
    }
    s_disp.spi_bus_owned = true;

    const esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num         = AF_BOARD_PIN_LCD_CS,
        .dc_gpio_num         = AF_BOARD_PIN_LCD_DC,
        .spi_mode            = 0,
        .pclk_hz             = spi_hz,
        .trans_queue_depth   = AF_DISP_TRANS_QUEUE,
        .on_color_trans_done = on_lcd_color_trans_done,
        .user_ctx            = &s_disp,
        .lcd_cmd_bits        = 8,
        .lcd_param_bits      = 8,
    };
    err = esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)AF_DISP_SPI_HOST,
                                   &io_cfg, &s_disp.io);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "LCD SPI IO init failed: 0x%" PRIx32, (uint32_t)err);
        cleanup_resources_locked();
        (void)xSemaphoreGive(mtx);
        return err;
    }
    /*
     * Attaching the first device is what registers the SPI interrupt
     * (`spi_bus_add_device()` -> `spi_master_init_driver()` -> `esp_intr_alloc()`). Because
     * `bus_cfg.isr_cpu_id` is left at its default (`ESP_INTR_CPU_AFFINITY_AUTO`), the ISR is
     * bound to the core that is executing this very line. Record it here, at the only place
     * where it is guaranteed to be right; callers pin their render task to it.
     */
    s_disp.isr_core = (int)xPortGetCoreID();

    err = s_disp.ops->create_panel(s_disp.io, AF_BOARD_PIN_LCD_RST, &s_disp.panel);
    if (err == ESP_OK) {
        err = apply_orient_locked(target_orient);
    }
    if (err == ESP_OK) {
        err = clear_locked(0x0000U);
    }
    if (err == ESP_OK) {
        err = esp_lcd_panel_disp_on_off(s_disp.panel, true);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Panel bring-up failed: 0x%" PRIx32, (uint32_t)err);
        cleanup_resources_locked();
        (void)xSemaphoreGive(mtx);
        return err;
    }

    s_disp.initialized = true;
    ESP_LOGI(TAG, "%s ready @ %" PRIu32 " Hz, DMA=2x%" PRIu32 " B",
             s_disp.info.panel_name, spi_hz, (uint32_t)strip_bytes);

    (void)xSemaphoreGive(mtx);
    return ESP_OK;
}

esp_err_t af_display_deinit(void)
{
    if (s_frame_mtx == NULL) {
        return ESP_OK;
    }

    (void)xSemaphoreTake(s_frame_mtx, portMAX_DELAY);
    if (s_disp.initialized) {
        cleanup_resources_locked();
    }
    (void)xSemaphoreGive(s_frame_mtx);
    return ESP_OK;
}

/* ========================================================================== */
/* Public API: Queries & Frame Submission                                     */
/* ========================================================================== */

bool af_display_is_ready(void)
{
    if (s_frame_mtx == NULL) {
        return false;
    }
    (void)xSemaphoreTake(s_frame_mtx, portMAX_DELAY);
    const bool ready = s_disp.initialized;
    (void)xSemaphoreGive(s_frame_mtx);
    return ready;
}

int af_display_get_isr_core(void)
{
    /*
     * Written once per `af_display_init()`, before the pinned render task exists, and
     * never touched again until the next deinit/init cycle. A lock-free read is safe.
     */
    return s_disp.isr_core;
}

esp_err_t af_display_get_info(af_display_info_t *out_info)
{
    if (out_info == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_frame_mtx == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    (void)xSemaphoreTake(s_frame_mtx, portMAX_DELAY);
    if (!s_disp.initialized) {
        (void)xSemaphoreGive(s_frame_mtx);
        return ESP_ERR_INVALID_STATE;
    }
    *out_info = s_disp.info;
    (void)xSemaphoreGive(s_frame_mtx);
    return ESP_OK;
}

esp_err_t af_display_get_dma_buffers(uint16_t **out_buf_a,
                                     uint16_t **out_buf_b,
                                     uint32_t *out_max_pixels)
{
    if ((out_buf_a == NULL) || (out_buf_b == NULL)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_frame_mtx == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    (void)xSemaphoreTake(s_frame_mtx, portMAX_DELAY);
    if (!s_disp.initialized) {
        (void)xSemaphoreGive(s_frame_mtx);
        return ESP_ERR_INVALID_STATE;
    }
    *out_buf_a = s_disp.dma_buf_a;
    *out_buf_b = s_disp.dma_buf_b;
    if (out_max_pixels != NULL) {
        *out_max_pixels = s_disp.info.max_strip_pixels;
    }
    (void)xSemaphoreGive(s_frame_mtx);
    return ESP_OK;
}

esp_err_t af_display_begin_frame(uint32_t timeout_ms)
{
    if (s_frame_mtx == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    const TickType_t ticks = (timeout_ms == UINT32_MAX)
                             ? portMAX_DELAY : pdMS_TO_TICKS(timeout_ms);
    if (xSemaphoreTake(s_frame_mtx, ticks) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    if (!s_disp.initialized || s_disp.in_frame) {
        (void)xSemaphoreGive(s_frame_mtx);
        return ESP_ERR_INVALID_STATE;
    }

    /* 若上一帧因 DMA 超时提前退出，先尝试等回滞留的 DMA；仍未完成则跳过本帧避免覆写缓冲 */
    if (drain_dma_locked(100U, NULL) != ESP_OK) {
        /* 连续多帧都收不回滞留 DMA：SPI/DMA 链路已实质失效。这种状态不会触发任何
           看门狗（本任务阻塞在信号量上、idle 照常喂狗），画面只会永久定格 —— 与其
           挂死，不如记日志后自恢复重启。重启后 stats 里 rst=3（SW 复位）即可识别 */
        const uint32_t strikes = ++s_disp.dma_dead_strikes;
        if (strikes >= AF_DISP_DMA_DEAD_STRIKES) {
            ESP_LOGE(TAG, "DMA stuck for %" PRIu32 " consecutive frames, restarting "
                          "(dma_timeouts=%" PRIu32 ", draw_err=%" PRIu32 ")",
                     strikes, s_disp.stats.dma_timeouts, s_disp.stats.draw_errors);
            esp_restart();
        }
        if ((strikes <= 3U) || ((strikes % 10U) == 0U)) {
            ESP_LOGW(TAG, "dma still inflight at frame start (%" PRIu32 "/%u)",
                     strikes, (unsigned)AF_DISP_DMA_DEAD_STRIKES);
        }
        (void)xSemaphoreGive(s_frame_mtx);
        return ESP_ERR_TIMEOUT;
    }
    s_disp.dma_dead_strikes = 0U;

    s_disp.in_frame = true;
    s_disp.frame_aborted = false;
    s_disp.frame_start_us = esp_timer_get_time();
    s_disp.frame_dma_us = 0U;
    s_disp.frame_strips = 0U;
    return ESP_OK;
}

esp_err_t af_display_submit_strip(uint16_t x,
                                  uint16_t y,
                                  uint16_t w,
                                  uint16_t h,
                                  const uint16_t *rgb565_be_buf)
{
    if ((rgb565_be_buf == NULL) || (w == 0U) || (h == 0U)) {
        return ESP_ERR_INVALID_ARG;
    }
    if ((s_frame_mtx == NULL) ||
        (xSemaphoreGetMutexHolder(s_frame_mtx) != xTaskGetCurrentTaskHandle()) ||
        !s_disp.initialized || !s_disp.in_frame) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_disp.frame_aborted) {
        return ESP_ERR_TIMEOUT;
    }

    const uint32_t x_end = (uint32_t)x + (uint32_t)w;
    const uint32_t y_end = (uint32_t)y + (uint32_t)h;
    if ((x_end > (uint32_t)s_disp.info.disp_w_px) ||
        (y_end > (uint32_t)s_disp.info.disp_h_px)) {
        return ESP_ERR_INVALID_ARG;
    }

    const uint32_t pixels = (uint32_t)w * (uint32_t)h;
    if (pixels > s_disp.info.max_strip_pixels) {
        return ESP_ERR_INVALID_SIZE;
    }

    uint32_t wait_us = 0U;
    if (drain_dma_locked(200U, &wait_us) != ESP_OK) {
        s_disp.frame_aborted = true;
        return ESP_ERR_TIMEOUT;
    }
    s_disp.frame_dma_us = sat_add_u32(s_disp.frame_dma_us, wait_us);

    /* 清掉任何意外残留信号量，并先置 inflight 防止 ISR 早于返回到达 */
    (void)xSemaphoreTake(s_disp.dma_sem, 0);
    s_disp.dma_inflight = true;
    const esp_err_t err = esp_lcd_panel_draw_bitmap(s_disp.panel, (int)x, (int)y,
                                                    (int)x_end, (int)y_end,
                                                    rgb565_be_buf);
    if (err != ESP_OK) {
        s_disp.stats.draw_errors = sat_add_u32(s_disp.stats.draw_errors, 1U);
        (void)xSemaphoreTake(s_disp.dma_sem, 0);
        s_disp.dma_inflight = false;
        s_disp.frame_aborted = true;
        return err;
    }

    if (s_disp.frame_strips < UINT16_MAX) {
        s_disp.frame_strips++;
    }
    return ESP_OK;
}

esp_err_t af_display_end_frame(void)
{
    if ((s_frame_mtx == NULL) ||
        (xSemaphoreGetMutexHolder(s_frame_mtx) != xTaskGetCurrentTaskHandle()) ||
        !s_disp.initialized || !s_disp.in_frame) {
        return ESP_ERR_INVALID_STATE;
    }

    uint32_t wait_us = 0U;
    const uint32_t wait_ms = s_disp.frame_aborted ? 10U : 200U;
    const esp_err_t drain_err = drain_dma_locked(wait_ms, &wait_us);
    const int64_t end_us = esp_timer_get_time();

    s_disp.frame_dma_us = sat_add_u32(s_disp.frame_dma_us, wait_us);
    const uint32_t frame_us = elapsed_us_u32(end_us, s_disp.frame_start_us);
    if (drain_err != ESP_OK) {
        s_disp.in_frame = false;
        s_disp.frame_aborted = false;
        (void)xSemaphoreGive(s_frame_mtx);
        return drain_err;
    }
    if (s_disp.frame_aborted) {
        /* 本帧中途有条带被中止：即使滞留 DMA 恰好在这 10ms 里完成、画面也只剩
           一部分是新内容，不能计入 frames_rendered（否则统计失真、误导排查） */
        s_disp.in_frame = false;
        s_disp.frame_aborted = false;
        (void)xSemaphoreGive(s_frame_mtx);
        return ESP_ERR_TIMEOUT;
    }

    s_disp.stats.frames_rendered++;
    s_disp.stats.last_strips = s_disp.frame_strips;
    s_disp.stats.last_dma_wait_us = s_disp.frame_dma_us;
    s_disp.stats.last_frame_us = frame_us;
    if (frame_us > s_disp.stats.max_frame_us) {
        s_disp.stats.max_frame_us = frame_us;
    }
    if (frame_us > 100000U) {
        ESP_LOGW(TAG, "slow frame: %" PRIu32 " us (dma_wait=%" PRIu32 " us, strips=%" PRIu16 ")",
                 frame_us, s_disp.frame_dma_us, s_disp.frame_strips);
    }

    s_disp.in_frame = false;
    s_disp.frame_aborted = false;
    (void)xSemaphoreGive(s_frame_mtx);
    return ESP_OK;
}

esp_err_t af_display_clear(uint16_t rgb565_be)
{
    if (s_frame_mtx == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    (void)xSemaphoreTake(s_frame_mtx, portMAX_DELAY);
    if (!s_disp.initialized || s_disp.in_frame) {
        (void)xSemaphoreGive(s_frame_mtx);
        return ESP_ERR_INVALID_STATE;
    }

    const esp_err_t err = clear_locked(rgb565_be);
    (void)xSemaphoreGive(s_frame_mtx);
    return err;
}

esp_err_t af_display_set_orient(af_orient_e orient)
{
    if ((uint32_t)orient >= (uint32_t)AF_ORIENT_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_frame_mtx == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    (void)xSemaphoreTake(s_frame_mtx, portMAX_DELAY);
    if (!s_disp.initialized || s_disp.in_frame) {
        (void)xSemaphoreGive(s_frame_mtx);
        return ESP_ERR_INVALID_STATE;
    }

    const esp_err_t err = apply_orient_locked(orient);
    (void)xSemaphoreGive(s_frame_mtx);
    return err;
}

af_orient_e af_display_get_orient(void)
{
    if (s_frame_mtx == NULL) {
        return AF_ORIENT_DEFAULT;
    }

    (void)xSemaphoreTake(s_frame_mtx, portMAX_DELAY);
    const af_orient_e orient = s_disp.initialized ? s_disp.orient : AF_ORIENT_DEFAULT;
    (void)xSemaphoreGive(s_frame_mtx);
    return orient;
}

esp_err_t af_display_get_stats(af_display_stats_t *out_stats)
{
    if (out_stats == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_frame_mtx == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    (void)xSemaphoreTake(s_frame_mtx, portMAX_DELAY);
    if (!s_disp.initialized) {
        (void)xSemaphoreGive(s_frame_mtx);
        return ESP_ERR_INVALID_STATE;
    }
    *out_stats = s_disp.stats;
    out_stats->dma_inflight = s_disp.dma_inflight;
    (void)xSemaphoreGive(s_frame_mtx);
    return ESP_OK;
}
