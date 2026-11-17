#!/bin/bash
# Isolated Switch 2 build: libounce + OunceVK. No Switch 1 NVK SDK download.
set -euo pipefail
cd "$(dirname "$0")/../.."
ROOT=$PWD
export CCACHE_DIR=${CCACHE_DIR:-$ROOT/build/ccache-switch2}
MODE=${1:-all}
case "$MODE" in all|libraries|game|probe) ;; *) echo "Usage: $0 [all|libraries|game|probe]" >&2; exit 2 ;; esac
export DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}
export PATH="$DEVKITPRO/devkitA64/bin:$DEVKITPRO/tools/bin:$PATH"
TOOLCHAIN="$DEVKITPRO/libounce/cmake/Switch2.cmake"
[ -f "$TOOLCHAIN" ] || { echo "Install the ounce SDK in DEVKITPRO first" >&2; exit 1; }
JOBS=${WRC4_BUILD_JOBS:-2}
[ "$JOBS" -le 2 ] || JOBS=2
export WRC4_BUILD_JOBS="$JOBS" CMAKE_BUILD_PARALLEL_LEVEL="$JOBS"
BUILD_DIR=${WRC4_SWITCH2_BUILD_DIR:-$ROOT/build/switch2}
BASE_DEPS=${WRC4_SWITCH2_BASE_DEPS:-$ROOT/build/deps/switch2}
DX11=false
if [ "${WRC4_SWITCH2_DX11_DIAGNOSTIC:-0}" = 1 ]; then DX11=true; fi
if [ "$MODE" = probe ] && [ "$DX11" != true ]; then
    echo "Build libraries with WRC4_SWITCH2_DX11_DIAGNOSTIC=1 before the separate probe" >&2
    exit 2
fi
MEDIA_ARGS=()
if [ -n "${WRC4_SWITCH2_BASE_DEPS:-}" ]; then
    MEDIA_ARGS=(-DWRC4_DEPS_DIR="$BASE_DEPS" -DWRC4_FFMPEG_DIR="$ROOT/build/deps/switch2-wmv"
        -DWRC4_FAUDIO_DIR="$ROOT/build/deps/switch2-faudio"
        -DFAudio_DIR="$ROOT/build/deps/switch2-faudio/lib/cmake/FAudio")
fi
if [ "$MODE" != libraries ] && [ "$MODE" != probe ] && [ ! -f generated/sources.txt ]; then
    echo "Lift all WRC4 modules with tools/lift_game.py first; use probe mode without game data" >&2; exit 1
fi
if [ "$MODE" = all ] || [ "$MODE" = libraries ]; then
    if [ -n "${WRC4_SWITCH2_BASE_DEPS:-}" ]; then
        bash tools/scripts/build_switch2_media.sh
    else
        bash tools/scripts/build_deps.sh switch2
    fi
    bash tools/scripts/prepare_sources.sh --dxvk-only
    WRC4_DEPS_PREFIX="$BASE_DEPS" python3 tools/scripts/prepare_switch_dxvk.py --switch2
    if [ -f build/dxvk/switch2/meson-private/coredata.dat ]; then RECONFIGURE=(--reconfigure); else RECONFIGURE=(); fi
    meson setup "${RECONFIGURE[@]}" build/dxvk/switch2 build/src/dxvk-switch2         --cross-file build/dxvk/switch2.cross --buildtype=release         -Denable_d3d9=true -Denable_dxgi="$DX11" -Denable_d3d11="$DX11" -Denable_d3d10=false -Denable_d3d8=false         -Dnative_sdl3=enabled -Dnative_sdl2=disabled -Dnative_glfw=disabled
    ninja -C build/dxvk/switch2 -j"$JOBS"
    python3 tools/scripts/prepare_switch_dxvk.py --switch2 --archive
fi
[ "$MODE" != libraries ] || exit 0
# The game consumes the WRC4 module lift. DX11 remains a native diagnostic only.
if [ "$MODE" != probe ]; then
    python3 tools/scripts/prepare_borealis.py
fi
cmake --preset switch2 -B "$BUILD_DIR" -DCMAKE_MAKE_PROGRAM="$(command -v ninja)" \
    -DWRC4_GENERATED_OPT_LEVEL=2 -DWRC4_INLINE_GUEST_MEMORY=ON \
    -DWRC4_GENERATED_ARCHIVE= -DWRC4_SWITCH_GENERATED_ARCHIVE= "${MEDIA_ARGS[@]}"
if [ "$MODE" = probe ]; then
    cmake --build "$BUILD_DIR" --target wrc4_dx11_probe_nro -j"$JOBS"
    python3 tools/scripts/package_switch2.py --probe --devkitpro "$DEVKITPRO" --build-dir "$BUILD_DIR"
else
    cmake --build "$BUILD_DIR" --target wrc4_nro -j"$JOBS"
    python3 tools/scripts/package_switch2.py --devkitpro "$DEVKITPRO" --build-dir "$BUILD_DIR"
fi
