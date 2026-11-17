#!/usr/bin/env bash
# WRC4-owned media overlays with an existing read-only Switch2 SDL3 dependency prefix.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
export DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}
export DEVKITPRO=$(cd "$DEVKITPRO" && pwd -P)
BASE=${WRC4_SWITCH2_BASE_DEPS:?Set WRC4_SWITCH2_BASE_DEPS to an existing Switch2 SDL3 dependency prefix}
JOBS=${WRC4_BUILD_JOBS:-2}
[ "$JOBS" -le 2 ] || JOBS=2
SDL3_DIR="$BASE/lib/cmake/SDL3" \
WRC4_FAUDIO_PREFIX="$ROOT/build/deps/switch2-faudio" \
WRC4_FAUDIO_BUILD_DIR="$ROOT/build/deps/switch2-faudio-work" WRC4_JOBS="$JOBS" \
    "$ROOT/third_party/faudio/build_backend.sh" switch2
SOURCE=$ROOT/build/deps/src/ffmpeg-7.1.1
if [ ! -f "$SOURCE/configure" ]; then
    mkdir -p "$ROOT/build/deps/src"
    TEMP=$(mktemp -d "$ROOT/build/deps/src/ffmpeg-fetch.XXXXXX")
    trap 'rm -rf "$TEMP"' EXIT
    curl -fL https://ffmpeg.org/releases/ffmpeg-7.1.1.tar.xz -o "$TEMP/source.tar.xz"
    tar -xJf "$TEMP/source.tar.xz" -C "$TEMP"
    mv "$TEMP/ffmpeg-7.1.1" "$SOURCE"
    rm -rf "$TEMP"
    trap - EXIT
fi
PREFIX=$ROOT/build/deps/switch2-wmv
WORK=$ROOT/build/deps/switch2-wmv-work
mkdir -p "$PREFIX" "$WORK"
NX_ROOT=$DEVKITPRO/libounce
FLAGS="-D__SWITCH__ -D__SWITCH2__ -mcpu=cortex-a78c+crypto -mtp=soft -fPIE -ftls-model=local-exec -isystem $NX_ROOT/include"
LDFLAGS="-specs=$NX_ROOT/switch.specs -mcpu=cortex-a78c+crypto -mtp=soft -fPIE -L$NX_ROOT/lib"
ARGS=(--prefix="$PREFIX" --target-os=none --cross-prefix="$DEVKITPRO/devkitA64/bin/aarch64-none-elf-"
    --extra-cflags="$FLAGS" --extra-ldflags="$LDFLAGS" --extra-libs=-lnx
    --enable-cross-compile --arch=aarch64 --enable-static --disable-shared --enable-pic
    --disable-debug --disable-autodetect --disable-programs --disable-doc --disable-everything --disable-network
    --disable-avdevice --disable-avfilter --enable-swscale --enable-swresample
    --enable-decoder=bink,binkaudio_rdft,binkaudio_dct,wmv1,wmv2,wmv3,vc1,wmav1,wmav2,wmapro
    --enable-demuxer=bink,asf --enable-protocol=file)
STAMP=$(printf '%s\n' "${ARGS[@]}" | shasum -a 256 | cut -d' ' -f1)
if [ "$(cat "$WORK/.wrc4-config" 2>/dev/null)" != "$STAMP" ]; then
    (cd "$WORK" && "$SOURCE/configure" "${ARGS[@]}")
    printf '%s\n' "$STAMP" > "$WORK/.wrc4-config"
fi
make -C "$WORK" -j"$JOBS" install
mkdir -p "$ROOT/build/deps/switch2/share/licenses" "$PREFIX/share/licenses" "$ROOT/build/deps/switch2-faudio/share/licenses"
cp "$ROOT/third_party/faudio/LICENSE" "$ROOT/build/deps/switch2-faudio/share/licenses/FAudio-LICENSE"
cp "$SOURCE/COPYING.LGPLv2.1" "$PREFIX/share/licenses/FFmpeg-LGPLv2.1"
cp "$ROOT/third_party/faudio/LICENSE" "$ROOT/build/deps/switch2/share/licenses/FAudio-LICENSE"
cp "$SOURCE/COPYING.LGPLv2.1" "$ROOT/build/deps/switch2/share/licenses/FFmpeg-LGPLv2.1"
# Existing dependency caches can keep their public source notices adjacent to
# the install prefix, as build_deps.sh does. No binaries/assets are copied.
python3 - "$BASE" "$ROOT/build/deps/switch2/share/licenses" <<'PY_LICENSE'
from pathlib import Path
import shutil,sys
base,out=map(Path,sys.argv[1:])
source=base.parent/'src'
for name,path in {
 'SDL3-LICENSE.txt':source/'SDL3-3.4.18/LICENSE.txt',
 'OpenAL-COPYING':source/'openal-soft-1.25.2/COPYING',
 'Ogg-COPYING':source/'libogg-1.3.5/COPYING',
 'Vorbis-COPYING':source/'libvorbis-1.3.7/COPYING',
}.items():
 if path.is_file(): shutil.copyfile(path,out/name)
PY_LICENSE
echo "Switch2 media: $PREFIX and $ROOT/build/deps/switch2-faudio"
