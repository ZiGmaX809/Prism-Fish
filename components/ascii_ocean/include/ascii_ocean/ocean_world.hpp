/**
 * @file ocean_world.hpp
 * @brief Standalone pure-integer ASCII Ocean ecosystem simulation & strip renderer.
 *
 * Self-contained open-source engine featuring:
 *   - Pure `#000000` prism-transparent background + luminous seabed gravel (`. : , o @`)
 *   - 10 columns of dynamic swaying & trimmable ASCII kelp
 *   - 13 fish species drawn as 16-color pixel sprites (39 sprites across 3 life stages,
 *     plus the puffer "puffed" and flying fish "wings spread" poses)
 *   - Schooling, kelp sheltering, startle dash, mouth-anchored foraging, bubble bursts,
 *     and sporadic luminous `*munch*` popups
 *   - Incremental dirty-strip + dirty-column-span ping-pong DMA rendering
 */

#ifndef ASCII_OCEAN_OCEAN_WORLD_HPP
#define ASCII_OCEAN_OCEAN_WORLD_HPP

#include <cstddef>
#include <cstdint>

#include "ascii_ocean/math.hpp"
#include "ascii_ocean/types.hpp"

namespace ascii_ocean {

/**
 * @brief Single swaying & trimmable ASCII ocean kelp stalk.
 */
struct KelpColumn {
  uint8_t  gx           = 0u;
  uint8_t  base_gy      = 0u;
  uint8_t  height_cells = 0u;
  uint8_t  max_cells    = 0u;
  uint16_t grow_sec     = 0u; ///< Elapsed seconds toward next growth step
  KelpKind kind         = KelpKind::kRibbonKelp;
};

/**
 * @brief 10-column swaying ocean kelp field.
 */
class KelpField {
 public:
  void reset(const BoardGeometry& geom, int32_t seabed_gy);
  void tick(const BoardGeometry& geom, uint32_t tick, bool allow_growth, DirtyTracker& dirty);
  /** 全部水草剪到 target_cells 高（逐株夹取到 [4, max_cells]），@return 剪掉的总格数 */
  int32_t trim_all(const BoardGeometry& geom, uint8_t target_cells, DirtyTracker& dirty);
  int32_t trim(const BoardGeometry& geom, int32_t gx, int32_t gy, int32_t r, DirtyTracker& dirty);

  /** 断电记忆用：导出每株当前高度（格）。@return 写入 out 的株数（最多 kKelpColumns） */
  size_t export_heights(uint8_t* out, size_t max_count) const;
  /**
   * @brief 断电记忆用：恢复每株高度，逐株夹取到 [4, max_cells]。
   *        只恢复前 count 株（count 超出株数的部分忽略），生长计时归零。
   * @return 实际恢复的株数。
   */
  size_t restore_heights(const BoardGeometry& geom, const uint8_t* cells, size_t count,
                         DirtyTracker& dirty);

  bool find_nearest_shelter_um(const BoardGeometry& geom, int32_t x_um, int32_t y_um,
                               int32_t& out_x_um, int32_t& out_y_um) const;

  void render_strip(const BoardGeometry& geom, const StripRect& sr, uint32_t tick,
                    const uint16_t ascii_pal[12], bool big_endian, uint16_t* dst) const;

  const KelpColumn& column(size_t idx) const { return cols_[idx]; }

 private:
  KelpColumn cols_[kKelpColumns]{};
};

/**
 * @brief Runtime telemetry summary for `AsciiOceanWorld`.
 */
struct OceanStats {
  uint32_t tick           = 0u;
  uint8_t  fish_count     = 0u;
  uint8_t  food_count     = 0u;
  uint8_t  bubble_count   = 0u;
  uint8_t  particle_count = 0u;
  bool     paused         = false;
};

/**
 * @brief 一条鱼需要"断电记忆"的全部信息：物种 + 生长阶段。
 *        位置、速度、动画帧都是瞬态，重新入缸时随机摆放即可，不用保存。
 */
struct FishSeed {
  SpeciesId species = SpeciesId::kGoldfish;
  LifeStage stage   = LifeStage::kAdult;
};

/**
 * @brief 鱼群列表里的一条鱼（给手机小程序展示、供用户选择放生谁）。
 *
 * `id` 是入缸序号：同一次运行期内唯一、越晚入缸越大；断电重启后从 1 重新分配。
 * 上层用它在 BLE 指令里指明"放生哪一条"。
 */
struct FishInfo {
  uint32_t  id      = 0u;
  SpeciesId species = SpeciesId::kGoldfish;
  LifeStage stage   = LifeStage::kAdult;
};

/**
 * @brief Result returned by `AsciiOceanWorld::draw_random_fish()`.
 */
struct RandomSpawnResult {
  bool      ok        = false; ///< 抽取是否成功
  bool      pool_full = false; ///< True if the tank was full when the fish was drawn
  SpeciesId species   = SpeciesId::kGoldfish;
  LifeStage stage     = LifeStage::kAdult;
  Rarity    rarity    = Rarity::kCommon;
};

/**
 * @brief Top-level ASCII Ocean world simulation and incremental strip renderer.
 */
class AsciiOceanWorld {
 public:
  void init(const BoardGeometry& geom = BoardGeometry::default_240x240(),
            uint32_t rng_seed = 0xF154A5C1u,
            bool big_endian_rgb565 = true);

