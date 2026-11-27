# WRC4 port status

The November 26 Switch 2 rebuild uses the updated SDK at `/opt/devkitpro`,
with freshly rebuilt DXVK, FAudio, FFmpeg and application sources. Build
`79e86d7cc0b0` is installed at `sdmc:/switch/wrc4/wrc4.nro`; the entire
368,420,812-byte executable passed staged FTP readback before activation.
The embedded icon matches the project JPEG. The previous executable is
backed up on the console, the remote environment is unchanged, and the
application-only upload excludes game assets and saves. SDK identities,
build logs, package checks and the deployment report are recorded under
`build/sdk-20261126/`. No console launch or gameplay test was performed.

The November 26 Career crash log stops at an unregistered WRC4.exe callback
`00CA8550`, called from `00C554A5` through vtable `00EEA604` slot 1.
The pinned executable decodes this routine as `MOV EAX,011760D8; RET`.
The supplemental entry list now includes it. The regenerated table registers
the getter, and a local execution test checks its registers, arithmetic flags,
and return stack across 4,096 input flag states. Both retrieved runs fail at
the same callback. The final linked ELF dispatch table maps the guest entry
to the newly compiled getter, and the installed build includes it. Career
progression beyond this point requires a console retest. Evidence is under
`build/sdk-20261126/career-crash/` and `career-linked-verification.json` in
the parent directory.

The Switch 2 build defaults to the CPU-only clock profile. The 1,007 MHz GPU
option requires `WRC4_GPU_BOOST=1` for explicit comparisons. The AArch64 NRO is
at `build/package/switch2/gpu-boost-off/wrc4.nro`. Race frame times with GPU
boost still require a WRC 4 console run.

The effect and upload build completed Finland at 720p and quit cleanly.
In approximately matched 110-second driving windows, average FPS moved from
43.56 to 43.72 (+0.4%), p99 intervals from 26.40 to 26.59 ms, and the longest
interval from 61.59 to 52.89 ms. CPU, GPU, and memory clocks matched.
The DXVK counters bracketed 167,936 avoided copies and 2.14 GB of avoided
CPU copy traffic within the trial window. Render-thread CPU usage fell from
96.1% to 91.9% of one core. Render-thread samples in the kernel condition
wait rose from 55 of 1,755 to 140 of 1,940. The profile records more waiting
on the existing guest synchronization path. It does not identify its
producer. See `build/effect-buffer/trial-20261118T122350Z/comparison.json`
and `render-profile.json`.

The next effect and upload trial folds four repeated x87 memory arithmetic
sequences in the D3DX preshader. The selective graft keeps the installed
lifted body byte-for-byte outside those sequences. Mac tests against that
body report 7–8% faster synthetic programs with matching output, stack
bytes, and modeled x87 state. The Switch 2 DXVK trial uploads eligible
whole managed-buffer writes from the existing staging allocation. Its
deferred-GPU test cut CPU copies from 16 MiB to 8 MiB. The bridge serializes
the staging read with concurrent read-only locks, and the backend retains
the old allocation while a queued GPU copy can use it. Aligned runtime
thunk lookup also uses an opt-in direct index. On the Mac, it measured
2.22× faster for aligned thunks and 1.23× faster for a mixed guest-function
and thunk workload against the prior dispatcher.
Build `ceccfcf3ec94` and its trial flags were installed on Switch 2 with a
full staged readback. The previous executable and settings are backed up.

The Switch 2 render trial raised average Finland performance from 40.45 to
43.56 FPS (7.7%). In 110-second driving windows aligned by race worker startup,
at 720p with matching 1.69 GHz CPU, 561 MHz GPU, and 2.133 GHz memory clocks,
p99 frame intervals fell from 28.75 to 26.40 ms, 1% lows rose from 28.91 to
34.20 FPS, and intervals above 33.33 ms fell from 19 to 6. The longest
interval was 61.59 ms versus 59.49 ms. Render-thread arbitration samples
fell from 106 of 1,950 to 2 of 1,755. All four flags were enabled together.
The most frequent remaining sampled costs include lifted D3DX effect
execution, guest dispatch and buffer copies. The trial exited through the
game menu. See `build/render-thread/trial-20261118T113944Z/comparison.json`
and `render-profile.json` in the same directory.

The optimizations remained enabled for a render-thread profile of a fresh 720p
Finland run. It averaged 40.45 FPS with a 28.75 ms p99 in a 110-second driving
window. Of 1,950 reported render instruction samples, 355 landed in the
lifted D3DX runtime, 106 in mutex arbitration, 71 in the kernel condition
wait, and 72 in memory copies. Saved call stacks identify registry lookups
as a source of the arbitration, and DXVK draw-time uploads and bridge Unlock
as sources of the copies. Time sampled in a kernel wait is wall time.
Evidence and the pretrial ELF are under `build/render-thread/`.

The render trial adds an opt-in atomic address index for D3D9 COM proxies, a
separate mutex for vertex/index buffer shadows, and two fast paths for effect
parameters. The index avoids the registry mutex for live aligned proxies.
The ARM float matrix transpose preserves the lifted return ABI and x87 state
and falls back to the original for exceptional formats or aliases. The
engine's equality shortcut covers 4-, 8-, and 16-byte values and forwards
changes to the original. Mac tests measured 19.34 to 5.06 ns per indexed
lookup on 4,096 live proxies, 108.40 to 13.87 ns per float matrix conversion,
and 1.68–1.89× faster parameter comparisons with one change in eight calls.
The parameter comparison is slower in the all-changing case.
Build `f73102e1001f` was installed with all four trial flags and verified by
full executable readback. The previous executable and settings were backed up.

