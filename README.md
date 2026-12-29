# 	Prism-Cube

> **ESP32-S3 / ESP32-C3 + 1.3" 240×240 IPS (`ST7789V`) + 45° 分光棱镜 · 开源纯整数像素水族箱固件**  
> **Open-source pure-integer, zero-heap pixel aquarium firmware for ESP32 + 45° beam-splitter prism cubes, with BLE / WeChat Mini Program / Web control.**

![MCU](https://img.shields.io/badge/MCU-ESP32--S3%20%7C%20ESP32--C3-00B4D8?style=flat-square)
![ESP-IDF](https://img.shields.io/badge/ESP--IDF-v5.5%2B-2EA043?style=flat-square)
![Footprint](https://img.shields.io/badge/Engine%20RAM-2.7%20KB-F59E0B?style=flat-square)
![Math](https://img.shields.io/badge/Float-0%20(Pure%20Int)-8B5CF6?style=flat-square)
[![License: MITNC-1.0](https://img.shields.io/badge/License-MITNC--1.0-red?style=flat-square)](LICENSE)

![Prism-Cube 像素鱼总览](docs/fish_showcase_all.png)

<p align="center"><sub>13 种鱼 · 39 张点阵精灵（4× 放大），由固件源码 <code>components/ascii_ocean/src/fish_sprites.cpp</code> 直接渲染</sub></p>

---

## 核心特性 · Features

- **像素鱼缸**：13 种鱼共 39 张手绘点阵精灵（每物种一套 16 色调色板）。一张图即可由 blitter 实时完成摆尾剪切波、左右镜像与眨眼；棱镜荧光鱼与金龙鱼带呼吸光环，深海灯笼鱼带暖光诱饵，河豚周期鼓肚，飞鱼上层展翼。鱼群会游动避让、被戳水惊吓冲刺、追食鱼粮并偶发 `*munch*` 霓虹浮字。
- **收集玩法**：按稀有度权重抽鱼（N 60% / R 25% / SR 11% / SSR 4%），鱼缸出厂 5 条、上限 8 条。满缸时新鱼先挂起，由用户确认放生哪一条；鱼群名单、水草修剪高度、场景与屏幕方向全部写入 NVS，断电不丢。
- **水草生态**：10 株 4 种水草（阔叶海带 / 细羽水草 / 赤焰珊瑚藻 / 幽光星草）随波摇曳、约 4 分钟长高 1 格，可修剪到 4~106 格并可关闭自动生长。
- **全息圣诞树**：3D 旋转粒子螺旋树 + 8 角星 + 底座光环，六角晶体雪花飘落，烟花可连发 1~5 朵；场景内不含文字，避免棱镜镜像出反字。
- **卜卜乐园**：5 位高饱和扁平几何风圆形吉祥物（粉 / 红 / 绿 / 黄 / 蓝），纯整数参数化矢量实时绘制；支持 1~5 位自由添加列表（允许重复添加同款，自动排版 1 人大特写 ~ 5 人 3+2 队形），名单与常驻模式写入 NVS 断电记忆。**出厂默认「逐个巡演」模式**：一只接一只大号卜卜从左侧蹦跳进场（下蹲蓄力 → 抛物线滞空前倾 8° → 落地压缩回弹 + 同色星光）→ 舞台中央站立呼吸并完整演绎一套招牌微表情 → 蹦跳向右离场 → 无缝换下一只（全家福按 蓝→粉→绿→黄→红 轮流登场，自定义列表按用户顺序）；同屏只有 1 只主角 + 底部荧光棒伴舞，纯黑背景增量脏区局部刷新，稳跑 30 FPS。另有 4 套全员舞台常驻模式（自动轮播 / 站立呼吸 / 左右摇晃 + 同步荧光棒 / 弹性蹦蹦跳跳），并支持小程序一键触发高能互动（荧光棒打 call / 一起蹦蹦跳，临时全员舞台表演几秒后自动回到巡演）。每位卜卜带独立微表情动画（蓝：眼镜上弹 + V 嘴滞后；粉：歪头斜扬 + 瞳孔放大；绿：快速压扁眨眼 + 右上急闪；黄：半眯细斜线闭眼坏笑；红：顺时针歪头极速眨眼 + 左斜视）。
- **三种控制通道**（共用同一套引擎接口，行为一致）：
  - USB 串口 CLI（`feed` / `addfish` / `swap` / `scene` 等 20+ 指令）
  - BLE（NimBLE GATT，JSON 指令 + 状态 Notify），配套微信小程序
  - WiFi + Web API + mDNS `http://prism-cube.local`，无凭据时自动开热点 `Prism-Cube-Setup` 弹出配网页（默认关闭，见[配置](#编译配置--menuconfig)）
- **45° 分光棱镜光学特调**：全屏纯黑 `#000000` 背景在棱镜中完全透光隐形；内置低压 `1.3" IPS ST7789V` 校准寄存器表（`VCOM=0x20`、`VRHS=0x0B`、Gamma 2.2、`CACE=0x00`），8 档方向预设实时切换并记忆。
- **零堆分配 · 零浮点 · 零 OS 依赖的引擎**：`components/ascii_ocean`、`components/xmas_scene` 与 `components/bubu_scene` 不含任何 ESP-IDF / RTOS 头文件，不调用 `new` / `malloc`，不使用 `float` / `double`（`-Wdouble-promotion -Wfloat-conversion -Werror` 把关）。鱼缸引擎对象仅 **2,744 B**，可移植到任意 MCU、RP2040 或桌面端。
- **低带宽刷新**：16 px 条带乒乓双缓冲 SPI DMA（40 MHz）+ 增量脏条带/脏列裁剪，主循环按 33 ms 周期运行（约 30 FPS）。

---

## 硬件清单与接线 · Hardware & Pinout

### 推荐硬件（BOM）
- **主控**：`ESP32-S3` 或 `ESP32-C3 SuperMini`（4 MB Flash，160 MHz，USB-C 直连 USB Serial/JTAG）
- **屏幕**：`1.3" 240×240 IPS TFT`（`ST7789V`，12Pin / 7Pin SPI 接口）
- **光学件**：45° 半透反射分光棱镜方块（如 4cm 棱镜壳体）

### SPI 接线表（ESP32-S3 / ESP32-C3 共用同一组引脚）

| 屏幕信号 | GPIO | 说明 |
| :--- | :--- | :--- |
| `VCC` | `3V3` | 3.3V 供电 |
| `GND` | `GND` | 共地 |
| `SCLK / SCL` | `GPIO6` | SPI2 时钟，40 MHz |
| `MOSI / SDA` | `GPIO7` | SPI2 数据 |
| `CS` | `GPIO10` | 片选 |
| `DC` | `GPIO4` | 数据/命令切换 |
| `RST / RES` | `GPIO3` | 低有效硬件复位 |
| `BLK / BL` | 悬空 / 串电阻接 `3V3` | 硬件常亮（软件 `BL = -1`） |

> 引脚、分辨率与条带高度统一定义在 [af_board.h](components/af_display/include/af_board.h)，按需修改。

### 分光棱镜偏振与方向预设（`orient <0..7>`）

LCD 出射光为线偏振光，以 45° 射向分光镜斜面时容易触发布儒斯特角偏振消光。**将 1.3" 屏旋转 90° 安装（默认 `AF_ORIENT_ROT_90 = 4`）可显著提升棱镜反射亮度。**  
驱动内置全部 8 档方向与 `ST7789V` `240×320` 内部显存 `gap=80` 精确补偿，可通过串口 `orient <0..7>` 实时切换并持久化至 NVS：

| 值 | 枚举名 | 说明 | `MADCTL` & 偏移 |
|---:|---|---|---|
| `0` | `AF_ORIENT_ROT_180` | 180° 倒装 | `MX=1, MY=1, MV=0, gap=(0, 80)` |
| `1` | `AF_ORIENT_PRISM_Y` | 上下镜像 | `MX=0, MY=1, MV=0, gap=(0, 80)` |
| `2` | `AF_ORIENT_PRISM_X` | 左右镜像 | `MX=1, MY=0, MV=0, gap=(0, 0)` |
| `3` | `AF_ORIENT_NORMAL` | 0° 正装直视 | `MX=0, MY=0, MV=0, gap=(0, 0)` |
| **`4`** | **`AF_ORIENT_ROT_90`** | **默认 90° 顺时针（棱镜增亮推荐）** | `MX=1, MY=0, MV=1, gap=(0, 0)` |
| `5` | `AF_ORIENT_ROT_270` | 270° 旋转 | `MX=0, MY=1, MV=1, gap=(80, 0)` |
| `6` | `AF_ORIENT_PRISM_90_Y` | 90° + 上下镜像 | `MX=0, MY=0, MV=1, gap=(0, 0)` |
| `7` | `AF_ORIENT_PRISM_90_X` | 90° + 左右镜像 | `MX=1, MY=1, MV=1, gap=(80, 0)` |

---

## 快速编译与烧录 · Build & Flash

依赖 **ESP-IDF v5.5+**（已在 `v5.5.4` 上对 ESP32-S3 与 ESP32-C3 实测编译通过，零警告）。

```bash
# 1) 激活 ESP-IDF（按自己的安装路径）
. ~/esp/esp-idf/export.sh

# 2) 克隆
git clone https://github.com/ZiGmaX809/Prism-Cube.git
cd Prism-Cube

# 3) 编译：两种芯片各用独立的构建目录与 sdkconfig，互不干扰
./build_dual.sh          # S3 + C3
./build_dual.sh s3       # 仅 ESP32-S3  -> build-s3/
./build_dual.sh c3       # 仅 ESP32-C3  -> build-c3/
```

`build_dual.sh` 会在 `PATH` 里找不到 `idf.py` 时自动加载 `~/esp/esp-idf/export.sh`，产物输出到 `dist/`：

| 产物 | 内容 | 烧录地址 |
| :--- | :--- | :--- |
| `dist/prism-cube-esp32s3.bin` | App 固件 | `0x10000` |
| `dist/prism-cube-esp32s3-merged.bin` | bootloader + 分区表 + App 合并镜像 | `0x0` |
| `dist/prism-cube-esp32c3.bin` / `-merged.bin` | ESP32-C3 版本，同上 | 同上 |

### 烧录

**方式 0（推荐）：一键烧录脚本 `./flash.sh`** —— 自动检测串口、自动识别 ESP32-C3 / ESP32-S3 芯片，优先使用 `usb_reset` 免按键自动复位进入下载模式：

```bash
./flash.sh             # 自动识别芯片并增量烧录 App（0x10000，保留 NVS 存档）
./flash.sh -b          # 先编译当前芯片固件，再烧录
./flash.sh -m          # 整片烧录 merged.bin（0x0，清空 NVS 回到出厂）
./flash.sh -M          # 烧录后自动打开串口监视器（Ctrl+] 退出）
./flash.sh -p <串口>   # 手动指定串口
```

```bash
# 方式 A：idf.py 烧录 + 串口监视器（沿用脚本生成的构建目录；Ctrl+] 退出监视器）
idf.py -B build-s3 -p /dev/cu.usbmodem1101 flash monitor   # ESP32-S3
idf.py -B build-c3 -p /dev/ttyACM0       flash monitor     # ESP32-C3

# 方式 B：esptool 只更新 App —— 保留 NVS（鱼缸存档、WiFi 凭据、方向与场景）
python -m esptool --chip esp32s3 -p /dev/cu.usbmodem1101 -b 460800 \
    write_flash 0x10000 dist/prism-cube-esp32s3.bin

# 方式 C：合并镜像整片烧录（适合烧录器 / 恢复出厂）
python -m esptool --chip esp32s3 -p /dev/cu.usbmodem1101 -b 460800 \
    write_flash 0x0 dist/prism-cube-esp32s3-merged.bin
```

> **注意**：合并镜像从 `0x0` 连续写到 App 末尾，会连带擦除其中的 NVS 分区（鱼缸存档、WiFi 凭据、方向/场景设置全部回到出厂）。日常升级请用方式 A 或 B。  
> 串口号按系统替换：macOS `/dev/cu.usbmodem*`，Linux `/dev/ttyACM0`，Windows `COM4`。

不走脚本、只用原生 `idf.py` 也可以（默认目标 `esp32c3`，构建目录 `build/`）：

```bash
idf.py set-target esp32c3
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```

如果使用 **WSL 编译 + Windows 烧录**：`bash build.sh <你的Windows用户名>` 会把整片 4MB 合并镜像 `main.bin` 与 App 镜像 `prism-cube.bin` 输出到 Windows 桌面目录。

### 编译配置 · menuconfig

```bash
idf.py -B build-s3 menuconfig      # 进入 "Prism Cube Configuration"
```

| 选项 | 默认 | 说明 |
| :--- | :---: | :--- |
| `AF_DEBUG_SERIAL` | `y` | USB Serial/JTAG 日志与交互式串口 CLI；关闭后固件完全静默 |
| `AF_BLE_ENABLE` | `y` | NimBLE GATT 控制服务（小程序 / nRF Connect） |
| `AF_WIFI_ENABLE` | `n` | WiFi STA + Web API + 配网热点 + mDNS |
| `AF_WIFI_SSID` / `AF_WIFI_PASSWORD` | 空 | 仅当 NVS 中没有凭据时才使用的编译期回退值 |

`build_dual.sh` 为两种芯片分别使用 `sdkconfig.esp32s3` / `sdkconfig.esp32c3`（不纳入版本库），它们由 `sdkconfig.defaults` 与对应的 `sdkconfig.defaults.<target>` 生成。BLE 与 WiFi 模块关闭时是一组空操作桩，上层代码无需改动。

---

## 鱼种图鉴 · Species

概率为"随机加一条"时的单体权重（总和 100）。除固定形态的两种外，随机抽到的鱼其阶段另行抽取：幼鱼 25% / 成鱼 55% / 长老 20%，入缸后不再变化。

| ID | 物种 | 稀有度 | 概率 | 阶段 | 特征 |
| ---: | :--- | :---: | ---: | :--- | :--- |
| `0` | 棱镜荧光鱼 `GlowFish` | SSR | 2% | 固定形态 | 青蓝呼吸光环 |
| `11` | 金龙鱼 `DragonFish` | SSR | 2% | 固定形态 | 鎏金呼吸光环 |
| `8` | 河豚 `Puffer` | SR | 3% | 幼 / 成 / 长老 | 成鱼起周期鼓肚 |
| `9` | 深海灯笼鱼 `LanternFish` | SR | 3% | 幼 / 成 / 长老 | 暖光诱饵 |
| `10` | 三色锦鲤 `Koi` | SR | 3% | 幼 / 成 / 长老 | — |
| `12` | 海龟 `SeaTurtle` | SR | 2% | 幼 / 成 / 长老 | 慢速巡游 |
| `6` | 蓝吊鱼 `BlueTang` | R | 9% | 幼 / 成 / 长老 | — |
| `4` | 银翼飞鱼 `FlyingFish` | R | 8% | 幼 / 成 / 长老 | 上层展翼 |
| `7` | 神仙鱼 `Angelfish` | R | 8% | 幼 / 成 / 长老 | — |
| `1` | 金鱼 `Goldfish` | N | 17% | 幼 / 成 / 长老 | — |
| `5` | 孔雀鱼 `Guppy` | N | 16% | 幼 / 成 / 长老 | — |
| `2` | 小丑鱼 `Clownfish` | N | 14% | 幼 / 成 / 长老 | 依偎水草 |
| `3` | 翡翠鲈鱼 `Bass` | N | 13% | 幼 / 成 / 长老 | 抢食敏锐 |

出厂鱼缸：棱镜荧光鱼、金鱼、小丑鱼、翡翠鲈鱼（幼）、银翼飞鱼，共 5 条。权重与元数据定义在 [types.hpp](components/ascii_ocean/include/ascii_ocean/types.hpp)，小程序侧 [ble.js](miniprogram/utils/ble.js) 保持同一份数值。

---

## 控制方式 · Control

### USB 串口交互指令 · Serial Console

需开启 `CONFIG_AF_DEBUG_SERIAL=y`。连接板载 USB（115200）后直接输入指令，`help` 查看全部：

| 指令 | 作用 |
| :--- | :--- |
| `feed [x] [y]` | 投放 3 粒鱼粮 `*`；不带坐标则落在水面随机位置 |
| `poke [x] [y]` | 戳水，溅起水花并惊吓附近鱼群冲刺 |
| `trim [x] [y] [r]` | 修剪 `(x, y)` 附近半径 `r` 格内的水草（高度存 NVS） |
| `trimall [4..106]` | 全部水草剪到指定高度（格），默认 43 |
| `kelp [on\|off]` | 查看 / 开关水草自动生长（存 NVS） |
| `spawn <0..12> [1..3]` | 按物种与阶段加鱼（存 NVS）；阶段 `1=幼 2=成 3=长老` |
| `addfish` | 按稀有度随机抽一条鱼；鱼缸已满则挂起，等待 `swap` / `dropfish` |
| `fish` | 列出鱼群（`id` 为入缸序号） |
| `swap <id>` | 满缸确认替换：放生 `<id>`，放入挂起的新鱼 |
| `dropfish` | 放弃挂起的新鱼，鱼缸不变 |
| `release <id>` | 放生一条鱼 |
| `orient [0..7]` | 查看 / 切换屏幕方向（存 NVS） |
| `scene [ocean\|xmas\|bubu]` | 查看 / 切换场景（存 NVS） |
| `firework [x] [n]` | 在圣诞树场景发射 `n=1..5` 朵烟花 |
| `bubu [add <0..4>\|del <idx>\|mode <0..4>\|act <1..3>\|reset]` | 查看 / 管理卜卜乐园吉祥物列表、常驻模式（`0=自动 1=呼吸 2=摇晃 3=蹦跳 4=逐个巡演`，巡演为出厂默认）与一键互动触发（`1=呼吸 2=荧光棒打call 3=蹦跳`）；列表与模式存 NVS |
| `ble` | 显示 BLE 广播名、地址与连接状态 |
| `wifi` / `wifi <ssid> [pass]` / `wifi off` | 查看 / 设置 / 清除 WiFi 凭据（存 NVS，立即生效） |
| `ip` | 显示 Web 访问地址 |
| `pause` | 暂停 / 恢复仿真 |
| `reset` | 恢复出厂鱼缸并清除存档 |
| `stats` | 帧耗时、DMA 等待、实体数量、堆与栈余量 |

> `wifi` / `ip` 指令与 BLE 指令行为依赖对应模块已启用（见[编译配置](#编译配置--menuconfig)）；`spawn` 的物种编号见上方[鱼种图鉴](#鱼种图鉴--species)。

### BLE · 微信小程序

BLE 为外设角色，广播名 `Prism-Cube-XXXX`（后四位取自 MAC），断连后自动重新广播。**三个 GATT UUID 从 Prism-Fish 时代从未变化**，小程序同时兼容新旧广播名前缀（`Prism-Cube` / `Prism-Fish`）。

| 特征 | UUID | 属性 |
| :--- | :--- | :--- |
| Service | `41460001-6669-7368-626c-653030303031` | — |
| CMD | `41460002-6669-7368-626c-653030303031` | Write / Write Without Response |
| STATE | `41460003-6669-7368-626c-653030303031` | Read / Notify |

向 CMD 写入 UTF-8 JSON（也接受等价的纯文本简写，便于用 nRF Connect 之类的工具手测）：

| JSON 指令 | 纯文本 | 作用 |
| :--- | :--- | :--- |
| `{"cmd":"scene","scene":"ocean"}` | `ocean` / `xmas` / `bubu` | 切换场景 |
| `{"cmd":"bubu_add","kind":0..4}` | — | 添加吉祥物到列表（0粉 1红 2绿 3黄 4蓝，上限 5 位） |
| `{"cmd":"bubu_del","idx":0..4}` | — | 移除指定下标吉祥物（至少保留 1 位） |
| `{"cmd":"bubu_mode","mode":0..4}` | — | 设置常驻动作模式（0自动 1呼吸 2摇晃 3蹦跳 4逐个巡演【出厂默认】，存 NVS） |
| `{"cmd":"bubu_act","act":1..3}` | — | 一键触发高能互动（2荧光棒打call 3一起蹦跳） |
| `{"cmd":"bubu_reset"}` | — | 恢复默认 5 位全家福 |
| `{"cmd":"bubu"}` | `bubu` | 请求重发卜卜乐园配置 |
| `{"cmd":"feed","n":3,"x":-1,"y":18}` | `feed` | 投喂 `n=1..10` 粒；`x=-1` 为随机位置 |
| `{"cmd":"firework","n":1,"x":-1}` | `firework` | 发射 `n=1..5` 朵烟花 |
| `{"cmd":"add_fish"}` | `add_fish` | 抽鱼：不满直接入缸，已满则等确认 |
| `{"cmd":"kelp","growth":0}` | `kelp_on` / `kelp_off` | 水草自动生长开关 |
| `{"cmd":"ktrim","h":60}` | `ktrim` | 全部水草剪到 `h` 格（4..106，缺省 43） |
| `{"cmd":"fish_swap","old":3}` | — | 满缸确认替换：放生入缸序号 3 的鱼 |
| `{"cmd":"fish_drop"}` | — | 放弃挂起的新鱼 |
| `{"cmd":"fish"}` | `fish` | 请求重发鱼群列表 |
| `{"cmd":"status"}` | `status` | 请求立即推送一次状态 |

STATE 特征上会收到三种 JSON，按键名区分。**状态**每 2 秒推送一次，执行命令后最短 200 ms 即可推送：

```json
{"s":0,"f":5,"fd":3,"b":8,"p":4,"fw":0,"hp":180,"tk":1234,"as":0,"lf":0,"lr":0,"ls":2,"rp":0,"kg":1,"kh":42,"fm":8,"pd":0,"rc":0}
```

| 键 | 含义 | 键 | 含义 |
| :--- | :--- | :--- | :--- |
| `s` | 场景：0 鱼缸 / 1 圣诞树 / 2 卜卜乐园 | `tk` | 当前场景累计帧数 |
| `f` / `fd` | 鱼数 / 鱼粮粒数 | `as` | 抽鱼累计序号（每抽一次 +1） |
| `b` / `p` | 泡泡数 / 粒子数 | `lf` `lr` `ls` | 最近抽中的物种 / 稀有度 / 阶段 |
| `fw` | 活跃烟花数 | `rp` | 最近一次抽鱼是否发生了替换 |
| `hp` | 剩余堆内存（KB） | `kg` / `kh` | 水草自动生长开关 / 平均高度（格） |
| `fm` | 鱼缸容量 | `pd` / `rc` | 是否有新鱼待确认 / 建议放生的入缸序号 |

**鱼群列表**在连接后以及名单每次变化时额外推送一条（单独成条是因为 8 条鱼拼进状态 JSON 会超过 iPhone 协商到的 MTU）：

```json
{"fsh":[[1,0,2],[2,1,2],[3,2,2],[4,3,1],[5,4,2]]}
```

每个条目为 `[入缸序号, 物种编号, 阶段]`。入缸序号在设备重启后重新分配，每次连接应以新下发的列表为准。

**卜卜配置**在连接后以及列表 / 模式变化时额外推送一条：

```json
{"bb":{"m":0,"l":[0,1,2,3,4]}}
```

`m` 为动作模式（0..4，4 = 逐个巡演），`l` 为当前上场的吉祥物编号列表（0粉 1红 2绿 3黄 4蓝）。单独成条同样是为了避免撑爆 iPhone 单包 MTU。

**小程序**位于 [`miniprogram/`](miniprogram)，零依赖、无后端，手机 BLE 直连：

1. 用微信开发者工具「导入项目」选择 `miniprogram/` 目录。
2. 真机预览（BLE 需要在真实手机上运行，开发者工具模拟器不支持）。
3. 首页「搜索设备」→ 选择 `Prism-Cube-xxxx` 连接（旧 `Prism-Fish-xxxx` 设备同样可搜到）；成功连接过一次后，下次打开小程序可在「上次连接」卡片一键重连。

功能：场景切换、投喂（1~10 粒）、烟花连发、随机加一条（含稀有度与鱼种图鉴）、我的鱼群、满缸替换确认、水草修剪与自动生长、运行状态，以及卜卜乐园（场景切换、一键互动打 call / 蹦跳、5 种动作模式切换【逐个巡演为通栏特色卡片】、吉祥物列表管理与恢复全家福）。BLE 发送走串行 FIFO 队列（同一时刻只执行一条写入，消除并发冲突与按钮闪烁），扫描 15 秒自动停止省电，动作模式点击即时乐观高亮、由设备 Notify 校准。`miniprogram/images/fish/` 下的 `fish-<物种>-<阶段>.png` 由固件同款点阵与调色板导出；`miniprogram/images/bubu/bubu-0..4.png` 为 5 位卜卜的同款透明头像。

> "随机加一条"的 6 小时冷却由小程序实现（时间戳存在手机本地存储），固件本身不限制抽鱼频率，串口 `addfish` 没有冷却。

### WiFi · Web API

需开启 `CONFIG_AF_WIFI_ENABLE=y`。固件按以下顺序取 WiFi 凭据：NVS（串口 `wifi` 命令或网页 `POST /api/wifi` 写入）> menuconfig 编译期值 > 都没有则自动进入配网模式。

**配网模式**：设备开放热点 `Prism-Cube-Setup`，手机连上后自动弹出配网页（通配 DNS + 302 跳转，也可手动访问 `http://192.168.4.1`），扫描选择 SSID 并输入密码即可，无需接电脑或重烧固件。STA 连续失败 5 次（密码错误 / 路由器掉线）会自动重开配网热点。

联网后可通过 `http://<设备IP>` 或 mDNS 地址 `http://prism-cube.local` 访问，内置控制页可切换场景与投喂。所有接口允许跨域（CORS）：

| 接口 | 方法 | 说明 |
| :--- | :--- | :--- |
| `/` | GET | 控制页；配网模式下为配网页 |
| `/api/feed?x=&y=&count=1..10` | GET / POST | 投喂；`x` 缺省随机，`y` 缺省 18 |
| `/api/status` | GET | JSON：鱼 / 鱼粮 / 泡泡 / 粒子 / 帧数 / 堆 / IP / 联网状态 / 场景 |
| `/api/scene` | GET | 查询当前场景 `{"ok":true,"scene":"ocean"}` |
| `/api/scene?scene=ocean\|xmas` | POST | 切换场景 |
| `/api/wifi?ssid=&pass=` | POST | 修改 WiFi 凭据（URL 编码；校验 → 存 NVS → 立即连接） |
| `/api/scan` | GET | 配网模式下扫描附近 WiFi（按 RSSI 降序，最多 15 个） |

```bash
curl "http://prism-cube.local/api/status"
curl "http://prism-cube.local/api/feed?count=5"
curl -X POST "http://prism-cube.local/api/scene?scene=xmas"
```

---

## 项目结构 · Project Layout

```text
Prism-Cube/
├── components/
│   ├── af_display/            # 纯 C · ST7789V 240x240 条带 DMA 驱动
│   │   ├── include/
│   │   │   ├── af_board.h     # 引脚、分辨率与 8 档棱镜方向定义
│   │   │   └── af_display.h   # begin_frame / submit_strip / end_frame 接口
│   │   ├── af_display.c
│   │   ├── af_panel_st7789.c
│   │   └── af_panel_priv.h
│   ├── ascii_ocean/           # ★ 零 OS 依赖的纯 C++17 鱼缸引擎
│   │   ├── include/ascii_ocean/
│   │   │   ├── draw_5x7.hpp   # RGB565、Gamma-2.2 加法光晕混合、5x7 字库
│   │   │   ├── math.hpp       # 定点三角函数 / atan2 / XorShift32
│   │   │   ├── ocean_world.hpp
│   │   │   └── types.hpp      # 物种、稀有度、几何、脏区追踪
│   │   └── src/
│   │       ├── fish_sprites.cpp / .hpp   # 39 张点阵精灵数据
│   │       ├── fish_sprite_blit.cpp      # 摆尾剪切 / 镜像 / 眨眼 / 光环 blitter
│   │       ├── fish_renderer.cpp         # 物种调色板与鱼群绘制
│   │       ├── kelp_field.cpp            # 水草
│   │       └── ocean_world.cpp           # 仿真、抽鱼、脏条带渲染
│   ├── xmas_scene/            # 全息圣诞树场景（粒子螺旋树 / 雪花 / 烟花）
│   └── bubu_scene/            # ★ 卜卜乐园场景（5 位参数化吉祥物 / 逐个巡演 / 微表情 / 荧光棒）
├── main/
│   ├── main.cpp               # 30 FPS 场景主循环、NVS、串口 CLI
│   ├── af_ble.c / .h          # NimBLE GATT 服务与状态 Notify
│   ├── af_ble_cmd.c           # BLE 指令解析（手写扁平 JSON，零堆）
│   ├── af_ble_internal.h
│   ├── af_tank.cpp / .h       # 引擎 <-> 存档 <-> BLE 快照的数据桥梁
│   ├── af_tank_store.c / .h   # NVS 存档（鱼群名单、水草高度）
│   ├── af_wifi.c / .h         # WiFi STA / 配网热点 / mDNS / Web API
│   ├── af_portal.c / .h       # 配网页 + 通配 DNS（自动弹窗）
│   ├── Kconfig.projbuild
│   └── idf_component.yml      # espressif/mdns
├── miniprogram/               # 微信小程序（BLE 直连控制端）
├── docs/                      # 配图
├── partitions.csv             # 4MB：nvs / phy_init / factory (0x3F0000)
├── sdkconfig.defaults         # 通用配置（BLE 开、WiFi 关、USB Serial/JTAG 控制台）
├── sdkconfig.defaults.esp32s3 # ESP32-S3 目标覆盖
├── sdkconfig.defaults.esp32c3 # ESP32-C3 目标覆盖
├── build_dual.sh              # 双芯片构建 -> build-s3/ build-c3/ -> dist/
├── flash.sh                   # 一键自动识别芯片烧录脚本（免按键复位）
└── build.sh                   # WSL 构建并输出到 Windows 桌面
```

### 二次开发要点

- **单写者模型**：引擎只在主循环（`af_ocean` 任务）里被读写。BLE 与 Web 各自在自己的任务里解析请求，然后经命令队列交给主循环执行，最坏延迟一帧；状态由主循环每帧发布快照，其余任务只读。
- **S3 双核绑定**：渲染任务必须与 SPI2 中断运行在同一个核上，否则会触发 ESP-IDF v5.5 `spi_bus_lock` 的跨核丢唤醒竞态——画面永久定格且看门狗不会咬。`app_main` 通过 `af_display_get_isr_core()` 取核号并绑定任务；C3 为单核，天然无此问题。
- **提交失败保护**：`render_frame()` 在任一条带提交失败时立即返回 `false` 并保留脏区，主循环据此在下一帧强制整帧重画，避免画面从出错处永久定格。
- **NVS 写入频率**：只在鱼群名单或水草高度被用户改变时写存档；水草自然生长不落盘（重启后回到上次修剪时的高度）。

### 移植 `ascii_ocean` 到其他平台（STM32 / RP2040 / SDL / WebAssembly）

`components/ascii_ocean/` 不包含任何 ESP-IDF 或 RTOS 头文件，编译时禁用异常与 RTTI（`-fno-exceptions -fno-rtti`）。把 `include/` 加入头文件搜索路径并编译 `src/` 下的 5 个 `.cpp`，然后在宿主循环中调用 3 个函数即可接入任意 RGB565 屏幕或帧缓冲：

```cpp
#include "ascii_ocean/ocean_world.hpp"

static ascii_ocean::AsciiOceanWorld g_ocean;
static uint16_t s_strip_a[240 * 16];
static uint16_t s_strip_b[240 * 16];

// 1. 初始化（big_endian_rgb565: SPI 屏幕传 true，小端内存缓冲传 false）
g_ocean.init(ascii_ocean::BoardGeometry::default_240x240(), 0x12345678u, true);

// 2. 每帧（建议 30 FPS）推演并按脏条带渲染输出
g_ocean.step_frame();
g_ocean.render_frame(s_strip_a, s_strip_b, my_lcd_draw_rect_cb, nullptr);
```

`components/xmas_scene/` 与 `components/bubu_scene/` 同样只依赖 `ascii_ocean` 的公共头，`bubu_scene` 也是零 OS 依赖，移植方式相同。

---

## 实测资源占用 · Footprint

ESP-IDF `v5.5.4`，默认配置（串口 CLI 与 BLE 开启、WiFi 关闭），数据取自 `idf.py size` 对当前源码构建产物的统计：

| 指标 | ESP32-S3 | ESP32-C3 |
| :--- | ---: | ---: |
| **固件镜像体积** | `578.2 KB` | `594.9 KB` |
| **App 分区剩余**（`0x3F0000`） | `85.0%` | `85.0%` |
| `ascii_ocean` 鱼缸引擎 | `35.7 KB` | `38.5 KB` |
| `bubu_scene` 卜卜乐园场景 | `25.1 KB` | `28.8 KB` |
| `xmas_scene` 圣诞树场景 | `8.2 KB` | `9.3 KB` |
| `af_display` 显示驱动 | `3.5 KB` | `4.2 KB` |
| NimBLE 协议栈 | `156.1 KB` | `182.2 KB` |
| **`sizeof(AsciiOceanWorld)`** | `2,744 B` | `2,744 B` |
| **`sizeof(XmasScene)`** | `1,064 B` | `1,064 B` |
| **`sizeof(BubuScene)`** | `2,184 B` | `2,184 B` |
| 静态 RAM 占用（含放在 RAM 里的代码） | `106.5 KB`（31.2%） | `109.6 KB`（34.1%） |
| 剩余内部 RAM | `229.8 KB` | `206.8 KB` |

三个引擎都是全静态对象池，不含指针成员，体积与目标位宽无关：鱼缸为鱼 8 / 鱼粮 24 / 泡泡 32 / 粒子 32，圣诞树为雪花 30 / 烟花 6，卜卜乐园为巡演主角 + 吉祥物 5 / 荧光棒 6 / 背景星光 22 / 粒子 28（取消全屏表情底色缓存后，`sizeof(BubuScene)` 由 3,944 B 降至 2,184 B，省 1,760 B 静态 RAM）。

---

## License

本项目采用 **[MIT + NO CLAUDE License (`MITNC-1.0`)](LICENSE)**（`SPDX-License-Identifier: LicenseRef-MITNC-1.0`），源自 [the-shop/mitnc](https://github.com/the-shop/mitnc)：对除 Anthropic / Claude 及其关联方与系统（Excluded Party）之外的所有个人与实体授予标准 MIT 权限（包含自由使用、复制、修改、分发、商用与再许可），并对排除方明确保留一切权利（含文本与数据挖掘 TDM 权利）。

本项目原名 ASCII-Fish，在鱼群由字符画改为像素点阵后曾更名为 Prism-Fish，如今升级为 Prism-Cube。早期部分代码基于 [ByCoCandy/ASCII-Fish](https://github.com/ByCoCandy/ASCII-Fish)（MIT License）持续开发而来。为保证历史兼容，代码中的 `af_` 前缀、`ascii_ocean` 组件名、NVS 命名空间 `af_cfg` 与全部键名、三个 BLE GATT UUID 刻意沿用旧名，保证已有设备升级固件后存档不丢、旧小程序仍可连接（新小程序亦同时兼容旧 `Prism-Fish` 广播名）。欢迎 Fork、二次开发与移植到更多有趣的屏幕和棱镜硬件上。
