#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Build SMKOrgan (Giubiasco) native .fwsc firmware for M-VAVE SMK-37 Pro in WSL2 / Linux.
set -euo pipefail
cd "$(dirname "$0")/.."

if [ ! -x "$HOME/.jieli/toolchain/pi32v2/bin/clang" ]; then
    echo "Downloading JieLi pi32v2 Linux toolchain into ~/.jieli ..."
    sh tools/get_toolchain.sh "$HOME/.jieli"
fi

SDK="$HOME/fw-AC79_AIoT_SDK"
if [ ! -f "$SDK/cpu/wl82/tools/uboot.boot" ] || \
   [ ! -f "$SDK/cpu/wl82/tools/cfg_tool.bin" ] || \
   [ ! -f "$SDK/cpu/wl82/tools/cfg/eq_cfg_hw.bin" ]; then
    echo "Fetching 3 Apache-2.0 boot/config blobs from Jieli-Tech/fw-AC79_AIoT_SDK V1.2.1 ..."
    mkdir -p "$SDK/cpu/wl82/tools/cfg"
    BASE="https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK/raw/AC79NN_SDK_V1.2.1_2023-12-13"
    curl -fL --retry 3 "$BASE/cpu/wl82/tools/uboot.boot" -o "$SDK/cpu/wl82/tools/uboot.boot"
    curl -fL --retry 3 "$BASE/cpu/wl82/tools/cfg_tool.bin" -o "$SDK/cpu/wl82/tools/cfg_tool.bin"
    curl -fL --retry 3 "$BASE/cpu/wl82/tools/cfg/eq_cfg_hw.bin" -o "$SDK/cpu/wl82/tools/cfg/eq_cfg_hw.bin"
fi

export JIELI_TOOLCHAIN="$HOME/.jieli/toolchain"
export AC79_SDK="$SDK"
export BOARD=smk37
if [ -f "build/gen/ui_fonts.h" ] && ! python3 -c "import PIL" 2>/dev/null; then
    export SKIP_GEN=1
fi

python3 tools/build.py --board smk37 "$@"