The fresh-launch Switch 2 Finland trial completed at 720p and held 1.69 GHz CPU,
561 MHz GPU, and 2.133 GHz memory. In approximately matched 110-second driving
windows, the two CPU optimizations improved average FPS from 32.18 to 40.59
(26.1%) and p99 frame time from 33.42 to 28.31 ms. The count of intervals longer
than 33.33 ms fell from 39 to 7. The worst interval rose from 40.61 to 81.28 ms.
The managed read cache avoided 10.02 GB of copies in the selected profiler
window. The skinning worker's average CPU use fell from 84.1% to 52.7% of one
core. The render thread now uses 92.9% of one core and is the busiest observed
guest thread. Both runs used the default VRR policy. The comparison and
symbolicated worker samples are in
`build/evidence/switch2-startup-crash/finland-optimized-fresh-20261118T105311Z/`.

The first Switch 2 run with both CPU optimizations enabled completed a 720p
stage and quit through the game. In a 110-second driving window, the trial
averaged 29.52 FPS with a 38.80 ms p99 frame interval at 1.10 GHz CPU. The
previous 720p Finland baseline averaged 32.18 FPS with a 33.42 ms p99 at
1.69 GHz. The trial started at 1.69 GHz and its CPU clock dropped after a
243-second gap in presentation. The differing clocks prevent attributing
the FPS difference to the optimizations. In the trial's driving window,
the cache reused all 8.03 GB requested by 700,416 managed vertex read locks.
The next comparison needs a full stage from a fresh launch at 1.69 GHz.
See `comparison.json` in
`build/evidence/switch2-startup-crash/finland-optimized-20261118T103901Z/`.

Two opt-in CPU optimizations are ready for a Switch 2 Finland comparison.
The ARM64 skinning hook at Engine.dll `0x100A8EC0` replaces the lifted
per-vertex blend and two transform calls for the bulk of a validated batch.
The original handles small or overlapping buffers and the final vertex.
On an Apple M1 Max, the median four-influence benchmark dropped from 279.72 to
27.83 ns/vertex for batches of 16 and from 280.81 to 5.80 ns/vertex at 4,096.
It compares against the locally lifted body using the same D3DX transforms and
checks rounded outputs, unaligned buffers, canaries and the guest stack ABI.
The D3D9 bridge also reuses unchanged managed vertex-buffer data across
eligible READONLY locks. Synthetic repeated full locks through the real bridge
took 615.7 to 43.1 ns for 32 KiB and 4,524.6 to 41.8 ns for 256 KiB. The
profiled WRC4 engine path requests full READONLY locks on managed buffers.
Live reuse and stage frame times still need measurement.

The Switch 2 build also has an optional native window VRR policy override.
The SDK allows VRR by default. The policy log confirms the application request.
Display activation and the effect on pacing are pending hardware testing.
Both the macOS and Switch 2 builds link. The Mac import diagnostic still
reports the same 369 unresolved slots as the prior packaged Mac build.
The local NRO package and measurements are under `build/skinning/`.

On Switch 2, the `54f9e2cc` SIMD build averaged 31.96 FPS in a representative
110-second Finland window, against 31.48 FPS on the previous build with the same
graphics and profiling settings. Median frame time fell from 31.62 to 31.09 ms
and p99 from 34.03 to 33.63 ms. The largest frame interval increased from
54.26 to 145.97 ms. The windows match approximately by elapsed driving time.
The two native transforms and their wrappers account for 214 of 1,978 selected
worker wall samples (10.8%), down from 268 of 1,967 (13.6%). The engine routine
`100A8EC0` still accounts for 876 samples (44.3%). Its hottest sites map to the
matrix blend loop, including weight checks, float-to-double conversion, and
stack accesses to matrix elements. Vertex-buffer read copies also remain visible.
See `simd-comparison.json` and `engine-hot-offsets.json` under
`build/evidence/switch2-startup-crash/quit-finland-20261118T093713Z/`.

The November 18 worker trial averaged 31.48 FPS over a representative 110-second
Finland driving window. Of 2,558 wall samples taken from worker 352, 1,167 landed
in the lifted engine function `100A8EC0`, 335 in the native D3DX transform shim,
and 229 in `memmove`. Saved stack frames associate 215 of the `memmove` samples
with vertex-buffer locking. The two `D3DXVec3` transforms now use ARM vector
arithmetic and avoid the scalar matrix loop and stack copy in the previous
Switch build. Explicit rounding also prevents the Switch GCC build from fusing
the multiply-add operations. The production wrapper tests pass 10,000 exact
rounding cases, unaligned addresses, overlapping outputs and original-export
fallback. A synthetic macOS ARM64 benchmark of the wrappers takes about half
the previous time per call. Switch 2 build `54f9e2cc` is installed and verified
by full executable readback. The subsequent hardware comparison is above.
Worker data is in `worker-analysis.json`
under `build/evidence/switch2-startup-crash/quit-finland-20261118T092055Z/`.

