/**
 * @file af_tank.h
 * @brief 鱼缸状态桥梁：在"模拟引擎（C++）"与"NVS 存档 / BLE 状态快照"之间转换数据。
 *
 * 三个模块各管一段，互不认识对方的类型：
 *   - ascii_ocean 引擎：鱼群名单用 C++ 枚举（FishSeed / FishInfo）
 *   - af_tank_store    ：NVS 存档用纯 C 的 af_tank_fish_t（字节数组）
 *   - af_ble           ：给手机的状态快照用 af_ble_fish_item_t
 * 本文件负责它们之间的来回拷贝与类型转换，main.cpp 只调用这里的几个函数。
 *
 * 线程模型：所有函数都只是"读/写引擎对象 + 调 NVS"，必须在主循环（渲染任务）里调用，
 * 与引擎的 step_frame() 天然互斥，不需要额外加锁。
 */

#ifndef AF_TANK_H
#define AF_TANK_H

#include <cstddef>

#include "af_ble.h"
#include "af_tank_store.h"
#include "ascii_ocean/ocean_world.hpp"

namespace af_tank {

/* 三处容量常量必须一致，否则鱼群名单 / 列表会被悄悄截断。编译期把关 */
static_assert(AF_TANK_FISH_MAX == ascii_ocean::kMaxFish,
              "af_tank_store fish capacity must match the engine");
static_assert(AF_BLE_FISH_LIST_MAX == ascii_ocean::kMaxFish,
              "af_ble fish list capacity must match the engine");
static_assert(AF_TANK_KELP_COLS == ascii_ocean::kKelpColumns,
              "af_tank_store kelp column count must match the engine");

/** @brief 把当前鱼群名单写入 NVS（加鱼 / 放生 / 确认替换之后调用）。 */
void save_fish(const ascii_ocean::AsciiOceanWorld& ocean);

/** @brief 把 10 株水草的当前高度写入 NVS（修剪之后调用）。 */
void save_kelp(const ascii_ocean::AsciiOceanWorld& ocean);

/**
 * @brief 上电时恢复鱼缸存档：先恢复鱼群名单，再恢复水草高度。
 *        没有存档（或存档无效）时什么都不改，保持出厂鱼群与出厂水草。
 */
void restore(ascii_ocean::AsciiOceanWorld& ocean);

/** @brief 清空鱼缸存档，下次上电回到出厂状态。 */
void erase(void);

/** @brief 把引擎的鱼群列表填进 BLE 状态快照，供手机展示。 */
void fill_ble_fish_list(const ascii_ocean::AsciiOceanWorld& ocean, af_ble_stats_t* stats);

} // namespace af_tank

#endif /* AF_TANK_H */
