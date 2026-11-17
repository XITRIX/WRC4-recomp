# WRC 4 Recompiled

Work in progress: static recompilation of the supplied Steam PC release of
WRC 4 from x86 to portable C, using the DiRT 2 recompilation toolchain.
The targets are **macOS ARM64, iOS ARM64, Nintendo Switch, and Switch 2**.
The complete default lift builds as a native ARM64 macOS executable. Startup
passes DLL/CRT initialization, reaches WinMain, completes the original
configuration initializer, and presents an animated 640×480 loading indicator
through the Metal-backed D3D9 window/device. Original guest audio effects now
execute through the real FAudio mixer. Startup is still blocked by missing guest
code during loading. The game menu has not been reached; gameplay has not been
validated.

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
base lift contains 151,774 functions. The current generated registry adds 77
supplemental entries (1,585 instructions), giving 151,851 combined function-table
entries; some entries are pending the next startup run. These discovery counts
include false entry points and do not measure executed coverage.

Steam imports use a native offline profile with persistent local stats and
achievements. Online services, overlay and DLC are unavailable. The original
Steam DLL remains an optional analysis input in `config/optional-modules.json`,
alongside `D3DCompiler_43.dll`; neither is in the default module registry. D3DX9
effects, texture and compiler paths have not yet been validated by the game.
DirectShow WMV/WMA decoding and FAudio-backed XAudio2/XACT have independent
component tests. Actual startup initializes FACT and runs the original guest
XAPO effects, including enabled processing on an independently attached audio
thread. Audible game output and engine video playback remain unvalidated.
Unsupported execution stops with diagnostics.
See [status](docs/STATUS.md) for the latest observed startup boundary.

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
Metal-backed D3D9 device and presented a loading indicator; no menu has been
observed. iOS and both console paths still require device builds and hardware
validation.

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
`sdmc:/switch/wrc4/WRC 4`. Neither console build has been hardware-tested here.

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
the process is alive. Captures and logs remain ignored; loading frames are not
evidence that the menu has been reached.

The synthetic module tests run the real lifter and loader without game data.
They cover IAT dispatch, exports, rebasing, module/TLS initialization and invalid
inputs. Separate production-source compatibility suites cover CRT calling
conventions, memory/synchronization, mapped PE resources, version/profile data,
logical window/GDI state, BSTR/VARIANT ownership, pugixml-backed MSXML, private
file writes/deletes, XInput ordinal ABI, DirectSound/X3DAudio, XAudio2/XACT,
original-style guest XAPO interfaces and DirectShow delivery. Audio tests use
SDL's dummy driver and verify actual PCM
samples; they do not establish audible game output. Tests decoding user-owned
media read it locally and are separate from synthetic CI checks. These checks
do not establish a working game renderer or menu. CI does not upload or fetch
private game files. See [status](docs/STATUS.md) for test locations and observed
results, and [source provenance](docs/PROVENANCE.md).