The November 18 Finland cache and render-thread sampling trial is saved under
`build/evidence/switch2-startup-crash/quit-finland-20261118T091055Z/`.
Across representative 110-second driving windows, the trial averaged 32.53 FPS
versus 32.79 FPS for the baseline. The p99 interval was 33.18 ms versus 32.69 ms,
and native Present still averaged 0.029 ms. The windows are matched approximately
by elapsed driving time; the trial also enabled sampling, so it does not isolate
the effect of the cache. No speedup was observed.

Symbolication using the installed build's ELF finds that 453 of 2,354 selected
render-thread wall samples (19.2%) are in the game's `WaitForSingleObjectEx`
path. Proxy lock contention, buffer uploads and lifted guest execution also
appear in the profile. The event's producer and cost are not yet established;
time blocked is not evidence that the wait shim itself is slow. The busiest
registered race worker, 352, again used about 85% of one core. The next test
targets that worker with the existing sampler and turns the experimental cache
back off. The new private environment was backed up and verified on the console;
the executable, graphics settings and clocks were unchanged. See
`frame-comparison.json`, `cpu-sample-symbols.json` and
`worker-pc-env-deployment.json` in the run directory.

The user confirms that Quit closes successfully with installed build `48d9e7ca`
and that another entire Finland stage was completed. The diagnostic run is saved
under `build/evidence/switch2-startup-crash/quit-finland-20261117T211651Z/`:
10,665 successful Presents, one device/thread stream, no new guest fatal or
discovery. A representative 70–230 s CSV interval averages 32.76 FPS, median
30.40 ms, p99 32.75 ms, maximum 44.94 ms; mean native Present time is 0.028 ms.
The 235–274 s late interval averages 31.53 FPS, with a 139.17 ms maximum. A menu
interval averages 59.94 FPS. This is a sustained throughput deficit during driving.
All 28 clock snapshots report CPU 1.6896 GHz, GPU 561 MHz and memory 2.133 GHz,
with successful queries. Affinity masks permit six CPU IDs. Registered main
thread 260 averages 76.8% of one core across the selected 100–200 s CPU windows,
worker 352 84.9%, and thread 268 48.2%. These are whole native-thread CPU times,
including native API calls, not guest-instruction self time. Adopted foreign
callbacks are registered too, so native audio work may be included despite the
current profiler's overly broad "audio excluded" label. Unregistered native
workers and GPU utilization are not measured. Native Present time alone does
not rule out GPU waits in another API call.

A controlled private-settings test enabled the existing COM proxy lookup
cache plus 20 Hz native PC/LR and bounded stack sampling of rendering thread 260.
The existing 100,000-operation cache regression passes, including retirement,
host-address reuse and collisions. The baseline env file is backed up and the
new 135-byte env file is verified by staged/final remote readback. No executable,
resolution, VSync, AA, shader cache or clock setting changed. Sampling overhead
is logged; this is a hotspot diagnostic and cache trial, not a final benchmark.
Evidence: `controlled-cache-pc-env-deployment.json` and `frame-analysis-initial.json`
in that run's directory. The subsequent result is described above.

A bounded topology audit also confirms std::thread::hardware_concurrency returns
zero in this SDK, while the guest shim falls back to four. Original WRC4 CPU-count
consumers validate affinity indices; no count-derived worker-pool sizing was
established. The inherited workerMap comment is unsupported for WRC4. Core-count
and affinity behavior were therefore kept unchanged for the cache comparison.

Fresh Switch 2 evidence is retrieved under
`build/evidence/switch2-startup-crash/quit-finland-20261117T201442Z/`.
The retained Finland/Quit run has no new guest fatal or discovery. The original
game explicitly calls TerminateProcess(0) from `0047A224` (return `0047A22A`),
then the native handler logs that its AM exit-notification handler is unavailable
and falls back to kernel process exit. The earlier main ExitThread inconsistency
is therefore not the cause of this observed Quit path. No native exception
report was retained.
The replacement now requests ISelfController Exit directly through the public
SDK service getter and its verified no-input command 0, preserving SDL-main
dispatch and CPU restoration. It waits for AM termination on success and uses
kernel exit only on an unavailable/failed service request. It does not depend on
appletExit reaching its final reference: SDK disassembly confirms the active GSV
service retains an applet reference. Synthetic production ordering tests cover
success, IPC failure and an unavailable service; the actual SDK build passes.
Candidate NRO is 368,310,220 bytes, SHA-256
`48d9e7ca14507fc02801949a1855874817dd07c31d352a26d3b8d2942743d962`.
The user subsequently confirmed clean Quit; measured Finland performance remains
pending retrieval and analysis.
The replacement is installed and verified on Switch 2: all 32 application files
passed verification, with full staged remote NRO SHA-256 readback before
activation. The previous 9712 build is backed up. The three diagnostic settings,
graphics configuration and game data were preserved; no automatic launch was
performed. Deployment proof:
`build/evidence/switch2-startup-crash/quit-fix-deploy-20261117T202407Z/`.
The run confirms 1280×720, 60 Hz, VSync on and AA off. CPU startup readback is
1,689,600,000 Hz. Pipeline warm-up completes 290 cached pipelines in 1,506 ms,
before gameplay; this alone does not describe first-use compilation during racing.
No frame CSV or profiler output exists for that run, so its FPS is still the
user's qualitative observation. The three existing diagnostic flags for frame
timings, guest CPU accounting and periodic Present rate were installed separately
in private env.txt and verified. No resolution, AA, VSync, cache or game asset
was changed. The improved logger retained the prior car-crash log correctly;
the original game also receives successful Steam-stat store callbacks twice.

