#!/usr/bin/env python3
"""Test bounded mixer diagnostics without SDL, hardware, or original assets."""
from pathlib import Path
import shutil
import subprocess
import tempfile
from analyze_capture import analyze
root=Path(__file__).resolve().parents[2]
compiler=shutil.which('clang++') or shutil.which('c++')
if not compiler:raise SystemExit('C++20 compiler required')
with tempfile.TemporaryDirectory(prefix='wrc4-audio-diagnostics-') as name:
    folder=Path(name);exe=folder/'test'
    subprocess.run([compiler,'-std=c++20','-O2','-pthread',str(root/'tests/native_audio/test_audio_diagnostics.cpp'),'-o',str(exe)],check=True)
    subprocess.run([str(exe),str(folder/'private')],check=True)
    exact=analyze(folder/'private/exact.wav',quiet=True)
    assert exact['peak']==3 and exact['nonfinite']==1 and exact['over_one']==2
    assert exact['preview_gain']<=.1/3 and Path(exact['quiet_preview']).is_file()
    captured=analyze(folder/'private/audio-00001234-capture-001.wav')
    assert captured['channels']==2 and captured['rate']==48000 and captured['duration_s']==.02
    print('Capture analyzer passed: raw-float levels, nonfinite counts and bounded quiet-preview gain')
