#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Build the SMKOrgan (Giubiasco) interactive SMK-37 Pro WebAssembly simulator on Linux / macOS / WSL2.
set -euo pipefail
cd "$(dirname "$0")/.."

OUT="${OUT:-build/emu}"
if [ ! -f "firmware/src/giubiasco_tables.h" ]; then
    python3 tools/extract_giubiasco.py
fi
if [ ! -f "build/gen/felucca_tables.h" ] || [ ! -f "build/gen/ui_fonts.h" ]; then
    mkdir -p build/gen
    python3 tools/gen_aa_font.py build/gen/ui_fonts.h --preset inter-tight
    python3 tools/gen_aa_icons.py build/gen/ui_icons.h
    python3 tools/gen_aa_keycaps.py build/gen/ui_keycaps.h
    python3 tools/gen_ui_palettes.py build/gen/ui_palettes.h
    python3 tools/gen_tables.py build/gen/felucca_tables.h
fi

mkdir -p "$OUT/fonts"
VER="$(sed -n 's/^#define ORGANVAVE_VERSION "\([^"]*\)".*/\1/p' firmware/src/core.h | head -n 1)"

if command -v emcc >/dev/null 2>&1; then
    emcc -O2 -ffp-contract=off -std=gnu99 -Wall -Wno-unused-function -Wno-unused-variable -Wno-unused-parameter \
        -DBOARD_SMK37=1 -Ibuild/gen -Ifirmware/src -Iweb/emu/wasi_shim \
        -sSTANDALONE_WASM=1 -sPURE_WASI=0 --no-entry \
        -sINITIAL_MEMORY=33554432 -sSTACK_SIZE=1048576 -Wl,--export-dynamic \
        web/emu/felucca_web.c -o "$OUT/felucca.wasm"
elif [ -n "${WASI_SDK:-}" ]; then
    "$WASI_SDK/bin/clang" --sysroot="$WASI_SDK/share/wasi-sysroot" --target=wasm32-wasi -mexec-model=reactor \
        -O2 -ffp-contract=off -std=gnu99 -w -DBOARD_SMK37=1 \
        -Ibuild/gen -Ifirmware/src -Iweb/emu/wasi_shim \
        -Wl,--export-dynamic -Wl,-z,stack-size=1048576 -Wl,--initial-memory=33554432 \
        web/emu/felucca_web.c -o "$OUT/felucca.wasm" -lm
else
    echo "error: install Emscripten (emcc) or set WASI_SDK=/path/to/wasi-sdk" >&2
    exit 1
fi

sed -e "s/@VERSION@/SMKOrgan $VER/g" -e "s/@PREVIEW@//g" web/emu/smk/index.html > "$OUT/index.html"
cp web/emu/smk/worklet.js "$OUT/"
cp web/emu/fonts/DotGothic16-subset.woff web/emu/fonts/OFL.txt "$OUT/fonts/"
echo "OK: $OUT/felucca.wasm ($(wc -c < "$OUT/felucca.wasm" | tr -d ' ') B) — run: python3 -m http.server -d $OUT 8790"
