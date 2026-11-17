#!/usr/bin/env python3
"""Extract hash-pinned DirectX runtime DLLs from a user's June 2010 CABs.

No installer is executed. Proprietary inputs/output stay outside Git.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
ROOT=Path(__file__).resolve().parents[1]

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--redist-dir',type=Path,required=True)
    parser.add_argument('--compiler',action='store_true',help='also extract optional shader compiler (not in default lift)')
    args=parser.parse_args()
    modules=json.loads((ROOT/'config/modules.json').read_text())['modules']+json.loads((ROOT/'config/optional-modules.json').read_text())['modules']
    hashes={m['file'].lower():m['sha256'] for m in modules}
    files=[('Jun2010_d3dx9_43_x86.cab','d3dx9_43.dll')]
    if args.compiler:files.append(('Jun2010_D3DCompiler_43_x86.cab','D3DCompiler_43.dll'))
    out=ROOT/'build/runtime-dlls';out.mkdir(parents=True,exist_ok=True)
    for cab,name in files:
        candidates=[p for p in args.redist_dir.iterdir() if p.name.lower()==cab.lower()]
        if len(candidates)!=1:raise ValueError(f'missing or ambiguous {cab}')
        with tempfile.TemporaryDirectory(prefix='directx-',dir=out.parent) as tmp:
            archive=shutil.which('bsdtar') or ('/usr/bin/tar' if sys.platform=='darwin' else None)
            if archive:command=[archive,'-xf',str(candidates[0]),'-C',tmp,name]
            elif shutil.which('cabextract'):command=['cabextract','-F',name,'-d',tmp,str(candidates[0])]
            else:raise ValueError('install libarchive/bsdtar or cabextract')
            subprocess.run(command,check=True)
            extracted=Path(tmp)/name
            if not extracted.resolve().is_relative_to(Path(tmp).resolve()) or not extracted.is_file():raise ValueError('invalid CAB output path')
            if hashlib.sha256(extracted.read_bytes()).hexdigest()!=hashes[name.lower()]:raise ValueError(f'unsupported {name} identity')
            destination=out/name
            if destination.is_symlink():raise ValueError('refusing a symlink output')
            shutil.copyfile(extracted,destination)
            print(f'Verified {destination.relative_to(ROOT)}')
    return 0
if __name__=='__main__':
    try:raise SystemExit(main())
    except (OSError,ValueError,subprocess.CalledProcessError) as error:
        print(f'error: {error}',file=sys.stderr);raise SystemExit(1)
