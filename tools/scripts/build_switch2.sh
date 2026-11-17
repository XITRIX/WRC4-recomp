#!/bin/bash
# Isolated Switch 2 build: libounce + OunceVK. No Switch 1 NVK SDK download.
set -euo pipefail
cd "$(dirname "$0")/../.."
ROOT=$PWD
MODE=${1:-all}
case "$MODE" in all|libraries|game|probe) ;; *) echo "Usage: $0 [all|libraries|game|probe]" >&2; exit 2 ;; esac
export DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}
export PATH="$DEVKITPRO/devkitA64/bin:$DEVKITPRO/tools/bin:$PATH"
TOOLCHAIN="$DEVKITPRO/libounce/cmake/Switch2.cmake"
[ -f "$TOOLCHAIN" ] || { echo "Install the ounce SDK in DEVKITPRO first" >&2; exit 1; }
JOBS=${WRC4_BUILD_JOBS:-4}
if [ "$MODE" != libraries ] && [ "$MODE" != probe ] && [ ! -f generated/sources.txt ]; then
    echo "Lift all WRC4 modules with tools/lift_game.py first; use probe mode without game data" >&2; exit 1
fi
if [ "$MODE" = all ] || [ "$MODE" = libraries ]; then
    bash tools/scripts/build_deps.sh switch2
    bash tools/scripts/prepare_sources.sh --dxvk-only
    python3 tools/scripts/prepare_switch_dxvk.py --switch2
    if [ -f build/dxvk/switch2/meson-private/coredata.dat ]; then RECONFIGURE=(--reconfigure); else RECONFIGURE=(); fi
    meson setup "${RECONFIGURE[@]}" build/dxvk/switch2 build/src/dxvk-switch2         --cross-file build/dxvk/switch2.cross --buildtype=release         -Denable_d3d9=true -Denable_dxgi=true -Denable_d3d11=true -Denable_d3d10=false -Denable_d3d8=false         -Dnative_sdl3=enabled -Dnative_sdl2=disabled -Dnative_glfw=disabled
    ninja -C build/dxvk/switch2 -j"$JOBS"
    python3 tools/scripts/prepare_switch_dxvk.py --switch2 --archive
fi
[ "$MODE" != libraries ] || exit 0
# The game consumes the WRC4 module lift. DX11 remains a native diagnostic only.
cmake --preset switch2 -DCMAKE_MAKE_PROGRAM="$(command -v ninja)"
if [ "$MODE" = probe ]; then
    cmake --build build/switch2 --target wrc4_dx11_probe_nro -j"$JOBS"
    python3 tools/scripts/package_switch2.py --probe --devkitpro "$DEVKITPRO"
else
    cmake --build --preset switch2 -j"$JOBS"
    python3 tools/scripts/package_switch2.py --devkitpro "$DEVKITPRO"
fi
