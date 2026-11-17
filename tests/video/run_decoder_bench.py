#!/usr/bin/env python3
"""Unpaced production WMV decoder/copy benchmark; no native game/GPU run."""
from pathlib import Path
import argparse
import os
import shlex
import shutil
import subprocess

root = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('media', nargs='?', type=Path, default=root/'WRC 4/MOVIES/MENUBKG2.WMV')
parser.add_argument('--prefix', type=Path, default=root/'build/deps/macos-wmv')
parser.add_argument('--frames', type=int, default=600)
args = parser.parse_args()
if args.frames <= 0:
    parser.error('--frames must be positive')
env = dict(os.environ, PKG_CONFIG_LIBDIR=str(args.prefix/'lib/pkgconfig'), PKG_CONFIG_PATH='')
flags = shlex.split(subprocess.check_output(['pkg-config','--cflags','--libs','--static',
    'libavformat','libavcodec','libswscale','libswresample','libavutil'], env=env, text=True))
compiler = shutil.which('clang++') or shutil.which('c++')
if not compiler:
    raise SystemExit('a C++20 compiler is required')
output = root/'build/video-tests/decoder_bench'
output.parent.mkdir(parents=True, exist_ok=True)
subprocess.run([compiler,'-std=c++20','-O2','-pthread',str(root/'shims/video/wmv_decoder.cpp'),
    str(root/'tests/video/decoder_bench.cpp'),*flags,'-o',str(output)],check=True)
subprocess.run([str(output),str(args.media),str(args.frames)],check=True)
