/**
 * @file bubu_scene.hpp
 * @brief 卜卜乐园全息场景（纯黑棱镜背景 + 5 种参数化圆形吉祥物 + 荧光棒打 call + 弹性动作）。
 *
 * 特点：
 *   - 零浮点、零堆分配、零 OS 依赖，完全适配 240x240 RGB565 16px 条带乒乓 DMA（30 FPS）
 *   - 支持 1..5 个吉祥物列表（允许重复添加同款），根据人数自动排版（单人特写 ~ 3+2 全家福）
 *   - 三套顺滑 30 FPS 弹性动画：
 *       1) 站立呼吸：脚底贴地，纵向微压 1~2px + 横向微胀循环
 *       2) 左右摇晃：左倾 -> 回正 -> 右倾 -> 回正，同步驱动背景荧光棒阵同频摆动与光晕
 *       3) 蹦蹦跳跳：下蹲蓄力压扁 -> 起跳拉长 -> 抛物线滞空 -> 落地压缩弹性回弹（等价 bounce 缓动）
 *   - 支持常驻模式设置（自动轮播 / 呼吸 / 摇晃 / 蹦跳）与一键互动触发（荧光棒打 call / 一起蹦跳）
 */

#ifndef BUBU_SCENE_BUBU_SCENE_HPP
#define BUBU_SCENE_BUBU_SCENE_HPP

#include <cstddef>
#include <cstdint>

#include "ascii_ocean/math.hpp"
#include "ascii_ocean/types.hpp"

namespace bubu_scene {

/** 5 种卜卜吉祥物形象（对应参考图上排左→右、下排左→右） */
enum class MascotKind : uint8_t {
  kPink   = 0, ///< 粉卜卜：竖椭圆蓝眼 + 波浪 w 笑嘴
  kRed    = 1, ///< 红卜卜：歪斜绿眼 + 坏笑撇嘴
  kGreen  = 2, ///< 绿卜卜：紧凑扁眼红珠 + 锯齿波浪嘴
  kYellow = 3, ///< 黄卜卜：半眯红眼皮 + 白色露齿大笑
  kBlue   = 4, ///< 蓝卜卜：橙色大方框眼镜 + 小黑眼 + 小 v 嘴
  kCount  = 5,
};

/**
 * 单帧微表情参数（归一化模型坐标系，[-256, +256]，Q8 缩放 256 = 1.0）
 *
 * 所有字段每帧由 eval_expression() 纯整数求值，保证 30 FPS 曲线平滑连续、
 * 首尾衔接（clip 末帧参数 = 首帧参数，循环播放无跳变）。
 */
struct ExprParams {
  int16_t head_dx       = 0;   ///< 头部整体水平偏移（正 = 右移）
  int16_t head_dy       = 0;   ///< 头部整体竖直偏移（正 = 下沉，负 = 上弹）
  int16_t head_tilt_q2  = 0;   ///< 头部顺时针倾斜（0.25° 单位）
  int16_t eye_dx        = 0;   ///< 双眼水平偏移（斜视 / 急闪）
  int16_t eye_dy        = 0;   ///< 双眼竖直偏移
  int16_t eye_scale_y   = 256; ///< 双眼竖向压扁比例（Q8；20..30 ≈ 细线闭眼）
  int16_t pupil_dx      = 0;   ///< 瞳孔水平偏移（酷拽左斜视等）
  int16_t pupil_dy      = 0;   ///< 瞳孔竖直偏移（瞪眼上移等）
  int16_t pupil_scale   = 256; ///< 瞳孔放大比例（Q8）
  int16_t mouth_dx      = 0;   ///< 嘴部水平偏移（滞后跟随头部）
  int16_t mouth_dy      = 0;   ///< 嘴部竖直偏移（V 字嘴滞后跟随等）
  int16_t mouth_tilt_q2 = 0;   ///< 嘴部倾斜（0.25° 单位，波浪嘴斜扬）
};

/** 动作模式 */
enum class ActionMode : uint8_t {
  kAuto     = 0, ///< 自动轮播（呼吸 -> 摇晃 -> 蹦跳）
  kBreathe  = 1, ///< 站立呼吸
  kSway     = 2, ///< 左右摇晃 + 荧光棒应援
  kBounce   = 3, ///< 蹦蹦跳跳（弹性缓动）
  kFaceLoop = 4, ///< 全屏表情循环：全屏卜卜底色渐变，只循环播放表情
  kCount    = 5,
};

/**
 * @brief 求值某位卜卜在第 frame 帧的微表情参数（30 FPS，纯整数）。
 *
 * 每种表情有独立时长（见 face_duration_frames），frame 会在时长内取模循环；
 * 曲线首尾参数一致，保证无缝循环。
 */
ExprParams eval_expression(MascotKind kind, uint32_t frame);

/** @brief 指定卜卜的单个表情 clip 时长（帧数，30 FPS：88/111/116/98/126）。 */
uint32_t face_duration_frames(MascotKind kind);

/**
 * 帧级预计算的五官渲染上下文（每帧每卜卜只算一次）。
 *
 * 目标：全屏/舞台渲染内循环彻底消除除法、三角查表与 RGB 打包——
 *   - 五官颜色提前打包成 RGB565（正常 + 边缘收边两套），命中后直接写 uint16_t；
 *   - 头部倾斜 + 各卜卜固有歪头角合并成单次旋转矩阵（Q10），内循环 0 次 sin/cos；
 *   - 眼睛竖向压扁的倒数（Q18）提前算好，内循环 0 次除法；
 *   - 增量步进系数（nx 每像素 +2/+3）提前算好，内循环旋转只剩整数加法；
 *   - 五官两层包围盒（眼/框区 + 嘴区，屏幕像素）提前算好，跳过纯背景像素。
 */
struct PreparedExpr {
  /* 打包好的五官 RGB565 颜色（c0..c3 各卜卜语义不同，见 bubu_scene.cpp 映射表） */
  uint16_t c0 = 0;      uint16_t c0_rim = 0;
  uint16_t c1 = 0;      uint16_t c1_rim = 0;
  uint16_t c2 = 0;      uint16_t c2_rim = 0;
  uint16_t c3 = 0;      uint16_t c3_rim = 0;
  uint16_t body = 0;    uint16_t body_rim = 0; ///< 球体底色（舞台圆球模式用）

