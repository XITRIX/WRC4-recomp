#pragma once
namespace switch_platform {
// Sample as early as possible, before loading guest modules or creating windows.
bool graphics_menu_override();
// Runs and fully destroys Borealis before the guest/SDL renderer begins.
bool show_graphics_menu(bool force);
}
