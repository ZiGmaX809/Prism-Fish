/**
 * @file af_ble.h
 * @brief 可选编译的 BLE（NimBLE）控制模块对外接口（实现见 af_ble.c）。
 *
 * 编译开关在 menuconfig：Prism Fish Configuration → "Enable BLE control (NimBLE)"。
 * 关闭时本头文件提供同名的空操作内联桩函数，上层代码无需 #if 判断即可统一调用。
 *
 * 与 af_wifi 采用相同的解耦模型：
 *   - NimBLE Host 任务：解析手机小程序写入的指令（af_ble_cmd.c）→ 往命令队列塞 af_ble_cmd_t
 *   - 主循环（30 FPS）：每帧 af_ble_pop_cmd() 排空队列并执行，每帧 af_ble_publish_stats()
 *     发布最新快照（单写者 + 自旋锁拷贝）；已订阅连接时自动通过 Notify 推送。
 *   - 鱼群列表不放进状态 JSON（8 条鱼会让长度超过 iPhone 的 MTU），而是在鱼群名单
 *     发生变化时，通过同一个 STATE 特征额外推一条 {"fsh":[...]} 消息。
 */

#ifndef AF_BLE_H
#define AF_BLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 鱼群列表最多条数。必须等于引擎的 ascii_ocean::kMaxFish（main.cpp 里有静态断言把关） */
#define AF_BLE_FISH_LIST_MAX 8u
/** 卜卜乐园同屏最多吉祥物数。必须等于 bubu_scene::kMaxMascots */
#define AF_BLE_BUBU_LIST_MAX 5u

/** 主循环可执行的 BLE 指令类型 */
typedef enum {
    AF_BLE_CMD_FEED        = 1, ///< 投喂鱼粮（对应引擎 drop_food_px）
    AF_BLE_CMD_SCENE       = 2, ///< 切换场景（0=鱼缸 ocean, 1=圣诞树 xmas, 2=卜卜乐园 bubu）
    AF_BLE_CMD_FIREWORK    = 3, ///< 发射烟花（对应圣诞树 launch_firework）
    AF_BLE_CMD_ADD_FISH    = 4, ///< 按稀有度随机抽一条鱼：鱼缸不满直接入缸，已满则等用户确认替换谁
    AF_BLE_CMD_KELP_GROWTH = 5, ///< 水草自动生长开关（对应引擎 set_kelp_growth）
    AF_BLE_CMD_KELP_TRIM   = 6, ///< 全部水草剪到指定高度（对应引擎 trim_kelp_all）
    AF_BLE_CMD_FISH_SWAP   = 7, ///< 满缸确认替换：放生 fish_id 那条，放入刚抽到的新鱼
    AF_BLE_CMD_FISH_DROP   = 8, ///< 放弃刚抽到但还没入缸的新鱼
    AF_BLE_CMD_BUBU_ADD    = 9, ///< 卜卜乐园：添加吉祥物（bubu_arg = 0..4）
    AF_BLE_CMD_BUBU_DEL    = 10, ///< 卜卜乐园：移除下标为 bubu_arg 的吉祥物
    AF_BLE_CMD_BUBU_MODE   = 11, ///< 卜卜乐园：设置常驻动作模式（0自动/1呼吸/2摇晃/3蹦跳）
    AF_BLE_CMD_BUBU_ACT    = 12, ///< 卜卜乐园：一键触发互动动作（1呼吸/2摇晃打call/3蹦跳）
    AF_BLE_CMD_BUBU_RESET  = 13, ///< 卜卜乐园：恢复出厂 5 位全家福
} af_ble_cmd_type_t;

/** 一条 BLE 指令 */
typedef struct {
    uint8_t type;         ///< @ref af_ble_cmd_type_t 之一
    int16_t x;            ///< 投喂/烟花横坐标（像素）；-1 = 随机位置
    int16_t y;            ///< 投喂点纵坐标（像素）；默认 18
    uint8_t count;        ///< 鱼粮粒数(1..10) 或 烟花连发数(1..5)
    uint8_t scene;        ///< AF_BLE_CMD_SCENE：0=鱼缸(ocean) 1=圣诞树(xmas) 2=卜卜乐园(bubu)
    uint8_t growth;       ///< AF_BLE_CMD_KELP_GROWTH：1=开 0=关
    uint8_t target_cells; ///< AF_BLE_CMD_KELP_TRIM：目标高度（格，0=默认 43 格）
    uint8_t bubu_arg;     ///< AF_BLE_CMD_BUBU_*：kind / idx / mode / act 参数
    uint32_t fish_id;     ///< AF_BLE_CMD_FISH_SWAP：要放生的鱼的入缸序号
} af_ble_cmd_t;

/** 鱼群列表里的一条鱼（给手机展示、供用户选择放生谁） */
typedef struct {
    uint32_t id;     ///< 入缸序号：同一次运行期内唯一，越晚入缸越大；重启后从 1 重新分配
    uint8_t  species; ///< 物种编号 0..11（ascii_ocean::SpeciesId）
    uint8_t  stage;   ///< 生长阶段：1=幼鱼 2=成鱼 3=长老
} af_ble_fish_item_t;

