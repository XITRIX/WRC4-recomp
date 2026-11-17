# WRC 4 Recompiled

Work in progress: static recompilation of the supplied Steam PC release of
WRC 4 from x86 to portable C, using the DiRT 2 recompilation toolchain.
The targets are **macOS ARM64, iOS ARM64, Nintendo Switch, and Switch 2**.
The native ARM64 macOS build renders at 1920×1080, opens the four main Options
pages and drives actual Quick Stage races. Menu video plays through the
Metal-backed D3D9 renderer. The excessive race-audio gain was traced to
missing cue routing and corrected; the user confirms the restored volume is good.
Conservative asynchronous pipeline compilation removes the reported long freezes
in the tested cold Sweden race. Shorter frame-time tails remain under investigation.
Pause camera settings and Gamma Correction also open. The user completed a
Finland stage on Switch 2 at 720p; a captured driving interval averages 32.8 FPS.
The user confirms the revised in-game Quit path works. Its native graphics screen and profile setup open.
iOS and Switch 1 hardware remain unvalidated. See [status](docs/STATUS.md) for evidence and current blockers.

The local game stays in `WRC 4/` and is ignored in full. All lifted code,
analysis, caches and build output are also ignored. A pre-commit audit checks
staged contents, including renamed copies of installed files. Do not force-add
proprietary material. Each user supplies their own matching Steam installation.

```sh
git config core.hooksPath tools/project/hooks
python3 tools/project/audit_repo.py --require-game
```

## Build the host recompiler and lift

Requires CMake 3.25+, Ninja, Python 3.10+, and a C++20 compiler with `std::format`.
The host tool fetches pinned Zydis sources. No graphics SDK is needed for this step.

```sh
cmake --preset host-tools
cmake --build --preset host-tools
python3 tools/project/inventory_game.py "WRC 4"
python3 tools/extract_directx.py --redist-dir "<your DirectX June 2010 CAB folder>"
python3 tools/lift_game.py
```

`config/modules.json` pins four default modules: `WRC4.exe`, `Engine.dll`,
`LauncherDialogDLL.dll`, and the original Microsoft `d3dx9_43.dll`. The extraction
helper verifies the D3DX9 DLL from the user's DirectX June 2010 CAB and writes it
only to ignored `build/runtime-dlls/`; no installer is run or DLL distributed.
The lift verifies every input, analyzes/lifts each module independently, and
writes a combined source list and module registry under `generated/`.
`Engine.dll` and `LauncherDialogDLL.dll`
have conflicting preferred bases: the launcher is lifted at `0x20000000` and the
runtime applies its HIGHLOW relocations to the original file in memory. The
original files are never patched. D3DX9 is lifted at `0x30000000`. The current
base lift contains 151,774 functions. The current generated registry adds 564
supplemental functions (3,946 instructions), giving 152,338 combined function-table
entries. Selective relifting replaces 400 main-module function bodies across
125 copied chunks and 104 D3DX9 bodies across five copied chunks. Replacement instructions are not added again to the
discovery totals; these counts include false entry points and do not measure
executed coverage.

Steam imports use a native offline profile with persistent local stats and
achievements. Online services, overlay and DLC are unavailable. The original
Steam DLL remains an optional analysis input in `config/optional-modules.json`,
alongside `D3DCompiler_43.dll`; neither is in the default module registry. Movie
texture transfer is exercised; D3DX9 effects and shader compiler paths need
further validation.
DirectShow WMV/WMA decoding and FAudio-backed XAudio2/XACT have independent
component tests. Actual startup initializes FACT and runs the original guest
XAPO effects, including enabled processing on an independently attached audio
thread. The original renderer now receives decoder frames through its preferred
sample allocator, and menu video continues after EOF/seek/restart. Audible game
output now uses corrected cue routing and has passed a user volume check;
engine-sound authenticity remains uncertain.
Unsupported execution stops with diagnostics.
See [status](docs/STATUS.md) for the evidence and remaining work.

Windows settings, logs and temporary files use private storage selected by
`WRC4_DATA_DIR` (by default `~/Library/Application Support/WRC4Recomp` on Mac).
Installation settings use a bounded copy-on-write overlay; original assets and
runtime DLL inputs stay read-only. The observed private cache cleanup succeeds.
Save-directory redirection affects saves only, rather than all profile storage.

## Platform builds

