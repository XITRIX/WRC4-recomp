// Windows path <-> host path mapping.
//
//   C:\WRC4\...   -> the game folder (also the initial current directory)
//   C:\...         -> <data dir>/C/...  (saves, settings, user profile)
//
// Lookups are case-insensitive so the game works on case-sensitive file
// systems (iOS). Paths the game sees use backslashes and a drive letter.
#pragma once

#include <string>
#include <vector>

namespace vfs {

constexpr const char* kInstallDir = "C:\\WRC4";

void set_data_dir(const std::string& d);
std::string data_dir();
// Redirect only the game's savegame tree; settings remain in data_dir().
void set_save_dir(const std::string& d);
std::string save_dir();
bool is_data_path(const std::string& host);
// Validate a private host write destination, including canonical containment,
// original-game/override exclusion, and existing symlink/hardlink rejection.
// False sets errno. Call before creating directories or opening for mutation.
bool writable_host_path(const std::string& host);

// Absolute, normalised Windows path ("C:\a\b") from an absolute or relative one.
std::string full_path(const std::string& win);
// Host path for a Windows path; existing components resolved case-insensitively.
std::string host_path(const std::string& win);
// A private writable path, lazily copying small install settings when preserve
// is true. Game assets and override files are read-only. False sets errno.
bool prepare_write(const std::string& win, std::string& host, bool preserve = true, bool directory = false);
// Delete/rename source: only private files with no original-backed counterpart.
// Original-backed removal requires whiteouts and currently fails explicitly.
bool removable_path(const std::string& win, std::string& host);
// Merged case-insensitive install + private-overlay directory entries.
std::vector<std::string> directory_entries(const std::string& win);
// Serves host_file in place of a game-folder file ("system/states.bin"), so
// patched copies never touch the game folder.
void set_override(const std::string& install_relative, const std::string& host_file);
// Notifies the case cache that a directory's contents changed.
void invalidate(const std::string& host_dir);

std::string cwd();
bool set_cwd(const std::string& win);

}  // namespace vfs
