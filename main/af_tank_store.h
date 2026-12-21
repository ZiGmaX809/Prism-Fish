/**
 * @file af_tank_store.h
 * @brief 鱼缸存档：把"用户养出来的状态"写进 NVS，断电重启后原样恢复。
 *
 * 存两样东西（都在 NVS 命名空间 "af_cfg" 里，各占一个 blob 键）：
 *   - "fish"  ：鱼群名单 = 每条鱼的物种 + 生长阶段，按入缸先后排列
 *   - "kelp_h"：10 株水草各自的高度（格）
 *
 * 什么时候写：只在鱼群名单或水草高度**被用户改变**的时候（加鱼 / 放生 / 修剪），
 *   写入频率极低，不会磨损 Flash。水草的自然生长不写入 —— 重启后回到"上次修剪时
 *   的高度"，相当于撤销上次修剪之后长出来的部分。
 * 什么时候读：上电、引擎初始化完成后读一次。没有存档 = 出厂鱼群 + 出厂水草。
 *
 * 本模块只负责"字节 <-> NVS"，不认识 C++ 引擎；与引擎类型之间的互转由调用方
 * （main.cpp）完成。所有函数都用栈上的局部缓冲，没有共享可变状态，而 NVS 接口
 * 自带内部锁，因此可以在任意任务里直接调用。
 */

#ifndef AF_TANK_STORE_H
#define AF_TANK_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 鱼缸容量上限。必须等于引擎的 ascii_ocean::kMaxFish（main.cpp 里有静态断言把关） */
#define AF_TANK_FISH_MAX 8u
/** 水草株数。必须等于引擎的 ascii_ocean::kKelpColumns */
#define AF_TANK_KELP_COLS 10u
/** 水草最高格数（1 格 = 2px）：海床上方要留 8 格给鱼游动，与引擎的 max_cells 一致 */
#define AF_TANK_KELP_MAX_CELLS 106u
/** 物种总数（ascii_ocean::SpeciesId::kCount），合法物种编号为 0 .. AF_TANK_SPECIES_COUNT-1 */
#define AF_TANK_SPECIES_COUNT 13u

/** 一条需要在断电后保留的鱼：物种 + 生长阶段（位置、速度、动画帧都不保存） */
typedef struct {
    uint8_t species; ///< 物种编号 0..11（ascii_ocean::SpeciesId）
    uint8_t stage;   ///< 生长阶段：1=幼鱼 2=成鱼 3=长老（ascii_ocean::LifeStage）
} af_tank_fish_t;

/**
 * @brief 读取保存的鱼群名单。
 *
 * 存档不存在、格式版本对不上、长度不符或任一条目的物种/阶段越界时，一律返回 0
 * （调用方保留出厂鱼群），绝不把可疑数据放进鱼缸。
 *
 * @param out       输出缓冲
 * @param max_count 缓冲可容纳的条数
 * @return 读出的条数，按入缸先后排列；0 表示没有可用存档（调用方保留出厂鱼群）。
 *         存档条数多于缓冲（例如以后把鱼缸上限调小）时只返回入缸时间最新的
 *         max_count 条；当前调用方的缓冲正好等于上限，该分支只是防御性的。
 */
size_t af_tank_load_fish(af_tank_fish_t *out, size_t max_count);

/**
 * @brief 保存鱼群名单（整份覆盖）。
 * @return ESP_OK 成功；ESP_ERR_INVALID_ARG 表示参数为空、条数越界或含非法物种/阶段。
 */
esp_err_t af_tank_save_fish(const af_tank_fish_t *fish, size_t count);

/**
 * @brief 读取保存的水草高度。
 * @return true 表示读到了完整合法的 10 株高度（最多拷贝 max_count 个到 out_cells）；
 *         false 表示没有存档或存档无效，调用方保留出厂水草。
 */
bool af_tank_load_kelp(uint8_t *out_cells, size_t max_count);

/**
 * @brief 保存 10 株水草的当前高度（格，必须在 4..AF_TANK_KELP_MAX_CELLS 之间）。
 * @return ESP_OK 成功；ESP_ERR_INVALID_ARG 表示长度不是 10 或含越界高度。
 */
esp_err_t af_tank_save_kelp(const uint8_t *cells, size_t count);

/**
 * @brief 清空鱼缸存档（鱼群名单 + 水草高度），下次上电回到出厂状态。
 *        对应串口 `reset` 命令："恢复出厂鱼缸"。
 */
esp_err_t af_tank_erase(void);

#ifdef __cplusplus
}
#endif

#endif /* AF_TANK_STORE_H */
