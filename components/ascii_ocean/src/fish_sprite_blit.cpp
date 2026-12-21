/**
 * @file fish_sprite_blit.cpp
 * @brief 鱼精灵 blitter：摆尾剪切 / 翻面 / 翻面镜像 / 眨眼 / 呼吸光环 / 灯笼鱼诱饵光晕。
 *
 * 与 fish_sprites.cpp（纯点阵数据）分开，方便单独阅读：
 *   - 点阵怎么画 → fish_sprites.cpp
 *   - 点阵怎么贴到屏幕上、怎么动起来 → 本文件
 */

#include "fish_sprites.hpp"

#include "ascii_ocean/draw_5x7.hpp"

namespace ascii_ocean::detail {
namespace {

struct Rgb8 {
  uint8_t r;
  uint8_t g;
  uint8_t b;
};

constexpr Rgb8 kOrthHaloCyan[12] = {
    {24, 152, 184}, {26, 158, 190}, {30, 170, 202}, {35, 184, 216},
    {38, 194, 226}, {40, 200, 232}, {40, 200, 232}, {38, 194, 226},
    {35, 184, 216}, {30, 170, 202}, {26, 158, 190}, {24, 152, 184},
};

constexpr Rgb8 kDiagHaloCyan[12] = {
    {16, 104, 128}, {17, 109, 134}, {19, 118, 144}, {21, 130, 158},
    {23, 139, 169}, {24, 144, 176}, {24, 144, 176}, {23, 139, 169},
    {21, 130, 158}, {19, 118, 144}, {17, 109, 134}, {16, 104, 128},
};

constexpr Rgb8 kOrthHaloGold[12] = {
    {176, 112, 20}, {188, 124, 24}, {204, 140, 28}, {222, 158, 34},
    {236, 176, 40}, {244, 186, 46}, {244, 186, 46}, {236, 176, 40},
    {222, 158, 34}, {204, 140, 28}, {188, 124, 24}, {176, 112, 20},
};

constexpr Rgb8 kDiagHaloGold[12] = {
    {120, 72, 10}, {128, 78, 12}, {140, 88, 16}, {152, 100, 20},
    {164, 112, 24}, {172, 120, 28}, {172, 120, 28}, {164, 112, 24},
    {152, 100, 20}, {140, 88, 16}, {128, 78, 12}, {120, 72, 10},
};

constexpr Rgb8 kLureHalo[8] = {
    {160, 118, 22}, {196, 148, 36}, {232, 182, 54}, {255, 212, 76},
    {255, 212, 76}, {232, 182, 54}, {196, 148, 36}, {160, 118, 22},
};

/** 十六进制字符 → 调色板索引；'.'/非法字符按 0（透明跳过）处理 */
inline uint8_t art_hex(char c) {
  if ((c >= '0') && (c <= '9')) return static_cast<uint8_t>(c - '0');
  if ((c >= 'a') && (c <= 'f')) return static_cast<uint8_t>(c - 'a' + 10);
  return 0;
}

/** 列号 c → 该列摆尾 y 偏移（像素）：仅 c < tail_x 的尾部区域按柔和正弦包络摆动 */
inline int32_t wag_dy(int32_t c, int32_t tail_x,
                      uint8_t wave_phase, uint8_t wave_amp) {
  if ((wave_amp == 0) || (tail_x <= 0) || (c >= tail_x)) return 0;
  const int32_t d = tail_x - c;                  // 1..tail_x（越靠尾尖越大）
  const int32_t env = (d * 256) / tail_x;        // 0..256 线性包络
  const int32_t eff_amp = (wave_amp > 2u) ? 2 : static_cast<int32_t>(wave_amp);
  const int32_t ph = static_cast<int32_t>(wave_phase) - (d * 2);
  const int32_t raw = eff_amp * env * static_cast<int32_t>(sin64_q8(ph));
  return (raw >= 0) ? ((raw + 32768) / 65536) : -((-raw + 32768) / 65536);
}

} // namespace

/* ========================================================================== */
/* Blitter                                                                    */
/* ========================================================================== */

void blit_fish_halo(const StripRect& sr, uint16_t* dst,
                    const FishSprite& spr,
                    int32_t cx, int32_t cy, bool flip_x,
                    uint8_t wave_phase, uint8_t wave_amp, uint32_t tick,
                    HaloTone tone, bool big_endian) {
  const int32_t x0 = cx - (static_cast<int32_t>(spr.w) / 2);
  const int32_t y0 = cy - (static_cast<int32_t>(spr.h) / 2);
  const int32_t bob = (static_cast<int32_t>(wave_amp) *
                       static_cast<int32_t>(sin64_q8(wave_phase))) >> 11;
  const uint32_t phase_idx = (tick / 10u) % 12u;
  const Rgb8 orth = (tone == HaloTone::kGold) ? kOrthHaloGold[phase_idx]
                                              : kOrthHaloCyan[phase_idx];
  const Rgb8 diag = (tone == HaloTone::kGold) ? kDiagHaloGold[phase_idx]
                                              : kDiagHaloCyan[phase_idx];

  for (int32_t r = 0; r < static_cast<int32_t>(spr.h); ++r) {
    const char* row = spr.art[r];
    for (int32_t c = 0; c < static_cast<int32_t>(spr.w); ++c) {
      if (art_hex(row[c]) == 0) continue;
      const int32_t sx = flip_x ? (static_cast<int32_t>(spr.w) - 1 - c) : c;
      const int32_t px = x0 + sx;
      const int32_t py = y0 + r + bob + wag_dy(c, spr.tail_x, wave_phase, wave_amp);
      plot_additive_clip(sr, dst, px - 1, py,     diag.r, diag.g, diag.b, big_endian);
      plot_additive_clip(sr, dst, px + 1, py,     diag.r, diag.g, diag.b, big_endian);
      plot_additive_clip(sr, dst, px,     py - 1, orth.r, orth.g, orth.b, big_endian);
      plot_additive_clip(sr, dst, px,     py + 1, orth.r, orth.g, orth.b, big_endian);
    }
  }
}

void blit_lantern_lure_glow(const StripRect& sr, uint16_t* dst,
                            const FishSprite& spr,
                            int32_t cx, int32_t cy, bool flip_x,
                            uint8_t wave_phase, uint8_t wave_amp, uint32_t tick,
                            bool big_endian) {
  const int32_t x0 = cx - (static_cast<int32_t>(spr.w) / 2);
  const int32_t y0 = cy - (static_cast<int32_t>(spr.h) / 2);
  const int32_t bob = (static_cast<int32_t>(wave_amp) *
                       static_cast<int32_t>(sin64_q8(wave_phase))) >> 11;
  const Rgb8 glow = kLureHalo[(tick / 8u) % 8u];

  for (int32_t r = 0; r < static_cast<int32_t>(spr.h); ++r) {
    const char* row = spr.art[r];
    for (int32_t c = 0; c < static_cast<int32_t>(spr.w); ++c) {
      const uint8_t idx = art_hex(row[c]);
      if (idx != 14u && idx != 15u) continue; // 仅 'e'/'f' 诱饵像素发光
      const int32_t sx = flip_x ? (static_cast<int32_t>(spr.w) - 1 - c) : c;
      const int32_t px = x0 + sx;
      const int32_t py = y0 + r + bob + wag_dy(c, spr.tail_x, wave_phase, wave_amp);
      plot_additive_clip(sr, dst, px - 1, py,     glow.r, glow.g, glow.b, big_endian);
      plot_additive_clip(sr, dst, px + 1, py,     glow.r, glow.g, glow.b, big_endian);
      plot_additive_clip(sr, dst, px,     py - 1, glow.r, glow.g, glow.b, big_endian);
      plot_additive_clip(sr, dst, px,     py + 1, glow.r, glow.g, glow.b, big_endian);
      if (idx == 15u) {
        plot_additive_clip(sr, dst, px - 2, py,     glow.r / 2, glow.g / 2, glow.b / 2, big_endian);
        plot_additive_clip(sr, dst, px + 2, py,     glow.r / 2, glow.g / 2, glow.b / 2, big_endian);
        plot_additive_clip(sr, dst, px,     py - 2, glow.r / 2, glow.g / 2, glow.b / 2, big_endian);
        plot_additive_clip(sr, dst, px,     py + 2, glow.r / 2, glow.g / 2, glow.b / 2, big_endian);
      }
    }
  }
}

void blit_fish_sprite(const StripRect& sr, uint16_t* dst,
                      const FishSprite& spr, const uint16_t pal[16],
                      int32_t cx, int32_t cy, bool flip_x,
                      uint8_t wave_phase, uint8_t wave_amp,
                      bool blinking, bool big_endian) {
  (void)big_endian;
  const int32_t w = static_cast<int32_t>(spr.w);
  const int32_t x0 = cx - (w / 2);
  const int32_t y0 = cy - (static_cast<int32_t>(spr.h) / 2);
  const int32_t bob = (static_cast<int32_t>(wave_amp) *
                       static_cast<int32_t>(sin64_q8(wave_phase))) >> 11;

  for (int32_t r = 0; r < static_cast<int32_t>(spr.h); ++r) {
    const char* row = spr.art[r];
    const int32_t py_base = y0 + r + bob;
    for (int32_t c = 0; c < w; ++c) {
      const uint8_t pi = art_hex(row[c]);
      if (pi == 0) continue;
      const int32_t sx = flip_x ? (w - 1 - c) : c;
      const int32_t px = x0 + sx;
      const int32_t py = py_base + wag_dy(c, spr.tail_x, wave_phase, wave_amp);
      plot_clip(sr, dst, px, py, pal[pi]);
    }
  }

  // 眨眼：闭眼时用物种深色（pal[1]）盖住 2x2 眼睛所在行，画一条 2px 眼睑线
  if (blinking) {
    const int32_t ex = x0 + (flip_x ? (w - 1 - static_cast<int32_t>(spr.eye_x) - 1)
                                    : static_cast<int32_t>(spr.eye_x));
    const int32_t ey = y0 + static_cast<int32_t>(spr.eye_y) + bob;
    for (int32_t i = 0; i < 2; ++i) {
      plot_clip(sr, dst, ex + i, ey, pal[1]);
    }
  }
}

} // namespace ascii_ocean::detail
