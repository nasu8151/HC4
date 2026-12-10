#!/usr/bin/env bash
# CPU コアの Verilog を Verilator で C++ 化し、hc4emu.cpp とリンクしてエミュレータを作る。
#
#   ./build.sh            # hc4emu と hc4xremu の両方をビルド
#   ./build.sh hc4        # hc4emu   (../hc4_onefile.v)
#   ./build.sh xr         # hc4xremu (../hc4xr.v)
#   ./build.sh clean      # 生成物を削除
#
# 環境変数で上書き可: VERILATOR_BIN, VERILATOR_ROOT, CXX, CXXFLAGS, LDFLAGS
set -euo pipefail
cd "$(dirname "$0")"

OBJ=obj_dir

case "${1:-all}" in
    clean)
        rm -rf "$OBJ" hc4emu hc4emu.exe hc4xremu hc4xremu.exe
        exit 0 ;;
    all)    TARGETS=(hc4 xr) ;;
    hc4|xr) TARGETS=("$1") ;;
    *)
        echo "usage: $0 [hc4|xr|clean]" >&2
        exit 2 ;;
esac

# Windows の MSYS2 版 verilator は perl ラッパーが Git Bash の perl では動かないため、
# verilator_bin を直接呼ぶ (Linux でも同じ方法で動く)。
VERILATOR_BIN=${VERILATOR_BIN:-$(command -v verilator_bin || true)}
if [[ -z "$VERILATOR_BIN" ]]; then
    echo "verilator_bin が見つかりません。VERILATOR_BIN を設定してください" >&2
    exit 1
fi
if [[ -z "${VERILATOR_ROOT:-}" ]]; then
    for d in "$(dirname "$VERILATOR_BIN")/../share/verilator" "$(dirname "$VERILATOR_BIN")/.."; do
        if [[ -f "$d/include/verilated.h" ]]; then VERILATOR_ROOT=$(cd "$d" && pwd); break; fi
    done
fi
if [[ -z "${VERILATOR_ROOT:-}" ]]; then
    echo "VERILATOR_ROOT が特定できません。環境変数で指定してください" >&2
    exit 1
fi
# ネイティブ Windows の verilator_bin / g++ には C:/... 形式で渡す
if command -v cygpath >/dev/null 2>&1; then VERILATOR_ROOT=$(cygpath -m "$VERILATOR_ROOT"); fi
export VERILATOR_ROOT

CXX=${CXX:-g++}
CXXFLAGS=${CXXFLAGS:--O2}
LDFLAGS=${LDFLAGS:-}
INC="$VERILATOR_ROOT/include"
# Windows: PATH 上に別系統 (msvcrt/ucrt) の libstdc++-6.dll が混在していると起動時に
# 取り違えて落ちるので、ランタイムを静的リンクして単体で動く exe にする
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) LDFLAGS="-static $LDFLAGS" ;; esac

build() {
    local top=$1 src=$2 exe=$3 def=$4
    shift 4
    local mdir="$OBJ/$top"

    echo "== verilate ($src)"
    # --pins-inout-enables : inout data_bus を data_bus(入力) / data_bus__out / data_bus__en に分ける
    # --public-flat-rw     : C++ から rom[] やフラグを直接読み書きする
    # 残りの -Wno-*        : Verilog 側由来の既知の警告 (動作には影響しない)
    mkdir -p "$mdir"
    "$VERILATOR_BIN" --cc --trace --top-module "$top" --Mdir "$mdir" \
        --pins-inout-enables --public-flat-rw \
        "$@" "$src"

    echo "== compile ($exe)"
    "$CXX" -std=c++17 $CXXFLAGS $LDFLAGS -DVL_USER_WARN $def \
        -I"$mdir" -I"$INC" -I"$INC/vltstd" \
        -Wno-unused-parameter -Wno-attributes \
        hc4emu.cpp "$mdir"/V${top}*.cpp \
        "$INC/verilated.cpp" "$INC/verilated_threads.cpp" "$INC/verilated_vcd_c.cpp" \
        -o "$exe"

    [[ -f "$exe.exe" ]] && exe="$exe.exe"
    echo "== done: $(pwd)/$exe"
}

for t in "${TARGETS[@]}"; do
    case "$t" in
        hc4) build hc4   ../hc4_onefile.v hc4emu   -DHC4_MODEL_HC4 -Wno-IMPLICIT -Wno-LATCH ;;
        xr)  build hc4xr ../hc4xr.v       hc4xremu -DHC4_MODEL_XR  -Wno-WIDTH -Wno-LATCH ;;
    esac
done
