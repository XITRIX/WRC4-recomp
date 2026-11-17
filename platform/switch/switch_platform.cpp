// Nintendo Switch (libnx) parts of the platform layer: what the Apple builds
// get from platform/apple (dialogs, cloud saves, MetalFX), plus the Switch's
// own start-up checks. Windows, events and input are SDL3 (platform/sdl), the
// devkitPro SDL3 port (third_party/patches/sdl3).
#include <switch.h>
#include <SDL3/SDL.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <filesystem>
#include <iterator>
#include "../../shims/vfs.h"
#include <string>

#include "../platform.h"
#include "text_prompt.h"
#include "recomp/host.h"

namespace {

// The error applet: the one dialog every launch mode can show. Blocks until dismissed.
void show_error(const std::string& message, const std::string& details) {
    ErrorApplicationConfig c;
    if (R_SUCCEEDED(errorApplicationCreate(&c, message.c_str(), details.empty() ? nullptr : details.c_str())))
        errorApplicationShow(&c);
}

}  // namespace

namespace platform {

// Serialize the modal HOS applet with SDL event polling. XShowKeyboardUI queues
// its asynchronous request on this thread; other callers may use a worker.
bool prompt_text(const std::string& title, const std::string& message, const std::string& initial,
                 std::string& result) {
    return switch_platform::prompt_text(title,message,initial,0,64,result);
}
} // namespace platform

namespace switch_platform {
bool prompt_text(const std::string& title,const std::string& message,const std::string& initial,
                 unsigned minimum,unsigned maximum,std::string& result) {
    struct Prompt {
        const std::string& title;
        const std::string& message;
        const std::string& initial;
        std::string& result;
        unsigned minimum,maximum;
        bool ok = false;
    } prompt{title, message, initial, result,minimum,maximum};
    auto show = [](void* data) {
        auto& p = *static_cast<Prompt*>(data);
        SwkbdConfig kbd;
        Result rc = swkbdCreate(&kbd, 0);
        if (R_FAILED(rc)) {
            rt::log("platform: HOS keyboard creation failed: %08X", unsigned(rc));
            return;
        }
        swkbdConfigMakePresetDefault(&kbd);
        swkbdConfigSetHeaderText(&kbd, p.title.c_str());
        swkbdConfigSetSubText(&kbd, p.message.c_str());
        swkbdConfigSetInitialText(&kbd, p.initial.c_str());
        swkbdConfigSetStringLenMin(&kbd,p.minimum);
        swkbdConfigSetStringLenMax(&kbd,p.maximum);
        char out[256] = {};
        rc = swkbdShow(&kbd, out, sizeof out);
        swkbdClose(&kbd);
        p.ok = R_SUCCEEDED(rc);
        if (p.ok) p.result = out;
        else rt::log("platform: HOS keyboard closed without input: %08X", unsigned(rc));
    };
    // The pending XLive request lets the game keep presenting. Park it while
    // the system owns the screen, and resume on success, cancellation or error.
    platform::set_game_paused(true);
    const bool dispatched = SDL_RunOnMainThread(show, &prompt, true);
    platform::set_game_paused(false);
    if (!dispatched) rt::log("platform: HOS keyboard dispatch failed: %s", SDL_GetError());
    return dispatched && prompt.ok;
}
} // namespace switch_platform

namespace platform {

// No two-button dialog on Horizon outside a graphics stack: the first option.
int choose(const std::string& title, const std::string& message, const std::string&, const std::string&) {
    rt::log("platform: %s: %s (first option taken)", title.c_str(), message.c_str());
    return 0;
}

bool choose_folder(const std::string&, std::string&) { return false; }
void set_app_icon(const std::string&) {}  // the NRO carries its icon

void cloud_saves_start(const std::string&) {}
void cloud_saves_flush() {}

void metalfx_init() {}
bool metalfx_supported() { return false; }
bool metalfx_enabled() { return false; }
void set_metalfx_enabled(bool) {}

}  // namespace platform

namespace switch_platform {

#if defined(__SWITCH2__)
namespace {
ClkrstSession g_cpu_clock_session{};
u32 g_original_cpu_clock_hz = 0;
}  // namespace

void restore_cpu_clock() {
    if (!serviceIsActive(&g_cpu_clock_session.s)) return;
    const Result rc = clkrstSetClockRate(&g_cpu_clock_session, g_original_cpu_clock_hz);
    if (R_FAILED(rc))
        rt::log("Switch 2: CPU clock restore to %u Hz failed: %08X", g_original_cpu_clock_hz, unsigned(rc));
    clkrstCloseSession(&g_cpu_clock_session);
    clkrstExit();
}

void boost_cpu_clock() {
    if (serviceIsActive(&g_cpu_clock_session.s)) return;
    // Request 1.7 GHz for the game; leave GPU and memory clocks alone.
    constexpr u32 kCpuClockHz = 1'700'000'000;
    Result rc = clkrstInitialize();
    if (R_FAILED(rc)) {
        rt::log("Switch 2: CPU clock service unavailable: %08X", unsigned(rc));
        return;
    }
    rc = clkrstOpenSession(&g_cpu_clock_session, PcvModuleId_CpuBus, 3);
    if (R_FAILED(rc)) {
        rt::log("Switch 2: CPU clock session failed: %08X", unsigned(rc));
        clkrstExit();
        return;
    }
    rc = clkrstGetClockRate(&g_cpu_clock_session, &g_original_cpu_clock_hz);
    if (R_FAILED(rc) || std::atexit(restore_cpu_clock) != 0) {
        rt::log("Switch 2: cannot preserve CPU clock for exit (query result %08X); skipping boost", unsigned(rc));
        clkrstCloseSession(&g_cpu_clock_session);
        clkrstExit();
        return;
    }
    rc = clkrstSetClockRate(&g_cpu_clock_session, kCpuClockHz);
    if (R_FAILED(rc)) {
        rt::log("Switch 2: CPU clock request for %u Hz failed: %08X", kCpuClockHz, unsigned(rc));
        restore_cpu_clock();
        return;
    }
    u32 actual_hz = 0;
    rc = clkrstGetClockRate(&g_cpu_clock_session, &actual_hz);
    if (R_SUCCEEDED(rc))
        rt::log("Switch 2: CPU clock %u -> %u Hz (requested %u Hz)",
                g_original_cpu_clock_hz, actual_hz, kCpuClockHz);
    else
        rt::log("Switch 2: CPU clock requested %u Hz; readback failed: %08X", kCpuClockHz, unsigned(rc));
}
#endif

bool check_launch_mode() {
    const AppletType type = appletGetAppletType();
    if (type == AppletType_Application || type == AppletType_SystemApplication) return true;
    show_error("WRC 4 needs application memory.",
               "Hold R while launching an installed game, then select WRC 4 in the Homebrew Menu.");
    return false;
}

void report_missing_game(const std::string& dir) {
    show_error("WRC 4 game files not found.",
               "Copy the \"WRC 4\" game folder (the one with WRC4.exe) to " + dir + " on the SD card.");
}

}  // namespace switch_platform
