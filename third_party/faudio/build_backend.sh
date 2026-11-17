#!/usr/bin/env bash
# Pinned static FAudio/FACT + SDL3, isolated per target like build_deps.sh.
# Usage: build_backend.sh [macos|iphoneos|iphonesimulator|switch|switch2] [CMake args...]
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
platform=${1:-macos}
if [[ $# -gt 0 ]]; then shift; fi
commit=0c423758079863fc3044ba26dd00fc89c41f469e
sha256=1fc6b6827a5c5cc4050136dcccd45ec2e3f3695de1704553cef3178082fcc4d1
source_root="$root/build/deps/src"
archive="$source_root/faudio-$commit.tar.gz"
source_dir="$source_root/FAudio-$commit"
build_dir=${WRC4_FAUDIO_BUILD_DIR:-"$root/build/deps/$platform-work/faudio"}
prefix=${WRC4_FAUDIO_PREFIX:-"$root/build/deps/$platform"}
sdl_dir=${SDL3_DIR:-"$prefix/lib/cmake/SDL3"}
case "$platform" in
    macos) sdk=macosx; platform_args=(-DCMAKE_OSX_DEPLOYMENT_TARGET=12.0) ;;
    iphoneos) sdk=iphoneos; platform_args=(-DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_DEPLOYMENT_TARGET=16.0) ;;
    iphonesimulator) sdk=iphonesimulator; platform_args=(-DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_DEPLOYMENT_TARGET=16.0) ;;
    switch|switch2)
        sdk=
        export DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}
        toolchain="$DEVKITPRO/cmake/Switch.cmake"
        if [[ "$platform" = switch2 ]]; then toolchain="$DEVKITPRO/libounce/cmake/Switch2.cmake"; fi
        if [[ ! -f "$toolchain" ]]; then echo "Missing $platform SDK CMake toolchain: $toolchain" >&2; exit 1; fi
        platform_args=(-DCMAKE_TOOLCHAIN_FILE="$toolchain") ;;
    *) echo "Unknown FAudio platform: $platform" >&2; exit 1 ;;
esac
if [[ ! -f "$sdl_dir/SDL3Config.cmake" ]]; then
    echo "Set SDL3_DIR to this platform's static SDL3 CMake package: $sdl_dir" >&2
    exit 1
fi
if [[ -n "$sdk" ]]; then
    sysroot=$(xcrun --sdk "$sdk" --show-sdk-path)
    platform_args+=(-DCMAKE_OSX_SYSROOT="$sysroot" -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_FIND_FRAMEWORK=LAST)
fi
mkdir -p "$source_root"
until mkdir "$source_root/faudio-fetch.lock" 2>/dev/null; do sleep 2; done
trap 'rmdir "$source_root/faudio-fetch.lock" 2>/dev/null || true' EXIT
if [[ ! -f "$archive" ]]; then
    curl --fail --location "https://codeload.github.com/FNA-XNA/FAudio/tar.gz/$commit" -o "$archive.tmp"
    python3 - "$archive.tmp" "$sha256" <<'PY'
import hashlib, sys
from pathlib import Path
if hashlib.sha256(Path(sys.argv[1]).read_bytes()).hexdigest() != sys.argv[2]:
    raise SystemExit('FAudio source archive SHA-256 mismatch')
PY
    mv "$archive.tmp" "$archive"
fi
python3 - "$archive" "$sha256" <<'PY'
import hashlib, sys
from pathlib import Path
if hashlib.sha256(Path(sys.argv[1]).read_bytes()).hexdigest() != sys.argv[2]:
    raise SystemExit('FAudio source archive SHA-256 mismatch')
PY
if [[ ! -d "$source_dir" ]]; then tar -xzf "$archive" -C "$source_root"; fi
# Upstream forces macOS 10.9 even for a caller-selected Apple deployment target.
# Respect the requested target for macOS/iOS cross builds; no DSP/audio changes.
python3 - "$source_dir/CMakeLists.txt" <<'PY'
from pathlib import Path
import sys
p = Path(sys.argv[1])
text = p.read_text()
old = '\tset(CMAKE_OSX_DEPLOYMENT_TARGET 10.9)'
new = '\tif(NOT CMAKE_OSX_DEPLOYMENT_TARGET)\n\t\tset(CMAKE_OSX_DEPLOYMENT_TARGET 10.9)\n\tendif() # WRC4: respect caller deployment target'
if new not in text:
    if old not in text:
        raise SystemExit('FAudio deployment patch does not match pinned source')
    p.write_text(text.replace(old, new, 1))
PY
python3 "$root/third_party/faudio/patch_fact_routing.py" "$source_dir"
rmdir "$source_root/faudio-fetch.lock"
trap - EXIT
cmake -S "$source_dir" -B "$build_dir" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DBUILD_SDL3=ON \
    -DXNASONG=OFF -DBUILD_TESTS=OFF -DBUILD_UTILS=OFF -DLOG_ASSERTIONS=ON \
    "${platform_args[@]}" -DCMAKE_INSTALL_PREFIX="$prefix" \
    -DCMAKE_PREFIX_PATH="$prefix" -DCMAKE_FIND_ROOT_PATH="$prefix" \
    -DCMAKE_IGNORE_PREFIX_PATH='/opt/homebrew;/usr/local' \
    -DSDL3_DIR="$sdl_dir" "$@"
cmake --build "$build_dir" --target install -j"${WRC4_JOBS:-${WRC4_BUILD_JOBS:-2}}"
