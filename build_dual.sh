#!/usr/bin/env bash
# Build firmware for BOTH ESP32-S3 and ESP32-C3 SuperMini in isolated directories.
# Usage:
#   ./build_dual.sh        # build both
#   ./build_dual.sh s3     # build ESP32-S3 only
#   ./build_dual.sh c3     # build ESP32-C3 SuperMini only
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

MODE="${1:-all}"
DIST_DIR="$SCRIPT_DIR/dist"
mkdir -p "$DIST_DIR"

if ! command -v idf.py >/dev/null 2>&1; then
    if [ -f "$HOME/esp/esp-idf/export.sh" ]; then
        # shellcheck disable=SC1091
        source "$HOME/esp/esp-idf/export.sh" >/dev/null
    else
        echo "[ERROR] idf.py not found and ~/esp/esp-idf/export.sh missing." >&2
        exit 1
    fi
fi

build_one() {
    local target="$1"
    local build_dir="$2"
    local cfg_file="$3"
    local defaults="sdkconfig.defaults;sdkconfig.defaults.${target}"
    local out_prefix="$DIST_DIR/ascii-fish-${target}"

    echo ""
    echo "=========================================="
    echo " Building ${target} -> ${build_dir}"
    echo "=========================================="

    idf.py -B "$build_dir" \
        -D IDF_TARGET="$target" \
        -D SDKCONFIG="$cfg_file" \
        -D SDKCONFIG_DEFAULTS="$defaults" \
        build

    idf.py -B "$build_dir" \
        -D IDF_TARGET="$target" \
        -D SDKCONFIG="$cfg_file" \
        -D SDKCONFIG_DEFAULTS="$defaults" \
        merge-bin -o "${out_prefix}-merged.bin"

    cp "$build_dir/ascii-fish.bin" "${out_prefix}.bin"
    echo "[OK] ${out_prefix}.bin"
    echo "[OK] ${out_prefix}-merged.bin"
}

case "$MODE" in
    s3|esp32s3)
        build_one "esp32s3" "build-s3" "sdkconfig.esp32s3"
        ;;
    c3|esp32c3)
        build_one "esp32c3" "build-c3" "sdkconfig.esp32c3"
        ;;
    all)
        build_one "esp32s3" "build-s3" "sdkconfig.esp32s3"
        build_one "esp32c3" "build-c3" "sdkconfig.esp32c3"
        ;;
    *)
        echo "Usage: $0 [all|s3|c3]" >&2
        exit 1
        ;;
esac

echo ""
ls -lh "$DIST_DIR"/*.bin