Earlier Switch 2 gameplay checkpoint: the user completed a Finland stage at 720p,
but reports performance definitely below 60 FPS and a laggy feel. Choosing Quit
still crashes. No numeric gameplay frame-rate claim is established by this
report. Before the fresh evidence above, log retrieval was pending FTP reopening.
The optional Switch profiler now reads CPU/GPU/memory clock rates at
its existing ten-second report boundary, with explicit per-query errors and no
clock writes. The actual SDK compile passes. This will distinguish the startup
CPU boost from the clocks actually in use during the next measured stage.
An independent source/installed-binary audit finds that main-thread ExitThread
still called native `exit`, bypassing the Switch process-exit handler used by
ExitProcess, TerminateProcess and a returned game entry point. That one Switch
branch now uses the existing handler; other guest threads and non-Switch behavior
are retained. This repairs a demonstrated lifecycle inconsistency, but the user's
Quit crash was not yet attributed to it at that checkpoint.
The full SDK build and application-only 32-file package pass. ARM64 disassembly
confirms the main ExitThread branch now calls `platform::exit_process` rather
than native `exit`. Candidate NRO is 368,310,220 bytes, SHA-256
`9a0c5bd71fa10700937318d381802d788d672c5b380f904649d67037a005f7ea`.
This earlier candidate was not installed; that checkpoint's installed build was
`9712bff6`. Evidence remains under
`build/evidence/switch2-startup-crash/quit-finland-20261117T200549Z/`.

Latest Switch 2 feedback: opening car selection and choosing Quit inside the
game both crash. The user identifies the retained latest run as car
selection. It stops at missing original resource callback `005187E0`, called
from `0050112D` (return `0050112F`) through a registered resource-action record.
The callback's original direct callee is already registered. Quit is a separate
unresolved report: the previous-run logger failed to replace an existing backup,
so its retained file is the stale initial boot. A new Quit log has been requested.
The same run records `offline Steam: cannot save profile: File exists`. Offline
Steam replacement now retains a guarded previous profile until the new file is
installed, rolls back a failed install and recovers a lone backup before loading.
Malformed, ambiguous or protected files are preserved, and failed saves emit no
success callback. Production-source tests pass with native rename and simulated
Horizon no-overwrite/failure behavior.
The car-selection callback is now lifted: 51 instructions, zero unsupported,
including its two LOCK XADD reference-count operations. All 536 base files,
400 prior replacement bodies and their compiled source/header mtimes, and all
563 previous supplemental bodies remain unchanged. XADD, call-flags and
supplemental-lift regressions pass. The current registry contains 564 supplemental
functions (3,946 instructions), with 152,338 combined function-table entries.
Main and startup logs now handle Horizon rename collisions through guarded
backup/rollback and append after safe rotation failures. Rejected aliases are
never opened. Three synthetic tests pass, including the actual Switch 2 startup
trace branch and refusal to write through an aliased current log.
Evidence: `build/evidence/switch2-startup-crash/car-exit-20261117T191626Z/`.
The SDK build and 32-file application-only package pass. NRO size is 368,310,220
bytes, SHA-256
`9712bff64873c4cc3578e10dd09eabbd8007d1c367e6f6ce4987102bca60dcfa`.
The embedded authored icon is unchanged and public launcher ROMFS is 179,348
bytes. This build addresses the observed car-selection callback and file
handling; the separate Quit report still needs its reproduction log.
The replacement is installed on Switch 2. All 32 application files were verified,
including full remote NRO SHA-256 readback before activation. The previous build
is preserved; no game-data writes or automatic launch were performed. No newer
Quit log was available before the upload. Deployment proof:
`build/evidence/switch2-startup-crash/car-deploy-20261117T192512Z/`.

Latest profile-setup feedback: the user confirms the full-screen Switch keyboard
opens, but its original name limit is nine characters. They also report crashes
in both the country and portrait pickers. The current crash log and two discovered
entries identify the same original SetPropertyBehaviour listener, `00B69700`
(return `0054DB6E`). Its normal body is now lifted: 26 instructions, zero
unsupported. The bounded primary/adjusted vtable audit finds no other missing
methods in that class. All older supplemental bodies remain identical.

Driver name/surname storage is proven to hold 32 UTF16 units including NUL;
the lossless input limit is 31. The new constructor wrapper passes capacity 32
through the original controller argument, which the original dialog manager
converts to a 31-unit limit for both the editor and native keyboard. It identifies
only the two verified driver-name/surname receivers; other field policies are
retained. No editor/profile buffer or original game file is patched. Synthetic
production-wrapper tests verify receiver identity, five original arguments,
RET14, caller memory and complete post-original CPU state.
The selective graft now contains 400 main replacements across 125 copied chunks;
only one new chunk is added, with its 299 other bodies byte-identical. All prior
compiled replacement sources/headers, 536 base files and 563 supplemental bodies
remain unchanged. Three text-dialog/name-capacity tests and incremental-graft
regressions pass.
The combined Switch 2 build and allowlisted 32-file package pass; the authored
icon matches and public Borealis ROMFS remains 179,348 bytes. Replacement NRO:
368,302,028 bytes, SHA-256
`03563cb98ede936172c7c77779597e542cec1fff18707940a8816348da999b17`.
The replacement is installed on Switch 2: all 32 application-package files were
verified, including full remote NRO SHA-256 readback before activation. Game data
was not rewritten, and no automatic console launch was performed. Deployment
proof: `build/evidence/switch2-startup-crash/name-pickers-deploy-20261117T185838Z/`.
Device picker and longer-name/save testing of the replacement remains pending.
Evidence: `build/evidence/switch2-startup-crash/country-20261117T183848Z/`.
Constructor-graft proof: `build/evidence/profile-name-capacity-20261117/`.
Build/package proof: `build/evidence/name-pickers-20261117/`.

