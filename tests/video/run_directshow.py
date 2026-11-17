#!/usr/bin/env python3
"""Build and run real WMV graph-to-guest-sink playback with isolated FFmpeg.

The optional first argument chooses an FFmpeg installation prefix. Original
media is read in place; decoded output stays beneath ignored build/video-tests.
"""
from pathlib import Path
import os
import shlex
import shutil
import subprocess
import sys
root=Path(__file__).resolve().parents[2]
prefix=Path(sys.argv[1]) if len(sys.argv)>1 else root/'build/deps/macos-wmv'
sdl=Path(os.environ.get('WRC4_SDL_PREFIX',str(root.parent/'Dirt2/build/deps/macos')))
env=dict(os.environ,PKG_CONFIG_LIBDIR=str(prefix/'lib/pkgconfig'),PKG_CONFIG_PATH='')
flags=shlex.split(subprocess.check_output(['pkg-config','--cflags','--libs','--static','libavformat','libavcodec','libswscale','libswresample','libavutil'],env=env,text=True))
output=root/'build/video-tests';output.mkdir(parents=True,exist_ok=True)
compiler=shutil.which('clang++') or shutil.which('c++')
if not compiler:raise SystemExit('a C++20 compiler is required')
subprocess.run([compiler,'-std=c++20','-O1','-pthread','-I',str(root/'runtime/include'),'-I',str(sdl/'include'),str(root/'shims/video/directshow.cpp'),str(root/'shims/video/wmv_decoder.cpp'),str(root/'tests/video/directshow_test.cpp'),*flags,'-o',str(output/'directshow_test')],check=True)
for asset in ('MENUBKG','INTRO'):
    subprocess.run([str(output/'directshow_test'),str(root/f'WRC 4/MOVIES/{asset}.WMV'),str(output/f'directshow-{asset.lower()}.bmp')],check=True)
subprocess.run([str(output/'directshow_test'),str(root/'WRC 4/MOVIES/MENUBKG.WMV'),str(output/'directshow-bottom-up.bmp')],env=dict(os.environ,WRC4_VIDEO_TEST_BOTTOM_UP='1'),check=True)
