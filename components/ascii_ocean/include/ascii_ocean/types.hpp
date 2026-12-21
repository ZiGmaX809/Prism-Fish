/**
 * @file types.hpp
 * @brief Core geometry, species enums, and incremental dirty-strip types for `ascii_ocean`.
 */

#ifndef ASCII_OCEAN_TYPES_HPP
#define ASCII_OCEAN_TYPES_HPP

#include <cstddef>
#include <cstdint>

#include "ascii_ocean/math.hpp"

namespace ascii_ocean {

/* 鱼缸容量：出厂 5 条，最多再放 3 条。满了之后再加鱼必须先放生一条
   （小程序会让用户选择放生谁；串口 addfish 自动放生最老的普通鱼） */
inline constexpr size_t kMaxFish       = 8u;
inline constexpr size_t kMaxFood       = 24u;
inline constexpr size_t kMaxBubbles    = 32u;
inline constexpr size_t kMaxParticles  = 32u;
inline constexpr size_t kKelpColumns   = 10u;
inline constexpr int32_t kMaxStrips    = 64;

/**
 * @brief Fish & kelp rarity tiers.
 */
enum class Rarity : uint8_t {
  kCommon    = 0, ///< 普通 (N)
  kRare      = 1, ///< 稀有 (R)
  kEpic      = 2, ///< 史诗 (SR)
  kLegendary = 3, ///< 传说 (SSR)
};

/**
 * @brief Kelp stalk varieties (visual & rarity diversity).
 */
enum class KelpKind : uint8_t {
  kRibbonKelp  = 0, ///< 普通：翠绿阔叶海带
  kFeatherWeed = 1, ///< 普通：细羽摇曳水草
  kCoralKelp   = 2, ///< 稀有：赤焰分叉珊瑚藻
  kGlowKelp    = 3, ///< 史诗：幽光星草（叶尖呼吸微光）
};

/**
 * @brief Built-in ASCII Ocean fish species (IDs 0..4 kept stable for compatibility).
 */
enum class SpeciesId : uint8_t {
  kGlowFish    = 0,  ///< 传说 SSR：棱镜荧光鱼（青蓝呼吸光环）
  kGoldfish    = 1,  ///< 普通 N  ：金鱼
  kClownfish   = 2,  ///< 普通 N  ：小丑鱼（依偎水草）
  kBass        = 3,  ///< 普通 N  ：翡翠鲈鱼（抢食敏锐）
  kFlyingFish  = 4,  ///< 稀有 R  ：银翼飞鱼（上层展翼）
  kGuppy       = 5,  ///< 普通 N  ：孔雀鱼（彩尾灵动）
  kBlueTang    = 6,  ///< 稀有 R  ：蓝吊鱼（宝蓝黄尾）
  kAngelfish   = 7,  ///< 稀有 R  ：神仙鱼（高挑飘逸）
  kPuffer      = 8,  ///< 史诗 SR ：河豚（周期鼓肚）
  kLanternFish = 9,  ///< 史诗 SR ：灯笼鱼（暖光诱饵）
  kKoi         = 10, ///< 史诗 SR ：三色锦鲤
  kDragonFish  = 11, ///< 传说 SSR：金龙鱼（金色呼吸光环）
  kSeaTurtle   = 12, ///< 史诗 SR ：海龟（慢速巡游）
  kCount       = 13,
};

/**
 * @brief Static metadata entry for a fish species.
 */
struct SpeciesMeta {
  const char* name;          ///< Short ASCII name for serial logs
  Rarity      rarity;        ///< Rarity tier
  uint8_t     weight;        ///< Weighted random draw weight (total = 100)
  bool        fixed_adult;   ///< True if species always renders its signature adult form
};

/**
 * @brief Lookup metadata table entry for a fish species.
 */
constexpr SpeciesMeta species_meta(SpeciesId sp) {
  switch (sp) {
    case SpeciesId::kGlowFish:    return {"GlowFish",    Rarity::kLegendary, 2u,  true};
    case SpeciesId::kGoldfish:    return {"Goldfish",    Rarity::kCommon,    17u, false};
    case SpeciesId::kClownfish:   return {"Clownfish",   Rarity::kCommon,    14u, false};
    case SpeciesId::kBass:        return {"Bass",        Rarity::kCommon,    13u, false};
    case SpeciesId::kFlyingFish:  return {"FlyingFish",  Rarity::kRare,      8u,  false};
    case SpeciesId::kGuppy:       return {"Guppy",       Rarity::kCommon,    16u, false};
    case SpeciesId::kBlueTang:    return {"BlueTang",    Rarity::kRare,      9u,  false};
    case SpeciesId::kAngelfish:   return {"Angelfish",   Rarity::kRare,      8u,  false};
    case SpeciesId::kPuffer:      return {"Puffer",      Rarity::kEpic,      3u,  false};
    case SpeciesId::kLanternFish: return {"LanternFish", Rarity::kEpic,      3u,  false};
    case SpeciesId::kKoi:         return {"Koi",         Rarity::kEpic,      3u,  false};
    case SpeciesId::kDragonFish:  return {"DragonFish",  Rarity::kLegendary, 2u,  true};
    case SpeciesId::kSeaTurtle:   return {"SeaTurtle",   Rarity::kEpic,      2u,  false};
    default:                      return {"Goldfish",    Rarity::kCommon,    0u,  false};
  }
}

/**
 * @brief Short rarity label string (ASCII).
 */
constexpr const char* rarity_name(Rarity r) {
  switch (r) {
    case Rarity::kCommon:    return "N";
    case Rarity::kRare:      return "R";
    case Rarity::kEpic:      return "SR";
    case Rarity::kLegendary: return "SSR";
    default:                 return "N";
  }
}

/**
 * @brief Fish growth visual stages (`kGlowFish` always renders its iconic glowing form).
 */
enum class LifeStage : uint8_t {
  kFry   = 1,
  kAdult = 2,
  kElder = 3,
};

/**
 * @brief Display & physical coordinate geometry (micrometers <-> pixels <-> grid cells).
 */
struct BoardGeometry {
  int32_t phys_w_um  = 23400; ///< Physical display width (um)
  int32_t phys_h_um  = 23400; ///< Physical display height (um)
  int32_t disp_w_px  = 240;   ///< Logical display width (px)
  int32_t disp_h_px  = 240;   ///< Logical display height (px)
  int32_t cell_px    = 2;     ///< Pixels per logical cell
  int32_t cell_um    = 195;   ///< Micrometers per logical cell
  int32_t grid_w     = 120;   ///< Logical grid columns
  int32_t grid_h     = 120;   ///< Logical grid rows
  int32_t strip_h_px = 16;    ///< Horizontal strip height (px)