/** 状态快照（通过 BLE Read/Notify 下发） */
typedef struct {
    uint32_t tick;      ///< 当前场景累计帧数
    uint32_t frames;    ///< 显示驱动累计完成帧数
    uint32_t fish;      ///< 鱼数量
    uint32_t food;      ///< 鱼粮颗粒数
    uint32_t bubbles;   ///< 泡泡数量
    uint32_t particles; ///< 粒子数量
    uint32_t fireworks; ///< 当前活跃烟花数
    uint32_t heap_free; ///< 系统剩余堆内存（字节）
    uint32_t add_seq;   ///< 随机加鱼成功累计序号（递增触发 Notify 回传抽中结果）
    uint8_t  scene;     ///< 当前场景：0=鱼缸(ocean) 1=圣诞树(xmas)
    uint8_t  last_fish_id;       ///< 最近随机抽中的物种 ID (0..11)
    uint8_t  last_fish_rarity;   ///< 最近随机抽中的稀有度 (0=N 1=R 2=SR 3=SSR)
    uint8_t  last_fish_stage;    ///< 最近随机抽中的阶段 (1=幼 2=成 3=长老)
    uint8_t  last_fish_replaced; ///< 最近随机加鱼是否替换了最老的低稀有度鱼 (0/1)
    uint8_t  kelp_growth;        ///< 水草自动生长开关 (1=开 0=关)
    uint8_t  kelp_height;        ///< 水草平均高度（格，1 格 = 2px，满 106 格）
    uint8_t  fish_pending;       ///< 有一条抽中但还没入缸的新鱼，等手机确认放生谁 (0/1)
    uint8_t  fish_max;           ///< 鱼缸容量上限（条）
    uint8_t  fish_list_len;      ///< fish_list 里的有效条数（应与 fish 相同）
    uint32_t release_suggest;    ///< 鱼缸已满时建议放生的鱼的入缸序号（0 = 不需要放生）
    uint32_t fish_rev;           ///< 鱼群名单版本号：名单每变一次加 1，BLE 据此重发列表
    af_ble_fish_item_t fish_list[AF_BLE_FISH_LIST_MAX]; ///< 鱼群列表，按入缸先后
    uint8_t  bubu_mode;          ///< 卜卜乐园动作模式（0自动/1呼吸/2摇晃/3蹦跳）
    uint8_t  bubu_count;         ///< 卜卜乐园当前吉祥物数（1..5）
    uint8_t  bubu_list[AF_BLE_BUBU_LIST_MAX]; ///< 卜卜乐园吉祥物类型列表（0..4）
    uint32_t bubu_rev;           ///< 卜卜配置版本号：列表或模式每变一次加 1，BLE 据此推送 {"bb":...}
} af_ble_stats_t;

#if CONFIG_AF_BLE_ENABLE

/** @brief 初始化 NimBLE 外设并开始广播（断连自动重广播）。 */
esp_err_t af_ble_start(void);

/** @brief 主循环每帧调用：从队列取一条 BLE 指令；无指令返回 false。 */
bool af_ble_pop_cmd(af_ble_cmd_t *out);

/** @brief 主循环每帧调用：发布引擎状态快照并在需要时触发 Notify。 */
void af_ble_publish_stats(const af_ble_stats_t *stats);

/** @brief 请求尽快推送一次状态 Notify（例如执行完修剪/开关命令后让手机立刻刷新）。 */
void af_ble_request_notify(void);

/**
 * @brief 请求向手机重发一次鱼群列表。
 *        正常情况下名单一变就会自动推送；这个接口给"手机怀疑自己漏收了"兜底。
 */
void af_ble_request_fish_list(void);

/**
 * @brief 请求向手机重发一次卜卜乐园状态（模式 + 吉祥物列表）。
 */
void af_ble_request_bubu_state(void);

/** @return 当前是否有手机 BLE 连接。 */
bool af_ble_is_connected(void);

/** @return 当前 BLE 广播名（例如 "Prism-Fish-1A2B"）。 */
const char *af_ble_get_name(void);

/** @return 当前 BLE MAC 地址字符串（"AA:BB:CC:DD:EE:FF"）。 */
const char *af_ble_get_addr_str(void);

/** @return BLE notify 后台任务的剩余最小栈空间（字节）；未启动返回 0。 */
uint32_t af_ble_get_notify_stack_hwm(void);

#else /* 模块未启用：空操作内联桩 */

static inline esp_err_t af_ble_start(void) { return ESP_OK; }
static inline bool af_ble_pop_cmd(af_ble_cmd_t *out) { (void)out; return false; }
static inline void af_ble_publish_stats(const af_ble_stats_t *stats) { (void)stats; }
static inline void af_ble_request_notify(void) {}
static inline void af_ble_request_fish_list(void) {}
static inline void af_ble_request_bubu_state(void) {}
static inline bool af_ble_is_connected(void) { return false; }
static inline const char *af_ble_get_name(void) { return ""; }
static inline const char *af_ble_get_addr_str(void) { return ""; }
static inline uint32_t af_ble_get_notify_stack_hwm(void) { return 0U; }

#endif /* CONFIG_AF_BLE_ENABLE */

#ifdef __cplusplus
}
#endif

#endif /* AF_BLE_H */