  /* face 合成旋转矩阵（Q10，无旋转 = 单位阵）与常量偏移（并入 head 平移） */
  int32_t m00 = 1024; int32_t m01 = 0;
  int32_t m10 = 0;    int32_t m11 = 1024;
  int32_t fo_x = 0;   int32_t fo_y = 0;
  /* mouth 合成旋转矩阵（Q10）与常量偏移（支点 (0,106) 已并入） */
  int32_t mc00 = 1024; int32_t mc01 = 0;
  int32_t mc10 = 0;    int32_t mc11 = 1024;
  int32_t mo_x = 0;    int32_t mo_y = 0;
  /* 扫描行内 x 增量步进系数：nx 每像素 +2 / +3 时各累加器的增量 */
  int32_t d00[2]  = {2048, 3072};
  int32_t d10[2]  = {0, 0};
  int32_t dc00[2] = {2048, 3072};
  int32_t dc10[2] = {0, 0};

  /* 眼睛竖向压扁：eye_scale_y==256 时 eye_inv_q18 置 0（直通，内循环纯分支） */
  int16_t eye_scale_y = 256;
  int32_t eye_inv_q18 = 0;
  int16_t eye_dx = 0;   int16_t eye_dy = 0;
  int16_t pupil_dx = 0; int16_t pupil_dy = 0;
  int16_t pupil_scale = 256;

  /* 五官两层保守包围盒（屏幕像素，inclusive，已 clip 到 0..239；x1/y1 = -1 表示空） */
  int16_t eye_x0 = 0;   int16_t eye_x1 = -1; int16_t eye_y0 = 0;   int16_t eye_y1 = -1;
  int16_t mouth_x0 = 0; int16_t mouth_x1 = -1; int16_t mouth_y0 = 0; int16_t mouth_y1 = -1;