  static constexpr BoardGeometry default_240x240() {
    return BoardGeometry{23400, 23400, 240, 240, 2, 195, 120, 120, 16};
  }

  constexpr int32_t strip_count() const {
    return (disp_h_px + strip_h_px - 1) / strip_h_px;
  }

  constexpr int32_t um_to_px(int32_t um) const {
    return (um * disp_w_px) / phys_w_um;
  }

  constexpr int32_t px_to_um(int32_t px) const {
    return (px * phys_w_um) / disp_w_px;
  }

  constexpr int32_t um_to_cell_x(int32_t um) const { return um / cell_um; }
  constexpr int32_t um_to_cell_y(int32_t um) const { return um / cell_um; }
  constexpr int32_t cell_center_um(int32_t g) const { return g * cell_um + (cell_um >> 1); }
};

/**
 * @brief Target horizontal strip rectangle passed to strip renderers.
 */
struct StripRect {
  int32_t x0_px      = 0;
  int32_t y0_px      = 0;
  int32_t span_w_px  = 240;
  int32_t strip_h_px = 16;
};

/**
 * @brief Dirty half-extents around an entity's pixel anchor.
 */
struct DirtyHalfExtents {
  int32_t half_w   = 24;
  int32_t half_top = 20;
  int32_t half_bot = 20;
};

/**
 * @brief Per-strip horizontal dirty column span `[min_x .. max_x]`.
 */
struct DirtyColSpan {
  uint16_t min_x = 0xFFFFu;
  uint16_t max_x = 0u;

