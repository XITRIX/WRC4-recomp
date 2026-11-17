#!/usr/bin/env python3
"""Compile the production staging functions with deterministic host COM/heap doubles."""
from pathlib import Path
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / 'shims/d3d9/bridge.cpp').read_text()
common = source[source.index('struct Staging {'):source.index('// IDirect3DSurface9::LockRect(D3DLOCKED_RECT*')]
surface = source[source.index('void surf_lock(X86* c) {'):source.index('// IDirect3DTexture9::LockRect(level,')]
box = source[source.index('template <typename LockFn, typename UnlockFn>\nHRESULT lock_box('):source.index('void vol_lock(X86* c) {')]
compiler = shutil.which('clang++') or shutil.which('c++')
if not compiler:
    raise SystemExit('a C++20 compiler is required')
with tempfile.TemporaryDirectory(prefix='wrc4-staging-test-') as folder:
    folder = Path(folder)
    (folder / 'production_staging.inc').write_text(common + surface + box)
    executable = folder / 'staging_test'
    subprocess.run([compiler, '-std=c++20', '-O1', '-pthread', '-I', str(folder),
                    '-I', str(root), '-I', str(root / 'runtime/include'),
                    str(root / 'tests/d3d9_staging/staging_test.cpp'), '-o', str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
