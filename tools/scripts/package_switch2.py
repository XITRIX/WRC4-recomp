#!/usr/bin/env python3
"""Package native WRC4 NROs and dependency notices, excluding game assets."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import zipfile

ROOT = Path(__file__).resolve().parents[2]


def cache_values(path):
    values = {}
    for line in path.read_text().splitlines():
        if line.startswith(('#', '//')) or '=' not in line or ':' not in line.split('=', 1)[0]:
            continue
        key, value = line.split('=', 1)
        values[key.split(':', 1)[0]] = value
    return values


def notice(path):
    """License trees may supply text notices, never embedded SDK binaries."""
    data = path.read_bytes()
    if b'\0' in data:
        raise SystemExit('Refusing a binary in a dependency license directory: ' + str(path))
    return data


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('destination', nargs='?', type=Path, help='optional package directory')
    parser.add_argument('--platform', choices=['switch', 'switch2'], default='switch2')
    parser.add_argument('--probe', action='store_true', help='package only the standalone native DX11 diagnostic')
    parser.add_argument('--devkitpro', type=Path)
    parser.add_argument('--build-dir', type=Path)
    parser.add_argument('--output-dir', type=Path)
    args = parser.parse_args(argv)
    if args.destination and args.output_dir:
        parser.error('choose either destination or --output-dir')
    is_switch2 = args.platform == 'switch2'
    build = args.build_dir or ROOT / ('build/switch2' if is_switch2 else 'build/switch-dxvk')
    cache = cache_values(build / 'CMakeCache.txt')
    toolchain = cache.get('CMAKE_TOOLCHAIN_FILE', '').replace('\\', '/')
    suffix = '/libounce/cmake/Switch2.cmake' if is_switch2 else '/cmake/Switch.cmake'
    target = 'Switch 2' if is_switch2 else 'Switch'
    if not toolchain.endswith(suffix):
        raise SystemExit(f'Refusing to package a build without the {target} toolchain')
    if not args.probe and any(cache.get(key) for key in (
            'WRC4_SWITCH_GENERATED_ARCHIVE', 'WRC4_GENERATED_ARCHIVE')):
        raise SystemExit('Refusing experimental generated-code archives; build the WRC4 source modules')
    source = build / ('wrc4_dx11_probe.nro' if args.probe else 'wrc4.nro')
    data = source.read_bytes()
    if len(data) < 0x80 or data[0x10:0x14] != b'NRO0':
        raise SystemExit('Build output is not an NRO')
    nro_size = struct.unpack_from('<I', data, 0x18)[0]
    if not 0x80 <= nro_size <= len(data):
        raise SystemExit('Build output has an invalid or truncated NRO extent')
    mode = 'graphics diagnostic' if args.probe else 'game'
    renderer = 'D3D11 -> DXVK -> ' if args.probe else 'D3D9 -> DXVK -> '
    renderer += 'OunceVK' if is_switch2 else 'NVK'
    app = f'wrc4-{args.platform}-gpu-test.nro' if args.probe else 'wrc4.nro'
    manifest = {
        'target': target, 'renderer': renderer, 'mode': mode,
        'nro_sha256': hashlib.sha256(data).hexdigest(), 'nro_bytes': len(data),
        'hardware_tested': False, 'game_data_included': False,
        'game_assets': None if args.probe else 'sdmc:/switch/wrc4/WRC 4',
        'data_directory': 'sdmc:/switch/wrc4',
    }
    text = (f'WRC 4 {target} {mode}\n'
            'Launch through title takeover in the homebrew menu.\n'
            'Logs and settings: sdmc:/switch/wrc4\n')
    if args.probe:
        text += ('Standalone native audio/DX11 readback/presentation diagnostic.\n'
                 'It does not launch the game and requires no game files.\n')
    else:
        text += ('Renderer: ' + renderer + '\n'
                 'Supply your own Steam game folder at sdmc:/switch/wrc4/WRC 4\n'
                 'The folder must contain WRC4.exe, Engine.dll, LauncherDialogDLL.dll,\n'
                 'steam_api.dll and the original assets. This archive contains no game data.\n'
                 'Supply the matching original d3dx9_43.dll separately in that folder;\n'
                 'tools/extract_directx.py extracts it from your own DirectX CABs.\n'
                 'Rendering and gameplay still require hardware validation.\n')
    payload = {app: data, 'README.txt': text.encode(),
               'build-manifest.json': (json.dumps(manifest, indent=2) + '\n').encode()}
    dxvk = ROOT / ('build/src/dxvk-switch2' if is_switch2 else 'build/src/dxvk-switch') / 'LICENSE'
    if dxvk.is_file():
        payload['licenses/DXVK-LICENSE'] = notice(dxvk)
    default_deps = ROOT / ('build/deps/switch2' if is_switch2 else 'build/deps/switch-nvk')
    # Overlay prefixes are independent build inputs. Only their text notice
    # directories enter the package, never libraries, runtime DLLs or assets.
    prefixes = [('deps', default_deps)]
    for key, label in [('WRC4_DEPS_DIR', 'base-deps'), ('WRC4_FAUDIO_DIR', 'faudio'),
                       ('WRC4_FFMPEG_DIR', 'ffmpeg'), ('WRC4_BOREALIS_LICENSE_DIR', 'borealis')]:
        if cache.get(key):
            prefixes.append((label, Path(cache[key])))
    seen = set()
    for label, prefix in prefixes:
        deps = prefix / 'share/licenses'
        identity = deps.resolve()
        if identity in seen:
            continue
        seen.add(identity)
        for file in sorted(deps.rglob('*')):
            if file.is_file():
                payload['licenses/' + label + '/' + file.relative_to(deps).as_posix()] = notice(file)
    sdk = args.devkitpro
    if not sdk and not is_switch2:
        sdk = ROOT / 'build/nvk-sdk/root/opt/devkitpro'
    if sdk:
        folders = ['libounce/licenses', 'portlibs/switch2/share/licenses'] if is_switch2 else [
            'libnx/licenses', 'portlibs/switch/share/licenses']
        for folder in folders:
            for file in sorted((sdk / folder).rglob('*')):
                if file.is_file():
                    payload['licenses/sdk/' + file.relative_to(sdk).as_posix()] = notice(file)
    # These community mappings are source data, never copied from the game.
    database = ROOT / 'third_party/SDL_GameControllerDB/gamecontrollerdb.txt'
    if database.is_file():
        payload['gamecontrollerdb.txt'] = notice(database)
        license_file = database.parent / 'LICENSE'
        if license_file.is_file():
            payload['licenses/SDL-GameControllerDB-LICENSE'] = notice(license_file)
    out = args.output_dir or args.destination or ROOT / ('build/package/' + args.platform)
    out.mkdir(parents=True, exist_ok=True)
    archive = out / ('WRC4-' + args.platform + ('-gpu-test' if args.probe else '') + '.zip')
    # Write each archive from this allowlist. Never repackage an old sd/ staging
    # tree, which could contain a previous game's shader bundle or user saves.
    with zipfile.ZipFile(archive, 'w', zipfile.ZIP_DEFLATED) as z:
        for name, value in payload.items():
            z.writestr('switch/wrc4/' + name, value)
    (out / app).write_bytes(data)
    (out / (archive.stem + '-manifest.json')).write_text(json.dumps(manifest, indent=2) + '\n')
    print(archive)
    return archive


if __name__ == '__main__':
    main()
