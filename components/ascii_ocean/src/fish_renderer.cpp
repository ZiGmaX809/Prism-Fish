/**
 * @file fish_renderer.cpp
 * @brief 像素实体鱼绘制入口（13 种鱼）、呼吸光环、灯笼诱饵微光、发光泡泡与 *munch* 浮字。
 */

#include "ascii_ocean/draw_5x7.hpp"
#include "fish_sprites.hpp"

namespace ascii_ocean::detail {

/* ========================================================================== */
/* 13 个物种 16 色调色板（索引 0 透明；过暗颜色 bake 时自动抬亮防隐形）        */
/* ========================================================================== */

/* [0] 棱镜荧光鱼 (SSR)：霓虹青蓝 */
static constexpr uint8_t kPalGlow[16][3] = {
    {  0,   0,   0}, {  6,  64, 104}, { 18, 150, 214}, { 56, 210, 250},
    {150, 244, 255}, { 36, 184, 232}, { 10,  22,  54}, {255, 255, 255},
    {232, 255, 255}, {120, 238, 255}, { 96, 236, 255}, { 12, 112, 170},
    {205, 255, 255}, {255, 170, 214}, {188, 150, 255}, {255, 255, 255},
};

/* [1] 金鱼 (N)：暖金橙 */
static constexpr uint8_t kPalGoldfish[16][3] = {
    {  0,   0,   0}, {112,  32,  10}, {228,  92,  22}, {255, 142,  44},
    {255, 190,  98}, {248, 116,  30}, { 44,  18,  10}, {255, 255, 255},
    {255, 232, 176}, {255, 176,  96}, {255, 240, 208}, {192,  54,  14},
    {255, 248, 230}, {255, 255, 255}, {255, 210, 140}, {255, 255, 255},
};

/* [2] 小丑鱼 (N)：珊瑚橙白 */
static constexpr uint8_t kPalClownfish[16][3] = {
    {  0,   0,   0}, { 24,  20,  22}, {214,  48,  14}, {250, 104,  26},
    {255, 150,  60}, {244,  92,  22}, { 24,  18,  16}, {255, 255, 255},
    {255, 200, 150}, {255, 138,  52}, {252, 252, 248}, { 24,  20,  22},
    {255, 236, 220}, {255, 255, 255}, {255, 255, 255}, {255, 255, 255},
};

/* [3] 翡翠鲈鱼 (N)：橄榄翠绿 */
static constexpr uint8_t kPalBass[16][3] = {
    {  0,   0,   0}, { 14,  40,  30}, { 30, 104,  66}, { 84, 176, 106},
    {176, 222, 130}, { 58, 142,  92}, { 24,  28,  24}, {255, 255, 255},
    {214, 244, 170}, {132, 206, 132}, { 18,  62,  44}, { 22,  76,  52},
    {232, 240, 186}, {196,  90,  40}, {255, 255, 255}, {255, 255, 255},
};

/* [4] 银翼飞鱼 (R)：银蓝薰衣草 */
static constexpr uint8_t kPalFlyingFish[16][3] = {
    {  0,   0,   0}, { 30,  44,  96}, { 58,  96, 190}, {150, 178, 232},
    {224, 232, 250}, {124, 148, 216}, { 24,  26,  42}, {255, 255, 255},
    {255, 255, 255}, {196, 208, 240}, { 96, 112, 190}, { 46,  60, 120},
    {250, 250, 255}, {255, 255, 255}, {255, 255, 255}, {255, 255, 255},
};

/* [5] 孔雀鱼 (N)：薄荷青身(2/3/4) + 粉紫/珊瑚/柠檬黄彩尾(a/b/c/d) */
static constexpr uint8_t kPalGuppy[16][3] = {
    {  0,   0,   0}, { 36,  40,  70}, { 46, 130, 150}, {118, 206, 206},
    {210, 246, 244}, {255,  96, 168}, { 24,  26,  36}, {255, 255, 255},
    {250, 255, 255}, {255, 170, 214}, {196, 116, 255}, {255, 134,  96},
    {255, 246, 198}, {255, 214,  84}, {255, 255, 255}, {255, 255, 255},
};

/* [6] 蓝吊鱼 (R)：宝蓝身(2/3) + 深靛纹(5) + 亮柠檬黄尾(a/b) */
static constexpr uint8_t kPalBlueTang[16][3] = {
    {  0,   0,   0}, { 14,  30,  70}, { 18,  84, 210}, { 40, 124, 246},
    { 92, 170, 255}, {255, 214,  40}, { 24,  22,  26}, {255, 255, 255},
    {150, 200, 255}, {255, 240, 130}, { 26,  24,  30}, { 24,  60, 160},
    {140, 200, 255}, {255, 255, 255}, {255, 255, 255}, {255, 255, 255},
};

/* [7] 神仙鱼 (R)：珍珠银白(4) + 深海炭蓝竖斑(5) + 浅金背缘(2/3) */
static constexpr uint8_t kPalAngelfish[16][3] = {
    {  0,   0,   0}, { 34,  38,  52}, {150, 170, 196}, {222, 232, 244},
    {250, 252, 255}, {208, 220, 236}, { 24,  24,  32}, {255, 255, 255},
    {255, 255, 255}, {238, 244, 252}, { 42,  50,  74}, { 26,  30,  44},
    {255, 255, 255}, {248, 210, 110}, {255, 255, 255}, {255, 255, 255},
};

/* [8] 河豚 (SR)：奶油黄腹(4) + 暖杏背(2/3) + 棕褐斑(5) + 象牙刺(a) */
static constexpr uint8_t kPalPuffer[16][3] = {
    {  0,   0,   0}, { 70,  48,  24}, {222, 166,  72}, {248, 206, 112},
    {255, 240, 196}, {214, 150,  60}, { 26,  22,  18}, {255, 255, 255},
    {255, 252, 236}, {244, 196, 110}, {255, 252, 232}, {122,  82,  40},
    {255, 250, 232}, {255, 255, 255}, {255, 255, 255}, {255, 255, 255},
};

/* [9] 深海灯笼鱼 (SR)：深海靛紫蓝(2/3/4) + 尖牙(b) + 发光琥珀诱饵(e/f) */
static constexpr uint8_t kPalLanternFish[16][3] = {
    {  0,   0,   0}, { 26,  22,  52}, { 44,  40, 112}, { 84,  80, 180},
    {136, 132, 224}, { 60,  56, 140}, { 24,  20,  40}, {255, 255, 255},
    {196, 192, 248}, {110, 106, 206}, { 94,  88, 186}, {240, 244, 252},
    {170, 166, 240}, { 48,  42, 102}, {255, 204,  56}, {255, 248, 186},
};

/* [10] 三色锦鲤 (SR)：雪白底(4) + 朱红斑(2/3) + 墨黑斑(5) */
static constexpr uint8_t kPalKoi[16][3] = {
    {  0,   0,   0}, { 40,  38,  46}, {222, 226, 234}, {246, 248, 252},
    {255, 255, 255}, {240, 220, 210}, { 24,  22,  24}, {255, 255, 255},
    {255, 255, 255}, {252, 236, 232}, {236,  62,  34}, { 34,  32,  38},
    {255, 255, 255}, {188,  30,  20}, {255, 255, 255}, {255, 255, 255},
};

/* [11] 金龙鱼 (SSR)：赤金鳞光(2/3/4) + 朱红背鳍(5) */
static constexpr uint8_t kPalDragonFish[16][3] = {
    {  0,   0,   0}, { 96,  36,  14}, {214, 118,  20}, {250, 186,  46},
    {255, 232, 130}, {212,  54,  34}, { 26,  18,  12}, {255, 255, 244},
    {255, 252, 200}, {255, 140,  40}, {255, 206,  62}, {170,  84,  14},
    {255, 246, 196}, {244, 250, 212}, {255, 255, 255}, {255, 255, 255},
};

/* [12] 海龟 (SR)：壳绿四级(2/3/4) + 盾缝墨绿(5) + 缘盾暖黄(a/b) + 皮肤青绿(c/d) + 腹甲米黄(9) */
static constexpr uint8_t kPalSeaTurtle[16][3] = {
    {  0,   0,   0}, { 22,  50,  32}, { 40, 104,  58}, { 70, 150,  78},
    {120, 196,  96}, { 30,  80,  50}, { 24,  28,  22}, {255, 255, 255},
    {210, 240, 160}, { 90, 170, 110}, {226, 190,  84}, {186, 136,  46},
    {246, 232, 180}, {124, 208, 112}, {255, 255, 255}, {255, 255, 255},
};

void bake_all_species_palettes(bool big_endian,
                               uint16_t out[static_cast<size_t>(SpeciesId::kCount)][16]) {
  const uint8_t (*const kSrc[static_cast<size_t>(SpeciesId::kCount)])[3] = {
      kPalGlow,       kPalGoldfish,  kPalClownfish, kPalBass,
      kPalFlyingFish, kPalGuppy,     kPalBlueTang,  kPalAngelfish,
      kPalPuffer,     kPalLanternFish, kPalKoi,     kPalDragonFish,
      kPalSeaTurtle,
  };
  for (size_t s = 0u; s < static_cast<size_t>(SpeciesId::kCount); ++s) {
    out[s][0] = 0u;
    for (size_t i = 1u; i < 16u; ++i) {
      uint8_t r = kSrc[s][i][0];
      uint8_t g = kSrc[s][i][1];
      uint8_t b = kSrc[s][i][2];
      // 过暗的颜色抬到深藏青：棱镜柜里纯黑会「隐形」，深藏青保留轮廓感
      if (r < 24u && g < 24u && b < 24u) {
        r = 36u; g = 42u; b = 56u;
      }
      out[s][i] = pack_rgb565(r, g, b, big_endian);
    }
  }
}

/* ========================================================================== */
/* 脏矩形半宽高：按精灵尺寸 + 摆尾/光环余量计算，供增量刷新使用               */
/* ========================================================================== */

DirtyHalfExtents fish_dirty_extents(const FishVisual& vis) {
  const FishSprite* spr = get_species_sprite(vis.species, vis.stage,
                                             vis.wings_spread);
  const bool big_glow = (vis.species == SpeciesId::kGlowFish) ||
                        (vis.species == SpeciesId::kDragonFish);
  const bool small_glow = (vis.species == SpeciesId::kLanternFish);
  const int32_t pad_x = big_glow ? 8 : (small_glow ? 8 : 6);
  const int32_t pad_y = big_glow ? 8 : (small_glow ? 9 : 7);
  const int32_t hw = (static_cast<int32_t>(spr->w) / 2) + pad_x;
  const int32_t hh = (static_cast<int32_t>(spr->h) / 2) + pad_y;
  return DirtyHalfExtents{hw, hh, hh};
}

/* ========================================================================== */
/* 鱼绘制：传说鱼自带全身呼吸光环，灯笼鱼带诱饵暖光，其余纯精灵 blit           */
/* ========================================================================== */

void draw_fish_strip(const StripRect& sr, int32_t anchor_x_px, int32_t anchor_y_px,
                     const FishVisual& vis, const uint16_t species_pal[16],
                     uint32_t tick, bool big_endian, uint16_t* dst) {
  const FishSprite* spr = get_species_sprite(vis.species, vis.stage,
                                             vis.wings_spread);
  const bool flip_x = (vis.facing_x < 0);
  if (vis.species == SpeciesId::kGlowFish) {
    blit_fish_halo(sr, dst, *spr, anchor_x_px, anchor_y_px, flip_x,
                   vis.wave_phase, vis.wave_amp, tick, HaloTone::kCyan, big_endian);
  } else if (vis.species == SpeciesId::kDragonFish) {
    blit_fish_halo(sr, dst, *spr, anchor_x_px, anchor_y_px, flip_x,
                   vis.wave_phase, vis.wave_amp, tick, HaloTone::kGold, big_endian);
  } else if (vis.species == SpeciesId::kLanternFish) {
    blit_lantern_lure_glow(sr, dst, *spr, anchor_x_px, anchor_y_px, flip_x,
                           vis.wave_phase, vis.wave_amp, tick, big_endian);
  }
  blit_fish_sprite(sr, dst, *spr, species_pal, anchor_x_px, anchor_y_px, flip_x,
                   vis.wave_phase, vis.wave_amp, vis.blinking, big_endian);
}

/* ========================================================================== */
/* 发光泡泡：3 档像素圆环 + 1px 加法辉光                                      */
/* ========================================================================== */

void draw_glow_bubble(const StripRect& sr, int32_t cx_px, int32_t cy_px,
                      uint8_t size_tier, bool big_endian, uint16_t* dst) {
  static constexpr uint8_t kBubS[5][5] = {
      {0, 1, 1, 1, 0},
      {1, 2, 0, 0, 1},
      {1, 0, 0, 0, 1},
      {1, 0, 0, 0, 1},
      {0, 1, 1, 1, 0},
  };
  static constexpr uint8_t kBubM[7][7] = {
      {0, 0, 1, 1, 1, 0, 0},
      {0, 1, 2, 0, 0, 1, 0},
      {1, 2, 0, 0, 0, 0, 1},
      {1, 0, 0, 0, 0, 0, 1},
      {1, 0, 0, 0, 0, 0, 1},
      {0, 1, 0, 0, 0, 1, 0},
      {0, 0, 1, 1, 1, 0, 0},
  };
  static constexpr uint8_t kBubL[9][9] = {
      {0, 0, 1, 1, 1, 1, 1, 0, 0},
      {0, 1, 2, 1, 0, 0, 1, 1, 0},
      {1, 2, 0, 0, 0, 0, 0, 0, 1},
      {1, 1, 0, 0, 0, 0, 0, 0, 1},
      {1, 0, 0, 0, 0, 0, 0, 0, 1},
      {1, 0, 0, 0, 0, 0, 0, 1, 1},
      {1, 0, 0, 0, 0, 0, 0, 0, 1},
      {0, 1, 1, 0, 0, 0, 1, 1, 0},
      {0, 0, 1, 1, 1, 1, 1, 0, 0},
  };

  const int32_t dim = (size_tier == 0u) ? 5 : ((size_tier >= 2u) ? 9 : 7);
  const int32_t half = dim / 2;
  const int32_t x0 = cx_px - half;
  const int32_t y0 = cy_px - half;
  if (y0 + dim + 1 < sr.y0_px || y0 - 1 >= sr.y0_px + sr.strip_h_px) return;

  auto sample = [&](int32_t r, int32_t c) -> uint8_t {
    if (size_tier == 0u) return kBubS[r][c];
    if (size_tier >= 2u) return kBubL[r][c];
    return kBubM[r][c];
  };

  for (int32_t r = 0; r < dim; ++r) {
    for (int32_t c = 0; c < dim; ++c) {
      if (sample(r, c) == 0u) continue;
      const int32_t px = x0 + c;
      const int32_t py = y0 + r;
      plot_additive_clip(sr, dst, px - 1, py,     24, 152, 196, big_endian);
      plot_additive_clip(sr, dst, px + 1, py,     24, 152, 196, big_endian);
      plot_additive_clip(sr, dst, px,     py - 1, 24, 152, 196, big_endian);
      plot_additive_clip(sr, dst, px,     py + 1, 24, 152, 196, big_endian);
    }
  }

  const uint16_t col_ring = pack_rgb565(64, 244, 255, big_endian);
  const uint16_t col_hi   = pack_rgb565(208, 255, 255, big_endian);
  for (int32_t r = 0; r < dim; ++r) {
    const int32_t py = y0 + r;
    if (py < sr.y0_px || py >= sr.y0_px + sr.strip_h_px) continue;
    for (int32_t c = 0; c < dim; ++c) {
      const uint8_t v = sample(r, c);
      if (v == 0u) continue;
      plot_clip(sr, dst, x0 + c, py, (v == 2u) ? col_hi : col_ring);
    }
  }
}

/* ========================================================================== */
/* *munch* 进食浮字：5x7 字形 + 加法辉光渐隐                                  */
/* ========================================================================== */

void draw_munch_popup(const StripRect& sr, int32_t cx_px, int32_t cy_px,
                      uint8_t life_rem, bool big_endian, uint16_t* dst) {
  static constexpr const char kText[] = "*munch*";
  constexpr int32_t kLen = 7;
  constexpr int32_t kPitch = 6;
  constexpr int32_t kTotalW = (kLen - 1) * kPitch + 5;
  const int32_t x0 = cx_px - (kTotalW / 2);
  const int32_t y0 = cy_px - 3;

  if (y0 + 8 < sr.y0_px || y0 - 1 >= sr.y0_px + sr.strip_h_px) return;

  const int32_t fade_q8 = (life_rem < 8u) ? (static_cast<int32_t>(life_rem) * 32) : 256;
  const uint8_t hr = static_cast<uint8_t>((28 * fade_q8) >> 8);
  const uint8_t hg = static_cast<uint8_t>((164 * fade_q8) >> 8);
  const uint8_t hb = static_cast<uint8_t>((196 * fade_q8) >> 8);

  const uint8_t cr = static_cast<uint8_t>((236 * fade_q8) >> 8);
  const uint8_t cg = static_cast<uint8_t>((255 * fade_q8) >> 8);
  const uint8_t cb = static_cast<uint8_t>((255 * fade_q8) >> 8);
  const uint16_t col_core = pack_rgb565(cr, cg, cb, big_endian);

  for (int32_t i = 0; i < kLen; ++i) {
    const Glyph5x7 g = get_glyph_5x7(kText[i]);
    const int32_t gx = x0 + i * kPitch;
    for (int32_t r = 0; r < 7; ++r) {
      const uint8_t bits = g.rows[r];
      if (bits == 0u) continue;
      for (int32_t c = 0; c < 5; ++c) {
        if ((bits & (0x10u >> c)) == 0u) continue;
        const int32_t px = gx + c;
        const int32_t py = y0 + r;
        plot_additive_clip(sr, dst, px - 1, py,     hr, hg, hb, big_endian);
        plot_additive_clip(sr, dst, px + 1, py,     hr, hg, hb, big_endian);
        plot_additive_clip(sr, dst, px,     py - 1, hr, hg, hb, big_endian);
        plot_additive_clip(sr, dst, px,     py + 1, hr, hg, hb, big_endian);
      }
    }
  }

  for (int32_t i = 0; i < kLen; ++i) {
    draw_glyph_5x7(sr, dst, x0 + i * kPitch, y0, kText[i], 1, col_core);
  }
}

} // namespace ascii_ocean::detail
