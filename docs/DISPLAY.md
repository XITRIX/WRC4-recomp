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
