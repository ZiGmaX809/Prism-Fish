/**
 * @file af_tank.cpp
 * @brief 鱼缸状态桥梁的实现（接口说明见 af_tank.h）。
 *
 * 这里的转换都是"定长数组逐条拷贝"，不分配堆内存；
 * 写 NVS 失败时由 af_tank_store 负责打日志，这里不重复报。
 */

#include "af_tank.h"

#include "esp_log.h"

namespace af_tank {

namespace {

const char* const TAG = "AF_TANK";

} // namespace

void save_fish(const ascii_ocean::AsciiOceanWorld& ocean) {
  ascii_ocean::FishSeed seeds[ascii_ocean::kMaxFish];
  const size_t n = ocean.export_fish(seeds, ascii_ocean::kMaxFish);
  if (n == 0u) {
    return; // 空鱼缸没有可保存的名单，保留上一次的存档
  }

  /* 引擎的枚举 -> 存档用的裸字节。export 已保证物种/阶段都在合法范围内 */
  af_tank_fish_t stored[AF_TANK_FISH_MAX]{};
  for (size_t i = 0u; i < n; ++i) {
    stored[i].species = static_cast<uint8_t>(seeds[i].species);
    stored[i].stage   = static_cast<uint8_t>(seeds[i].stage);
  }
  (void)af_tank_save_fish(stored, n);
}

void save_kelp(const ascii_ocean::AsciiOceanWorld& ocean) {
  uint8_t cells[ascii_ocean::kKelpColumns] = {};
  const size_t n = ocean.export_kelp_heights(cells, ascii_ocean::kKelpColumns);
  if (n != ascii_ocean::kKelpColumns) {
    return; // 没取全 10 株就不存，避免写出一份不完整的存档
  }
  (void)af_tank_save_kelp(cells, n);
}

void restore(ascii_ocean::AsciiOceanWorld& ocean) {
  af_tank_fish_t stored[AF_TANK_FISH_MAX] = {};
  const size_t n = af_tank_load_fish(stored, AF_TANK_FISH_MAX);
  if (n > 0u) {
    ascii_ocean::FishSeed seeds[ascii_ocean::kMaxFish];
    for (size_t i = 0u; i < n; ++i) {
      seeds[i].species = static_cast<ascii_ocean::SpeciesId>(stored[i].species);
      seeds[i].stage   = static_cast<ascii_ocean::LifeStage>(stored[i].stage);
    }
    const size_t restored = ocean.restore_fish(seeds, n);
    ESP_LOGI(TAG, "restored %u fish from NVS", static_cast<unsigned>(restored));
  }

  uint8_t cells[ascii_ocean::kKelpColumns] = {};
  if (af_tank_load_kelp(cells, ascii_ocean::kKelpColumns)) {
    const size_t n_kelp = ocean.restore_kelp_heights(cells, ascii_ocean::kKelpColumns);
    ESP_LOGI(TAG, "restored %u kelp stalks from NVS", static_cast<unsigned>(n_kelp));
  }
}

void erase(void) {
  (void)af_tank_erase();
}

void fill_ble_fish_list(const ascii_ocean::AsciiOceanWorld& ocean, af_ble_stats_t* stats) {
  if (stats == nullptr) {
    return;
  }
  ascii_ocean::FishInfo list[ascii_ocean::kMaxFish];
  const size_t n = ocean.list_fish(list, AF_BLE_FISH_LIST_MAX);
  for (size_t i = 0u; i < n; ++i) {
    stats->fish_list[i].id      = list[i].id;
    stats->fish_list[i].species = static_cast<uint8_t>(list[i].species);
    stats->fish_list[i].stage   = static_cast<uint8_t>(list[i].stage);
  }
  stats->fish_list_len = static_cast<uint8_t>(n);
}

} // namespace af_tank
