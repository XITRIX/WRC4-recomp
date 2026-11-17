#!/usr/bin/env python3
"""Lift the verified local installation into ignored generated sources.

The original executable and DLLs are read in place and are never copied.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def lift(game: Path, recomp: Path, output: Path, analyze_only: bool = False, runtime_dir: Path | None = None, reuse: bool = False) -> None:
    modules = json.loads((ROOT / 'config/modules.json').read_text())['modules']
    runtime_dir = runtime_dir or ROOT / 'build/runtime-dlls'
    output.mkdir(parents=True, exist_ok=True)
    for module in modules:
        path = (runtime_dir if module.get('directory') == 'runtime' else game) / module['file']
        digest = hashlib.sha256(path.read_bytes()).hexdigest()
        if digest != module['sha256']:
            raise ValueError(f"unsupported {path.name}: SHA-256 {digest}; expected {module['sha256']}")
    # A failed lift must not leave an old combined list looking current.
    if not analyze_only:
        (output / 'sources.txt').unlink(missing_ok=True)
    sources, registry, stats = [], [], []
    declarations = ['/* Generated locally. Do not commit. */', '#include "recomp/runtime.h"', '']
    for module in modules:
        name = module['module']
        directory = output / name
        command = [str(recomp), 'analyze' if analyze_only else 'lift', str((runtime_dir if module.get('directory') == 'runtime' else game) / module['file']),
                   '--out', str(directory), '--module', name, '--include-dead']
        if module.get('reloc_entries') is False: command += ['--no-reloc-entries']
        if 'image_base' in module:
            command += ['--image-base', module['image_base']]
        for option in ('entries', 'hooks'):
            path = ROOT / 'config' / name / f'{option}.txt'
            if path.exists():
                command += [f'--{option}', str(path)]
        environment = dict(os.environ)
        if module.get("gap_scan") is False: environment["RECOMP_NO_GAPSCAN"] = "1"
        manifest = directory / 'module.json'
        reusable = False
        if reuse and not analyze_only and manifest.exists():
            old = json.loads(manifest.read_text())
            requested_base = module.get('image_base', old['image_base'])
            if isinstance(requested_base, str): requested_base = int(requested_base, 0)
            reusable = (old['sha256'] == module['sha256'] and old['module'] == name
                        and old['image_base'] == requested_base)
            reusable = reusable and recomp.stat().st_mtime <= manifest.stat().st_mtime
            for option in ('entries', 'hooks'):
                cfg = ROOT / 'config' / name / f'{option}.txt'
                if cfg.exists() and cfg.stat().st_mtime > manifest.stat().st_mtime: reusable = False
        if not reusable:
            subprocess.run(command, check=True, env=environment)
        else:
            print(f'Reusing verified {name} lift', flush=True)
        if analyze_only:
            continue
        info = json.loads((directory / 'module.json').read_text())
        stats.append(info)
        sources.extend(f'{name}/{line}' for line in (directory / 'sources.txt').read_text().splitlines() if line)
        prefix = '' if name == 'main' else name + '_'
        for type_name, symbol in [('RecompImageInfo', 'image_info'), ('RecompFnEntry', 'fn_table'),
                                  ('RecompImport', 'import_table'), ('RecompExport', 'export_table')]:
            suffix = '' if symbol == 'image_info' else '[]'
            declarations.append(f'extern const {type_name} {prefix}recomp_{symbol}{suffix};')
        registry.append('    {' + json.dumps(module['file']) +
                        f', &{prefix}recomp_image_info, {prefix}recomp_fn_table, {info["function_count"]}, '
                        f'{prefix}recomp_import_table, {info["import_count"]}, '
                        f'{prefix}recomp_export_table, {info["export_count"]}' + '},')
    if analyze_only:
        return
    declarations += ['', 'const RecompModule recomp_modules[] = {', *registry, '};',
                     f'const uint32_t recomp_module_count = {len(modules)};', '']
    (output / 'modules.c').write_text('\n'.join(declarations))
    (output / 'modules.json').write_text(json.dumps(stats, indent=2) + '\n')
    (output / 'sources.txt').write_text('\n'.join(sources + ['modules.c']) + '\n')
    # Rebuild configured true function regions after a complete lift. Prepare
    # every replacement first, then publish one registry; old sparse supplements
    # are superseded by the newly lifted base bodies and explicit entries.
    try:
        has_replacements = False
        for module in modules:
            config = ROOT / 'config' / module['module'] / 'replacements.json'
            if not config.exists():
                continue
            has_replacements = True
            subprocess.run([sys.executable, str(ROOT / 'tools/replace_game_functions.py'),
                            '--module', module['module'], '--game', str(game), '--recomp', str(recomp),
                            '--out', str(output), '--runtime-dir', str(runtime_dir), '--config', str(config),
                            '--no-registry'], check=True)
        if has_replacements:
            subprocess.run([sys.executable, str(ROOT / 'tools/supplement_game.py'), '--out', str(output),
                            '--refresh-only', '--without-supplements'], check=True)
    except (OSError, subprocess.CalledProcessError):
        (output / 'sources.txt').unlink(missing_ok=True)
        raise
    print(f"Prepared {len(modules)} modules, {sum(m['function_count'] for m in stats):,} lifted functions.")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--game', type=Path, default=ROOT / 'WRC 4')
    parser.add_argument('--recomp', type=Path, default=ROOT / 'build/host-tools/tools/recomp/recomp')
    parser.add_argument('--out', type=Path, default=ROOT / 'generated')
    parser.add_argument('--analyze-only', action='store_true')
    parser.add_argument('--reuse-lifts', action='store_true', help='Reuse identity-checked lifts newer than this tool/config')
    parser.add_argument('--runtime-dir', type=Path, default=ROOT / 'build/runtime-dlls')
    args = parser.parse_args()
    try:
        output = args.out.resolve()
        if not (output == ROOT / 'generated' or output.is_relative_to(ROOT / 'build')):
            raise ValueError('--out must be generated/ or a directory inside build/ (both ignored)')
        lift(args.game.resolve(), args.recomp.resolve(), output, args.analyze_only, args.runtime_dir.resolve(), args.reuse_lifts)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f'error: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