  void reset_default();

  void step_frame();

  /**
   * @brief Compose and submit every dirty strip for DMA transfer.
   *
   * Aborts immediately (returning false) if the submit callback rejects a strip, e.g.
   * when the previous DMA is still in flight after a timeout. On abort the dirty spans
   * are preserved — the caller must force a full redraw on the next frame to recover
   * the screen, otherwise those strips would never be repainted.
   *
   * @return True when all strips were submitted successfully.
   */
  bool render_frame(uint16_t* strip_buf_a,
                    uint16_t* strip_buf_b,
                    StripSubmitFn cb,
                    void* user,
                    bool force_full = false);

  /**
   * @brief Spawn a fish at `(x_px, y_px)` (pass `-1` for automatic open water).
   * @return True if spawned; false if fish pool is full.
   */
  bool spawn_fish(SpeciesId species, LifeStage stage,
                  int32_t x_px = -1, int32_t y_px = -1);

  /* ---------- 鱼缸容量与"满缸替换" ---------- */

  /** @return 鱼缸是否已满（活跃鱼数 == kMaxFish）。 */
  bool is_full() const;

  /**
   * @brief 按稀有度权重"抽"一条鱼，但**不放入**鱼缸。
   *        用于鱼缸已满时先把结果告诉用户，由用户确认放生谁之后再放进去。
   * @return 抽中的物种/阶段；`pool_full` 表示抽的时候鱼缸是满的。
   */
  RandomSpawnResult draw_random_fish();

  /**
   * @brief 把一条鱼放入开阔水域的随机位置，并播放迎新气泡/水花特效。
   * @return True if added; false if fish pool is full or species/stage is invalid.
   */
  bool add_fish(SpeciesId species, LifeStage stage);

  /**
   * @brief 鱼缸已满时建议放生哪一条：稀有度最低（最普通）的鱼里入缸最早的那条。
   * @return 建议放生的鱼的入缸序号；鱼缸不满返回 0。
   */
  uint32_t suggested_release_id() const;

  /**
   * @brief 按入缸序号放生一条鱼。
   * @return True if a live fish with that id was released; false if the id is unknown.
   */
  bool release_fish(uint32_t id);

  /**
   * @brief 鱼群列表，按入缸先后顺序（最早入缸的在前）。
   * @return 写入 out 的条数，不超过 max_count（容量不够时只给最早入缸的几条）。
   */
  size_t list_fish(FishInfo* out, size_t max_count) const;

  void clear_fish();

  /* ---------- 断电记忆（导出 / 恢复） ---------- */

  /**
   * @brief 导出鱼群名单（物种 + 阶段），按入缸先后顺序，供上层写入非易失存储。
   * @return 写入 out 的条数，不超过 max_count。
   */
  size_t export_fish(FishSeed* out, size_t max_count) const;

  /**
   * @brief 按名单重建鱼群：先清空鱼缸，再按名单顺序逐条放回开阔水域。
   *        物种/阶段越界的条目会被跳过；名单条数超过 kMaxFish 时保留最后（最新）的 kMaxFish 条。
   * @return 成功放回的条数。
   */
  size_t restore_fish(const FishSeed* seeds, size_t count);

  /** @brief 导出每株水草的当前高度（格）。@return 写入 out 的株数（最多 kKelpColumns）。 */
  size_t export_kelp_heights(uint8_t* out, size_t max_count) const;

  /**
   * @brief 恢复每株水草高度（逐株夹取到 [4, max_cells]，生长计时归零）。
   * @return 实际恢复的株数。
   */
  size_t restore_kelp_heights(const uint8_t* cells, size_t count);

  /**
   * @brief Drop floating/sinking ASCII food pellets (`*`) around `(x_px, y_px)`.
   * @return Number of pellets spawned.
   */
  uint8_t drop_food_px(int32_t x_px, int32_t y_px, uint8_t count = 3u);

  /**
   * @brief Poke the ocean at `(x_px, y_px)` to splash water and startle nearby fish.
   */
  void poke_water_px(int32_t x_px, int32_t y_px, int32_t radius_px = 52);

  /**
   * @brief Trim swaying kelp stalks near `(x_px, y_px)` within `radius_cells`.
   * @return Total kelp cells trimmed.
   */
  int32_t trim_kelp_px(int32_t x_px, int32_t y_px, int32_t radius_cells = 6);

  /**
   * @brief Trim every kelp stalk down to `target_cells` (clamped per stalk to [4, max]).
   * @return Total kelp cells trimmed across all stalks.
   */
  int32_t trim_kelp_all(uint8_t target_cells);

  /** @return Average kelp height across all stalks, in grid cells (2 px per cell). */
  uint8_t kelp_avg_cells() const;

