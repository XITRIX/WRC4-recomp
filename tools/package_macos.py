#!/usr/bin/env python3
"""Create a local macOS test app containing only the native executable and public controller mappings.

Run with tools/run_macos.py --binary build/WRC4.app/Contents/MacOS/wrc4
--game '/path/to/WRC 4'. Original game files and runtime DLLs remain external.
"""
import argparse
import os
from pathlib import Path
import plistlib
import shutil
import stat
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def validate_macho(path):
    """Reject PE/assets and binaries needing libraries outside the allowlist."""
    with path.open('rb') as stream:
        header = stream.read(32)
        if len(header) != 32:
            raise ValueError('binary is not a 64-bit native Mach-O executable')
        magic, cpu, _, kind, count, size, _, _ = struct.unpack('<8I', header)
        if magic != 0xFEEDFACF or cpu not in (0x0100000C, 0x01000007) or kind != 2:
            raise ValueError('binary is not an arm64/x86_64 Mach-O executable')
        if size > 16 * 1024 * 1024 or count > size // 8:
            raise ValueError('invalid Mach-O load commands')
        commands = stream.read(size)
    if len(commands) != size:
        raise ValueError('truncated Mach-O load commands')
    pos = 0
    for _ in range(count):
        if pos + 8 > size:
            raise ValueError('truncated Mach-O command')
        command, length = struct.unpack_from('<II', commands, pos)
        if length < 8 or pos + length > size:
            raise ValueError('invalid Mach-O command size')
        if command in (0xC, 0x80000018, 0x8000001F, 0x80000023):
            if length < 24:
                raise ValueError('invalid Mach-O library command')
            offset = struct.unpack_from('<I', commands, pos + 8)[0]
            if offset < 24 or offset >= length:
                raise ValueError('invalid Mach-O library name')
            name = commands[pos + offset:pos + length].split(b'\0', 1)
            if len(name) != 2:
                raise ValueError('unterminated Mach-O library name')
            if not name[0].startswith((b'/usr/lib/', b'/System/Library/')):
                raise ValueError('binary needs an unbundled non-system library: ' + name[0].decode(errors='replace'))
        pos += length
    if pos != size:
        raise ValueError('inconsistent Mach-O command extent')


def package(binary, output, *, root=ROOT, sign=False):
    root = Path(root).resolve()
    binary = Path(binary).resolve(strict=True)
    output = Path(os.path.abspath(output))
    build = root / 'build'
    if output.suffix != '.app' or not output.is_relative_to(build):
        raise ValueError('output must be an .app inside the repository build directory')
    # Do not follow an output symlink into the original installation or outside
    # the ignored build tree, including when a parent does not yet exist.
    for path in (output, *output.parents):
        if path == root:
            break
        if path.is_symlink():
            raise ValueError('output path contains a symlink')
    if binary.is_relative_to(output):
        raise ValueError('input binary must be outside the output bundle')
    if not binary.is_file():
        raise ValueError('binary is not a regular file')
    validate_macho(binary)
    mappings = root / 'third_party/SDL_GameControllerDB/gamecontrollerdb.txt'
    if not mappings.is_file() or mappings.is_symlink():
        raise ValueError('public SDL_GameControllerDB mappings are missing or symlinked')
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='.wrc4-app-', dir=output.parent) as temporary:
        staged = Path(temporary) / output.name
        macos = staged / 'Contents/MacOS'
        resources = staged / 'Contents/Resources'
        macos.mkdir(parents=True)
        resources.mkdir()
        # Intentionally no directory copy, game icon, runtime DLL, shader/cache,
        # or arbitrary resource option: these are the complete copied inputs.
        executable = macos / 'wrc4'
        shutil.copyfile(binary, executable)
        executable.chmod(stat.S_IRUSR | stat.S_IWUSR | stat.S_IXUSR |
                         stat.S_IRGRP | stat.S_IXGRP | stat.S_IROTH | stat.S_IXOTH)
        shutil.copyfile(mappings, resources / 'gamecontrollerdb.txt')
        info = {
            'CFBundleExecutable': 'wrc4',
            'CFBundleIdentifier': 'com.daniilvinogradov.wrc4recomp',
            'CFBundleName': 'WRC4 Recompiled',
            'CFBundleDisplayName': 'WRC4 Recompiled',
            'CFBundlePackageType': 'APPL',
            'CFBundleShortVersionString': '1.0',
            'CFBundleVersion': '1',
            'LSMinimumSystemVersion': '13.0',
            'LSApplicationCategoryType': 'public.app-category.racing-games',
            'NSHighResolutionCapable': True,
        }
        with (staged / 'Contents/Info.plist').open('wb') as stream:
            plistlib.dump(info, stream)
        if sign:
            subprocess.run(['codesign', '--force', '--sign', '-', str(staged)], check=True)
        if output.exists():
            output.rename(Path(temporary) / 'previous.app')
        staged.rename(output)
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--binary', type=Path, default=ROOT / 'build/macos-arm64-release/wrc4')
    parser.add_argument('--output', type=Path, default=ROOT / 'build/WRC4.app')
    parser.add_argument('--sign', action='store_true', help='ad-hoc sign the local bundle; no identity or system changes')
    args = parser.parse_args()
    try:
        result = package(args.binary, args.output, sign=args.sign)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'package_macos: {error}\n')
    print(result)
    print(f'Run: python3 tools/run_macos.py --binary "{result}/Contents/MacOS/wrc4" --game "/path/to/WRC 4"')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
