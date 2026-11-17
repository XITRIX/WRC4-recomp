// user32 + gdi32. Windows are records backed by platform windows; messages go
// through a per-process queue that the platform layer will feed with input.
// Window creation delivers WM_NCCREATE/WM_CREATE synchronously like Windows.
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cwctype>
#include <set>
#include <vector>
#include <deque>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>

#include "../../platform/platform.h"
#include "../guest_printf.h"
#include "../shim.h"
#include "../input/keyboard_layout.h"
#include "../input/host_input.h"
#include "../input/text_input.h"

using namespace shim;

namespace {

constexpr uint32_t WM_CREATE = 0x01, WM_DESTROY = 0x02, WM_SIZE = 0x05, WM_ACTIVATE = 0x06, WM_SETFOCUS = 0x07,
                   WM_QUIT = 0x12, WM_SHOWWINDOW = 0x18, WM_ACTIVATEAPP = 0x1C, WM_NCCREATE = 0x81;

struct WndClass {
    uint32_t wndproc = 0, style = 0, instance = 0, atom = 0, cursor = 0, icon = 0, brush = 0;
    uint32_t window_extra = 0;
};
struct Window {
    uint32_t wndproc = 0, style = 0, exstyle = 0, userdata = 0;
    uint32_t parent = 0, menu = 0, instance = 0, thread = 0, atom = 0, show = 0;
    std::vector<uint8_t> extra;
    std::string title;
    int32_t x = 0, y = 0, w = 1280, h = 720;
    bool visible = false;
    platform::Window host = nullptr;  // SDL window backing this HWND
    std::string class_name;
};
struct Msg {
    uint32_t hwnd, msg, wparam, lparam, thread;
};

std::mutex g_mu;
std::map<std::string, WndClass> g_classes;  // lower-case class name or "#atom"
std::map<uint32_t, Window> g_windows;
std::deque<Msg> g_queue;
std::condition_variable g_messages;
std::set<uint32_t> g_message_threads;
std::map<std::string, uint32_t> g_registered_messages;
std::map<uint32_t,uint32_t> g_queue_changed;
uint32_t g_next_message = 0xC000;
uint32_t g_cursor = 0;
std::array<bool,256> g_async_keys{};
std::atomic<uint64_t> g_input_generation{1};
constexpr uint32_t kInvalidWindow = 1400, kInvalidMenu = 1401;
uint32_t g_next_hwnd = 0x00010010, g_next_atom = 0xC000;
uint32_t g_focus = 0;
std::optional<bool> g_host_app_active;
int g_cursor_count = 0;

uint32_t queue_bits(uint32_t message) {
    if (message >= 0x100 && message <= 0x109) return 1;
    if (message == 0x200) return 2;
    if (message >= 0x201 && message <= 0x20E) return 4;
    if (message == 0xF) return 0x20;
    if (message == 0x113) return 0x10;
    return 0x108; // QS_POSTMESSAGE | QS_ALLPOSTMESSAGE
}

void screen_size(int32_t* w, int32_t* h) {
    static const std::array<int32_t,2> size=[] {
        int width=0,height=0;platform::display_size(&width,&height);
        return std::array<int32_t,2>{{width,height}};
    }();
    *w = size[0];
    *h = size[1];
}

std::string class_key(uint32_t name_or_atom, bool wide) {
    if (name_or_atom < 0x10000) return "#" + std::to_string(name_or_atom);
    std::string s = wide ? from_utf16(name_or_atom) : rt::host_str(name_or_atom);
    for (char& ch : s) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

uint32_t register_class(uint32_t wc, bool wide, bool extended) {
    if (!wc || (extended && rd32(wc) != 48)) { set_last_error(ERROR_INVALID_PARAMETER); return 0; }
    const uint32_t offset = extended ? 4 : 0;
    WndClass k;
    k.style = rd32(wc + offset);
    k.wndproc = rd32(wc + offset + 4);
    k.instance = rd32(wc + offset + 16);
    k.window_extra = rd32(wc + offset + 12);
    k.icon = rd32(wc + offset + 20); k.cursor = rd32(wc + offset + 24); k.brush = rd32(wc + offset + 28);
    const uint32_t name_ptr = rd32(wc + offset + 36);
    if (!name_ptr || !k.wndproc || k.window_extra > 65536) { set_last_error(ERROR_INVALID_PARAMETER); return 0; }
    const std::string name = class_key(name_ptr, wide);
    std::lock_guard lk(g_mu);
    if (g_classes.count(name)) { set_last_error(1410); return 0; }
    if (g_next_atom > 0xFFFF) { set_last_error(ERROR_NOT_ENOUGH_MEMORY); return 0; }
    k.atom = g_next_atom++;
    g_classes[name] = k;
    g_classes["#" + std::to_string(k.atom)] = k;
    return k.atom;
}

uint32_t unregister_class(uint32_t name, bool wide) {
    const auto key = class_key(name, wide);
    std::lock_guard lk(g_mu);
    const auto it = g_classes.find(key);
    if (it == g_classes.end()) { set_last_error(1411); return 0; }
    const uint32_t atom = it->second.atom;
    for (const auto& [h, window] : g_windows)
        if (window.atom == atom) { set_last_error(1412); return 0; }
    for (auto it = g_classes.begin(); it != g_classes.end(); )
        if (it->second.atom == atom) it = g_classes.erase(it); else ++it;
    return 1;
}

uint32_t wndproc_of(uint32_t hwnd) {
    std::lock_guard lk(g_mu);
    auto it = g_windows.find(hwnd);
    return it == g_windows.end() ? 0 : it->second.wndproc;
}

uint32_t send(X86* c, uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp) {
    const uint32_t proc = wndproc_of(hwnd);
    if (!proc) return 0;
    return callback(c, proc, {hwnd, msg, wp, lp});
}

uint32_t create_window(X86* c, const Args& a, bool wide) {
    const std::string key = class_key(a[1], wide);
    WndClass k;
    {
        std::lock_guard lk(g_mu);
        auto it = g_classes.find(key);
        if (it == g_classes.end()) {
            rt::log("CreateWindowEx: unknown class %s", key.c_str());
            set_last_error(1407);
            return 0;
        }
        k = it->second;
    }
    Window w;
    w.class_name = a[1] < 0x10000 ? key : (wide ? from_utf16(a[1]) : std::string(rt::host_str(a[1])));
    w.title = a[2] ? (wide ? from_utf16(a[2]) : std::string(a.str(2))) : "";
    w.parent = a[8]; w.menu = a[9]; w.instance = a[10]; w.thread = rt::current_thread_id(); w.atom = k.atom;
    w.extra.resize(k.window_extra);
    w.wndproc = k.wndproc;
    w.exstyle = a[0];
    w.style = a[3];
    w.visible = (w.style & 0x10000000) != 0;
    w.show = w.visible ? 1 : 0;
    w.x = int32_t(a[4]) == int32_t(0x80000000) ? 0 : int32_t(a[4]);
    w.y = int32_t(a[5]) == int32_t(0x80000000) ? 0 : int32_t(a[5]);
    if (int32_t(a[6]) > 0 && int32_t(a[6]) != int32_t(0x80000000)) w.w = int32_t(a[6]);
    if (int32_t(a[7]) > 0 && int32_t(a[7]) != int32_t(0x80000000)) w.h = int32_t(a[7]);
    // Top-level windows get a real host window; child windows are records only.
    if (!(w.style & 0x40000000))  // WS_CHILD
        w.host = platform::create_window(w.w, w.h, w.title.c_str());
    if (!(w.style & 0x40000000) && !w.host) { set_last_error(ERROR_NOT_ENOUGH_MEMORY); return 0; }
    uint32_t hwnd;
    {
        std::lock_guard lk(g_mu);
        hwnd = g_next_hwnd;
        g_next_hwnd += 0x10;
        g_windows[hwnd] = w;
        if (w.visible) g_focus = hwnd;
        g_message_threads.insert(w.thread);
    }
    // CREATESTRUCTA on the heap for WM_NCCREATE/WM_CREATE.
    const uint32_t cs = rt::heap_alloc(48, true);
    wr32(cs + 0, a[11]);   // lpCreateParams
    wr32(cs + 4, a[10]);   // hInstance
    wr32(cs + 8, a[9]);    // hMenu
    wr32(cs + 12, a[8]);   // hwndParent
    wr32(cs + 16, uint32_t(w.h));
    wr32(cs + 20, uint32_t(w.w));
    wr32(cs + 24, uint32_t(w.y));
    wr32(cs + 28, uint32_t(w.x));
    wr32(cs + 32, w.style);
    wr32(cs + 36, a[2]);
    wr32(cs + 40, a[1]);
    wr32(cs + 44, w.exstyle);
    const bool created = send(c, hwnd, WM_NCCREATE, 0, cs) && send(c, hwnd, WM_CREATE, 0, cs) != 0xFFFFFFFF;
    if (!created) {
        { std::lock_guard lk(g_mu); g_windows.erase(hwnd); }
        if (w.host) platform::destroy_window(w.host);
        rt::heap_free(cs);
        return 0;
    }
    rt::heap_free(cs);
    rt::log("CreateWindowEx(%s) -> 0x%X (%dx%d)", key.c_str(), hwnd, w.w, w.h);
    return hwnd;
}

uint32_t peek(const Args& a) {
    if (!a[0]) { set_last_error(ERROR_INVALID_PARAMETER); return 0; }
    const uint32_t thread = rt::current_thread_id();
    std::lock_guard lk(g_mu);
    g_message_threads.insert(thread);
    const auto it = std::find_if(g_queue.begin(), g_queue.end(), [&](const Msg& msg) {
        if (msg.thread != thread) return false;
        if (msg.msg == WM_QUIT) return true;
        if (a[1] == 0xFFFFFFFF ? msg.hwnd != 0 : (a[1] && msg.hwnd != a[1])) return false;
        return (!a[2] && !a[3]) || (msg.msg >= a[2] && msg.msg <= a[3]);
    });
    if (it == g_queue.end()) return 0;
    const Msg m = *it;
    if (a[4] & 1) g_queue.erase(it);
    const uint32_t d = a[0];
    wr32(d, m.hwnd); wr32(d + 4, m.msg); wr32(d + 8, m.wparam); wr32(d + 12, m.lparam);
    wr32(d + 16, uint32_t(SDL_GetTicks())); wr32(d + 20, 0); wr32(d + 24, 0);
    return 1;
}

uint32_t dispatch(X86* c, uint32_t msg) {
    return send(c, rd32(msg), rd32(msg + 4), rd32(msg + 8), rd32(msg + 12));
}

void write_rect(uint32_t r, int32_t l, int32_t t, int32_t rr, int32_t b) {
    wr32(r + 0, uint32_t(l));
    wr32(r + 4, uint32_t(t));
    wr32(r + 8, uint32_t(rr));
    wr32(r + 12, uint32_t(b));
}



}  // namespace

namespace shim {
void invalidate_host_input_snapshot() { g_input_generation.fetch_add(1,std::memory_order_release); }
// Host window behind an HWND (used by the D3D9 bridge).
void* host_window(uint32_t hwnd) {
    std::lock_guard lk(g_mu);
    if (!hwnd && !g_windows.empty()) return g_windows.begin()->second.host;
    auto it = g_windows.find(hwnd);
    return it == g_windows.end() ? nullptr : it->second.host;
}

// Used by the platform layer to deliver input and lifecycle messages.
void post_message(uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp) {
    std::lock_guard lk(g_mu);
    uint32_t thread = rt::current_thread_id();
    if (!hwnd && !g_windows.empty() && msg != WM_QUIT) hwnd = g_focus ? g_focus : g_windows.begin()->first;
    if (const auto it = g_windows.find(hwnd); it != g_windows.end()) thread = it->second.thread;
    if (msg == WM_ACTIVATE || msg == WM_ACTIVATEAPP) {
        if (wp) g_focus = hwnd; else if (!hwnd || g_focus == hwnd) g_focus = 0;
    }
    g_queue.push_back(Msg{hwnd, msg, wp, lp, thread});
    g_queue_changed[thread] |= queue_bits(msg);
    g_messages.notify_all();
}

uint32_t post_host_window_focus(void* host, bool focused, void* keyboard_focus) {
    invalidate_host_input_snapshot();
    std::lock_guard lk(g_mu);
    if (!host) return 0;
    // Mobile platforms may share one physical window between guest HWNDs.
    // Prefer its current active HWND, then its latest visible guest window.
    uint32_t hwnd = 0;
    const auto active = g_windows.find(g_focus);
    if (active != g_windows.end() && active->second.host == host) hwnd = g_focus;
    if (!hwnd) for (auto it = g_windows.rbegin(); it != g_windows.rend(); ++it)
        if (it->second.host == host && it->second.visible) { hwnd = it->first; break; }
    if (!hwnd) for (auto it = g_windows.rbegin(); it != g_windows.rend(); ++it)
        if (it->second.host == host) { hwnd = it->first; break; }
    if (!hwnd) return 0; // A delayed event for a destroyed SDL window.

    auto enqueue = [&](uint32_t target, uint32_t message, uint32_t value) {
        const uint32_t thread = g_windows.at(target).thread;
        g_queue.push_back(Msg{target, message, value, 0, thread});
        g_queue_changed[thread] |= queue_bits(message);
    };
    bool app_active = focused;
    if (!app_active && keyboard_focus) for (const auto& [id, window] : g_windows)
        if (window.host == keyboard_focus) { app_active = true; break; }
    // WM_ACTIVATEAPP describes an application transition, not a transition
    // between this application's helper and game windows. All of its top-level
    // windows must receive it, including the game when a helper loses focus.
    if (!g_host_app_active || *g_host_app_active != app_active) {
        for (const auto& [id, window] : g_windows)
            if (!window.parent) enqueue(id, WM_ACTIVATEAPP, app_active);
        g_host_app_active = app_active;
    }
    if (focused) g_focus = hwnd;
    else if (g_focus == hwnd) g_focus = 0;
    enqueue(hwnd, WM_ACTIVATE, focused);
    g_messages.notify_all();
    return hwnd;
}
}  // namespace shim

STDCALL(user32, RegisterClassExA, 1) { return register_class(a[0], false, true); }
STDCALL(user32, RegisterClassExW, 1) { return register_class(a[0], true, true); }
STDCALL(user32, RegisterClassA, 1) { return register_class(a[0], false, false); }
STDCALL(user32, RegisterClassW, 1) { return register_class(a[0], true, false); }
STDCALL(user32, UnregisterClassA, 2) { return unregister_class(a[0], false); }
STDCALL(user32, UnregisterClassW, 2) { return unregister_class(a[0], true); }
STDCALL(user32, CreateWindowExA, 12) { return create_window(c, a, false); }
STDCALL(user32, CreateWindowExW, 12) { return create_window(c, a, true); }
STDCALL(user32, DestroyWindow, 1) {
    send(c, a[0], WM_DESTROY, 0, 0);
    platform::Window host = nullptr;
    {
        std::lock_guard lk(g_mu);
        auto it = g_windows.find(a[0]);
        if (it != g_windows.end()) host = it->second.host;
        if (it == g_windows.end()) { set_last_error(kInvalidWindow); return 0; }
        if (g_focus == a[0]) g_focus = 0;
        g_windows.erase(a[0]);
    }
    if (host) platform::destroy_window(host);
    return 1;
}
STDCALL(user32, DefWindowProcA, 4) { return a[1] == WM_NCCREATE ? 1 : 0; }
STDCALL(user32, DefWindowProcW, 4) { return a[1] == WM_NCCREATE ? 1 : 0; }
STDCALL(user32, PeekMessageA, 5) { return peek(a); }
STDCALL(user32, PeekMessageW, 5) { return peek(a); }
STDCALL(user32, TranslateMessage, 1) { return 0; }
STDCALL(user32, DispatchMessageA, 1) { return dispatch(c, a[0]); }
STDCALL(user32, DispatchMessageW, 1) { return dispatch(c, a[0]); }
STDCALL(user32, SendMessageA, 4) { return send(c, a[0], a[1], a[2], a[3]); }
STDCALL(user32, PostQuitMessage, 1) {
    post_message(0, WM_QUIT, a[0], 0);
    return 0;
}
STDCALL(user32, ShowWindow, 2) {
    platform::Window host = nullptr;
    bool was_visible;
    {
        std::lock_guard lk(g_mu);
        auto it = g_windows.find(a[0]);
        if (it == g_windows.end()) return 0;
        was_visible = it->second.visible;
        it->second.visible = a[1] != 0;
        it->second.show = a[1];
        if (a[1]) g_focus = a[0]; else if (g_focus == a[0]) g_focus = 0;
        host = it->second.host;
    }
    if (host) platform::show_window(host, a[1] != 0);
    send(c, a[0], WM_SHOWWINDOW, a[1] != 0, 0);
    if (a[1] && !was_visible) {
        // Windows activates a newly shown top-level window.
        send(c, a[0], WM_ACTIVATEAPP, 1, 0);
        send(c, a[0], WM_ACTIVATE, 1, 0);
        send(c, a[0], WM_SETFOCUS, 0, 0);
    }
    return was_visible;
}
STDCALL(user32, UpdateWindow, 1) { return 1; }
STDCALL(user32, IsWindowVisible, 1) {
    std::lock_guard lk(g_mu);
    auto it = g_windows.find(a[0]);
    return it != g_windows.end() && it->second.visible;
}
STDCALL(user32, SetWindowPos, 7) {
    platform::Window host = nullptr;
    int32_t w = 0, h = 0;
    const uint32_t flags = a[6];
    {
        std::lock_guard lk(g_mu);
        auto it = g_windows.find(a[0]);
        if (it == g_windows.end()) return 0;
        if (!(flags & 0x2)) { it->second.x = int32_t(a[2]); it->second.y = int32_t(a[3]); }  // SWP_NOMOVE
        if (!(flags & 0x1)) { it->second.w = int32_t(a[4]); it->second.h = int32_t(a[5]); }  // SWP_NOSIZE
        host = it->second.host;
        w = it->second.w;
        h = it->second.h;
    }
    if (host && !(flags & 0x1) && w > 0 && h > 0) platform::set_window_size(host, w, h);
    return 1;
}
STDCALL(user32, AdjustWindowRect, 3) { return 1; }  // borderless: client == window
STDCALL(user32, GetClientRect, 2) {
    std::lock_guard lk(g_mu);
    auto it = g_windows.find(a[0]);
    if (it == g_windows.end()) return 0;
    write_rect(a[1], 0, 0, it->second.w, it->second.h);
    return 1;
}
STDCALL(user32, GetWindowRect, 2) {
    std::lock_guard lk(g_mu);
    auto it = g_windows.find(a[0]);
    if (it == g_windows.end()) return 0;
    const Window& w = it->second;
    write_rect(a[1], w.x, w.y, w.x + w.w, w.y + w.h);
    return 1;
}
namespace {
uint32_t window_long(uint32_t hwnd, int32_t index, bool change, uint32_t value) {
    std::lock_guard lk(g_mu);
    auto it = g_windows.find(hwnd);
    if (it == g_windows.end()) { set_last_error(kInvalidWindow); return 0; }
    Window& window = it->second;
    uint32_t* field = nullptr;
    switch (index) {
        case -4: field = &window.wndproc; break;
        case -6: field = &window.instance; break;
        case -8: field = &window.parent; break;
        case -12: field = &window.menu; break;
        case -16: field = &window.style; break;
        case -20: field = &window.exstyle; break;
        case -21: field = &window.userdata; break;
        default:
            if (index >= 0 && uint64_t(index) + 4 <= window.extra.size()) {
                uint32_t old; std::memcpy(&old, window.extra.data() + index, 4);
                if (change) std::memcpy(window.extra.data() + index, &value, 4);
                return old;
            }
            set_last_error(ERROR_INVALID_PARAMETER); return 0;
    }
    const uint32_t old = *field;
    if (change) *field = value;
    return old;
}
uint32_t window_text(uint32_t hwnd, uint32_t output, uint32_t capacity, bool wide) {
    std::lock_guard lk(g_mu);
    const auto it = g_windows.find(hwnd);
    if (it == g_windows.end()) { set_last_error(kInvalidWindow); return 0; }
    if (!output || !capacity) return 0;
    return wide ? copy_out_w(output, capacity, it->second.title) : copy_out(output, capacity, it->second.title);
}
}
STDCALL(user32, GetWindowLongA, 2) { return window_long(a[0], int32_t(a[1]), false, 0); }
STDCALL(user32, GetWindowLongW, 2) { return window_long(a[0], int32_t(a[1]), false, 0); }
STDCALL(user32, SetWindowLongA, 3) { return window_long(a[0], int32_t(a[1]), true, a[2]); }
STDCALL(user32, SetWindowLongW, 3) { return window_long(a[0], int32_t(a[1]), true, a[2]); }
STDCALL(user32, GetWindowTextA, 3) { return window_text(a[0], a[1], a[2], false); }
STDCALL(user32, GetWindowTextW, 3) { return window_text(a[0], a[1], a[2], true); }
STDCALL(user32, SetFocus, 1) {
    std::lock_guard lk(g_mu);
    if (a[0] && !g_windows.count(a[0])) { set_last_error(kInvalidWindow); return 0; }
    const uint32_t prev = g_focus; g_focus = a[0]; return prev;
}
STDCALL(user32, ShowCursor, 1) {
    int count;
    { std::lock_guard lk(g_mu); count = a[0] ? ++g_cursor_count : --g_cursor_count; }
    SDL_RunOnMainThread([](void* data) { if (intptr_t(data) >= 0) SDL_ShowCursor(); else SDL_HideCursor(); }, reinterpret_cast<void*>(intptr_t(count)), true);
    return uint32_t(count);
}
STDCALL(user32, ClipCursor, 1) { return 1; }
STDCALL(user32, ReleaseCapture, 0) { return 1; }
namespace {
uint32_t load_cursor(uint32_t instance, uint32_t resource) {
    if (instance || resource < 32512 || resource > 32651) { set_last_error(ERROR_NOT_SUPPORTED); return 0; }
    switch (resource) {
        case 32512: case 32513: case 32514: case 32515: case 32516: case 32642: case 32643:
        case 32644: case 32645: case 32646: case 32648: case 32649: case 32650: case 32651: return resource;
        default: set_last_error(ERROR_NOT_SUPPORTED); return 0;
    }
}
}
STDCALL(user32, LoadCursorA, 2) { return load_cursor(a[0], a[1]); }
STDCALL(user32, LoadCursorW, 2) { return load_cursor(a[0], a[1]); }
STDCALL(user32, LoadIconA, 2) { return 0x00010005; }
STDCALL(user32, LoadBitmapA, 2) { return 0x00010007; }
STDCALL(user32, GetDC, 1) { return 0x00010101; }
STDCALL(user32, ReleaseDC, 2) { return 1; }
STDCALL(user32, BeginPaint, 2) {
    std::memset(rt::host_ptr(a[1]), 0, 64);
    wr32(a[1], 0x00010101);
    return 0x00010101;
}
STDCALL(user32, EndPaint, 2) { return 1; }

STDCALL(user32, EnumDisplaySettingsA, 3) {
    const uint32_t mode = a[1], d = a[2];
    const auto& modes = platform::display_modes();
    const platform::DisplayMode* m;
    if (mode == 0xFFFFFFFF || mode == 0xFFFFFFFE) {  // current / registry: native (x1)
        m = &modes[0];
        for (const auto& x : modes)
            if (x.scale == 1.0f) m = &x;
    } else if (mode < modes.size()) {
        m = &modes[mode];
    } else {
        return 0;
    }
    std::memset(rt::host_ptr(d + 32), 0, 124);
    copy_out(d, 32, "\\\\.\\DISPLAY1");
    wr16(d + 36, 156);
    wr32(d + 40, 0x5C0000);  // DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY
    wr32(d + 104, 32);
    wr32(d + 108, m->width);
    wr32(d + 112, m->height);
    wr32(d + 120, m->refresh);
    return 1;
}
namespace {
// These preferences belong to the guest's virtual desktop. They never modify
// macOS/iOS/Switch settings. Fonts/metrics share one canonical Unicode state.
bool desktop_span(uint32_t pointer,uint64_t bytes) {
    if(!pointer || uint64_t(pointer)+bytes>(uint64_t(1)<<32))return false;
    for(uint64_t at=pointer,end=uint64_t(pointer)+bytes;at<end;) {
        const auto region=rt::vm_query(uint32_t(at));const uint64_t next=uint64_t(region.base)+region.size;
        if(region.free || !region.committed || next<=at)return false;at=std::min(next,end);
    }
    return true;
}
struct DesktopFont {
    std::array<int32_t,5> longs{{-12,0,0,0,400}};
    std::array<uint8_t,8> bytes{{0,0,0,1,0,0,0,0}};
    std::u16string face=u"Segoe UI";
};
struct DesktopSettings {
    std::array<int32_t,9> metrics{{1,17,17,18,23,15,18,18,19}};
    std::array<DesktopFont,5> fonts;
    int32_t padded_border=4;
    DesktopFont icon_font;
    int32_t icon_horizontal=75,icon_vertical=75;
    bool icon_wrap=true;
    std::array<int32_t,4> work{{0,0,0,0}};
    bool work_set=false;
    std::map<uint32_t,uint32_t> values{{1,0},{10,31},{14,600},{16,0},{22,1},{27,0},{38,1},{56,0},
        {74,0},{0x62,4},{0x64,4},{0x66,400},{0x68,3},{0x6A,400},{0x70,10},{0x72,0},
        {0x1000,0},{0x1002,0},{0x1004,0},{0x1006,0},{0x1008,0},{0x100A,1},{0x100C,0},{0x100E,0},
        {0x1012,0},{0x1014,0},{0x1016,0},{0x1018,0},{0x101A,0},{0x1022,0},{0x1024,0},{0x103E,0},{0x1042,0}};
};
DesktopSettings g_desktop;
std::mutex g_desktop_mu;
const std::array<char16_t,32> kDesktop1252={{0x20AC,0x81,0x201A,0x192,0x201E,0x2026,0x2020,0x2021,
    0x2C6,0x2030,0x160,0x2039,0x152,0x8D,0x17D,0x8F,0x90,0x2018,0x2019,0x201C,0x201D,0x2022,
    0x2013,0x2014,0x2DC,0x2122,0x161,0x203A,0x153,0x9D,0x17E,0x178}};
char16_t desktop_decode(uint8_t ch){return ch>=0x80&&ch<0xA0?kDesktop1252[ch-0x80]:char16_t(ch);}
uint8_t desktop_encode(char16_t ch){if(ch<0x80 || (ch>=0xA0&&ch<=0xFF))return uint8_t(ch);const auto found=std::find(kDesktop1252.begin(),kDesktop1252.end(),ch);return found==kDesktop1252.end()?'?':uint8_t(0x80+found-kDesktop1252.begin());}
void write_font(uint32_t output,const DesktopFont& font,bool wide) {
    std::memset(rt::host_ptr(output),0,wide?92:60);
    for(uint32_t i=0;i<5;++i)wr32(output+4*i,uint32_t(font.longs[i]));
    std::memcpy(rt::host_ptr(output+20),font.bytes.data(),8);
    for(uint32_t i=0;i<font.face.size() && i<31;++i)if(wide)wr16(output+28+2*i,font.face[i]);else wr8(output+28+i,desktop_encode(font.face[i]));
}
bool read_font(uint32_t input,DesktopFont& font,bool wide) {
    if(!desktop_span(input,wide?92:60))return false;
    for(uint32_t i=0;i<5;++i)font.longs[i]=int32_t(rd32(input+4*i));
    if(font.longs[0]<-10000 || font.longs[0]>10000 || font.longs[1]<-10000 || font.longs[1]>10000 || font.longs[4]<0 || font.longs[4]>1000)return false;
    std::memcpy(font.bytes.data(),rt::host_ptr(input+20),8);font.face.clear();
    for(uint32_t i=0;i<32;++i){const char16_t ch=wide?char16_t(rd16(input+28+2*i)):desktop_decode(rd8(input+28+i));if(!ch)return true;font.face+=ch;}
    return false;
}
void setting_changed(uint32_t action,uint32_t flags) {
    if(!(flags&2))return;
    std::vector<uint32_t> windows;
    {std::lock_guard lk(g_mu);for(const auto& [hwnd,window]:g_windows)windows.push_back(hwnd);}
    for(uint32_t hwnd:windows)post_message(hwnd,0x1A,action,0); // WM_SETTINGCHANGE
}
uint32_t system_parameters(uint32_t action,uint32_t parameter,uint32_t output,uint32_t flags,bool wide) {
    auto invalid=[](){set_last_error(ERROR_INVALID_PARAMETER);return 0u;};
    auto unsupported=[](){set_last_error(ERROR_NOT_SUPPORTED);return 0u;};
    if(flags&~3u)return invalid();
    const uint32_t font_size=wide?92:60;
    // Normalize the initial work area outside the state lock: querying the
    // platform display may synchronously dispatch to SDL's main thread.
    if(action==47 || action==48){int32_t width,height;screen_size(&width,&height);std::lock_guard lk(g_desktop_mu);if(!g_desktop.work_set)g_desktop.work={{0,0,width,height}};}
    if(action==41 || action==42) {
        const uint32_t basic=40+5*font_size;
        if(!desktop_span(output,4))return invalid();const uint32_t size=rd32(output);
        if((size!=basic && size!=basic+4) || (parameter && parameter!=size) || !desktop_span(output,size))return invalid();
        const std::array<uint32_t,9> offsets{{4,8,12,16,20,24+font_size,28+font_size,32+2*font_size,36+2*font_size}};
        const std::array<uint32_t,5> fonts{{24,32+font_size,40+2*font_size,40+3*font_size,40+4*font_size}};
        if(action==41) {
            std::lock_guard lk(g_desktop_mu);std::memset(rt::host_ptr(output),0,size);wr32(output,size);
            for(uint32_t i=0;i<9;++i)wr32(output+offsets[i],uint32_t(g_desktop.metrics[i]));
            for(uint32_t i=0;i<5;++i)write_font(output+fonts[i],g_desktop.fonts[i],wide);
            if(size==basic+4)wr32(output+basic,uint32_t(g_desktop.padded_border));return 1;
        }
        if(flags&1)return unsupported();
        std::array<int32_t,9> next_metrics;std::array<DesktopFont,5> next_fonts;
        for(uint32_t i=0;i<9;++i){next_metrics[i]=int32_t(rd32(output+offsets[i]));if(next_metrics[i]<0 || next_metrics[i]>10000)return invalid();}
        for(uint32_t i=0;i<5;++i)if(!read_font(output+fonts[i],next_fonts[i],wide) || next_fonts[i].longs[0]>=0)return invalid();
        const int32_t padded=size==basic+4?int32_t(rd32(output+basic)):-1;if((size==basic+4 && padded<0) || padded>10000)return invalid();
        {std::lock_guard lk(g_desktop_mu);g_desktop.metrics=next_metrics;g_desktop.fonts=std::move(next_fonts);if(size==basic+4)g_desktop.padded_border=padded;}
        setting_changed(action,flags);return 1;
    }
    if(action==31 || action==34) { // SPI_GET/SETICONTITLELOGFONT
        if((parameter && parameter!=font_size) || !desktop_span(output,font_size))return invalid();
        if(action==31){std::lock_guard lk(g_desktop_mu);write_font(output,g_desktop.icon_font,wide);return 1;}
        if(flags&1)return unsupported();DesktopFont font;if(!read_font(output,font,wide))return invalid();
        {std::lock_guard lk(g_desktop_mu);g_desktop.icon_font=std::move(font);}setting_changed(action,flags);return 1;
    }
    if(action==45 || action==46) { // SPI_GET/SETICONMETRICS
        const uint32_t size=16+font_size;
        if((parameter && parameter!=size) || !desktop_span(output,size) || rd32(output)!=size)return invalid();
        if(action==45){std::lock_guard lk(g_desktop_mu);wr32(output+4,g_desktop.icon_horizontal);wr32(output+8,g_desktop.icon_vertical);wr32(output+12,g_desktop.icon_wrap);write_font(output+16,g_desktop.icon_font,wide);return 1;}
        if(flags&1)return unsupported();DesktopFont font;
        const int32_t x=rd32(output+4),y=rd32(output+8);if(x<32 || y<32 || x>10000 || y>10000 || !read_font(output+16,font,wide))return invalid();
        {std::lock_guard lk(g_desktop_mu);g_desktop.icon_horizontal=x;g_desktop.icon_vertical=y;g_desktop.icon_wrap=rd32(output+12)!=0;g_desktop.icon_font=std::move(font);}setting_changed(action,flags);return 1;
    }
    if(action==47 || action==48) {
        if(!desktop_span(output,16))return invalid();
        if(action==48){std::lock_guard lk(g_desktop_mu);const auto& area=g_desktop.work;write_rect(output,area[0],area[1],area[2],area[3]);return 1;}
        if(flags&1)return unsupported();std::array<int32_t,4> area;for(unsigned i=0;i<4;++i)area[i]=int32_t(rd32(output+4*i));
        if(area[0]>=area[2] || area[1]>=area[3])return invalid();
        {std::lock_guard lk(g_desktop_mu);g_desktop.work=area;g_desktop.work_set=true;}setting_changed(action,flags);return 1;
    }
    if(action==13 || action==24) { // Icon spacing has get/set behavior based on pvParam.
        if(output){if(!desktop_span(output,4))return invalid();std::lock_guard lk(g_desktop_mu);wr32(output,action==13?g_desktop.icon_horizontal:g_desktop.icon_vertical);return 1;}
        if(flags&1)return unsupported();if(parameter<32 || parameter>10000)return invalid();
        {std::lock_guard lk(g_desktop_mu);(action==13?g_desktop.icon_horizontal:g_desktop.icon_vertical)=int32_t(parameter);}setting_changed(action,flags);return 1;
    }
    if(action==25){if(!desktop_span(output,4))return invalid();std::lock_guard lk(g_desktop_mu);wr32(output,g_desktop.icon_wrap);return 1;}
    if(action==26){if(flags&1)return unsupported();{std::lock_guard lk(g_desktop_mu);g_desktop.icon_wrap=parameter!=0;}setting_changed(action,flags);return 1;}
    if(action==5){if(!desktop_span(output,4))return invalid();std::lock_guard lk(g_desktop_mu);wr32(output,g_desktop.metrics[0]);return 1;}
    if(action==6){if(flags&1)return unsupported();if(parameter>10000)return invalid();{std::lock_guard lk(g_desktop_mu);g_desktop.metrics[0]=int32_t(parameter);}setting_changed(action,flags);return 1;}
    if(action==3){if(!desktop_span(output,12))return invalid();wr32(output,0);wr32(output+4,0);wr32(output+8,0);return 1;} // No guest pointer acceleration.
    if(action==66){if((parameter && parameter!=12) || !desktop_span(output,12) || rd32(output)!=12)return invalid();wr32(output+4,0);wr32(output+8,0);return 1;} // No high-contrast scheme/host pointer.
    if(action==72){if((parameter && parameter!=8) || !desktop_span(output,8) || rd32(output)!=8)return invalid();wr32(output+4,0);return 1;} // No virtual nonclient animations.
    {std::lock_guard lk(g_desktop_mu);if(const auto value=g_desktop.values.find(action);value!=g_desktop.values.end()){if(!desktop_span(output,4))return invalid();wr32(output,value->second);return 1;}}
    return unsupported();
}
}

STDCALL(user32, SystemParametersInfoA, 4) { return system_parameters(a[0],a[1],a[2],a[3],false); }
STDCALL(user32, SetRect, 5) {
    if(!desktop_span(a[0],16)){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
    write_rect(a[0], int32_t(a[1]), int32_t(a[2]), int32_t(a[3]), int32_t(a[4]));
    return 1;
}
STDCALL(user32, SetRectEmpty, 1) {
    if(!desktop_span(a[0],16)){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
    write_rect(a[0],0,0,0,0);return 1;
}
STDCALL(user32, CopyRect, 2) {
    if(!desktop_span(a[0],16) || !desktop_span(a[1],16)){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
    std::memmove(rt::host_ptr(a[0]),rt::host_ptr(a[1]),16);return 1;
}
STDCALL(user32, MessageBoxA, 4) {
    rt::log("MessageBoxA: [%s] %s", a.str(2) ? a.str(2) : "", a.str(1) ? a.str(1) : "");
    return 1;  // IDOK
}
STDCALL(user32, MessageBoxW, 4) {
    rt::log("MessageBoxW: [%s] %s", from_utf16(a[2]).c_str(), from_utf16(a[1]).c_str());
    return 1;
}
STDCALL(user32, SetWindowsHookExA, 4) { set_last_error(ERROR_NOT_SUPPORTED); return 0; }
STDCALL(user32, UnhookWindowsHookEx, 1) { set_last_error(ERROR_INVALID_HANDLE); return 0; }
STDCALL(user32, CallNextHookEx, 4) { return 0; }
STDCALL(user32, SendInput, 3) { set_last_error(ERROR_NOT_SUPPORTED); return 0; }
STDCALL(user32, MapVirtualKeyA, 2) {
    return keyboard_layout::map_virtual_key(a[0],a[1]);
}
STDCALL(user32, ToUnicode, 6) {
    // Fixed en-US fallback, independent of host layout. No dead-key/AltGr/IME
    // composition or stateful Alt+numpad entry is claimed by this bridge.
    if(a[0]>255 || int32_t(a[4])<=0 || !desktop_span(a[3],uint64_t(a[4])*2) ||
       (a[2]&&!desktop_span(a[2],256))) {set_last_error(ERROR_INVALID_PARAMETER);return 0;}
    char16_t result=0;
    const auto* state=a[2]?static_cast<const uint8_t*>(rt::host_ptr(a[2])):nullptr;
    char16_t packet[2]{};int count=0;
    if(text_input::unicode_packet(a[0],a[1],state,packet,int32_t(a[4]),count)){
        for(int i=0;i<count;++i)wr16(a[3]+2*uint32_t(i),uint16_t(packet[i]));
        return uint32_t(count);
    }
    if(!keyboard_layout::unicode(a[0],a[1],state,a[5],result))return 0;
    wr16(a[3],uint16_t(result));return 1; // No terminator beyond the returned count.
}
STDCALL(user32, CharLowerA, 1) {
    if (a[0] < 0x10000) return uint32_t(std::tolower(int(a[0])));
    for (uint32_t p = a[0]; rd8(p); ++p) wr8(p, uint8_t(std::tolower(rd8(p))));
    return a[0];
}
STDCALL(user32, CharUpperA, 1) {
    if (a[0] < 0x10000) return uint32_t(std::toupper(int(a[0])));
    for (uint32_t p = a[0]; rd8(p); ++p) wr8(p, uint8_t(std::toupper(rd8(p))));
    return a[0];
}
STDCALL(user32, CharLowerW, 1) {
    if (a[0] < 0x10000) return uint32_t(std::towlower(wint_t(a[0])));
    for (uint32_t p = a[0]; rd16(p); p += 2) wr16(p, uint16_t(std::towlower(rd16(p))));
    return a[0];
}
STDCALL(user32, CharUpperW, 1) {
    if (a[0] < 0x10000) return uint32_t(std::towupper(wint_t(a[0])));
    for (uint32_t p = a[0]; rd16(p); p += 2) wr16(p, uint16_t(std::towupper(rd16(p))));
    return a[0];
}
CDECL(user32, wsprintfA) {
    const std::string s = guest_format(a.str(1), c->esp + 12);
    return copy_out(a[0], 1025, s);
}

// Unicode/window APIs use the same HWND records as the ANSI entry points.
STDCALL(user32, SendMessageW, 4) { return send(c, a[0], a[1], a[2], a[3]); }
STDCALL(user32, CallWindowProcA, 5) { return a[0] ? callback(c, a[0], {a[1],a[2],a[3],a[4]}) : 0; }
STDCALL(user32, CallWindowProcW, 5) { return a[0] ? callback(c, a[0], {a[1],a[2],a[3],a[4]}) : 0; }
namespace {
uint32_t register_message(uint32_t text, bool wide) {
    if (!text) { set_last_error(ERROR_INVALID_PARAMETER); return 0; }
    const std::string name = wide ? from_utf16(text) : std::string(rt::host_str(text));
    if (name.empty()) { set_last_error(ERROR_INVALID_PARAMETER); return 0; }
    std::lock_guard lk(g_mu);
    if (const auto it = g_registered_messages.find(name); it != g_registered_messages.end()) return it->second;
    if (g_next_message > 0xFFFF) { set_last_error(ERROR_NOT_ENOUGH_MEMORY); return 0; }
    return g_registered_messages[name] = g_next_message++;
}
uint32_t post_window_message(uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp) {
    if (hwnd == 0xFFFF) { set_last_error(ERROR_NOT_SUPPORTED); return 0; } // HWND_BROADCAST
    if (hwnd) {
        std::lock_guard lk(g_mu);
        const auto it = g_windows.find(hwnd);
        if (it == g_windows.end()) { set_last_error(kInvalidWindow); return 0; }
        g_queue.push_back({hwnd,msg,wp,lp,it->second.thread});
        g_queue_changed[it->second.thread] |= queue_bits(msg);
    } else {
        std::lock_guard lk(g_mu);
        const uint32_t thread = rt::current_thread_id();
        g_message_threads.insert(thread);
        g_queue.push_back({0,msg,wp,lp,thread});
        g_queue_changed[thread] |= queue_bits(msg);
    }
    g_messages.notify_all();
    return 1;
}
uint32_t post_thread_message(uint32_t thread, uint32_t msg, uint32_t wp, uint32_t lp) {
    std::lock_guard lk(g_mu);
    if (!g_message_threads.count(thread)) { set_last_error(1444); return 0; }
    g_queue.push_back({0,msg,wp,lp,thread});
        g_queue_changed[thread] |= queue_bits(msg);
    g_messages.notify_all(); return 1;
}
uint32_t active_window() { std::lock_guard lk(g_mu); return g_focus; }
uint32_t set_window_text(uint32_t hwnd, uint32_t text, bool wide) {
    struct Change { platform::Window host; std::string title; bool ok = true; } change;
    {
        std::lock_guard lk(g_mu);
        const auto it = g_windows.find(hwnd);
        if (it == g_windows.end()) { set_last_error(kInvalidWindow); return 0; }
        change.host = it->second.host;
        change.title = text ? (wide ? from_utf16(text) : std::string(rt::host_str(text))) : "";
        it->second.title = change.title;
    }
    if (change.host) SDL_RunOnMainThread([](void* data) {
        auto& change = *static_cast<Change*>(data);
        change.ok = SDL_SetWindowTitle(static_cast<SDL_Window*>(change.host), change.title.c_str());
    }, &change, true);
    return change.ok;
}

uint32_t find_window(uint32_t cls, uint32_t title, bool wide) {
    const std::string key = cls ? class_key(cls,wide) : "";
    const std::string text = title ? (wide ? from_utf16(title) : std::string(rt::host_str(title))) : "";
    std::lock_guard lk(g_mu);
    uint32_t atom = 0;
    if (cls) { const auto it = g_classes.find(key); if (it == g_classes.end()) return 0; atom = it->second.atom; }
    for (const auto& [hwnd, window] : g_windows)
        if (!(window.style & 0x40000000) && (!cls || atom == window.atom) && (!title || text == window.title)) return hwnd;
    return 0;
}
uint32_t get_class_long(uint32_t hwnd, int32_t index) {
    std::lock_guard lk(g_mu);
    const auto window = g_windows.find(hwnd);
    if (window == g_windows.end()) { set_last_error(kInvalidWindow); return 0; }
    const auto cls = g_classes.find("#" + std::to_string(window->second.atom));
    if (cls == g_classes.end()) return 0;
    switch (index) {
        case -8: return 0; // no class menu resource is loaded
        case -10: return cls->second.brush;
        case -12: return cls->second.cursor;
        case -14: return cls->second.icon;
        case -16: return cls->second.instance;
        case -18: return cls->second.window_extra;
        case -20: return 0;
        case -24: return cls->second.wndproc;
        case -26: return cls->second.style;
        case -32: return cls->second.atom;
        default: set_last_error(ERROR_INVALID_PARAMETER); return 0;
    }
}
uint32_t coordinates(uint32_t hwnd, uint32_t point, bool to_client) {
    if (!point) { set_last_error(ERROR_INVALID_PARAMETER); return 0; }
    std::lock_guard lk(g_mu);
    const auto it = g_windows.find(hwnd);
    if (it == g_windows.end()) { set_last_error(kInvalidWindow); return 0; }
    const int32_t sign = to_client ? -1 : 1;
    wr32(point, uint32_t(int32_t(rd32(point)) + sign * it->second.x));
    wr32(point+4, uint32_t(int32_t(rd32(point+4)) + sign * it->second.y));
    return 1;
}

struct InputSnapshot {
    std::array<bool, SDL_SCANCODE_COUNT> keys{};
    SDL_Keymod modifiers = SDL_KMOD_NONE;
    SDL_MouseButtonFlags buttons = 0;
    float mouse_x = 0, mouse_y = 0;
    SDL_Window* mouse_window = nullptr;
    int host_width = 0, host_height = 0;
    bool foreground = false;
};
InputSnapshot input_snapshot(bool force=false) {
    struct Cache {InputSnapshot value;uint64_t generation=0;Uint64 ticks=0;bool valid=false;};
    thread_local Cache cache;
    if (!(SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO)) {cache.valid=false;return {};}
    const auto generation=g_input_generation.load(std::memory_order_acquire);
    const Uint64 ticks=SDL_GetTicks();
    // A text editor queries all 256 keys after GetKeyboardState. Dispatching
    // each query to SDL's main thread turns that one update into hundreds of
    // blocking round trips. Physical events invalidate immediately; the 5 ms
    // fallback also bounds stale state for callers without a message pump.
    if(!force&&cache.valid&&cache.generation==generation&&ticks-cache.ticks<5)return cache.value;
    struct Capture {InputSnapshot value;uint64_t generation=0;Uint64 ticks=0;} captured;
    const bool captured_ok=SDL_RunOnMainThread([](void* data) {
        auto& capture=*static_cast<Capture*>(data);
        auto& snapshot=capture.value;
        int count = 0;
        const bool* keys = SDL_GetKeyboardState(&count);
        snapshot.foreground = SDL_GetKeyboardFocus()!=nullptr;
        if (keys && snapshot.foreground) std::copy_n(keys, std::min<int>(count, SDL_SCANCODE_COUNT), snapshot.keys.begin());
        snapshot.modifiers = SDL_GetModState();
        snapshot.buttons = SDL_GetMouseState(&snapshot.mouse_x, &snapshot.mouse_y);
        snapshot.mouse_window = SDL_GetMouseFocus();
        if (snapshot.mouse_window) SDL_GetWindowSize(snapshot.mouse_window, &snapshot.host_width, &snapshot.host_height);
        capture.generation=g_input_generation.load(std::memory_order_acquire);
        capture.ticks=SDL_GetTicks();
    }, &captured, true);
    if(!captured_ok){cache.valid=false;return {};}
    cache={captured.value,captured.generation,captured.ticks,true};
    return cache.value;
}
SDL_Scancode key_scan(uint32_t key) {
    if (key >= 'A' && key <= 'Z') return SDL_Scancode(SDL_SCANCODE_A + key - 'A');
    if (key >= '1' && key <= '9') return SDL_Scancode(SDL_SCANCODE_1 + key - '1');
    if (key >= 0x70 && key <= 0x7B) return SDL_Scancode(SDL_SCANCODE_F1 + key - 0x70);
    if (key >= 0x7C && key <= 0x87) return SDL_Scancode(SDL_SCANCODE_F13 + key - 0x7C);
    if (key >= 0x60 && key <= 0x69) return key == 0x60 ? SDL_SCANCODE_KP_0 : SDL_Scancode(SDL_SCANCODE_KP_1 + key - 0x61);
    switch (key) {
        case '0': return SDL_SCANCODE_0;
        case 8: return SDL_SCANCODE_BACKSPACE; case 9: return SDL_SCANCODE_TAB; case 13: return SDL_SCANCODE_RETURN;
        case 19: return SDL_SCANCODE_PAUSE; case 20: return SDL_SCANCODE_CAPSLOCK; case 27: return SDL_SCANCODE_ESCAPE;
        case 32: return SDL_SCANCODE_SPACE; case 33: return SDL_SCANCODE_PAGEUP; case 34: return SDL_SCANCODE_PAGEDOWN;
        case 35: return SDL_SCANCODE_END; case 36: return SDL_SCANCODE_HOME; case 37: return SDL_SCANCODE_LEFT;
        case 38: return SDL_SCANCODE_UP; case 39: return SDL_SCANCODE_RIGHT; case 40: return SDL_SCANCODE_DOWN;
        case 44: return SDL_SCANCODE_PRINTSCREEN; case 45: return SDL_SCANCODE_INSERT; case 46: return SDL_SCANCODE_DELETE;
        case 91: return SDL_SCANCODE_LGUI; case 92: return SDL_SCANCODE_RGUI; case 93: return SDL_SCANCODE_APPLICATION;
        case 106: return SDL_SCANCODE_KP_MULTIPLY; case 107: return SDL_SCANCODE_KP_PLUS; case 109: return SDL_SCANCODE_KP_MINUS;
        case 110: return SDL_SCANCODE_KP_PERIOD; case 111: return SDL_SCANCODE_KP_DIVIDE;
        case 144: return SDL_SCANCODE_NUMLOCKCLEAR; case 145: return SDL_SCANCODE_SCROLLLOCK;
        case 160: return SDL_SCANCODE_LSHIFT; case 161: return SDL_SCANCODE_RSHIFT;
        case 162: return SDL_SCANCODE_LCTRL; case 163: return SDL_SCANCODE_RCTRL;
        case 164: return SDL_SCANCODE_LALT; case 165: return SDL_SCANCODE_RALT;
        case 186: return SDL_SCANCODE_SEMICOLON; case 187: return SDL_SCANCODE_EQUALS; case 188: return SDL_SCANCODE_COMMA;
        case 189: return SDL_SCANCODE_MINUS; case 190: return SDL_SCANCODE_PERIOD; case 191: return SDL_SCANCODE_SLASH;
        case 192: return SDL_SCANCODE_GRAVE; case 219: return SDL_SCANCODE_LEFTBRACKET; case 220: return SDL_SCANCODE_BACKSLASH;
        case 221: return SDL_SCANCODE_RIGHTBRACKET; case 222: return SDL_SCANCODE_APOSTROPHE;
        default: return SDL_SCANCODE_UNKNOWN;
    }
}
uint32_t key_state(const InputSnapshot& input, uint32_t key) {
    if (key >= 256) return 0;
    bool down = false;
    if (key == 1) down = input.buttons & SDL_BUTTON_LMASK;
    else if (key == 2) down = input.buttons & SDL_BUTTON_RMASK;
    else if (key == 4) down = input.buttons & SDL_BUTTON_MMASK;
    else if (key == 5) down = input.buttons & SDL_BUTTON_X1MASK;
    else if (key == 6) down = input.buttons & SDL_BUTTON_X2MASK;
    else if (key == 16) down = input.keys[SDL_SCANCODE_LSHIFT] || input.keys[SDL_SCANCODE_RSHIFT];
    else if (key == 17) down = input.keys[SDL_SCANCODE_LCTRL] || input.keys[SDL_SCANCODE_RCTRL];
    else if (key == 18) down = input.keys[SDL_SCANCODE_LALT] || input.keys[SDL_SCANCODE_RALT];
    else { const auto scan = key_scan(key); down = scan != SDL_SCANCODE_UNKNOWN && input.keys[scan]; }
    uint32_t state = down ? 0x8000u : 0;
    if ((key == 20 && (input.modifiers & SDL_KMOD_CAPS)) || (key == 144 && (input.modifiers & SDL_KMOD_NUM)) ||
        (key == 145 && (input.modifiers & SDL_KMOD_SCROLL))) state |= 1;
    return state;
}
uint32_t enum_display_settings(uint32_t mode, uint32_t output, bool wide) {
    if (!output) { set_last_error(ERROR_INVALID_PARAMETER); return 0; }
    const auto& modes = platform::display_modes();
    if (modes.empty()) return 0;
    const platform::DisplayMode* selected = nullptr;
    if (mode == 0xFFFFFFFF || mode == 0xFFFFFFFE) {
        selected = &modes[0]; for (const auto& value : modes) if (value.scale == 1.0f) selected = &value;
    } else if (mode < modes.size()) selected = &modes[mode];
    if (!selected) return 0;
    const uint32_t size = wide ? 220 : 156, size_offset = wide ? 68 : 36;
    if (rd16(output + size_offset) < size) { set_last_error(ERROR_INVALID_PARAMETER); return 0; }
    std::memset(rt::host_ptr(output),0,size);
    if (wide) copy_out_w(output,32,"\\\\.\\DISPLAY1"); else copy_out(output,32,"\\\\.\\DISPLAY1");
    wr16(output + size_offset,size);
    const uint32_t offset = wide ? 32 : 0;
    wr32(output + 40 + offset,0x5C0000);
    wr32(output + 104 + offset + (wide ? 32 : 0),32);
    wr32(output + 108 + offset + (wide ? 32 : 0),selected->width);
    wr32(output + 112 + offset + (wide ? 32 : 0),selected->height);
    wr32(output + 120 + offset + (wide ? 32 : 0),selected->refresh);
    return 1;
}
uint32_t monitor_info(uint32_t monitor, uint32_t output, bool wide) {
    if (monitor != 0x10001 || !desktop_span(output,4)) { set_last_error(ERROR_INVALID_PARAMETER); return 0; }
    const uint32_t size = rd32(output);
    if ((size != 40 && size != (wide ? 104u : 72u)) || !desktop_span(output,size)) { set_last_error(ERROR_INVALID_PARAMETER); return 0; }
    int32_t width,height; screen_size(&width,&height);
    write_rect(output+4,0,0,width,height);
    {std::lock_guard lk(g_desktop_mu);if(g_desktop.work_set){const auto& area=g_desktop.work;write_rect(output+20,area[0],area[1],area[2],area[3]);}else write_rect(output+20,0,0,width,height);}
    wr32(output+36,1);
    if (size > 40) { if (wide) copy_out_w(output+40,32,"\\\\.\\DISPLAY1"); else copy_out(output+40,32,"\\\\.\\DISPLAY1"); }
    return 1;
}
}
namespace {
// Registered clipboard names belong to this guest process, independently of
// host clipboard contents. Keep first spelling for GetClipboardFormatName.
std::mutex g_clipboard_formats_mu;
std::map<std::u32string,uint32_t> g_clipboard_format_ids;
std::map<uint32_t,std::u16string> g_clipboard_format_names;
uint32_t g_next_clipboard_format=0xC000;
struct ClipboardCaseRange {uint32_t first,last;int32_t delta;uint32_t step;};
// Unicode 15.1.0 one-to-one uppercase mappings, compressed into arithmetic
// ranges. Multi-character expansions are intentionally excluded, matching
// ordinal, case-insensitive identifiers rather than linguistic comparisons.
// This fixed table avoids host-locale differences across Apple and Switch.
constexpr ClipboardCaseRange kClipboardCaseRanges[]={
    {0x61,0x7A,-32,1},{0xB5,0xB5,743,1},{0xE0,0xF6,-32,1},
    {0xF8,0xFE,-32,1},{0xFF,0xFF,121,1},{0x101,0x12F,-1,2},
    {0x131,0x131,-232,1},{0x133,0x137,-1,2},{0x13A,0x148,-1,2},
    {0x14B,0x177,-1,2},{0x17A,0x17E,-1,2},{0x17F,0x17F,-300,1},
    {0x180,0x180,195,1},{0x183,0x185,-1,2},{0x188,0x188,-1,1},
    {0x18C,0x18C,-1,1},{0x192,0x192,-1,1},{0x195,0x195,97,1},
    {0x199,0x199,-1,1},{0x19A,0x19A,163,1},{0x19E,0x19E,130,1},
    {0x1A1,0x1A5,-1,2},{0x1A8,0x1A8,-1,1},{0x1AD,0x1AD,-1,1},
    {0x1B0,0x1B0,-1,1},{0x1B4,0x1B6,-1,2},{0x1B9,0x1B9,-1,1},
    {0x1BD,0x1BD,-1,1},{0x1BF,0x1BF,56,1},{0x1C5,0x1C5,-1,1},
    {0x1C6,0x1C6,-2,1},{0x1C8,0x1C8,-1,1},{0x1C9,0x1C9,-2,1},
    {0x1CB,0x1CB,-1,1},{0x1CC,0x1CC,-2,1},{0x1CE,0x1DC,-1,2},
    {0x1DD,0x1DD,-79,1},{0x1DF,0x1EF,-1,2},{0x1F2,0x1F2,-1,1},
    {0x1F3,0x1F3,-2,1},{0x1F5,0x1F5,-1,1},{0x1F9,0x21F,-1,2},
    {0x223,0x233,-1,2},{0x23C,0x23C,-1,1},{0x23F,0x240,10815,1},
    {0x242,0x242,-1,1},{0x247,0x24F,-1,2},{0x250,0x250,10783,1},
    {0x251,0x251,10780,1},{0x252,0x252,10782,1},{0x253,0x253,-210,1},
    {0x254,0x254,-206,1},{0x256,0x257,-205,1},{0x259,0x259,-202,1},
    {0x25B,0x25B,-203,1},{0x25C,0x25C,42319,1},{0x260,0x260,-205,1},
    {0x261,0x261,42315,1},{0x263,0x263,-207,1},{0x265,0x265,42280,1},
    {0x266,0x266,42308,1},{0x268,0x268,-209,1},{0x269,0x269,-211,1},
    {0x26A,0x26A,42308,1},{0x26B,0x26B,10743,1},{0x26C,0x26C,42305,1},
    {0x26F,0x26F,-211,1},{0x271,0x271,10749,1},{0x272,0x272,-213,1},
    {0x275,0x275,-214,1},{0x27D,0x27D,10727,1},{0x280,0x280,-218,1},
    {0x282,0x282,42307,1},{0x283,0x283,-218,1},{0x287,0x287,42282,1},
    {0x288,0x288,-218,1},{0x289,0x289,-69,1},{0x28A,0x28B,-217,1},
    {0x28C,0x28C,-71,1},{0x292,0x292,-219,1},{0x29D,0x29D,42261,1},
    {0x29E,0x29E,42258,1},{0x345,0x345,84,1},{0x371,0x373,-1,2},
    {0x377,0x377,-1,1},{0x37B,0x37D,130,1},{0x3AC,0x3AC,-38,1},
    {0x3AD,0x3AF,-37,1},{0x3B1,0x3C1,-32,1},{0x3C2,0x3C2,-31,1},
    {0x3C3,0x3CB,-32,1},{0x3CC,0x3CC,-64,1},{0x3CD,0x3CE,-63,1},
    {0x3D0,0x3D0,-62,1},{0x3D1,0x3D1,-57,1},{0x3D5,0x3D5,-47,1},
    {0x3D6,0x3D6,-54,1},{0x3D7,0x3D7,-8,1},{0x3D9,0x3EF,-1,2},
    {0x3F0,0x3F0,-86,1},{0x3F1,0x3F1,-80,1},{0x3F2,0x3F2,7,1},
    {0x3F3,0x3F3,-116,1},{0x3F5,0x3F5,-96,1},{0x3F8,0x3F8,-1,1},
    {0x3FB,0x3FB,-1,1},{0x430,0x44F,-32,1},{0x450,0x45F,-80,1},
    {0x461,0x481,-1,2},{0x48B,0x4BF,-1,2},{0x4C2,0x4CE,-1,2},
    {0x4CF,0x4CF,-15,1},{0x4D1,0x52F,-1,2},{0x561,0x586,-48,1},
    {0x10D0,0x10FA,3008,1},{0x10FD,0x10FF,3008,1},{0x13F8,0x13FD,-8,1},
    {0x1C80,0x1C80,-6254,1},{0x1C81,0x1C81,-6253,1},{0x1C82,0x1C82,-6244,1},
    {0x1C83,0x1C84,-6242,1},{0x1C85,0x1C85,-6243,1},{0x1C86,0x1C86,-6236,1},
    {0x1C87,0x1C87,-6181,1},{0x1C88,0x1C88,35266,1},{0x1D79,0x1D79,35332,1},
    {0x1D7D,0x1D7D,3814,1},{0x1D8E,0x1D8E,35384,1},{0x1E01,0x1E95,-1,2},
    {0x1E9B,0x1E9B,-59,1},{0x1EA1,0x1EFF,-1,2},{0x1F00,0x1F07,8,1},
    {0x1F10,0x1F15,8,1},{0x1F20,0x1F27,8,1},{0x1F30,0x1F37,8,1},
    {0x1F40,0x1F45,8,1},{0x1F51,0x1F57,8,2},{0x1F60,0x1F67,8,1},
    {0x1F70,0x1F71,74,1},{0x1F72,0x1F75,86,1},{0x1F76,0x1F77,100,1},
    {0x1F78,0x1F79,128,1},{0x1F7A,0x1F7B,112,1},{0x1F7C,0x1F7D,126,1},
    {0x1FB0,0x1FB1,8,1},{0x1FBE,0x1FBE,-7205,1},{0x1FD0,0x1FD1,8,1},
    {0x1FE0,0x1FE1,8,1},{0x1FE5,0x1FE5,7,1},{0x214E,0x214E,-28,1},
    {0x2170,0x217F,-16,1},{0x2184,0x2184,-1,1},{0x24D0,0x24E9,-26,1},
    {0x2C30,0x2C5F,-48,1},{0x2C61,0x2C61,-1,1},{0x2C65,0x2C65,-10795,1},
    {0x2C66,0x2C66,-10792,1},{0x2C68,0x2C6C,-1,2},{0x2C73,0x2C73,-1,1},
    {0x2C76,0x2C76,-1,1},{0x2C81,0x2CE3,-1,2},{0x2CEC,0x2CEE,-1,2},
    {0x2CF3,0x2CF3,-1,1},{0x2D00,0x2D25,-7264,1},{0x2D27,0x2D27,-7264,1},
    {0x2D2D,0x2D2D,-7264,1},{0xA641,0xA66D,-1,2},{0xA681,0xA69B,-1,2},
    {0xA723,0xA72F,-1,2},{0xA733,0xA76F,-1,2},{0xA77A,0xA77C,-1,2},
    {0xA77F,0xA787,-1,2},{0xA78C,0xA78C,-1,1},{0xA791,0xA793,-1,2},
    {0xA794,0xA794,48,1},{0xA797,0xA7A9,-1,2},{0xA7B5,0xA7C3,-1,2},
    {0xA7C8,0xA7CA,-1,2},{0xA7D1,0xA7D1,-1,1},{0xA7D7,0xA7D9,-1,2},
    {0xA7F6,0xA7F6,-1,1},{0xAB53,0xAB53,-928,1},{0xAB70,0xABBF,-38864,1},
    {0xFF41,0xFF5A,-32,1},{0x10428,0x1044F,-40,1},{0x104D8,0x104FB,-40,1},
    {0x10597,0x105A1,-39,1},{0x105A3,0x105B1,-39,1},{0x105B3,0x105B9,-39,1},
    {0x105BB,0x105BC,-39,1},{0x10CC0,0x10CF2,-64,1},{0x118C0,0x118DF,-32,1},
    {0x16E60,0x16E7F,-32,1},{0x1E922,0x1E943,-34,1},
};
uint32_t clipboard_upper(uint32_t ch) {
    for(const auto& range:kClipboardCaseRanges) {
        if(ch<range.first)break;
        if(ch<=range.last && (ch-range.first)%range.step==0)return uint32_t(int64_t(ch)+range.delta);
    }
    return ch;
}
std::u32string clipboard_key(const std::u16string& text) {
    std::u32string key;
    for(size_t i=0;i<text.size();++i) {
        uint32_t ch=text[i];
        if(ch>=0xD800 && ch<=0xDBFF && i+1<text.size() && text[i+1]>=0xDC00 && text[i+1]<=0xDFFF) {
            ch=0x10000+((ch-0xD800)<<10)+(text[++i]-0xDC00);
        }
        key+=char32_t(clipboard_upper(ch));
    }
    return key;
}
bool read_clipboard_name(uint32_t pointer,bool wide,std::u16string& name) {
    if(!pointer)return false;
    // Clipboard format identifiers use atom-style names, at most 255 UTF-16
    // code units. Validate every access, including the terminating NUL.
    for(uint32_t i=0;i<=255;++i) {
        const uint64_t at=uint64_t(pointer)+i*(wide?2:1);
        if(at>0xFFFFFFFF || !desktop_span(uint32_t(at),wide?2:1))return false;
        const char16_t ch=wide?char16_t(rd16(uint32_t(at))):desktop_decode(rd8(uint32_t(at)));
        if(!ch)return !name.empty();if(i==255)return false;name+=ch;
    }
    return false;
}
uint32_t register_clipboard_format(uint32_t pointer,bool wide) {
    std::u16string name;
    if(!read_clipboard_name(pointer,wide,name)){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
    const auto key=clipboard_key(name);std::lock_guard lock(g_clipboard_formats_mu);
    if(const auto found=g_clipboard_format_ids.find(key);found!=g_clipboard_format_ids.end())return found->second;
    if(g_next_clipboard_format>0xFFFF){set_last_error(ERROR_NOT_ENOUGH_MEMORY);return 0;}
    const uint32_t id=g_next_clipboard_format++;
    g_clipboard_format_ids.emplace(key,id);g_clipboard_format_names.emplace(id,std::move(name));return id;
}
uint32_t clipboard_format_name(uint32_t format,uint32_t output,uint32_t capacity,bool wide) {
    if(int32_t(capacity)<=0 || !output){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
    std::u16string name;
    {std::lock_guard lock(g_clipboard_formats_mu);const auto found=g_clipboard_format_names.find(format);
        if(found==g_clipboard_format_names.end()){set_last_error(ERROR_INVALID_PARAMETER);return 0;}name=found->second;}
    std::string ansi;
    if(!wide)for(size_t i=0;i<name.size();++i) {
        if(name[i]>=0xD800 && name[i]<=0xDBFF && i+1<name.size() && name[i+1]>=0xDC00 && name[i+1]<=0xDFFF){ansi+='?';++i;}
        else ansi+=char(desktop_encode(name[i]));
    }
    const uint32_t length=uint32_t(wide?name.size():ansi.size()),count=std::min(length,capacity-1);
    if(!desktop_span(output,uint64_t(count+1)*(wide?2:1))){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
    for(uint32_t i=0;i<count;++i)if(wide)wr16(output+2*i,name[i]);else wr8(output+i,uint8_t(ansi[i]));
    if(wide)wr16(output+2*count,0);else wr8(output+count,0);return count;
}
}
STDCALL(user32, RegisterClipboardFormatA, 1) {return register_clipboard_format(a[0],false);}
STDCALL(user32, RegisterClipboardFormatW, 1) {return register_clipboard_format(a[0],true);}
STDCALL(user32, GetClipboardFormatNameA, 3) {return clipboard_format_name(a[0],a[1],a[2],false);}
STDCALL(user32, GetClipboardFormatNameW, 3) {return clipboard_format_name(a[0],a[1],a[2],true);}

STDCALL(user32, RegisterWindowMessageA, 1) { return register_message(a[0],false); }
STDCALL(user32, RegisterWindowMessageW, 1) { return register_message(a[0],true); }
STDCALL(user32, PostMessageA, 4) { return post_window_message(a[0],a[1],a[2],a[3]); }
STDCALL(user32, PostMessageW, 4) { return post_window_message(a[0],a[1],a[2],a[3]); }
STDCALL(user32, PostThreadMessageA, 4) { return post_thread_message(a[0],a[1],a[2],a[3]); }
STDCALL(user32, PostThreadMessageW, 4) { return post_thread_message(a[0],a[1],a[2],a[3]); }
STDCALL(user32, GetFocus, 0) { return active_window(); }
STDCALL(user32, GetActiveWindow, 0) { return active_window(); }
STDCALL(user32, GetForegroundWindow, 0) { return active_window(); }
STDCALL(user32, IsWindow, 1) { std::lock_guard lk(g_mu); return g_windows.count(a[0]) != 0; }
STDCALL(user32, GetWindowThreadProcessId, 2) {
    if(a[1] && !desktop_span(a[1],4)){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
    std::lock_guard lk(g_mu);const auto it=g_windows.find(a[0]);
    if(it==g_windows.end()){set_last_error(kInvalidWindow);return 0;}
    if(a[1])wr32(a[1],0x10); // Every supported HWND belongs to the guest process.
    return it->second.thread;
}
STDCALL(user32, IsZoomed, 1) { std::lock_guard lk(g_mu); const auto it=g_windows.find(a[0]); return it!=g_windows.end() && it->second.show==3; }
STDCALL(user32, IsIconic, 1) { std::lock_guard lk(g_mu); const auto it=g_windows.find(a[0]); return it!=g_windows.end() && (it->second.show==2 || it->second.show==6 || it->second.show==7); }
STDCALL(user32, FindWindowA, 2) { return find_window(a[0],a[1],false); }
STDCALL(user32, FindWindowW, 2) { return find_window(a[0],a[1],true); }
STDCALL(user32, GetClassLongA, 2) { return get_class_long(a[0],int32_t(a[1])); }
STDCALL(user32, GetClassLongW, 2) { return get_class_long(a[0],int32_t(a[1])); }
STDCALL(user32, SetWindowTextA, 2) { return set_window_text(a[0],a[1],false); }
STDCALL(user32, SetWindowTextW, 2) { return set_window_text(a[0],a[1],true); }
STDCALL(user32, GetWindowTextLengthA, 1) { std::lock_guard lk(g_mu); const auto it=g_windows.find(a[0]); return it==g_windows.end()?0:uint32_t(it->second.title.size()); }
STDCALL(user32, GetWindowTextLengthW, 1) { std::lock_guard lk(g_mu); const auto it=g_windows.find(a[0]); return it==g_windows.end()?0:uint32_t(to_utf16(it->second.title).size()); }
STDCALL(user32, ScreenToClient, 2) { return coordinates(a[0],a[1],true); }
STDCALL(user32, ClientToScreen, 2) { return coordinates(a[0],a[1],false); }
STDCALL(user32, GetAsyncKeyState, 1) {
    if (a[0]>=256) return 0;
    uint32_t state=0;
    if(!text_input::virtual_key_state(a[0],state))state=key_state(input_snapshot(),a[0]);
    const bool down = (state & 0x8000) != 0;
    std::lock_guard lk(g_mu); const bool pressed = down && !g_async_keys[a[0]]; g_async_keys[a[0]]=down;
    return (down?0x8000:0) | (pressed?1:0);
}
STDCALL(user32, GetKeyState, 1) {
    uint32_t state=0;
    return text_input::virtual_key_state(a[0],state)?state:key_state(input_snapshot(),a[0]);
}
STDCALL(user32, GetKeyboardState, 1) {
    if (!desktop_span(a[0],256)) { set_last_error(ERROR_INVALID_PARAMETER); return 0; }
    const auto input = input_snapshot(true);
    for (uint32_t i=0;i<256;++i) { const uint32_t state=key_state(input,i); wr8(a[0]+i,uint8_t((state>>8)|(state&1))); }
    text_input::poll_keyboard(static_cast<uint8_t*>(rt::host_ptr(a[0])),input.foreground);
    return 1;
}
STDCALL(user32, GetCursorPos, 1) {
    if (!a[0]) { set_last_error(ERROR_INVALID_PARAMETER); return 0; }
    const auto input=input_snapshot();
    std::lock_guard lk(g_mu);
    for (const auto& [hwnd,window]:g_windows) if (window.host==input.mouse_window && input.mouse_window) {
        const float sx=input.host_width>0?float(window.w)/input.host_width:1, sy=input.host_height>0?float(window.h)/input.host_height:1;
        wr32(a[0],uint32_t(window.x+int32_t(input.mouse_x*sx))); wr32(a[0]+4,uint32_t(window.y+int32_t(input.mouse_y*sy))); return 1;
    }
    set_last_error(ERROR_NOT_SUPPORTED); return 0;
}
STDCALL(user32, SetCursor, 1) {
    struct Change { uint32_t handle; bool ok=false; } change{a[0]};
    if (a[0] && !load_cursor(0,a[0])) return 0;
    SDL_RunOnMainThread([](void* data) {
        auto& change=*static_cast<Change*>(data);
        static std::map<uint32_t,SDL_Cursor*> cursors;
        if (!change.handle) { change.ok=SDL_HideCursor(); return; }
        auto& cursor=cursors[change.handle];
        if (!cursor) {
            SDL_SystemCursor shape=SDL_SYSTEM_CURSOR_DEFAULT;
            switch (change.handle) {
                case 32513: shape=SDL_SYSTEM_CURSOR_TEXT; break; case 32514: shape=SDL_SYSTEM_CURSOR_WAIT; break;
                case 32515: shape=SDL_SYSTEM_CURSOR_CROSSHAIR; break; case 32642: shape=SDL_SYSTEM_CURSOR_NWSE_RESIZE; break;
                case 32643: shape=SDL_SYSTEM_CURSOR_NESW_RESIZE; break; case 32644: shape=SDL_SYSTEM_CURSOR_EW_RESIZE; break;
                case 32645: shape=SDL_SYSTEM_CURSOR_NS_RESIZE; break; case 32646: shape=SDL_SYSTEM_CURSOR_MOVE; break;
                case 32648: shape=SDL_SYSTEM_CURSOR_NOT_ALLOWED; break; case 32649: shape=SDL_SYSTEM_CURSOR_POINTER; break;
                case 32650: shape=SDL_SYSTEM_CURSOR_PROGRESS; break;
            }
            cursor=SDL_CreateSystemCursor(shape);
        }
        change.ok=cursor && SDL_SetCursor(cursor);
        if (change.ok) SDL_ShowCursor();
    },&change,true);
    if (!change.ok) { set_last_error(ERROR_NOT_SUPPORTED); return 0; }
    std::lock_guard lk(g_mu); const uint32_t previous=g_cursor; g_cursor=a[0]; return previous;
}
STDCALL(user32, GetMonitorInfoA, 2) { return monitor_info(a[0],a[1],false); }
STDCALL(user32, GetMonitorInfoW, 2) { return monitor_info(a[0],a[1],true); }
STDCALL(user32, EnumDisplaySettingsW, 3) { return enum_display_settings(a[1],a[2],true); }
namespace {
constexpr uint32_t kPrimaryMonitor=0x10001;
// The recomp exposes one virtual desktop display, shared with GetMonitorInfo
// and SystemParametersInfo. Bounds use half-open screen pixel coordinates.
uint32_t monitor_for_bounds(int64_t left,int64_t top,int64_t right,int64_t bottom,uint32_t flags) {
    if(flags>2){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
    int32_t width,height;screen_size(&width,&height);
    const bool intersects=left<right && top<bottom && left<width && top<height && right>0 && bottom>0;
    return intersects || flags ? kPrimaryMonitor : 0;
}
}
STDCALL(user32, MonitorFromWindow, 2) {
    if(a[1]>2){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
    int32_t x=0,y=0,width=0,height=0;
    {std::lock_guard lk(g_mu);const auto found=g_windows.find(a[0]);
        if(found==g_windows.end()){set_last_error(kInvalidWindow);return 0;}
        const auto& window=found->second;x=window.x;y=window.y;width=window.w;height=window.h;}
    return monitor_for_bounds(x,y,int64_t(x)+width,int64_t(y)+height,a[1]);
}
STDCALL(user32, MonitorFromRect, 2) {
    if(!desktop_span(a[0],16)){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
    return monitor_for_bounds(int32_t(rd32(a[0])),int32_t(rd32(a[0]+4)),int32_t(rd32(a[0]+8)),int32_t(rd32(a[0]+12)),a[1]);
}
// POINT is passed by value: two 32-bit stack words, followed by dwFlags.
STDCALL(user32, MonitorFromPoint, 3) {
    const int64_t x=int32_t(a[0]),y=int32_t(a[1]);return monitor_for_bounds(x,y,x+1,y+1,a[2]);
}
STDCALL(user32, EnumDisplayMonitors, 4) {
    if(!a[2] || !rt::lookup(a[2]) || (a[1] && !desktop_span(a[1],16))){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
    // Current logical GDI DCs do not expose their clip/origin to user32. Reject
    // that painting path rather than reporting an incorrect visible region.
    if(a[0]){set_last_error(ERROR_NOT_SUPPORTED);return 0;}
    int32_t width,height;screen_size(&width,&height);
    if(a[1]) {
        const int32_t left=rd32(a[1]),top=rd32(a[1]+4),right=rd32(a[1]+8),bottom=rd32(a[1]+12);
        if(left>=right || top>=bottom || left>=width || top>=height || right<=0 || bottom<=0)return 1;
    }
    const uint32_t rectangle=rt::heap_alloc(16,false);
    if(!rectangle){set_last_error(ERROR_NOT_ENOUGH_MEMORY);return 0;}
    struct TemporaryRect {uint32_t pointer;~TemporaryRect(){rt::heap_free(pointer);}} temporary{rectangle};
    // Microsoft specifies the full monitor rectangle for a NULL HDC; lprcClip
    // selects monitors only. A non-NULL HDC would instead receive intersection.
    write_rect(rectangle,0,0,width,height);
    return callback(c,a[2],{kPrimaryMonitor,0,rectangle,a[3]})!=0;
}
STDCALL(user32, DisableProcessWindowsGhosting, 0) { return 0; } // No separate host ghost-window subsystem.
STDCALL(user32, SetWindowsHookExW, 4) { set_last_error(ERROR_NOT_SUPPORTED); return 0; }
STDCALL(user32, RegisterDeviceNotificationW, 3) { set_last_error(ERROR_NOT_SUPPORTED); return 0; }
STDCALL(user32, UnregisterDeviceNotification, 1) { set_last_error(ERROR_INVALID_HANDLE); return 0; }
STDCALL(user32, GetIconInfo, 2) { set_last_error(ERROR_NOT_SUPPORTED); return 0; }
STDCALL(user32, TranslateAcceleratorW, 3) { return 0; } // No registered accelerator tables to translate.
STDCALL(user32, DestroyMenu, 1) { set_last_error(kInvalidMenu); return 0; }
STDCALL(user32, GetMenu, 1) { std::lock_guard lk(g_mu); const auto it=g_windows.find(a[0]); if(it==g_windows.end()){set_last_error(kInvalidWindow);return 0;} return it->second.menu; }
STDCALL(user32, SetMenu, 2) {
    std::lock_guard lk(g_mu); const auto it=g_windows.find(a[0]);
    if(it==g_windows.end()){set_last_error(kInvalidWindow);return 0;}
    if(a[1]){set_last_error(ERROR_NOT_SUPPORTED);return 0;} it->second.menu=0;return 1;
}
STDCALL(user32, GetAncestor, 2) {
    std::lock_guard lk(g_mu); auto it=g_windows.find(a[0]);
    if(it==g_windows.end()){set_last_error(kInvalidWindow);return 0;}
    if(a[1]==1)return (it->second.style&0x40000000)?it->second.parent:0;
    if(a[1]!=2 && a[1]!=3){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
    std::set<uint32_t> visited;
    while(it->second.parent && ((it->second.style&0x40000000)||a[1]==3) && !visited.count(it->first)) {
        visited.insert(it->first); const auto parent=g_windows.find(it->second.parent); if(parent==g_windows.end())break;it=parent;
    }
    return it->first;
}
STDCALL(user32, GetWindowPlacement, 2) {
    if(!a[1] || rd32(a[1])!=44){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
    std::lock_guard lk(g_mu);const auto it=g_windows.find(a[0]);
    if(it==g_windows.end()){set_last_error(kInvalidWindow);return 0;}
    const auto& w=it->second; wr32(a[1]+4,0);wr32(a[1]+8,w.show);wr32(a[1]+12,0xFFFFFFFF);wr32(a[1]+16,0xFFFFFFFF);wr32(a[1]+20,0xFFFFFFFF);wr32(a[1]+24,0xFFFFFFFF);
    write_rect(a[1]+28,w.x,w.y,w.x+w.w,w.y+w.h);return 1;
}
STDCALL(user32, SetWindowPlacement, 2) {
    if(!a[1] || rd32(a[1])!=44){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
    const int32_t x=rd32(a[1]+28),y=rd32(a[1]+32),width=int32_t(rd32(a[1]+36))-x,height=int32_t(rd32(a[1]+40))-y;
    if(width<=0 || height<=0){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
    platform::Window host;bool visible;
    {std::lock_guard lk(g_mu);const auto it=g_windows.find(a[0]);if(it==g_windows.end()){set_last_error(kInvalidWindow);return 0;}
     auto& w=it->second;w.x=x;w.y=y;w.w=width;w.h=height;w.show=rd32(a[1]+8);w.visible=w.show!=0;host=w.host;visible=w.visible;}
    if(host){platform::set_window_size(host,width,height);platform::show_window(host,visible);}return 1;
}
STDCALL(user32, EnumDisplayDevicesW, 4) {
    if(a[1]!=0)return 0;
    if(!a[2] || rd32(a[2])<840){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
    if(a[0] && from_utf16(a[0])!="\\\\.\\DISPLAY1")return 0;
    const uint32_t d=a[2];std::memset(rt::host_ptr(d+4),0,836);
    const bool monitor=a[0]!=0;
    copy_out_w(d+4,32,monitor?"\\\\.\\DISPLAY1\\Monitor0":"\\\\.\\DISPLAY1");
    copy_out_w(d+68,128,monitor?"Host display":"Host graphics adapter");wr32(d+324,monitor?3:5);
    return 1;
}
STDCALL(user32, SystemParametersInfoW, 4) { return system_parameters(a[0],a[1],a[2],a[3],true); }
STDCALL(user32, GetQueueStatus, 1) {
    const uint32_t thread=rt::current_thread_id(); uint32_t state=0;
    std::lock_guard lk(g_mu);
    for(const auto& msg:g_queue) if(msg.thread==thread) state |= queue_bits(msg.msg);
    const uint32_t changed=g_queue_changed[thread]&a[0]; g_queue_changed[thread]&=~a[0];
    return changed|((state&a[0])<<16);
}
STDCALL(user32, MsgWaitForMultipleObjects, 5) {
    const uint32_t count=a[0],thread=rt::current_thread_id(),timeout=a[3];
    if(count>63 || (count && !a[1])){set_last_error(ERROR_INVALID_PARAMETER);return 0xFFFFFFFF;}
    const auto begin=std::chrono::steady_clock::now();
    const uint32_t waiter=count?resolve_export("kernel32.dll","WaitForMultipleObjects",0):0;
    if(count && !waiter){set_last_error(ERROR_NOT_SUPPORTED);return 0xFFFFFFFF;}
    for(;;){
        bool queued=false;
        {std::lock_guard lk(g_mu);for(const auto& msg:g_queue)if(msg.thread==thread && (queue_bits(msg.msg)&a[4])){queued=true;break;}}
        if(count && (!a[2] || queued)) {
            const uint32_t result=callback(c,waiter,{count,a[1],a[2],0});
            if(result<count || result==0xFFFFFFFF || (result>=0x80 && result<0x80+count))return result;
        }
        if(queued && (!a[2] || !count))return count;
        const auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-begin).count();
        if(timeout!=0xFFFFFFFF && uint64_t(elapsed)>=timeout)return 258;
        std::unique_lock lk(g_mu);g_messages.wait_for(lk,std::chrono::milliseconds(1));
    }
}
STDCALL(user32, GetKeyNameTextW, 3) {
    if(!a[1] || !a[2])return 0;
    const uint32_t scan=(a[0]>>16)&0xFF;
    const std::map<uint32_t,const char*> names={{1,"Esc"},{14,"Backspace"},{15,"Tab"},{28,"Enter"},{29,"Ctrl"},{42,"Shift"},{54,"Right Shift"},{56,"Alt"},{57,"Space"},{58,"Caps Lock"},{72,"Up"},{75,"Left"},{77,"Right"},{80,"Down"},{83,"Delete"}};
    if(const auto it=names.find(scan);it!=names.end())return copy_out_w(a[1],a[2],it->second);
    static const uint8_t letter_scans[26]={30,48,46,32,18,33,34,35,23,36,37,38,50,49,24,25,16,19,31,20,22,47,17,45,21,44};
    for(uint32_t i=0;i<26;++i)if(scan==letter_scans[i])return copy_out_w(a[1],a[2],std::string(1,char('A'+i)));
    if(scan>=2 && scan<=11)return copy_out_w(a[1],a[2],std::string(1,char(scan==11?'0':'1'+scan-2)));
    if(scan>=59 && scan<=68)return copy_out_w(a[1],a[2],"F"+std::to_string(scan-58));
    return 0;
}

// ---- gdi32: only used for the splash bitmap and capability queries ----
// Logical DCs/objects and system metrics live in gdi32/objects.cpp.
// A drawing backend is not implemented for the virtual Win32 desktop.
STDCALL(gdi32, BitBlt, 9) { set_last_error(ERROR_NOT_SUPPORTED); return 0; }
STDCALL(gdi32, GetDIBits, 7) { return 0; }
STDCALL(gdi32, ExtEscape, 6) { return 0; }

// Resolved dynamically by the game's window scan.
STDCALL(user32, EnumWindows, 2) {  // (callback, lParam)
    std::vector<uint32_t> hwnds;
    {
        std::lock_guard lk(g_mu);
        for (auto& [h, w] : g_windows) hwnds.push_back(h);
    }
    for (uint32_t h : hwnds)
        if (!callback(c, a[0], {h, a[1]})) break;
    return 1;
}
STDCALL(user32, GetClassNameA, 3) {  // (hwnd, buf, max)
    std::lock_guard lk(g_mu);
    auto it = g_windows.find(a[0]);
    if (it == g_windows.end()) return 0;
    return copy_out(a[1], a[2], it->second.class_name);
}
// EnumDisplayDevicesA(device, index, DISPLAY_DEVICEA*, flags): one adapter with one monitor.
STDCALL(user32, EnumDisplayDevicesA, 4) {
    if (a[1] != 0 || !a[2]) return 0;
    const uint32_t d = a[2];
    std::memset(rt::host_ptr(d + 4), 0, 420);
    const bool monitor = a[0] != 0;  // asking for the monitors of an adapter
    copy_out(d + 4, 32, monitor ? "\\\\.\\DISPLAY1\\Monitor0" : "\\\\.\\DISPLAY1");
    copy_out(d + 36, 128, monitor ? "Generic PnP Monitor" : "Apple GPU");
    wr32(d + 164, monitor ? 0x3 : 0x5);  // ACTIVE|ATTACHED or ATTACHED_TO_DESKTOP|PRIMARY_DEVICE
    copy_out(d + 168, 128, monitor ? "MONITOR\\DEFAULT_MONITOR" : "PCI\\VEN_106B&DEV_0001");
    return 1;
}
