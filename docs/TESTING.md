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
