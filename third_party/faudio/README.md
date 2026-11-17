# F3DAudio spatial calculations

Upstream: https://github.com/FNA-XNA/FAudio

Pinned commit: `0c423758079863fc3044ba26dd00fc89c41f469e`.

Included source: `src/F3DAudio.c`, `include/F3DAudio.h`, and upstream `LICENSE`.
The code is zlib licensed; original notices remain intact.

Original SHA-256 values at this commit:

- `F3DAudio.c`: `3fa8fb6717b30710e82e47c63805754db5f0d80c8dce47d37e2f53a044ca87db`
- `F3DAudio.h`: `20b08c8affd023508d1818996883f0faf539f83dd84fad912937ef5d6bba6e58`
- `LICENSE`: `18325126e220d6898c4a8d1e3896a7b8c0e10e15b9d08bc6630f403bf4981215`

WRC4 modifications to `F3DAudio.c` are marked at its include boundary:
parameter validation returns failure rather than asserting, Calculate
checks validation before producing output, and source LFE channels are dropped
when the destination has no LFE (preventing a negative matrix index).
`FAudio_internal.h` is a small
WRC4 portability shim supplying only libc math, memory, and alignment helpers.
This vendored spatializer subset has no audio backend; the full backend build
is described below. Guest pointers are marshaled separately
by `shims/audio/x3daudio.cpp`; native 64-bit pointers never overlay guest structs.

Upstream does not implement InnerRadiusAngle. Its absent stereo delay output
is supplied by the wrapper using geometric arrival-time differences with a
0.3 world-unit ear spacing. This approximation is not Windows bit parity.

## Full XAudio2 / XACT backend

`shims/audio/native_audio.cpp` uses the full FAudio/FACT implementation from the
same pinned commit through its native SDL3 backend. It does not use SDL2.
`build_backend.sh` fetches the pinned source archive, checks SHA-256
`1fc6b6827a5c5cc4050136dcccd45ec2e3f3695de1704553cef3178082fcc4d1`,
and builds static `libFAudio.a` plus headers/CMake metadata under ignored
`build/deps/<platform>/`. It accepts `macos`, `iphoneos`, `iphonesimulator`,
`switch`, and `switch2`, matching `tools/scripts/build_deps.sh`, which invokes
it after the corresponding SDL3 build. Sources and build output remain under
ignored `build/deps/`; the existing portability subset above is unchanged.
The CMake edit respects the caller-selected Apple deployment target rather than
forcibly replacing it with macOS 10.9. `patch_fact_routing.py` also replaces two
success-only TODOs in the pinned FACT backend with `FACT_routing.c`:
`FACTCue_SetOutputVoices` and `FACTCue_SetOutputVoiceMatrix`. The original TODOs
are visible in the [pinned upstream source](https://github.com/FNA-XNA/FAudio/blob/0c423758079863fc3044ba26dd00fc89c41f469e/src/FACT.c#L2787).

The implementation owns copies of cue sends and per-destination matrices, applies
them to simple, active and upcoming waves, and preserves them for new loop and
variation waves. It releases that storage when the cue is destroyed. A null send
list restores the mastering voice; an empty list explicitly disconnects output.
Changing sends invalidates prior per-destination matrices, following
[XAudio's documented send behavior](https://learn.microsoft.com/en-us/windows/win32/api/xaudio2/nf-xaudio2-ixaudio2voice-setoutputvoices).
Already configured waves preserve live per-wave spatial matrix changes at Play;
new/rerouted waves apply legacy spatial data before explicit destination matrices.
Source channel validation uses actual post-effect voice output channels.
Validation and local allocation failures precede wave updates; an unexpected
downstream native failure is returned, with no promise of a cross-wave atomic
transaction. Native format mismatches encountered on future variations fail
before that wave starts. Existing FAudio/XACT limitations outside these two APIs
remain; this is not a claim of complete Windows audio parity.

The patch changes only ignored copies of the pinned public source, fails on
unknown source seams, and is idempotent. The platform dependency build stamp
includes its content hash so an old unpatched archive is rebuilt automatically.
`python3 tests/project/test_faudio_patch.py --fetch -v` verifies these properties
against the hash-checked public archive without SDL or an SDK. CI runs that check
and the hardware-free diagnostics suite; full real-mixer routing checks require
the static backend as described in `tests/native_audio/README.md`.

For a static SDL3 package already installed locally:

```sh
SDL3_DIR=<static-prefix>/lib/cmake/SDL3 third_party/faudio/build_backend.sh macos
cmake -S tests/native_audio -B build/native-audio-tests -G Ninja \
  -DFAudio_DIR="$PWD/build/deps/macos/lib/cmake/FAudio" \
  -DSDL3_DIR=<static-prefix>/lib/cmake/SDL3
cmake --build build/native-audio-tests -j2
ctest --test-dir build/native-audio-tests --output-on-failure
```

The full backend's public headers must come from its own install prefix. Do not
compile its source against this directory's small `FAudio_internal.h` shim.
Do not force-load the full static archive alongside the standalone F3DAudio
object: both provide F3DAudio symbols. Normal static linking resolves the
already-defined spatializer without pulling the archive's duplicate object.

`SDL3_DIR` must identify the selected platform's static package. Switch builds
use `$DEVKITPRO/cmake/Switch.cmake`; Switch 2 uses
`$DEVKITPRO/libounce/cmake/Switch2.cmake`. Further CMake arguments may follow the
platform. `WRC4_FAUDIO_PREFIX` and `WRC4_FAUDIO_BUILD_DIR` select isolated output
locations; this development session validated an isolated macOS overlay in
`build/deps/macos-faudio/`. Only that macOS backend has been built and tested
here; iOS and console routing is configuration, not hardware validation.
