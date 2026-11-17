#!/usr/bin/env python3
"""Concurrent production telemetry and stream-safe summary regression checks."""
import csv
import importlib.util
from pathlib import Path
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('frame_times', root/'tools/frame_times.py')
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)
compiler = shutil.which('clang++') or shutil.which('c++')
with tempfile.TemporaryDirectory(prefix='wrc4-present-timing-') as folder:
    folder = Path(folder)
    exe = folder/'present_timing'
    subprocess.run([compiler, '-std=c++20', '-O1', '-pthread',
                    str(root/'tests/video/present_timing_test.cpp'), '-o', str(exe)], check=True)
    subprocess.run([str(exe), str(folder)], check=True)
    path = folder/'frame-times.csv'
    rows = list(csv.DictReader(path.open()))
    assert len(rows) == 258 and [int(r['frame']) for r in rows] == list(range(1, 259))
    assert all(float(r['present_ms']) >= 0 and float(r['interval_ms']) >= 0 for r in rows)
    try:
        module.summarize(path)
        raise AssertionError('Mixed streams must not be silently combined')
    except ValueError as error:
        assert '--device/--thread' in str(error)
    assert module.summarize(path, device=1)['frames'] == 128
    assert module.summarize(path, device=1)['failed_presents'] == {'80004005': 1}
    assert module.summarize(path, thread=11)['frames'] == 128
    # A killed write may end in a valid numeric prefix or a partial device ID.
    with path.open('a') as out:
        out.write('259,1,16,1,00000000,0x0')
    assert module.summarize(path, device=1)['frames'] == 128
    modern = folder/'incomplete.csv'
    modern.write_text('frame,time_s,interval_ms,present_ms,hresult,device,thread\n'
                      '1,0,0,1,00000000,0x1,10\n2,1,16,1,00000000,0x1,10\n'
                      '3,2,20,1,00000000\n')
    assert module.summarize(modern)['frames'] == 1
    legacy = folder/'legacy.csv'
    legacy.write_text('frame,time_s,interval_ms,present_ms,hresult\n'
                      '1,0,0,1,00000000\n2,1,16,1,00000000\n3,2,33,1,80004005\n')
    summary = module.summarize(legacy)
    assert summary['frames'] == 2 and summary['failed_presents'] == {'80004005': 1}
    window = folder/'window.csv'
    window.write_text('frame,time_s,interval_ms,present_ms,hresult\n'
                      '1,9,0,1,00000000\n2,21,12000,1,00000000\n'
                      '3,21.02,20,1,00000000\n4,21.04,20,1,00000000\n')
    summary = module.summarize(window, start=20, end=22)
    assert summary['frames'] == 2 and summary['maximum_ms'] == 20
    assert abs(summary['interval_duration_s'] - .04) < 1e-9
print('Production Present telemetry passed: overlapping/concurrent tokens, per-stream intervals, complete CSV rows, explicit filtering and legacy compatibility')
