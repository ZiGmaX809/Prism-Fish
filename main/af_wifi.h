/**
 * @file af_wifi.h
 * @brief 可选编译的 WiFi STA + Web 投喂 API 模块对外接口（实现见 af_wifi.c）。
 *
 * 编译开关在 menuconfig：Prism Fish Configuration → "Enable WiFi and web feed API"。
 * 关闭时本头文件提供同名的空操作内联桩函数，上层代码无需任何 #if 判断即可统一调用。
 *
 * 线程模型（为什么不是 HTTP 线程直接操作引擎）：
 *   HTTP 服务运行在它自己的任务里，而海洋引擎 s_ocean 的所有成员只在
 *   ocean_task 主循环里被读写。若 HTTP 处理函数直接调用引擎接口，会与
 *   step_frame()/render_frame() 产生数据竞争。因此本模块采用"命令队列"解耦：
 *   - HTTP 线程：解析请求 → 往队列塞一条 af_web_cmd_t（塞不下立刻回 503）
 *   - 主循环：每帧 af_web_pop_cmd() 排空队列并执行（最坏延迟一帧 ≈ 33ms，无感）
 *   状态统计则相反：主循环每帧 af_web_publish_stats() 发布快照（单写者），
 *   HTTP 线程读取快照，读侧内部用自旋锁临界区拷贝，避免撕裂读。
 */

#ifndef AF_WIFI_H
#define AF_WIFI_H

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ========================================================================== */
/* 命令与状态的数据结构（无论模块是否编译都可用，供 main.cpp 统一调用）          */
/* ========================================================================== */

/** 主循环可执行的 Web 指令类型；以后要加 poke/spawn 等只需在此扩一枚举值 */
typedef enum {
    AF_WEB_CMD_FEED  = 1, ///< 投喂鱼粮（对应引擎 drop_food_px）
    AF_WEB_CMD_SCENE = 2, ///< 切换场景（鱼缸/圣诞树；对应 main.cpp 的 set_scene）
} af_web_cmd_type_t;

/** 一条 Web 指令；字段语义与串口 CLI 的命令一致 */
typedef struct {
    uint8_t type;  ///< @ref af_web_cmd_type_t 之一
    int16_t x;     ///< 投喂点横坐标（像素）；-1 = 水面随机位置
    int16_t y;     ///< 投喂点纵坐标（像素）；随 x 的默认值 -1 一起取水面高度
    uint8_t count; ///< 鱼粮粒数（HTTP 侧已夹取到 1..10）
    uint8_t scene; ///< AF_WEB_CMD_SCENE：0=鱼缸(ocean) 1=圣诞树(xmas)
} af_web_cmd_t;

/** /api/status 返回的状态快照；全部 4 字节对齐字段，跨任务读取天然原子 */
typedef struct {
    uint32_t tick;      ///< 引擎累计帧数（仿真节拍）
    uint32_t frames;    ///< 显示驱动累计完成帧数
    uint32_t fish;      ///< 当前鱼的数量
    uint32_t food;      ///< 当前鱼粮颗粒数
    uint32_t bubbles;   ///< 当前泡泡数量
    uint32_t particles; ///< 当前粒子（水花/碎叶/munch 浮字）数量
    uint32_t heap_free; ///< 系统剩余堆内存（字节）
    uint8_t  scene;     ///< 当前场景：0=鱼缸(ocean) 1=圣诞树(xmas)
} af_web_stats_t;

/* ========================================================================== */
/* 对外 API                                                                   */
/* ========================================================================== */

#if CONFIG_AF_WIFI_ENABLE

/**
 * @brief 启动 WiFi 协议栈；NVS/menuconfig 里有凭据则连网拉起 Web 服务。
 *
 * 凭据读取优先级：NVS（串口 wifi 命令或网页 POST /api/wifi 写入）>
 * menuconfig 编译期值。两处都没有 → 自动进入配网模式：开热点
 * "Prism-Fish-Setup"，手机连接后自动弹出配网页（扫描选 SSID + 输密码）。
 * 拿到 IP 后可通过 http://prism-fish.local 访问（mDNS）；STA 连续失败
 * 5 次会自动重开配网热点。
 *
 * @return ESP_OK 成功启动（含进入配网模式的正常状态）。
 * @return 其它 esp_err_t：WiFi 初始化失败（板子仍正常运行，仅无 Web 功能）。
 */
esp_err_t af_wifi_start(void);

/** @brief 主循环每帧调用：从队列取一条 Web 指令；无指令返回 false。 */
bool af_web_pop_cmd(af_web_cmd_t *out);

/** @brief 主循环每帧调用：发布引擎/显示状态快照，供 /api/status 读取。 */
void af_web_publish_stats(const af_web_stats_t *stats);

/**
 * @brief 设置 WiFi 凭据：校验 → 存 NVS → 立即应用并连接（免烧录配置入口）。
 *
 * 由串口 `wifi <ssid> [password]` 与网页 POST /api/wifi 共同调用；
 * 处于配网模式时会先关热点再连接。
 * @return ESP_OK 已保存并开始连接（连接结果异步，看串口日志）。
 * @return ESP_ERR_INVALID_SIZE SSID 不是 1..32 字节，或密码不是空/8..64 字符。
 */
esp_err_t af_wifi_set_credentials(const char *ssid, const char *pass);

/** @brief 清除 NVS 凭据并关闭射频（串口 `wifi off`；配网热点保持运行）。 */
esp_err_t af_wifi_clear_credentials(void);

/** @return 当前配置/连接的 SSID；未配置返回空串。 */
const char *af_wifi_get_ssid_str(void);

/** @return 是否已拿到 IP（联网中）。 */
bool af_wifi_is_connected(void);

/** @return 是否处于配网热点模式（等待用户网页/串口配置凭据）。 */
bool af_wifi_in_setup(void);

/** @return 当前 STA IP 字符串（静态存储，勿释放）；未联网返回空串。 */
const char *af_web_get_ip_str(void);

#else /* 模块未启用：全部替换为空操作桩，调用方代码零改动 */

static inline esp_err_t af_wifi_start(void) { return ESP_OK; }
static inline bool af_web_pop_cmd(af_web_cmd_t *out) { (void)out; return false; }
static inline void af_web_publish_stats(const af_web_stats_t *s) { (void)s; }
static inline esp_err_t af_wifi_set_credentials(const char *s, const char *p)
{
    (void)s; (void)p; return ESP_ERR_NOT_SUPPORTED;
}
static inline esp_err_t af_wifi_clear_credentials(void) { return ESP_OK; }
static inline const char *af_wifi_get_ssid_str(void) { return ""; }
static inline bool af_wifi_is_connected(void) { return false; }
static inline bool af_wifi_in_setup(void) { return false; }
static inline const char *af_web_get_ip_str(void) { return ""; }

#endif /* CONFIG_AF_WIFI_ENABLE */

#ifdef __cplusplus
}
#endif

#endif /* AF_WIFI_H */
