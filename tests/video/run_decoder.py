#!/usr/bin/env python3
"""Exercise the production decoder through complete locally owned movies."""
from pathlib import Path
import argparse
import os
import shlex
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('media', nargs='*', type=Path)
parser.add_argument('--prefix', type=Path, default=root/'build/deps/macos-wmv')
parser.add_argument('--sanitize', action='store_true', help='instrument the decoder and input callbacks with ASan/UBSan')
args = parser.parse_args()
media = args.media or [root/f'WRC 4/MOVIES/{name}.WMV'
                       for name in ('MENUBKG', 'MENUBKG2', 'MENUBKG3', 'INTRO')]
env = dict(os.environ, PKG_CONFIG_LIBDIR=str(args.prefix/'lib/pkgconfig'), PKG_CONFIG_PATH='')
flags = shlex.split(subprocess.check_output(['pkg-config', '--cflags', '--libs', '--static',
    'libavformat', 'libavcodec', 'libswscale', 'libswresample', 'libavutil'], env=env, text=True))
compiler = shutil.which('clang++') or shutil.which('c++')
if not compiler:
    raise SystemExit('a C++20 compiler is required')
output = root/('build/video-tests/wmv_decode_test' + ('-asan' if args.sanitize else ''))
output.parent.mkdir(parents=True, exist_ok=True)
instrument = ['-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-g'] if args.sanitize else []
io_test = output.parent/('stdio_input_test' + ('-asan' if args.sanitize else ''))
cflags = shlex.split(subprocess.check_output(['pkg-config', '--cflags', 'libavformat'], env=env, text=True))
subprocess.run([compiler, '-std=c++20', '-O2', *instrument, str(root/'tests/video/stdio_input_test.cpp'),
                *cflags, '-o', str(io_test)], check=True)
subprocess.run([str(io_test)], check=True)
subprocess.run([compiler, '-std=c++20', '-O2', *instrument, str(root/'shims/video/wmv_decoder.cpp'),
                str(root/'tests/video/wmv_decode_test.cpp'), *flags, '-o', str(output)], check=True)
subprocess.run([str(output), *map(str, media)], check=True)
# A relative POSIX directory called "sdmc:" reproduces FFmpeg's URL-scheme
# rejection on the host. Symlink only: original media remains read in place.
with tempfile.TemporaryDirectory(prefix='avio-native-', dir=output.parent) as temp:
    directory = Path(temp)
    native = Path('sdmc:/switch/wrc4/WRC 4/MOVIES/owned.wmv')
    alias = directory/native
    alias.parent.mkdir(parents=True)
    alias.symlink_to(media[0].resolve())
    malformed = directory/'invalid.wmv'
    malformed.write_bytes(b'Synthetic invalid media input.\n' * 3)
    subprocess.run([str(output), '--compare-paths', str(media[0].resolve()), str(native), str(malformed)],
                   cwd=directory, check=True)
