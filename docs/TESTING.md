Use a separate optimized build for native frame-rate measurements:

```sh
cmake --preset macos-performance
cmake --build --preset macos-performance --target wrc4 -j4
python3 tools/run_macos.py --binary build/macos-arm64-release/wrc4 --seconds 240 --frame-times
python3 tools/frame_times.py build/run/data/frame-times.csv --start 120 --end 220
```

Choose the measurement window after reaching the scene being tested. Times in
the CSV start at the first native Present. Loading, shader compilation, menu
navigation and race driving should be reported as separate windows. The report
includes average FPS, 1% low FPS, interval percentiles and failed Presents.
These are application presentation intervals, not GPU completion timestamps.
Disable screenshots, GPU dumps and sampling profilers for the final measurement.
Also omit live input/capture request files: their polling adds filesystem work.
Use `--data-dir /private/tmp/<test>/data --log-file /private/tmp/<test>/native.log`
to keep test writes away from Documents filesystem providers. Preserve the final
CSV/log under ignored `build/evidence/` after the run.
Copy each result before the next run replaces `frame-times.csv`.

A first-visit race measurement must include compilation stalls that occur while
driving. A warm interval alone does not establish first-race playability.
`--data-dir build/run-cold-async/data` selects an isolated private directory for
cold-cache tests without removing the normal profile or learned pipelines.
Copy only private settings/profile files when seeding it; keep shader/pipeline
caches absent. Driver-level caches can still exist, so also test an unvisited
track and report the actual compilation counters.

For interactive development without restarting the game for each input:

```sh
python3 tools/run_macos.py --binary build/macos-arm64-release/wrc4 --seconds 900 \
  --input-command-file build/run/command.txt --screenshot-request-file build/run/capture.txt
```

Replace `command.txt` with a new sequence number, controller input, and hold
duration, for example `1 A 0.2`, `2 down 0.15`, or `3 rt=1+lx=-0.3 3`.
Each sequence is consumed once and releases automatically. Inputs use the same
names as `--input-script`. This calls the game's ordinary XInput polling path.
Replace `capture.txt` with a new integer to capture one actual backbuffer under
`build/run/data/screenshots/requested_<integer>.bmp`. Captures perform a GPU
readback and must be excluded from performance measurements.

All runtime data, generated game code, images, logs, shader caches, binaries and
game media remain ignored. Synthetic source tests may be committed; game-derived
captures and reports must remain local.

For a Switch 2 diagnostic stage, preserve the existing private `env.txt` first,
then enable `WRC4_FRAME_TIMES=1`, `WRC4_PROFILE=1` and
`WRC4_DEKO_LOG_PERF=1`. The profiler reports guest CPU usage/affinity and read-only
CPU, GPU and memory clock queries every ten seconds. CPU accounting covers whole
registered native threads, including their host API work and adopted callbacks;
unregistered driver/audio/compiler workers are excluded. The current log's
blanket "audio excluded" label must not be interpreted as excluding adopted
audio-callback threads. Present timing is not GPU execution timing.
Keep screenshot/input-request polling, audio captures and PC/stack/indirect
sampling disabled for the baseline. Preserve resolution/AA/VSync and caches for
comparisons, and identify the actual driving window before computing FPS.
Do not enable `WRC4_COUNT_CALLS` on Horizon: its diagnostic detached-thread path
has not been made compatible with the platform. Collect `wrc4.log`,
`frame-times.csv`, private graphics settings and relevant environment overrides
before another launch replaces them. A finished stage does not establish 60 FPS.

The local CPU benchmarks run with `python3 tests/skinning/run.py` after lifting
the game, and `python3 tests/d3d9_staging/run_vertex_read.py --bench`. The first
uses synthetic vertices and palettes with the locally lifted reference body.
The second times the production D3D9 bridge with a synthetic buffer backend.

On Switch 2, use `sdmc:/switch/wrc4/env.txt` for an A/B run of the same Finland
stage at 720p. Start with the two CPU options set to `0`, then repeat with
`WRC4_ENGINE_SKINNING=1` and `WRC4_VERTEX_READ_CACHE=1`. Keep VSync, AA, car
and VRR policy matched. Compare average FPS and p99 frame intervals in the
driving window. `WRC4_VERTEX_READ_PROFILE=1` adds counters for total,
managed, and reused read bytes. Enable it on both sides if comparing counters.

The render-thread trial keeps the CPU options enabled and samples guest
thread 260 with `WRC4_PROFILE_PC_TID=260`. The additional opt-in options are
`WRC4_D3D9_PROXY_INDEX=1`, `WRC4_D3D9_SPLIT_BUFFER_LOCK=1`,
`WRC4_EFFECT_PARAM_COMPARE=1`, and `WRC4_D3DX_EFFECT_MATRIX=1`. Start from a
fresh launch to reapply the CPU clock, and compare the clock readbacks and
matched race windows along with p99. The baseline and matching ELF are under
`build/render-thread/`. Keep the exact ELF for each sampled NRO.

The effect and upload trial uses the same render profile and additionally
sets `WRC4_D3D9_BUFFER_SNAPSHOT=1`, `WRC4_D3D9_BUFFER_SNAPSHOT_STATS=1` and
`WRC4_THUNK_INDEX=1`. The DXVK log reports the CPU copy bytes avoided by
eligible whole-buffer uploads. Run `python3 tests/d3dx9/run_preshader.py`
after applying the D3DX9 replacements. On a prepared Switch 2 DXVK source
tree, `python3 tests/d3d9_staging/run_buffer_snapshot.py` exercises the
backend copy ordering. `python3 tests/runtime/run_thunk_index.py --bench`
checks the dispatch lookup and measures aligned thunk throughput.

For the presentation comparison, keep the CPU options fixed and test
`WRC4_SWITCH2_VRR=0` and then `WRC4_SWITCH2_VRR=1`. The app requests the
policy through the game window after the launcher closes. Omitting the option
keeps the SDK's default permission for VRR. The startup log confirms the
request. Verify display behavior on the console or a compatible VRR TV.

Experimental application-side pacing comparison (not yet the default): set
`WRC4_FRAME_RATE=60 DXVK_CONFIG="d3d9.maxFrameRate = 0"` for a fresh process.
This spaces native device Present submissions and reanchors after missed
frames; it does not change guest clocks. `WRC4_FRAME_RATE=0` disables it.
Avoid stacking it with another independent limiter. Native Present CSV duration
excludes the intentional sleep, while successive Present intervals include it.
`WRC4_COM_TIMING=1` logs proxy-lock waits above 1 ms and non-Present COM calls
above 10 ms, up to 128 lines per bridge. These diagnostic logs identify blocking
candidates, not GPU execution time. Set `WRC4_LOG_WINDOW_FOCUS=1` to separate
real focus changes from active driving in timing analysis.