  /* 舞台圆球模式专用：五官在归一化模型坐标 (ux, uy) 的粗包围盒（inclusive，
   * 已含安全余量）。圆球内约 65% 像素落在盒外，可跳过整套五官矩阵求值，
   * 直接填球体底色（见 draw_mascot_strip 快速拒判）。 */
  int16_t mux0 = -256; int16_t mux1 = 256;
  int16_t muy0 = -256; int16_t muy1 = 256;
};

/** 同屏最多容纳的吉祥物数量（5 位刚好还原参考图 3+2 构图） */
inline constexpr size_t kMaxMascots = 5u;

/** 场景遥测快照 */
struct BubuStats {
  uint32_t tick          = 0u;
  uint8_t  mascot_count  = 0u;
  uint8_t  mode          = 0u;
  uint8_t  active_action = 1u; ///< 当前实际执行的动作（1=呼吸 2=摇晃 3=蹦跳 4=全屏表情循环）
  uint8_t  boost_active  = 0u; ///< 是否正处于一键触发的高能互动期
};

class BubuScene {
 public:
  void init(const ascii_ocean::BoardGeometry& geom,
            uint32_t rng_seed, bool big_endian_rgb565);

  /** 推进一帧动画（30 FPS） */
  void step_frame();

  /** 渲染脏条带并提交 DMA；提交失败时立即中止并保留脏区 */
  bool render_frame(uint16_t* strip_buf_a,
                    uint16_t* strip_buf_b,
                    ascii_ocean::StripSubmitFn cb,
                    void* user,
                    bool force_full = false);

  /* ---- 吉祥物列表管理（支持 1..5 个，可重复添加同款） ---- */

  /** @brief 往列表末尾添加一只吉祥物。满 5 只返回 false。 */
  bool add_mascot(MascotKind kind);

  /** @brief 移除列表下标 idx 的吉祥物。保留至少 1 只，避免空屏；越界或仅剩 1 只返回 false。 */
  bool remove_mascot(size_t idx);

  /** @brief 整体加载列表（用于 NVS 断电恢复）。空/非法时返回 false 并保持原样。 */
  bool set_roster(const uint8_t* kinds, size_t count);

  /** @brief 重置为出厂 5 只全家福 [粉, 红, 绿, 黄, 蓝]。 */
  void reset_default_roster();

  /** @brief 拷贝当前列表类型编号（0..4）到调用方缓冲，返回实际数量。 */
  size_t copy_roster(uint8_t* out_kinds, size_t max_count) const;

  size_t mascot_count() const { return count_; }

  /* ---- 动作模式与一键触发 ---- */

  /** @brief 设置常驻动作模式（自动 / 呼吸 / 摇晃 / 蹦跳），并立即清掉临时触发态。 */
  void set_mode(ActionMode mode);

  ActionMode mode() const { return mode_; }

  /**
   * @brief 一键触发一段高能互动动作（持续数秒后自动平滑回归常驻模式）。
   * @param action kBreathe(1) / kSway(2 荧光棒打call) / kBounce(3 一起蹦跳)
   */
  void trigger_action(ActionMode action);

  void mark_all_dirty() { dirty_.mark_all(); }

  BubuStats stats() const;

 private:
  static constexpr size_t kStarMax     = 22u;
  static constexpr size_t kParticleMax = 28u;
  static constexpr size_t kStickMax    = 6u;