Latest Switch 2 name-entry checkpoint: after the missing text-edit method was
lifted, the user confirms the inline field opens without crashing, but no system
keyboard appears and the field drops to roughly 2 FPS. Static tracing identifies
the original InputDialogKeyboard/TextEdit Win32 polling path, not XShowKeyboardUI.
MapVirtualKeyA and ToUnicode were zero stubs, and each GetKeyState dispatched a
separate synchronous SDL snapshot to the main thread.

The new native binding observes the original FRM_NAV_EN input-readiness event
on the exact pinned InputDialogKeyboard class and defers the full-screen system
keyboard until its original update returns. It copies the current public GetText
value and min/max limits before the modal prompt. Accept calls original Clear,
feeds portable text packets through the original character/length filter, then
uses the original PCBTN_CONFIRM action only after public length validation.
Cancel uses PCBTN_BACK. Original exit events/destruction retire generation tokens
and pending input; controller input is quarantined until release. No raw editor
buffer or profile replacement is used. Apple desktop wrappers retain original
behavior; the automatic native prompt is enabled for Switch.

Physical keyboard snapshots now share a per-thread, event-invalidated cache with
a 5 ms fallback. The actual production-source regression verifies one main-thread
snapshot for a complete 256-key scan. Fixed US physical-key translation and the
explicit portable text service are tested; this is not a claim of complete
Windows IME/layout/KEYEVENTF_UNICODE emulation. Original character validation
remains authoritative, including its supplementary-character limitations.

Input, queued text, original binding ABI/CPU state, lifetime/reentrancy/reuse,
controller release and incremental-hook preservation regressions pass. The SDK
build compiles only two copied guest chunks and the changed host sources. All
536 immutable base files, all 562 supplemental bodies and 37,197 unselected
copied bodies remain exact. Main replacements are now 399 across 124 chunks.
The new NRO SHA-256 is
`f3aba07718911edb39b3e1bbdbcaa58ef090328da839f1370f1a929a409a1b74`.
The user subsequently confirms that the automatic full-screen keyboard appears.
Accept/cancel, field FPS and save/reload checks remain pending.
Evidence: `build/evidence/auto-keyboard-20261117/` and
`build/evidence/text-dialog-hooks-20261117/`.

Latest Switch 2 device result: the user confirms that Borealis opens and Start
advances beyond the publisher/legal logos. The log records successful handoff
to a 1920×1080 D3D9 device/reset and original menu-background delivery. Name-entry
interaction then stops at an unregistered original text-edit-control virtual
method, `00C03B60` (caller return `00C05F31`), before any logged native keyboard
request. RTTI/vtable evidence identifies `CML_ZEditText`, slot 15; the method
performs a 2D coordinate transform and returns with two arguments cleaned up.
The supplemental lift adds this one function/76 instructions with zero
unsupported sites; all 527 protected base source/header hashes and all 561
existing supplemental bodies are unchanged. Supplemental, call-flags and entry
precedence regressions pass. A bounded audit confirms all 18 methods in this
observed text-edit vtable are now registered, as is the added method's sole
direct callee. The incremental Switch 2 build passes; replacement NRO SHA-256 is
`e8e344102bc837286fc277bfdec73ecf214b9102e8597a9ea7f21069b8857b0b`.
Device name-entry validation of this replacement is pending.
No keyboard-applet workaround is justified by this crash log. Evidence remains private under
`build/evidence/switch2-startup-crash/20261117T173150Z/`.

Switch 2 hardware checkpoint, November 17: the complete O2 build and the
user-owned game installation were copied separately and verified by full remote
SHA-256 readback. The first title-takeover launch initializes all four original
modules, enters the EXE and detects the console GPU, then fails to create its
private settings directory. It has not reached the menu on hardware. Device
logs are under `build/evidence/switch2-startup-crash/20261117T154924Z/`.
A legitimate return-only cleanup callback exposed by that failure is now lifted
through supplemental configuration; all 527 protected base files and the 560
existing supplemental bodies remain unchanged. The mounted-SD path fix passes
3/3 production-source VFS tests, including private profile writes and installation
exclusion, and builds with the actual console SDK. POSIX canonical/link guards
are unchanged. The incremental build preserves all 523 existing base generated
chunk/table objects; it compiles only the module registry, supplemental units and
changed host sources. The replacement NRO is 366,541,624 bytes, SHA-256
`5410f63c7422a9eb03017298200dbccf6eece3d0dec5c914eb97f1a1d9474b6f`.
Its embedded project-authored JPEG matches the source asset byte for byte.
The user reports that this replacement advances to the logos/legal screen but
stalls there. The new log confirms a D3D9 device, 1280×720 reset and first Present,
then FFmpeg rejects `sdmc:` as an unsupported URL protocol for `Bigben.WMV`.
The media input now uses a read-only stdio AVIO adapter, preserving native device
paths and 64-bit seek/size semantics. Original logo/menu/intro decode, EOF/seek,
ASan/UBSan, native colon-path reproduction, descriptor ownership and DirectShow
allocator/restart tests pass. The subsequent hardware run confirms decoding
and delivery of the publisher, intro and menu-background videos.
Evidence: `build/evidence/switch2-startup-crash/20261117T161611Z/`.

