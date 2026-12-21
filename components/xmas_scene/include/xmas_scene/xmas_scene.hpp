/**
 * @file xmas_scene.hpp
 * @brief 全息粒子螺旋圣诞树场景（纯黑棱镜背景 + 无文字 + 晶体雪花 + 烟花）。
 *
 * 专为 45° 分光棱镜立方体优化：
 *   - 背景纯黑 #000000，在棱镜中完全隐形，呈现悬浮立体全息感
 *   - 去除文字，避免棱镜镜像反字
 *   - 3D 旋转三螺旋粒子圣诞树（青蓝/冰白/薄荷/淡紫微光粒子 + 底座光环 + 8 角星顶）
 *   - 多尺寸六角晶体雪花缓慢飘落
 *   - 可交互烟花系统（支持小程序/串口触发连发 1..5 朵放射光束烟花）
 */

#ifndef XMAS_SCENE_XMAS_SCENE_HPP
#define XMAS_SCENE_XMAS_SCENE_HPP

#include <cstddef>
#include <cstdint>

#include "ascii_ocean/math.hpp"
#include "ascii_ocean/types.hpp"

namespace xmas_scene {

/** 场景遥测快照 */
struct XmasStats {
  uint32_t tick           = 0u;
  uint8_t  snow_count     = 0u;
  uint8_t  firework_count = 0u;
};

class XmasScene {
 public:
  void init(const ascii_ocean::BoardGeometry& geom,
            uint32_t rng_seed, bool big_endian_rgb565);

  /** 推进一帧动画（30 FPS）：树旋转、星芒脉冲、雪花飘落、烟花升空/绽放 */
  void step_frame();

  /**
   * 渲染脏条带并提交 DMA。
   * @return true 表示本帧所有条带均已提交成功；提交回调返回 false 时立即中止
   *         本帧并保留脏标记（调用方应安排下一帧整屏重画，否则画面局部定格）。
   */
  bool render_frame(uint16_t* strip_buf_a,
                    uint16_t* strip_buf_b,
                    ascii_ocean::StripSubmitFn cb,
                    void* user,
                    bool force_full = false);

  /**
   * @brief 发射烟花（按钮/串口调用）。
   * @param x_px  爆炸中心横坐标（<0 随机左右分布在树两侧夜空）
   * @param count 连发数量（夹取 1..5）
   * @return 实际发射的数量
   */
  uint8_t launch_firework(int32_t x_px = -1, uint8_t count = 1u);

  void mark_all_dirty() { dirty_.mark_all(); }

  XmasStats stats() const;

 private:
  /** 晶体雪花 */
  struct Flake {
    int16_t x_q4     = 0;
    int16_t y_q4     = 0;
    uint8_t speed_q4 = 8;
    uint8_t phase    = 0;
    uint8_t respawn  = 0;
    uint8_t kind     = 0; ///< 0=1px碎雪 1=2x2光点 2=5x5小雪花 3=7x7雪花 4=9x9大雪花
    uint8_t col_idx  = 0;
    bool    active   = false;
  };

  /** 烟花（升空阶段 → 放射状光束绽放阶段） */
  static constexpr size_t kFireworkMax   = 6u;
  static constexpr size_t kBurstRayCount = 26u;

  struct Firework {
    uint8_t state     = 0;   ///< 0=空闲 1=升空 2=绽放
    uint8_t age       = 0;   ///< 当前阶段已过帧数
    uint8_t life      = 0;   ///< 绽放持续帧数
    uint8_t palette   = 0;   ///< 配色方案下标
    uint8_t delay     = 0;   ///< 连发错峰启动延迟（帧）
    int16_t cx_q4     = 0;   ///< 目标/当前中心 X (Q4)
    int16_t cy_q4     = 0;   ///< 目标爆炸 Y (Q4)
    int16_t rocket_y  = 0;   ///< 升空火箭当前 Y (Q4)
    int16_t vy_q4     = 0;   ///< 升空速度 (Q4, 负值向上)
    uint8_t ray_count = 0;   ///< 射线数量
    uint8_t ray_ang[kBurstRayCount]{};   ///< 每条射线方向（0..63）
    uint8_t ray_spd[kBurstRayCount]{};   ///< 每条射线速度（Q4 像素/帧，14..30）
  };

  static constexpr size_t kSnowMax = 30u;

  void compose_strip(const ascii_ocean::StripRect& sr, uint16_t* dst) const;
  void draw_tree_strip(const ascii_ocean::StripRect& sr, uint16_t* dst) const;
  void draw_star_strip(const ascii_ocean::StripRect& sr, uint16_t* dst) const;
  void draw_snow_strip(const ascii_ocean::StripRect& sr, uint16_t* dst) const;
  void draw_fireworks_strip(const ascii_ocean::StripRect& sr, uint16_t* dst) const;

  void spawn_single_firework(int32_t x_px, uint8_t delay_frames);

  ascii_ocean::BoardGeometry geom_{};
  ascii_ocean::XorShift32    rng_{};
  ascii_ocean::DirtyTracker  dirty_{};

  Flake    snow_[kSnowMax]{};
  Firework fireworks_[kFireworkMax]{};

  uint32_t tick_            = 0u;
  uint16_t rot_q4_          = 0u;   ///< 树体旋转角（Q4，范围 0..1023 对应 0..63 查表）
  uint16_t auto_fw_cd_      = 150u; ///< 空闲自动轻盈绽放倒计时
  bool     be_              = true;
};

} // namespace xmas_scene

#endif /* XMAS_SCENE_XMAS_SCENE_HPP */