  struct MascotSlot {
    MascotKind kind      = MascotKind::kPink;
    int16_t    base_x    = 120; ///< 排版基准中心 X
    int16_t    foot_y    = 150; ///< 排版脚底 Y（挤压拉伸时脚底不动）
    int16_t    radius    = 30;  ///< 基准圆半径
    int16_t    cur_x     = 120; ///< 当前帧渲染中心 X
    int16_t    cur_y     = 120; ///< 当前帧渲染中心 Y
    int16_t    sx_q8     = 256; ///< 横向缩放（Q8, 256=1.0）
    int16_t    sy_q8     = 256; ///< 纵向缩放（Q8, 256=1.0）
    int16_t    tilt_q2   = 0;   ///< 顺时针倾斜角（0.25° 单位，[-100..+100] 对应 ±25°）
    int16_t    jump_h    = 0;   ///< 离地高度（像素，供底部光圈衰减用）
    uint8_t    phase_off = 0;   ///< 错峰相位偏移
    uint8_t    land_glow = 0;   ///< 落地脉冲亮度（0..255）
    uint32_t   expr_frame = 0;  ///< 微表情独立帧计数（按槽位错峰，驱动表情动画）
    /* 上一帧「圆球 + 底座光圈」的屏幕包围盒（inclusive，含 2px 余量）。
     * 增量脏区标记用：本帧 mark(上一帧盒 ∪ 本帧盒) 即可保证零残影。
     * 圆球与光圈分开记录：蹦跳时圆球大位移而光圈贴地不动，分开标可
     * 显著缩小两盒并集的空隙浪费。bx 系列字段 = 圆球盒，
     * gx/gy 系列字段 = 底座光圈盒。 */
    int16_t    bx0 = 0; int16_t bx1 = -1;
    int16_t    by0 = 0; int16_t by1 = -1;
    int16_t    gx0 = 0; int16_t gx1 = -1;
    int16_t    gy0 = 0; int16_t gy1 = -1;
  };

  struct BgStar {
    int16_t x     = 0;
    int16_t y     = 0;
    uint8_t phase = 0;
    uint8_t col   = 0;
  };

  struct Spark {
    int16_t x_q4    = 0;
    int16_t y_q4    = 0;
    int16_t vx_q4   = 0;
    int16_t vy_q4   = 0;
    uint8_t life    = 0;
    uint8_t max_life = 20;
    uint8_t col     = 0;
    uint8_t kind    = 0; ///< 0=光点 1=十字星 2=小音符
  };

  struct GlowStick {
    int16_t pivot_x   = 0;   ///< 握柄支点 X
    int16_t pivot_y   = 236; ///< 握柄支点 Y
    int16_t length    = 46;  ///< 发光棒身长度
    int16_t base_ang  = 0;   ///< 静态偏角（0.25° 单位）
    int16_t cur_ang   = 0;   ///< 当前帧角度（0.25° 单位）
    int16_t prev_ang  = 0;   ///< 上一帧角度（画拖尾光弧）
    uint8_t col       = 0;   ///< 配色下标
    uint8_t intensity = 160; ///< 亮度（0..255）
    /* 上一帧荧光棒（含 ±2px 光晕）包围盒（inclusive），增量脏区标记用 */
    int16_t bx0 = 0; int16_t bx1 = -1;
    int16_t by0 = 0; int16_t by1 = -1;
  };

  void relayout();
  void rebuild_face_order();
  MascotKind current_face_kind() const;
  ActionMode resolve_active_action() const;
  void spawn_burst_sparks(int32_t cx, int32_t cy, uint8_t col, uint8_t count, bool musical);
  void update_mascot_anim(MascotSlot& m, ActionMode act, uint32_t act_t, bool boost);
  void update_glow_sticks(ActionMode act, uint32_t act_t, bool boost);

  /* ---- 渲染预热缓存（全屏表情循环零除法热路径，见 bubu_scene.cpp） ---- */
  void invalidate_prepared() { prep_valid_ = false; }
  void ensure_prepared();
  void rebuild_bg_cache(MascotKind kind);

  void compose_strip(const ascii_ocean::StripRect& sr, uint16_t* dst) const;
  void compose_face_loop_strip(const ascii_ocean::StripRect& sr, uint16_t* dst) const;
  void draw_bg_stars_strip(const ascii_ocean::StripRect& sr, uint16_t* dst) const;
  void draw_glow_sticks_strip(const ascii_ocean::StripRect& sr, uint16_t* dst) const;
  void draw_shadows_strip(const ascii_ocean::StripRect& sr, uint16_t* dst) const;
  void draw_mascot_strip(const ascii_ocean::StripRect& sr, uint16_t* dst,
                         const MascotSlot& m, const PreparedExpr& pp) const;
  void draw_sparks_strip(const ascii_ocean::StripRect& sr, uint16_t* dst) const;

  ascii_ocean::BoardGeometry geom_{};
  ascii_ocean::XorShift32    rng_{};
  ascii_ocean::DirtyTracker  dirty_{};

  MascotSlot mascots_[kMaxMascots]{};
  size_t     count_ = 0u;