The original PC graphics/resolution options belong to its separate launcher.
Switch builds now add a Borealis prelaunch screen with 720p/1080p, VSync and
Off/2×/4× AA, followed by Don't show on launch and Start. Holding Minus at launch
overrides the stored hide preference. Persistence/rollback/encoding/original-file
protection tests pass. The user confirms the native screen opens; Start and
1080p renderer handoff are logged. Hide-preference/Minus and other option
round trips still need device testing.
Borealis is fully torn down and the Switch 2 VI2 layer released before DXVK starts.
Apple still has no visible graphics launcher. See `docs/DISPLAY.md`.

Active settings/race checkpoint, November 17: the optimized native macOS build
renders an actual **1920×1080** backbuffer. Game Options, Control Options, HUD
Options and Audio Options open through normal input, accept representative
value changes, and return without the former settings crash. Controller slot
selection also opens the original no-device state. Local captures and the
binary identity are under `build/evidence/settings-1080p/`.

Quick Stage now runs actual race worlds. Captures show France SS1 with the
car at 73 km/h in second gear, and Mexico Otates with driving and gear changes.
The former callback, MMX texture-conversion and CRT math faults are resolved.
Evidence is private under `build/evidence/race-first-drive/` and
`build/evidence/race-clock-probe/`. Stable high frame rate is still unproven:
first-use native pipeline compilation causes individual stalls over 200 ms,
and the original engine throttles genuinely inactive windows.

The excessive-volume defect is corrected. Initial silent mixer captures
reproduced the report: race output exceeded full scale by over 20 dB while
custom processing buses received silence.
The pinned FACT backend returned success from unimplemented cue send/matrix
APIs, bypassing the original routing. A tracked implementation now copies and
persists the original exclusive sends/matrices across active and future waves.
Synthetic PCM routing tests pass, and an actual France SS1 driving run now sends
nonzero audio through the original processing buses. A 15-second capture fell
from peak 14.52/RMS 1.494/23.69% over-one samples to peak 1.505/RMS 0.290/0.20%;
a second driving sample had peak 3.029/RMS 0.208/0.38%. Remaining transient
peaks match the original compressor makeup behavior in a bounded code audit; exact 1.5× and 3× gains are observed. All seven original
Audio Options volume sliders were lowered from eight to two bars for testing.
A fresh 15-second driving capture then measured peak 0.5804, RMS 0.0984
(−20.14 dBFS), zero over-range/nonfinite samples and no capture-window queue loss.
The original master-meter effect does not add amplification. The user approved
speaker playback for a short listening test and confirmed the volume is good.
Engine authenticity remains uncertain: the user described it as a little funny
but possibly the original game's sound. No arbitrary backend master attenuation or clock rescaling is applied.

The macOS app now enables conservative asynchronous first-use pipeline compilation
and a 60 FPS limit when no explicit configuration overrides are supplied. The
backend queues eligible repeated-target raster pipelines, skips pending draws,
and retries on later application draws. Protected/new target passes remain
synchronous. This policy can cause brief pop-in; it does not replay omitted draws
or prove that arbitrary future scenes are complete. `DXVK_ASYNC_FIRST_USE=0`
restores synchronous compilation. See the tracked DXVK patch documentation.

Cold Sweden/Torsby testing started with only private settings/profile files and
no local shader/pipeline cache. The user completed the 1.8 km stage in 1:28.93
and reported **no long freezes or missing geometry**. Backbuffers show the car,
road, trees, snow and shadows during driving; same-stage Restart also rendered.
The run completed 85 queued pipelines, zero failures and 1,752 skipped draws.
Some worker compilations exceeded one second without the previous video freeze.
Protected loading passes still compiled synchronously before driving.
Evidence: `build/evidence/cold-sweden-async/`.

A capture-free 30-second interval in that race averaged 59.85 FPS, p99 21.96 ms,
maximum 56.03 ms. The approximately 96-second race window averaged 59.44 FPS,
p99 about 25.3 ms, maximum 101.46 ms. The largest real spike occurred outside
native Present, without a capture or new compilation; it remains a pacing issue.
That diagnostic also polled development command/capture files in Documents.
A clean temporary-directory run without either polling channel is pending;
do not attribute the remaining tails to shader compilation or scheduling alone.

A second cold run verified the app defaults without async/config environment
overrides: Monte Carlo preview, countdown and driving showed complete car/road
geometry. It reached 99 queued/ready pipelines, zero failures and 2,520 skipped
draws. Periodic GPU captures make this a visual test, not a clean FPS benchmark.
The user manually confirmed Pause → Options → Gamma Correction opens. Distinct
settings screens now exercised include Game, Control, HUD, Audio, pause Camera
and Gamma; wheel-specific pages require actual wheel hardware. Evidence:
`build/evidence/cold-default-fast-start/`.

