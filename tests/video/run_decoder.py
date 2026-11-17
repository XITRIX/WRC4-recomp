#!/usr/bin/env python3
"""Exercise the production decoder through complete locally owned movies."""
from pathlib import Path
import argparse
import os
import shlex
import shutil
import subprocess

root = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('media', nargs='*', type=Path)
parser.add_argument('--prefix', type=Path, default=root/'build/deps/macos-wmv')
args = parser.parse_args()
media = args.media or [root/f'WRC 4/MOVIES/{name}.WMV'
                       for name in ('MENUBKG', 'MENUBKG2', 'MENUBKG3', 'INTRO')]
env = dict(os.environ, PKG_CONFIG_LIBDIR=str(args.prefix/'lib/pkgconfig'), PKG_CONFIG_PATH='')
flags = shlex.split(subprocess.check_output(['pkg-config', '--cflags', '--libs', '--static',
    'libavformat', 'libavcodec', 'libswscale', 'libswresample', 'libavutil'], env=env, text=True))
compiler = shutil.which('clang++') or shutil.which('c++')
if not compiler:
    raise SystemExit('a C++20 compiler is required')
output = root/'build/video-tests/wmv_decode_test'
output.parent.mkdir(parents=True, exist_ok=True)
subprocess.run([compiler, '-std=c++20', '-O2', str(root/'shims/video/wmv_decoder.cpp'),
                str(root/'tests/video/wmv_decode_test.cpp'), *flags, '-o', str(output)], check=True)
subprocess.run([str(output), *map(str, media)], check=True)
