# WRC4 recompilation

The user requires macOS ARM64, iOS ARM64, Nintendo Switch and Switch 2 targets.
This port uses the neighboring Dirt2 toolchain; do not modify the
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

## Current testing preference

The user interrupted an audible Mac test during a call, then explicitly said
sound is fine again. Speaker tests may use the saved low in-game volume already
confirmed comfortable; do not change system/call volume. Automated console
launch remains outside the current build-and-copy request. CUA `getApp` may
launch a closed game without runner settings; automatic approval review rejected
that optional binding during the muted-call test. Prefer the purpose-built native
test channels and verify the active process before UI inspection.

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

At the November 17 settings/race checkpoint, optimized native macOS renders
1920×1080 and opens Game, Control, HUD and Audio Options with representative
value edits. Actual Quick Stage driving is captured under
`build/evidence/race-first-drive/`. The pinned FACT cue send/matrix stubs caused excessive gain by bypassing the
game's processing buses; the tracked backend patch now routes them correctly.
All seven original volume sliders are at two bars for testing. Fresh driving
PCM has peak 0.5804, RMS 0.0984, no over-range/nonfinite samples. The user explicitly
approved restoring speaker audio for a short listening test and confirms the
volume is good; engine-sound authenticity remains uncertain. Use both `SDL_AUDIO_DRIVER=dummy` and
`SDL_AUDIODRIVER=dummy` for further unverified-gain diagnostics.
Conservative async pipeline compilation is now enabled by default on macOS.
A completed cold Sweden stage has no user-observed long freezes or missing
geometry; smaller CPU-side frame tails still need clean measurements. Gamma
Correction and pause Camera settings also open. Clocks and the
unchanged original engine timer track wall time; do not rescale them to hide
presentation stalls. Real inactive-window throttling is intentional.

Win32 thread-priority hints change CPU scheduling only. On Apple, negative
hints retain DEFAULT QoS with relative bias; do not map them to UTILITY or
BACKGROUND, which also changes resource/I/O policy. A real asset loader uses
THREAD_PRIORITY_IDLE. Foreign SDL/CoreAudio callbacks retain their native role.
The application-side Present limiter is experimental/opt-in, not the default.

Treat `docs/STATUS.md` as an evidence checkpoint, and confirm the latest local
log before repeating a blocker or claiming a new milestone. Change source/config,
then relift/rebuild as needed; do not patch generated guest C to skip failures.
Use the supplemental/selective lift tooling for observed missing code while
preserving guest register/flag semantics. Current metadata records the
151,774-function base plus 564 supplemental functions (3,946 instructions),
with 400 main-module bodies replaced across 125 copied chunks and 104 D3DX9
bodies across five copied chunks. Function-table counts are discovery metadata,
not executed coverage. Ancillary replay controls, engine-sound authenticity, sustained stable
frame pacing and Apple mobile/Switch 1 gameplay remain unvalidated. The user
completed Finland at 720p on Switch 2 but reports sub-60 FPS and lag. The user
confirms the direct Horizon application-exit request fixes in-game Quit.
Retrieve the diagnostic stage's logs before attributing the performance limit.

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
DirectShow must preserve the renderer's preferred allocator and return every
issued sample through its public Release method. Seek/replay needs serialized
BeginFlush/EndFlush, allocator Commit and NewSegment, with segment-relative
timestamps and first-sample discontinuity. Publish EOF before original callbacks
can synchronously notify completion. A successful Receive alone does not prove
texture upload or presentation; inspect the native backbuffer for graphics claims.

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

Switch prelaunch UI uses Moonlight-Switch's pinned public Borealis fork prepared
by `tools/scripts/prepare_borealis.py`. Keep it before guest initialization and
fully destroy its renderer before DXVK starts; Switch 2 also requires releasing
the VI2 layer before reopening GPU access. Hold Minus overrides the private
show-on-launch preference. Standard/controller fonts come from console services,
not copied font files. Native graphics writes retain VFS/link guards and unrelated
INI content. FFmpeg media input uses custom read-only stdio AVIO, because `sdmc:`
is a native device prefix rather than an FFmpeg URL protocol.

Switch text-entry integration is in `shims/game/text_dialog.cpp`: observe the
pinned original InputDialogKeyboard FRM_NAV_EN event, then defer OSK until update
returns. Keep original bodies through selective hooks; never infer text focus
from generic keyboard polling or write the editor/profile buffer directly.
Prefill via public GetText/limits, Clear through its public method, queue accepted
characters through original validation, and use original confirm/back actions.
Keep token checks across modal calls and retire pending input on original exit
and destruction. Host input snapshots are event-invalidated with a bounded
5 ms cache; one editor scan must not dispatch hundreds of main-thread queries.
Use selective incremental grafting for new hooks to preserve existing compiled
body/header hashes; full-mode regeneration may reflect newer lifter changes.
