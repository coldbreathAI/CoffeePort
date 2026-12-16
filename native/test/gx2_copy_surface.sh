#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
WW=${WW:-"$(cd ../../../.. && pwd)/OunceWakerHD"}
cemu="$WW/runtime/third_party/cemu"
addr="$cemu/Cafe/HW/Latte/LatteAddrLib"
bin=$(mktemp)
trap 'rm -f "$bin"' EXIT
g++ -std=gnu++20 -O1 -fno-strict-aliasing -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -Isrc -Iinclude -Isrc/gx2 -I"$WW/runtime/third_party/deko3d/include" \
    -I"$cemu" -I"$cemu/Cafe" -I"$addr" -I"$WW/runtime/third_party/fmt/include" \
    -include "$cemu/cemu_shim.h" test/gx2_copy_surface.cpp src/gfx/deko/formats.cpp \
    "$cemu/gx2_surface_calc.cpp" "$addr/LatteAddrLib.cpp" "$addr/LatteAddrLib_Coord.cpp" -o "$bin"
"$bin"
