/**
 * @file bubu_scene.cpp
 * @brief 卜卜乐园场景实现：纯整数参数化几何渲染 + 30 FPS 弹性动画 + 同步荧光棒应援。
 *
 * 严格遵循零浮点、零堆分配、零 OS 依赖约束，与 ascii_ocean / xmas_scene 共享同一条带 DMA 管线。
 */

#include "bubu_scene/bubu_scene.hpp"

#include <cstring>

#include "ascii_ocean/draw_5x7.hpp"

namespace bubu_scene {
namespace {

using ascii_ocean::StripRect;
using ascii_ocean::abs_i32;
using ascii_ocean::clamp_i32;
using ascii_ocean::cos64_q8;
using ascii_ocean::max_i32;
using ascii_ocean::min_i32;
using ascii_ocean::sin64_q8;
using ascii_ocean::detail::pack_rgb565;
using ascii_ocean::detail::plot_additive_clip;
using ascii_ocean::detail::plot_clip;

struct Rgb8 {
  uint8_t r;
  uint8_t g;
  uint8_t b;
};

/* ========================================================================== */
/* 5 位卜卜吉祥物配色（回归第一版取自原图的高饱和清澈鲜亮色盘）               */
/* ========================================================================== */

constexpr Rgb8 kBodyCols[5] = {
    {255, 140, 194}, ///< 0: 粉卜卜 (#FF8CC2)
    {242,  82,  58}, ///< 1: 红卜卜 (#F2523A)
    { 14, 158,  82}, ///< 2: 绿卜卜 (#0E9E52)
    {244, 218,  28}, ///< 3: 黄卜卜 (#F4DA1C)
    { 24, 166, 228}, ///< 4: 蓝卜卜 (#18A6E2)
};

constexpr Rgb8 kColWhite      {255, 255, 255}; ///< 统一纯白眼白/嘴白
constexpr Rgb8 kColDark       { 20,  20,  26}; ///< 深炭黑瞳孔/嘴/缺口 #14141A
constexpr Rgb8 kColPinkIris   { 26, 168, 240}; ///< 粉卜卜蓝虹膜 #1AA8F0
constexpr Rgb8 kColRedIris    { 14, 168,  90}; ///< 红卜卜绿虹膜 #0EA85A
constexpr Rgb8 kColGreenIris  {242,  90,  60}; ///< 绿卜卜橘红虹膜 #F25A3C
constexpr Rgb8 kColYellowIris {255, 134, 184}; ///< 黄卜卜粉虹膜/半眯眼皮 #FF86B8
constexpr Rgb8 kColBlueFrame  {248, 224,  34}; ///< 蓝卜卜黄框眼镜 #F8E022

/** 全屏表情循环模式（kFaceLoop）的径向渐变背景规格（黄底纯色无渐变） */
struct FaceBgSpec {
  Rgb8   edge;    ///< 边缘底色
  Rgb8   center;  ///< 亮心颜色
  int16_t cx;     ///< 亮心 X
  int16_t cy;     ///< 亮心 Y
  bool   flat;    ///< true = 整屏纯色填充（黄卜卜）
};

constexpr FaceBgSpec kFaceBg[5] = {
    {{255, 140, 194}, {255, 176, 214}, 120, 215, false}, ///< 0 粉：亮心 #FFB0D6 在底部中下
    {{242,  82,  58}, {255, 118,  94}, 120, 118, false}, ///< 1 红：亮心 #FF765E
    {{ 14, 158,  82}, { 32, 189, 104}, 120, 118, false}, ///< 2 绿：亮心 #20BD68
    {{244, 218,  28}, {244, 218,  28}, 120, 118, true }, ///< 3 黄：纯色 #F4DA1C 无渐变
    {{ 24, 166, 228}, { 60, 192, 245}, 120, 118, false}, ///< 4 蓝：亮心 #3CC0F5
};

/** 荧光棒与粒子应援色盘（对应 5 位卜卜色 + 冰青霓虹） */
constexpr Rgb8 kNeonCols[6] = {
    {255, 108, 186}, ///< 粉霓虹
    {255,  96,  68}, ///< 橘红霓虹
    { 46, 232, 132}, ///< 翠绿霓虹
    {255, 224,  64}, ///< 柠檬黄霓虹
    { 54, 198, 255}, ///< 天蓝霓虹
    {184, 132, 255}, ///< 梦幻紫霓虹
};

/* ========================================================================== */
/* 纯整数精细三角函数（0.25° 步进，Q10 定点，覆盖 0..90°）                    */
/* ========================================================================== */

/** 0..90° 每 1° 的 sin(deg) * 1024，线性插值到 0.25° 精度（误差 < 0.0005） */
constexpr int16_t kSinDegQ10[91] = {
       0,   18,   36,   54,   71,   89,  107,  125,  143,  160,
     178,  195,  213,  230,  248,  265,  282,  299,  316,  333,
     350,  367,  384,  400,  417,  433,  449,  465,  481,  496,
     512,  527,  543,  558,  573,  587,  602,  616,  630,  644,
     658,  672,  685,  698,  711,  724,  737,  749,  761,  773,
     784,  796,  807,  818,  828,  839,  849,  859,  868,  878,
     887,  896,  904,  912,  920,  928,  935,  943,  949,  956,
     962,  968,  974,  979,  984,  989,  994,  998, 1002, 1005,
    1008, 1011, 1014, 1016, 1018, 1020, 1021, 1022, 1023, 1024,
    1024,
};

/** ang_q2 为 0.25° 单位，支持 [-360..+360]（±90°） */
inline int32_t sin_q2_to_q10(int32_t ang_q2) {
  const bool neg = (ang_q2 < 0);
  int32_t a = neg ? -ang_q2 : ang_q2;
  if (a > 360) a = 360;
  const int32_t deg = a >> 2;
  const int32_t frac = a & 3;
  int32_t v = kSinDegQ10[deg];
  if (frac != 0 && deg < 90) {
    v += ((kSinDegQ10[deg + 1] - v) * frac) >> 2;
  }
  return neg ? -v : v;
}

inline int32_t cos_q2_to_q10(int32_t ang_q2) {
  int32_t a = abs_i32(ang_q2);
  if (a > 360) a = 360;
  return sin_q2_to_q10(360 - a);
}

inline uint8_t scale_u8(uint8_t v, int32_t q8) {
  const int32_t out = (static_cast<int32_t>(v) * q8) >> 8;
  return static_cast<uint8_t>(clamp_i32(out, 0, 255));
}

inline void plot_scaled_add(const StripRect& sr, uint16_t* dst,
                            int32_t x, int32_t y, const Rgb8& c,
                            int32_t br_q8, bool be) {
  if (br_q8 <= 8) return;
  plot_additive_clip(sr, dst, x, y,
                     scale_u8(c.r, br_q8),
                     scale_u8(c.g, br_q8),
                     scale_u8(c.b, br_q8), be);
}

/** 判定点 (px, py) 是否在圆角矩形内（半宽 hw，半高 hh，圆角半径 cr） */
inline bool in_round_rect(int32_t px, int32_t py,
                          int32_t cx, int32_t cy,
                          int32_t hw, int32_t hh, int32_t cr) {
  const int32_t ax = abs_i32(px - cx);
  const int32_t ay = abs_i32(py - cy);
  if (ax > hw || ay > hh) return false;
  const int32_t ix = hw - cr;
  const int32_t iy = hh - cr;
  if (ax <= ix || ay <= iy) return true;
  const int32_t dx = ax - ix;
  const int32_t dy = ay - iy;
  return (dx * dx + dy * dy) <= (cr * cr);
}

/* ========================================================================== */
/* 嘴部线段预计算表（编译期固定端点，内循环零除法的点到线段距离判定）         */
/* ========================================================================== */

/**
 * 预计算一条线段：点到线段距离平方只需乘法 + 移位。
 *
 * 原实现 t_q8 = (c1 << 8) / len2 每像素一次除法；现把 1/len2 在编译期取倒数：
 *   t_q22 = (c1 * inv_q22) >> 22，其中 inv_q22 = round((1 << 22) / len2)。
 * 溢出分析（worst case，均含保守余量）：
 *   - 采样点被嘴部 bbox 约束在 |w| <= ~250；最长段 |v| = sqrt(8356) ≈ 91
 *     => c1 = w·v <= 250*91 ≈ 22800
 *   - 最短段 len2 = 720 => inv_q22 = 5827；c1 * inv_q22 <= 22800*5827 ≈ 133M << 2^31 ✓
 *   - 投影 vx * t_q22：t_q22 <= c1*inv_q22 <= 133M，vx <= 90 => 12G？
 *     注意 t_q22 先 >> 22 再乘：实际写法为 (vx * (t_q22 >> 10)) >> 12 不必——
 *     直接 (vx * t_q22) 需保证 t_q22 <= 2^22（c2 <= c1 时已走端点分支，
 *     此分支内 t_q22 = c1/len2 * 2^22 <= 2^22 = 4.19M）=> vx * t_q22 <= 90 * 4.19M ≈ 377M ✓
 */
struct SegPrecomp {
  int16_t ax;
  int16_t ay;
  int16_t vx;
  int16_t vy;
  int32_t len2;    ///< |v|^2（> 0）
  int32_t inv_q22; ///< round((1 << 22) / len2)
};

constexpr SegPrecomp mk_seg(int32_t ax_, int32_t ay_, int32_t bx_, int32_t by_) {
  const int32_t vx_ = bx_ - ax_;
  const int32_t vy_ = by_ - ay_;
  const int32_t len2_ = vx_ * vx_ + vy_ * vy_;
  return SegPrecomp{static_cast<int16_t>(ax_), static_cast<int16_t>(ay_),
                    static_cast<int16_t>(vx_), static_cast<int16_t>(vy_),
                    len2_, ((1 << 22) + (len2_ >> 1)) / len2_};
}

/** 点 (px,py) 到预计算线段的距离平方是否 <= r2（内循环零除法） */
inline bool seg_hit(const SegPrecomp& s, int32_t px, int32_t py, int32_t r2) {
  const int32_t wx = px - s.ax;
  const int32_t wy = py - s.ay;
  const int32_t c1 = wx * s.vx + wy * s.vy;
  if (c1 <= 0) {
    return (wx * wx + wy * wy) <= r2; // 最近点是端点 A
  }
  if (s.len2 <= c1) {
    const int32_t ex = px - (s.ax + s.vx);
    const int32_t ey = py - (s.ay + s.vy);
    return (ex * ex + ey * ey) <= r2; // 最近点是端点 B
  }
  const int32_t t_q12 = (c1 * s.inv_q22) >> 10; // Q12 投影 [0, 4096]
  const int32_t dx = px - (s.ax + ((s.vx * t_q12) >> 12));
  const int32_t dy = py - (s.ay + ((s.vy * t_q12) >> 12));
  return (dx * dx + dy * dy) <= r2;
}

/* 各卜卜嘴部线段表（端点与旧 dist_seg_sq 调用完全一致） */
constexpr SegPrecomp kSegBlue[2] = {
    mk_seg(-24,  92,   0, 120),
    mk_seg(  0, 120,  24,  92),
};
constexpr SegPrecomp kSegPink[6] = {
    mk_seg(-84, 42, -64, 66),
    mk_seg(-64, 66, -34, 68),
    mk_seg(-34, 68,   0, 50),
    mk_seg(  0, 50,  34, 68),
    mk_seg( 34, 68,  64, 66),
    mk_seg( 64, 66,  84, 42),
};
constexpr SegPrecomp kSegGreen[4] = {
    mk_seg(-112, 62, -64, 62),
    mk_seg( -64, 62, -24, 94),
    mk_seg( -24, 94,  18, 62),
    mk_seg(  18, 62,  76, 68),
};
constexpr SegPrecomp kSegRed[2] = {
    mk_seg(-38, 84, -26, 108),
    mk_seg(-26, 108, 64, 92),
};
constexpr SegPrecomp kSegYellow[1] = {
    mk_seg(20, 48, 56, 48),
};

/* ========================================================================== */
/* 全屏映射 constexpr 常量表：240x240 <-> 归一化 [-256, +256]（112px = 256）  */
/*   nx(px) = (px - 120) * 512 / 224；相邻差恒为 +2/+3，供行内增量步进        */
/* ========================================================================== */

struct NxTables {
  int16_t nx[240];   ///< 归一化 x 坐标
  uint8_t step[240]; ///< 0 = 与下一位差 +2，1 = 差 +3（末位填 0，扫描循环不会读到）
};

constexpr NxTables make_nx_tables() {
  NxTables t{};
  for (int32_t i = 0; i < 240; ++i) {
    t.nx[i] = static_cast<int16_t>(((i - 120) * 512) / 224);
  }
  for (int32_t i = 0; i + 1 < 240; ++i) {
    t.step[i] = (t.nx[i + 1] - t.nx[i] == 3) ? 1u : 0u;
  }
  t.step[239] = 0u;
  return t;
}

constexpr NxTables kNx = make_nx_tables();

struct NyTable {
  int16_t ny[240];
};

constexpr NyTable make_ny_table() {
  NyTable t{};
  for (int32_t i = 0; i < 240; ++i) {
    t.ny[i] = static_cast<int16_t>(((i - 120) * 512) / 224);
  }
  return t;
}

constexpr NyTable kNy = make_ny_table();

/* ========================================================================== */
/* 5 位卜卜的归一化模型空间着色器（坐标范围 [-256, +256]，半径 = 256）        */
/*                                                                           */
/* 优化版：接收帧级预计算的 PreparedExpr，内循环零除法/零三角查表/零打包。    */
/* 色槽映射（c0..c3，命中后直接返回打包好的 uint16_t）：                     */
/*   蓝: c0=镜框 c1=眼白 c2=瞳孔/嘴   粉: c0=眼白 c1=虹膜 c2=嘴              */
/*   绿: c0=眼白 c1=虹膜 c2=嘴       黄: c0=眼白/嘴白 c1=虹膜 c2=嘴缝缺口   */
/*   红: c0=眼白 c1=虹膜 c2=嘴                                              */
/* 返回 0 = 非五官像素（圆球模式填球体底色，全屏模式保留渐变背景）。         */
/* ========================================================================== */

/** 判定偏移量 (dx, dy) 是否在椭圆内（以中心为原点，避免重复减法） */
inline bool in_ellipse_d(int32_t dx, int32_t dy, int32_t rx, int32_t ry) {
  const int32_t rx2 = rx * rx;
  const int32_t ry2 = ry * ry;
  return (dx * dx * ry2 + dy * dy * rx2) <= (rx2 * ry2);
}

/** 判定偏移量 (dx, dy) 是否在圆内 */
inline bool in_circle_d(int32_t dx, int32_t dy, int32_t r) {
  return (dx * dx + dy * dy) <= (r * r);
}

/**
 * 竖向压扁采样（PreparedExpr 预计算倒数版）：显示坐标 dy -> 未压扁样本坐标。
 * 先按压扁后实际半高（nominal_ry * scale / 256）快速剔除（纯乘法），
 * eye_scale_y == 256 时直通，否则用预计算的 Q18 倒数还原，内循环零除法。
 */
inline bool eye_sample_dy_pp(const PreparedExpr& pp, int32_t dy, int32_t nominal_ry,
                             int32_t* dy_s_out) {
  const int32_t ady = (dy < 0) ? -dy : dy;
  if (ady * 256 > nominal_ry * pp.eye_scale_y) {
    return false;
  }
  if (pp.eye_inv_q18 == 0) {
    *dy_s_out = dy; // eye_scale_y == 256：无压扁
    return true;
  }
  *dy_s_out = (dy * pp.eye_inv_q18) >> 18;
  return true;
}

/* ---- 蓝卜卜：橙框大眼镜（乖巧），眼镜+双眼随 head 弹跳、V 嘴滞后跟随 ---- */

/** 眼睛层（含眼镜框）：只判定镜框与双眼，命中返回打包色，0 = miss */
inline uint16_t eye_blue_packed(const PreparedExpr& pp, bool rim,
                                int32_t fx, int32_t fy) {
  // 超大夸张的圆角方框眼镜（随头部一起弹跳，带鼻梁）
  const bool left_outer  = in_round_rect(fx, fy, -88, -28, 84, 86, 26);
  const bool left_inner  = in_round_rect(fx, fy, -88, -28, 56, 58, 14);
  const bool right_outer = in_round_rect(fx, fy,  88, -22, 84, 86, 26);
  const bool right_inner = in_round_rect(fx, fy,  88, -22, 56, 58, 14);
  const bool bridge      = (fx >= -22 && fx <= 22 && fy >= -44 && fy <= -10);
  if ((left_outer && !left_inner) || (right_outer && !right_inner) || bridge) {
    return rim ? pp.c0_rim : pp.c0;
  }

  // 镜框内两颗靠鼻梁的小圆白眼 + 圆瞳孔（两眼顺序测试，左眼优先）
  for (int32_t ei = 0; ei < 2; ++ei) {
    const int32_t ecx = (ei == 0) ? -56 : 48;
    const int32_t ecy = (ei == 0) ? -24 : -20;
    const int32_t dx  = fx - ecx;
    if (dx < -30 || dx > 30) continue;
    int32_t sy = 0;
    if (!eye_sample_dy_pp(pp, fy - ecy, 30, &sy)) continue;
    if (!in_circle_d(dx, sy, 30)) continue;
    const int32_t pr = (16 * pp.pupil_scale) >> 8;
    if (in_circle_d(dx - pp.pupil_dx, sy - pp.pupil_dy, pr)) {
      return rim ? pp.c2_rim : pp.c2;
    }
    return rim ? pp.c1_rim : pp.c1;
  }
  return 0;
}

/** 嘴巴层：只判定 V 微笑嘴（独立滞后跟随，零除法线段表） */
inline uint16_t mouth_blue_packed(const PreparedExpr& pp, bool rim,
                                  int32_t fx, int32_t fy, int32_t mx, int32_t my) {
  (void)fx;
  (void)fy; // 蓝卜卜嘴走独立 mouth 矩阵坐标
  if (my >= 72 && my <= 148 && mx >= -52 && mx <= 52) {
    if (seg_hit(kSegBlue[0], mx, my, 15 * 15) || seg_hit(kSegBlue[1], mx, my, 15 * 15)) {
      return rim ? pp.c2_rim : pp.c2;
    }
  }
  return 0;
}

/* ---- 粉卜卜：竖椭圆蓝眼 + 波浪嘴（调皮：歪头 + 瞳孔放大上移） ---- */

/** 眼睛层：两颗竖直大椭圆白眼（中心 (±52, -72)，半轴 46x72）+ 可放大瞳孔 */
inline uint16_t eye_pink_packed(const PreparedExpr& pp, bool rim,
                                int32_t fx, int32_t fy) {
  // 两眼顺序测试（左眼优先）
  for (int32_t ei = 0; ei < 2; ++ei) {
    const int32_t ecx = (ei == 0) ? -52 : 52;
    const int32_t dx  = fx - ecx;
    if (dx < -46 || dx > 46) continue;
    int32_t sy = 0;
    if (!eye_sample_dy_pp(pp, fy + 72, 72, &sy)) continue;
    if (!in_ellipse_d(dx, sy, 46, 72)) continue;
    // 竖椭圆眼珠：nominal 略靠内上（x 内偏 7、y 上偏 6），可放大/偏移
    const int32_t ix_ofs = (ei == 0) ? 7 : -7;
    const int32_t irx = (25 * pp.pupil_scale) >> 8;
    const int32_t iry = (48 * pp.pupil_scale) >> 8;
    if (in_ellipse_d(dx - ix_ofs - pp.pupil_dx, sy - 6 - pp.pupil_dy, irx, iry)) {
      return rim ? pp.c1_rim : pp.c1;
    }
    return rim ? pp.c0_rim : pp.c0;
  }
  return 0;
}

/** 嘴巴层：圆润波浪笑嘴（6 段平滑弧线，可倾斜"斜扬"） */
inline uint16_t mouth_pink_packed(const PreparedExpr& pp, bool rim,
                                  int32_t fx, int32_t fy, int32_t mx, int32_t my) {
  (void)fx;
  (void)fy; // 粉卜卜嘴走独立 mouth 矩阵坐标
  // 整体在眼底(y=0)下方 24+ 单位，与眼睛保持舒适间距
  if (my >= 20 && my <= 102 && mx >= -108 && mx <= 108) {
    for (int32_t si = 0; si < 6; ++si) {
      if (seg_hit(kSegPink[si], mx, my, 15 * 15)) {
        return rim ? pp.c2_rim : pp.c2;
      }
    }
  }
  return 0;
}

/* ---- 绿卜卜：扁横红珠眼 + 锯齿嘴（呆萌：压扁眨眼 + 右上角急闪） ---- */

/** 眼睛层：紧挨的一对小扁横椭圆白眼（中心 (-66, -18) 与 (0, -18)，半轴 35x22） */
inline uint16_t eye_green_packed(const PreparedExpr& pp, bool rim,
                                 int32_t fx, int32_t fy) {
  // 两眼顺序测试（左眼优先），急闪时整颗眼随 eye_dx/eye_dy 甩动
  for (int32_t ei = 0; ei < 2; ++ei) {
    const int32_t ecx = (ei == 0) ? -68 : 20;
    const int32_t dx  = fx - ecx - pp.eye_dx;
    if (dx < -44 || dx > 44) continue;
    int32_t sy = 0;
    if (!eye_sample_dy_pp(pp, fy + 42 - pp.eye_dy, 28, &sy)) continue;
    if (!in_ellipse_d(dx, sy, 44, 28)) continue;
    // 小椭圆红眼珠（瞳孔可再独立偏移）
    if (in_ellipse_d(dx - pp.pupil_dx, sy - pp.pupil_dy,
                     (23 * pp.pupil_scale) >> 8, (15 * pp.pupil_scale) >> 8)) {
      return rim ? pp.c1_rim : pp.c1;
    }
    return rim ? pp.c0_rim : pp.c0;
  }
  return 0;
}

/** 嘴巴层：眼睛正下方偏长的呆萌锯齿波浪嘴（零除法线段表，固定在 face 坐标） */
inline uint16_t mouth_green_packed(const PreparedExpr& pp, bool rim,
                                   int32_t fx, int32_t fy, int32_t mx, int32_t my) {
  (void)mx;
  (void)my;
  if (fy >= 32 && fy <= 122 && fx >= -132 && fx <= 102) {
    for (int32_t si = 0; si < 4; ++si) {
      if (seg_hit(kSegGreen[si], fx, fy, 15 * 15)) {
        return rim ? pp.c2_rim : pp.c2;
      }
    }
  }
  return 0;
}

/* ---- 黄卜卜：半眯 D 形粉虹膜眼 + 露齿笑（慵懒：下沉闭眼成细粉线） ---- */

/** 眼睛层：两颗半眯 D 形眼（平边朝上 fy = -88），闭眼压成细粉斜线 */
inline uint16_t eye_yellow_packed(const PreparedExpr& pp, bool rim,
                                  int32_t fx, int32_t fy) {
  // 两眼顺序测试（左眼优先）。闭眼时 eye_scale_y 绕平边中心压扁，
  // 粉虹膜与眼白被压成清晰锐利的细粉斜线
  for (int32_t ei = 0; ei < 2; ++ei) {
    const int32_t ecx = (ei == 0) ? -80 : 80;
    const int32_t dx  = fx - ecx;
    if (dx < -58 || dx > 58) continue;
    int32_t sy = 0;
    if (!eye_sample_dy_pp(pp, fy + 88, 58, &sy)) continue;
    if (sy < 0) continue; // D 形眼：平边以上不画
    if (!in_circle_d(dx, sy, 58)) continue;
    // 闭眼越深虹膜占比越大（256-scale 线性放大 35->58），细线以粉色为主更清晰
    const int32_t pr = 58 - ((23 * pp.eye_scale_y) >> 8);
    if (in_circle_d(dx - pp.pupil_dx, sy - pp.pupil_dy, pr)) {
      return rim ? pp.c1_rim : pp.c1;
    }
    return rim ? pp.c0_rim : pp.c0;
  }
  return 0;
}

/** 嘴巴层：白色露齿大笑（圆润半椭圆白嘴 + 右上黑色小嘴缝，固定在 face 坐标） */
inline uint16_t mouth_yellow_packed(const PreparedExpr& pp, bool rim,
                                    int32_t fx, int32_t fy, int32_t mx, int32_t my) {
  (void)mx;
  (void)my;
  if (fy >= 10 && fy <= 118 && fx >= -88 && fx <= 90) {
    if (in_ellipse_d(fx - 2, fy - 34, 78, 68) && fy >= 26) {
      if (seg_hit(kSegYellow[0], fx, fy, 14 * 14)) {
        return rim ? pp.c2_rim : pp.c2;
      }
      return rim ? pp.c0_rim : pp.c0;
    }
  }
  return 0;
}

/* ---- 红卜卜：歪斜绿眼 + 坏笑撇嘴（酷拽：大幅歪头 + 斜线眨眼 + 左斜视） ---- */

/** 眼睛层：较宽间距的双白正圆眼（中心 (±82, -24)，半径 56）+ 翠绿大圆眼珠 */
inline uint16_t eye_red_packed(const PreparedExpr& pp, bool rim,
                               int32_t fx, int32_t fy) {
  // 两眼顺序测试（左眼优先）。左斜视时仅绿眼珠明显向左甩（eye_dx），眼白眼眶保持原位
  for (int32_t ei = 0; ei < 2; ++ei) {
    const int32_t ecx = (ei == 0) ? -82 : 82;
    const int32_t dx  = fx - ecx;
    if (dx < -56 || dx > 56) continue;
    int32_t sy = 0;
    if (!eye_sample_dy_pp(pp, fy + 30 - pp.eye_dy, 56, &sy)) continue;
    if (!in_circle_d(dx, sy, 56)) continue;
    // 翠绿大圆眼珠（极速眨眼压成极窄斜线；闭眼越深虹膜占比越大 35->56）
    const int32_t pr = 56 - ((21 * pp.eye_scale_y) >> 8);
    if (in_circle_d(dx - pp.eye_dx - pp.pupil_dx, sy - pp.pupil_dy, pr)) {
      return rim ? pp.c1_rim : pp.c1;
    }
    return rim ? pp.c0_rim : pp.c0;
  }
  return 0;
}

/** 嘴巴层：歪头下方的坏笑撇嘴（零除法线段表，固定在 face 坐标） */
inline uint16_t mouth_red_packed(const PreparedExpr& pp, bool rim,
                                 int32_t fx, int32_t fy, int32_t mx, int32_t my) {
  (void)mx;
  (void)my;
  if (fy >= 44 && fy <= 146 && fx >= -86 && fx <= 86) {
    if (seg_hit(kSegRed[0], fx, fy, 15 * 15) || seg_hit(kSegRed[1], fx, fy, 15 * 15)) {
      return rim ? pp.c2_rim : pp.c2;
    }
  }
  return 0;
}

/** 眼睛层统一分发（命中返回打包色，0 = miss） */
inline uint16_t eval_eye_packed(MascotKind kind, const PreparedExpr& pp, bool rim,
                                int32_t fx, int32_t fy) {
  switch (kind) {
    case MascotKind::kPink:   return eye_pink_packed(pp, rim, fx, fy);
    case MascotKind::kRed:    return eye_red_packed(pp, rim, fx, fy);
    case MascotKind::kGreen:  return eye_green_packed(pp, rim, fx, fy);
    case MascotKind::kYellow: return eye_yellow_packed(pp, rim, fx, fy);
    case MascotKind::kBlue:   return eye_blue_packed(pp, rim, fx, fy);
    default:                  return 0;
  }
}

/** 嘴巴层统一分发（命中返回打包色，0 = miss） */
inline uint16_t eval_mouth_packed(MascotKind kind, const PreparedExpr& pp, bool rim,
                                  int32_t fx, int32_t fy, int32_t mx, int32_t my) {
  switch (kind) {
    case MascotKind::kPink:   return mouth_pink_packed(pp, rim, fx, fy, mx, my);
    case MascotKind::kRed:    return mouth_red_packed(pp, rim, fx, fy, mx, my);
    case MascotKind::kGreen:  return mouth_green_packed(pp, rim, fx, fy, mx, my);
    case MascotKind::kYellow: return mouth_yellow_packed(pp, rim, fx, fy, mx, my);
    case MascotKind::kBlue:   return mouth_blue_packed(pp, rim, fx, fy, mx, my);
    default:                  return 0;
  }
}

/**
 * 五官求值核心：坐标已变换到 face/mouth 局部系，命中返回打包色（0 = miss）。
 * 遮挡优先级与旧版逐像素着色完全一致：眼睛层优先于嘴巴层。
 */
inline uint16_t eval_face_packed(MascotKind kind, const PreparedExpr& pp, bool rim,
                                 int32_t fx, int32_t fy, int32_t mx, int32_t my) {
  const uint16_t eye = eval_eye_packed(kind, pp, rim, fx, fy);
  if (eye != 0u) return eye;
  return eval_mouth_packed(kind, pp, rim, fx, fy, mx, my);
}

/**
 * 舞台圆球模式的单点入口：模型坐标 (ux, uy) 先过 face/mouth 矩阵，
 * 并用保守粗包围盒快速剔除圆内绝大多数五官外像素（嘴部矩阵乘法仅在其后执行）。
 */
inline uint16_t eval_face_at(MascotKind kind, const PreparedExpr& pp, bool rim,
                             int32_t ux, int32_t uy) {
  const int32_t fx = (ux * pp.m00 + uy * pp.m01 + pp.fo_x) >> 10;
  if (fx < -190 || fx > 190) return 0; // 所有五官 face 坐标的保守包围盒
  const int32_t fy = (ux * pp.m10 + uy * pp.m11 + pp.fo_y) >> 10;
  if (fy < -160 || fy > 160) return 0;
  const int32_t mx = (ux * pp.mc00 + uy * pp.mc01 + pp.mo_x) >> 10;
  const int32_t my = (ux * pp.mc10 + uy * pp.mc11 + pp.mo_y) >> 10;
  return eval_face_packed(kind, pp, rim, fx, fy, mx, my);
}

/* ========================================================================== */
/* 5 档人数的排版表（240x240 居中构图，5 人完美还原原图 3+2 布局）            */
/* ========================================================================== */

struct SlotLayout {
  int16_t cx;
  int16_t foot_y;
  int16_t radius;
};

constexpr SlotLayout kLayout1[1] = {
    {120, 166, 54},
};

constexpr SlotLayout kLayout2[2] = {
    { 72, 160, 38},
    {168, 160, 38},
};

constexpr SlotLayout kLayout3[3] = {
    { 50, 158, 31},
    {120, 146, 33},
    {190, 158, 31},
};

constexpr SlotLayout kLayout4[4] = {
    { 74, 100, 29},
    {166, 100, 29},
    { 74, 180, 30},
    {166, 180, 30},
};

constexpr SlotLayout kLayout5[5] = {
    { 46,  98, 29},
    {120,  98, 29},
    {194,  98, 29},
    { 78, 180, 30},
    {162, 180, 30},
};

/* ========================================================================== */
/* 微表情关键帧插值辅助（纯整数，Q16 定点，无浮点无除法热点）                 */
/* ========================================================================== */

/** 平滑 S 曲线插值（三次 smoothstep 3p^2 - 2p^3）：t 在 [t0, t1] 内从 v0 过渡到 v1 */
inline int32_t kf_smooth(int32_t t, int32_t t0, int32_t t1, int32_t v0, int32_t v1) {
  if (t <= t0) return v0;
  if (t >= t1) return v1;
  const int32_t p  = ((t - t0) * 32768) / (t1 - t0); // Q15 进度 0..32768（p*p 不溢出）
  const int32_t p2 = (p * p) >> 15;                  // p^2（Q15）
  const int32_t p3 = (p2 * p) >> 15;                 // p^3（Q15）
  const int32_t s  = 3 * p2 - 2 * p3;                // 3p^2 - 2p^3（Q15）
  return v0 + (((v1 - v0) * s) >> 15);
}

/** 线性插值：机械感的快速眨眼用直线段更利落 */
inline int32_t kf_line(int32_t t, int32_t t0, int32_t t1, int32_t v0, int32_t v1) {
  if (t <= t0) return v0;
  if (t >= t1) return v1;
  return v0 + (((v1 - v0) * (t - t0)) / (t1 - t0));
}

/**
 * 逐字段比较两帧微表情参数是否完全相等（静止凝视/停留帧检测）。
 * 全部 13 个字段相等 ⟹ build_prepared 产物（矩阵/颜色/包围盒）逐位一致
 * ⟹ 全屏表情画面与上一帧逐像素相同 ⟹ 不需要标任何脏区。
 */
inline bool expr_params_equal(const ExprParams& a, const ExprParams& b) {
  return a.head_dx == b.head_dx && a.head_dy == b.head_dy &&
         a.head_tilt_q2 == b.head_tilt_q2 && a.eye_dx == b.eye_dx &&
         a.eye_dy == b.eye_dy && a.eye_scale_y == b.eye_scale_y &&
         a.pupil_dx == b.pupil_dx && a.pupil_dy == b.pupil_dy &&
         a.pupil_scale == b.pupil_scale && a.mouth_dx == b.mouth_dx &&
         a.mouth_dy == b.mouth_dy && a.mouth_tilt_q2 == b.mouth_tilt_q2;
}

/**
 * 分段关键帧曲线：kts/kvs 为递增关键帧时间点与数值（points 个），
 * 区间外钳位端点值。smooth = true 用 S 曲线（柔软），false 用直线（利落）。
 */
inline int32_t kf_curve(int32_t t, const int32_t* kts, const int32_t* kvs,
                        int32_t points, bool smooth) {
  if (t <= kts[0]) return kvs[0];
  for (int32_t i = 0; i + 1 < points; ++i) {
    if (t <= kts[i + 1]) {
      return smooth ? kf_smooth(t, kts[i], kts[i + 1], kvs[i], kvs[i + 1])
                    : kf_line(t, kts[i], kts[i + 1], kvs[i], kvs[i + 1]);
    }
  }
  return kvs[points - 1];
}

/* ========================================================================== */
/* 帧级预计算（PreparedExpr）：矩阵合成 / 颜色打包 / 倒数 / 屏幕包围盒        */
/* ========================================================================== */

/** 五官两层包围盒 nominal 定义（face 坐标，含安全余量；绿眼区动态另加偏移外扩） */
constexpr int32_t kFeatEyeBox[5][4] = {
    {-106, -152, 106,    8}, // 0 粉：眼 y -144..0
    {-146,  -94, 146,   34}, // 1 红：眼 y -86..26
    {-120,  -78,  72,   -6}, // 2 绿：眼 nominal y -72..-12（eye_dx/eye_dy 帧级外扩）
    {-146, -154, 146,  -22}, // 3 黄：眼 y -146..-30
    {-180, -122, 180,   66}, // 4 蓝：眼镜框 y -114..58
};

/** 嘴区包围盒 nominal 定义（face 坐标；粉/蓝的嘴过 mouth 矩阵，其余过 face 矩阵） */
constexpr int32_t kFeatMouthBox[5][4] = {
    {-116,  12, 116,  110}, // 0 粉：嘴 my 20..102
    { -94,  36,  94,  154}, // 1 红：嘴 fy 44..146
    {-140,  24, 110,  130}, // 2 绿：嘴 fy 32..122
    { -96,  18,  98,  126}, // 3 黄：嘴 fy 26..118
    { -60,  64,  60,  156}, // 4 蓝：嘴 my 72..148
};

/** 每卜卜嘴区使用的变换矩阵选择：true = mouth 矩阵，false = face 矩阵 */
constexpr bool kMouthUsesMouthMat[5] = {true, false, false, false, true};

/**
 * 把 nominal face 空间矩形映射到屏幕像素包围盒。
 * 渲染层坐标流是 屏幕(px,py) → nx/ny → 正向矩阵 A + fo → face 坐标，
 * 因此包围盒必须经**逆矩阵 A^-1** 从 face 空间反投影回 nx/ny 空间
 * （矩阵含旋转时正逆投影结果不同，用正向会裁掉边缘像素）。
 * 最后映射 nx → 屏幕 x = 120 + nx*7/16（224px = 512 units），加 3px 保守余量。
 */
inline void project_box(const int32_t box[4],
                        int32_t m00, int32_t m01, int32_t m10, int32_t m11,
                        int32_t ofx, int32_t ofy,
                        int16_t* bx0, int16_t* bx1, int16_t* by0, int16_t* by1) {
  /* 逆矩阵推导：fx_num = nx*m00 + ny*m01 + ofx（Q10 分子）。
   * 令 dx10 = (fx<<10) - ofx、dy10 = (fy<<10) - ofy（把 face 坐标升到分子级），
   * 则 [m00 m01; m10 m11]·[nx;ny] = [dx10;dy10]，解线性方程组：
   *   nx = ( m11*dx10 - m01*dy10) / det
   *   ny = (-m10*dx10 + m00*dy10) / det，det = m00*m11 - m01*m10（≈1024^2 > 0）
   * 溢出界：|dx10| ≤ ~250K，乘 m11 ≤ 1024 → 每项 ≤ 2.6e8，int32 安全。 */
  const int32_t det = m00 * m11 - m01 * m10;
  int32_t xmin = 2147483647;
  int32_t xmax = -2147483647;
  int32_t ymin = 2147483647;
  int32_t ymax = -2147483647;
  for (int32_t i = 0; i < 4; ++i) {
    const int32_t fx = (i & 1) ? box[2] : box[0]; // face 空间角点
    const int32_t fy = (i & 2) ? box[3] : box[1];
    const int32_t dx10 = fx * 1024 - ofx; // 乘法而非左移：fx 可为负，左移负数是 UB
    const int32_t dy10 = fy * 1024 - ofy;
    const int32_t nx = (m11 * dx10 - m01 * dy10) / det;
    const int32_t ny = (m00 * dy10 - m10 * dx10) / det;
    const int32_t px = 120 + ((nx * 7) >> 4);
    const int32_t py = 120 + ((ny * 7) >> 4);
    xmin = min_i32(xmin, px);
    xmax = max_i32(xmax, px);
    ymin = min_i32(ymin, py);
    ymax = max_i32(ymax, py);
  }
  *bx0 = static_cast<int16_t>(clamp_i32(xmin - 3, 0, 239));
  *bx1 = static_cast<int16_t>(clamp_i32(xmax + 3, 0, 239));
  *by0 = static_cast<int16_t>(clamp_i32(ymin - 3, 0, 239));
  *by1 = static_cast<int16_t>(clamp_i32(ymax + 3, 0, 239));
}

/**
 * 把 nominal face 空间矩形逆投影到归一化模型坐标 (ux, uy) 的粗包围盒。
 * 与 project_box 同一套逆矩阵推导，但直接输出模型坐标（不做 nx→屏幕映射），
 * 供舞台圆球模式 draw_mascot_strip 对五官外像素做快速拒判。
 * 外扩 10 单位余量：覆盖 Q10 旋转舍入与线段/椭圆边界采样误差。
 */
inline void project_box_model(const int32_t box[4],
                              int32_t m00, int32_t m01, int32_t m10, int32_t m11,
                              int32_t ofx, int32_t ofy,
                              int16_t* bx0, int16_t* bx1, int16_t* by0, int16_t* by1) {
  const int32_t det = m00 * m11 - m01 * m10;
  int32_t xmin = 2147483647;
  int32_t xmax = -2147483647;
  int32_t ymin = 2147483647;
  int32_t ymax = -2147483647;
  for (int32_t i = 0; i < 4; ++i) {
    const int32_t fx = (i & 1) ? box[2] : box[0]; // face 空间角点
    const int32_t fy = (i & 2) ? box[3] : box[1];
    const int32_t dx10 = fx * 1024 - ofx;
    const int32_t dy10 = fy * 1024 - ofy;
    const int32_t nx = (m11 * dx10 - m01 * dy10) / det;
    const int32_t ny = (m00 * dy10 - m10 * dx10) / det;
    xmin = min_i32(xmin, nx);
    xmax = max_i32(xmax, nx);
    ymin = min_i32(ymin, ny);
    ymax = max_i32(ymax, ny);
  }
  *bx0 = static_cast<int16_t>(clamp_i32(xmin - 10, -256, 256));
  *bx1 = static_cast<int16_t>(clamp_i32(xmax + 10, -256, 256));
  *by0 = static_cast<int16_t>(clamp_i32(ymin - 10, -256, 256));
  *by1 = static_cast<int16_t>(clamp_i32(ymax + 10, -256, 256));
}

/** 打包一套五官色（正常 + 边缘收边 212/256 两档） */
inline void pack_color_pair(const Rgb8& c, bool be,
                            uint16_t* norm, uint16_t* rim) {
  *norm = pack_rgb565(c.r, c.g, c.b, be);
  *rim = pack_rgb565(scale_u8(c.r, 212), scale_u8(c.g, 212), scale_u8(c.b, 212), be);
}

/**
 * 从当前帧 ExprParams 构建 PreparedExpr：
 *   - 合成 face 矩阵（内建歪头角 x head_tilt，单次旋转）并把 head 平移并入常量；
 *   - 合成 mouth 矩阵（绕 (0,106) 支点）；
 *   - 预打包全部五官/球体颜色（正常 + 收边两套）；
 *   - 预计算眼睛压扁倒数与 x 步进系数；
 *   - 投影两层五官包围盒到屏幕像素。
 */
inline PreparedExpr build_prepared(MascotKind kind, const ExprParams& ep, bool be) {
  PreparedExpr pp;
  const uint8_t k = static_cast<uint8_t>(kind) % 5u;

  /* ---- 颜色打包（按各卜卜色槽映射） ---- */
  const Rgb8& body = kBodyCols[k];
  pack_color_pair(body, be, &pp.body, &pp.body_rim);
  switch (kind) {
    case MascotKind::kBlue: // c0=镜框 c1=眼白 c2=瞳孔/嘴
      pack_color_pair(kColBlueFrame, be, &pp.c0, &pp.c0_rim);
      pack_color_pair(kColWhite,     be, &pp.c1, &pp.c1_rim);
      pack_color_pair(kColDark,      be, &pp.c2, &pp.c2_rim);
      pack_color_pair(kColDark,      be, &pp.c3, &pp.c3_rim);
      break;
    case MascotKind::kPink: // c0=眼白 c1=虹膜 c2=嘴
      pack_color_pair(kColWhite,     be, &pp.c0, &pp.c0_rim);
      pack_color_pair(kColPinkIris,  be, &pp.c1, &pp.c1_rim);
      pack_color_pair(kColDark,      be, &pp.c2, &pp.c2_rim);
      break;
    case MascotKind::kGreen: // c0=眼白 c1=虹膜 c2=嘴
      pack_color_pair(kColWhite,     be, &pp.c0, &pp.c0_rim);
      pack_color_pair(kColGreenIris, be, &pp.c1, &pp.c1_rim);
      pack_color_pair(kColDark,      be, &pp.c2, &pp.c2_rim);
      break;
    case MascotKind::kYellow: // c0=眼白/嘴白 c1=虹膜 c2=嘴缝缺口
      pack_color_pair(kColWhite,      be, &pp.c0, &pp.c0_rim);
      pack_color_pair(kColYellowIris, be, &pp.c1, &pp.c1_rim);
      pack_color_pair(kColDark,       be, &pp.c2, &pp.c2_rim);
      break;
    default: // 红：c0=眼白 c1=虹膜 c2=嘴
      pack_color_pair(kColWhite,    be, &pp.c0, &pp.c0_rim);
      pack_color_pair(kColRedIris,  be, &pp.c1, &pp.c1_rim);
      pack_color_pair(kColDark,     be, &pp.c2, &pp.c2_rim);
      break;
  }

  /* ---- face 合成旋转矩阵：M = M_built_in x M_head_inv（单次旋转替代两步） ---- */
  const int32_t tilt = ep.head_tilt_q2;
  const int32_t hc = (tilt != 0) ? cos_q2_to_q10(tilt) : 1024;
  const int32_t hs = (tilt != 0) ? sin_q2_to_q10(tilt) : 0;
  // 各卜卜固有歪头矩阵（Q10；黄 +22°、红 +20°，其余单位阵）
  int32_t bi00 = 1024;
  int32_t bi01 = 0;
  int32_t bi10 = 0;
  int32_t bi11 = 1024;
  if (kind == MascotKind::kYellow) {
    bi00 = 949; bi01 = -384; bi10 = 384; bi11 = 949; // cos(22°)=949, sin(22°)=384
  } else if (kind == MascotKind::kRed) {
    bi00 = 962; bi01 = -350; bi10 = 350; bi11 = 962; // cos(20°)=962, sin(20°)=350
  }
  // 两个 Q10 矩阵相乘产生 Q20，需右移 10 位归一回 Q10（1024 = 1.0）
  pp.m00 = (bi00 * hc - bi01 * hs) >> 10;
  pp.m01 = (bi00 * hs + bi01 * hc) >> 10;
  pp.m10 = (bi10 * hc - bi11 * hs) >> 10;
  pp.m11 = (bi10 * hs + bi11 * hc) >> 10;
  // head 平移并入常量偏移：fx = (ux*m00 + uy*m01 + fo_x) >> 10
  pp.fo_x = -(ep.head_dx * pp.m00 + ep.head_dy * pp.m01);
  pp.fo_y = -(ep.head_dx * pp.m10 + ep.head_dy * pp.m11);

  /* ---- mouth 合成矩阵（绕嘴部中心 (0,106) 支点） ---- */
  const int32_t mt = ep.mouth_tilt_q2;
  if (mt != 0) {
    const int32_t c2_ = cos_q2_to_q10(mt);
    const int32_t s2_ = sin_q2_to_q10(mt);
    pp.mc00 = c2_;
    pp.mc01 = s2_;
    pp.mc10 = -s2_;
    pp.mc11 = c2_;
    pp.mo_x = -(ep.mouth_dx * c2_) - ((ep.mouth_dy + 106) * s2_);
    pp.mo_y = (106 << 10) + (ep.mouth_dx * s2_) - ((ep.mouth_dy + 106) * c2_);
  } else {
    pp.mc00 = 1024;
    pp.mc01 = 0;
    pp.mc10 = 0;
    pp.mc11 = 1024;
    pp.mo_x = ep.mouth_dx * -1024;
    pp.mo_y = ep.mouth_dy * -1024;
  }

  /* ---- 扫描行 x 步进系数（nx 每像素 +2/+3） ---- */
  pp.d00[0] = 2 * pp.m00;
  pp.d00[1] = 3 * pp.m00;
  pp.d10[0] = 2 * pp.m10;
  pp.d10[1] = 3 * pp.m10;
  pp.dc00[0] = 2 * pp.mc00;
  pp.dc00[1] = 3 * pp.mc00;
  pp.dc10[0] = 2 * pp.mc10;
  pp.dc10[1] = 3 * pp.mc10;

  /* ---- 眼睛压扁倒数与偏移参数 ---- */
  pp.eye_scale_y = ep.eye_scale_y;
  pp.eye_inv_q18 = (ep.eye_scale_y == 256) ? 0 : ((256 << 18) / ep.eye_scale_y);
  pp.eye_dx = ep.eye_dx;
  pp.eye_dy = ep.eye_dy;
  pp.pupil_dx = ep.pupil_dx;
  pp.pupil_dy = ep.pupil_dy;
  pp.pupil_scale = ep.pupil_scale;

  /* ---- 两层包围盒投影到屏幕像素 ---- */
  // 绿卜卜眼区随急闪 eye_dx/eye_dy 外扩（nominal 单位）
  int32_t eye_box[4] = {kFeatEyeBox[k][0], kFeatEyeBox[k][1],
                        kFeatEyeBox[k][2], kFeatEyeBox[k][3]};
  if (kind == MascotKind::kGreen) {
    if (pp.eye_dx < 0) eye_box[0] += pp.eye_dx - 2; else eye_box[2] += pp.eye_dx + 2;
    if (pp.eye_dy < 0) eye_box[1] += pp.eye_dy - 2; else eye_box[3] += pp.eye_dy + 2;
  }
  project_box(eye_box, pp.m00, pp.m01, pp.m10, pp.m11, pp.fo_x, pp.fo_y,
              &pp.eye_x0, &pp.eye_x1, &pp.eye_y0, &pp.eye_y1);
  if (kMouthUsesMouthMat[k]) {
    project_box(kFeatMouthBox[k], pp.mc00, pp.mc01, pp.mc10, pp.mc11, pp.mo_x, pp.mo_y,
                &pp.mouth_x0, &pp.mouth_x1, &pp.mouth_y0, &pp.mouth_y1);
  } else {
    project_box(kFeatMouthBox[k], pp.m00, pp.m01, pp.m10, pp.m11, pp.fo_x, pp.fo_y,
                &pp.mouth_x0, &pp.mouth_x1, &pp.mouth_y0, &pp.mouth_y1);
  }

  /* ---- 归一化模型坐标的五官粗包围盒（舞台圆球快速拒判用） ----
   * 眼盒走 face 矩阵逆投影，嘴盒按各卜卜实际使用的矩阵逆投影，最后取并集。 */
  {
    int16_t ux0 = 256;
    int16_t ux1 = -256;
    int16_t uy0 = 256;
    int16_t uy1 = -256;
    int16_t tx0 = 0;
    int16_t tx1 = 0;
    int16_t ty0 = 0;
    int16_t ty1 = 0;
    project_box_model(eye_box, pp.m00, pp.m01, pp.m10, pp.m11, pp.fo_x, pp.fo_y,
                      &tx0, &tx1, &ty0, &ty1);
    ux0 = static_cast<int16_t>(min_i32(ux0, tx0));
    ux1 = static_cast<int16_t>(max_i32(ux1, tx1));
    uy0 = static_cast<int16_t>(min_i32(uy0, ty0));
    uy1 = static_cast<int16_t>(max_i32(uy1, ty1));
    if (kMouthUsesMouthMat[k]) {
      project_box_model(kFeatMouthBox[k], pp.mc00, pp.mc01, pp.mc10, pp.mc11,
                        pp.mo_x, pp.mo_y, &tx0, &tx1, &ty0, &ty1);
    } else {
      project_box_model(kFeatMouthBox[k], pp.m00, pp.m01, pp.m10, pp.m11,
                        pp.fo_x, pp.fo_y, &tx0, &tx1, &ty0, &ty1);
    }
    ux0 = static_cast<int16_t>(min_i32(ux0, tx0));
    ux1 = static_cast<int16_t>(max_i32(ux1, tx1));
    uy0 = static_cast<int16_t>(min_i32(uy0, ty0));
    uy1 = static_cast<int16_t>(max_i32(uy1, ty1));
    pp.mux0 = ux0;
    pp.mux1 = ux1;
    pp.muy0 = uy0;
    pp.muy1 = uy1;
  }
  return pp;
}

/**
 * 扫描行内一个连续 x 区间的【眼睛层】求值 + 写像素（全屏表情循环专用）。
 * 行内坐标用增量步进：nx = 2*(px-120) 再按 kNx.step 每像素 +2/+3，因此
 * nx*m00 可以用累加器精确推进（无浮点无漂移），彻底消除每像素旋转乘法。
 * 行首做 2 次乘法建立累加器，之后每像素仅 2 次加法 + 2 次移位 + 查色。
 * 只判定眼睛/眼镜，不再顺带求值嘴巴（原实现同一行重复着色 2 次的热点）。
 */
inline void fill_eye_run(uint16_t* out, const PreparedExpr& pp, MascotKind kind,
                         int32_t ny, int32_t px_start, int32_t px_end) {
  const int32_t nx0 = kNx.nx[px_start];
  int32_t a00 = static_cast<int32_t>(nx0) * pp.m00; // nx * m00 累加器
  int32_t a10 = static_cast<int32_t>(nx0) * pp.m10; // nx * m10 累加器
  const int32_t c01 = ny * pp.m01;                  // ny * m01 行常量
  const int32_t c11 = ny * pp.m11;                  // ny * m11 行常量
  for (int32_t px = px_start; px <= px_end; ++px) {
    const uint8_t st = kNx.step[px];
    const int32_t fx = (a00 + c01 + pp.fo_x) >> 10;
    const int32_t fy = (a10 + c11 + pp.fo_y) >> 10;
    const uint16_t col = eval_eye_packed(kind, pp, false, fx, fy);
    if (col != 0u) out[px - px_start] = col;
    a00 += pp.d00[st];
    a10 += pp.d10[st];
  }
}

/**
 * 扫描行内一个连续 x 区间的【嘴巴层】求值 + 写像素（全屏表情循环专用）。
 * 模板参数 kUseMouthMat：粉/蓝的嘴走独立 mouth 矩阵（需要额外累加器），
 * 绿/黄/红的嘴直接用 face 坐标（省两组累加器）。
 * 注意：调用方保证先跑嘴巴层、再跑眼睛层覆盖，与原「眼睛优先」遮挡语义一致。
 */
template <bool kUseMouthMat>
inline void fill_mouth_run(uint16_t* out, const PreparedExpr& pp, MascotKind kind,
                           int32_t ny, int32_t px_start, int32_t px_end) {
  const int32_t nx0 = kNx.nx[px_start];
  int32_t a00 = static_cast<int32_t>(nx0) * pp.m00; // face 坐标累加器（绿/黄/红嘴用）
  int32_t a10 = static_cast<int32_t>(nx0) * pp.m10;
  const int32_t c01 = ny * pp.m01;
  const int32_t c11 = ny * pp.m11;
  int32_t b00 = 0;
  int32_t b10 = 0;
  if (kUseMouthMat) {
    b00 = static_cast<int32_t>(nx0) * pp.mc00; // mouth 矩阵坐标累加器
    b10 = static_cast<int32_t>(nx0) * pp.mc10;
  }
  const int32_t c21 = ny * pp.mc01;
  const int32_t c31 = ny * pp.mc11;
  for (int32_t px = px_start; px <= px_end; ++px) {
    const uint8_t st = kNx.step[px];
    const int32_t fx = (a00 + c01 + pp.fo_x) >> 10;
    const int32_t fy = (a10 + c11 + pp.fo_y) >> 10;
    int32_t mx = fx;
    int32_t my = fy;
    if (kUseMouthMat) {
      mx = (b00 + c21 + pp.mo_x) >> 10;
      my = (b10 + c31 + pp.mo_y) >> 10;
    }
    const uint16_t col = eval_mouth_packed(kind, pp, false, fx, fy, mx, my);
    if (col != 0u) out[px - px_start] = col;
    a00 += pp.d00[st];
    a10 += pp.d10[st];
    if (kUseMouthMat) {
      b00 += pp.dc00[st];
      b10 += pp.dc10[st];
    }
  }
}

} // namespace

/* ========================================================================== */
/* 微表情求值（导出：固件与宿主机预览共用同一套纯整数曲线）                   */
/* ========================================================================== */

uint32_t face_duration_frames(MascotKind kind) {
  switch (kind) {
    case MascotKind::kPink:   return 111u; ///< 3.71s 调皮波浪嘴
    case MascotKind::kRed:    return 126u; ///< 4.21s 酷拽斜视
    case MascotKind::kGreen:  return 116u; ///< 3.88s 呆萌急闪
    case MascotKind::kYellow: return  98u; ///< 3.28s 慵懒半眯
    case MascotKind::kBlue:   return  88u; ///< 2.94s 乖巧弹跳
    default:                  return  88u;
  }
}

ExprParams eval_expression(MascotKind kind, uint32_t frame) {
  ExprParams ep{};
  const int32_t t = static_cast<int32_t>(frame % face_duration_frames(kind));

  switch (kind) {
  case MascotKind::kBlue: {
    /* 1) 乖巧弹跳（88f）：眼镜与双眼先上弹（带过冲）-> 回落 -> 触底回弹；
     *    V 字嘴滞后 6 帧跟随同一曲线；停留期瞳孔小幅左右扫视提神。 */
    static const int32_t kT[] = {0,  3,   9,  13, 24, 32, 38, 43, 87};
    static const int32_t kV[] = {0, -12, -36, -30,  0, 12, -8,  0,  0};
    // 嘴部用末关键帧提前 6 帧（81 = 87-6）的同形曲线，保证滞后 6 帧取样时末帧仍精确归零
    static const int32_t kTm[] = {0,  3,   9,  13, 24, 32, 38, 43, 81};
    const int32_t head_dy = kf_curve(t, kT, kV, 9, true);
    ep.head_dy = static_cast<int16_t>(head_dy);
    // V 嘴独立滞后：同一形状曲线延迟 6 帧取样（t-6 钳 0，首尾仍无缝）
    ep.mouth_dy = static_cast<int16_t>(kf_curve((t > 6) ? (t - 6) : 0, kTm, kV, 9, true));
    // 弹跳期瞳孔随头部微抬（head_dy 为负 = 上移）；停留期（20..30 渐入，75..85 渐出）
    // 瞳孔左右轻扫，渐出保证 clip 末帧参数归零、循环无缝
    const int32_t rin  = kf_smooth(t, 20, 30, 0, 256);
    const int32_t rout = kf_smooth(t, 75, 85, 256, 0);
    const int32_t ramp = (rin * rout) >> 8;
    const int32_t ph   = static_cast<int32_t>((static_cast<uint32_t>(t) * 2u) & 63u);
    ep.pupil_dx = static_cast<int16_t>((sin64_q8(ph) * 20 * ramp) >> 16);
    ep.pupil_dy = static_cast<int16_t>((head_dy / 3) + ((sin64_q8(ph + 16) * 8 * ramp) >> 16));
    break;
  }

  case MascotKind::kPink: {
    /* 2) 调皮（111f）：整体微沉 -> 歪头右偏 + 波浪嘴斜扬 -> 瞳孔放大上移 -> 回正。 */
    static const int32_t kSinkT[] = {0, 12, 54, 70, 110};
    static const int32_t kSinkV[] = {0, 10, 10,  0,   0};
    static const int32_t kTiltT[] = {0, 12, 34, 60, 86, 110};
    static const int32_t kTiltV[] = {0,  0, 64, 64,  0,   0}; // +16° 顺时针歪头
    static const int32_t kPupYT[] = {0, 30, 48, 60, 110};
    static const int32_t kPupYV[] = {0,  0, -12, -12, 0};
    static const int32_t kPupST[] = {0, 30, 48, 62, 110};
    static const int32_t kPupSV[] = {256, 256, 312, 312, 256};
    static const int32_t kPupXT[] = {0, 26, 44, 58, 110};
    static const int32_t kPupXV[] = {0,  0,  8,  8,   0};
    static const int32_t kMouTT[] = {0, 14, 36, 60, 82, 110};
    static const int32_t kMouTV[] = {0,  0, -40, -40, 0, 0}; // 波浪嘴 -10° 俏皮斜扬（不碰右眼）
    static const int32_t kMouYT[] = {0, 14, 36, 60, 82, 110};
    static const int32_t kMouYV[] = {0,  0,   8,   8, 0, 0};
    ep.head_dy      = static_cast<int16_t>(kf_curve(t, kSinkT, kSinkV, 5, true));
    ep.head_dx      = static_cast<int16_t>(kf_curve(t, kTiltT, kTiltV, 6, true) / 6);
    ep.head_tilt_q2 = static_cast<int16_t>(kf_curve(t, kTiltT, kTiltV, 6, true));
    ep.pupil_dy     = static_cast<int16_t>(kf_curve(t, kPupYT, kPupYV, 5, true));
    ep.pupil_scale  = static_cast<int16_t>(kf_curve(t, kPupST, kPupSV, 5, true));
    ep.pupil_dx     = static_cast<int16_t>(kf_curve(t, kPupXT, kPupXV, 5, true));
    ep.mouth_tilt_q2 = static_cast<int16_t>(kf_curve(t, kMouTT, kMouTV, 6, true));
    ep.mouth_dy      = static_cast<int16_t>(kf_curve(t, kMouYT, kMouYV, 6, true));
    break;
  }

  case MascotKind::kGreen: {
    /* 3) 呆萌（116f）：静止凝视 -> 快速竖向压扁眨眼 -> 停顿 -> 向右上角急闪
     *    -> 带微过弹回原位。 */
    static const int32_t kBlinkT[] = {0, 26, 29, 32, 38, 115};
    static const int32_t kBlinkV[] = {256, 256, 24, 24, 256, 256};
    static const int32_t kDartXT[] = {0, 58, 63, 78, 86, 92, 115};
    static const int32_t kDartXV[] = {0,  0, 48, 48, -6,  0,  0}; // 过冲回弹
    static const int32_t kDartYT[] = {0, 58, 63, 78, 86, 92, 115};
    static const int32_t kDartYV[] = {0,  0, -30, -30, 4, 0, 0};
    static const int32_t kPupXT[]  = {0, 58, 63, 78, 92, 115};
    static const int32_t kPupXV[]  = {0,  0, 12, 12,  0,  0};
    ep.eye_scale_y = static_cast<int16_t>(kf_curve(t, kBlinkT, kBlinkV, 6, false));
    ep.eye_dx      = static_cast<int16_t>(kf_curve(t, kDartXT, kDartXV, 7, true));
    ep.eye_dy      = static_cast<int16_t>(kf_curve(t, kDartYT, kDartYV, 7, true));
    ep.pupil_dx    = static_cast<int16_t>(kf_curve(t, kPupXT, kPupXV, 6, true));
    break;
  }

  case MascotKind::kYellow: {
    /* 4) 慵懒（98f）：先展示半眯坏笑 -> 轻盈下沉闭成细斜线 -> 短暂停留 (~0.47s) -> 复原展示。 */
    static const int32_t kSinkT[] = {0, 24, 34, 48, 60, 97};
    static const int32_t kSinkV[] = {0,  0, 12, 12,  0,  0};
    static const int32_t kTiltT[] = {0, 22, 34, 48, 62, 97};
    static const int32_t kTiltV[] = {0,  0, 16, 16,  0,  0}; // 闭眼期 +4° 加强斜线感
    static const int32_t kShutT[] = {0, 24, 34, 48, 60, 97};
    static const int32_t kShutV[] = {256, 256, 26, 26, 256, 256};
    ep.head_dy      = static_cast<int16_t>(kf_curve(t, kSinkT, kSinkV, 6, true));
    ep.head_tilt_q2 = static_cast<int16_t>(kf_curve(t, kTiltT, kTiltV, 6, true));
    ep.eye_scale_y  = static_cast<int16_t>(kf_curve(t, kShutT, kShutV, 6, true));
    break;
  }

  case MascotKind::kRed: {
    /* 5) 酷拽（126f）：顺时针大幅歪头右移 -> 极速斜线眨眼 -> 回正并左斜视 -> 归零。 */
    static const int32_t kTiltT[] = {0, 22, 30, 56, 125};
    static const int32_t kTiltV[] = {0, 110, 110, 0, 0}; // +27.5° 大幅顺时针
    static const int32_t kDxT[]   = {0, 22, 30, 56, 125};
    static const int32_t kDxV[]   = {0, 20, 20,  0,  0};
    static const int32_t kDyT[]   = {0, 22, 30, 56, 125};
    static const int32_t kDyV[]   = {0,  8,  8,  0,  0};
    static const int32_t kShutT[] = {0, 22, 26, 30, 36, 125};
    static const int32_t kShutV[] = {256, 256, 18, 18, 256, 256};
    static const int32_t kGlareT[] = {0, 60, 66, 86, 102, 125};
    static const int32_t kGlareV[] = {0,  0, -30, -30, 0,   0}; // 酷拽左斜视
    static const int32_t kPupXT[]  = {0, 60, 66, 86, 102, 125};
    static const int32_t kPupXV[]  = {0,  0, -10, -10, 0,   0};
    ep.head_tilt_q2 = static_cast<int16_t>(kf_curve(t, kTiltT, kTiltV, 5, true));
    ep.head_dx      = static_cast<int16_t>(kf_curve(t, kDxT, kDxV, 5, true));
    ep.head_dy      = static_cast<int16_t>(kf_curve(t, kDyT, kDyV, 5, true));
    ep.eye_scale_y  = static_cast<int16_t>(kf_curve(t, kShutT, kShutV, 6, false));
    ep.eye_dx       = static_cast<int16_t>(kf_curve(t, kGlareT, kGlareV, 6, true));
    ep.pupil_dx     = static_cast<int16_t>(kf_curve(t, kPupXT, kPupXV, 6, true));
    break;
  }

  default:
    break;
  }
  return ep;
}

/* ========================================================================== */
/* 生命周期与列表管理                                                         */
/* ========================================================================== */

void BubuScene::init(const ascii_ocean::BoardGeometry& geom,
                     uint32_t rng_seed, bool big_endian_rgb565) {
  geom_ = geom;
  be_ = big_endian_rgb565;
  rng_.seed(rng_seed);
  dirty_.configure(geom_);

  // 舞台背景闪烁星光
  for (size_t i = 0u; i < kStarMax; ++i) {
    stars_[i].x = static_cast<int16_t>(rng_.next_range(8, geom_.disp_w_px - 9));
    stars_[i].y = static_cast<int16_t>(rng_.next_range(8, geom_.disp_h_px - 36));
    stars_[i].phase = static_cast<uint8_t>(rng_.next_bound(64u));
    stars_[i].col = static_cast<uint8_t>(rng_.next_bound(6u));
  }

  for (size_t i = 0u; i < kParticleMax; ++i) {
    sparks_[i] = Spark{};
  }

  // 底部 6 根荧光棒阵（居中对称分布，大角度挥舞时完整留在 240px 屏幕内）
  constexpr int16_t kStickX[kStickMax]   = {30, 60, 92, 148, 180, 210};
  constexpr int16_t kStickY[kStickMax]   = {238, 240, 241, 241, 240, 238};
  constexpr int16_t kStickLen[kStickMax] = {44, 38, 32, 32, 38, 44};
  constexpr int16_t kStickAng[kStickMax] = {-24, -14, -4, 4, 14, 24}; // 0.25° 单位
  constexpr uint8_t kStickCol[kStickMax] = {0u, 3u, 4u, 2u, 1u, 5u};
  for (size_t i = 0u; i < kStickMax; ++i) {
    sticks_[i].pivot_x   = kStickX[i];
    sticks_[i].pivot_y   = kStickY[i];
    sticks_[i].length    = kStickLen[i];
    sticks_[i].base_ang  = kStickAng[i];
    sticks_[i].cur_ang   = kStickAng[i];
    sticks_[i].prev_ang  = kStickAng[i];
    sticks_[i].col       = kStickCol[i];
    sticks_[i].intensity = 150u;
  }

  mode_ = ActionMode::kAuto;
  trigger_act_ = ActionMode::kBreathe;
  trigger_rem_ = 0u;
  trigger_tick_ = 0u;
  mode_tick_ = 0u;
  tick_ = 0u;
  face_seq_idx_ = 0u;
  face_frame_ = 0u;

  // 增量脏区快照复位：首帧走 mark_all 整屏重刷，prev 快照随后逐步建立
  prev_face_valid_ = false;
  prev_stage_valid_ = false;
  prev_face_kind_ = 0xFFu;
  prev_face_ep_ = ExprParams{};
  prev_face_ex0_ = 0;  prev_face_ex1_ = -1;
  prev_face_ey0_ = 0;  prev_face_ey1_ = -1;
  prev_face_mx0_ = 0;  prev_face_mx1_ = -1;
  prev_face_my0_ = 0;  prev_face_my1_ = -1;
  for (size_t i = 0u; i < kParticleMax; ++i) {
    prev_sparks_[i] = Spark{};
  }

  reset_default_roster();
  dirty_.mark_all();
}

void BubuScene::relayout() {
  const SlotLayout* tab = kLayout1;
  if (count_ == 2u)      tab = kLayout2;
  else if (count_ == 3u) tab = kLayout3;
  else if (count_ == 4u) tab = kLayout4;
  else if (count_ >= 5u) tab = kLayout5;

  for (size_t i = 0u; i < count_; ++i) {
    MascotSlot& m = mascots_[i];
    m.base_x    = tab[i].cx;
    m.foot_y    = tab[i].foot_y;
    m.radius    = tab[i].radius;
    m.cur_x     = m.base_x;
    m.cur_y     = static_cast<int16_t>(m.foot_y - m.radius);
    m.sx_q8     = 256;
    m.sy_q8     = 256;
    m.tilt_q2   = 0;
    m.jump_h    = 0;
    m.phase_off = static_cast<uint8_t>((i * 11u) & 63u);
    m.land_glow = 0u;
    m.expr_frame = static_cast<uint32_t>(i) * 37u; // 微表情错峰：每位起播时间错开
  }
}

/** 重建全屏表情循环的播放序列：全家福按视频节奏，自定义列表按用户顺序 */
void BubuScene::rebuild_face_order() {
  static const uint8_t kShowcase[kMaxMascots] = {4u, 0u, 2u, 3u, 1u}; // 蓝->粉->绿->黄->红
  bool full_family = (count_ == kMaxMascots);
  if (full_family) {
    bool seen[kMaxMascots] = {false, false, false, false, false};
    for (size_t i = 0u; i < count_; ++i) {
      const uint8_t k = static_cast<uint8_t>(mascots_[i].kind) % 5u;
      if (seen[k]) {
        full_family = false; // 有重复同款，按自定义列表顺序播
        break;
      }
      seen[k] = true;
    }
  }
  if (full_family) {
    for (size_t i = 0u; i < kMaxMascots; ++i) {
      face_order_[i] = kShowcase[i];
    }
    face_len_ = static_cast<uint8_t>(kMaxMascots);
  } else {
    for (size_t i = 0u; i < count_; ++i) {
      face_order_[i] = static_cast<uint8_t>(mascots_[i].kind) % 5u;
    }
    face_len_ = static_cast<uint8_t>(count_);
  }
  if (face_seq_idx_ >= face_len_) face_seq_idx_ = 0u;
}

/** 当前全屏表情循环正在播放的卜卜种类 */
MascotKind BubuScene::current_face_kind() const {
  if (face_len_ == 0u) return MascotKind::kPink;
  const uint8_t idx = (face_seq_idx_ < face_len_) ? face_seq_idx_ : 0u;
  return static_cast<MascotKind>(face_order_[idx] % 5u);
}

/**
 * 重建全屏背景渐变缓存（仅在 current_face_kind() 切换或 init() 时调用）。
 * 渐变 T = clamp(base_t(py) - term_x(px))：横纵两个「1-距离」项分别只随 px/py
 * 变化，因此各自预烘焙成 240 项直查表；最终 257 项 RGB565 打包 LUT 一次除法。
 * 纯色黄（flat）只存单个打包色。
 */
void BubuScene::rebuild_bg_cache(MascotKind kind) {
  const uint8_t k = static_cast<uint8_t>(kind) % 5u;
  bg_flat_ = kFaceBg[k].flat;
  bg_cached_kind_ = k;
  if (kFaceBg[k].flat) {
    const Rgb8& c = kFaceBg[k].center;
    bg_flat_color_ = pack_rgb565(c.r, c.g, c.b, be_);
    return;
  }
  const int32_t cx = kFaceBg[k].cx;
  const int32_t cy = kFaceBg[k].cy;
  /* 找画布 4 角中离渐变中心最远的角，其 T=0，据此确定归一化分母 d2_max
   * （角坐标 0/239，与旧版逐帧公式位级一致） */
  int32_t d2_max = 0;
  for (int32_t i = 0; i < 4; ++i) {
    const int32_t dx = (i & 1) ? (239 - cx) : cx;
    const int32_t dy = (i & 2) ? (239 - cy) : cy;
    const int32_t d2 = dx * dx + dy * dy;
    if (d2 > d2_max) d2_max = d2;
  }
  /* 横纵两个平方项分别只随 px/py 变化：term_x[px] = (px-cx)^2*256/d2_max（截断，
   * 与旧版逐帧 term[d] 公式位级一致），超界保护到 256 */
  for (int32_t p = 0; p < 240; ++p) {
    const int32_t qx = (p - cx) * (p - cx);
    const int32_t qy = (p - cy) * (p - cy);
    const int32_t tx = (qx * 256) / d2_max;
    const int32_t ty = (qy * 256) / d2_max;
    bg_term_x_[p] = static_cast<uint16_t>((tx > 256) ? 256 : tx);
    bg_term_y_[p] = static_cast<uint16_t>((ty > 256) ? 256 : ty);
  }
  /* 渐变 LUT：t∈0..256 → edge + t/256*(center-edge)（t=256 即中心最亮色） */
  const Rgb8& cc = kFaceBg[k].center;
  const Rgb8& ce = kFaceBg[k].edge;
  const int32_t dr = cc.r - ce.r;
  const int32_t dg = cc.g - ce.g;
  const int32_t db = cc.b - ce.b;
  for (int32_t t = 0; t <= 256; ++t) {
    const int32_t r = ce.r + ((dr * t) >> 8);
    const int32_t g = ce.g + ((dg * t) >> 8);
    const int32_t b = ce.b + ((db * t) >> 8);
    bg_grad_lut_[t] = pack_rgb565(clamp_i32(r, 0, 255), clamp_i32(g, 0, 255),
                                  clamp_i32(b, 0, 255), be_);
  }
}

/**
 * 每帧渲染前的预计算入口：
 *   1. 全屏 kind 变化 → 重建背景缓存（每帧零重建）；
 *   2. 当前帧 ExprParams → PreparedExpr（当前卜卜 + 舞台各卜卜各一份）。
 * 同一 tick 内多条带共享结果，只算一次。
 */
void BubuScene::ensure_prepared() {
  /* --- 背景缓存：kind 未变则跳过 --- */
  const MascotKind fk = current_face_kind();
  if (bg_cached_kind_ != (static_cast<uint8_t>(fk) % 5u)) {
    rebuild_bg_cache(fk);
  }
  /* --- PreparedExpr：同 tick 只算一次 --- */
  if (prep_valid_ && prep_stamp_ == tick_) {
    return;
  }
  const ExprParams ep = eval_expression(fk, face_frame_);
  prep_face_ = build_prepared(fk, ep, be_);
  for (uint8_t i = 0; i < count_; ++i) {
    const ExprParams se = eval_expression(mascots_[i].kind, mascots_[i].expr_frame);
    prep_slot_[i] = build_prepared(mascots_[i].kind, se, be_);
  }
  prep_stamp_ = tick_;
  prep_valid_ = true;
}

void BubuScene::reset_default_roster() {
  static constexpr uint8_t kDefault[kMaxMascots] = {0u, 1u, 2u, 3u, 4u};
  (void)set_roster(kDefault, kMaxMascots);
}

bool BubuScene::set_roster(const uint8_t* kinds, size_t count) {
  if (kinds == nullptr || count == 0u || count > kMaxMascots) {
    return false;
  }
  for (size_t i = 0u; i < count; ++i) {
    if (kinds[i] >= static_cast<uint8_t>(MascotKind::kCount)) {
      return false;
    }
  }
  count_ = count;
  for (size_t i = 0u; i < count_; ++i) {
    mascots_[i] = MascotSlot{};
    mascots_[i].kind = static_cast<MascotKind>(kinds[i]);
  }
  relayout();
  rebuild_face_order();
  dirty_.mark_all();
  invalidate_prepared();
  return true;
}

bool BubuScene::add_mascot(MascotKind kind) {
  if (count_ >= kMaxMascots) return false;
  if (static_cast<uint8_t>(kind) >= static_cast<uint8_t>(MascotKind::kCount)) return false;

  mascots_[count_] = MascotSlot{};
  mascots_[count_].kind = kind;
  ++count_;
  relayout();
  rebuild_face_order();
  // 新加入的吉祥物冒一簇欢迎星光
  const MascotSlot& added = mascots_[count_ - 1u];
  spawn_burst_sparks(added.base_x, added.foot_y - added.radius,
                     static_cast<uint8_t>(kind), 8u, false);
  dirty_.mark_all();
  invalidate_prepared();
  return true;
}

bool BubuScene::remove_mascot(size_t idx) {
  if (count_ <= 1u || idx >= count_) return false;
  for (size_t i = idx; i + 1u < count_; ++i) {
    mascots_[i] = mascots_[i + 1u];
  }
  --count_;
  relayout();
  rebuild_face_order();
  dirty_.mark_all();
  invalidate_prepared();
  return true;
}

size_t BubuScene::copy_roster(uint8_t* out_kinds, size_t max_count) const {
  if (out_kinds == nullptr || max_count == 0u) return 0u;
  const size_t n = (count_ < max_count) ? count_ : max_count;
  for (size_t i = 0u; i < n; ++i) {
    out_kinds[i] = static_cast<uint8_t>(mascots_[i].kind);
  }
  return n;
}

void BubuScene::set_mode(ActionMode mode) {
  if (static_cast<uint8_t>(mode) >= static_cast<uint8_t>(ActionMode::kCount)) {
    return;
  }
  mode_ = mode;
  trigger_rem_ = 0u;
  mode_tick_ = 0u;
  if (mode == ActionMode::kFaceLoop) {
    face_seq_idx_ = 0u;
    face_frame_ = 0u;
  }
  dirty_.mark_all();
  invalidate_prepared();
}

void BubuScene::trigger_action(ActionMode action) {
  if (action == ActionMode::kAuto ||
      static_cast<uint8_t>(action) >= static_cast<uint8_t>(ActionMode::kCount)) {
    action = ActionMode::kBounce;
  }
  trigger_act_ = action;
  trigger_tick_ = 0u;
  // 荧光棒打 call 持续 ~4.5 秒 (135 帧)，一起蹦跳持续 ~3.5 秒 (105 帧)
  trigger_rem_ = (action == ActionMode::kSway) ? 135u : ((action == ActionMode::kBounce) ? 105u : 90u);

  // 立刻撒一波欢呼星点/音符粒子，给出零延迟的交互反馈
  for (size_t i = 0u; i < count_; ++i) {
    const MascotSlot& m = mascots_[i];
    spawn_burst_sparks(m.cur_x, m.cur_y - m.radius / 2,
                       static_cast<uint8_t>(m.kind), 4u, action == ActionMode::kSway);
  }
  dirty_.mark_all();
  invalidate_prepared();
}

ActionMode BubuScene::resolve_active_action() const {
  if (trigger_rem_ > 0u) {
    return trigger_act_;
  }
  if (mode_ != ActionMode::kAuto) {
    return mode_;
  }
  // 自动轮播周期（总 13.5 秒 = 405 帧）：呼吸 4.5s -> 摇晃 5.0s -> 蹦跳 4.0s
  const uint32_t cyc = mode_tick_ % 405u;
  if (cyc < 135u) return ActionMode::kBreathe;
  if (cyc < 285u) return ActionMode::kSway;
  return ActionMode::kBounce;
}

/* ========================================================================== */
/* 动画物理更新（30 FPS 顺滑纯整数插值）                                      */
/* ========================================================================== */

void BubuScene::spawn_burst_sparks(int32_t cx, int32_t cy, uint8_t col,
                                   uint8_t count, bool musical) {
  uint8_t spawned = 0u;
  for (size_t i = 0u; i < kParticleMax && spawned < count; ++i) {
    if (sparks_[i].life > 0u) continue;
    Spark& sp = sparks_[i];
    sp.x_q4 = static_cast<int16_t>((cx + rng_.next_range(-10, 10)) << 4);
    sp.y_q4 = static_cast<int16_t>((cy + rng_.next_range(-6, 6)) << 4);
    sp.vx_q4 = static_cast<int16_t>(rng_.next_range(-20, 20));
    sp.vy_q4 = static_cast<int16_t>(rng_.next_range(-34, -14));
    sp.max_life = static_cast<uint8_t>(18u + rng_.next_bound(14u));
    sp.life = sp.max_life;
    sp.col = static_cast<uint8_t>(col % 6u);
    sp.kind = musical ? 2u : static_cast<uint8_t>(rng_.next_bound(2u));
    ++spawned;
  }
}

void BubuScene::update_mascot_anim(MascotSlot& m, ActionMode act, uint32_t act_t, bool boost) {
  int32_t dx = 0;
  int32_t jump_h = 0;
  int32_t sx = 256;
  int32_t sy = 256;
  int32_t tilt = 0;

  if (m.land_glow > 14u) {
    m.land_glow = static_cast<uint8_t>(m.land_glow - 14u);
  } else {
    m.land_glow = 0u;
  }

  if (act == ActionMode::kBreathe) {
    // 站立呼吸：丝滑 2 秒一周期，身体纵向微压 1.5~2.5px，横向微胀保持体积感
    const int32_t ph = static_cast<int32_t>((act_t + m.phase_off) & 63u);
    const int32_t s = sin64_q8(ph); // -256..+256
    // 压扁幅度约 ±5%（R=30 时约 1.5px，R=54 时约 2.5px）
    const int32_t delta = (s * 12) >> 8;
    sy = 250 + delta;
    sx = 262 - (delta * 3) / 4;
    // 极柔和的呼吸微晃 ±1.5°
    tilt = (sin64_q8((ph >> 1) + m.phase_off) * 6) >> 8;
  } else if (act == ActionMode::kSway) {
    // 左右摇晃：左倾 -> 回正 -> 右倾 -> 回正，配合背景荧光棒同频晃动
    const int32_t speed = boost ? 3 : 2;
    const int32_t ph = static_cast<int32_t>((act_t * static_cast<uint32_t>(speed)) & 63u);
    const int32_t s = sin64_q8(ph); // -256..+256
    const int32_t max_tilt_q2 = boost ? 74 : 56; // ±18.5° / ±14°
    tilt = (s * max_tilt_q2) >> 8;
    dx = (s * (boost ? 7 : 5)) >> 8;
    // 每经过回正中点时微微下压弹一下（2 倍频），显得踩在节拍上
    const int32_t beat = sin64_q8((ph * 2 + 16) & 63); // 端点 +256，中点 -256
    const int32_t bounce_sq = (beat * (boost ? 14 : 9)) >> 8;
    sy = 254 + bounce_sq;
    sx = 258 - (bounce_sq * 3) / 4;
    // 高能打 call 时在左右摆动顶点蹦一点小音符
    if (boost && ((act_t + m.phase_off) % 24u == 0u)) {
      spawn_burst_sparks(m.base_x + dx, m.foot_y - m.radius * 2,
                         static_cast<uint8_t>(m.kind), 1u, true);
    }
  } else {
    // 蹦蹦跳跳：下蹲蓄力 -> 起跳拉长 -> 抛物线滞空 -> 落地压缩 + 二次 bounce 小回弹
    constexpr uint32_t kPeriod = 46u;
    const uint32_t t = (act_t + static_cast<uint32_t>(m.phase_off) * 2u) % kPeriod;
    const int32_t max_h = (m.radius >= 45) ? (boost ? 38 : 30) : (boost ? 28 : 22);

    if (t < 8u) {
      // 阶段 1：下蹲蓄力（0..7 帧，平滑压扁）
      const int32_t p = static_cast<int32_t>(t); // 0..7
      const int32_t k = (p * p * 256) / 49;      // 二次缓入 0..256
      sy = 256 - ((54 * k) >> 8);                // 256 -> 202
      sx = 256 + ((42 * k) >> 8);                // 256 -> 298
      jump_h = 0;
    } else if (t < 26u) {
      // 阶段 2 & 3：起跳拉长 -> 滞空抛物线 -> 下落（8..25 帧，共 18 帧）
      const int32_t p = static_cast<int32_t>(t - 8u); // 0..17
      // 精确抛物线：4 * p * (18 - p) / (18 * 18) ∈ [0..1]
      jump_h = (max_h * 4 * p * (18 - p)) / 324;
      if (p < 5) {
        // 起跳瞬间纵向拉长
        const int32_t stretch = ((5 - p) * 40) / 5;
        sy = 256 + stretch;
        sx = 256 - (stretch * 3) / 4;
      } else if (p < 13) {
        // 滞空顶点饱满圆润，略微俏皮歪头
        sy = 256;
        sx = 256;
        tilt = ((p - 9) * 8);
      } else {
        // 加速下落微拉长准备落地
        const int32_t fall = ((p - 12) * 24) / 5;
        sy = 256 + fall;
        sx = 256 - (fall * 2) / 3;
      }
    } else if (t < 35u) {
      // 阶段 4：落地压缩回弹（26..34 帧，模拟 lv_anim_path_bounce 触地缓冲）
      const int32_t p = static_cast<int32_t>(t - 26u); // 0..8
      if (p == 0) {
        m.land_glow = 255u;
        if (boost) {
          spawn_burst_sparks(m.base_x, m.foot_y - 4, static_cast<uint8_t>(m.kind), 2u, false);
        }
      }
      if (p <= 3) {
        // 瞬间压扁至谷底
        const int32_t squash = 58 - p * 4;
        sy = 256 - squash;
        sx = 256 + (squash * 4) / 5;
      } else {
        // 迅速回弹并微超调
        const int32_t rec = p - 3; // 1..5
        sy = 210 + rec * 12;       // 222 -> 270
        sx = 294 - rec * 10;       // 284 -> 244
      }
      jump_h = 0;
    } else {
      // 阶段 5：二次 bounce 小弹跳余震（35..45 帧，约 20% 高度轻盈回弹落稳）
      const int32_t p = static_cast<int32_t>(t - 35u); // 0..10
      const int32_t mini_h = max_h / 4;
      jump_h = (mini_h * 4 * p * (10 - p)) / 100;
      if (p >= 9) {
        sy = 244;
        sx = 266;
      } else {
        sy = 256;
        sx = 256;
      }
    }
  }

  m.sx_q8   = static_cast<int16_t>(clamp_i32(sx, 170, 340));
  m.sy_q8   = static_cast<int16_t>(clamp_i32(sy, 170, 340));
  m.tilt_q2 = static_cast<int16_t>(clamp_i32(tilt, -100, 100));
  m.jump_h  = static_cast<int16_t>(jump_h);
  m.cur_x   = static_cast<int16_t>(m.base_x + dx);
  // 脚底贴地计算中心 Y：半径随 sy_q8 缩放，再减去离地跳高 jump_h
  const int32_t eff_ry = (static_cast<int32_t>(m.radius) * m.sy_q8) >> 8;
  m.cur_y = static_cast<int16_t>(m.foot_y - eff_ry - jump_h);
}

void BubuScene::update_glow_sticks(ActionMode act, uint32_t act_t, bool boost) {
  int32_t swing_q2 = 0;
  uint8_t base_int = 115u;

  if (act == ActionMode::kSway) {
    // 与左右摇晃同频大角度挥舞荧光棒！
    const int32_t speed = boost ? 3 : 2;
    const int32_t ph = static_cast<int32_t>((act_t * static_cast<uint32_t>(speed)) & 63u);
    const int32_t amp = boost ? 132 : 96; // ±33° / ±24° 热烈挥舞
    swing_q2 = (sin64_q8(ph) * amp) >> 8;
    base_int = boost ? 255u : 225u;
  } else if (act == ActionMode::kBounce) {
    // 蹦跳时荧光棒欢快交叉微晃，亮度提升
    const int32_t ph = static_cast<int32_t>((act_t * 2u) & 63u);
    swing_q2 = (sin64_q8(ph) * (boost ? 60 : 40)) >> 8;
    base_int = boost ? 230u : 175u;
  } else {
    // 站立呼吸时荧光棒在背景柔和微摆，营造演唱会待机氛围
    const int32_t ph = static_cast<int32_t>(act_t & 63u);
    swing_q2 = (sin64_q8(ph) * 24) >> 8;
    base_int = 118u;
  }

  for (size_t i = 0u; i < kStickMax; ++i) {
    GlowStick& st = sticks_[i];
    st.prev_ang = st.cur_ang;
    // 左右摇晃时同向挥舞；蹦跳时左右对称外张内收更有动感
    const int32_t dir = (act == ActionMode::kBounce && i >= kStickMax / 2u) ? -1 : 1;
    st.cur_ang = static_cast<int16_t>(clamp_i32(st.base_ang + swing_q2 * dir, -240, 240));
    const int32_t pulse = sin64_q8(static_cast<int32_t>((tick_ * 2u + i * 11u) & 63u));
    st.intensity = static_cast<uint8_t>(clamp_i32(static_cast<int32_t>(base_int) + (pulse >> 3), 64, 255));
  }
}

void BubuScene::step_frame() {
  ++tick_;

  const bool boost = (trigger_rem_ > 0u);
  const ActionMode act = resolve_active_action();
  // 全屏表情循环时吉祥物本体不参与舞台演出（画面走 compose_face_loop_strip），
  // 但保留呼吸式推进，保证一键触发切入舞台时姿态衔接自然
  const ActionMode stage_act = (act == ActionMode::kFaceLoop) ? ActionMode::kBreathe : act;
  const uint32_t act_t = boost ? trigger_tick_ : mode_tick_;

  for (size_t i = 0u; i < count_; ++i) {
    MascotSlot& m = mascots_[i];
    update_mascot_anim(m, stage_act, act_t, boost);
    ++m.expr_frame; // 每位卜卜的微表情独立错峰推进（舞台模式生动演绎）
  }
  update_glow_sticks(stage_act, act_t, boost);

  // 更新欢呼星点 / 音符粒子
  for (size_t i = 0u; i < kParticleMax; ++i) {
    Spark& sp = sparks_[i];
    if (sp.life == 0u) continue;
    --sp.life;
    sp.x_q4 = static_cast<int16_t>(sp.x_q4 + sp.vx_q4);
    sp.y_q4 = static_cast<int16_t>(sp.y_q4 + sp.vy_q4);
    sp.vy_q4 = static_cast<int16_t>(sp.vy_q4 + 2); // 轻微重力
  }

  // 全屏表情循环推进（一键触发期间暂停，结束后无缝续播）
  if (mode_ == ActionMode::kFaceLoop && trigger_rem_ == 0u && face_len_ > 0u) {
    ++face_frame_;
    const uint32_t dur = face_duration_frames(current_face_kind());
    if (face_frame_ >= dur) {
      face_frame_ = 0u;
      face_seq_idx_ = static_cast<uint8_t>((face_seq_idx_ + 1u) % face_len_);
    }
  }

  if (trigger_rem_ > 0u) {
    --trigger_rem_;
    ++trigger_tick_;
  } else {
    ++mode_tick_;
  }

  /* ==========================================================================
   * 增量脏区标记（替代每帧 mark_all 全屏重传）：
   * 不变式：GRAM（屏幕）内容 = 上一帧实际提交的画面。本帧任一动态元素
   * 发生变化的像素必落在「上一帧包围盒 ∪ 本帧包围盒」内，因此只标记
   * 各元素新旧包围盒即可保证零残影；静止停留帧不标脏 → 0 条带 0 字节 SPI。
   * 模式切换 / 增删吉祥物 / 一键触发的入口已经 mark_all，跨模式绝无残影。
   * ========================================================================== */
  const bool face_mode = (mode_ == ActionMode::kFaceLoop && trigger_rem_ == 0u);
  if (face_mode) {
    prev_stage_valid_ = false;
    const MascotKind fk = current_face_kind();
    const ExprParams ep = eval_expression(fk, face_frame_);
    const bool same_kind =
        (prev_face_valid_ && prev_face_kind_ == static_cast<uint8_t>(fk));
    if (!same_kind) {
      // 刚进入全屏模式 / 表情切换（背景渐变换色）：整屏重刷一次
      dirty_.mark_all();
      const PreparedExpr pp = build_prepared(fk, ep, be_);
      prev_face_ep_ = ep;
      prev_face_ex0_ = pp.eye_x0;  prev_face_ex1_ = pp.eye_x1;
      prev_face_ey0_ = pp.eye_y0;  prev_face_ey1_ = pp.eye_y1;
      prev_face_mx0_ = pp.mouth_x0; prev_face_mx1_ = pp.mouth_x1;
      prev_face_my0_ = pp.mouth_y0; prev_face_my1_ = pp.mouth_y1;
    } else if (!expr_params_equal(ep, prev_face_ep_)) {
      // 表情在动：只标记上一帧与本帧的眼盒/嘴盒（各保守外扩 2px 确保 0 残影）
      const PreparedExpr pp = build_prepared(fk, ep, be_);
      dirty_.mark_rect_px(prev_face_ex0_ - 2, prev_face_ey0_ - 2,
                          prev_face_ex1_ + 2, prev_face_ey1_ + 2);
      dirty_.mark_rect_px(prev_face_mx0_ - 2, prev_face_my0_ - 2,
                          prev_face_mx1_ + 2, prev_face_my1_ + 2);
      dirty_.mark_rect_px(pp.eye_x0 - 2, pp.eye_y0 - 2, pp.eye_x1 + 2, pp.eye_y1 + 2);
      dirty_.mark_rect_px(pp.mouth_x0 - 2, pp.mouth_y0 - 2, pp.mouth_x1 + 2, pp.mouth_y1 + 2);
      prev_face_ep_ = ep;
      prev_face_ex0_ = pp.eye_x0;  prev_face_ex1_ = pp.eye_x1;
      prev_face_ey0_ = pp.eye_y0;  prev_face_ey1_ = pp.eye_y1;
      prev_face_mx0_ = pp.mouth_x0; prev_face_mx1_ = pp.mouth_x1;
      prev_face_my0_ = pp.mouth_y0; prev_face_my1_ = pp.mouth_y1;
    }
    // else：静止凝视/停留帧（ep 完全相等）→ 不标脏，render_frame 提交 0 条带
    prev_face_kind_ = static_cast<uint8_t>(fk);
    prev_face_valid_ = true;
    return;
  }

  /* ---- 舞台模式（非全屏表情 或 一键触发期） ---- */
  prev_face_valid_ = false;
  const bool full_refresh = !prev_stage_valid_;
  if (full_refresh) {
    // 切入舞台模式第一帧 / 上帧渲染失败恢复：整屏重刷
    dirty_.mark_all();
  }

  // 1) 每只吉祥物：圆球盒与底座光圈盒分开标记（蹦跳时圆球大位移、
  //    光圈贴地不动，分开标可缩小并集空隙；两盒各含 2px 保守余量）
  for (size_t i = 0u; i < count_; ++i) {
    MascotSlot& m = mascots_[i];
    const int32_t eff_rx = (static_cast<int32_t>(m.radius) * m.sx_q8) >> 8;
    const int32_t eff_ry = (static_cast<int32_t>(m.radius) * m.sy_q8) >> 8;
    // 底座光圈：起跳收缩、落地脉冲扩散（与 draw_shadows_strip 公式一致）
    const int32_t s_rx = max_i32(8, (m.radius * 7) / 10 - (m.jump_h / 2) +
                                     static_cast<int32_t>(m.land_glow) / 36);
    const int32_t gy = m.foot_y + 2;
    const int32_t cx0 = m.cur_x - eff_rx - 2;
    const int32_t cx1 = m.cur_x + eff_rx + 2;
    const int32_t cy0 = m.cur_y - eff_ry - 2;
    const int32_t cy1 = m.cur_y + eff_ry + 2;
    const int32_t sx0 = m.cur_x - s_rx - 2;
    const int32_t sx1 = m.cur_x + s_rx + 2;
    const int32_t sy0 = gy - 6;
    const int32_t sy1 = gy + 6;
    if (!full_refresh) {
      dirty_.mark_rect_px(m.bx0 - 2, m.by0 - 2, m.bx1 + 2, m.by1 + 2); // 上一帧圆球
      dirty_.mark_rect_px(m.gx0 - 2, m.gy0 - 2, m.gx1 + 2, m.gy1 + 2); // 上一帧光圈
      dirty_.mark_rect_px(cx0, cy0, cx1, cy1);                         // 本帧圆球
      dirty_.mark_rect_px(sx0, sy0, sx1, sy1);                         // 本帧光圈
    }
    m.bx0 = static_cast<int16_t>(cx0);
    m.bx1 = static_cast<int16_t>(cx1);
    m.by0 = static_cast<int16_t>(cy0);
    m.by1 = static_cast<int16_t>(cy1);
    m.gx0 = static_cast<int16_t>(sx0);
    m.gx1 = static_cast<int16_t>(sx1);
    m.gy0 = static_cast<int16_t>(sy0);
    m.gy1 = static_cast<int16_t>(sy1);
  }

  // 2) 底部荧光棒：扫掠包围盒（只涉及底部 ~3~4 条带，不拉大上半屏脏列）。
  //    必须同时覆盖主发光管端点（cur_ang）、挥舞拖尾光弧端点（mid_ang，
  //    draw_glow_sticks_strip 在 (prev+cur)/2 角度画拖尾，可达 prev/cur
  //    端点包围盒之外）与上一帧角度端点，否则快速挥舞时拖尾残影。
  for (size_t i = 0u; i < kStickMax; ++i) {
    GlowStick& st = sticks_[i];
    const int32_t mid_ang = (st.cur_ang + st.prev_ang) / 2; // 与拖尾绘制公式一致
    int32_t cx0 = st.pivot_x;
    int32_t cx1 = st.pivot_x;
    int32_t cy0 = st.pivot_y;
    int32_t cy1 = st.pivot_y;
    const int32_t angs[3] = {st.prev_ang, mid_ang, st.cur_ang};
    for (int32_t ai = 0; ai < 3; ++ai) {
      const int32_t sa = sin_q2_to_q10(angs[ai]);
      const int32_t ca = cos_q2_to_q10(angs[ai]);
      const int32_t tipx = st.pivot_x + (((st.length + 2) * sa) >> 10);
      const int32_t tipy = st.pivot_y - (((st.length + 2) * ca) >> 10);
      cx0 = min_i32(cx0, tipx);
      cx1 = max_i32(cx1, tipx);
      cy0 = min_i32(cy0, tipy);
      cy1 = max_i32(cy1, tipy);
    }
    cx0 -= 6; // 含 ±2px 光晕 + 拖尾余量
    cx1 += 6;
    cy0 -= 6;
    cy1 += 3;
    if (!full_refresh) {
      dirty_.mark_rect_px(st.bx0, st.by0, st.bx1, st.by1); // 上一帧盒
      dirty_.mark_rect_px(cx0, cy0, cx1, cy1);             // 本帧盒
    }
    st.bx0 = static_cast<int16_t>(cx0);
    st.bx1 = static_cast<int16_t>(cx1);
    st.by0 = static_cast<int16_t>(cy0);
    st.by1 = static_cast<int16_t>(cy1);
  }

  // 3) 活跃粒子：上一帧与本帧包围盒（±4px，覆盖十字星与音符外形）
  for (size_t i = 0u; i < kParticleMax; ++i) {
    const Spark& sp = sparks_[i];
    const Spark& pv = prev_sparks_[i];
    if (!full_refresh) {
      if (pv.life > 0u) {
        dirty_.mark_rect_px((pv.x_q4 >> 4) - 4, (pv.y_q4 >> 4) - 4,
                            (pv.x_q4 >> 4) + 4, (pv.y_q4 >> 4) + 4);
      }
      if (sp.life > 0u) {
        dirty_.mark_rect_px((sp.x_q4 >> 4) - 4, (sp.y_q4 >> 4) - 4,
                            (sp.x_q4 >> 4) + 4, (sp.y_q4 >> 4) + 4);
      }
    }
    prev_sparks_[i] = sp;
  }

  // 4) 背景星光：闪烁档位每 3 帧才跳变一次（draw_bg_stars_strip 同步用
  //    tick_/3 相位），只在跳变帧标记各星光 7x7 小矩形
  if (!full_refresh && (tick_ % 3u == 0u)) {
    for (size_t i = 0u; i < kStarMax; ++i) {
      const BgStar& st = stars_[i];
      dirty_.mark_rect_px(st.x - 3, st.y - 3, st.x + 3, st.y + 3);
    }
  }

  prev_stage_valid_ = true;
}

/* ========================================================================== */
/* 分层条带渲染（纯黑 #000000 棱镜全息背景）                                  */
/* ========================================================================== */

void BubuScene::draw_bg_stars_strip(const StripRect& sr, uint16_t* dst) const {
  const int32_t y_min = sr.y0_px;
  const int32_t y_max = sr.y0_px + sr.strip_h_px - 1;
  for (size_t i = 0u; i < kStarMax; ++i) {
    const BgStar& st = stars_[i];
    if (st.y + 1 < y_min || st.y - 1 > y_max) continue;
    // 闪烁档位每 3 帧才跳变一次（step_frame 同步只在 tick_%3==0 标脏），
    // 静止的 2 帧不触发顶部空条带刷新，视觉依然柔和闪烁且省大量 SPI 带宽
    const int32_t tw = sin64_q8(static_cast<int32_t>((tick_ / 3u) + st.phase));
    const int32_t br = 75 + ((tw + 256) * 115) / 512;
    const Rgb8& col = kNeonCols[st.col % 6u];
    plot_scaled_add(sr, dst, st.x, st.y, col, br, be_);
    if (tw > 140) {
      plot_scaled_add(sr, dst, st.x - 1, st.y, col, br / 2, be_);
      plot_scaled_add(sr, dst, st.x + 1, st.y, col, br / 2, be_);
      plot_scaled_add(sr, dst, st.x, st.y - 1, col, br / 2, be_);
      plot_scaled_add(sr, dst, st.x, st.y + 1, col, br / 2, be_);
    }
  }
}

void BubuScene::draw_glow_sticks_strip(const StripRect& sr, uint16_t* dst) const {
  const int32_t y_min = sr.y0_px;
  const int32_t y_max = sr.y0_px + sr.strip_h_px - 1;
  if (y_max < 175) return; // 荧光棒位于底部区域，上半屏直接跳过零开销

  const Rgb8 core_white{255, 255, 252};
  for (size_t i = 0u; i < kStickMax; ++i) {
    const GlowStick& st = sticks_[i];
    const Rgb8& neon = kNeonCols[st.col % 6u];

    // 先画一帧柔和挥舞拖尾光弧（仅在角度明显变化时）
    const int32_t dang = st.cur_ang - st.prev_ang;
    if (abs_i32(dang) >= 4) {
      const int32_t mid_ang = (st.cur_ang + st.prev_ang) / 2;
      const int32_t s_mid = sin_q2_to_q10(mid_ang);
      const int32_t c_mid = cos_q2_to_q10(mid_ang);
      const int32_t trail_br = (static_cast<int32_t>(st.intensity) * 2) / 5;
      for (int32_t d = 14; d <= st.length; d += 2) {
        const int32_t px = st.pivot_x + ((d * s_mid) >> 10);
        const int32_t py = st.pivot_y - ((d * c_mid) >> 10);
        if (py < y_min || py > y_max) continue;
        plot_scaled_add(sr, dst, px, py, neon, trail_br, be_);
      }
    }

    // 绘制荧光棒主发光管（亮白芯 + 3px 宽霓虹加色光晕）
    const int32_t sa = sin_q2_to_q10(st.cur_ang);
    const int32_t ca = cos_q2_to_q10(st.cur_ang);
    const int32_t br = static_cast<int32_t>(st.intensity);

    for (int32_t d = 8; d <= st.length; ++d) {
      const int32_t px = st.pivot_x + ((d * sa) >> 10);
      const int32_t py = st.pivot_y - ((d * ca) >> 10);
      if (py + 2 < y_min || py - 2 > y_max) continue;

      if (d < 13) {
        // 底部小握柄（暗灰）
        plot_scaled_add(sr, dst, px, py, Rgb8{70, 76, 92}, 180, be_);
        continue;
      }
      // 发光主体：外圈霓虹光晕 + 核心亮白
      plot_scaled_add(sr, dst, px - 2, py, neon, br / 3, be_);
      plot_scaled_add(sr, dst, px + 2, py, neon, br / 3, be_);
      plot_scaled_add(sr, dst, px - 1, py, neon, (br * 3) / 4, be_);
      plot_scaled_add(sr, dst, px + 1, py, neon, (br * 3) / 4, be_);
      plot_scaled_add(sr, dst, px, py - 1, neon, (br * 3) / 4, be_);
      plot_scaled_add(sr, dst, px, py + 1, neon, (br * 3) / 4, be_);
      plot_scaled_add(sr, dst, px, py, core_white, br, be_);
    }
  }
}

void BubuScene::draw_shadows_strip(const StripRect& sr, uint16_t* dst) const {
  const int32_t y_min = sr.y0_px;
  const int32_t y_max = sr.y0_px + sr.strip_h_px - 1;

  for (size_t i = 0u; i < count_; ++i) {
    const MascotSlot& m = mascots_[i];
    const int32_t gy = m.foot_y + 2;
    if (gy + 5 < y_min || gy - 5 > y_max) continue;

    // 脚下全息舞台光圈：起跳越高光圈越小越淡，落地瞬间脉冲提亮扩散
    const int32_t pulse_ext = static_cast<int32_t>(m.land_glow) / 36;
    const int32_t rx = max_i32(8, (m.radius * 7) / 10 - (m.jump_h / 2) + pulse_ext);
    const int32_t ry = 4;
    const int32_t base_br = clamp_i32(72 - m.jump_h * 2 + static_cast<int32_t>(m.land_glow) / 2, 16, 210);
    const Rgb8& col = kBodyCols[static_cast<uint8_t>(m.kind) % 5u];

    const int32_t py0 = max_i32(y_min, gy - ry);
    const int32_t py1 = min_i32(y_max, gy + ry);
    const int32_t rx2 = rx * rx;
    const int32_t ry2 = ry * ry;
    const int32_t lim = rx2 * ry2;
    /* 无除法边缘判定：原 edge_q8 = (v*256)/lim > 160 为每像素一次 32 位除法。
     * floor(v*256/lim) > 160 ⟺ v*256 >= 161*lim（位级等价，亮度完全不变）。
     * 溢出界：v <= lim <= 44^2*4^2 = 30976 → v*256 <= 7.9M，lim*161 <= 5.0M ✓ */
    const int32_t lim161 = lim * 161;

    for (int32_t py = py0; py <= py1; ++py) {
      const int32_t dy = py - gy;
      const int32_t dy_term = dy * dy * rx2;
      for (int32_t dx = -rx; dx <= rx; ++dx) {
        const int32_t v = dx * dx * ry2 + dy_term;
        if (v > lim) continue;
        // 环状边缘稍亮、内部柔和渐变（无除法比较）
        const int32_t br = ((v * 256) >= lim161) ? base_br : (base_br / 3);
        plot_scaled_add(sr, dst, m.cur_x + dx, py, col, br, be_);
      }
    }
  }
}

void BubuScene::draw_mascot_strip(const StripRect& sr, uint16_t* dst,
                                  const MascotSlot& m, const PreparedExpr& pp) const {
  const int32_t eff_rx = (static_cast<int32_t>(m.radius) * m.sx_q8) >> 8;
  const int32_t eff_ry = (static_cast<int32_t>(m.radius) * m.sy_q8) >> 8;
  const int32_t bound_x = eff_rx + 3;
  const int32_t bound_y = eff_ry + 3;

  const int32_t y0 = max_i32(sr.y0_px, m.cur_y - bound_y);
  const int32_t y1 = min_i32(sr.y0_px + sr.strip_h_px - 1, m.cur_y + bound_y);
  if (y0 > y1) return;

  const int32_t x0 = max_i32(sr.x0_px, m.cur_x - bound_x);
  const int32_t x1 = min_i32(sr.x0_px + sr.span_w_px - 1, m.cur_x + bound_x);
  if (x0 > x1) return;

  // 预计算反缩放系数（把屏幕偏移量映射到 [-256, +256] 归一化模型坐标，Q8）
  const int32_t inv_rx_q8 = (eff_rx > 0) ? (65536 / eff_rx) : 256;
  const int32_t inv_ry_q8 = (eff_ry > 0) ? (65536 / eff_ry) : 256;

  // 反向旋转（屏幕顺时针倾 tilt_q2，采样点逆时针旋 -tilt_q2）
  const int32_t cos_t = cos_q2_to_q10(m.tilt_q2);
  const int32_t sin_t = sin_q2_to_q10(m.tilt_q2);
  const bool has_tilt = (m.tilt_q2 != 0);

  constexpr int32_t kOuterR2 = 256 * 256;
  constexpr int32_t kRimR2   = 244 * 244;

  /* 行首归一化 x 累加器：acc 精确等于 dx*inv_rx_q8（整数乘法可分配，
   * 每像素 +inv_rx_q8 与 (dx*inv_rx_q8)>>8 位级一致，消除每像素乘法） */
  const int32_t acc0_q8 = (x0 - m.cur_x) * inv_rx_q8;

  for (int32_t py = y0; py <= y1; ++py) {
    const int32_t dy = py - m.cur_y;
    const int32_t ny = (dy * inv_ry_q8) >> 8; // 归一化 [-256..+256]
    const int32_t ny2 = ny * ny;
    if (ny2 > kOuterR2 + 6000) continue;

    uint16_t* row = &dst[(py - sr.y0_px) * sr.span_w_px];
    int32_t acc_q8 = acc0_q8;
    for (int32_t px = x0; px <= x1; ++px) {
      const int32_t nx = acc_q8 >> 8;
      acc_q8 += inv_rx_q8;
      const int32_t r2 = nx * nx + ny2;
      if (r2 > kOuterR2) continue;
      const bool rim = (r2 > kRimR2); // 边缘 1px 柔和收边判定

      int32_t ux = nx;
      int32_t uy = ny;
      if (has_tilt) {
        ux = (nx * cos_t + ny * sin_t) >> 10;
        uy = (-nx * sin_t + ny * cos_t) >> 10;
      }

      // 五官粗包围盒快速拒判：圆球内 ~65% 像素（头顶/两侧/底部空白区）
      // 落在五官模型坐标包围盒外，直接填球体底色，跳过整套五官矩阵与图形判定
      if (ux < pp.mux0 || ux > pp.mux1 || uy < pp.muy0 || uy > pp.muy1) {
        row[px - sr.x0_px] = rim ? pp.body_rim : pp.body;
        continue;
      }

      // 命中五官像素用预打包五官色，其余填球体底色
      uint16_t col = eval_face_at(m.kind, pp, rim, ux, uy);
      if (col == 0u) {
        col = rim ? pp.body_rim : pp.body;
      }
      row[px - sr.x0_px] = col;
    }
  }
}

void BubuScene::draw_sparks_strip(const StripRect& sr, uint16_t* dst) const {
  const int32_t y_min = sr.y0_px;
  const int32_t y_max = sr.y0_px + sr.strip_h_px - 1;
  for (size_t i = 0u; i < kParticleMax; ++i) {
    const Spark& sp = sparks_[i];
    if (sp.life == 0u) continue;
    const int32_t px = sp.x_q4 >> 4;
    const int32_t py = sp.y_q4 >> 4;
    if (py + 4 < y_min || py - 4 > y_max) continue;

    const int32_t br = (static_cast<int32_t>(sp.life) * 255) / max_i32(1, static_cast<int32_t>(sp.max_life));
    const Rgb8& col = kNeonCols[sp.col % 6u];

    if (sp.kind == 0u) {
      plot_scaled_add(sr, dst, px, py, col, br, be_);
      plot_scaled_add(sr, dst, px + 1, py, col, (br * 2) / 3, be_);
      plot_scaled_add(sr, dst, px, py + 1, col, (br * 2) / 3, be_);
    } else if (sp.kind == 1u) {
      // 小十字星光
      plot_scaled_add(sr, dst, px, py, kColWhite, br, be_);
      plot_scaled_add(sr, dst, px - 1, py, col, br, be_);
      plot_scaled_add(sr, dst, px + 1, py, col, br, be_);
      plot_scaled_add(sr, dst, px, py - 1, col, br, be_);
      plot_scaled_add(sr, dst, px, py + 1, col, br, be_);
    } else {
      // 迷你八分音符 ♪（打 call 摇晃专属）
      plot_scaled_add(sr, dst, px, py, col, br, be_);
      plot_scaled_add(sr, dst, px + 1, py, col, br, be_);
      plot_scaled_add(sr, dst, px + 1, py - 1, col, br, be_);
      plot_scaled_add(sr, dst, px + 1, py - 2, col, br, be_);
      plot_scaled_add(sr, dst, px + 1, py - 3, col, br, be_);
      plot_scaled_add(sr, dst, px + 2, py - 3, col, br, be_);
      plot_scaled_add(sr, dst, px + 3, py - 2, col, (br * 3) / 4, be_);
    }
  }
}

/* ========================================================================== */
/* 全屏表情循环模式（kFaceLoop）：径向渐变底色 + 只循环播放表情               */
/* ========================================================================== */

void BubuScene::compose_face_loop_strip(const StripRect& sr, uint16_t* dst) const {
  const MascotKind kind = current_face_kind();
  const uint8_t k = static_cast<uint8_t>(kind) % 5u;
  const PreparedExpr& pp = prep_face_;

  const int32_t x0 = sr.x0_px;
  const int32_t rows = sr.strip_h_px;

  /* ---- 第一层：全屏背景（预烘焙缓存，每像素零除法零插值） ---- */
  if (bg_flat_) {
    // 黄卜卜整屏纯色：4 字节对齐时按 uint32 双像素填充，否则回退逐像素
    if (((reinterpret_cast<uintptr_t>(dst) | (static_cast<uintptr_t>(x0) * 2u)) & 3u) == 0u &&
        (sr.span_w_px & 1) == 0) {
      const uint32_t pair = static_cast<uint32_t>(bg_flat_color_) |
                            (static_cast<uint32_t>(bg_flat_color_) << 16);
      for (int32_t r = 0; r < rows; ++r) {
        uint32_t* row32 = reinterpret_cast<uint32_t*>(
            &dst[static_cast<size_t>(r) * static_cast<size_t>(sr.span_w_px)]);
        const uint32_t* end = row32 + sr.span_w_px / 2;
        for (uint32_t* p = row32; p != end; ++p) {
          *p = pair;
        }
      }
    } else {
      for (int32_t r = 0; r < rows; ++r) {
        uint16_t* row = &dst[static_cast<size_t>(r) * static_cast<size_t>(sr.span_w_px)];
        for (int32_t i = 0; i < sr.span_w_px; ++i) {
          row[i] = bg_flat_color_;
        }
      }
    }
  } else {
    // 径向渐变：T = 256 - term_x[px] - term_y[py]，横纵两项各查 240 项直查表，
    // 最终颜色查 257 项打包 LUT
    for (int32_t r = 0; r < rows; ++r) {
      const int32_t py = sr.y0_px + r;
      uint16_t* row = &dst[static_cast<size_t>(r) * static_cast<size_t>(sr.span_w_px)];
      const int32_t base_t = 256 - bg_term_y_[py];
      for (int32_t px = x0; px < x0 + sr.span_w_px; ++px) {
        const int32_t tc = base_t - bg_term_x_[px];
        row[px - x0] = bg_grad_lut_[(tc > 0) ? tc : 0];
      }
    }
  }

  /* ---- 第二层：只覆盖五官像素（眼/嘴独立单通道扫描 + 严格脏列裁剪）----
   * 240x240 全屏居中映射到归一化坐标 [-256, +256]：约 112px = 256，
   * 大表情占满屏幕视觉舒适，移动/歪头时不会裁切出屏幕。
   * 遮挡语义与旧版逐像素「眼睛优先」完全一致：先跑嘴巴层写色，
   * 再跑眼睛层覆盖（两者重叠时眼睛盖在嘴巴上方；不重叠时互不干扰）。 */
  const int32_t strip_x1 = x0 + sr.span_w_px - 1;
  int32_t fy0 = min_i32(pp.eye_y0, pp.mouth_y0);
  int32_t fy1 = max_i32(pp.eye_y1, pp.mouth_y1);
  fy0 = max_i32(fy0, sr.y0_px);
  fy1 = min_i32(fy1, sr.y0_px + rows - 1);
  if (fy0 > fy1) return;

  for (int32_t py = fy0; py <= fy1; ++py) {
    const int32_t ny = kNy.ny[py];
    uint16_t* row = &dst[(py - sr.y0_px) * sr.span_w_px];
    /* 嘴层：只有当前行落在嘴盒内才扫描，x 区间与条带范围取严格交集
     *（支持 sr.x0_px > 0 的脏列局部刷新，绝不越界写条带缓冲） */
    if (py >= pp.mouth_y0 && py <= pp.mouth_y1) {
      const int32_t l = max_i32(x0, pp.mouth_x0);
      const int32_t r = min_i32(strip_x1, pp.mouth_x1);
      if (l <= r) {
        if (kMouthUsesMouthMat[k]) {
          fill_mouth_run<true>(row + (l - x0), pp, kind, ny, l, r);
        } else {
          fill_mouth_run<false>(row + (l - x0), pp, kind, ny, l, r);
        }
      }
    }
    /* 眼层：只有当前行落在眼盒内才扫描（后写覆盖 → 眼睛优先于嘴巴） */
    if (py >= pp.eye_y0 && py <= pp.eye_y1) {
      const int32_t l = max_i32(x0, pp.eye_x0);
      const int32_t r = min_i32(strip_x1, pp.eye_x1);
      if (l <= r) {
        fill_eye_run(row + (l - x0), pp, kind, ny, l, r);
      }
    }
  }
}

void BubuScene::compose_strip(const StripRect& sr, uint16_t* dst) const {
  // 全屏表情循环模式：全屏底色渐变 + 表情，不画圆形剪裁边界、不画纯黑背景、
  // 不画荧光棒和底座光圈，干净饱满地循环播放表情
  if (mode_ == ActionMode::kFaceLoop && trigger_rem_ == 0u) {
    compose_face_loop_strip(sr, dst);
    return;
  }

  // 纯黑 #000000 背景：45° 光学分光棱镜中完全隐形，呈现悬浮全息效果
  std::memset(dst, 0, static_cast<size_t>(sr.span_w_px * sr.strip_h_px) * sizeof(uint16_t));

  draw_bg_stars_strip(sr, dst);
  draw_glow_sticks_strip(sr, dst);
  draw_shadows_strip(sr, dst);
  for (size_t i = 0u; i < count_; ++i) {
    draw_mascot_strip(sr, dst, mascots_[i], prep_slot_[i]);
  }
  draw_sparks_strip(sr, dst);
}

/* ========================================================================== */
/* 帧渲染                                                                     */
/* ========================================================================== */

bool BubuScene::render_frame(uint16_t* strip_buf_a,
                             uint16_t* strip_buf_b,
                             ascii_ocean::StripSubmitFn cb,
                             void* user,
                             bool force_full) {
  if ((strip_buf_a == nullptr) || (cb == nullptr)) return false;

  // 帧级预计算：背景缓存 + 全员 PreparedExpr，同 tick 多条带共享一次结果
  ensure_prepared();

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
    if (!cb(s, x0, y0, span_w, sh, cur_buf, user)) {
      // DMA 提交失败：GRAM 只更新了一部分。作废 prev 快照，下一帧 step_frame
      // 会 mark_all 整屏恢复；脏区本身保留（未 clear），双保险不丢帧。
      prev_face_valid_ = false;
      prev_stage_valid_ = false;
      return false;
    }
    if (ping_pong) cur_buf = (cur_buf == strip_buf_a) ? strip_buf_b : strip_buf_a;
  }

  dirty_.clear();
  return true;
}

BubuStats BubuScene::stats() const {
  BubuStats st{};
  st.tick          = tick_;
  st.mascot_count  = static_cast<uint8_t>(count_);
  st.mode          = static_cast<uint8_t>(mode_);
  st.active_action = static_cast<uint8_t>(resolve_active_action());
  st.boost_active  = (trigger_rem_ > 0u) ? 1u : 0u;
  return st;
}

} // namespace bubu_scene
