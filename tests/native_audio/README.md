# Native audio checks and local diagnostics

Build the production adapter with the pinned static FAudio/FACT and SDL3
dependencies, then run `ctest --test-dir build/native-audio-tests
--output-on-failure`. This checks synthetic PCM, real guest COM callbacks,
guest XAPO parameter/buffer ownership, banks and streaming through SDL dummy
audio. Successful component output does not prove the game's sound is correct.

The pinned FACT dependency needs the tracked cue-routing patch applied by
`third_party/faudio/build_backend.sh`. Configure the real mixer regression with
the patched dependency prefix:

```sh
cmake -S tests/native_audio -B build/native-audio-routing-tests -G Ninja \
  -DFAudio_DIR="$PWD/build/deps/macos-faudio-routing/lib/cmake/FAudio" \
  -DSDL3_DIR=<static-SDL3-prefix>/lib/cmake/SDL3 -DWRC4_TEST_FACT_ROUTING=ON
cmake --build build/native-audio-routing-tests -j2
ctest --test-dir build/native-audio-routing-tests --output-on-failure
```

`fact_cue_routing` uses synthetic cue/wave state with real FACT public APIs and
the real FAudio mixer, always selecting SDL dummy output. It verifies copied
send/matrix ownership, active/upcoming/new source routing, actual stereo
attenuation without direct-master bypass, preservation of live spatial matrix
updates, matrix invalidation on send changes, NULL/empty sends, malformed channel
counts, allocation failures and cleanup. The default source path is the pinned
ignored extraction; override `WRC4_FAUDIO_SOURCE_DIR` if needed. CI without this
backend verifies pinned patch seams/idempotence and source mismatch rejection
using `python3 tests/project/test_faudio_patch.py --fetch -v`.

`python3 tests/native_audio/run_diagnostics.py` checks the production diagnostic
helpers without SDL, hardware or original media: level statistics, silent flags,
queue bounds/overflow and exact raw-float WAV recording on a separate writer.

For an actual game diagnostic run, use:

```sh
SDL_AUDIO_DRIVER=dummy SDL_AUDIODRIVER=dummy WRC4_AUDIO_DIAGNOSTICS=1 ...
```

The canonical SDL3 variable is `SDL_AUDIO_DRIVER`; both are shown to avoid an
older SDL2-style configuration accidentally enabling speakers. Do not change
system volume or enable audible output while the excessive-gain report remains
unresolved. The probe uses FAudio's public EngineProcedureEXT hook, calls the
normal renderer once and leaves its output unchanged. Original guest effects
remain enabled. Its peak/RMS/nonfinite/over-one statistics cover final output
and float input/output of each original guest XAPO. Totals are cumulative;
`over_one` is a sample magnitude greater than 1, not a claim that the upstream
signal itself has already been clipped. Timing includes guest callbacks/effects
inside native rendering and records callback intervals separately.
For 20-byte public guest-effect parameter blocks, diagnostics also log the first
four Initialize and first four SetParameters calls per effect, with five float
values and their exact DWORD bit patterns. This bounds logging while allowing
authored compressor makeup gain to be distinguished from an adapter conversion.
The forwarding test includes negative zero and NaN payload bits and verifies
that logging leaves every parameter byte unchanged.

All files go to `<private-data>/audio-diagnostics/`. During a run, write a
duration in seconds to `audio-capture.request` there to capture the next blocks,
for example `15`. `WRC4_AUDIO_CAPTURE_SECONDS=15` instead arms a capture at engine
initialization. Each capture is limited to 30 seconds, with at most eight files
and 64 MiB total PCM per engine. Metadata CSVs are capped at 100,000 rows each.
The fixed RAM queue holds eight blocks; overflow drops diagnostic blocks,
increments `diagnostic_dropped` and never stalls audio. Check that counter
before treating a capture as continuous. WAV headers/checkpoints are refreshed
once a second so bounded processes leave usable output. Captures are private,
game-derived artifacts; never stage, upload or distribute them.

Inspect captures before listening:

```sh
python3 tests/native_audio/analyze_capture.py <private-capture.wav>
```

`--quiet-preview` optionally writes an artifact with peak at most -20 dBFS and
RMS at most -30 dBFS. That normalization is only for reviewing the captured
signal; it neither changes nor fixes game gain. The tool never plays audio.