  bool is_dirty() const { return min_x <= max_x; }
  void clear() { min_x = 0xFFFFu; max_x = 0u; }

  void expand(int32_t x0, int32_t x1, int32_t disp_w) {
    const int32_t lo = clamp_i32(x0, 0, disp_w - 1);
    const int32_t hi = clamp_i32(x1, 0, disp_w - 1);
    if (lo > hi) return;
    if (static_cast<uint16_t>(lo) < min_x) min_x = static_cast<uint16_t>(lo);
    if (static_cast<uint16_t>(hi) > max_x) max_x = static_cast<uint16_t>(hi);
  }
};

/**
 * @brief Incremental dirty-strip and horizontal-span tracker for low-bandwidth DMA updates.
 */
class DirtyTracker {
 public:
  void configure(const BoardGeometry& geom) {
    geom_ = geom;
    mark_all();
  }

  void mark_all() {
    const int32_t cnt = min_i32(geom_.strip_count(), kMaxStrips);
    strip_mask_ = (cnt >= 64) ? ~0ULL : ((1ULL << cnt) - 1ULL);
    for (int32_t s = 0; s < cnt; ++s) {
      spans_[s].min_x = 0u;
      spans_[s].max_x = static_cast<uint16_t>(geom_.disp_w_px - 1);
    }
  }

  void mark_rect_px(int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    const int32_t cy0 = clamp_i32(y0, 0, geom_.disp_h_px - 1);
    const int32_t cy1 = clamp_i32(y1, 0, geom_.disp_h_px - 1);
    if (cy0 > cy1) return;
    const int32_t s0 = cy0 / geom_.strip_h_px;
    const int32_t s1 = min_i32(cy1 / geom_.strip_h_px, min_i32(geom_.strip_count(), kMaxStrips) - 1);
    for (int32_t s = s0; s <= s1; ++s) {
      strip_mask_ |= (1ULL << s);
      spans_[s].expand(x0, x1, geom_.disp_w_px);
    }
  }

  void clear() {
    const int32_t cnt = min_i32(geom_.strip_count(), kMaxStrips);
    for (int32_t s = 0; s < cnt; ++s) {
      spans_[s].clear();
    }
    strip_mask_ = 0ULL;
  }

  uint64_t strip_mask() const { return strip_mask_; }
  const DirtyColSpan& col_span(int32_t s) const {
    return spans_[clamp_i32(s, 0, kMaxStrips - 1)];
  }

 private:
  BoardGeometry geom_{};
  uint64_t      strip_mask_ = 0ULL;
  DirtyColSpan  spans_[kMaxStrips]{};
};

/**
 * @brief Visual state snapshot for rendering one ASCII fish cleanly without coupling to AI.
 */
struct FishVisual {
  SpeciesId species      = SpeciesId::kGlowFish;
  LifeStage stage        = LifeStage::kAdult;
  int8_t    facing_x     = 1;
  uint8_t   anim_frame   = 0u;
  uint8_t   wave_phase   = 0u;
  uint8_t   wave_amp     = 2u;
  bool      blinking     = false;
  bool      biting       = false;
  bool      wings_spread = false; ///< Flying fish wing-spread OR pufferfish puff state
};

/**
 * @brief Callback invoked once per dirty strip during `AsciiOceanWorld::render_frame()`.
 *
 * @return True when the strip was accepted for DMA transfer. Return false to abort the
 *         rest of the frame: `render_frame()` stops immediately and keeps the dirty
 *         spans, so the caller can schedule a full redraw to recover the screen.
 */
using StripSubmitFn = bool (*)(int32_t strip_idx,
                               int32_t x0_px,
                               int32_t y0_px,
                               int32_t w_px,
                               int32_t h_px,
                               const uint16_t* pixels,
                               void* user);

} // namespace ascii_ocean

#endif /* ASCII_OCEAN_TYPES_HPP */
