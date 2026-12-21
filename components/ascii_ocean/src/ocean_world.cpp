/**
 * @file ocean_world.cpp
 * @brief ASCII Ocean simulation (fish schooling, kelp shelter, foraging, bubbles) & renderer.
 */

#include "ascii_ocean/ocean_world.hpp"

#include <cstring>

#include "ascii_ocean/draw_5x7.hpp"

namespace ascii_ocean {
namespace {

inline constexpr uint32_t kMunchCooldownTicks = 90u;

/** 碰撞盒半宽高（微米）：按像素精灵实际尺寸换算（1px ≈ 97.5um @240x240） */
void species_hitbox_um(SpeciesId sp, LifeStage st, uint16_t& hw, uint16_t& hh) {
  if (sp == SpeciesId::kGlowFish) {
    hw = 1900u;  ///< 发光鱼精灵 38x12
    hh = 650u;
    return;
  }
  if (sp == SpeciesId::kDragonFish) {
    hw = 2000u;  ///< 金龙鱼精灵 40x14
    hh = 750u;
    return;
  }
  if (sp == SpeciesId::kSeaTurtle) {   ///< 海龟精灵 22x12 / 30x14：壳宽而扁
    if (st == LifeStage::kFry) { hw = 700u; hh = 400u; }
    else if (st == LifeStage::kElder) { hw = 1650u; hh = 750u; }
    else { hw = 1250u; hh = 650u; }
    return;
  }
  if (sp == SpeciesId::kAngelfish) {
    if (st == LifeStage::kFry) { hw = 650u; hh = 550u; }
    else if (st == LifeStage::kElder) { hw = 1250u; hh = 1150u; }
    else { hw = 1050u; hh = 950u; }
    return;
  }
  if (sp == SpeciesId::kPuffer) {
    if (st == LifeStage::kFry) { hw = 650u; hh = 450u; }
    else if (st == LifeStage::kElder) { hw = 1350u; hh = 1000u; }
    else { hw = 1150u; hh = 900u; }
    return;
  }
  if (st == LifeStage::kFry) {
    hw = (sp == SpeciesId::kLanternFish) ? 850u : 700u;
    hh = (sp == SpeciesId::kLanternFish) ? 550u : 400u;
  } else if (st == LifeStage::kElder) {
    hw = (sp == SpeciesId::kGuppy) ? 1150u : 1600u;
    hh = (sp == SpeciesId::kGuppy) ? 600u : 800u;
  } else {
    hw = (sp == SpeciesId::kGuppy) ? 950u : 1300u;
    hh = (sp == SpeciesId::kGuppy) ? 500u : 680u;
  }
}

bool is_legendary_species(SpeciesId sp) {
  return species_meta(sp).rarity == Rarity::kLegendary;
}

} // namespace

void AsciiOceanWorld::init(const BoardGeometry& geom, uint32_t rng_seed,
                           bool big_endian_rgb565) {
  geom_ = geom;
  seabed_gy_ = geom_.grid_h - 6;
  big_endian_rgb565_ = big_endian_rgb565;
  rng_.seed(rng_seed);
  dirty_.configure(geom_);
  bake_palettes();
  reset_default();
}

void AsciiOceanWorld::bake_palettes() {
  detail::bake_ascii_ocean_palette(big_endian_rgb565_, ascii_pal_);
  detail::bake_all_species_palettes(big_endian_rgb565_, species_pal_);
}

void AsciiOceanWorld::reset_default() {
  for (size_t i = 0u; i < kMaxFish; ++i) fish_[i] = FishEntity{};
  for (size_t i = 0u; i < kMaxFood; ++i) food_[i] = FoodPellet{};
  for (size_t i = 0u; i < kMaxBubbles; ++i) bubbles_[i] = BubbleObj{};
  for (size_t i = 0u; i < kMaxParticles; ++i) particles_[i] = Particle{};

  tick_ = 0u;
  last_munch_tick_ = 0u;
  spawn_seq_counter_ = 0u;
  particle_cursor_ = 0u;
  paused_ = false;
  kelp_.reset(geom_, seabed_gy_);

  // Seed default open-source ASCII Ocean showcase fish
  (void)spawn_fish(SpeciesId::kGlowFish,   LifeStage::kAdult, geom_.disp_w_px / 2, geom_.disp_h_px / 3);
  (void)spawn_fish(SpeciesId::kGoldfish,   LifeStage::kAdult, geom_.disp_w_px / 3, (geom_.disp_h_px * 55) / 100);
  (void)spawn_fish(SpeciesId::kClownfish,  LifeStage::kAdult, (geom_.disp_w_px * 7) / 10, (geom_.disp_h_px * 65) / 100);
  (void)spawn_fish(SpeciesId::kBass,       LifeStage::kFry,   (geom_.disp_w_px * 2) / 5, (geom_.disp_h_px * 72) / 100);
  (void)spawn_fish(SpeciesId::kFlyingFish, LifeStage::kAdult, (geom_.disp_w_px * 3) / 5, (geom_.disp_h_px * 22) / 100);

  dirty_.mark_all();
}

bool AsciiOceanWorld::spawn_fish(SpeciesId species, LifeStage stage,
                                 int32_t x_px, int32_t y_px) {
  /* 物种和阶段都会被拿去查精灵表，越界值必须在这里拦住
     （恢复存档、解析外部指令时都可能混进非法值） */
  if (static_cast<uint8_t>(species) >= static_cast<uint8_t>(SpeciesId::kCount)) {
    return false;
  }
  if ((stage != LifeStage::kFry) && (stage != LifeStage::kAdult) &&
      (stage != LifeStage::kElder)) {
    return false;
  }
  size_t slot = kMaxFish;
  for (size_t i = 0u; i < kMaxFish; ++i) {
    if (!fish_[i].active) {
      slot = i;
      break;
    }
  }
  if (slot >= kMaxFish) return false;

  FishEntity& f = fish_[slot];
  f = FishEntity{};
  f.active = true;
  f.species = species;
  f.stage = stage;
  species_hitbox_um(species, stage, f.half_w_um, f.half_h_um);

  const int32_t min_x = static_cast<int32_t>(f.half_w_um) + geom_.cell_um * 3;
  const int32_t max_x = geom_.phys_w_um - min_x;
  const int32_t min_y = static_cast<int32_t>(f.half_h_um) + geom_.cell_um * 6;
  const int32_t max_y = seabed_gy_ * geom_.cell_um - static_cast<int32_t>(f.half_h_um) - geom_.cell_um * 4;

  const int32_t raw_x = (x_px >= 0) ? geom_.px_to_um(x_px) : rng_.next_range(min_x, max_x);
  const int32_t raw_y = (y_px >= 0) ? geom_.px_to_um(y_px) : rng_.next_range(min_y, max_y);
  f.x_um = clamp_i32(raw_x, min_x, max_x);
  f.y_um = clamp_i32(raw_y, min_y, max_y);

  f.facing_x = ((rng_.next() & 1u) == 0u) ? 1 : -1;
  f.heading_ang64 = (f.facing_x >= 0) ? 0u : 32u;
  f.wander_dx = static_cast<int8_t>(f.facing_x * 12);
  f.wander_dy = static_cast<int8_t>(rng_.next_range(-3, 3));
  f.wander_timer = static_cast<uint8_t>(25u + rng_.next_bound(45u));
  f.wave_phase = static_cast<uint8_t>(rng_.next_bound(64u));
  // 摆尾幅度：传说 3，海龟 1（四肢划水，尾巴不该大幅摆动），其余 2
  f.wave_amp = is_legendary_species(species) ? 3u
             : (species == SpeciesId::kSeaTurtle ? 1u : 2u);
  f.blink_cd = static_cast<uint16_t>(60u + rng_.next_bound(120u));
  f.bubble_idle_cd = static_cast<uint8_t>(45u + rng_.next_bound(90u));
  f.wing_cd = static_cast<uint16_t>(90u + rng_.next_bound(120u));
  f.spawn_seq = ++spawn_seq_counter_;

  mark_fish_dirty(f);
  return true;
}

bool AsciiOceanWorld::is_full() const {
  for (size_t i = 0u; i < kMaxFish; ++i) {
    if (!fish_[i].active) {
      return false;
    }
  }
  return true;
}

RandomSpawnResult AsciiOceanWorld::draw_random_fish() {
  RandomSpawnResult res{};

  // 1) 按稀有度权重随机抽取物种
  uint32_t total_w = 0u;
  for (uint8_t i = 0u; i < static_cast<uint8_t>(SpeciesId::kCount); ++i) {
    total_w += species_meta(static_cast<SpeciesId>(i)).weight;
  }
  SpeciesId chosen = SpeciesId::kGoldfish;
  if (total_w > 0u) {
    uint32_t roll = rng_.next_bound(total_w);
    for (uint8_t i = 0u; i < static_cast<uint8_t>(SpeciesId::kCount); ++i) {
      const auto sp = static_cast<SpeciesId>(i);
      const uint32_t w = species_meta(sp).weight;
      if (roll < w) {
        chosen = sp;
        break;
      }
      roll -= w;
    }
  }

  const SpeciesMeta meta = species_meta(chosen);
  LifeStage stage = LifeStage::kAdult;
  if (!meta.fixed_adult) {
    const uint32_t sr = rng_.next_bound(100u);
    if (sr < 25u) stage = LifeStage::kFry;
    else if (sr < 80u) stage = LifeStage::kAdult;
    else stage = LifeStage::kElder;
  }

  res.ok        = true;
  res.pool_full = is_full(); // 满缸与否只做提示，放不放进鱼缸由调用方决定
  res.species   = chosen;
  res.stage     = stage;
  res.rarity    = meta.rarity;
  return res;
}

bool AsciiOceanWorld::add_fish(SpeciesId species, LifeStage stage) {
  const bool ok = spawn_fish(species, stage);
  if (ok) {
    celebrate_new_fish(species_meta(species).rarity);
  }
  return ok;
}

void AsciiOceanWorld::celebrate_new_fish(Rarity rarity) {
  // 找到刚加入的那条鱼，触发气泡与水花迎新特效（高稀有度特效更丰富）
  for (size_t i = 0u; i < kMaxFish; ++i) {
    FishEntity& f = fish_[i];
    if (f.active && f.spawn_seq == spawn_seq_counter_) {
      const int32_t px = geom_.um_to_px(f.x_um);
      const int32_t py = geom_.um_to_px(f.y_um);
      if (rarity == Rarity::kLegendary) {
        f.bubble_burst_rem = 6u;
        f.bubble_burst_cd = 0u;
        emit_particles(ParticleKind::kSplash, px, py, 8u);
      } else if (rarity == Rarity::kEpic) {
        f.bubble_burst_rem = 4u;
        f.bubble_burst_cd = 0u;
        emit_particles(ParticleKind::kSplash, px, py, 5u);
      } else {
        f.bubble_burst_rem = 2u;
        f.bubble_burst_cd = 0u;
        emit_particles(ParticleKind::kSplash, px, py, 3u);
      }
      break;
    }
  }
}

uint32_t AsciiOceanWorld::suggested_release_id() const {
  if (!is_full()) {
    return 0u; // 不满就不需要放生
  }
  const FishEntity* victim = nullptr;
  uint8_t best_rarity = 255u;
  for (size_t i = 0u; i < kMaxFish; ++i) {
    const FishEntity& f = fish_[i];
    if (!f.active) continue;
    const uint8_t r = static_cast<uint8_t>(species_meta(f.species).rarity);
    // 先比稀有度（越普通越先放生），同稀有度再比入缸早晚（越早越先放生）
    const bool rarer = (r < best_rarity);
    const bool same_rarity_but_older =
        (r == best_rarity) && (victim != nullptr) && (f.spawn_seq < victim->spawn_seq);
    if (rarer || same_rarity_but_older) {
      best_rarity = r;
      victim = &f;
    }
  }
  return (victim != nullptr) ? victim->spawn_seq : 0u;
}

bool AsciiOceanWorld::release_fish(uint32_t id) {
  if (id == 0u) {
    return false; // 入缸序号从 1 开始，0 不是合法序号
  }
  for (size_t i = 0u; i < kMaxFish; ++i) {
    FishEntity& f = fish_[i];
    if (!f.active || (f.spawn_seq != id)) continue;
    mark_fish_dirty(f); // 先记下旧位置，下一帧才会把这里的水背景重画出来
    f.active = false;
    return true;
  }
  return false;
}

size_t AsciiOceanWorld::collect_fish_by_age(size_t* order) const {
  /* 鱼池数组的下标顺序不等于入缸顺序（放生后的空位会被新鱼复用），
     所以按入缸序号 spawn_seq（单调递增）从小到大逐个挑出来。
     鱼最多 kMaxFish 条，这里的双重循环开销可以忽略 */
  size_t written = 0u;
  uint32_t last_seq = 0u;
  while (written < kMaxFish) {
    size_t best = kMaxFish;
    uint32_t best_seq = 0xFFFFFFFFu;
    for (size_t i = 0u; i < kMaxFish; ++i) {
      const FishEntity& f = fish_[i];
      if (!f.active || (f.spawn_seq <= last_seq) || (f.spawn_seq >= best_seq)) continue;
      best_seq = f.spawn_seq;
      best = i;
    }
    if (best >= kMaxFish) break; // 已经全部挑完
    order[written++] = best;
    last_seq = best_seq;
  }
  return written;
}

size_t AsciiOceanWorld::list_fish(FishInfo* out, size_t max_count) const {
  if ((out == nullptr) || (max_count == 0u)) {
    return 0u;
  }
  size_t order[kMaxFish];
  const size_t n = collect_fish_by_age(order);
  const size_t limit = (max_count < n) ? max_count : n;
  for (size_t i = 0u; i < limit; ++i) {
    const FishEntity& f = fish_[order[i]];
    out[i] = FishInfo{f.spawn_seq, f.species, f.stage};
  }
  return limit;
}

size_t AsciiOceanWorld::export_fish(FishSeed* out, size_t max_count) const {
  if ((out == nullptr) || (max_count == 0u)) {
    return 0u;
  }
  size_t order[kMaxFish];
  const size_t n = collect_fish_by_age(order);
  const size_t limit = (max_count < n) ? max_count : n;
  for (size_t i = 0u; i < limit; ++i) {
    const FishEntity& f = fish_[order[i]];
    out[i] = FishSeed{f.species, f.stage};
  }
  return limit;
}

size_t AsciiOceanWorld::restore_fish(const FishSeed* seeds, size_t count) {
  clear_fish();
  // 序号从 1 重新分配：入缸序号只在本次运行期内有意义，重启前后的同一序号
  // 可能对应不同的鱼，所以小程序每次连接都以新下发的列表为准
  spawn_seq_counter_ = 0u;
  if ((seeds == nullptr) || (count == 0u)) {
    return 0u;
  }
  // 存档条数超过当前上限（例如以后把 kMaxFish 调小）时保留最后入缸的那几条，
  // 与"满了先放生最早入缸的鱼"是同一个规则
  const size_t first = (count > kMaxFish) ? (count - kMaxFish) : 0u;
  size_t restored = 0u;
  for (size_t i = first; i < count; ++i) {
    // 物种或阶段越界的条目直接跳过，不能让一条坏数据中断整批恢复
    if (spawn_fish(seeds[i].species, seeds[i].stage)) {
      ++restored;
    }
  }
  return restored;
}

void AsciiOceanWorld::clear_fish() {
  for (size_t i = 0u; i < kMaxFish; ++i) {
    if (fish_[i].active) {
      mark_fish_dirty(fish_[i]);
      fish_[i].active = false;
    }
  }
}

uint8_t AsciiOceanWorld::drop_food_px(int32_t x_px, int32_t y_px, uint8_t count) {
  uint8_t spawned = 0u;
  const int32_t cx_px = (x_px >= 0) ? x_px : rng_.next_range(28, geom_.disp_w_px - 28);
  const int32_t cy_px = (y_px >= 0) ? y_px : 18;

  for (uint8_t n = 0u; n < count; ++n) {
    size_t slot = kMaxFood;
    uint16_t oldest_life = 0u;
    size_t oldest_idx = 0u;
    for (size_t i = 0u; i < kMaxFood; ++i) {
      if (!food_[i].active) {
        slot = i;
        break;
      }
      if (food_[i].life >= oldest_life) {
        oldest_life = food_[i].life;
        oldest_idx = i;
      }
    }
    if (slot >= kMaxFood) {
      slot = oldest_idx;
      const int32_t ox = geom_.um_to_px(food_[slot].x_um);
      const int32_t oy = geom_.um_to_px(food_[slot].y_um);
      dirty_.mark_rect_px(ox - 6, oy - 6, ox + 6, oy + 6);
    }

    const int32_t jx = rng_.next_range(-12, 12);
    const int32_t jy = rng_.next_range(-4, 6);
    const int32_t px = clamp_i32(cx_px + jx, 10, geom_.disp_w_px - 10);
    const int32_t py = clamp_i32(cy_px + jy, 8, (seabed_gy_ - 2) * geom_.cell_px);

    FoodPellet& p = food_[slot];
    p.active = true;
    p.x_um = geom_.px_to_um(px);
    p.y_um = geom_.px_to_um(py);
    p.vx_q4 = static_cast<int16_t>(rng_.next_range(-6, 6));
    p.vy_q4 = static_cast<int16_t>(rng_.next_range(4, 10));
    p.nutrition = 1u;
    p.life = 0u;
    dirty_.mark_rect_px(px - 6, py - 6, px + 6, py + 6);
    ++spawned;
  }

  emit_particles(ParticleKind::kSplash, cx_px, cy_px, 3u);
  return spawned;
}

void AsciiOceanWorld::poke_water_px(int32_t x_px, int32_t y_px, int32_t radius_px) {
  const int32_t px = (x_px >= 0) ? clamp_i32(x_px, 8, geom_.disp_w_px - 8) : (geom_.disp_w_px / 2);
  const int32_t py = (y_px >= 0) ? clamp_i32(y_px, 8, (seabed_gy_ - 2) * geom_.cell_px)
                                 : (geom_.disp_h_px / 2);
  const int32_t ox_um = geom_.px_to_um(px);
  const int32_t oy_um = geom_.px_to_um(py);
  const int32_t r_um = geom_.px_to_um(max_i32(radius_px, 16));
  const int64_t r2 = static_cast<int64_t>(r_um) * r_um;

  emit_particles(ParticleKind::kSplash, px, py, 5u);
  spawn_bubble(ox_um, oy_um, 1u);
  spawn_bubble(ox_um + 400, oy_um - 200, 0u);

  for (size_t i = 0u; i < kMaxFish; ++i) {
    FishEntity& f = fish_[i];
    if (!f.active) continue;
    const int64_t dx = static_cast<int64_t>(f.x_um) - ox_um;
    const int64_t dy = static_cast<int64_t>(f.y_um) - oy_um;
    if (dx * dx + dy * dy > r2) continue;

    int64_t sx = dx, sy = dy;
    if (sx == 0 && sy == 0) {
      sx = (f.facing_x >= 0) ? -120 : 120;
      sy = -60;
    }
    const int64_t m = (abs_i64(sx) > abs_i64(sy)) ? abs_i64(sx) : abs_i64(sy);
    f.startle_dx = static_cast<int8_t>(clamp_i32(static_cast<int32_t>((sx * 16) / m), -16, 16));
    f.startle_dy = static_cast<int8_t>(clamp_i32(static_cast<int32_t>((sy * 12) / m), -12, 12));
    f.startle_ticks = static_cast<uint8_t>(26u + rng_.next_bound(14u));
    if (f.startle_dx > 2) f.facing_x = 1;
    else if (f.startle_dx < -2) f.facing_x = -1;
    f.heading_ang64 = static_cast<uint8_t>(atan2_64(f.startle_dy, f.startle_dx));
    f.bubble_burst_rem = 3u;
    f.bubble_burst_cd = 0u;
  }
}

int32_t AsciiOceanWorld::trim_kelp_px(int32_t x_px, int32_t y_px, int32_t radius_cells) {
  const int32_t px = (x_px >= 0) ? clamp_i32(x_px, 0, geom_.disp_w_px - 1) : (geom_.disp_w_px / 2);
  const int32_t py = (y_px >= 0) ? clamp_i32(y_px, 0, geom_.disp_h_px - 1)
                                 : ((geom_.disp_h_px * 65) / 100);
  const int32_t gx = px / geom_.cell_px;
  const int32_t gy = py / geom_.cell_px;
  const int32_t cut = kelp_.trim(geom_, gx, gy, radius_cells, dirty_);
  if (cut > 0) {
    emit_particles(ParticleKind::kLeaf, px, py, static_cast<uint8_t>(min_i32(cut, 6)));
  }
  return cut;
}

int32_t AsciiOceanWorld::trim_kelp_all(uint8_t target_cells) {
  /* 全部水草统一剪到 target_cells（0 = 默认 43 格，约为出厂平均高度） */
  return kelp_.trim_all(geom_, target_cells, dirty_);
}

uint8_t AsciiOceanWorld::kelp_avg_cells() const {
  uint32_t sum = 0u;
  for (size_t i = 0u; i < kKelpColumns; ++i) {
    sum += kelp_.column(i).height_cells;
  }
  return static_cast<uint8_t>(sum / kKelpColumns);
}

size_t AsciiOceanWorld::export_kelp_heights(uint8_t* out, size_t max_count) const {
  return kelp_.export_heights(out, max_count);
}

size_t AsciiOceanWorld::restore_kelp_heights(const uint8_t* cells, size_t count) {
  return kelp_.restore_heights(geom_, cells, count, dirty_);
}

void AsciiOceanWorld::spawn_bubble(int32_t x_um, int32_t y_um, uint8_t tier) {
  size_t slot = kMaxBubbles;
  uint16_t oldest = 0u;
  size_t oldest_idx = 0u;
  for (size_t i = 0u; i < kMaxBubbles; ++i) {
    if (!bubbles_[i].active) {
      slot = i;
      break;
    }
    if (bubbles_[i].life >= oldest) {
      oldest = bubbles_[i].life;
      oldest_idx = i;
    }
  }
  if (slot >= kMaxBubbles) {
    slot = oldest_idx;
    const int32_t ox = geom_.um_to_px(bubbles_[slot].x_um);
    const int32_t oy = geom_.um_to_px(bubbles_[slot].y_um);
    dirty_.mark_rect_px(ox - 7, oy - 7, ox + 7, oy + 7);
  }
  BubbleObj& b = bubbles_[slot];
  b.active = true;
  b.x_um = clamp_i32(x_um, geom_.cell_um * 3, geom_.phys_w_um - geom_.cell_um * 3);
  b.y_um = clamp_i32(y_um, geom_.cell_um * 3, (seabed_gy_ - 1) * geom_.cell_um);
  b.vy_q4 = static_cast<int16_t>(-10 - static_cast<int32_t>(tier) * 2);
  b.tier = tier;
  b.life = 0u;
  const int32_t px = geom_.um_to_px(b.x_um);
  const int32_t py = geom_.um_to_px(b.y_um);
  dirty_.mark_rect_px(px - 7, py - 7, px + 7, py + 7);
}

void AsciiOceanWorld::emit_particles(ParticleKind kind, int32_t x_px, int32_t y_px, uint8_t count) {
  for (uint8_t n = 0u; n < count; ++n) {
    Particle& p = particles_[particle_cursor_];
    particle_cursor_ = static_cast<uint8_t>((particle_cursor_ + 1u) % kMaxParticles);
    if (p.life > 0u) mark_particle_dirty(p);

    p.kind = kind;
    p.x_px_q4 = static_cast<int16_t>(clamp_i32(x_px, 2, geom_.disp_w_px - 3) << 4);
    p.y_px_q4 = static_cast<int16_t>(clamp_i32(y_px, 2, geom_.disp_h_px - 3) << 4);
    if (kind == ParticleKind::kMunchText) {
      p.life = 30u;
      p.vx_px_q4 = 0;
      p.vy_px_q4 = -5;
    } else if (kind == ParticleKind::kLeaf) {
      p.life = static_cast<uint8_t>(22u + rng_.next_bound(14u));
      p.vx_px_q4 = static_cast<int8_t>(rng_.next_range(-10, 10));
      p.vy_px_q4 = static_cast<int8_t>(rng_.next_range(-12, -2));
    } else {
      p.life = static_cast<uint8_t>(12u + rng_.next_bound(8u));
      p.vx_px_q4 = static_cast<int8_t>(rng_.next_range(-14, 14));
      p.vy_px_q4 = static_cast<int8_t>(rng_.next_range(-16, -4));
    }
    mark_particle_dirty(p);
  }
}

void AsciiOceanWorld::try_emit_occasional_munch(int32_t x_px, int32_t y_px) {
  if (tick_ > last_munch_tick_ && (tick_ - last_munch_tick_) < kMunchCooldownTicks) {
    return;
  }
  if (rng_.next_bound(4u) != 0u) return; // Sporadic ~25% chance
  for (size_t i = 0u; i < kMaxParticles; ++i) {
    if (particles_[i].life > 0u && particles_[i].kind == ParticleKind::kMunchText) {
      return;
    }
  }
  last_munch_tick_ = tick_;
  emit_particles(ParticleKind::kMunchText,
                 clamp_i32(x_px, 24, geom_.disp_w_px - 24),
                 clamp_i32(y_px, 12, geom_.disp_h_px - 12), 1u);
}

void AsciiOceanWorld::get_mouth_um(const FishEntity& f, int32_t& mx, int32_t& my) const {
  mx = f.x_um + static_cast<int32_t>(f.facing_x) * static_cast<int32_t>(f.half_w_um);
  my = f.y_um;
}

FishVisual AsciiOceanWorld::make_visual(const FishEntity& f) const {
  FishVisual v{};
  v.species = f.species;
  v.stage = f.stage;
  v.facing_x = f.facing_x;
  v.anim_frame = f.anim_frame;
  v.wave_phase = f.wave_phase;
  v.wave_amp = (f.wing_ticks > 0u) ? 0u : f.wave_amp;
  v.blinking = (f.blink_ticks > 0u);
  v.biting = (f.bite_ticks > 0u);
  v.wings_spread = (f.wing_ticks > 0u);
  return v;
}

void AsciiOceanWorld::mark_fish_dirty(const FishEntity& f) {
  const FishVisual v = make_visual(f);
  const DirtyHalfExtents ext = detail::fish_dirty_extents(v);
  const int32_t px = geom_.um_to_px(f.x_um);
  const int32_t py = geom_.um_to_px(f.y_um);
  dirty_.mark_rect_px(px - ext.half_w, py - ext.half_top,
                      px + ext.half_w, py + ext.half_bot);
}

void AsciiOceanWorld::mark_particle_dirty(const Particle& p) {
  const int32_t px = static_cast<int32_t>(p.x_px_q4) >> 4;
  const int32_t py = static_cast<int32_t>(p.y_px_q4) >> 4;
  if (p.kind == ParticleKind::kMunchText) {
    dirty_.mark_rect_px(px - 24, py - 6, px + 24, py + 8);
  } else {
    dirty_.mark_rect_px(px - 4, py - 4, px + 4, py + 4);
  }
}

void AsciiOceanWorld::step_frame() {
  if (paused_) return;
  ++tick_;

  kelp_.tick(geom_, tick_, kelp_growth_enabled_, dirty_);
  step_food();
  for (size_t i = 0u; i < kMaxFish; ++i) {
    if (fish_[i].active) step_fish(i);
  }
  step_bubbles();
  step_particles();
}

void AsciiOceanWorld::step_food() {
  const int32_t floor_um = (seabed_gy_ - 1) * geom_.cell_um;
  for (size_t i = 0u; i < kMaxFood; ++i) {
    FoodPellet& p = food_[i];
    if (!p.active) continue;
    ++p.life;
    const int32_t old_x = geom_.um_to_px(p.x_um);
    const int32_t old_y = geom_.um_to_px(p.y_um);

    if (p.nutrition == 0u || p.life >= 1800u) {
      dirty_.mark_rect_px(old_x - 6, old_y - 6, old_x + 6, old_y + 6);
      p.active = false;
      continue;
    }

    // Gentle drift & sink in water
    if (p.y_um < floor_um) {
      const int32_t sway = sin64_q8(static_cast<int32_t>(tick_ + i * 11u)) >> 6;
      p.vx_q4 = clamp_i16((static_cast<int32_t>(p.vx_q4) * 7) / 8 + sway, -12, 12);
      p.vy_q4 = clamp_i16(static_cast<int32_t>(p.vy_q4) + 1, -8, 9);
      p.x_um = clamp_i32(p.x_um + static_cast<int32_t>(p.vx_q4) * 8,
                         geom_.cell_um * 3, geom_.phys_w_um - geom_.cell_um * 3);
      p.y_um = min_i32(floor_um, p.y_um + static_cast<int32_t>(p.vy_q4) * 8);
    } else {
      p.vx_q4 = 0;
      p.vy_q4 = 0;
    }

    const int32_t nx = geom_.um_to_px(p.x_um);
    const int32_t ny = geom_.um_to_px(p.y_um);
    if (nx != old_x || ny != old_y || ((tick_ & 15u) == 0u)) {
      dirty_.mark_rect_px(old_x - 6, old_y - 6, old_x + 6, old_y + 6);
      dirty_.mark_rect_px(nx - 6, ny - 6, nx + 6, ny + 6);
    }
  }
}

void AsciiOceanWorld::step_bubbles() {
  const int32_t top_um = geom_.cell_um * 3;
  for (size_t i = 0u; i < kMaxBubbles; ++i) {
    BubbleObj& b = bubbles_[i];
    if (!b.active) continue;
    ++b.life;
    const int32_t old_x = geom_.um_to_px(b.x_um);
    const int32_t old_y = geom_.um_to_px(b.y_um);

    const int32_t wobble = sin64_q8(static_cast<int32_t>(b.life * 3u + i * 13u)) >> 5;
    b.x_um = clamp_i32(b.x_um + wobble * 6, geom_.cell_um * 3, geom_.phys_w_um - geom_.cell_um * 3);
    b.y_um += static_cast<int32_t>(b.vy_q4) * 14;

    if (b.y_um <= top_um || b.life >= 240u) {
      dirty_.mark_rect_px(old_x - 7, old_y - 7, old_x + 7, old_y + 7);
      b.active = false;
      continue;
    }

    const int32_t nx = geom_.um_to_px(b.x_um);
    const int32_t ny = geom_.um_to_px(b.y_um);
    dirty_.mark_rect_px(old_x - 7, old_y - 7, old_x + 7, old_y + 7);
    dirty_.mark_rect_px(nx - 7, ny - 7, nx + 7, ny + 7);
  }
}

void AsciiOceanWorld::step_particles() {
  for (size_t i = 0u; i < kMaxParticles; ++i) {
    Particle& p = particles_[i];
    if (p.life == 0u) continue;
    mark_particle_dirty(p);
    --p.life;
    if (p.life == 0u) continue;

    p.x_px_q4 = static_cast<int16_t>(p.x_px_q4 + p.vx_px_q4);
    p.y_px_q4 = static_cast<int16_t>(p.y_px_q4 + p.vy_px_q4);
    if (p.kind != ParticleKind::kMunchText && p.vy_px_q4 < 24) {
      p.vy_px_q4 = static_cast<int8_t>(p.vy_px_q4 + 1);
    }
    mark_particle_dirty(p);
  }
}

void AsciiOceanWorld::step_fish(size_t idx) {
  FishEntity& f = fish_[idx];
  mark_fish_dirty(f);

  // 1) Blink, bite, wing-spread & wave phase timers
  if (f.bite_ticks > 0u) --f.bite_ticks;
  if (f.blink_ticks > 0u) {
    --f.blink_ticks;
  } else if (f.blink_cd > 0u) {
    --f.blink_cd;
  } else {
    f.blink_ticks = 4u;
    f.blink_cd = static_cast<uint16_t>(90u + rng_.next_bound(150u));
  }

  if (f.species == SpeciesId::kFlyingFish) {
    if (f.wing_ticks > 0u) {
      --f.wing_ticks;
    } else if (f.wing_cd > 0u) {
      --f.wing_cd;
    } else {
      f.wing_ticks = 32u;
      f.wing_cd = static_cast<uint16_t>(140u + rng_.next_bound(140u));
    }
  } else if (f.species == SpeciesId::kPuffer && f.stage != LifeStage::kFry) {
    // 河豚周期短暂鼓肚并吐一串小泡泡
    if (f.wing_ticks > 0u) {
      --f.wing_ticks;
    } else if (f.wing_cd > 0u) {
      --f.wing_cd;
    } else {
      f.wing_ticks = 45u;
      f.wing_cd = static_cast<uint16_t>(180u + rng_.next_bound(180u));
      f.bubble_burst_rem = 3u;
      f.bubble_burst_cd = 0u;
    }
  }

  const int32_t spd_mag = abs_i32(f.vx_q4) + abs_i32(f.vy_q4);
  const uint8_t wave_step = (f.startle_ticks > 0u) ? 4u : ((spd_mag > 10) ? 2u : 1u);
  f.wave_phase = static_cast<uint8_t>((f.wave_phase + wave_step) & 63u);

  const uint8_t anim_period = (f.startle_ticks > 0u) ? 3u : 7u;
  if (++f.anim_accum >= anim_period) {
    f.anim_accum = 0u;
    f.anim_frame = static_cast<uint8_t>((f.anim_frame + 1u) & 3u);
  }

  // 2) Continuous bubble bursts from fish mouth
  int32_t mx = 0, my = 0;
  get_mouth_um(f, mx, my);
  if (f.bubble_burst_rem > 0u) {
    if (f.bubble_burst_cd > 0u) {
      --f.bubble_burst_cd;
    } else {
      static constexpr uint8_t kTierLut[8] = {0u, 1u, 2u, 1u, 0u, 2u, 1u, 1u};
      const uint32_t r = rng_.next();
      const uint8_t tier = kTierLut[r & 7u];
      const int32_t jx = static_cast<int32_t>((r >> 3) % 721u) - 360;
      const int32_t jy = -160 - static_cast<int32_t>((r >> 12) % 220u);
      spawn_bubble(mx + jx, my + jy, tier);
      --f.bubble_burst_rem;
      f.bubble_burst_cd = static_cast<uint8_t>(3u + rng_.next_bound(4u));
    }
  } else {
    if (f.bubble_idle_cd > 0u) {
      --f.bubble_idle_cd;
    } else {
      f.bubble_idle_cd = static_cast<uint8_t>(95u + rng_.next_bound(120u));
      f.bubble_burst_rem = static_cast<uint8_t>(2u + rng_.next_bound(3u));
      f.bubble_burst_cd = 0u;
    }
  }

  // 3) Steering decision: Startle > Forage Food > Cruise + Schooling + Species personality
  int32_t steer_x = 0;
  int32_t steer_y = 0;
  int32_t target_speed = 7;

  if (f.startle_ticks > 0u) {
    --f.startle_ticks;
    steer_x = f.startle_dx;
    steer_y = f.startle_dy;
    target_speed = clamp_i32(11 + (static_cast<int32_t>(f.startle_ticks) >> 2), 11, 18);
  } else {
    // Search nearest food pellet
    const int32_t sense_r = (f.species == SpeciesId::kBass) ? (56 * geom_.cell_um)
                                                            : (44 * geom_.cell_um);
    int32_t best_d = sense_r;
    size_t food_idx = kMaxFood;
    for (size_t fi = 0u; fi < kMaxFood; ++fi) {
      if (!food_[fi].active || food_[fi].nutrition == 0u) continue;
      const int32_t d = abs_i32(food_[fi].x_um - mx) + abs_i32(food_[fi].y_um - my);
      if (d < best_d) {
        best_d = d;
        food_idx = fi;
      }
    }

    if (food_idx < kMaxFood) {
      FoodPellet& target = food_[food_idx];
      const int32_t dx = target.x_um - mx;
      const int32_t dy = target.y_um - my;
      const int32_t bite_reach = geom_.cell_um * 4;
      if (abs_i32(dx) + abs_i32(dy) <= bite_reach) {
        // Eat pellet!
        target.nutrition = 0u;
        f.bite_ticks = 10u;
        f.bubble_burst_rem = 3u;
        f.bubble_burst_cd = 0u;
        const int32_t fx_px = geom_.um_to_px(target.x_um);
        const int32_t fy_px = geom_.um_to_px(target.y_um);
        dirty_.mark_rect_px(fx_px - 6, fy_px - 6, fx_px + 6, fy_px + 6);
        emit_particles(ParticleKind::kSplash, fx_px, fy_px, 2u);
        try_emit_occasional_munch(geom_.um_to_px(mx),
                                  geom_.um_to_px(f.y_um - static_cast<int32_t>(f.half_h_um)) - 10);
      } else {
        steer_x = dx / geom_.cell_um;
        steer_y = dy / geom_.cell_um;
        target_speed = (f.species == SpeciesId::kBass || f.species == SpeciesId::kFlyingFish) ? 13 : 11;
      }
    } else {
      // Gentle wander
      if (f.wander_timer == 0u) {
        f.wander_timer = static_cast<uint8_t>(40u + rng_.next_bound(65u));
        const int32_t turn_bias = ((rng_.next_bound(5u) == 0u) ? -f.facing_x : f.facing_x);
        f.wander_dx = static_cast<int8_t>(turn_bias * rng_.next_range(8, 15));
        f.wander_dy = static_cast<int8_t>(rng_.next_range(-4, 4));
      } else {
        --f.wander_timer;
      }

      steer_x = f.wander_dx;
      steer_y = f.wander_dy;

      // Schooling separation & mild alignment
      const int32_t sep_r = 12 * geom_.cell_um;
      for (size_t oi = 0u; oi < kMaxFish; ++oi) {
        if (oi == idx || !fish_[oi].active) continue;
        const int32_t dx = fish_[oi].x_um - f.x_um;
        const int32_t dy = fish_[oi].y_um - f.y_um;
        const int32_t d = abs_i32(dx) + abs_i32(dy);
        if (d > 0 && d < sep_r) {
          const int32_t push = (sep_r - d) / (geom_.cell_um * 2) + 1;
          steer_x += (dx >= 0) ? -push : push;
          steer_y += (dy >= 0) ? -push : push;
        }
      }

      // Species personality: Clownfish stays cozy near real swaying ASCII kelp!
      if (f.species == SpeciesId::kClownfish) {
        if (f.home_x_um < 0 || f.home_cd == 0u) {
          kelp_.find_nearest_shelter_um(geom_, f.x_um, f.y_um, f.home_x_um, f.home_y_um);
          f.home_cd = 120u;
        } else {
          --f.home_cd;
        }
        if (f.home_x_um >= 0) {
          const int32_t hdx = f.home_x_um - f.x_um;
          const int32_t hdy = f.home_y_um - f.y_um;
          if (abs_i32(hdx) + abs_i32(hdy) > 14 * geom_.cell_um) {
            steer_x += clamp_i32(hdx / (geom_.cell_um * 3), -6, 6);
            steer_y += clamp_i32(hdy / (geom_.cell_um * 3), -4, 4);
          }
        }
      } else if (f.species == SpeciesId::kFlyingFish) {
        // Prefers upper ocean layer
        const int32_t pref_y = (geom_.phys_h_um * 28) / 100;
        steer_y += clamp_i32((pref_y - f.y_um) / (geom_.cell_um * 6), -3, 3);
        target_speed = (f.wing_ticks > 0u) ? 10 : 8;
      } else if (f.species == SpeciesId::kGlowFish || f.species == SpeciesId::kDragonFish) {
        target_speed = 6; // Serene majestic legendary centerpiece
      } else if (f.species == SpeciesId::kLanternFish) {
        // 深海灯笼鱼偏好中下层暗水域
        const int32_t pref_y = (geom_.phys_h_um * 68) / 100;
        steer_y += clamp_i32((pref_y - f.y_um) / (geom_.cell_um * 6), -3, 3);
        target_speed = 6;
      } else if (f.species == SpeciesId::kSeaTurtle) {
        // 海龟慢速巡游，偏好中下层（贴近海床却不触底）
        const int32_t pref_y = (geom_.phys_h_um * 72) / 100;
        steer_y += clamp_i32((pref_y - f.y_um) / (geom_.cell_um * 10), -2, 2);
        target_speed = 4;
      } else if (f.species == SpeciesId::kAngelfish) {
        // 神仙鱼优雅悬浮在中层
        const int32_t pref_y = (geom_.phys_h_um * 48) / 100;
        steer_y += clamp_i32((pref_y - f.y_um) / (geom_.cell_um * 8), -2, 2);
        target_speed = 5;
      } else if (f.species == SpeciesId::kPuffer) {
        target_speed = (f.wing_ticks > 0u) ? 3 : 6;
      } else if (f.species == SpeciesId::kGuppy) {
        target_speed = 9;
      } else if (f.species == SpeciesId::kBlueTang) {
        target_speed = 8;
      } else if (f.species == SpeciesId::kKoi) {
        target_speed = 6;
      }
    }
  }

  // Soft wall margin avoidance before hitting edges
  const int32_t pad_x = static_cast<int32_t>(f.half_w_um) + geom_.cell_um * 3;
  const int32_t pad_top = static_cast<int32_t>(f.half_h_um) + geom_.cell_um * 6;
  const int32_t pad_bot = seabed_gy_ * geom_.cell_um - static_cast<int32_t>(f.half_h_um) - geom_.cell_um * 4;

  if (f.x_um < pad_x + geom_.cell_um * 8) steer_x += 8;
  if (f.x_um > geom_.phys_w_um - pad_x - geom_.cell_um * 8) steer_x -= 8;
  if (f.y_um < pad_top + geom_.cell_um * 6) steer_y += 6;
  if (f.y_um > pad_bot - geom_.cell_um * 6) steer_y -= 6;

  // 4) Smooth heading & fixed-point velocity integration
  if (steer_x != 0 || steer_y != 0) {
    const int32_t target_ang = atan2_64(steer_y, steer_x);
    int32_t diff = (target_ang - static_cast<int32_t>(f.heading_ang64)) & 63;
    if (diff >= 32) diff -= 64;
    diff = clamp_i32(diff, -3, 3);
    f.heading_ang64 = static_cast<uint8_t>((static_cast<int32_t>(f.heading_ang64) + diff) & 63);
  }

  const int32_t ux = cos64_q8(f.heading_ang64);
  const int32_t uy = sin64_q8(f.heading_ang64);
  if (ux > 36) f.facing_x = 1;
  else if (ux < -36) f.facing_x = -1;

  const int32_t tvx = (ux * target_speed) >> 8;
  const int32_t tvy = (uy * target_speed) >> 8;
  f.vx_q4 = clamp_i16(static_cast<int32_t>(f.vx_q4) + (tvx - static_cast<int32_t>(f.vx_q4)) / 3, -32, 32);
  f.vy_q4 = clamp_i16(static_cast<int32_t>(f.vy_q4) + (tvy - static_cast<int32_t>(f.vy_q4)) / 3, -24, 24);

  const int32_t nx = f.x_um + static_cast<int32_t>(f.vx_q4) * 14;
  const int32_t ny = f.y_um + static_cast<int32_t>(f.vy_q4) * 14;

  if (nx < pad_x || nx > geom_.phys_w_um - pad_x) {
    f.vx_q4 = static_cast<int16_t>(-f.vx_q4 / 2);
    f.facing_x = (nx < pad_x) ? 1 : -1;
    f.heading_ang64 = (f.facing_x >= 0) ? 0u : 32u;
    f.wander_dx = static_cast<int8_t>(f.facing_x * 10);
  }
  f.x_um = clamp_i32(nx, pad_x, geom_.phys_w_um - pad_x);
  f.y_um = clamp_i32(ny, pad_top, pad_bot);

  mark_fish_dirty(f);
}

void AsciiOceanWorld::render_background_strip(const StripRect& sr, uint16_t* dst) const {
  // Pure #000000 transparent prism background
  std::memset(dst, 0, static_cast<size_t>(sr.span_w_px * sr.strip_h_px) * sizeof(uint16_t));

  const int32_t x0_px = sr.x0_px;
  const int32_t y0_px = sr.y0_px;
  const int32_t x1_px = x0_px + sr.span_w_px - 1;
  const int32_t y1_px = y0_px + sr.strip_h_px - 1;

  // 像素风海底砂层：顶边 1px 亮沙线 + 暗沙主体 + 稀疏鹅卵石/贝壳亮点
  const int32_t bed_y0 = seabed_gy_ * geom_.cell_px;
  if (y1_px >= bed_y0) {
    const uint16_t sand_hi = detail::pack_rgb565(104, 92, 72, big_endian_rgb565_);
    const uint16_t sand_lo = detail::pack_rgb565(46, 42, 36, big_endian_rgb565_);
    const int32_t fill_y0 = max_i32(bed_y0, y0_px);
    for (int32_t y = fill_y0; y <= y1_px; ++y) {
      detail::fill_rect_clip(sr, dst, x0_px, y, sr.span_w_px, 1,
                             (y == bed_y0) ? sand_hi : sand_lo);
    }
    // 鹅卵石：坐标 hash 决定布点与颜色，跨条带稳定（同坐标同结果）
    const int32_t gx0 = (x0_px / 4) * 4;
    const int32_t gy0 = (fill_y0 / 4) * 4;
    for (int32_t gy = gy0; gy <= y1_px; gy += 4) {
      for (int32_t gx = gx0; gx <= x1_px; gx += 4) {
        const uint8_t h = cell_coord_hash(gx / 4, gy / 4);
        if ((h & 7u) >= 2u) continue; ///< 1/4 概率有石头
        const uint16_t peb = ((h >> 4) & 3u) == 0u ? ascii_pal_[6]   ///< 暖色贝壳
                            : ((h >> 4) & 3u) == 1u ? ascii_pal_[9]  ///< 砂色石
                                                    : sand_hi;
        detail::fill_rect_clip(sr, dst, gx, gy, 2, 2, peb);
      }
    }
  }

  kelp_.render_strip(geom_, sr, tick_, ascii_pal_, big_endian_rgb565_, dst);
}

void AsciiOceanWorld::compose_strip(const StripRect& sr, uint16_t* dst) const {
  // Layer 1: Background (#000000 + seabed + swaying kelp)
  render_background_strip(sr, dst);

  // Layer 2: 鱼粮颗粒（2x2 像素碎屑，周期性闪一下高光）
  const uint16_t food_hi = detail::pack_rgb565(255, 246, 178, big_endian_rgb565_);
  const uint16_t food_lo = detail::pack_rgb565(252, 198, 62, big_endian_rgb565_);
  for (size_t i = 0u; i < kMaxFood; ++i) {
    const FoodPellet& p = food_[i];
    if (!p.active || p.nutrition == 0u) continue;
    const int32_t cx = geom_.um_to_px(p.x_um);
    const int32_t cy = geom_.um_to_px(p.y_um);
    if (cy + 6 < sr.y0_px || cy - 6 >= sr.y0_px + sr.strip_h_px) continue;
    const bool twinkle = (((tick_ >> 4) & 3u) == 0u);
    detail::fill_rect_clip(sr, dst, cx, cy, 2, 2, twinkle ? food_hi : food_lo);
    detail::plot_clip(sr, dst, cx + 2, cy + 2,
                      detail::pack_rgb565(190, 142, 34, big_endian_rgb565_));
  }

  // Layer 3: 像素实体鱼（普通/稀有/史诗先画，传说鱼最后画在最上层！）
  for (int pass = 0; pass < 2; ++pass) {
    for (size_t i = 0u; i < kMaxFish; ++i) {
      const FishEntity& f = fish_[i];
      if (!f.active) continue;
      const bool is_top = is_legendary_species(f.species);
      if ((pass == 0 && is_top) || (pass == 1 && !is_top)) continue;
      const FishVisual vis = make_visual(f);
      const int32_t ax = geom_.um_to_px(f.x_um);
      const int32_t ay = geom_.um_to_px(f.y_um);
      detail::draw_fish_strip(sr, ax, ay, vis,
                              species_pal_[static_cast<size_t>(f.species)],
                              tick_, big_endian_rgb565_, dst);
    }
  }

  // Layer 4: Rising luminous bubbles ON TOP of fish
  for (size_t i = 0u; i < kMaxBubbles; ++i) {
    const BubbleObj& b = bubbles_[i];
    if (!b.active) continue;
    const int32_t cx = geom_.um_to_px(b.x_um);
    const int32_t cy = geom_.um_to_px(b.y_um);
    detail::draw_glow_bubble(sr, cx, cy, b.tier, big_endian_rgb565_, dst);
  }

  // Layer 5: 粒子（水花、剪下来的碎叶、偶发的 *munch* 浮字）
  const uint16_t c_splash = detail::pack_rgb565(180, 248, 255, big_endian_rgb565_);
  const uint16_t c_leaf   = detail::pack_rgb565(76, 224, 114, big_endian_rgb565_);
  const uint16_t c_leaf2  = detail::pack_rgb565(40, 150, 78, big_endian_rgb565_);
  for (size_t i = 0u; i < kMaxParticles; ++i) {
    const Particle& p = particles_[i];
    if (p.life == 0u) continue;
    const int32_t px = static_cast<int32_t>(p.x_px_q4) >> 4;
    const int32_t py = static_cast<int32_t>(p.y_px_q4) >> 4;
    if (p.kind == ParticleKind::kMunchText) {
      detail::draw_munch_popup(sr, px, py, p.life, big_endian_rgb565_, dst);
    } else if (p.kind == ParticleKind::kLeaf) {
      // 碎叶：2x2 像素叶片，旋转下落感由两色错位表现
      detail::plot_clip(sr, dst, px, py, c_leaf);
      detail::plot_clip(sr, dst, px + 1, py, c_leaf2);
      detail::plot_clip(sr, dst, px, py + 1, c_leaf2);
      detail::plot_clip(sr, dst, px + 1, py + 1, c_leaf);
    } else {
      detail::plot_clip(sr, dst, px, py, c_splash);
      if (p.life > 5u) detail::plot_clip(sr, dst, px + 1, py, c_splash);
    }
  }
}

bool AsciiOceanWorld::render_frame(uint16_t* strip_buf_a,
                                   uint16_t* strip_buf_b,
                                   StripSubmitFn cb,
                                   void* user,
                                   bool force_full) {
  if (strip_buf_a == nullptr || cb == nullptr) return false;

  const int32_t sc_cnt = min_i32(geom_.strip_count(), kMaxStrips);
  const uint64_t dirty_mask = dirty_.strip_mask();
  uint16_t* cur_buf = strip_buf_a;
  const bool ping_pong = (strip_buf_b != nullptr);

  for (int32_t s = 0; s < sc_cnt; ++s) {
    if (!force_full && ((dirty_mask & (1ULL << s)) == 0ULL)) continue;
    const int32_t y0 = s * geom_.strip_h_px;
    const int32_t sh = min_i32(geom_.strip_h_px, geom_.disp_h_px - y0);
    int32_t x0 = 0;
    int32_t x1 = geom_.disp_w_px - 1;
    if (!force_full) {
      const DirtyColSpan& span = dirty_.col_span(s);
      if (!span.is_dirty()) continue;
      x0 = static_cast<int32_t>(span.min_x) & ~1;
      x1 = min_i32(geom_.disp_w_px - 1, static_cast<int32_t>(span.max_x) | 1);
    }
    const int32_t span_w = x1 - x0 + 1;
    const StripRect sr{x0, y0, span_w, sh};
    compose_strip(sr, cur_buf);
    // cb 返回 false = 提交失败（上一条 DMA 超时未回收或驱动报错）。此刻滞留的
    // DMA 很可能仍在读取两块乒乓缓冲之一，继续 compose 会把撕裂内容写进正在
    // 传输的缓冲；必须立即中止且不清 dirty，由调用方安排下一帧整屏重画恢复。
    if (!cb(s, x0, y0, span_w, sh, cur_buf, user)) {
      return false;
    }
    if (ping_pong) cur_buf = (cur_buf == strip_buf_a) ? strip_buf_b : strip_buf_a;
  }

  dirty_.clear();
  return true;
}

OceanStats AsciiOceanWorld::stats() const {
  OceanStats st{};
  st.tick = tick_;
  st.paused = paused_;
  for (size_t i = 0u; i < kMaxFish; ++i)      if (fish_[i].active) ++st.fish_count;
  for (size_t i = 0u; i < kMaxFood; ++i)      if (food_[i].active) ++st.food_count;
  for (size_t i = 0u; i < kMaxBubbles; ++i)   if (bubbles_[i].active) ++st.bubble_count;
  for (size_t i = 0u; i < kMaxParticles; ++i) if (particles_[i].life > 0u) ++st.particle_count;
  return st;
}

} // namespace ascii_ocean
