The original PC game exposes resolution and graphics options in its separate
launcher, rather than the in-game Options menu. Switch builds provide a native
Borealis screen before the game starts; Apple currently seeds the launcher
settings without a visible graphics screen. In-game Game, Control, HUD, Audio,
Camera and Gamma pages are separate.
Resolution changes currently require restarting the game.

On Switch, the prelaunch screen offers 1280×720 or 1920×1080 render/output size,
VSync and anti-aliasing Off/2×/4×. Existing custom values are retained until
changed. At the bottom, **Don't show on launch** remembers whether to skip the
screen. **Start** saves and starts the game. Hold **−** while opening the NRO to
show the screen again regardless of that preference. The preference is private
`launcher.ini`, separate from the original game's private `Config.ini`.
The user confirms that the screen opens on Switch 2; Start and a successful
1920×1080 game-device reset are logged. Hide-preference/Minus and AA/VSync
round trips still need hardware tests.

The first run creates the original launcher's private `Config.ini` with a
1920×1080 render size and a 60 Hz preference. The original game reads these
settings before creating its Direct3D device; this changes its actual backbuffer.
Existing valid selections are preserved.

To select and persist a different size for a diagnostic run:

```sh
python3 tools/run_macos.py --resolution 1920x1080@60 --seconds 180
```

When launching the executable directly, set `WRC4_RESOLUTION=1280x720@60` (or
another `WIDTHxHEIGHT[@HZ]` selection). Remove the variable afterwards to keep
using the saved selection. The launcher and Windows display enumeration share
standard 720p, 1080p and 1440p choices plus host display modes.

The settings file is under `WRC4_DATA_DIR` at
`C/Users/Player/AppData/Roaming/Milestone/WRC4/Config.ini`. The diagnostic runner
uses `build/run/data` as that root. It contains `[Video Configuration]` keys
`Width`, `Height`, and `RefreshRate`. Writes pass through the same guarded profile
API as the original launcher; original game files are unchanged.

The refresh preference does not by itself guarantee a frame rate. Windowed
presentation follows the renderer and display's synchronization behavior.

The pinned original launcher's settings writer also persists `DeviceID`,
`Windowed`, `VSync`, `WideScreen`, `TripleMonitor` and `MultisampleQuality` in
that same section. Its anti-aliasing menu uses 0 (Off), 2 (2×) and 4 (4×).
These values are confirmed from the original UI/write path, not just key strings.
The inspected read/write paths did not establish separate texture, shadow,
anisotropic-filtering or post-processing quality controls. Adapter and
triple-monitor choices depend on available hardware.

Evidence: launcher runtime getters `2000DAE0..2000DD74`, UI loader `2001AB80`,
writer `20017DD0`, and AA choice construction `20017D12..20017D5C`. The original
EXE reads video settings at `004014FA..00401522` before creating the engine at
`0040165C`; no live-apply path is established by these settings writes. The
original modal UI and export getters have different absent-key defaults, so
neither should replace existing valid user choices indiscriminately.
