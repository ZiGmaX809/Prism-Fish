/**
 * @file xmas_scene.cpp
 * @brief 全息粒子螺旋圣诞树 + 晶体雪花 + 放射光束烟花实现（纯整数、零堆分配）。
 */

#include "xmas_scene/xmas_scene.hpp"

#include <cstring>

#include "ascii_ocean/draw_5x7.hpp"

namespace xmas_scene {
namespace {

using ascii_ocean::StripRect;
using ascii_ocean::cell_coord_hash;
using ascii_ocean::clamp_i32;
using ascii_ocean::cos64_q8;
using ascii_ocean::max_i32;
using ascii_ocean::min_i32;
using ascii_ocean::sin64_q8;
using ascii_ocean::detail::pack_rgb565;
using ascii_ocean::detail::plot_additive_clip;
using ascii_ocean::detail::plot_clip;
using ascii_ocean::detail::fill_rect_clip;

struct Rgb8 {
  uint8_t r, g, b;
};

/* ========================================================================== */
/* 配色常量（星点翡翠青树体 + 外圈暖金流光螺旋 + 纯白十字星顶）               */
/* ========================================================================== */

/** 树体星点主色：翡翠绿 / 青绿 / 冰青 / 深薄荷 */
constexpr Rgb8 kTreeBodyCols[4] = {
    {36, 212, 138},  ///< 翡翠绿
    {48, 228, 192},  ///< 青绿薄荷
    {72, 198, 242},  ///< 冰青蓝
    {112, 246, 172}, ///< 亮嫩绿
};

/** 树体偶发高亮装饰彩点 */
constexpr Rgb8 kTreeSparkCols[4] = {
    {228, 255, 244}, ///< 冰白
    {255, 224, 118}, ///< 暖金小灯
    {124, 244, 255}, ///< 亮冰蓝
    {168, 255, 192}, ///< 亮薄荷
};

/** 外圈螺旋灯带：璀璨暖金 + 白金高光 */
constexpr Rgb8 kRibbonGold{255, 218, 86};
constexpr Rgb8 kRibbonCore{255, 250, 210};

constexpr Rgb8 kSnowCols[3] = {
    {216, 244, 255}, ///< 冰白
    {146, 212, 255}, ///< 冰蓝
    {198, 232, 255}, ///< 淡青白
};

/** 烟花 5 套配色：主色（外焰） + 高光色（中心/头端），首套为参考图同款暖金白 */
struct FwPalette {
  Rgb8 core;
  Rgb8 ray;
};

constexpr FwPalette kFwPalettes[5] = {
    {{255, 252, 224}, {255, 224, 96}},  ///< 参考图同款：暖金白
    {{235, 255, 255}, {108, 232, 255}}, ///< 冰青白
    {{240, 255, 248}, {116, 255, 196}}, ///< 薄荷翡翠
    {{245, 248, 255}, {168, 192, 255}}, ///< 银蓝星辰
    {{255, 238, 248}, {255, 148, 210}}, ///< 樱粉紫光
};

/* 树锥体几何（基于 240x240） */
constexpr int32_t kTreeTopY   = 56;
constexpr int32_t kTreeBotY   = 210;
constexpr int32_t kTreeMaxR   = 70;
constexpr int32_t kTreeTiltY  = 11;  ///< 透视椭圆纵向半轴
constexpr int32_t kStarY      = 42;

/* ========================================================================== */
/* 六角晶体雪花点阵（5x5 / 7x7 / 9x9）                                         */
/* ========================================================================== */

constexpr const char* kSnow5[5] = {
    ".#.#.",
    "..#..",
    "#####",
    "..#..",
    ".#.#.",
};

constexpr const char* kSnow7[7] = {
    "...#...",
    ".#.#.#.",
    "..###..",
    "###.###",
    "..###..",
    ".#.#.#.",
    "...#...",
};

constexpr const char* kSnow9[9] = {
    "....#....",
    ".#..#..#.",
    "..#.#.#..",
    "...###...",
    "###.#.###",
    "...###...",
    "..#.#.#..",
    ".#..#..#.",
    "....#....",
};

inline uint8_t scale_u8(uint8_t v, int32_t q8) {
  const int32_t out = (static_cast<int32_t>(v) * q8) >> 8;
  return static_cast<uint8_t>(clamp_i32(out, 0, 255));
}

inline void plot_scaled_add(const StripRect& sr, uint16_t* dst,
                            int32_t x, int32_t y, const Rgb8& c,
                            int32_t br_q8, bool be) {
  if (br_q8 <= 10) return;
  plot_additive_clip(sr, dst, x, y,
                     scale_u8(c.r, br_q8),
                     scale_u8(c.g, br_q8),
                     scale_u8(c.b, br_q8), be);
}

inline void draw_snow_sprite(const StripRect& sr, uint16_t* dst,
                             int32_t cx, int32_t cy,
                             const char* const* rows, int32_t dim,
                             const Rgb8& c, int32_t br_q8, bool be) {
  const int32_t half = dim / 2;
  const int32_t y0 = cy - half;
  if (y0 + dim < sr.y0_px || y0 >= sr.y0_px + sr.strip_h_px) return;
  for (int32_t r = 0; r < dim; ++r) {
    const char* line = rows[r];
    const int32_t py = y0 + r;
    if (py < sr.y0_px || py >= sr.y0_px + sr.strip_h_px) continue;
    for (int32_t col = 0; col < dim; ++col) {
      if (line[col] != '#') continue;
      plot_scaled_add(sr, dst, cx - half + col, py, c, br_q8, be);
    }
  }
}

/** 轻量整数哈希（稳定可复现） */
inline uint32_t hash_u32(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7FEB352DU;
  x ^= x >> 15;
  x *= 0x846CA68BU;
  x ^= x >> 16;
  return x;
}

} // namespace

/* ========================================================================== */
/* 生命周期                                                                   */
/* ========================================================================== */

void XmasScene::init(const ascii_ocean::BoardGeometry& geom,
                     uint32_t rng_seed, bool big_endian_rgb565) {
  geom_ = geom;
  be_ = big_endian_rgb565;
  rng_.seed(rng_seed);
  dirty_.configure(geom_);

  // 初始雪花：细小闪烁星点为主，点缀少量精致六角雪花，不喧宾夺主
  for (size_t i = 0u; i < kSnowMax; ++i) {
    Flake& f = snow_[i];
    f.active = true;
    f.x_q4 = static_cast<int16_t>(rng_.next_range(8, geom_.disp_w_px - 8) << 4);
    f.y_q4 = static_cast<int16_t>(rng_.next_range(6, geom_.disp_h_px - 10) << 4);
    const uint32_t r = rng_.next_bound(100u);
    if (r < 68u)      f.kind = 0u; // 1px 细小星雪
    else if (r < 84u) f.kind = 1u; // 2x2 光点
    else if (r < 95u) f.kind = 2u; // 5x5 小星雪
    else              f.kind = 3u; // 7x7 雪花
    f.speed_q4 = static_cast<uint8_t>((f.kind >= 2u) ? (6u + rng_.next_bound(5u))
                                                     : (7u + rng_.next_bound(8u)));
    f.phase = static_cast<uint8_t>(rng_.next_bound(64u));
    f.col_idx = static_cast<uint8_t>(rng_.next_bound(3u));
    f.respawn = 0u;
  }

  for (size_t i = 0u; i < kFireworkMax; ++i) {
    fireworks_[i] = Firework{};
  }

  // 开场先在左上角放一朵参考图同款暖金烟花，右下角一枚升空火箭准备绽放
  spawn_single_firework(54, 0u);
  fireworks_[0].palette = 0u;
  fireworks_[0].state = 2u;
  fireworks_[0].age = 10u;
  fireworks_[0].cy_q4 = static_cast<int16_t>(74 << 4);

  tick_ = 0u;
  rot_q4_ = 0u;
  auto_fw_cd_ = 140u;
  dirty_.mark_all();
}

/* ========================================================================== */
/* 烟花生成与发射                                                             */
/* ========================================================================== */

void XmasScene::spawn_single_firework(int32_t x_px, uint8_t delay_frames) {
  size_t slot = kFireworkMax;
  for (size_t i = 0u; i < kFireworkMax; ++i) {
    if (fireworks_[i].state == 0u) {
      slot = i;
      break;
    }
  }
  if (slot >= kFireworkMax) {
    // 槽满时覆盖最老的一朵（age 最大）
    uint8_t max_age = 0u;
    slot = 0u;
    for (size_t i = 0u; i < kFireworkMax; ++i) {
      if (fireworks_[i].age >= max_age) {
        max_age = fireworks_[i].age;
        slot = i;
      }
    }
  }

  int32_t tx = x_px;
  if (tx < 0) {
    // 默认落在树左右两侧夜空（与参考图构图一致），偶尔放高空中央
    const uint32_t side = rng_.next_bound(5u);
    if (side < 2u) {
      tx = rng_.next_range(34, 82);
    } else if (side < 4u) {
      tx = rng_.next_range(geom_.disp_w_px - 82, geom_.disp_w_px - 34);
    } else {
      tx = rng_.next_range(76, geom_.disp_w_px - 76);
    }
  } else {
    tx = clamp_i32(tx, 26, geom_.disp_w_px - 26);
  }

  const int32_t ty = (tx > 86 && tx < geom_.disp_w_px - 86)
                       ? rng_.next_range(26, 44)
                       : rng_.next_range(40, 88);

  Firework& fw = fireworks_[slot];
  fw.state = 1u; // 升空
  fw.age = 0u;
  fw.life = static_cast<uint8_t>(38u + rng_.next_bound(12u));
  fw.palette = static_cast<uint8_t>(rng_.next_bound(5u));
  fw.delay = delay_frames;
  fw.cx_q4 = static_cast<int16_t>(tx << 4);
  fw.cy_q4 = static_cast<int16_t>(ty << 4);
  fw.rocket_y = static_cast<int16_t>((geom_.disp_h_px - 10) << 4);
  fw.vy_q4 = static_cast<int16_t>(-104 - static_cast<int32_t>(rng_.next_bound(24u))); // ~6.5~8 px/帧
  fw.ray_count = static_cast<uint8_t>(22u + rng_.next_bound(kBurstRayCount - 22u + 1u));

  // 均匀角分布 + 轻微抖动，保证放射光束既舒展又自然
  for (uint8_t i = 0u; i < fw.ray_count; ++i) {
    const int32_t base_a = (static_cast<int32_t>(i) * 64) / fw.ray_count;
    const int32_t jitter = static_cast<int32_t>(rng_.next_bound(3u)) - 1;
    fw.ray_ang[i] = static_cast<uint8_t>((base_a + jitter + 64) & 63);
    // 长短交替的射线，目标外焰半径约 18..36px
    const bool long_ray = ((i & 1u) == 0u);
    fw.ray_spd[i] = static_cast<uint8_t>(
        long_ray ? (26u + rng_.next_bound(9u)) : (16u + rng_.next_bound(8u)));
  }
}

uint8_t XmasScene::launch_firework(int32_t x_px, uint8_t count) {
  const uint8_t n = static_cast<uint8_t>(clamp_i32(static_cast<int32_t>(count), 1, 5));
  for (uint8_t i = 0u; i < n; ++i) {
    const int32_t tx = (x_px >= 0 && n == 1u) ? x_px : -1;
    spawn_single_firework(tx, static_cast<uint8_t>(i * 7u));
  }
  auto_fw_cd_ = 180u;
  return n;
}

/* ========================================================================== */
/* 每帧推进                                                                   */
/* ========================================================================== */

void XmasScene::step_frame() {
  ++tick_;

  // 树体优雅慢速 3D 旋转（每帧 +2/16 ≈ 2.2° / 帧，~5 秒一圈）
  rot_q4_ = static_cast<uint16_t>((rot_q4_ + 2u) & 1023u);

  // --- 雪花飘落 ---
  for (size_t i = 0u; i < kSnowMax; ++i) {
    Flake& f = snow_[i];
    if (!f.active) continue;
    if (f.respawn > 0u) {
      --f.respawn;
      if (f.respawn == 0u) {
        f.x_q4 = static_cast<int16_t>(rng_.next_range(8, geom_.disp_w_px - 8) << 4);
        f.y_q4 = static_cast<int16_t>(-(8 << 4));
        f.phase = static_cast<uint8_t>(rng_.next_bound(64u));
      }
      continue;
    }
    f.phase = static_cast<uint8_t>((f.phase + 1u) & 63u);
    f.y_q4 = static_cast<int16_t>(f.y_q4 + f.speed_q4);
    const int32_t drift = sin64_q8(f.phase) >> 5;
    f.x_q4 = static_cast<int16_t>(clamp_i32(f.x_q4 + drift, 4 << 4, (geom_.disp_w_px - 5) << 4));
    if ((f.y_q4 >> 4) > geom_.disp_h_px + 6) {
      f.respawn = static_cast<uint8_t>(8u + rng_.next_bound(40u));
    }
  }

  // --- 烟花状态机 ---
  uint8_t active_fw = 0u;
  for (size_t i = 0u; i < kFireworkMax; ++i) {
    Firework& fw = fireworks_[i];
    if (fw.state == 0u) continue;
    ++active_fw;
    if (fw.delay > 0u) {
      --fw.delay;
      continue;
    }
    if (fw.state == 1u) {
      // 升空阶段
      fw.rocket_y = static_cast<int16_t>(fw.rocket_y + fw.vy_q4);
      if (fw.rocket_y <= fw.cy_q4) {
        fw.rocket_y = fw.cy_q4;
        fw.state = 2u;
        fw.age = 0u;
      }
    } else if (fw.state == 2u) {
      // 绽放阶段
      ++fw.age;
      if (fw.age >= fw.life) {
        fw.state = 0u;
      }
    }
  }

  // 空闲时偶尔自动轻盈绽放 1 朵背景烟花
  if (auto_fw_cd_ > 0u) {
    --auto_fw_cd_;
  } else if (active_fw < 2u) {
    spawn_single_firework(-1, 0u);
    auto_fw_cd_ = static_cast<uint16_t>(140u + rng_.next_bound(90u));
  } else {
    auto_fw_cd_ = 60u;
  }

  // 全息粒子树每帧旋转，直接整屏刷新（纯黑 memset + 稀疏粒子非常快）
  dirty_.mark_all();
}

/* ========================================================================== */
/* 分层渲染（纯黑透明背景）                                                   */
/* ========================================================================== */

void XmasScene::draw_tree_strip(const StripRect& sr, uint16_t* dst) const {
  const int32_t y_min = sr.y0_px;
  const int32_t y_max = sr.y0_px + sr.strip_h_px - 1;
  const int32_t cx = geom_.disp_w_px / 2;
  const int32_t rot = static_cast<int32_t>(rot_q4_ >> 4); // 0..63
  const int32_t tree_h = kTreeBotY - kTreeTopY;

  if (y_max < kTreeTopY - 4 || y_min > kTreeBotY + kTreeTiltY + 4) {
    return;
  }

  // 先画外部螺旋灯带的【后半圈 (sa < 0)】，自然衬托在星点树体后方
  constexpr int32_t kRibbonSteps = 240;
  constexpr int32_t kRibbonTurns = 320; // 5 圈 * 64
  for (int32_t i = 0; i < kRibbonSteps; ++i) {
    const int32_t y_base = kTreeTopY + (i * tree_h) / (kRibbonSteps - 1);
    const int32_t r_cone = (i * kTreeMaxR) / (kRibbonSteps - 1);
    // 偏移随高度缩放：顶部正好收束进星心，底部稳稳包在星点树体外 5px
    const int32_t r = r_cone + (i * 5) / kRibbonSteps;
    const int32_t y_margin = (r * kTreeTiltY) / kTreeMaxR + 4;
    if (y_base + y_margin < y_min || y_base - y_margin > y_max) continue;

    const int32_t ang = (rot + (i * kRibbonTurns) / kRibbonSteps) & 63;
    const int32_t sa = sin64_q8(ang);
    if (sa >= 0) continue; // 前半圈等树体画完再覆盖到最前面

    const int32_t ca = cos64_q8(ang);
    const int32_t px = cx + ((r * ca) >> 8);
    const int32_t py = y_base + ((r * sa * kTreeTiltY) / (kTreeMaxR * 256));
    if (py < y_min - 2 || py > y_max + 2) continue;

    const int32_t br = clamp_i32(82 + ((sa + 256) * 65) / 256, 52, 155);
    plot_scaled_add(sr, dst, px, py, kRibbonGold, br, be_);
  }

  // ---- 圣诞树主体：稠密 3D 星点锥体（翡翠绿/青绿/冰青，微带松树层叠轮廓） ----
  constexpr int32_t kBodyStars = 580;
  for (int32_t i = 0; i < kBodyStars; ++i) {
    const uint32_t h = hash_u32(static_cast<uint32_t>(i * 7919 + 31));
    // 让底部面积更大时星点依然饱满均匀（偏向下半区）
    const int32_t u = static_cast<int32_t>(h & 255u);
    const int32_t frac = 10 + ((u + (255 - ((255 - u) * (255 - u)) / 255)) * 245) / 510;
    const int32_t y_base = kTreeTopY + (frac * tree_h) / 256;

    // 轻微的松树波浪层叠半径（5 层柔和起伏），让树形更有圣诞树轮廓感
    const int32_t wave = sin64_q8((frac * 5) >> 2);
    const int32_t r_base = (frac * kTreeMaxR) / 256;
    const int32_t r_tier = r_base + (r_base * wave) / 1400;
    const int32_t r_pct = 22 + static_cast<int32_t>((h >> 8) % 79u); // 22%..100% 实心体积
    const int32_t r = (r_tier * r_pct) / 100;
    const int32_t y_margin = (r * kTreeTiltY) / kTreeMaxR + 3;
    if (y_base + y_margin < y_min || y_base - y_margin > y_max) continue;

    const int32_t ang = (rot + static_cast<int32_t>((h >> 16) & 63u)) & 63;
    const int32_t ca = cos64_q8(ang);
    const int32_t sa = sin64_q8(ang);
    const int32_t px = cx + ((r * ca) >> 8);
    const int32_t py = y_base + ((r * sa * kTreeTiltY) / (kTreeMaxR * 256));
    if (py < y_min - 2 || py > y_max + 2) continue;

    // 整体提亮，让棱镜中的翡翠青星海更璀璨通透
    const int32_t tw = sin64_q8(static_cast<int32_t>((tick_ / 2u) + ((h >> 22) & 63u)));
    int32_t br = 158 + (sa * 92) / 256 + (tw / 4);
    br = clamp_i32(br, 62, 255);

    const bool is_spark = ((i % 9) == 0);
    const Rgb8& col = is_spark ? kTreeSparkCols[(h >> 26) & 3u]
                               : kTreeBodyCols[(h >> 26) & 3u];
    plot_scaled_add(sr, dst, px, py, col, br, be_);

    // 前景亮星点画成柔和微光珠
    if (is_spark && sa > 10) {
      const int32_t gbr = (br * 2) / 3;
      plot_scaled_add(sr, dst, px + 1, py, col, gbr, be_);
      plot_scaled_add(sr, dst, px, py + 1, col, gbr, be_);
      if (tw > 120) {
        plot_scaled_add(sr, dst, px, py, kTreeSparkCols[0], 200, be_);
      }
    }
  }

  // ---- 外部螺旋灯带的【前半圈 (sa >= 0)】：明亮暖金流光带盘旋上升到顶 ----
  for (int32_t i = 0; i < kRibbonSteps; ++i) {
    const int32_t y_base = kTreeTopY + (i * tree_h) / (kRibbonSteps - 1);
    const int32_t r_cone = (i * kTreeMaxR) / (kRibbonSteps - 1);
    const int32_t r = r_cone + (i * 5) / kRibbonSteps;
    const int32_t y_margin = (r * kTreeTiltY) / kTreeMaxR + 4;
    if (y_base + y_margin < y_min || y_base - y_margin > y_max) continue;

    const int32_t ang = (rot + (i * kRibbonTurns) / kRibbonSteps) & 63;
    const int32_t sa = sin64_q8(ang);
    if (sa < 0) continue;

    const int32_t ca = cos64_q8(ang);
    const int32_t px = cx + ((r * ca) >> 8);
    const int32_t py = y_base + ((r * sa * kTreeTiltY) / (kTreeMaxR * 256));
    if (py < y_min - 3 || py > y_max + 3) continue;

    const uint32_t h = hash_u32(static_cast<uint32_t>(i * 97 + 13));
    const int32_t tw = sin64_q8(static_cast<int32_t>((tick_ / 2u) + (h & 63u)));
    const int32_t br = clamp_i32(185 + (sa * 70) / 256 + (tw / 6), 140, 255);

    // 暖金外晕 + 亮白金核心，做出参考图那种耀眼的外部螺旋光带
    plot_scaled_add(sr, dst, px, py, kRibbonCore, br, be_);
    plot_scaled_add(sr, dst, px, py + 1, kRibbonGold, (br * 4) / 5, be_);
    plot_scaled_add(sr, dst, px, py - 1, kRibbonGold, br / 2, be_);
    if (sa > 80) {
      plot_scaled_add(sr, dst, px + 1, py, kRibbonGold, (br * 3) / 5, be_);
      plot_scaled_add(sr, dst, px - 1, py, kRibbonGold, br / 2, be_);
    }
    if ((i % 10 == 0) && tw > 120) {
      // 灯带上偶发晶莹闪点
      plot_scaled_add(sr, dst, px, py, kRibbonCore, 255, be_);
      plot_scaled_add(sr, dst, px, py + 2, kRibbonGold, 110, be_);
    }
  }
}

void XmasScene::draw_star_strip(const StripRect& sr, uint16_t* dst) const {
  const int32_t y_min = sr.y0_px;
  const int32_t y_max = sr.y0_px + sr.strip_h_px - 1;
  if (y_max < kStarY - 18 || y_min > kStarY + 18) return;

  const int32_t cx = geom_.disp_w_px / 2;
  const int32_t cy = kStarY;
  const int32_t pulse = 220 + (sin64_q8(static_cast<int32_t>(tick_ / 2u)) * 35) / 256;

  const Rgb8 core{255, 255, 252};
  const Rgb8 halo{255, 236, 178}; // 柔和白金十字星芒

  // 纤长锐利的 4 角十字主星芒（竖长、横略短，对齐参考图）
  const int32_t v_len = 14 + ((pulse > 235) ? 1 : 0);
  const int32_t h_len = 11 + ((pulse > 235) ? 1 : 0);
  for (int32_t d = 1; d <= v_len; ++d) {
    const int32_t br = (pulse * (v_len + 1 - d)) / v_len;
    plot_scaled_add(sr, dst, cx, cy - d, core, br, be_);
    plot_scaled_add(sr, dst, cx, cy + d, core, br, be_);
    if (d <= 6) {
      plot_scaled_add(sr, dst, cx - 1, cy - d, halo, br / 2, be_);
      plot_scaled_add(sr, dst, cx + 1, cy - d, halo, br / 2, be_);
      plot_scaled_add(sr, dst, cx - 1, cy + d, halo, br / 2, be_);
      plot_scaled_add(sr, dst, cx + 1, cy + d, halo, br / 2, be_);
    }
  }
  for (int32_t d = 1; d <= h_len; ++d) {
    const int32_t br = (pulse * (h_len + 1 - d)) / h_len;
    plot_scaled_add(sr, dst, cx - d, cy, core, br, be_);
    plot_scaled_add(sr, dst, cx + d, cy, core, br, be_);
    if (d <= 5) {
      plot_scaled_add(sr, dst, cx - d, cy - 1, halo, br / 2, be_);
      plot_scaled_add(sr, dst, cx - d, cy + 1, halo, br / 2, be_);
      plot_scaled_add(sr, dst, cx + d, cy - 1, halo, br / 2, be_);
      plot_scaled_add(sr, dst, cx + d, cy + 1, halo, br / 2, be_);
    }
  }

  // 柔和斜向微芒
  for (int32_t d = 1; d <= 4; ++d) {
    const int32_t br = (pulse * (5 - d)) / 8;
    plot_scaled_add(sr, dst, cx - d, cy - d, halo, br, be_);
    plot_scaled_add(sr, dst, cx + d, cy - d, halo, br, be_);
    plot_scaled_add(sr, dst, cx - d, cy + d, halo, br, be_);
    plot_scaled_add(sr, dst, cx + d, cy + d, halo, br, be_);
  }

  // 纯白星核
  fill_rect_clip(sr, dst, cx - 1, cy - 1, 3, 3,
                 pack_rgb565(core.r, core.g, core.b, be_));
}

void XmasScene::draw_snow_strip(const StripRect& sr, uint16_t* dst) const {
  for (size_t i = 0u; i < kSnowMax; ++i) {
    const Flake& f = snow_[i];
    if (!f.active || f.respawn > 0u) continue;
    const int32_t px = f.x_q4 >> 4;
    const int32_t py = f.y_q4 >> 4;
    if (py + 6 < sr.y0_px || py - 6 >= sr.y0_px + sr.strip_h_px) continue;

    const Rgb8& col = kSnowCols[f.col_idx % 3u];
    const int32_t br = 195 + (sin64_q8(static_cast<int32_t>(f.phase * 2u)) * 50) / 256;
    if (f.kind == 0u) {
      plot_scaled_add(sr, dst, px, py, col, br, be_);
    } else if (f.kind == 1u) {
      plot_scaled_add(sr, dst, px, py, col, br, be_);
      plot_scaled_add(sr, dst, px + 1, py, col, br - 30, be_);
      plot_scaled_add(sr, dst, px, py + 1, col, br - 30, be_);
      plot_scaled_add(sr, dst, px + 1, py + 1, col, br - 50, be_);
    } else if (f.kind == 2u) {
      draw_snow_sprite(sr, dst, px, py, kSnow5, 5, col, br, be_);
    } else if (f.kind == 3u) {
      draw_snow_sprite(sr, dst, px, py, kSnow7, 7, col, br, be_);
    } else {
      draw_snow_sprite(sr, dst, px, py, kSnow9, 9, col, br, be_);
    }
  }
}

void XmasScene::draw_fireworks_strip(const StripRect& sr, uint16_t* dst) const {
  const int32_t y_min = sr.y0_px;
  const int32_t y_max = sr.y0_px + sr.strip_h_px - 1;

  for (size_t i = 0u; i < kFireworkMax; ++i) {
    const Firework& fw = fireworks_[i];
    if (fw.state == 0u || fw.delay > 0u) continue;
    const FwPalette& pal = kFwPalettes[fw.palette % 5u];
    const int32_t cx = fw.cx_q4 >> 4;

    if (fw.state == 1u) {
      // 升空阶段：亮白火箭头 + 4 点竖直尾迹
      const int32_t ry = fw.rocket_y >> 4;
      if (ry + 12 < y_min || ry - 2 > y_max) continue;
      plot_scaled_add(sr, dst, cx, ry, pal.core, 255, be_);
      plot_scaled_add(sr, dst, cx, ry + 2, pal.ray, 190, be_);
      plot_scaled_add(sr, dst, cx, ry + 5, pal.ray, 130, be_);
      plot_scaled_add(sr, dst, cx, ry + 8, pal.ray, 75, be_);
      plot_scaled_add(sr, dst, cx, ry + 11, pal.ray, 40, be_);
    } else if (fw.state == 2u) {
      // 绽放阶段：修长放射光束 + 轻微重力下垂 + 渐暗拖尾（参考图同款）
      const int32_t cy = fw.cy_q4 >> 4;
      const int32_t t = fw.age;
      // 优雅展开曲线：t=10 -> 11, t=20 -> 14.6, t=40 -> 17.6，外焰锁定 18..37px
      const int32_t grav = (t * t) / 220;
      const int32_t eff_t = (t * 22) / (10 + t);
      const int32_t max_r_est = 44 + grav;
      if (cy + max_r_est < y_min || cy - max_r_est > y_max) continue;

      // 整体亮度曲线：前 60% 全亮，后 40% 柔和消散
      int32_t fade = 256;
      const int32_t hold = (fw.life * 3) / 5;
      if (t > hold) {
        const int32_t rem = static_cast<int32_t>(fw.life - t);
        const int32_t span = max_i32(static_cast<int32_t>(fw.life - hold), 1);
        fade = (rem * 256) / span;
      }
      if (fade <= 8) continue;

      for (uint8_t ri = 0u; ri < fw.ray_count; ++ri) {
        const int32_t ang = fw.ray_ang[ri];
        const int32_t ca = cos64_q8(ang);
        const int32_t sa = sin64_q8(ang);
        const int32_t spd = fw.ray_spd[ri];
        const int32_t r_outer = (eff_t * spd) >> 4;
        const int32_t r_inner = max_i32(3, (r_outer * 30) / 100);
        const int32_t r_span = max_i32(r_outer - r_inner, 1);

        // 连续像素绘制修长放射光束（头端亮白加微光晕、尾端渐暗冰青）
        for (int32_t r = r_inner; r <= r_outer; ++r) {
          const int32_t px = cx + ((r * ca) >> 8);
          const int32_t py = cy + ((r * sa) >> 8) + grav;
          if (py < y_min || py > y_max) continue;

          const int32_t frac = ((r - r_inner) * 256) / r_span; // 0(内) -> 256(外头)
          const int32_t seg_br = (fade * (90 + (frac * 166) / 256)) >> 8;
          const bool is_tip = (r >= r_outer - 2);
          const Rgb8& col = is_tip ? pal.core : pal.ray;
          plot_scaled_add(sr, dst, px, py, col, seg_br, be_);
          if (is_tip) {
            plot_scaled_add(sr, dst, px + 1, py, pal.ray, seg_br / 2, be_);
            plot_scaled_add(sr, dst, px, py + 1, pal.ray, seg_br / 2, be_);
          }
        }
      }

      // 刚炸开前几帧中心微光闪一下
      if (t < 6) {
        const int32_t cbr = ((6 - t) * 240) / 6;
        plot_scaled_add(sr, dst, cx, cy, pal.core, cbr, be_);
        plot_scaled_add(sr, dst, cx - 1, cy, pal.ray, cbr / 2, be_);
        plot_scaled_add(sr, dst, cx + 1, cy, pal.ray, cbr / 2, be_);
        plot_scaled_add(sr, dst, cx, cy - 1, pal.ray, cbr / 2, be_);
        plot_scaled_add(sr, dst, cx, cy + 1, pal.ray, cbr / 2, be_);
      }
    }
  }
}

void XmasScene::compose_strip(const StripRect& sr, uint16_t* dst) const {
  // 纯黑 #000000 背景：45° 光学分光棱镜中完全隐形，呈现悬浮全息立体感
  std::memset(dst, 0, static_cast<size_t>(sr.span_w_px * sr.strip_h_px) * sizeof(uint16_t));

  // 无文字（避免棱镜镜像反字）
  draw_fireworks_strip(sr, dst);
  draw_tree_strip(sr, dst);
  draw_star_strip(sr, dst);
  draw_snow_strip(sr, dst);
}

/* ========================================================================== */
/* 帧渲染                                                                     */
/* ========================================================================== */

bool XmasScene::render_frame(uint16_t* strip_buf_a,
                             uint16_t* strip_buf_b,
                             ascii_ocean::StripSubmitFn cb,
                             void* user,
                             bool force_full) {
  if ((strip_buf_a == nullptr) || (cb == nullptr)) return false;

  const int32_t sc_cnt = min_i32(geom_.strip_count(), ascii_ocean::kMaxStrips);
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
      const ascii_ocean::DirtyColSpan& span = dirty_.col_span(s);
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

XmasStats XmasScene::stats() const {
  XmasStats st{};
  st.tick = tick_;
  for (size_t i = 0u; i < kSnowMax; ++i) {
    if (snow_[i].active && snow_[i].respawn == 0u) ++st.snow_count;
  }
  for (size_t i = 0u; i < kFireworkMax; ++i) {
    if (fireworks_[i].state != 0u) ++st.firework_count;
  }
  return st;
}

} // namespace xmas_scene
