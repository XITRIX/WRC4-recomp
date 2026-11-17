# WRC4 port status

Evidence checkpoint: November 17, 2026. The complete default lift compiles and
links as a native ARM64 macOS executable. All selected DLLs initialize, and
startup enters WRC4.exe at `0x0062DDEC`, reaches WinMain, and completes the
original noninteractive configuration initialization. It creates a native
640×480 Metal-backed D3D9 window/device and presents an animated loading indicator.
Original guest audio effects lock and execute enabled processing through FAudio.
It has not reached the game menu. Gameplay, audible game output, saves and
controller behavior remain unvalidated.

The supplied Steam files are read locally and never tracked or uploaded.

## Architecture implemented

- Independent Git repository, pinned source dependencies, full installation and
  generated-output exclusions, staged-blob audit and local pre-commit hook.
- Four default SHA-verified modules: WRC4.exe, Engine.dll, LauncherDialogDLL.dll
  and the original Microsoft d3dx9_43.dll. `tools/extract_directx.py` extracts
  the latter from a user-owned June 2010 DirectX CAB into ignored
  `build/runtime-dlls/`, without running an installer. Runtime DLLs and generated
  C are local build inputs, not repository contents.
- Native offline Steam compatibility with persistent local stats/achievements.
  It does not authenticate a Steam account or provide online services, overlay
  or DLC. The original steam_api.dll and D3DCompiler_43.dll are optional inputs
  in `config/optional-modules.json`, outside the default registry.
- Named/ordinal/data exports, export-seeded code discovery, namespaced generated
  metadata, IAT dispatch, HIGHLOW rebasing and module range validation.
- Dependency-ordered DLL startup, TLS callbacks, module TLS for main/worker
  threads, thread notifications and dynamic lookup of registered guest exports.
- Direct3D 9 guest bridge and Apple/Switch platform infrastructure inherited
  from Dirt2. Dirt2 guest-address hooks, fixed shader packs and worker-map patches
  are removed. Configured paths are DXVK/MoltenVK on Apple, DXVK/NVK on Switch 1
  and DXVK/OunceVK on Switch 2. The macOS run presents animated loading frames;
  menu rendering and the other platform paths remain unvalidated.
- Win32 compatibility added for startup includes module/CRT services, memory and
  synchronization, Global/Local memory, files/profile/version resources, mapped
  PE resource lookup, logical window state and classic-theme GDI metadata.
- DirectSound secondary-buffer PCM mixing through SDL3 and X3DAudio spatial
  calculations backed by pinned FAudio source. DirectSound opens playback
  hardware on Play, so capability enumeration does not acquire every host device.
- Native XAudio2.7/XACT3.7 engines, banks/cues/waves, streaming and reverb use the
  pinned SDL3 FAudio/FACT backend. The supplied menu XWB produces nonzero mixer
  samples in a separate test. Actual startup initializes FACT with the original
  global settings and runs original guest XAPO effects through FAudio, including
  enabled Process callbacks on a separate audio thread. Audible game output
  remains unvalidated.
- DirectShow filter-graph playback backed by real ASF/WMV/WMA decoding. Real
  menu-background and intro files pass independent guest-COM RGB/PCM delivery,
  pause, seek, rewind and EOF checks. Engine integration remains unobserved.
- Native callback threads can acquire their own guest CPU, stack, TEB and module
  TLS, with DLL attach/detach notifications and cleanup. Seven synthetic module
  scenarios pass, including reentrant foreign-thread notification checks.
- MSXML DOMDocument/Node/Element operations backed by pinned MIT pugixml, with
  real BSTR/VARIANT ownership and the launcher's observed conversions. The original
  embedded string table now loads successfully in native configuration startup.
- Game-file writes use private copy-on-write settings/log storage. Original
  assets and runtime overrides remain read-only; private profile writers use the
  same destination validation. The observed private temporary-cache deletion
  succeeds through the bounded `SHFileOperationA` implementation.
- XInput named/ordinal dispatch uses the observed guest ABI: ordinal 5 is
  one-argument Enable, and ordinal 6 is the three-argument audio-device GUID
  query. The earlier mismatched stack cleanup is corrected.

## Current default lift

The cached base lift below contains 151,774 functions and 7,028,118 instructions.
The current generated registry adds 77 supplemental entries (1,585 instructions),
giving 151,851 combined function-table entries and 7,029,703 instructions in the
module metadata. This includes entries awaiting the next build/run; generated
entries alone do not prove execution. Selective replacement bodies are recorded separately; these
metadata totals do not count replacement instructions as additional discovered
code. None of these counts measures executed coverage.

The cached base-module reports contain:

| Module | Lifted functions | Imports | Exports | Lift base |
|---|---:|---:|---:|---|
| WRC4.exe | 111,491 | 1,795 | 2 | 0x00400000 |
| Engine.dll | 19,000 | 262 | 17,785 | 0x10000000 |
| LauncherDialogDLL.dll | 13,259 | 623 | 20 | 0x20000000 |
| d3dx9_43.dll | 8,024 | 191 | 329 | 0x30000000 |