A clean Finland/Ouninpohja run omitted screenshot and input-file polling and used
local temporary storage. Native priority diagnostics showed no application errors.
The user drove and paused on track, reporting no long freezes but a generally
struggling/less smooth feel. A 70-second driving window (CSV390–460) averaged
59.41 FPS, p99 37.70 ms, maximum 101.14 ms, with 59 intervals over 33.3 ms;
slowest 1% averaged 16.69 FPS. Native Present averaged 3.88 ms. This still fails
the smooth-racing goal. The run ended at its 900-second diagnostic deadline,
not a crash. Final counters: 81 queued/ready, 915 skipped, zero failures; two
unknown-proxy warnings near runtime 870 s remain to investigate. Evidence:
`build/evidence/clean-finland-dxvk-cap/`.

A later host snapshot showed substantial background activity (load average 135,
CPU idle 15–39% across two samples), but healthy reported memory pressure and no
swap traffic during the sample. It does not establish CPU contention during the
earlier driving window. No system services or security settings were changed.
DXVK's source warns that its internal presentation-worker limiter has poor frame
pacing. An opt-in application-boundary deadline limiter is now built for comparison,
with the internal limiter disabled during that trial. It never catches up after a
missed deadline or rescales guest time. Deterministic overrun/wake/disable tests
pass; the first runtime trial logged only 53–55 FPS during active scene presentation
and did not justify promotion to the default. Different scene/focus intervals
prevent a controlled same-stage comparison. Slow COM-call and proxy-lock
wait diagnostics are opt-in and bounded. The tested app default remains the
previous DXVK cap until the replacement has runtime evidence.

Windows thread-priority APIs now report real accepted state rather than invented
success. On Apple, runtime-owned workers apply public QoS roles immediately on
self-requests or cooperatively at entry/resume/wait boundaries. NORMAL is DEFAULT,
BELOW_NORMAL/LOWEST/IDLE retain DEFAULT with relative offsets−1/−2/−7,
and positive roles use USER_INITIATED. The earlier negative-priority mapping to
UTILITY/BACKGROUND was a regression: it changed resource/I/O policy, while these
Win32 requests change CPU priority only. Diagnostics identified an affected real
asset loader. The relative mapping preserves ordinary I/O policy; exact scheduler
equivalence is not claimed. It passes the updated 10-case module suite and is
built/packaged; new gameplay validation is pending while the requested parallel
Switch 2 compilation makes clean Mac benchmarking impractical. Main/native callback threads receive no automatic boost. Adopted
SDL/CoreAudio threads reject guest priority mutations to preserve host-managed
roles. Invalid/finished handles and unsupported roles/platforms fail explicitly.
Synthetic tests cover real Apple QoS changes/restoration, deferred/suspended
requests, every mapped QoS class/relative offset, foreign role preservation,
errors and stdcall behavior. This implements
the observed API requests; it is not evidence that remaining frame tails are fixed.

An isolated Mac registry-lock candidate is committed on `codex/mac-com-registry`
(`bf09104`), not yet integrated into the production/Switch source tree. Proxy
publication no longer holds the registry mutex across guest allocation/vtable
creation, and a dedicated registry mutex separates lookups from texture/buffer
staging copies. The actual-header concurrency tests pass with and without C++
exceptions; the previous shared-lock baseline fails the blocked-staging progress
check. An isolated native build reused only WRC4's unchanged compiled guest
archive and compiled zero guest units. Its signed package contains no game data.

Muted Australia SS1 inspection shows the car, road, shadows and scenery. An
8-second throttle input was sent, but the subsequent GUI screenshot timed out,
so movement is not independently established from that inspection. Under concurrent
Switch compilation, runtime200–213 averaged57.14 FPS, p99 27.61 ms and maximum
32.25 ms; runtime200–230 also contained a176.59 ms spike coincident with a GUI
screenshot attempt. That coincidence does not prove causation or justify dropping
the spike. This is not a stable full-race result. Evidence is private under
`build/evidence/registry-lock-muted-australia/`. The test ended at its bounded
600-second deadline. The user subsequently confirmed sound is okay again.

A foreground race thread sample identifies two public D3DX vector transforms
on the critical worker path. Narrow native Coord/Normal overrides are built and
pass 10,000 independently rounded synthetic cases, alias/ABI/canary checks and
raw-original fallback tests. Actual before/after race profiling is still pending.

Production clock tests and an unchanged original engine-timer harness track
wall time; a warm HUD sample advanced 13.18 seconds over about 13.24 wall seconds.
That does not establish smooth presentation or correct audible engine pitch.

Native movie delivery now uses timestamp ordering and the same-format public
D3DX upload path. The 120-second capture-free diagnostic retains zero late
frames in steady movie blocks; typical menu presentation is around 120 FPS.
Its overall frame-time report still has spikes, so it is not a stable-gameplay
result. A separate diagnostic identifies the original engine's `Sleep(50)`
inactive-app throttle. SDL focus routing is corrected in source and synthetic
tests; foreground gameplay still needs repeatable warm-cache measurements. Evidence is under
`build/evidence/menu-video-ordered*` and `menu-throttle-*`.

Evidence checkpoint: November 17, 2026. The native ARM64 macOS build reaches the
**original main menu**, showing Quick Stage, Rally Mode, Career, Multiplayer,
My WRC and Options over the moving rally-video background. The actual 640×480
backbuffer is preserved at `build/evidence/macos-main-menu.png` (frame 8,640). Normal scripted
input advances startup and profile/tutorial prompts; the game writes a private
298,241-byte GameProgression profile. The bounded 150-second run contains no
fatal error, crash or reported stack imbalance.

