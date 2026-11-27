# Switch 2 build and deployment

Use the libounce/OunceVK SDK, not the Switch 1 NVK container. `DEVKITPRO` must
name a tree containing `libounce/cmake/Switch2.cmake`, `devkitA64`, SDK tools,
and `portlibs/switch2`. All WRC4 build outputs remain under this repository's
ignored `build/` directory. An existing SDK/dependency cache may be read in place;
never modify the neighboring Dirt2 checkout or reuse its lifted game archive.

A complete from-source build is:

```sh
export DEVKITPRO=/absolute/path/to/ounce-sdk
WRC4_BUILD_JOBS=2 tools/scripts/build_switch2.sh all
```

The helper builds SDL3, the pinned FAudio/FACT backend with WRC4's real cue
send/matrix routing patch, OpenAL/Vorbis and FFmpeg. WRC4 needs ASF, WMV1/2/3/VC1,
WMA1/2/pro and swscale/swresample in addition to Bink. A Bink-only inherited
FFmpeg cache is insufficient. The game backend enables D3D9, with DXGI/D3D11
excluded from the normal build. No macOS async-compilation defaults are applied
on Switch 2. Apple-specific thread-priority behavior does not imply support for
those scheduling requests on Horizon.

To reuse already built Switch 2 SDL3/OpenAL/Vorbis dependencies read-only:

```sh
export DEVKITPRO=/absolute/path/to/ounce-sdk
export WRC4_SWITCH2_BASE_DEPS=/absolute/path/to/existing/deps/switch2
WRC4_BUILD_JOBS=2 tools/scripts/build_switch2.sh all
```

This builds separate WRC4-owned overlays at `build/deps/switch2-faudio` and
`build/deps/switch2-wmv`, using `build_switch2_media.sh`. The source inputs stay
in `build/deps/src`, and work directories are separate from the reused cache.
`prepare_switch_dxvk.py` accepts `WRC4_DEPS_PREFIX` for the read-only SDL prefix.
Set `WRC4_SWITCH2_BUILD_DIR` to isolate the CMake output further if needed.
`libraries` builds only dependencies/graphics; `game` configures/builds the game
against those completed dependencies. Jobs are capped at two.

The current lift's complete `generated/sources.txt` is compiled for Switch 2 at
optimization level 2 with inline guest memory; the helper exports a WRC4-owned
`build/ccache-switch2` cache unless the caller explicitly selects another cache.
Do not set `WRC4_SWITCH_GENERATED_ARCHIVE` or `WRC4_GENERATED_ARCHIVE` to a
neighboring game's archive. The allowlisted packager deliberately rejects those
experimental overrides. It embeds the project-authored launcher icon from `assets/icons`, never an
icon extracted from the game installation.

The package is `build/package/switch2/WRC4-switch2.zip`; its NRO is also written
separately there. It contains the executable, controller database, manifest,
README and public dependency notices only. Supply any missing notices under
`build/deps/switch2/share/licenses` before packaging a reused dependency cache.
The package and manifest do not claim hardware validation.

Deploy the NRO to `/switch/wrc4/wrc4.nro` on the device. Copy the user's own Steam
installation separately to `/switch/wrc4/WRC 4`, leaving the PC original untouched.
The default four-module lift also needs the matching original `d3dx9_43.dll` in
that device game folder. Extract it with `tools/extract_directx.py` from the
user's DirectX CABs; never include it in the executable ZIP or repository.
Launch through title takeover. Logs/private settings use `sdmc:/switch/wrc4`.
A successful build or transfer is not proof of device startup/rendering/gameplay.

At startup, the game requests 1.7 GHz for the CPU through libounce's `clkrst`
service. GPU boost defaults to off. Set `WRC4_GPU_BOOST=1` in `env.txt` to
request the nominal 1,007 MHz docked GPU rate for a comparison. `wrc4.log`
records the previous and reported rates or service errors. The game continues
if a request fails and attempts to restore changed clocks on normal exit.

The native Borealis graphics screen appears before guest initialization. Choose
resolution, VSync and anti-aliasing, then **Start**. **Don't show on launch** skips
it on later runs; holding **−** while opening WRC4 always shows it again. Settings
use guarded private storage and preserve unrelated original selections.
The screen releases its renderer and the Switch 2 VI2 layer before DXVK starts.
Its 720p/1080p output choice is independent of the original tiny loading splash.

`prepare_borealis.py` obtains the exact public Borealis commit used by
Moonlight-Switch, without building nested SDL/GLFW. For an existing read-only Git
cache, pass `--source-cache /path/to/borealis`; it archives the pinned commit,
never working-tree edits. Sources and public ROMFS resources stay under ignored
`build/`. Standard/controller fonts are requested from the console at runtime;
no copied system fonts are embedded. Dependency notices enter the allowlisted
application package.

Text-entry dialogs open the standard full-screen system keyboard automatically
when the original game enables the dialog. Current text and length limits are
prefilled. OK feeds the original editor and confirms after validation; Cancel
runs the original Back/Escape action. Input stays captured until the controller
buttons are released. This build requires device verification of those paths.
The physical keyboard query cache also removes the per-key main-thread round
trips that were implicated in the reported 2 FPS text field.

The driver name and surname use a 31-UTF16-unit limit (32 including the original
profile terminator), raised through their original controller constructor.
The same capacity reaches the game validator and full-screen keyboard. This
change needs longer-name/profile round-trip testing on hardware.

Main/startup logs preserve the latest prior run even on Horizon's non-replacing
rename API. Rotation failures preserve existing bytes; unsafe file aliases are
not opened. Offline Steam statistics use guarded replacement with rollback and
interrupted-backup recovery, so repeated saves no longer require overwriting a
file through Horizon rename. These paths have production-source synthetic tests;
console save/reload and clean in-game Quit still require hardware validation.

In-game termination requests ISelfController Exit on the SDL thread, through the
public SDK service getter and the same no-input command used by the SDK itself.
After restoring the clocks, a successful exit request waits for Horizon to close
the process. It does not rely on applet service reference counts reaching zero
while GPU services remain active. Failed/unavailable requests are logged and
fall back to kernel termination. The sequencing is host-tested; clean Quit still
needs confirmation on the console.