The shared approach is guest x86 state and memory → lifted C → native ARM64,
with Windows APIs replaced by host bridges. WRC4 uses Direct3D 9. The configured
renderer paths are DXVK → MoltenVK → Metal on Apple, DXVK → NVK on Switch,
and DXVK → OunceVK on Switch 2. Native macOS startup has created the real
Metal-backed D3D9 device and rendered the original main menu with its animated
background. iOS and both console paths still require device builds and hardware
validation. macOS driving is observed, but stable gameplay pacing is not yet established.

For Apple, build dependencies after initializing the pinned submodules:

```sh
git submodule update --init --recursive
# Homebrew build tools: cmake ninja meson glslang pkg-config
tools/scripts/build_deps.sh macos iphoneos
tools/scripts/build_graphics.sh macos iphoneos
cmake --preset macos-arm64
cmake --build --preset macos-arm64
WRC4_RUNTIME_DIR="$PWD/build/runtime-dlls" ./build/macos-arm64/wrc4 --game "$PWD/WRC 4" --verify-modules
WRC4_RUNTIME_DIR="$PWD/build/runtime-dlls" ./build/macos-arm64/wrc4 --game "$PWD/WRC 4"
```

Leave out `iphoneos` for a Mac-only dependency build. macOS packaging:
`tools/scripts/package_macos.sh`. iOS: configure/build with the `ios` preset,
then `WRC4_TEAM=<team> WRC4_BUNDLE_ID=<id> tools/scripts/package_ios.sh unsigned`
or the script's signed device mode. The app's Documents folder accepts the user's
`WRC 4` installation via Finder/Files. Packaging does not embed the game.

Switch 1 uses the isolated NVK SDK setup and `switch` preset:

```sh
tools/scripts/build_deps.sh switch
tools/scripts/build_switch_dx11.sh
```

The inherited helper name describes the graphics SDK build; the WRC4 game
uses its D3D9 bridge. It requires the appropriate devkitPro toolchain and NVK
SDK container support. Launch through title takeover. Switch 2 requires the
libounce/OunceVK SDK at `DEVKITPRO` and uses `tools/scripts/build_switch2.sh` /
`switch2` preset. Copy user-owned game files separately to
`sdmc:/switch/wrc4/WRC 4`. Switch builds include a Borealis graphics screen with
resolution, VSync, anti-aliasing, Don't show on launch and Start. Holding Minus
while opening the NRO shows it again. The user has completed a Finland stage on
Switch 2 at 720p and confirms clean in-game exit; measured racing performance is
about 33 FPS in the captured interval and remains under investigation.

## Verification

```sh
python3 -m unittest discover -s tests/project -v
python3 tools/recomp/tests/module_smoke.py build/host-tools/tools/recomp/recomp
python3 tests/steam/run_offline.py
cmake -S tests/modules -B build/module-tests -G Ninja
cmake --build build/module-tests
ctest --test-dir build/module-tests --output-on-failure
python3 tools/project/audit_repo.py --require-game
```

For fast startup debugging, configure with `-DWRC4_GENERATED_OPT_LEVEL=0`;
normal builds default to optimization level 2.

`python3 tools/run_macos.py --seconds 15 --screenshots` runs a bounded windowed
diagnostic with private data under `build/run/data`. It writes `build/boot.log`,
preserves older logs under `build/boot-history`, and dumps the first and periodic
backbuffers under `build/screenshots`. Add `--trace` for Win32/audio COM arguments,
results and callers, or `--sample-after 5` to capture native thread stacks while
the process is alive. Captures and logs remain ignored. The verified menu
checkpoint is documented in [status](docs/STATUS.md); a loading frame or timeout
alone is insufficient evidence for a new milestone.
See [display configuration](docs/DISPLAY.md) for the private resolution settings,
and [native testing](docs/TESTING.md) for optimized builds, live test input and
frame-time measurements.

The synthetic module tests run the real lifter and loader without game data.
They cover IAT dispatch, exports, rebasing, module/TLS initialization and invalid
inputs. Separate production-source compatibility suites cover CRT calling
conventions, memory/synchronization, mapped PE resources, version/profile data,
logical window/GDI state, BSTR/VARIANT ownership, pugixml-backed MSXML, private
file writes/deletes, XInput ordinal ABI, DirectSound/X3DAudio, XAudio2/XACT,
original-style guest XAPO interfaces and DirectShow delivery. Audio tests use
SDL's dummy driver and verify actual PCM
samples; they do not establish audible game output. Tests decoding user-owned
media read it locally and are separate from synthetic CI checks. The macOS menu
milestone is independently verified from the actual native backbuffer, rather
than inferred from these component tests. CI does not upload or fetch private
game files. See [status](docs/STATUS.md) for test locations and observed results,
and [source provenance](docs/PROVENANCE.md).
