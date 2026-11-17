#pragma once
#include <cstdint>
#include <string>

namespace shim::launcher {
// Native-only: game/data roots must be set, but no guest memory or DLL init is
// required. Existing custom values are retained; console UI offers 720p/1080p.
struct GraphicsSettings {
    uint32_t width=1280,height=720,refresh_rate=60;
    uint32_t vsync=1,multisample_quality=0;
    uint32_t windowed=0,widescreen=1,triple_monitor=0;
};
struct LauncherPreferences {bool show_on_launch=true;};
GraphicsSettings load_graphics_settings(std::string& error);
LauncherPreferences load_launcher_preferences(std::string& error);
// Each operation commits one guarded private file. Platforms without rename
// replacement use a backup/rollback transaction; startup restores an interrupted
// backup when the target is absent, or reports an ambiguous leftover clearly.
// Only five exposed graphics keys are updated; the three
// other fields and unrelated INI content are never modified. Existing custom
// mode/AA values may remain unchanged, but cannot be newly selected.
bool save_graphics_settings(const GraphicsSettings&,std::string& error);
bool save_launcher_preferences(const LauncherPreferences&,std::string& error);
}