These static discovery counts include gap-scanned false entry points and do not
measure executed code or gameplay coverage. Unsupported-instruction trap sites remain
in the reports, including decoded data/unreachable candidates; those counts
must not be interpreted as a list of executed failures. Unsupported instructions
stop explicitly rather than acting as NOPs.

The original launcher prefers 0x10000000, overlapping Engine.dll. All 58,760
launcher HIGHLOW fixups were independently checked against a real-file loader
harness, without modifying the installation. D3DX9 is also rebased in memory.
Old ignored `generated/steam/` or `generated/d3dcompiler/` directories may remain
from analysis; only the combined source list and registry select build inputs.

## Observed native startup

The complete default module set compiles and links to an approximately 434 MiB
Mach-O ARM64 executable using the local Dirt2 dependency cache. The current
startup-debug build uses `WRC4_GENERATED_OPT_LEVEL=0`; the project default is 2.
The executable and logs remain ignored.

The November 17 checkpoint passes DLL and EXE CRT startup, reaches WinMain,
enumerates graphics/audio devices and completes the original configuration
initializer, including the MSXML string-table parser. Private `Temp/Wrc4` cache
cleanup succeeds. Startup reads the installation archives, creates the actual
640×480 D3D9 device through DXVK/MoltenVK/Metal, and successfully constructs the
real XACT3.7 and XAudio2.7 COM engines. FACT initialization returns success using
the original 2,130-byte global settings. The original custom effects' public
LockForProcess and enabled Process methods now execute successfully through the
guest32 FAPO adapter. This fixes the earlier failed custom effect chain and the
resulting missing DSP-line/null RMS lookup; no effect is bypassed.

The original inflate computed-jump failure at `0x008D3D33` was resolved by a
selective complete-function relift, without bypassing decompression. The native
run then executed its first D3D9 Present. Local captures at frames 1, 120, 240
and 360 show changing white/gray bars at the bottom left of the black 640×480
loading screen. The captures demonstrate an animated loading indicator; the
menu remains unreached. Captures stay under ignored `build/screenshots/` and
are not source-repository assets.

The latest inspected `build/boot.log` ends on worker-thread unknown target
`0x00768260` (return address `0x00820459`), a thin vtable jump stub during loading.
That entry is seeded for rebuilding; its successful execution is not yet
established at this checkpoint. Supplemental/selective lifting work continues;
a successful build or generated replacement alone does
not establish that the next run passes this boundary. Observed missing entries
are managed by `config/main/entries.txt` and `tools/supplement_game.py`; selective
replacement preserves the original image and replaces the affected generated
function bodies. No menu has been observed.

The VFS maps `C:\WRC4` to read-only installation reads with a private settings
overlay. Writes are limited to supported small settings/log files; archive and
asset writes fail. Other Windows profile paths use private data storage, and a
save-directory override redirects only saves. Canonical containment and
symlink/hardlink checks also apply to direct private writers. Deletion is
limited to private files without an original-backed counterpart; unsupported
overlay deletion/whiteouts fail explicitly.

The earlier four-game-module import snapshot and its unresolved-slot total are
obsolete: both the default module set and host API coverage have changed.
Import resolution is still incomplete; no current aggregate count is asserted.
An import-table scan does not establish which calls execute on startup.

## Verified independently

Most tests use synthetic fixtures and production-source harnesses without game
payloads. The separately identified media checks read user-owned assets locally
and do not distribute them. Local passing results cover:

- 12 project tests: PE bounds/import/export parsing and staged game-leak checks,
  including renamed copies and staged contents differing from the working tree.
- Seven module runtime scenarios using the real loader, memory, heap, dispatcher
  and thread code: mapping/rebase, hash mismatch, overlap, malformed layout,
  failing DLL attach and disabled thread notifications. They include
  named/ordinal binding, host resolver precedence, initialization order and
  independent TLS copies (`tests/modules`).
- Generated C imported calls/tailcalls through a bound IAT after rebasing;
  module namespaces, exports and malformed inputs. XADD covers 11,264
  arithmetic/alias cases and 200,000 contended increments; lifter regressions
  also exercise flags needed by the actual CRT startup (`tests/lifter` and
  `tools/recomp/tests`).
- Guest ABI and state tests for MSVCRT allocation, data exports, formatting,
  x87 math, initializers and callbacks; Win32 module lookup, baseline file/locale
  services, INI write redirection and offline network failures
  (`tests/{msvcrt,win32,win32_baseline,profile,network}`).
- Memory/heap information, named A/W waitables, extended waits and real
  Global/Local memory buffers, stable movable handles, lock counts, reallocations
  and invalid-handle errors (`tests/win32_memory_sync`).
- Bounds-checked mapped PE resource lookup and string loading, version-info
  parsing, A/W conversion and output canaries (`tests/{resources,version}`).
