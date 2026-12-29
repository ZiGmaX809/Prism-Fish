#!/usr/bin/env bash
# 一键烧录脚本：自动检测串口 + 自动识别 ESP32-C3 / ESP32-S3 + 烧录最新 prism-cube 固件
#
# 用法：
#   ./flash.sh                  # 自动识别芯片并烧录 App（0x10000，保留 NVS 鱼缸/卜卜/方向存档）
#   ./flash.sh -b | --build     # 先编译对应芯片，再烧录
#   ./flash.sh -m | --merged    # 整片烧录合并镜像（0x0，会清空 NVS 回到出厂设置）
#   ./flash.sh -M | --monitor   # 烧录完成后打开串口监视器（Ctrl+] 退出）
#   ./flash.sh -p <串口>        # 手动指定串口，例如 -p /dev/cu.usbmodem101
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

PORT=""
DO_BUILD=0
DO_MERGED=0
DO_MONITOR=0
BAUD=460800

usage() {
    cat <<'EOF'
用法: ./flash.sh [选项]
  -b, --build     烧录前先重新编译对应芯片固件
  -m, --merged    整片烧录 merged.bin (0x0，会擦除 NVS 存档)
  -M, --monitor   烧录后打开串口监视器 (Ctrl+] 退出)
  -p, --port PORT 指定串口 (默认自动检测)
  -h, --help      显示帮助
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        -b|--build)   DO_BUILD=1; shift ;;
        -m|--merged)  DO_MERGED=1; shift ;;
        -M|--monitor) DO_MONITOR=1; shift ;;
        -p|--port)    PORT="${2:-}"; shift 2 ;;
        -h|--help)    usage; exit 0 ;;
        *)            echo "[ERROR] 未知参数: $1" >&2; usage; exit 1 ;;
    esac
done

# 1. 优先复用 ESP-IDF 虚拟环境中的 python（秒启动，无需每次重跑 export.sh）
ESP_PY=""
for py in "$HOME"/.espressif/python_env/idf*_env/bin/python; do
    if [ -x "$py" ]; then
        ESP_PY="$py"
        break
    fi
done

if [ -z "$ESP_PY" ]; then
    if ! command -v esptool.py >/dev/null 2>&1; then
        if [ -f "$HOME/esp/esp-idf/export.sh" ]; then
            # shellcheck disable=SC1091
            source "$HOME/esp/esp-idf/export.sh" >/dev/null
        else
            echo "[ERROR] 未找到 esptool，且 ~/esp/esp-idf/export.sh 不存在" >&2
            exit 1
        fi
    fi
    ESP_PY="python"
fi

# 2. 自动检测串口
if [ -z "$PORT" ]; then
    CANDIDATES=()
    for pattern in \
        /dev/cu.usbmodem* \
        /dev/cu.usbserial* \
        /dev/cu.wchusbserial* \
        /dev/cu.SLAB_USBtoUART* \
        /dev/ttyACM* \
        /dev/ttyUSB*; do
        for dev in $pattern; do
            if [ -e "$dev" ]; then
                CANDIDATES+=("$dev")
            fi
        done
    done

    if [ "${#CANDIDATES[@]}" -eq 0 ]; then
        echo "[ERROR] 未检测到 ESP32 串口设备，请确认 USB 数据线已连接" >&2
        exit 1
    elif [ "${#CANDIDATES[@]}" -gt 1 ]; then
        echo "[WARN] 检测到多个串口，默认使用第一个: ${CANDIDATES[0]}"
        echo "       全部串口: ${CANDIDATES[*]}（可用 -p 指定）"
    fi
    PORT="${CANDIDATES[0]}"
fi

echo "==> 串口: $PORT"

# 3. 自动探测芯片型号（ESP32-C3 / ESP32-S3）：优先 usb_reset 实现原生 USB-JTAG 免按键自动复位
RESET_MODE="usb_reset"
CHIP_INFO="$("$ESP_PY" -m esptool --port "$PORT" --before usb_reset --connect-attempts 3 chip_id 2>&1 || true)"
if ! echo "$CHIP_INFO" | grep -qiE "ESP32-C3|ESP32-S3"; then
    RESET_MODE="default_reset"
    CHIP_INFO="$("$ESP_PY" -m esptool --port "$PORT" --before default_reset --connect-attempts 3 chip_id 2>&1 || true)"
fi

TARGET=""
SHORT_TARGET=""
if echo "$CHIP_INFO" | grep -qi "ESP32-C3"; then
    TARGET="esp32c3"
    SHORT_TARGET="c3"
elif echo "$CHIP_INFO" | grep -qi "ESP32-S3"; then
    TARGET="esp32s3"
    SHORT_TARGET="s3"
else
    echo "[ERROR] 连接芯片失败（USB 串口无响应，可能 USB 线接触不良或端点挂起）" >&2
    echo "👉 请重新拔插一下 USB 线（或换一根带数据的 USB-C 线），无需按键，然后重跑 ./flash.sh" >&2
    exit 1
fi

echo "==> 芯片: $TARGET (reset=$RESET_MODE)"

# 4. 可选：先编译
BIN_APP="$SCRIPT_DIR/dist/prism-cube-${TARGET}.bin"
BIN_MERGED="$SCRIPT_DIR/dist/prism-cube-${TARGET}-merged.bin"

if [ "$DO_BUILD" -eq 1 ] || [ ! -f "$BIN_APP" ]; then
    echo "==> 编译 ${TARGET} 固件..."
    "$SCRIPT_DIR/build_dual.sh" "$SHORT_TARGET"
fi

# 5. 烧录（免按键自动复位）
if [ "$DO_MERGED" -eq 1 ]; then
    if [ ! -f "$BIN_MERGED" ]; then
        echo "[ERROR] 找不到合并镜像: $BIN_MERGED" >&2
        exit 1
    fi
    echo "==> 整片烧录 (0x0, 清空 NVS): $BIN_MERGED"
    "$ESP_PY" -m esptool --chip "$TARGET" -p "$PORT" -b "$BAUD" \
        --before "$RESET_MODE" --after hard_reset \
        write_flash --flash_mode dio --flash_size 4MB --flash_freq 80m \
        0x0 "$BIN_MERGED"
else
    echo "==> 增量烧录 App (0x10000, 保留 NVS 存档): $BIN_APP"
    "$ESP_PY" -m esptool --chip "$TARGET" -p "$PORT" -b "$BAUD" \
        --before "$RESET_MODE" --after hard_reset \
        write_flash --flash_mode dio --flash_size 4MB --flash_freq 80m \
        0x10000 "$BIN_APP"
fi

echo "[OK] 烧录完成！设备已重启运行最新 prism-cube (${TARGET}) 固件。"

# 6. 可选：打开串口监视器
if [ "$DO_MONITOR" -eq 1 ]; then
    echo "==> 打开串口监视器 (Ctrl+] 退出)..."
    if ! command -v idf.py >/dev/null 2>&1 && [ -f "$HOME/esp/esp-idf/export.sh" ]; then
        # shellcheck disable=SC1091
        source "$HOME/esp/esp-idf/export.sh" >/dev/null
    fi
    idf.py -B "build-${SHORT_TARGET}" -p "$PORT" monitor
fi
