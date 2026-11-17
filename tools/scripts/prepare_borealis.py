#!/usr/bin/env python3
"""Prepare Moonlight-Switch's pinned public Borealis UI, without its app/game data."""
import argparse
import io
import json
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile
import urllib.request

ROOT = Path(__file__).resolve().parents[2]
REVISION = 'ecd896f068efe1899c09cf7b14ba548507fe7cec'
URL = 'https://github.com/XITRIX/borealis'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source-cache', type=Path,
                        help='optional read-only Git cache; archives the pinned commit, never dirty files')
    args = parser.parse_args()
    destination = ROOT / 'build/src/borealis'
    stamp = destination / 'wrc4-source.json'
    if stamp.exists() and json.loads(stamp.read_text()).get('revision') == REVISION:
        print(destination)
        return
    if args.source_cache:
        data = subprocess.check_output(['git', '-C', str(args.source_cache), 'archive', REVISION])
        strip = 0
    else:
        with urllib.request.urlopen(f'https://codeload.github.com/XITRIX/borealis/tar.gz/{REVISION}', timeout=90) as response:
            data = response.read()
        strip = 1
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='borealis-', dir=destination.parent) as temporary:
        staged = Path(temporary)
        with tarfile.open(fileobj=io.BytesIO(data), mode='r:*') as archive:
            for member in archive.getmembers():
                parts = Path(member.name).parts[strip:]
                if not parts or '..' in parts or Path(*parts).is_absolute():
                    continue
                relative = Path(*parts)
                # SDL/GLFW are optional gitlinks. WRC4 supplies its own SDL3.
                if relative.parts[0] not in ('library', 'resources') and relative.name not in ('LICENSE', 'README.md'):
                    continue
                if member.isdir():
                    (staged / relative).mkdir(parents=True, exist_ok=True)
                elif member.isfile():
                    target = staged / relative
                    target.parent.mkdir(parents=True, exist_ok=True)
                    target.write_bytes(archive.extractfile(member).read())
        (staged / 'wrc4-source.json').write_text(json.dumps({'url': URL, 'revision': REVISION}, indent=2) + '\n')
        if destination.exists():
            raise SystemExit(f'Refusing to replace an unrecognized existing source tree: {destination}')
        shutil.move(str(staged), destination)
    print(destination)


if __name__ == '__main__':
    main()