  void set_paused(bool paused) { paused_ = paused; }
  bool is_paused() const { return paused_; }
  void set_kelp_growth(bool enabled) { kelp_growth_enabled_ = enabled; }
  bool kelp_growth_enabled() const { return kelp_growth_enabled_; }
  void mark_all_dirty() { dirty_.mark_all(); }

  const BoardGeometry& geometry() const { return geom_; }
  OceanStats stats() const;

 private:
  struct FishEntity {
    bool      active           = false;
    SpeciesId species          = SpeciesId::kGlowFish;
    LifeStage stage            = LifeStage::kAdult;
    int32_t   x_um             = 0;
    int32_t   y_um             = 0;
    int16_t   vx_q4            = 0;
    int16_t   vy_q4            = 0;
    uint16_t  half_w_um        = 1200u;
    uint16_t  half_h_um        = 600u;
    int8_t    facing_x         = 1;
    uint8_t   heading_ang64    = 0u;
    uint8_t   anim_frame       = 0u;
    uint8_t   anim_accum       = 0u;
    uint8_t   wave_phase       = 0u;
    uint8_t   wave_amp         = 2u;
    uint8_t   blink_ticks      = 0u;
    uint16_t  blink_cd         = 90u;
    uint8_t   bite_ticks       = 0u;
    uint8_t   startle_ticks    = 0u;
    int8_t    startle_dx       = 0;
    int8_t    startle_dy       = 0;
    uint8_t   wander_timer     = 0u;
    int8_t    wander_dx        = 12;
    int8_t    wander_dy        = 0;
    uint8_t   bubble_burst_rem = 0u;
    uint8_t   bubble_burst_cd  = 0u;
    uint8_t   bubble_idle_cd   = 60u;
    uint8_t   wing_ticks       = 0u;
    uint16_t  wing_cd          = 120u;
    int32_t   home_x_um        = -1;
    int32_t   home_y_um        = -1;
    uint8_t   home_cd          = 0u;
    uint32_t  spawn_seq        = 0u;
  };

  struct FoodPellet {
    bool     active    = false;
    int32_t  x_um      = 0;
    int32_t  y_um      = 0;
    int16_t  vx_q4     = 0;
    int16_t  vy_q4     = 0;
    uint8_t  nutrition = 1u;
    uint16_t life      = 0u;
  };

  struct BubbleObj {
    bool     active = false;
    int32_t  x_um   = 0;
    int32_t  y_um   = 0;
    int16_t  vy_q4  = -12;
    uint8_t  tier   = 0u;
    uint16_t life   = 0u;
  };

  enum class ParticleKind : uint8_t {
    kSplash    = 0,
    kLeaf      = 1,
    kMunchText = 2,
  };

  struct Particle {
    ParticleKind kind     = ParticleKind::kSplash;
    uint8_t      life     = 0u;
    int16_t      x_px_q4  = 0;
    int16_t      y_px_q4  = 0;
    int8_t       vx_px_q4 = 0;
    int8_t       vy_px_q4 = 0;
  };

  void bake_palettes();
  void step_fish(size_t idx);
  void step_food();
  void step_bubbles();
  void step_particles();

  /** @brief 把活跃鱼的下标按入缸序号从小到大排好。@return 活跃鱼条数。 */
  size_t collect_fish_by_age(size_t* order) const;
  /** @brief 给"刚刚入缸的那条鱼"加上迎新气泡/水花（稀有度越高越热闹）。 */
  void celebrate_new_fish(Rarity rarity);

  void spawn_bubble(int32_t x_um, int32_t y_um, uint8_t tier);
  void emit_particles(ParticleKind kind, int32_t x_px, int32_t y_px, uint8_t count);
  void try_emit_occasional_munch(int32_t x_px, int32_t y_px);

  void get_mouth_um(const FishEntity& f, int32_t& mx, int32_t& my) const;
  FishVisual make_visual(const FishEntity& f) const;
  void mark_fish_dirty(const FishEntity& f);
  void mark_particle_dirty(const Particle& p);

  void render_background_strip(const StripRect& sr, uint16_t* dst) const;
  void compose_strip(const StripRect& sr, uint16_t* dst) const;

  BoardGeometry geom_{};
  XorShift32    rng_{};
  DirtyTracker  dirty_{};
  KelpField     kelp_{};

  FishEntity    fish_[kMaxFish]{};
  FoodPellet    food_[kMaxFood]{};
  BubbleObj     bubbles_[kMaxBubbles]{};
  Particle      particles_[kMaxParticles]{};

  uint16_t      ascii_pal_[12]{};
  uint16_t      species_pal_[static_cast<size_t>(SpeciesId::kCount)][16]{};

  int32_t       seabed_gy_           = 114;
  uint32_t      tick_                = 0u;
  uint32_t      last_munch_tick_     = 0u;
  uint32_t      spawn_seq_counter_   = 0u;
  uint8_t       particle_cursor_     = 0u;
  bool          big_endian_rgb565_   = true;
  bool          paused_              = false;
  bool          kelp_growth_enabled_ = true;
};

} // namespace ascii_ocean

#endif /* ASCII_OCEAN_OCEAN_WORLD_HPP */
