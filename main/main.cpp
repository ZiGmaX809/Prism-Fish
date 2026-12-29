/**
 * @file main.cpp
 * @brief Entry point, 30 FPS scene loop (ocean / christmas tree), NVS persistence, serial CLI.
 */

#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "af_ble.h"
#include "af_board.h"
#include "af_display.h"
#include "af_tank.h"
#include "af_wifi.h"
#include "ascii_ocean/ocean_world.hpp"
#include "bubu_scene/bubu_scene.hpp"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include "xmas_scene/xmas_scene.hpp"

#if defined(CONFIG_AF_DEBUG_SERIAL) && (CONFIG_AF_DEBUG_SERIAL == 1)
#define AF_DEBUG_SERIAL 1
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#else
#define AF_DEBUG_SERIAL 0
#endif

namespace {

static const char *const TAG = "AF_MAIN";

constexpr uint32_t kTaskStackBytes  = 8192U;
constexpr UBaseType_t kTaskPriority = 4U;
constexpr uint32_t kFramePeriodMs   = 33U; // ~30 FPS

/** 显示场景：0 = ASCII 海洋鱼缸，1 = 圣诞树动画，2 = 卜卜乐园（存 NVS 断电记忆） */
enum class AfScene : uint8_t {
  kOcean = 0,
  kXmas  = 1,
  kBubu  = 2,
};

static_assert(AF_BLE_BUBU_LIST_MAX == bubu_scene::kMaxMascots,
              "af_ble bubu list capacity must match bubu_scene::kMaxMascots");

static StackType_t                  s_task_stack[kTaskStackBytes];
static StaticTask_t                 s_task_tcb;
static ascii_ocean::AsciiOceanWorld s_ocean;
static xmas_scene::XmasScene        s_xmas;
static bubu_scene::BubuScene        s_bubu;
static AfScene                      s_scene              = AfScene::kOcean;
static bool                         s_force_full_next    = true;
static uint32_t                     s_bubu_rev           = 1u;
static uint32_t                     s_add_seq            = 0u;
static uint8_t                      s_last_fish_id       = 0u;
static uint8_t                      s_last_fish_rarity   = 0u;
static uint8_t                      s_last_fish_stage    = 2u;
static uint8_t                      s_last_fish_replaced = 0u;

/* ========================================================================== */
/* NVS Persistence (orientation + scene + kelp growth)                        */
/* ========================================================================== */

af_orient_e load_saved_orient() {
  nvs_handle_t h = 0;
  if (nvs_open("af_cfg", NVS_READONLY, &h) != ESP_OK) {
    return AF_ORIENT_DEFAULT;
  }
  uint8_t val = static_cast<uint8_t>(AF_ORIENT_DEFAULT);
  const esp_err_t err = nvs_get_u8(h, "orient", &val);
  nvs_close(h);
  if (err == ESP_OK && val < static_cast<uint8_t>(AF_ORIENT_COUNT)) {
    return static_cast<af_orient_e>(val);
  }
  return AF_ORIENT_DEFAULT;
}

void save_orient(af_orient_e orient) {
  nvs_handle_t h = 0;
  if (nvs_open("af_cfg", NVS_READWRITE, &h) != ESP_OK) return;
  if (nvs_set_u8(h, "orient", static_cast<uint8_t>(orient)) == ESP_OK) {
    (void)nvs_commit(h);
  }
  nvs_close(h);
}

AfScene load_saved_scene() {
  nvs_handle_t h = 0;
  if (nvs_open("af_cfg", NVS_READONLY, &h) != ESP_OK) {
    return AfScene::kOcean;
  }
  uint8_t val = 0u;
  const esp_err_t err = nvs_get_u8(h, "scene", &val);
  nvs_close(h);
  if (err == ESP_OK) {
    if (val == 1u) return AfScene::kXmas;
    if (val == 2u) return AfScene::kBubu;
  }
  return AfScene::kOcean;
}

void save_scene(AfScene scene) {
  nvs_handle_t h = 0;
  if (nvs_open("af_cfg", NVS_READWRITE, &h) != ESP_OK) return;
  if (nvs_set_u8(h, "scene", static_cast<uint8_t>(scene)) == ESP_OK) {
    (void)nvs_commit(h);
  }
  nvs_close(h);
}

/** 卜卜乐园存档格式：[ver=0x01][mode(0..3)][count(1..5)][kind0..kindN-1] */
constexpr uint8_t kBubuCfgVer = 0x01u;

void save_bubu_cfg() {
  uint8_t kinds[bubu_scene::kMaxMascots]{};
  const size_t n = s_bubu.copy_roster(kinds, bubu_scene::kMaxMascots);
  if (n == 0u || n > bubu_scene::kMaxMascots) return;
  uint8_t blob[3u + bubu_scene::kMaxMascots]{};
  blob[0] = kBubuCfgVer;
  blob[1] = static_cast<uint8_t>(s_bubu.mode());
  blob[2] = static_cast<uint8_t>(n);
  for (size_t i = 0u; i < n; ++i) {
    blob[3u + i] = kinds[i];
  }
  nvs_handle_t h = 0;
  if (nvs_open("af_cfg", NVS_READWRITE, &h) != ESP_OK) return;
  if (nvs_set_blob(h, "bubu_cfg", blob, 3u + n) == ESP_OK) {
    (void)nvs_commit(h);
  }
  nvs_close(h);
}

void load_saved_bubu_cfg() {
  nvs_handle_t h = 0;
  if (nvs_open("af_cfg", NVS_READONLY, &h) != ESP_OK) return;
  uint8_t blob[3u + bubu_scene::kMaxMascots]{};
  size_t len = sizeof(blob);
  const esp_err_t err = nvs_get_blob(h, "bubu_cfg", blob, &len);
  nvs_close(h);
  if (err != ESP_OK || len < 4u || blob[0] != kBubuCfgVer) return;
  const uint8_t mode = blob[1];
  const uint8_t cnt  = blob[2];
  if (mode >= static_cast<uint8_t>(bubu_scene::ActionMode::kCount)) return;
  if (cnt == 0u || cnt > bubu_scene::kMaxMascots || len != static_cast<size_t>(3u + cnt)) return;
  if (s_bubu.set_roster(&blob[3], cnt)) {
    s_bubu.set_mode(static_cast<bubu_scene::ActionMode>(mode));
  }
}

void on_bubu_cfg_changed() {
  save_bubu_cfg();
  ++s_bubu_rev;
  af_ble_request_notify();
}

const char* scene_name(AfScene sc) {
  if (sc == AfScene::kXmas) return "xmas";
  if (sc == AfScene::kBubu) return "bubu";
  return "ocean";
}

AfScene scene_from_u8(uint8_t v) {
  if (v == 1u) return AfScene::kXmas;
  if (v == 2u) return AfScene::kBubu;
  return AfScene::kOcean;
}

/** 默认水草修剪目标高度（格，1 格 = 2px）；出厂平均约 42 格，43 略低于一半水深 */
constexpr uint8_t kKelpTrimDefaultCells = 43U;

bool load_saved_kelp_growth() {
  nvs_handle_t h = 0;
  if (nvs_open("af_cfg", NVS_READONLY, &h) != ESP_OK) {
    return true; ///< 没存过 = 默认开启生长
  }
  uint8_t val = 1u;
  const esp_err_t err = nvs_get_u8(h, "kelp_grow", &val);
  nvs_close(h);
  return (err == ESP_OK) ? (val != 0u) : true;
}

void save_kelp_growth(bool enabled) {
  nvs_handle_t h = 0;
  if (nvs_open("af_cfg", NVS_READWRITE, &h) != ESP_OK) return;
  if (nvs_set_u8(h, "kelp_grow", enabled ? 1u : 0u) == ESP_OK) {
    (void)nvs_commit(h);
  }
  nvs_close(h);
}

/** 水草生长开关统一入口（BLE / 串口共用）：落到引擎 + 存 NVS + 通知手机刷新 */
void set_kelp_growth(bool enabled) {
  s_ocean.set_kelp_growth(enabled);
  save_kelp_growth(enabled);
  af_ble_request_notify();
}

/** 切换场景（串口/BLE/网页共用入口）：存 NVS + 下一帧强制整帧重画 + 通知手机刷新 */
void set_scene(AfScene scene) {
  if (scene == s_scene) return;
  s_scene = scene;
  save_scene(scene);
  s_force_full_next = true; ///< 整屏重绘，切得干脆（无残影）
  af_ble_request_notify();
}

/* ========================================================================== */
/* 鱼群管理：抽鱼 / 满缸确认替换 / 断电记忆                                   */
/* ========================================================================== */

/** 一条"抽中了但还没入缸"的新鱼。
 *  鱼缸已满时不擅自替换，把新鱼挂在这里等用户在小程序里选好放生谁；
 *  再次抽鱼会用新结果覆盖它，断电重启则作废（它还没进鱼缸，所以不进存档） */
struct PendingFish {
  bool                           valid = false;
  ascii_ocean::RandomSpawnResult draw{};
};
static PendingFish s_pending_fish;
/** 鱼群名单版本号：名单每变一次加 1。BLE 发现它变了就给手机重发一份列表 */
static uint32_t s_fish_rev = 1u;

/** 鱼群名单变了之后要做的两件事：写存档（断电不丢）+ 让 BLE 重发列表 */
void on_fish_roster_changed() {
  af_tank::save_fish(s_ocean);
  ++s_fish_rev;
}

/**
 * 加一条随机鱼（手机小程序与串口 addfish 共用同一个入口，行为完全一致）。
 * 鱼缸不满：直接入缸。已满：新鱼先挂起，等用户确认放生谁（见 apply_fish_swap）。
 */
void add_random_fish() {
  const auto draw = s_ocean.draw_random_fish();
  if (!draw.ok) {
    return;
  }
  s_pending_fish = PendingFish{}; // 新的一抽覆盖上一条还没处理的新鱼
  if (draw.pool_full) {
    s_pending_fish = PendingFish{true, draw};
  } else if (s_ocean.add_fish(draw.species, draw.stage)) {
    on_fish_roster_changed();
  }

  /* 把抽鱼结果放进状态快照（as/lf/lr/ls），小程序看到 as 递增就知道有结果了 */
  ++s_add_seq;
  s_last_fish_id       = static_cast<uint8_t>(draw.species);
  s_last_fish_rarity   = static_cast<uint8_t>(draw.rarity);
  s_last_fish_stage    = static_cast<uint8_t>(draw.stage);
  s_last_fish_replaced = 0u;
  af_ble_request_notify();
}

/**
 * 用户确认替换：放生入缸序号为 old_id 的鱼，把挂起的新鱼放进去。
 * @return true 替换成功；false 表示没有等待中的新鱼，或序号无效 —— 此时一切保持原样，
 *               小程序会因为"仍有待确认的新鱼"而重新询问。
 */
bool apply_fish_swap(uint32_t old_id) {
  if (!s_pending_fish.valid) {
    return false;
  }
  const auto draw = s_pending_fish.draw;
  if (!s_ocean.release_fish(old_id)) {
    ESP_LOGW(TAG, "fish swap ignored: no fish with id %" PRIu32, old_id);
    return false; // 新鱼继续挂着，等用户重新选
  }
  s_pending_fish = PendingFish{};
  if (s_ocean.add_fish(draw.species, draw.stage)) {
    s_last_fish_replaced = 1u;
    on_fish_roster_changed();
  } else {
    /* 刚放生一条，理论上必有空位；真走到这里说明抽取结果异常，记日志即可 */
    ESP_LOGE(TAG, "fish swap: failed to add the pending fish");
  }
  af_ble_request_notify();
  return true;
}

/** 用户放弃新鱼：直接丢弃，鱼缸不变（这次抽鱼机会作废，不退还冷却） */
void drop_pending_fish() {
  if (!s_pending_fish.valid) return;
  s_pending_fish = PendingFish{};
  af_ble_request_notify();
}

/**
 * 鱼缸刚腾出了空位（例如用户在串口上手动 release 了一条）：
 * 如果还有一条抽中了但没入缸的新鱼挂着，就直接放它进来——
 * 用户已经亲手腾好了位置，不必再让他在手机上确认一遍"放生谁"。
 */
void flush_pending_if_room() {
  if (!s_pending_fish.valid || s_ocean.is_full()) {
    return;
  }
  const auto draw = s_pending_fish.draw;
  if (s_ocean.add_fish(draw.species, draw.stage)) {
    s_pending_fish = PendingFish{};
    on_fish_roster_changed();
    af_ble_request_notify();
  }
}

/* ========================================================================== */
/* Strip DMA Submission Callback                                              */
/* ========================================================================== */

bool on_strip_ready(int32_t /*strip_idx*/, int32_t x0_px, int32_t y0_px,
                    int32_t w_px, int32_t h_px, const uint16_t* pixels,
                    void* /*user*/) {
  /* 返回 false 让引擎立刻中止本帧：提交失败意味着上一条 DMA 还没回收完
     （缓冲仍被 DMA 占用）或驱动报错，继续往乒乓缓冲里写只会撕裂画面 */
  return af_display_submit_strip(static_cast<uint16_t>(x0_px),
                                 static_cast<uint16_t>(y0_px),
                                 static_cast<uint16_t>(w_px),
                                 static_cast<uint16_t>(h_px),
                                 pixels) == ESP_OK;
}

/* ========================================================================== */
/* Optional Interactive USB Serial JTAG Demo Console                          */
/* ========================================================================== */

#if AF_DEBUG_SERIAL

constexpr size_t kCliLineMax = 96U;
static char   s_cli_line[kCliLineMax];
static size_t s_cli_len = 0U;
static bool   s_usj_ready = false;

void init_serial_cli() {
  if (s_usj_ready) return;
  if (!usb_serial_jtag_is_driver_installed()) {
    usb_serial_jtag_driver_config_t cfg = {
        .tx_buffer_size = 1024U,
        .rx_buffer_size = 256U,
    };
    if (usb_serial_jtag_driver_install(&cfg) != ESP_OK) return;
  }
  /* 用非阻塞 vfs 而不是 use_driver()：阻塞模式下 TX 环形缓冲（1KB）一旦写满
     （主机休眠/挂起/没人读串口），每个字符最长重试 50ms，一条日志就能把渲染
     循环卡住数秒；非阻塞模式整个写调用最多忙等 50ms 后直接丢弃输出，
     且主机未连接时 vfs 写直接跳过 —— 挂机设备绝不因串口对端而冻结。
     CLI 的接收走 usb_serial_jtag_read_bytes（驱动），不受此切换影响 */
  usb_serial_jtag_vfs_use_nonblocking();
  usb_serial_jtag_vfs_set_tx_line_endings(ESP_LINE_ENDINGS_CRLF);
  s_usj_ready = true;
}

void print_help() {
  std::printf(
      "\n--- prism-fish Interactive Console ---\n"
      "  help                  Show this command list\n"
      "  feed [x] [y]          Drop ASCII food pellets (*)\n"
      "  poke [x] [y]          Poke water and startle fish\n"
      "  trim [x] [y] [r]      Trim swaying ASCII kelp (height saved to NVS)\n"
      "  trimall [4..106]      Trim ALL kelp to height in cells (default 43)\n"
      "  kelp [on|off]         Toggle kelp auto-growth (saved to NVS)\n"
      "  spawn <0..11> [1..3]  Spawn fish (0..11, stage 1..3), saved to NVS\n"
      "  addfish               Draw a random fish: add it, or hold it if tank is full\n"
      "  fish                  List the fish (by age, id = tank sequence no.)\n"
      "  swap <id>             Tank full: release fish <id>, add the pending fish\n"
      "  dropfish              Give up the pending fish (tank unchanged)\n"
      "  release <id>          Release one fish by id\n"
      "  orient <0..7>         Set & save prism orientation (3=normal default)\n"
      "  scene [ocean|xmas|bubu] Switch scene & save to NVS (no arg = show current)\n"
      "  firework [x] [n]      Launch fireworks in xmas scene (n=1..5)\n"
      "  bubu [add|del|mode|act|reset] Manage Bubu Park mascots & actions\n"
      "  ble                   Show BLE advertising name, address & connection state\n"
      "  wifi                  Show WiFi status\n"
      "  wifi <ssid> [pass]    Set WiFi (saved to NVS, connects at once, no reflash)\n"
      "  wifi off              Clear WiFi credentials and turn radio off\n"
      "  ip                    Show web feed URL (WiFi)\n"
      "  pause                 Toggle simulation pause\n"
      "  reset                 Reset ocean to factory fish & kelp (erases tank save)\n"
      "  stats                 Print frame timing, entities & free heap\n\n");
}

void handle_cli_command(char* line) {
  char* argv[6]{};
  int argc = 0;
  char* tok = std::strtok(line, " \t\r\n");
  while (tok != nullptr && argc < 6) {
    argv[argc++] = tok;
    tok = std::strtok(nullptr, " \t\r\n");
  }
  if (argc == 0) return;

  if (std::strcmp(argv[0], "help") == 0 || std::strcmp(argv[0], "?") == 0) {
    print_help();
  } else if (std::strcmp(argv[0], "feed") == 0) {
    const int32_t x = (argc >= 2) ? static_cast<int32_t>(std::atoi(argv[1])) : -1;
    const int32_t y = (argc >= 3) ? static_cast<int32_t>(std::atoi(argv[2])) : 18;
    const uint8_t n = s_ocean.drop_food_px(x, y, 3u);
    std::printf("Dropped %" PRIu8 " food pellets\n", n);
  } else if (std::strcmp(argv[0], "poke") == 0) {
    const int32_t x = (argc >= 2) ? static_cast<int32_t>(std::atoi(argv[1])) : 120;
    const int32_t y = (argc >= 3) ? static_cast<int32_t>(std::atoi(argv[2])) : 120;
    s_ocean.poke_water_px(x, y, 56);
    std::printf("Poked water at (%" PRId32 ", %" PRId32 ")\n", x, y);
  } else if (std::strcmp(argv[0], "trim") == 0) {
    const int32_t x = (argc >= 2) ? static_cast<int32_t>(std::atoi(argv[1])) : 120;
    const int32_t y = (argc >= 3) ? static_cast<int32_t>(std::atoi(argv[2])) : 170;
    const int32_t r = (argc >= 4) ? static_cast<int32_t>(std::atoi(argv[3])) : 8;
    const int32_t cut = s_ocean.trim_kelp_px(x, y, r);
    std::printf("Trimmed %" PRId32 " kelp cells\n", cut);
    af_tank::save_kelp(s_ocean); // 修剪造型断电记忆
    af_ble_request_notify();
  } else if (std::strcmp(argv[0], "trimall") == 0 || std::strcmp(argv[0], "ktrim") == 0) {
    /* 全部水草剪到指定高度：trimall [格数]，缺省 43 格（约出厂平均高度） */
    int cells = (argc >= 2) ? std::atoi(argv[1]) : kKelpTrimDefaultCells;
    if (cells < 4)   cells = 4;
    if (cells > 106) cells = 106;
    const int32_t cut = s_ocean.trim_kelp_all(static_cast<uint8_t>(cells));
    std::printf("Trimmed all kelp to %d cells (-%" PRId32 ")\n", cells, cut);
    af_tank::save_kelp(s_ocean); // 修剪造型断电记忆
    af_ble_request_notify();
  } else if (std::strcmp(argv[0], "kelp") == 0) {
    /* 水草自动生长开关：kelp / kelp on / kelp off（状态存 NVS，重启保持） */
    if (argc >= 2) {
      if (std::strcmp(argv[1], "on") == 0 || std::strcmp(argv[1], "1") == 0) {
        set_kelp_growth(true);
      } else if (std::strcmp(argv[1], "off") == 0 || std::strcmp(argv[1], "0") == 0) {
        set_kelp_growth(false);
      } else {
        std::printf("Usage: kelp [on|off]\n");
        return;
      }
    }
    std::printf("Kelp growth=%s avg=%u/106 cells\n",
                s_ocean.kelp_growth_enabled() ? "on" : "off",
                s_ocean.kelp_avg_cells());
  } else if (std::strcmp(argv[0], "spawn") == 0) {
    const int sp_i = (argc >= 2) ? std::atoi(argv[1]) : 1;
    const int st_i = (argc >= 3) ? std::atoi(argv[2]) : 2;
    if (sp_i < 0 || sp_i >= static_cast<int>(ascii_ocean::SpeciesId::kCount)) {
      std::printf("Invalid species (0..%d)\n",
                  static_cast<int>(ascii_ocean::SpeciesId::kCount) - 1);
      return;
    }
    const auto sp = static_cast<ascii_ocean::SpeciesId>(sp_i);
    const auto st = static_cast<ascii_ocean::LifeStage>(
        ascii_ocean::clamp_i32(st_i, 1, 3));
    const bool ok = s_ocean.spawn_fish(sp, st);
    const auto meta = ascii_ocean::species_meta(sp);
    std::printf("%s %s [%s] stage=%d%s\n",
                ok ? "Spawned" : "Fish pool full:",
                meta.name, ascii_ocean::rarity_name(meta.rarity), st_i,
                ok ? " (saved to NVS)" : "");
    if (ok) {
      on_fish_roster_changed();
    }
  } else if (std::strcmp(argv[0], "addfish") == 0) {
    /* 与手机小程序同一个入口：不满直接入缸；已满则挂起，等 swap / dropfish 决定 */
    add_random_fish();
    const auto meta =
        ascii_ocean::species_meta(static_cast<ascii_ocean::SpeciesId>(s_last_fish_id));
    std::printf("Added #%u: %s [%s] stage=%u%s (total=%" PRIu8 ")\n",
                static_cast<unsigned>(s_add_seq),
                meta.name, ascii_ocean::rarity_name(
                    static_cast<ascii_ocean::Rarity>(s_last_fish_rarity)),
                static_cast<unsigned>(s_last_fish_stage),
                s_pending_fish.valid ? " (tank FULL, held: use swap <id> | dropfish)" : "",
                s_ocean.stats().fish_count);
  } else if (std::strcmp(argv[0], "fish") == 0) {
    /* 鱼群列表：按入缸先后，id 是入缸序号（swap / release 用它指定是哪一条） */
    ascii_ocean::FishInfo list[ascii_ocean::kMaxFish];
    const size_t n = s_ocean.list_fish(list, ascii_ocean::kMaxFish);
    const uint32_t suggest =
        s_pending_fish.valid ? s_ocean.suggested_release_id() : 0u;
    std::printf("Fish %u/%u (oldest first):\n",
                static_cast<unsigned>(n),
                static_cast<unsigned>(ascii_ocean::kMaxFish));
    for (size_t i = 0u; i < n; ++i) {
      const auto meta = ascii_ocean::species_meta(list[i].species);
      std::printf("  %2u. id=%-3" PRIu32 " %-12s [%s] stage=%u%s\n",
                  static_cast<unsigned>(i + 1u), list[i].id, meta.name,
                  ascii_ocean::rarity_name(meta.rarity),
                  static_cast<unsigned>(list[i].stage),
                  (list[i].id == suggest) ? "  <- suggested to release" : "");
    }
    if (s_pending_fish.valid) {
      const auto meta = ascii_ocean::species_meta(s_pending_fish.draw.species);
      std::printf("  PENDING new fish: %s [%s] stage=%u (tank full) -> swap <id> | dropfish\n",
                  meta.name, ascii_ocean::rarity_name(meta.rarity),
                  static_cast<unsigned>(s_pending_fish.draw.stage));
    }
  } else if (std::strcmp(argv[0], "swap") == 0) {
    /* 满缸确认替换（与小程序"放生选中的鱼并放入新鱼"是同一个函数） */
    const uint32_t id = (argc >= 2) ? static_cast<uint32_t>(std::strtoul(argv[1], nullptr, 10)) : 0u;
    std::printf("%s\n",
                apply_fish_swap(id)
                    ? "Swapped: pending fish added, old fish released (saved to NVS)"
                    : "Swap failed: no pending fish or unknown id (try 'fish')");
  } else if (std::strcmp(argv[0], "dropfish") == 0) {
    drop_pending_fish();
    std::printf("Pending fish dropped (tank unchanged)\n");
  } else if (std::strcmp(argv[0], "release") == 0) {
    const uint32_t id = (argc >= 2) ? static_cast<uint32_t>(std::strtoul(argv[1], nullptr, 10)) : 0u;
    if (s_ocean.release_fish(id)) {
      on_fish_roster_changed();
      af_ble_request_notify();
      flush_pending_if_room();
      if (s_ocean.stats().fish_count == 0u) {
        /* 存档格式不允许 0 条（读回来会整份被拒）：干脆擦掉存档，
           重启后回落出厂鱼缸，而不是"复活"清空前最后一次保存的名单 */
        af_tank::erase();
        std::printf("Tank is now empty (save erased; factory tank on next power-up)\n");
      } else {
        std::printf("Released fish id=%" PRIu32 " (total=%" PRIu8 ")\n", id,
                    s_ocean.stats().fish_count);
      }
    } else {
      std::printf("No fish with id=%" PRIu32 "\n", id);
    }
  } else if (std::strcmp(argv[0], "orient") == 0) {
    if (argc < 2) {
      std::printf("Current orient=%" PRIu32 " (0..7)\n",
                  static_cast<uint32_t>(af_display_get_orient()));
      return;
    }
    const int o = std::atoi(argv[1]);
    if (o < 0 || o >= static_cast<int>(AF_ORIENT_COUNT)) {
      std::printf("Invalid orient (0..7)\n");
      return;
    }
    const auto orient = static_cast<af_orient_e>(o);
    if (af_display_set_orient(orient) == ESP_OK) {
      save_orient(orient);
      s_force_full_next = true;
      std::printf("Orient set & saved to %d\n", o);
    }
  } else if (std::strcmp(argv[0], "scene") == 0) {
    if (argc < 2) {
      std::printf("Current scene: %s (use: scene ocean | xmas | bubu)\n",
                  scene_name(s_scene));
      return;
    }
    if (std::strcmp(argv[1], "ocean") == 0 || std::strcmp(argv[1], "0") == 0) {
      set_scene(AfScene::kOcean);
      std::printf("Scene -> ocean (saved to NVS)\n");
    } else if (std::strcmp(argv[1], "xmas") == 0 || std::strcmp(argv[1], "1") == 0) {
      set_scene(AfScene::kXmas);
      std::printf("Scene -> xmas (saved to NVS)\n");
    } else if (std::strcmp(argv[1], "bubu") == 0 || std::strcmp(argv[1], "2") == 0) {
      set_scene(AfScene::kBubu);
      std::printf("Scene -> bubu (saved to NVS)\n");
    } else {
      std::printf("Invalid scene (ocean|xmas|bubu)\n");
    }
  } else if (std::strcmp(argv[0], "bubu") == 0) {
    if (argc >= 2 && std::strcmp(argv[1], "add") == 0) {
      const int k = (argc >= 3) ? std::atoi(argv[2]) : 0;
      if (k >= 0 && k < static_cast<int>(bubu_scene::MascotKind::kCount) &&
          s_bubu.add_mascot(static_cast<bubu_scene::MascotKind>(k))) {
        on_bubu_cfg_changed();
        std::printf("Bubu added kind=%d (total=%u)\n", k, static_cast<unsigned>(s_bubu.mascot_count()));
      } else {
        std::printf("Bubu add failed (kind 0..4, max %u)\n", static_cast<unsigned>(bubu_scene::kMaxMascots));
      }
    } else if (argc >= 2 && std::strcmp(argv[1], "del") == 0) {
      const int idx = (argc >= 3) ? std::atoi(argv[2]) : static_cast<int>(s_bubu.mascot_count()) - 1;
      if (idx >= 0 && s_bubu.remove_mascot(static_cast<size_t>(idx))) {
        on_bubu_cfg_changed();
        std::printf("Bubu removed idx=%d (total=%u)\n", idx, static_cast<unsigned>(s_bubu.mascot_count()));
      } else {
        std::printf("Bubu del failed (min 1 mascot)\n");
      }
    } else if (argc >= 2 && std::strcmp(argv[1], "mode") == 0) {
      const int m = (argc >= 3) ? std::atoi(argv[2]) : 0;
      if (m >= 0 && m < static_cast<int>(bubu_scene::ActionMode::kCount)) {
        s_bubu.set_mode(static_cast<bubu_scene::ActionMode>(m));
        on_bubu_cfg_changed();
        std::printf("Bubu mode=%d (saved to NVS)\n", m);
      } else {
        std::printf("Invalid mode (0=auto 1=breathe 2=sway 3=bounce 4=faceloop)\n");
      }
    } else if (argc >= 2 && std::strcmp(argv[1], "act") == 0) {
      const int a = (argc >= 3) ? std::atoi(argv[2]) : 3;
      if (a >= 1 && a <= 3) {
        s_bubu.trigger_action(static_cast<bubu_scene::ActionMode>(a));
        set_scene(AfScene::kBubu);
        std::printf("Bubu triggered act=%d\n", a);
      } else {
        std::printf("Invalid act (1=breathe 2=sway 3=bounce)\n");
      }
    } else if (argc >= 2 && std::strcmp(argv[1], "reset") == 0) {
      s_bubu.reset_default_roster();
      s_bubu.set_mode(bubu_scene::ActionMode::kAuto);
      on_bubu_cfg_changed();
      std::printf("Bubu reset to default 5 mascots\n");
    } else {
      uint8_t kinds[bubu_scene::kMaxMascots]{};
      const size_t n = s_bubu.copy_roster(kinds, bubu_scene::kMaxMascots);
      std::printf("Bubu mode=%u count=%u list=[", static_cast<unsigned>(s_bubu.mode()), static_cast<unsigned>(n));
      for (size_t i = 0u; i < n; ++i) {
        std::printf("%s%u", (i == 0u) ? "" : ",", static_cast<unsigned>(kinds[i]));
      }
      std::printf("]\n");
    }
  } else if (std::strcmp(argv[0], "firework") == 0 || std::strcmp(argv[0], "fw") == 0) {
    const int32_t x = (argc >= 2) ? static_cast<int32_t>(std::atoi(argv[1])) : -1;
    const int32_t n = (argc >= 3) ? static_cast<int32_t>(std::atoi(argv[2])) : 1;
    const uint8_t launched = s_xmas.launch_firework(x, static_cast<uint8_t>(n));
    set_scene(AfScene::kXmas);
    std::printf("Launched %" PRIu8 " firework(s)\n", launched);
  } else if (std::strcmp(argv[0], "ble") == 0) {
    std::printf("ble name=\"%s\" addr=%s connected=%s\n",
                af_ble_get_name(),
                (af_ble_get_addr_str()[0] != '\0') ? af_ble_get_addr_str() : "-",
                af_ble_is_connected() ? "yes" : "no");
  } else if (std::strcmp(argv[0], "wifi") == 0) {
    if (argc == 1) {
      /* 无参数：显示当前 WiFi 状态（含配网模式提示） */
      std::printf("wifi ssid=\"%s\" connected=%s ip=%s mode=%s\n",
                  af_wifi_get_ssid_str(),
                  af_wifi_is_connected() ? "yes" : "no",
                  (af_web_get_ip_str()[0] != '\0') ? af_web_get_ip_str() : "-",
                  af_wifi_in_setup() ? "setup (portal \"Prism-Fish-Setup\" @ http://192.168.4.1)"
                                     : "sta");
      std::printf("usage: wifi <ssid> [password] | wifi off\n");
    } else if (std::strcmp(argv[1], "off") == 0) {
      (void)af_wifi_clear_credentials();
      /* 是否关射频由模块内部判断：配网模式下热点保持运行，只有 STA 模式才关 */
      std::printf("WiFi credentials cleared\n");
    } else {
      /* wifi <ssid> [pass]：无密码视为开放网络；保存 NVS 后立即连接 */
      const char *pass = (argc >= 3) ? argv[2] : "";
      if (af_wifi_set_credentials(argv[1], pass) == ESP_OK) {
        std::printf("WiFi saved (NVS), connecting to \"%s\" ...\n", argv[1]);
      } else {
        std::printf("invalid: ssid 1..32 chars; password empty (open) or 8..64 chars\n");
      }
    }
  } else if (std::strcmp(argv[0], "ip") == 0) {
    const char *ip = af_web_get_ip_str();
    if (ip[0] == '\0') {
      std::printf("WiFi not connected (set SSID/password in 'idf.py menuconfig')\n");
    } else {
      std::printf("Web feed API:\n  http://%s\n  http://prism-fish.local\n", ip);
    }
  } else if (std::strcmp(argv[0], "pause") == 0) {
    s_ocean.set_paused(!s_ocean.is_paused());
    std::printf("Paused=%s\n", s_ocean.is_paused() ? "true" : "false");
  } else if (std::strcmp(argv[0], "reset") == 0) {
    s_ocean.reset_default();
    s_pending_fish = PendingFish{};
    /* 存档也要清：否则下次上电"出厂鱼缸"又会被旧存档覆盖回去 */
    af_tank::erase();
    /* 手机上还挂着 reset 前的鱼群名单：名单版本号 +1 让 BLE 重发一份出厂名单 */
    ++s_fish_rev;
    af_ble_request_notify();
    s_force_full_next = true;
    std::printf("ASCII Ocean reset (fish & kelp save erased)\n");
  } else if (std::strcmp(argv[0], "stats") == 0) {
    af_display_stats_t ds{};
    (void)af_display_get_stats(&ds);
    const ascii_ocean::OceanStats os = s_ocean.stats();
    const uint32_t active_tick = (s_scene == AfScene::kXmas)
                                     ? s_xmas.stats().tick
                                     : ((s_scene == AfScene::kBubu) ? s_bubu.stats().tick : os.tick);
    /* core = 本渲染任务所在核，isr = SPI 中断所在核；两者必须一致（见 app_main 的说明） */
    std::printf("scene=%s core=%d isr=%d tick=%" PRIu32 " frames=%" PRIu32 " strips=%" PRIu16
                " frame_us=%" PRIu32 " max_us=%" PRIu32 " dma_wait_us=%" PRIu32
                " dma_to=%" PRIu32 " draw_err=%" PRIu32 " inflight=%u"
                " fish=%" PRIu8 " food=%" PRIu8 " bub=%" PRIu8 " part=%" PRIu8
                " kelp=%u/%u bubu=%u"
                " heap=%" PRIu32 " B min_heap=%" PRIu32 " B"
                " stk=%" PRIu32 " B ble_stk=%" PRIu32 " B rst=%d\n",
                scene_name(s_scene),
                static_cast<int>(xPortGetCoreID()), af_display_get_isr_core(),
                active_tick, ds.frames_rendered, ds.last_strips,
                ds.last_frame_us, ds.max_frame_us, ds.last_dma_wait_us,
                ds.dma_timeouts, ds.draw_errors, ds.dma_inflight ? 1U : 0U,
                os.fish_count, os.food_count, os.bubble_count, os.particle_count,
                s_ocean.kelp_avg_cells(), s_ocean.kelp_growth_enabled() ? 1U : 0U,
                static_cast<unsigned>(s_bubu.mascot_count()),
                static_cast<uint32_t>(esp_get_free_heap_size()),
                static_cast<uint32_t>(esp_get_minimum_free_heap_size()),
                static_cast<uint32_t>(uxTaskGetStackHighWaterMark(nullptr)),
                af_ble_get_notify_stack_hwm(),
                static_cast<int>(esp_reset_reason()));
  } else {
    std::printf("Unknown command '%s'. Type 'help'.\n", argv[0]);
  }
}

void poll_serial_cli() {
  if (!s_usj_ready) return;
  uint8_t rx[32];
  const int n = usb_serial_jtag_read_bytes(rx, sizeof(rx), 0);
  if (n <= 0) return;

  for (int i = 0; i < n; ++i) {
    const char ch = static_cast<char>(rx[i]);
    if (ch == '\r' || ch == '\n') {
      if (s_cli_len > 0U) {
        s_cli_line[s_cli_len] = '\0';
        handle_cli_command(s_cli_line);
        s_cli_len = 0U;
      }
    } else if (ch == '\b' || ch == 0x7F) {
      if (s_cli_len > 0U) --s_cli_len;
    } else if (ch >= 0x20 && ch <= 0x7E && (s_cli_len + 1U) < kCliLineMax) {
      s_cli_line[s_cli_len++] = ch;
    }
  }
}

#endif /* AF_DEBUG_SERIAL */

/* ========================================================================== */
/* 30 FPS Main Ocean Loop                                                     */
/* ========================================================================== */

void ocean_task(void* /*arg*/) {
  uint16_t* dma_a = nullptr;
  uint16_t* dma_b = nullptr;
  uint32_t max_px = 0U;
  ESP_ERROR_CHECK(af_display_get_dma_buffers(&dma_a, &dma_b, &max_px));

#if AF_DEBUG_SERIAL
  init_serial_cli();
  ESP_LOGI(TAG, "prism-fish scene loop running @ 30 FPS (reset=%d, free heap=%" PRIu32 " B) | Type 'help'",
           static_cast<int>(esp_reset_reason()),
           static_cast<uint32_t>(esp_get_free_heap_size()));
#endif

  while (true) {
    const TickType_t t0 = xTaskGetTickCount();

#if AF_DEBUG_SERIAL
    poll_serial_cli();
#endif

    af_ble_cmd_t ble_cmd{};
    while (af_ble_pop_cmd(&ble_cmd)) {
      if (ble_cmd.type == AF_BLE_CMD_FEED) {
        (void)s_ocean.drop_food_px(ble_cmd.x, ble_cmd.y, ble_cmd.count);
      } else if (ble_cmd.type == AF_BLE_CMD_SCENE) {
        set_scene(scene_from_u8(ble_cmd.scene));
      } else if (ble_cmd.type == AF_BLE_CMD_FIREWORK) {
        (void)s_xmas.launch_firework(ble_cmd.x, ble_cmd.count);
      } else if (ble_cmd.type == AF_BLE_CMD_ADD_FISH) {
        /* 不满直接入缸；已满则把新鱼挂起，等小程序确认放生谁（内部已请求 Notify） */
        add_random_fish();
      } else if (ble_cmd.type == AF_BLE_CMD_KELP_GROWTH) {
        set_kelp_growth(ble_cmd.growth != 0U); /* set_kelp_growth 内部已请求 Notify */
      } else if (ble_cmd.type == AF_BLE_CMD_KELP_TRIM) {
        const uint8_t target = (ble_cmd.target_cells != 0U)
                                   ? ble_cmd.target_cells
                                   : kKelpTrimDefaultCells;
        (void)s_ocean.trim_kelp_all(target);
        af_tank::save_kelp(s_ocean); // 修剪造型断电记忆
        af_ble_request_notify(); /* 让手机立刻收到修剪后的平均高度 */
      } else if (ble_cmd.type == AF_BLE_CMD_FISH_SWAP) {
        /* 成功时函数内部已写存档并请求 Notify；失败时状态没变（仍有待确认的新鱼），
           小程序据此重新弹出选择 */
        (void)apply_fish_swap(ble_cmd.fish_id);
      } else if (ble_cmd.type == AF_BLE_CMD_FISH_DROP) {
        drop_pending_fish(); /* 内部已请求 Notify */
      } else if (ble_cmd.type == AF_BLE_CMD_BUBU_ADD) {
        if (s_bubu.add_mascot(static_cast<bubu_scene::MascotKind>(ble_cmd.bubu_arg))) {
          on_bubu_cfg_changed();
        }
      } else if (ble_cmd.type == AF_BLE_CMD_BUBU_DEL) {
        if (s_bubu.remove_mascot(static_cast<size_t>(ble_cmd.bubu_arg))) {
          on_bubu_cfg_changed();
        }
      } else if (ble_cmd.type == AF_BLE_CMD_BUBU_MODE) {
        s_bubu.set_mode(static_cast<bubu_scene::ActionMode>(ble_cmd.bubu_arg));
        on_bubu_cfg_changed();
      } else if (ble_cmd.type == AF_BLE_CMD_BUBU_ACT) {
        s_bubu.trigger_action(static_cast<bubu_scene::ActionMode>(ble_cmd.bubu_arg));
        af_ble_request_notify();
      } else if (ble_cmd.type == AF_BLE_CMD_BUBU_RESET) {
        s_bubu.reset_default_roster();
        on_bubu_cfg_changed();
      }
    }

    /* 执行 Web 端（HTTP 任务）排队的指令：排空队列后逐条执行。
       所有指令都在主循环里落到引擎上，与 step_frame()/render_frame()
       天然互斥，不需要给引擎加锁 */
    af_web_cmd_t web_cmd;
    while (af_web_pop_cmd(&web_cmd)) {
      if (web_cmd.type == AF_WEB_CMD_FEED) {
        /* 投喂只对鱼缸生效：圣诞树模式下投的粮仍在鱼缸引擎里模拟，
           切回去时鱼粮自然存在（颗粒有寿命会自动消失），无需丢弃 */
        (void)s_ocean.drop_food_px(web_cmd.x, web_cmd.y, web_cmd.count);
      } else if (web_cmd.type == AF_WEB_CMD_SCENE) {
        set_scene(scene_from_u8(web_cmd.scene));
      }
    }

    /* 只推进+渲染当前活动场景，其余引擎保持休眠（零 CPU 占用） */
    if (s_scene == AfScene::kXmas) {
      s_xmas.step_frame();
    } else if (s_scene == AfScene::kBubu) {
      s_bubu.step_frame();
    } else {
      s_ocean.step_frame();
    }

    if (af_display_begin_frame(100U) == ESP_OK) {
      bool frame_ok = false;
      if (s_scene == AfScene::kXmas) {
        frame_ok = s_xmas.render_frame(dma_a, dma_b, &on_strip_ready, nullptr,
                                       s_force_full_next);
      } else if (s_scene == AfScene::kBubu) {
        frame_ok = s_bubu.render_frame(dma_a, dma_b, &on_strip_ready, nullptr,
                                       s_force_full_next);
      } else {
        frame_ok = s_ocean.render_frame(dma_a, dma_b, &on_strip_ready, nullptr,
                                        s_force_full_next);
      }
      /* 条带提交失败时引擎已中止并保留脏区，这里保留整帧重画标记：
         否则失败的条带下一帧不再脏，画面会从出错处永久定格 */
      s_force_full_next = !frame_ok;
      (void)af_display_end_frame();
    }

    /* 每帧发布一次状态快照给 Web 接口（单写者模式，HTTP 线程只读快照） */
    af_display_stats_t disp_stats{};
    (void)af_display_get_stats(&disp_stats);
    af_web_stats_t web_stats{};
    web_stats.tick      = (s_scene == AfScene::kXmas)
                              ? s_xmas.stats().tick
                              : ((s_scene == AfScene::kBubu) ? s_bubu.stats().tick
                                                             : s_ocean.stats().tick);
    web_stats.frames    = disp_stats.frames_rendered;
    web_stats.fish      = s_ocean.stats().fish_count;
    web_stats.food      = s_ocean.stats().food_count;
    web_stats.bubbles   = s_ocean.stats().bubble_count;
    web_stats.particles = s_ocean.stats().particle_count;
    web_stats.heap_free = static_cast<uint32_t>(esp_get_free_heap_size());
    web_stats.scene     = static_cast<uint8_t>(s_scene);
    af_web_publish_stats(&web_stats);

    af_ble_stats_t ble_stats{};
    ble_stats.tick      = web_stats.tick;
    ble_stats.frames    = web_stats.frames;
    ble_stats.fish      = web_stats.fish;
    ble_stats.food      = web_stats.food;
    ble_stats.bubbles   = web_stats.bubbles;
    ble_stats.particles = web_stats.particles;
    ble_stats.fireworks = s_xmas.stats().firework_count;
    ble_stats.heap_free          = web_stats.heap_free;
    ble_stats.add_seq            = s_add_seq;
    ble_stats.scene              = web_stats.scene;
    ble_stats.last_fish_id       = s_last_fish_id;
    ble_stats.last_fish_rarity   = s_last_fish_rarity;
    ble_stats.last_fish_stage    = s_last_fish_stage;
    ble_stats.last_fish_replaced = s_last_fish_replaced;
    ble_stats.kelp_growth        = s_ocean.kelp_growth_enabled() ? 1U : 0U;
    ble_stats.kelp_height        = s_ocean.kelp_avg_cells();
    /* 鱼缸容量 / 待确认的新鱼 / 鱼群列表：小程序据此展示"我的鱼群"与满缸替换确认 */
    ble_stats.fish_max           = static_cast<uint8_t>(ascii_ocean::kMaxFish);
    ble_stats.fish_pending       = s_pending_fish.valid ? 1U : 0U;
    ble_stats.release_suggest    = s_pending_fish.valid ? s_ocean.suggested_release_id() : 0U;
    ble_stats.fish_rev           = s_fish_rev;
    af_tank::fill_ble_fish_list(s_ocean, &ble_stats);
    ble_stats.bubu_mode          = static_cast<uint8_t>(s_bubu.mode());
    ble_stats.bubu_count         = static_cast<uint8_t>(
        s_bubu.copy_roster(ble_stats.bubu_list, AF_BLE_BUBU_LIST_MAX));
    ble_stats.bubu_rev           = s_bubu_rev;
    af_ble_publish_stats(&ble_stats);

    const TickType_t elapsed = xTaskGetTickCount() - t0;
    const TickType_t period = pdMS_TO_TICKS(kFramePeriodMs);
    if (elapsed < period) {
      vTaskDelay(period - elapsed);
    } else {
      vTaskDelay(1);
    }
  }
}

} // namespace