  BgStar    stars_[kStarMax]{};
  Spark     sparks_[kParticleMax]{};
  GlowStick sticks_[kStickMax]{};

  ActionMode mode_         = ActionMode::kAuto;
  ActionMode trigger_act_  = ActionMode::kBreathe;
  uint16_t   trigger_rem_  = 0u; ///< 一键触发剩余帧数（>0 时优先执行 trigger_act_）
  uint32_t   trigger_tick_ = 0u; ///< 本次一键触发已过帧数
  uint32_t   mode_tick_    = 0u; ///< 当前常驻模式已过帧数
  uint32_t   tick_         = 0u;
  /* ---- 全屏表情循环状态（kFaceLoop 模式专用） ---- */
  uint8_t    face_order_[kMaxMascots]{}; ///< 循环播放的卜卜种类序列（MascotKind 编号）
  uint8_t    face_len_     = 0u;         ///< 序列长度（>=1，与列表数或全家福 5 对应）
  uint8_t    face_seq_idx_ = 0u;         ///< 当前播放到序列第几只
  uint32_t   face_frame_   = 0u;         ///< 当前表情 clip 内已播放帧数

  /* ---- 渲染预热缓存：背景查表 + 帧级 PreparedExpr（仅在切换/新帧时重建一次） ---- */
  uint16_t      bg_grad_lut_[257]{};   ///< 径向渐变色查找表（tc=0..256 已打包 RGB565）
  uint16_t      bg_term_x_[240]{};     ///< term[|px - cx|]（按屏幕列直查）
  uint16_t      bg_term_y_[240]{};     ///< term[|py - cy|]（按屏幕行直查）
  uint16_t      bg_flat_color_ = 0;    ///< 纯色底（黄卜卜）打包色
  bool          bg_flat_       = false; ///< true = 纯色填充（跳过渐变查表）
  uint8_t       bg_cached_kind_ = 0xFFu; ///< 已缓存背景的卜卜编号（0xFF = 未缓存）
  PreparedExpr  prep_face_{};          ///< 当前全屏表情的预计算上下文
  PreparedExpr  prep_slot_[kMaxMascots]{}; ///< 各槽位吉祥物的预计算上下文（舞台模式）
  bool          prep_valid_     = false;  ///< 预计算是否与当前动画状态一致
  uint32_t      prep_stamp_     = 0xFFFFFFFFu; ///< 上次预计算时的 tick_（防同帧重复构建）

  /* ---- 增量脏区快照（替代每帧 mark_all 全屏重传，削减 55%~90% SPI 带宽） ----
   * 不变式：GRAM（屏幕）内容 = 上一帧实际提交的画面。本帧任一动态元素
   * 发生变化的像素，必落在「上一帧包围盒 ∪ 本帧包围盒」内，因此只需
   * 标记新旧包围盒即可保证零残影；静止帧不标脏 → 0 条带 0 字节 SPI。 */
  bool       prev_face_valid_  = false; ///< 上一帧渲染的是全屏表情模式（快照有效）
  uint8_t    prev_face_kind_   = 0xFFu; ///< 上一帧全屏表情的卜卜编号
  ExprParams prev_face_ep_{};           ///< 上一帧全屏表情参数（全等 = 静止帧不标脏）
  int16_t    prev_face_ex0_ = 0; int16_t prev_face_ex1_ = -1; ///< 上一帧眼盒（屏幕像素）
  int16_t    prev_face_ey0_ = 0; int16_t prev_face_ey1_ = -1;
  int16_t    prev_face_mx0_ = 0; int16_t prev_face_mx1_ = -1; ///< 上一帧嘴盒（屏幕像素）
  int16_t    prev_face_my0_ = 0; int16_t prev_face_my1_ = -1;
  bool       prev_stage_valid_ = false; ///< 上一帧渲染的是舞台模式（快照有效）
  Spark      prev_sparks_[kParticleMax]{}; ///< 上一帧粒子快照（死亡/复活的跨帧残影防护）

  bool       be_           = true;
};

} // namespace bubu_scene

#endif /* BUBU_SCENE_BUBU_SCENE_HPP */
