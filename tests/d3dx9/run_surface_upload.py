#!/usr/bin/env python3
"""Test the production D3DX upload boundary with deterministic COM doubles."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / 'shims/d3d9/bridge.cpp').read_text()
begin = source.index('// D3DX same-format upload fast path.')
end = source.index('// End D3DX same-format upload fast path.')
wrapper = 'STDCALL(d3dx9_42, D3DXLoadSurfaceFromMemory, 10) { return surface_upload_or_original(c,a); }'
assert wrapper in source
compiler = shutil.which('clang++') or shutil.which('c++')
if not compiler:
    raise SystemExit('a C++20 compiler is required')
with tempfile.TemporaryDirectory(prefix='wrc4-surface-upload-') as folder:
    folder = Path(folder)
    (folder / 'production_upload.inc').write_text(source[begin:end] + '\n' + wrapper + '\n')
    executable = folder / 'surface_upload'
    subprocess.run([compiler, '-std=c++20', '-O2', '-pthread', '-I', str(folder),
                    '-I', str(root), '-I', str(root / 'runtime/include'),
                    str(root / 'tests/d3dx9/surface_upload_test.cpp'), '-o', str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
    subprocess.run([str(executable)], env=dict(os.environ, WRC4_D3DX_UPLOAD='0'), check=True)