extern "C" void app_main(void) {
#if !AF_DEBUG_SERIAL
  esp_log_level_set("*", ESP_LOG_NONE);
#endif

  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_ERROR_CHECK(nvs_flash_erase());
    err = nvs_flash_init();
  }
  ESP_ERROR_CHECK(err);

  af_display_config_t disp_cfg{};
  disp_cfg.use_custom_orient = true;
  disp_cfg.initial_orient = load_saved_orient();
  ESP_ERROR_CHECK(af_display_init(&disp_cfg));

  af_display_info_t info{};
  ESP_ERROR_CHECK(af_display_get_info(&info));

  ascii_ocean::BoardGeometry geom = ascii_ocean::BoardGeometry::default_240x240();
  geom.disp_w_px = static_cast<int32_t>(info.disp_w_px);
  geom.disp_h_px = static_cast<int32_t>(info.disp_h_px);
  geom.phys_w_um = static_cast<int32_t>(info.phys_w_um);
  geom.phys_h_um = static_cast<int32_t>(info.phys_h_um);
  geom.strip_h_px = static_cast<int32_t>(info.strip_h_px);

  s_ocean.init(geom, esp_random(), info.rgb565_big_endian);
  s_xmas.init(geom, esp_random(), info.rgb565_big_endian);
  s_bubu.init(geom, esp_random(), info.rgb565_big_endian);

  /* 恢复鱼缸存档（NVS 断电记忆）：用户加的鱼、修剪过的水草高度。
     没存过（新设备 / 刚恢复出厂）就保持 init() 里的出厂鱼群与出厂水草 */
  af_tank::restore(s_ocean);

  /* 恢复卜卜乐园存档（NVS 断电记忆：已添加的吉祥物列表与动作模式） */
  load_saved_bubu_cfg();

  /* 恢复水草自动生长开关（NVS 断电记忆，没存过 = 默认开启） */
  s_ocean.set_kelp_growth(load_saved_kelp_growth());

  /* 恢复上次的场景选择（NVS 断电记忆），首帧强制整屏重绘 */
  s_scene = load_saved_scene();
  s_force_full_next = true;

  /* BLE 控制服务（NimBLE）：供微信小程序直连切换场景、投喂与读取状态 */
  const esp_err_t ble_err = af_ble_start();
  if (ble_err != ESP_OK) {
    ESP_LOGW(TAG, "BLE start failed: %s (aquarium keeps running)",
             esp_err_to_name(ble_err));
  }

  /* WiFi + Web 投喂接口：关闭时为空操作桩，不影响水族箱运行 */
  const esp_err_t wifi_err = af_wifi_start();
  if (wifi_err != ESP_OK) {
    ESP_LOGW(TAG, "WiFi/Web start failed: %s (aquarium keeps running)",
             esp_err_to_name(wifi_err));
  }

  /* 渲染任务必须与 SPI2 中断在同一个核上，否则会触发 ESP-IDF v5.5 的
     spi_bus_lock 跨核竞态：中断在核 A 收尾时，核 B 上的本任务刚被 DMA 完成
     回调唤醒、立刻在 tx_color() 里重新 acquire 总线，正好插在中断的
     bg_check_dev_acq 与 clear_pend_core 之间 —— LOCK 位被留下，却没有任何人
     再唤醒本任务，画面永久定格且看门狗不会咬。
     核心编号直接取显示驱动注册中断时记下的值，保证两者永远同源。 */
  const BaseType_t disp_core = (BaseType_t)af_display_get_isr_core();
  const TaskHandle_t handle = xTaskCreateStaticPinnedToCore(
      &ocean_task,
      "af_ocean",
      kTaskStackBytes,
      nullptr,
      kTaskPriority,
      s_task_stack,
      &s_task_tcb,
      disp_core);
  if (handle == nullptr) {
    ESP_LOGE(TAG, "Failed to start af_ocean task");
    ESP_ERROR_CHECK(ESP_FAIL);
  }
}
