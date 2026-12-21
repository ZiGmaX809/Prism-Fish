/**
 * @file kelp_field.cpp
 * @brief 10-column dynamic swaying & trimmable ASCII ocean kelp simulation and renderer.
 */

#include "ascii_ocean/ocean_world.hpp"

#include "ascii_ocean/draw_5x7.hpp"

namespace ascii_ocean {

namespace {

/* 每格生长所需秒数：4 分钟长 1 格（2px），从出厂高度长满约 4.4 小时鱼缸运行时间 */
inline constexpr uint16_t kKelpGrowPeriodSec = 240u;

} // namespace

void KelpField::reset(const BoardGeometry& geom, int32_t seabed_gy) {
  static constexpr uint8_t kInitPct[kKelpColumns] = {
      30u, 44u, 24u, 48u, 36u, 40u, 50u, 28u, 42u, 32u};
  static constexpr KelpKind kInitKind[kKelpColumns] = {
      KelpKind::kRibbonKelp,  KelpKind::kFeatherWeed, KelpKind::kCoralKelp,
      KelpKind::kRibbonKelp,  KelpKind::kGlowKelp,    KelpKind::kFeatherWeed,
      KelpKind::kRibbonKelp,  KelpKind::kCoralKelp,   KelpKind::kGlowKelp,
      KelpKind::kFeatherWeed,
  };

  const int32_t span_x = geom.grid_w - 16;
  const int32_t base_gy = clamp_i32(seabed_gy - 1, 8, geom.grid_h - 2);
  const uint8_t max_h = static_cast<uint8_t>(clamp_i32(seabed_gy - 8, 8, 200));
  const int32_t depth_ref = base_gy + 1;

  for (size_t i = 0u; i < kKelpColumns; ++i) {
    KelpColumn& col = cols_[i];
    col.gx = static_cast<uint8_t>(
        8 + (span_x * static_cast<int32_t>(i) + span_x / 2) /
                static_cast<int32_t>(kKelpColumns));
    col.base_gy = static_cast<uint8_t>(base_gy);
    col.max_cells = max_h;
    const int32_t init_h = (depth_ref * static_cast<int32_t>(kInitPct[i])) / 100;
    col.height_cells = static_cast<uint8_t>(clamp_i32(init_h, 6, max_h));
    // Stagger growth phase cleanly inside [0 .. kKelpGrowPeriodSec - 1]
    col.grow_sec = static_cast<uint16_t>((i * 7u) % kKelpGrowPeriodSec);
    col.kind = kInitKind[i];
  }
}

void KelpField::tick(const BoardGeometry& geom, uint32_t tick,
                     bool allow_growth, DirtyTracker& dirty) {
  // Mark kelp columns dirty when sway_step (= tick >> 4) changes,
  // or slightly faster for glowing kelp breath shimmer
  if ((tick & 15u) == 0u) {
    for (size_t i = 0u; i < kKelpColumns; ++i) {
      const KelpColumn& col = cols_[i];
      if (col.height_cells == 0u) continue;
      const int32_t cx_px = static_cast<int32_t>(col.gx) * geom.cell_px;
      const int32_t y0 =
          (static_cast<int32_t>(col.base_gy) - static_cast<int32_t>(col.height_cells)) *
          geom.cell_px;
      const int32_t y1 = static_cast<int32_t>(col.base_gy + 1) * geom.cell_px;
      dirty.mark_rect_px(cx_px - 10, y0 - 16, cx_px + 12, y1 + 8);
    }
  }

  // Gentle 1 Hz kelp growth
  if (allow_growth && (tick % 30u) == 0u) {
    for (size_t i = 0u; i < kKelpColumns; ++i) {
      KelpColumn& col = cols_[i];
      if (col.height_cells < col.max_cells) {
        if (++col.grow_sec >= kKelpGrowPeriodSec) {
          col.grow_sec = 0u;
          ++col.height_cells;
          const int32_t cx_px = static_cast<int32_t>(col.gx) * geom.cell_px;
          const int32_t y0 =
              (static_cast<int32_t>(col.base_gy) - static_cast<int32_t>(col.height_cells)) *
              geom.cell_px;
          dirty.mark_rect_px(cx_px - 8, y0 - 14, cx_px + 10,
                             static_cast<int32_t>(col.base_gy + 1) * geom.cell_px + 8);
        }
      }
    }
  }
}

int32_t KelpField::trim_all(const BoardGeometry& geom, uint8_t target_cells,
                            DirtyTracker& dirty) {
  int32_t trimmed = 0;
  for (size_t i = 0u; i < kKelpColumns; ++i) {
    KelpColumn& col = cols_[i];
    if (col.height_cells == 0u) continue;
    /* 每株独立夹取：不能超过各自的 max_cells，也不能剪到 4 格以下 */
    const int32_t target = clamp_i32(static_cast<int32_t>(target_cells), 4,
                                     static_cast<int32_t>(col.max_cells));
    if (target >= static_cast<int32_t>(col.height_cells)) continue;
    const int32_t cut = static_cast<int32_t>(col.height_cells) - target;
    const int32_t tip_gy =
        static_cast<int32_t>(col.base_gy) - static_cast<int32_t>(col.height_cells) + 1;
    const int32_t old_top_px = (tip_gy - 1) * geom.cell_px;
    col.height_cells = static_cast<uint8_t>(target);
    col.grow_sec = 0u; /* 剪过之后重新计时，避免立刻又长一格 */
    const int32_t cx_px = static_cast<int32_t>(col.gx) * geom.cell_px;
    dirty.mark_rect_px(cx_px - 8, old_top_px - 14, cx_px + 10,
                       static_cast<int32_t>(col.base_gy + 1) * geom.cell_px + 8);
    trimmed += cut;
  }
  return trimmed;
}

size_t KelpField::export_heights(uint8_t* out, size_t max_count) const {
  if ((out == nullptr) || (max_count == 0u)) {
    return 0u;
  }
  const size_t limit = (max_count < kKelpColumns) ? max_count : kKelpColumns;
  for (size_t i = 0u; i < limit; ++i) {
    out[i] = cols_[i].height_cells;
  }
  return limit;
}

size_t KelpField::restore_heights(const BoardGeometry& geom, const uint8_t* cells,
                                  size_t count, DirtyTracker& dirty) {
  if ((cells == nullptr) || (count == 0u)) {
    return 0u;
  }
  const size_t limit = (count > kKelpColumns) ? kKelpColumns : count;
  for (size_t i = 0u; i < limit; ++i) {
    KelpColumn& col = cols_[i];
    /* 存档里的高度只信一半：逐株夹回合法范围，防止坏数据画出负坐标的水草 */
    const int32_t target =
        clamp_i32(static_cast<int32_t>(cells[i]), 4, static_cast<int32_t>(col.max_cells));
    const int32_t base_px = static_cast<int32_t>(col.base_gy + 1u) * geom.cell_px;
    const int32_t old_top_px =
        (static_cast<int32_t>(col.base_gy) - static_cast<int32_t>(col.height_cells)) *
        geom.cell_px;
    const int32_t new_top_px =
        (static_cast<int32_t>(col.base_gy) - target) * geom.cell_px;
    col.height_cells = static_cast<uint8_t>(target);
    col.grow_sec = 0u; /* 和修剪一样重新计时，避免刚恢复就又长一格 */
    const int32_t cx_px = static_cast<int32_t>(col.gx) * geom.cell_px;
    /* 新旧草尖谁更高就把脏区画到谁：长高了要补画新叶，剪短了要擦掉旧叶 */
    const int32_t top_px = (old_top_px < new_top_px) ? old_top_px : new_top_px;
    dirty.mark_rect_px(cx_px - 8, top_px - 14, cx_px + 10, base_px + 8);
  }
  return limit;
}

int32_t KelpField::trim(const BoardGeometry& geom, int32_t gx, int32_t gy,
                        int32_t r, DirtyTracker& dirty) {
  r = clamp_i32(r, 1, 16);
  int32_t trimmed = 0;
  for (size_t i = 0u; i < kKelpColumns; ++i) {
    KelpColumn& col = cols_[i];
    if (abs_i32(static_cast<int32_t>(col.gx) - gx) > r) continue;
    const int32_t tip_gy =
        static_cast<int32_t>(col.base_gy) - static_cast<int32_t>(col.height_cells) + 1;
    if (gy >= tip_gy - 4 && gy <= static_cast<int32_t>(col.base_gy)) {
      const int32_t target_h = clamp_i32(static_cast<int32_t>(col.base_gy) - gy, 4,
                                         static_cast<int32_t>(col.max_cells));
      if (target_h < static_cast<int32_t>(col.height_cells)) {
        const int32_t cut = static_cast<int32_t>(col.height_cells) - target_h;
        const int32_t old_top_px = (tip_gy - 1) * geom.cell_px;
        col.height_cells = static_cast<uint8_t>(target_h);
        col.grow_sec = 0u;
        const int32_t cx_px = static_cast<int32_t>(col.gx) * geom.cell_px;
        dirty.mark_rect_px(cx_px - 8, old_top_px - 14, cx_px + 10,
                           static_cast<int32_t>(col.base_gy + 1) * geom.cell_px + 8);
        trimmed += cut;
      }
    }
  }
  return trimmed;
}

bool KelpField::find_nearest_shelter_um(const BoardGeometry& geom,
                                        int32_t x_um, int32_t y_um,
                                        int32_t& out_x_um, int32_t& out_y_um) const {
  int32_t best_dist = 0x7FFFFFFF;
  bool found = false;
  for (size_t i = 0u; i < kKelpColumns; ++i) {
    const KelpColumn& k = cols_[i];
    if (k.height_cells < 6u) continue;
    const int32_t mid_gy =
        static_cast<int32_t>(k.base_gy) - static_cast<int32_t>(k.height_cells / 2u);
    const int32_t kx = geom.cell_center_um(k.gx);
    const int32_t ky = geom.cell_center_um(mid_gy);
    const int32_t d = abs_i32(kx - x_um) + abs_i32(ky - y_um);
    if (d < best_dist) {
      best_dist = d;
      out_x_um = kx;
      out_y_um = ky;
      found = true;
    }
  }
  return found;
}

void KelpField::render_strip(const BoardGeometry& geom, const StripRect& sr,
                             uint32_t tick, const uint16_t ascii_pal[12],
                             bool big_endian, uint16_t* dst) const {
  const int32_t x0_px = sr.x0_px;
  const int32_t y0_px = sr.y0_px;
  const int32_t x1_px = x0_px + sr.span_w_px - 1;
  const int32_t y1_px = y0_px + sr.strip_h_px - 1;
  const uint32_t sway_step = tick >> 4;

  // 普通阔叶海带配色
  const uint16_t col_stem  = ascii_pal[3]; ///< 茎：健康绿
  const uint16_t col_leaf  = ascii_pal[2]; ///< 叶片与芽尖：亮绿
  const uint16_t col_amber = ascii_pal[4]; ///< 过繁叶片：琥珀
  const uint16_t col_over  = ascii_pal[5]; ///< 过繁芽尖：橙

  // 细羽水草配色（翠嫩青绿）
  const uint16_t col_feather_stem = detail::pack_rgb565(38, 178, 128, big_endian);
  const uint16_t col_feather_leaf = ascii_pal[8]; ///< vibrant mint

  // 稀有赤焰珊瑚藻配色
  const uint16_t col_coral_stem = detail::pack_rgb565(212, 74, 96, big_endian);
  const uint16_t col_coral_tip  = detail::pack_rgb565(255, 134, 152, big_endian);
  const uint16_t col_coral_hi   = detail::pack_rgb565(255, 196, 168, big_endian);

  // 史诗幽光星草配色（蓝青荧光 + 呼吸微光）
  const uint16_t col_glow_stem = detail::pack_rgb565(32, 164, 198, big_endian);
  const uint16_t col_glow_leaf = ascii_pal[0]; ///< bright aqua
  const uint16_t col_glow_core = detail::pack_rgb565(212, 255, 255, big_endian);
  static constexpr uint8_t kGlowPulse[8] = {12, 18, 26, 34, 34, 26, 18, 12};

  for (size_t i = 0u; i < kKelpColumns; ++i) {
    const KelpColumn& k = cols_[i];
    if (k.height_cells == 0u) continue;
    const int32_t base_x = static_cast<int32_t>(k.gx) * geom.cell_px;
    if (base_x + 11 < x0_px || base_x - 8 > x1_px) continue;

    const int32_t base_y_px = static_cast<int32_t>(k.base_gy) * geom.cell_px;
    const int32_t top_y_px =
        (static_cast<int32_t>(k.base_gy) - static_cast<int32_t>(k.height_cells) + 1) *
        geom.cell_px;
    if (top_y_px - 10 > y1_px || base_y_px + 7 < y0_px) continue;

    const uint8_t col_thr = (k.max_cells > 0u)
                                ? static_cast<uint8_t>((static_cast<int32_t>(k.max_cells) * 3) / 4)
                                : 8u;
    const bool stalk_overgrown = (k.height_cells > col_thr);
    const int32_t total_px = base_y_px - top_y_px + 2;
    const int32_t segs = (total_px + 6) / 7;

    for (int32_t s = 0; s < segs; ++s) {
      const int32_t gy_px = base_y_px - 5 - s * 7;
      if (gy_px + 7 < y0_px || gy_px - 4 > y1_px) continue;

      const bool is_tip = (s == segs - 1);
      const int32_t cell_h_here = (s * 7) / geom.cell_px + 1;
      const bool seg_over = stalk_overgrown && (cell_h_here > static_cast<int32_t>(col_thr) - 2);
      const uint32_t ph =
          (sway_step + static_cast<uint32_t>(s) + static_cast<uint32_t>(i)) & 3u;
      const int32_t sway_dx = (ph == 1u) ? 1 : ((ph == 3u) ? -1 : 0);

      switch (k.kind) {
        case KelpKind::kFeatherWeed: {
          // 细羽水草：1px 柔韧细茎 + 双侧对称羽状细叶，轻盈摇曳
          const int32_t fx = base_x + sway_dx;
          detail::fill_rect_clip(sr, dst, fx, gy_px, 1, 7, col_feather_stem);
          const uint16_t lc = seg_over ? col_amber : col_feather_leaf;
          detail::fill_rect_clip(sr, dst, fx - 3, gy_px + 1, 3, 1, lc);
          detail::fill_rect_clip(sr, dst, fx + 1, gy_px + 3, 3, 1, lc);
          detail::fill_rect_clip(sr, dst, fx - 2, gy_px + 5, 2, 1, lc);
          if (is_tip) {
            detail::fill_rect_clip(sr, dst, fx - 1, gy_px - 2, 3, 2,
                                   seg_over ? col_over : lc);
          }
          break;
        }

        case KelpKind::kCoralKelp: {
          // 稀有赤焰珊瑚藻：暖红珊瑚主干 + 向上分叉小枝 + 亮橙粉尖端
          const int32_t cx = base_x + (sway_dx >> 1);
          detail::fill_rect_clip(sr, dst, cx, gy_px, 2, 7, col_coral_stem);
          const bool side_r = (((s + static_cast<int32_t>(i)) & 1) != 0);
          const int32_t bx = side_r ? (cx + 2) : (cx - 4);
          detail::fill_rect_clip(sr, dst, bx, gy_px + 3, 4, 2, col_coral_stem);
          detail::fill_rect_clip(sr, dst, side_r ? (cx + 4) : (cx - 4), gy_px + 1,
                                 2, 3, seg_over ? col_coral_hi : col_coral_tip);
          if (is_tip) {
            detail::fill_rect_clip(sr, dst, cx - 2, gy_px - 2, 2, 3, col_coral_hi);
            detail::fill_rect_clip(sr, dst, cx + 2, gy_px - 3, 2, 3, col_coral_hi);
            detail::fill_rect_clip(sr, dst, cx, gy_px - 2, 2, 2, col_coral_tip);
          }
          break;
        }

        case KelpKind::kGlowKelp: {
          // 史诗幽光星草：青蓝茎 + 纤长叶 + 会呼吸发光的星点叶尖
          const int32_t gx = base_x + sway_dx;
          detail::fill_rect_clip(sr, dst, gx, gy_px, 2, 7, col_glow_stem);
          const int32_t lx = gx + (((s + static_cast<int32_t>(i)) & 1) ? 2 : -3);
          detail::fill_rect_clip(sr, dst, lx, gy_px + 2, 3, 2, col_glow_leaf);
          const bool show_star = is_tip || ((s & 1) == 1);
          if (show_star) {
            const int32_t sx = is_tip ? gx : (lx + 1);
            const int32_t sy = is_tip ? (gy_px - 2) : (gy_px + 1);
            const uint8_t p = kGlowPulse[(sway_step + static_cast<uint32_t>(s) + static_cast<uint32_t>(i)) & 7u];
            const uint8_t pr = p;
            const uint8_t pg = static_cast<uint8_t>(p * 4u);
            const uint8_t pb = static_cast<uint8_t>(p * 5u);
            detail::plot_additive_clip(sr, dst, sx - 1, sy,     pr, pg, pb, big_endian);
            detail::plot_additive_clip(sr, dst, sx + 1, sy,     pr, pg, pb, big_endian);
            detail::plot_additive_clip(sr, dst, sx,     sy - 1, pr, pg, pb, big_endian);
            detail::plot_additive_clip(sr, dst, sx,     sy + 1, pr, pg, pb, big_endian);
            detail::plot_clip(sr, dst, sx, sy, col_glow_core);
          }
          break;
        }

        case KelpKind::kRibbonKelp:
        default: {
          // 普通阔叶海带：2px 竖条茎 + 宽大互生叶片 + 顶芽
          detail::fill_rect_clip(sr, dst, base_x + sway_dx, gy_px, 2, 7, col_stem);
          const int32_t leaf_x = base_x + sway_dx + (((s + static_cast<int32_t>(i)) & 1) ? 2 : -4);
          const uint16_t leaf_col = seg_over ? col_amber : col_leaf;
          detail::fill_rect_clip(sr, dst, leaf_x, gy_px + 2, 4, 2, leaf_col);
          detail::plot_clip(sr, dst, leaf_x + (((s + static_cast<int32_t>(i)) & 1) ? 3 : 0),
                            gy_px + 1, leaf_col);
          if (is_tip) {
            detail::fill_rect_clip(sr, dst, base_x + sway_dx - 1, gy_px - 2, 3, 3,
                                   seg_over ? col_over : col_leaf);
          }
          break;
        }
      }
    }
  }
}

} // namespace ascii_ocean
