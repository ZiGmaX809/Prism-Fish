/**
 * @file fish_sprites.hpp
 * @brief 像素实体鱼精灵：手绘点阵图数据 + 支持摆尾剪切波/翻面/眨眼的 RGB565 blitter。
 *
 * 设计要点（替代旧 ASCII 字形渲染）：
 *   - 每条鱼 = 一张「朝右」的点阵图（字符串点阵：'.'=透明，十六进制字符=16 色调色板
 *     索引），朝左游动时由 blitter 水平镜像，不需要额外存一份翻转图；
 *   - 摆尾动画不再逐帧画图：blitter 按 FishVisual::wave_phase 对「尾部区域」的列做
 *     正弦剪切（离头越远振幅越大），一张图即可游出流畅的波浪；
 *   - 眨眼 = 用物种深色覆盖眼睛块（FishSprite::eye_x/eye_y 定位）；
 *   - 发光鱼的招牌呼吸光环保留：blit 前先对全身不透明像素加法泛光。
 */

#ifndef ASCII_OCEAN_FISH_SPRITES_HPP
#define ASCII_OCEAN_FISH_SPRITES_HPP

#include <cstdint>

#include "ascii_ocean/draw_5x7.hpp"
#include "ascii_ocean/types.hpp"

namespace ascii_ocean::detail {

/** 单张鱼精灵（全部朝右绘制；游向朝左时镜像 blit） */
struct FishSprite {
  uint8_t w;        ///< 宽（像素）
  uint8_t h;        ///< 高（像素）
  int8_t  eye_x;    ///< 眼睛块左上角 x（朝右坐标系；眨眼时用物种深色覆盖）
  int8_t  eye_y;    ///< 眼睛块左上角 y（覆盖块为 2px 眼睑线）
  int8_t  tail_x;   ///< 尾部列数：列号 c < tail_x 的尾部区域按正弦包络摆动
  const char* const* art;  ///< 点阵字符串数组，h 行，每行至多 w 个字符
};

/** 按种类/成长阶段/展翼状态取精灵；返回指针静态存储，永不返回 NULL */
const FishSprite* get_species_sprite(SpeciesId sp, LifeStage st, bool wings_spread);

/**
 * @brief 把精灵按中心点 (cx,cy) blit 到条带缓冲（自动裁剪到条带矩形）。
 *
 * @param sr        目标条带矩形
 * @param dst       条带 RGB565 像素缓冲
 * @param spr       精灵（get_species_sprite 返回值）
 * @param pal       物种 16 色 RGB565 调色板（bake_all_species_palettes 产物）
 * @param cx,cy     鱼中心锚点（引擎坐标，像素）
 * @param flip_x    true = 水平镜像（朝左游）
 * @param wave_phase 摆尾波相位（0..63，与引擎 wave_phase 一致）
 * @param wave_amp  摆尾振幅档位（0=静止；1..3 常规游动）
 * @param blinking  true = 用调色板 [1] 深色盖住眼睛块（闭眼）
 * @param big_endian 输出字节序（面板 SPI 需要 BE 时为 true）
 */
void blit_fish_sprite(const StripRect& sr, uint16_t* dst,
                      const FishSprite& spr, const uint16_t pal[16],
                      int32_t cx, int32_t cy, bool flip_x,
                      uint8_t wave_phase, uint8_t wave_amp,
                      bool blinking, bool big_endian);

/** 发光光环色调 */
enum class HaloTone : uint8_t {
  kCyan = 0, ///< 棱镜荧光鱼：青蓝呼吸光环
  kGold = 1, ///< 金龙鱼：鎏金呼吸光环
};

/**
 * @brief 发光鱼/金龙鱼专属：对精灵每个不透明像素的 4 邻域做加法泛光（呼吸光环）。
 *
 * 在 blit_fish_sprite 之前调用；halo 颜色随 tick 做 0.25Hz 呼吸（Gamma-2.2 LUT）。
 */
void blit_fish_halo(const StripRect& sr, uint16_t* dst,
                    const FishSprite& spr,
                    int32_t cx, int32_t cy, bool flip_x,
                    uint8_t wave_phase, uint8_t wave_amp, uint32_t tick,
                    HaloTone tone, bool big_endian);

/**
 * @brief 深海灯笼鱼专属：给点阵中标记为诱饵高亮的像素（索引 'e'/'f'）加暖金呼吸泛光。
 */
void blit_lantern_lure_glow(const StripRect& sr, uint16_t* dst,
                            const FishSprite& spr,
                            int32_t cx, int32_t cy, bool flip_x,
                            uint8_t wave_phase, uint8_t wave_amp, uint32_t tick,
                            bool big_endian);

} // namespace ascii_ocean::detail

#endif /* ASCII_OCEAN_FISH_SPRITES_HPP */