- Logical window/class/message state and noninteractive launcher-hook behavior
  (`tests/win32_user32`); classic theme colors, stock/custom object metadata,
  fonts/pens/brushes, selection lifetime and independent DC state (`tests/gdi`).
  These establish virtual Win32 state, not GDI text or native UI rendering.
- DirectSound PCM sample output and SDL queueing under the dummy audio driver,
  buffer locking/cursors/looping/notifications/refcounts and spatial guest ABI
  (`tests/dsound`), including active-callback teardown races. Physical playback
  and WRC4 audio remain untested.
- Real FAudio/FACT mixing, guest32 voice/bank/cue/wave interfaces, streaming,
  callbacks on independently attached guest thread contexts and native reverb
  (`tests/native_audio`). A local original menu XWB streaming test produces
  nonzero PCM under SDL dummy audio. This does not demonstrate audible playback
  from the running game. Custom asynchronous XACT I/O and several
  loose-wave/debug interfaces remain unsupported.
- Real guest IXAPO2.7/IXAPOParameters COM ownership, adjusted interface pointers,
  registration properties, supported/nearest formats, initialization/reset/frame
  calculations, repeat locks and in-place/separate enabled/disabled PCM processing
  (`tests/native_audio`). The production FAudio submix routes PCM through a guest
  gain effect and verifies transformed output, canaries, balanced teardown,
  preserved CPU state and independent callback TEB. The adapter bounds locked
  buffers to 64 inputs/outputs, 64 channels and 64 MiB per direction, and effect
  parameters to 64 KiB; unsupported sizes fail explicitly. The normal and
  trace-enabled production harnesses pass. This complements observed original
  game effect callbacks without establishing final menu sound.
- Real ASF/WMV/WMA decoding and guest DirectShow delivery, pause/seek/rewind/EOF
  checks for the supplied menu background and intro (`tests/video`). The intro produces real
  nonzero audio; the menu-background source itself is silent. Engine-driven
  video playback has not been observed.
- Raw UTF16 BSTR allocation/length/reallocation, guest32 16-byte VARIANT
  ownership, deep copies, guest COM AddRef/Release, output canaries and the
  observed BSTR-to-BSTR/UI4 conversions (`tests/automation`). Owned non-null
  SAFEARRAYs, records and general locale coercion are unsupported. Pugixml-backed
  MSXML DOM tests cover the bounded launcher parser interface (`tests/msxml`),
  not the complete MSXML API.
- Production XInput ordinal stack cleanup with caller-word/output canaries,
  enabled/disabled state, cached rumble restoration and deterministic SDL input
  boundaries (`tests/xinput`). No physical controller validation is implied.
- Private install copy-on-write/save mapping and guarded private cache deletion
  (`tests/{vfs,shell_fileops}`), including rejection of writes/removals outside
  supported private destinations.
- Local offline Steam profile/callback behavior (`tests/steam`); six host
  allowlisted Switch packaging/source-preparation tests and synthetic DXVK cache
  reader tests under ASan/UBSan, without a captured game shader cache.
- Existing dispatcher regression: four million colliding lookups and cache
  invalidation across threads.

The CMake compatibility suites build the corresponding production sources;
their passing results are narrower than end-to-end game validation. CI runs a
subset of host checks without fetching or uploading proprietary inputs.

## Remaining work

- Reach the game menu from the EXE entry point, addressing observed discovery,
  Windows API and guest execution failures. The current missing loading target
  is a blocker, not an acceptable end state for the requested port.
- Exercise the original D3DX9 effects/texture paths and any shader compiler
  dependency; neither their presence nor completed CRT startup proves them.
- Validate the real engine's DirectShow and XAudio2.7/XACT3.7 integration; other
  media/playback paths remain subject to runtime evidence beyond successful
  audio initialization and effect processing.
- Validate graphics, audible game output, input, saves and a complete playable
  stage on macOS.
- Build, sign/install and test on iOS devices. Build with the Switch 1 and
  Switch 2 SDKs and validate on hardware. Presets, shared platform code and
  allowlisted packaging are not evidence of a working port on those targets.
- Dynamic DLL unloading/process-detach and loader-lock behavior for threads
  created within DllMain remain incomplete.

Use `WRC4_RUNTIME_DIR=<runtime-dll-folder> wrc4 --game <folder> --verify-modules`
after building to check input identities, map/rebase the configured modules and
list unresolved host imports without starting SDL/graphics or guest startup.
Exit 3 means modules mapped but host APIs remain unresolved; exit 1 reports a
loading failure. Re-run it against the current binary rather than reusing an
older import count.

For a bounded windowed diagnostic, use
`python3 tools/run_macos.py --seconds 15 --screenshots --sample-after 5`.
The helper selects private `build/run/data`, preserves previous boot logs, and
saves backbuffers under `build/screenshots/`. `--trace` enables API/audio COM
type, slot, argument, caller and result diagnostics; it is disabled by default.
The renderer dumps the first backbuffer and every 120th Present by default;
`--screenshot-every` and `--screenshot-count` control that capture span. A timeout
or a moving loading indicator does not satisfy the required menu milestone.
