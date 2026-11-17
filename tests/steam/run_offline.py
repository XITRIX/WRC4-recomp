#!/usr/bin/env python3
"""Test actual Steam guest wrappers without game files or a Steam client."""
from pathlib import Path
import shutil
import subprocess
import tempfile
root=Path(__file__).resolve().parents[2]
compiler=shutil.which('clang++') or shutil.which('c++')
if not compiler:raise SystemExit('a C++20 compiler is required')
with tempfile.TemporaryDirectory(prefix='wrc4-steam-test-') as folder:
    for name,flags in [('native',[]),('hos-rename',['-DWRC4_TEST_STEAM_RENAME=1'])]:
        output=Path(folder)/('offline_test-'+name)
        subprocess.run([compiler,'-std=c++20','-O2','-pthread',*flags,'-I',str(root/'runtime/include'),str(root/'shims/steam/offline.cpp'),str(root/'shims/vfs.cpp'),str(root/'tests/steam/offline_test.cpp'),'-o',str(output)],check=True)
        subprocess.run([str(output),str(Path(folder)/('profile-'+name))],check=True)
