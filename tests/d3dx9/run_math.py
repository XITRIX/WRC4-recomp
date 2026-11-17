#!/usr/bin/env python3
"""Compile and execute the actual D3DX math guest wrappers without a GPU."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile

root=Path(__file__).resolve().parents[2]
compiler=shutil.which('clang++') or shutil.which('c++')
if not compiler:raise SystemExit('a C++20 compiler is required')
with tempfile.TemporaryDirectory(prefix='wrc4-d3dx-math-') as folder:
    output=Path(folder)/'math_test'
    subprocess.run([compiler,'-std=c++20','-O2','-I',str(root/'runtime/include'),str(root/'shims/d3dx9/math.cpp'),str(root/'tests/d3dx9/math_test.cpp'),'-o',str(output)],check=True)
    subprocess.run([str(output)],check=True)
    subprocess.run([str(output)],check=True,env=dict(os.environ,WRC4_D3DX_MATH='0'))
