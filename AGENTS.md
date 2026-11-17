# WRC4 recompilation

The user requires macOS ARM64, iOS ARM64, Nintendo Switch and Switch 2 targets.
This is an initial port using the neighboring Dirt2 toolchain; do not modify the
Dirt2 working tree while working on WRC4. Read README.md, docs/STATUS.md and
config/modules.json before changing the lift/runtime.

## Source and game separation

- `WRC 4/` is the user's original installation. Read it in place; do not patch,
  move, stage, upload or include its files in source archives or CI artifacts.
- `generated/` and `build/` contain game-derived C, reports, shaders, caches and
  binaries. They stay ignored. Change the lifter/configuration, not generated C.
- Never use force-add to bypass the game/output ignore rules. Before a commit,
  run `python3 tools/project/audit_repo.py`; add `--require-game` when the local
  installation is available. CI runs without that flag.
- Use synthetic fixtures for tests. Metadata/hashes may be tracked; original
  executables, DLLs, assets, extracted resources and captured shaders may not.
- Packaging must use an allowlist and must not include game data. See the shared
  Switch packager and its tests. No Dirt2 shader packs or guest-address patches.

## Implementation

The default registry in `config/modules.json` lifts WRC4.exe, Engine.dll,
LauncherDialogDLL.dll and the original Microsoft d3dx9_43.dll. The launcher is
rebased to 0x20000000 because it overlaps Engine.dll at its preferred base;
D3DX9 uses 0x30000000. Maintain exports, IAT dispatch and TLS/DLL initialization.
`tools/extract_directx.py` extracts hash-verified runtime DLLs from user-owned
CABs into ignored `build/runtime-dlls/`. Do not distribute these DLLs.

Steam calls use `shims/steam/offline.cpp`, a native local profile with persistent
stats/achievements and no online authentication, overlay or DLC. The original
steam_api.dll and D3DCompiler_43.dll are optional analysis/lift inputs described
in `config/optional-modules.json`; they are not default runtime modules.
The supplied engine uses D3D9. A native DX11 SDK diagnostic is not a game port.

Use the existing host APIs where correct; unsupported APIs should fail clearly
rather than return invented success. Do not infer game behavior from a successful
lift, link, static coverage count or generic renderer test.

Route Windows writes through the VFS: `prepare_write` for mapped destinations,
`writable_host_path` for direct private writers, and `removable_path` for
deletion/rename sources. Preserve canonical-path, symlink and hardlink checks.
The installation is read-only, with a private overlay for allowed small settings;
asset writes and original-backed deletion are unsupported. Save-directory
redirection must not redirect all settings, logs and temporary files.

At the documented November 17 startup checkpoint, the 151,774-function base
lift builds as native ARM64. The current generated registry adds 77 supplemental
entries (1,585 instructions), including entries awaiting the next startup run.
DLL/CRT initialization, WinMain and noninteractive configuration pass. Native
startup creates a 640×480 Metal-backed D3D9 window/device, initializes FACT,
executes original guest XAPO LockForProcess and enabled Process callbacks, and
presents an animated loading indicator (frames 1/120/240/360 captured).
The latest inspected run stops at missing guest target `0x00768260`, a thin
vtable jump stub now seeded for rebuilding. The menu has not been reached. Treat
`docs/STATUS.md` as an evidence checkpoint, and confirm the latest local log
before repeating a blocker or claiming a new milestone. Change source/config,
then relift/rebuild as needed; do not patch generated guest C to skip failures.
Use the supplemental/selective lift tooling for observed missing code while
preserving guest register/flag semantics. Selective replacement of the original
inflate routine has passed its earlier computed-jump blocker; further loading
targets remain under investigation. Function-table counts are discovery
metadata, not coverage.

Verify named and ordinal API signatures against the actual guest ABI. In
particular, xinput1_3 ordinal 5 is one-argument XInputEnable; ordinal 6 is the
three-argument audio-device GUID query. Foreign native callbacks need their own
guest CPU/TEB/TLS through `rt::attach_foreign_thread` and balanced detach, never
the main thread's CPU. BSTRs and VARIANTs require guest32 ownership and raw UTF16
semantics, including embedded NULs; unsupported conversions must return errors.
Guest XAPO adapters must call the public stdcall interfaces, preserve adjusted
IXAPOParameters pointers and COM ownership, and marshal guest32 format/buffer
descriptors. Private effect methods may use ECX/thiscall; let the original public
wrapper invoke them. Preserve in-place PCM aliasing and preallocate processing
buffers at LockForProcess; do not discard effects or substitute silent success.

## Useful checks

```
cmake --preset host-tools
cmake --build --preset host-tools
python3 tools/recomp/tests/module_smoke.py build/host-tools/tools/recomp/recomp
python3 tools/recomp/tests/xadd_smoke.py build/host-tools/tools/recomp/recomp
python3 -m unittest discover -s tests/project -v
python3 tools/scripts/test_switch2_tools.py
python3 tests/steam/run_offline.py
cmake -S tests/modules -B build/module-tests -G Ninja
cmake --build build/module-tests
ctest --test-dir build/module-tests --output-on-failure
```

Use `tools/lift_game.py` for a verified complete multi-module lift. After building,
`wrc4 --game <folder> --verify-modules` maps the real modules without starting
SDL or guest code; exit 3 identifies unresolved host-import slots. Update the
status document with observed results and remaining blockers. Hardware results
for Apple mobile and either console require tests on those devices.

Additional compatibility suites live in `tests/{win32,win32_baseline,
win32_memory_sync,win32_user32,msvcrt,profile,network,resources,version,gdi,dsound,
native_audio,automation,msxml,xinput,vfs,shell_fileops}`.
Each has its own CMake project. Use the relevant production-source synthetic
suite for changed semantics; preserve guest calling conventions, error codes,
buffer bounds and real state transitions. SDL dummy audio tests verify mixer
samples and queueing, not physical playback or game audio. Logical GDI metadata
does not imply native window drawing or text rendering.
