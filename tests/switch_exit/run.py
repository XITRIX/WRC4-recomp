#!/usr/bin/env python3
"""Host-test production Switch exit ordering without SDK/game fixtures."""
from pathlib import Path
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
compiler = shutil.which("clang++") or shutil.which("c++")
if not compiler:
    raise SystemExit("a C++17 compiler is required")
with tempfile.TemporaryDirectory(prefix="wrc4-switch-exit-") as folder:
    output = Path(folder) / "application_exit_test"
    subprocess.run([compiler, "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror",
                    str(root / "tests/switch_exit/application_exit_test.cpp"),
                    "-o", str(output)], check=True)
    subprocess.run([str(output)], check=True)
print("Switch application exit sequencing PASS")