The earlier capture establishes the macOS menu milestone. Current work has
advanced to completed stages and settings checks. Sustained frame pacing across
more tracks, engine-sound authenticity, ancillary replay controls, full profile/save
round trips and iOS/Switch hardware remain unvalidated.

The supplied Steam files remain untracked and excluded from source packages.
At the user's request, their installation was copied separately to their Switch 2.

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
  and DXVK/OunceVK on Switch 2. Native macOS presents loading, publisher/intro
  video and the original main menu; the other platform paths remain unvalidated.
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
- DirectShow filter-graph playback backed by real ASF/WMV/WMA decoding and the
  original texture renderer's preferred sample allocator. Actual native movie
  frames and the moving menu background render correctly. The first menu-video
  EOF/flush/segment/restart sequence returns success and subsequent Receive
  calls succeed. Separate component tests cover RGB/PCM delivery, ownership,
  pause, seek, rewind, reentrant EOF and bounded allocation.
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
The current generated registry adds 564 supplemental functions (3,946 instructions),
giving 152,338 combined function-table entries and 7,032,064 instructions in the
module metadata. Selective relifting replaces 400 main-module function bodies
across 125 copied chunks, plus 104 D3DX9 bodies across five copied chunks. Replacement instructions are recorded separately and
are not added again to the base/supplement discovery totals. Generated entries
alone do not prove execution; none of these counts measures executed coverage.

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

The complete default module set compiles and links to an approximately 435 MiB
Mach-O ARM64 executable using the local Dirt2 dependency cache. The original
startup-debug build used `WRC4_GENERATED_OPT_LEVEL=0`; current performance runs
use `macos-performance` with level 2, inline guest memory and TSO enabled.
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
resulting missing DSP-line/null RMS lookup. Later race diagnostics exposed a
separate FACT cue-routing bypass described above; successful effect callbacks
alone did not prove that those effects received the intended wave audio.

Selective complete-function relifting resolved the original archive-inflate and
later computed-switch failures without bypassing their guest logic. Additional
vtable/deleting-destructor entries are supplied through the verified discovery
configuration. `config/main/entries.txt` and `tools/supplement_game.py` manage
supplemental entry points; selective replacement preserves the original mapped
image and replaces the affected generated function bodies.

Across native runs, normal scripted Confirm/Start input advances animated
loading, publisher/intro movies, the autosave warning, title screen, first-time
profile confirmation and the video-tutorial choice. With that private profile
present, the verified 150-second run reaches the original main menu. The visible
menu entries and rally background in frame 8,640 establish
this milestone independently of compilation or standalone decoder tests.

Two concrete media integration failures were fixed along this path. Samples now
come from the original renderer's preferred allocator, maintaining the lifetime
bookkeeping needed for texture uploads. D3D9 failed-lock scratch allocations that
could accumulate when the caller correctly skipped Unlock were removed; genuine
lock failures allocate no scratch and return their real error. Public flush and
new-segment sequencing also resets the renderer for EOF replay. At about 110
seconds the original menu clip reaches EOF; BeginFlush, EndFlush, Commit,
NewSegment and Run all return success, followed by successful Receive calls.
The menu background remains animated after this transition.

The verified 150-second boot log has no fatal error, crash or stack-imbalance
diagnostic. This is a bounded startup/menu observation, not a long-duration
stability or performance result. Captures remain under ignored
`build/screenshots/`; the preserved screenshot, boot log and evidence manifest
are in `build/evidence/`. All remain ignored.

The VFS maps `C:\WRC4` to read-only installation reads with a private settings
overlay. Writes are limited to supported small settings/log files; archive and
asset writes fail. Other Windows profile paths use private data storage, and a
save-directory override redirects only saves. Canonical containment and
symlink/hardlink checks also apply to direct private writers. Deletion is
limited to private files without an original-backed counterpart; unsupported
overlay deletion/whiteouts fail explicitly.

The observed progression file is
`build/run/data/C/Users/Player/AppData/Roaming/Milestone/WRC4/Saves/GameProgression`
(298,241 bytes). The final menu run starts with that profile present. Individual
profile fields and playable-stage saves have not been checked in a full save/reload
round trip.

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
  (`tests/dsound`), including active-callback teardown races. Physical DirectSound
  playback and audible WRC4 output remain untested.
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
  checks for the supplied menu background and intro (`tests/video`). Preferred
  allocator negotiation and explicit sample metadata are checked. A stateful
  renderer rejects post-EOF samples until paired flush and NewSegment, including
  immediate application restart while EndOfStream is still active. A separate
  1,374-frame menu-background lifecycle run checks stable guest allocation across
  stop/seek/restart and EOF recovery, with all frame storage released at teardown.
  The intro produces nonzero PCM; the first menu-background source is silent.
  Actual engine-driven video rendering is separately verified from native frames.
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

- Broaden completed macOS stage testing beyond France, Mexico, Argentina, Sweden
  and Monte Carlo; finish clean frame-pacing measurements and longer sessions.
- Exercise additional D3DX9 effects and shader compiler paths beyond the movie
  texture transfers already observed.
- Compare engine sound against the original release and broaden XAudio2.7/XACT3.7
  behavior testing beyond the corrected routing and accepted speaker volume.
- Test physical controller input, broader menu interaction, profile reload and
  saving/restoring gameplay. Startup scripted input and a private profile write
  establish narrower behavior.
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
or a moving loading indicator alone does not establish a new menu/gameplay
milestone; compare the actual backbuffer with the documented verified menu.
