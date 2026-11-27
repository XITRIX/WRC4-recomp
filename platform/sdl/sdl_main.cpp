#include "virtual_controller.h"
#include "display_modes.h"
// Host entry point (SDL3). The main thread owns SDL: it pumps events and runs
// window operations; the guest runs on its own thread with a large host stack,
// since guest call depth nests host frames.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_metal.h>
#if __has_include(<dxvk_async.h>)
#include <dxvk_async.h>
#endif
#if defined(__SWITCH__)
#include <switch.h>
#include "../switch/application_exit.h"
#include "../switch/graphics_menu.h"
#include "../../shims/launcher/graphics_settings.h"
#endif
#include <pthread.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <thread>

#include "../platform.h"
#include "recomp/host.h"
#include "recomp/startup_trace.h"
#include "recomp/log_rotation.h"
#include "../../shims/vfs.h"
#include "../../shims/shim.h"
#include "../../shims/input/host_input.h"

namespace shim {
void post_message(uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp);
}

#if defined(SDL_PLATFORM_SWITCH)
namespace switch_platform {
bool check_launch_mode();
void report_missing_game(const std::string& dir);
#if defined(__SWITCH2__)
void boost_clocks();
void restore_clocks();
#endif
}  // namespace switch_platform
#endif

namespace rt {
namespace {
std::string g_game_dir;
}
std::string game_dir() { return g_game_dir; }
void set_game_dir(const std::string& d) { g_game_dir = d; }
}  // namespace rt

namespace platform {

namespace {

template <typename F>
void on_main(F&& f) {
    if (SDL_IsMainThread()) {
        f();
        return;
    }
    auto call = [](void* p) { (*static_cast<F*>(p))(); };
    SDL_RunOnMainThread(call, &f, true);
}

}  // namespace

#if defined(__SWITCH__)
[[noreturn]] void exit_process(uint32_t code) {
    on_main([code] {
        struct ExitOperations {
            void restore_clocks() {
#if defined(__SWITCH2__)
                switch_platform::restore_clocks();
#endif
            }
            switch_platform::ApplicationExitRequest request_exit() {
                Service* self = appletGetServiceSession_SelfController();
                if (!self || !serviceIsActive(self)) return {false, 0};
                // libounce db3f88a3 _appletCleanup+0x9e8 uses the same
                // ISelfController Exit command (0), with no input/output.
                // Calling appletExit once can only decrement a service guard
                // while graphics services retain their applet reference.
                return {true, serviceDispatch(self, 0)};
            }
            void report_and_flush(switch_platform::ApplicationExitRequest request) {
                rt::log("platform: application Exit request, SelfController %s, result 0x%08X",
                        request.active ? "active" : "unavailable", request.result);
                std::fflush(nullptr);
            }
            [[noreturn]] void wait_for_termination() {
                // Match the SDK's _appletInfiniteSleepLoop after a successful
                // Exit request; AM owns process termination, not hbloader.
                for (;;) svcSleepThread(1000000000LL);
            }
            [[noreturn]] void kernel_exit(uint32_t) { svcExitProcess(); }
        } operations;
        switch_platform::exit_application(operations, code);
    });
    svcExitProcess();
}
#endif

#if defined(SDL_PLATFORM_IOS) || defined(SDL_PLATFORM_TVOS) || defined(SDL_PLATFORM_VISIONOS) || \
    defined(SDL_PLATFORM_SWITCH) || defined(SDL_PLATFORM_ANDROID)
// One window per screen: every top-level game window (the loading splash, then
// the main window) shares it; it goes away with the last one.
constexpr bool kSingleWindow = true;
#else
constexpr bool kSingleWindow = false;
#endif
static SDL_Window* g_shared_window = nullptr;
static int g_shared_refs = 0;
#if defined(WRC4_SWITCH_DXVK)
static int g_output_width=1280,g_output_height=720;
void configure_console_output() {
    std::string error;
    const auto settings=shim::launcher::load_graphics_settings(error);
    if(error.empty()&&settings.width==1920&&settings.height==1080){g_output_width=1920;g_output_height=1080;}
    rt::log("Switch Vulkan output configured: %dx%d",g_output_width,g_output_height);
#if defined(__SWITCH2__)
    // SDL passes the default NWindow to vkCreateViSurfaceNN. Set its VRR
    // policy after Borealis exits and before OunceVK creates the game layer.
    const char* vrr = std::getenv("WRC4_SWITCH2_VRR");
    if (!vrr) {
        rt::log("Switch 2 VRR policy: SDK default (allowed)");
    } else if (std::strcmp(vrr, "0") == 0 || std::strcmp(vrr, "1") == 0) {
        const bool enabled = vrr[0] == '1';
        const Result rc = nwindowSetVrr(nwindowGetDefault(), enabled);
        if (R_SUCCEEDED(rc)) {
            rt::log("Switch 2 VRR policy: %s (display mode unverified)", enabled ? "allowed" : "declined");
        } else {
            rt::log("Switch 2 VRR policy request failed: 0x%08X", rc);
        }
    } else {
        rt::log("Switch 2 VRR policy: expected WRC4_SWITCH2_VRR=0 or 1, using SDK default");
    }
#endif
}
#endif

// The game sizes windows in pixels; SDL sizes them in points (HiDPI).
float display_density() {
    const SDL_DisplayMode* m = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
    return m && m->pixel_density > 0 ? m->pixel_density : 1.0f;
}

Window create_window(int width, int height, const char* title) {
    SDL_Window* w = nullptr;
    on_main([&] {
        if (kSingleWindow && g_shared_window) {
            ++g_shared_refs;
            w = g_shared_window;
            return;
        }
        const float d = display_density();
#if defined(SDL_PLATFORM_ANDROID)
        const SDL_WindowFlags api = SDL_WINDOW_VULKAN | SDL_WINDOW_FULLSCREEN;
#elif defined(SDL_PLATFORM_SWITCH)
#if defined(WRC4_SWITCH_DXVK)
        const SDL_WindowFlags api = SDL_WINDOW_VULKAN;
#else
        // deko3d presents to the native window itself (SDL_SWITCH_NATIVE_WINDOW, set in main).
        const SDL_WindowFlags api = 0;
#endif
#else
        const SDL_WindowFlags api = renderer() == Renderer::DX11 ? SDL_WINDOW_METAL : SDL_WINDOW_VULKAN;
#endif
#if defined(WRC4_SWITCH_DXVK)
        // The loading splash is only 256x256. Every guest HWND shares this
        // window, and Vulkan's surface extent follows its initial NWindow size.
        // Use the selected console output rather than the splash's tiny size.
        rt::log("Switch Vulkan output: %dx%d (guest window request %dx%d)", g_output_width, g_output_height, width, height);
        w = SDL_CreateWindow(title, int(g_output_width / d), int(g_output_height / d),
#else
        w = SDL_CreateWindow(title, int(width / d), int(height / d),
#endif
                             api | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
        if (!w) rt::log("SDL_CreateWindow failed: %s", SDL_GetError());
        if (w) touch::attach(w);
        if (kSingleWindow && w) {
            g_shared_window = w;
            g_shared_refs = 1;
        }
    });
    return w;
}

Renderer renderer() {
    static const Renderer r = [] {
        const char* e = std::getenv("WRC4_RENDERER");
#ifdef WRC4_DEFAULT_DX11
        return e && std::strcmp(e, "dx9") == 0 ? Renderer::DX9 : Renderer::DX11;
#else
        return e && std::strcmp(e, "dx11") == 0 ? Renderer::DX11 : Renderer::DX9;
#endif
    }();
    return r;
}

void* metal_layer(Window w) {
#if defined(SDL_PLATFORM_ANDROID)
    return nullptr;
#else
    static std::mutex mu;
    static std::unordered_map<Window, SDL_MetalView> views;
    std::lock_guard lk(mu);
    SDL_MetalView& v = views[w];
    void* layer = nullptr;
    on_main([&] {
        if (!v) v = SDL_Metal_CreateView(static_cast<SDL_Window*>(w));
        if (!v) rt::log("SDL_Metal_CreateView failed: %s", SDL_GetError());
        else layer = SDL_Metal_GetLayer(v);
    });
    return layer;
#endif
}

void destroy_window(Window w) {
    on_main([&] {
        if (kSingleWindow && w == g_shared_window) {
            if (--g_shared_refs > 0) return;
            g_shared_window = nullptr;
        }
        touch::detach(static_cast<SDL_Window*>(w));
        SDL_DestroyWindow(static_cast<SDL_Window*>(w));
    });
}

void set_window_size(Window w, int width, int height) {
    on_main([&] {
        const float d = display_density();
#if defined(WRC4_SWITCH_DXVK)
        // Helper/splash HWND sizes must not resize the shared physical output.
        SDL_SetWindowSize(static_cast<SDL_Window*>(w), int(g_output_width / d), int(g_output_height / d));
#else
        SDL_SetWindowSize(static_cast<SDL_Window*>(w), int(width / d), int(height / d));
#endif
    });
}

void show_window(Window w, bool show) {
    on_main([&] {
        if (show) SDL_ShowWindow(static_cast<SDL_Window*>(w));
        else SDL_HideWindow(static_cast<SDL_Window*>(w));
    });
}

void set_fullscreen(Window w, bool fullscreen) {
    on_main([&] {
        SDL_SetWindowFullscreenMode(static_cast<SDL_Window*>(w), nullptr);
        SDL_SetWindowFullscreen(static_cast<SDL_Window*>(w), fullscreen);
    });
}

void drawable_size(Window w, int* width, int* height) {
    on_main([&] { SDL_GetWindowSizeInPixels(static_cast<SDL_Window*>(w), width, height); });
}

namespace {
std::mutex g_bg_mu;
std::condition_variable g_bg_cv;
bool g_background = false, g_parked = false;
bool g_paused = false;  // set_game_paused: a dialog the game must wait for
}  // namespace

void gpu_checkpoint() {
    std::unique_lock lk(g_bg_mu);
    if (!g_background && !g_paused) return;
    rt::log("platform: render thread paused (%s)", g_background ? "background" : "dialog");
    g_parked = true;
    g_bg_cv.notify_all();
    g_bg_cv.wait(lk, [] { return !g_background && !g_paused; });
    g_parked = false;
    rt::log("platform: render thread resumed");
}

void set_game_paused(bool paused) {
    {
        std::lock_guard lk(g_bg_mu);
        g_paused = paused;
    }
    g_bg_cv.notify_all();
}

const std::vector<DisplayMode>& display_modes() {
    static const std::vector<DisplayMode> modes = [] {
        uint32_t w = 1920, h = 1080, hz = 60;
        std::vector<DisplayMode> available;
#if defined(SDL_PLATFORM_SWITCH)
        // Switch render scales use the handheld framebuffer as a stable base.
        // SDL's desktop mode can retain 1080p after docking; it must not turn
        // the same 720p render size into a different scale after undocking.
        w = 1280;
        h = 720;
#else
        on_main([&] {
            if (const SDL_DisplayMode* m = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay())) {
                // SDL reports points; the GPU renders pixels.
                const float density = m->pixel_density > 0 ? m->pixel_density : 1.0f;
                w = uint32_t(m->w * density + 0.5f);
                h = uint32_t(m->h * density + 0.5f);
                if (m->refresh_rate > 0) hz = uint32_t(m->refresh_rate + 0.5f);
            }
            int count=0;
            if(auto** modes=SDL_GetFullscreenDisplayModes(SDL_GetPrimaryDisplay(),&count)){
                for(int i=0;i<count;++i){
                    const auto& mode=*modes[i];const float density=mode.pixel_density>0?mode.pixel_density:1;
                    const uint32_t width=uint32_t(mode.w*density+0.5f),height=uint32_t(mode.h*density+0.5f);
                    available.push_back({std::max(width,height),std::min(width,height),mode.refresh_rate>0?uint32_t(mode.refresh_rate+0.5f):60,0});
                }
                SDL_free(modes);
            }
        });
#endif
        if (h > w) std::swap(w, h);  // the game runs landscape
        auto out=make_display_modes({w,h,hz,1},std::move(available));
        rt::log("platform: %zu render modes, including 1280x720/1920x1080/2560x1440 at 60 Hz; desktop %ux%u at %u Hz",out.size(),w,h,hz);
        return out;
    }();
    return modes;
}

void display_size(int* width, int* height) {
#if defined(SDL_PLATFORM_SWITCH)
    *width = 1280;
    *height = 720;
#else
    on_main([&] {
        const SDL_DisplayMode* m = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
        const float density=m&&m->pixel_density>0?m->pixel_density:1;
        *width = m ? int(m->w*density+0.5f) : 1920;
        *height = m ? int(m->h*density+0.5f) : 1080;
    });
#endif
}

}  // namespace platform

namespace {

std::atomic<bool> g_guest_done{false};
std::atomic<int> g_guest_exit_code{0};

std::string g_saves_dir;
void* game_main(void*) {
#if defined(__APPLE__)
    pthread_setname_np("game main");
#elif defined(__SWITCH__)
#else
    pthread_setname_np(pthread_self(), "game main");
#endif
    rt::install_crash_handler();
    // Saves sync before the game reads them (C:\Users\Player\Documents maps into
    // the data folder). On this thread so the main thread can show a dialog.
    platform::cloud_saves_start(g_saves_dir);
    X86* c = rt::create_main_thread();
    std::string init_error;
    if (!rt::initialize_modules(c, init_error)) { rt::log("module init failed: %s", init_error.c_str()); g_guest_exit_code = 1; g_guest_done = true; return nullptr; }
    rt::log("entering guest at 0x%08X", recomp_image_info.entry);
    const uint32_t r = rt::invoke(c, recomp_image_info.entry, {}, true);
    rt::log("guest entry returned %u", r);
    g_guest_exit_code = int(r);
#if defined(WRC4_SWITCH_DXVK)
    // Other guest threads can still own graphics objects. End the process so
    // Horizon releases GPU pages, rather than chainloading over live GPU memory.
    platform::exit_process(r);
#else
    g_guest_done = true;
    std::exit(int(r));
#endif
}

// Copies everything written to stderr (our log, fatal errors with guest
// registers, DXVK) into <data>/wrc4.log as well: on iOS the console is gone
// unless a debugger is attached.
void tee_stderr(const std::string& path) {
    if(!vfs::writable_host_path(path)) {
        std::fprintf(stderr,"Cannot open protected log destination: %s\n",path.c_str());return;
    }
    const auto previous=path.substr(0,path.size()-4)+".prev.log";
    const auto backup=previous+".rotate-backup";
    rt::logs::NativeOperations files{[](const char* name){return vfs::writable_host_path(name);}};
    const auto rotation=rt::logs::rotate(path.c_str(),previous.c_str(),backup.c_str(),files);
    if(rt::logs::check_current(path.c_str(),files)!=0)return;
#if defined(SDL_PLATFORM_SWITCH)
    // No console and no pipes on Horizon: stderr goes straight to the file
    // (line buffered, so a crash keeps everything before it).
    // Allow capture snapshots through this same handle: HOS refuses a second
    // read handle while the log is open for writing.
    if (std::freopen(path.c_str(), rotation.fresh_file?"w+":"a+", stderr)) {
        std::setvbuf(stderr, nullptr, _IOLBF, 0);
        if(rotation.error)std::fprintf(stderr,"log rotation: %s: %s; %s\n",rotation.operation,std::strerror(rotation.error),rotation.fresh_file?"latest previous retained":"appending current without truncation");
    }
    return;
#endif
    int fds[2];
    const int console = dup(STDERR_FILENO);
    // Keep the previous run's log: a crash is often only looked at after a relaunch.
    FILE* file = std::fopen(path.c_str(), rotation.fresh_file?"w":"a");
    if (!file || console < 0 || pipe(fds) != 0) {
        if(file)std::fclose(file);
        if(console>=0)close(console);
        return;
    }
    if(rotation.error)std::fprintf(file,"log rotation: %s: %s; %s\n",rotation.operation,std::strerror(rotation.error),rotation.fresh_file?"latest previous retained":"appending current without truncation");
    dup2(fds[1], STDERR_FILENO);
    close(fds[1]);
    std::thread([in = fds[0], console, file] {
        char buf[4096];
        ssize_t n;
        while ((n = read(in, buf, sizeof buf)) > 0) {
            (void)!write(console, buf, size_t(n));
            std::fwrite(buf, 1, size_t(n), file);
            std::fflush(file);
        }
    }).detach();
}

constexpr uint32_t WM_CLOSE = 0x10, WM_ACTIVATEAPP = 0x1C, WM_ACTIVATE = 0x06;

// App lifecycle on iOS. SDL calls event watches synchronously, so the render
// thread is parked at its next Present before the app finishes going to the
// background (submitting GPU work there loses the Metal device for good).
bool SDLCALL lifecycle_watch(void*, SDL_Event* e) {
    if (e->type == SDL_EVENT_WILL_ENTER_BACKGROUND) {
        platform::cloud_saves_flush();
        shim::post_message(0, WM_ACTIVATE, 0, 0);
        shim::post_message(0, WM_ACTIVATEAPP, 0, 0);
        std::unique_lock lk(platform::g_bg_mu);
        platform::g_background = true;
        // A render thread busy elsewhere (loading) parks at its next Present.
        platform::g_bg_cv.wait_for(lk, std::chrono::seconds(2), [] { return platform::g_parked; });
    } else if (e->type == SDL_EVENT_DID_ENTER_FOREGROUND) {
        {
            std::lock_guard lk(platform::g_bg_mu);
            platform::g_background = false;
        }
        platform::g_bg_cv.notify_all();
        shim::post_message(0, WM_ACTIVATEAPP, 1, 0);
        shim::post_message(0, WM_ACTIVATE, 1, 0);
    }
    return true;
}

void translate(const SDL_Event& e) {
    switch(e.type) {
        case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP:
        case SDL_EVENT_MOUSE_MOTION: case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP:
        case SDL_EVENT_WINDOW_FOCUS_GAINED: case SDL_EVENT_WINDOW_FOCUS_LOST:
        case SDL_EVENT_WINDOW_RESIZED: case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        case SDL_EVENT_WILL_ENTER_BACKGROUND: case SDL_EVENT_DID_ENTER_FOREGROUND:
            shim::invalidate_host_input_snapshot();break;
        default:break;
    }
    platform::touch::event(e);
    switch (e.type) {
        case SDL_EVENT_QUIT:
            shim::post_message(0, WM_CLOSE, 0, 0);
            break;
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
        case SDL_EVENT_WINDOW_FOCUS_LOST: {
            SDL_Window* host = SDL_GetWindowFromID(e.window.windowID);
            SDL_Window* keyboard = SDL_GetKeyboardFocus();
            const bool gained = e.type == SDL_EVENT_WINDOW_FOCUS_GAINED;
            const uint32_t hwnd = shim::post_host_window_focus(host, gained, keyboard);
            static const bool log_focus = [] {
                const char* value = std::getenv("WRC4_LOG_WINDOW_FOCUS");
                return value && std::strcmp(value, "1") == 0;
            }();
            if (log_focus) rt::log("SDL focus %s: window=%u guest=%08X keyboard=%u",
                gained ? "gained" : "lost", unsigned(e.window.windowID), hwnd,
                keyboard ? unsigned(SDL_GetWindowID(keyboard)) : 0);
            break;
        }
        default:
            break;
    }
}

// Pipeline warm-up (third_party/patches/dxvk/0003-pipeline-warmup.patch).
// Without pipeline libraries on MoltenVK, DXVK compiles each new pipeline at
// its first draw: a stutter. DXVK records every pipeline the game uses and
// compiles the recorded ones on its worker threads at the next start. The
// A locally supplied cache beside a loose executable can seed this private
// recording. The WRC4 app packager includes no external shader caches.
void setup_pipeline_warmup(const std::string& data) {
    namespace fs = std::filesystem;
#if defined(SDL_PLATFORM_MACOS) && defined(DXVK_NATIVE_ASYNC_PIPELINE_STATS)
    // Validated on native macOS: compile later first-use states on workers
    // while preserving synchronous protected/query/one-shot render passes.
    // Explicit environment configuration always wins, including async=0.
    setenv("DXVK_ASYNC_FIRST_USE", "1", 0);
    if (!std::getenv("DXVK_CONFIG") && !std::getenv("DXVK_CONFIG_FILE"))
        setenv("DXVK_CONFIG", "d3d9.maxFrameRate = 60", 0);
#endif
    setenv("DXVK_SHADER_CACHE_NAME", "wrc4", 0);
#if !defined(SDL_PLATFORM_IOS) && !defined(SDL_PLATFORM_TVOS) && !defined(SDL_PLATFORM_VISIONOS)
    setenv("MVK_CONFIG_SHOULD_MAXIMIZE_CONCURRENT_COMPILATION", "1", 0);
#endif
    const std::string recorded = data + "/wrc4.pipelines";
    std::string warmup = recorded;
    if (const char* b = SDL_GetBasePath()) {
        const std::string base = b;
        std::error_code ec;
        if (fs::exists(base + "wrc4.pipelines", ec)) warmup = base + "wrc4.pipelines:" + warmup;
        // Copy the shipped shader cache once per app build: the stamp is the
        // shipped file's size and time, so an update brings its new cache.
        const std::string lut = base + "wrc4.dxvk.lut", bin = base + "wrc4.dxvk.bin";
        if (fs::exists(lut, ec) && fs::exists(bin, ec)) {
            const std::string stamp = std::to_string(fs::file_size(lut, ec)) + " " +
                std::to_string((long long)fs::last_write_time(lut, ec).time_since_epoch().count());
            const std::string stamp_path = data + "/wrc4.dxvk.stamp";
            std::string old;
            if (FILE* f = std::fopen(stamp_path.c_str(), "r")) {
                char buf[64] = {};
                if (std::fgets(buf, sizeof buf, f)) old = buf;
                std::fclose(f);
            }
            if (old != stamp) {
                bool ok = true;
                for (const std::string* src : {&bin, &lut}) {
                    const std::string dst = data + "/" + fs::path(*src).filename().string();
                    ok = ok && fs::copy_file(*src, dst + ".tmp", fs::copy_options::overwrite_existing, ec);
                    if (ok) fs::rename(dst + ".tmp", dst, ec);
                    ok = ok && !ec;
                }
                if (FILE* f = ok ? std::fopen(stamp_path.c_str(), "w") : nullptr) {
                    std::fputs(stamp.c_str(), f);
                    std::fclose(f);
                }
                std::fprintf(stderr, "pipeline warm-up: %s the shipped shader cache\n",
                             ok ? "installed" : "failed to install");
            }
        }
    }
    setenv("DXVK_PIPELINE_WARMUP", warmup.c_str(), 0);
    // DXVK_PIPELINE_RECORD= (empty) stops recording.
    setenv("DXVK_PIPELINE_RECORD", recorded.c_str(), 0);

    // DX11 path (DXMT, dxmt/0004-pipeline-warmup.patch): the same scheme. Its
    // converted-shader cache lives in the data folder (iOS may purge
    // Library/Caches); pipelines are recorded there and warmed up from the
    // shipped list plus this device's own recordings.
    const std::string dxmt_cache = data + "/dxmt";
    std::error_code ec;
    fs::create_directories(dxmt_cache, ec);
    setenv("DXMT_SHADER_CACHE_PATH", dxmt_cache.c_str(), 0);
    const std::string dxmt_recorded = data + "/wrc4.dxmt-pipelines";
    std::string dxmt_warmup = dxmt_recorded;
    if (const char* b = SDL_GetBasePath()) {
        const std::string base = b;
        if (fs::exists(base + "wrc4.dxmt-pipelines", ec)) dxmt_warmup = base + "wrc4.dxmt-pipelines:" + dxmt_warmup;
        // The shipped converted-shader cache, installed once per app build like DXVK's.
        const std::string shipped = base + "dxmt";
        if (fs::is_directory(shipped, ec))
            for (const auto& e : fs::directory_iterator(shipped, ec)) {
                const fs::path dst = fs::path(dxmt_cache) / e.path().filename();
                const auto size = fs::file_size(e.path(), ec);
                const std::string stamp_path = dst.string() + ".stamp";
                const std::string stamp = std::to_string(size) + " " +
                    std::to_string((long long)fs::last_write_time(e.path(), ec).time_since_epoch().count());
                std::string old;
                if (FILE* f = std::fopen(stamp_path.c_str(), "r")) {
                    char buf[64] = {};
                    if (std::fgets(buf, sizeof buf, f)) old = buf;
                    std::fclose(f);
                }
                if (old == stamp) continue;
                if (fs::copy_file(e.path(), dst.string() + ".tmp", fs::copy_options::overwrite_existing, ec) && !ec) {
                    fs::rename(dst.string() + ".tmp", dst, ec);
                    if (FILE* f = !ec ? std::fopen(stamp_path.c_str(), "w") : nullptr) {
                        std::fputs(stamp.c_str(), f);
                        std::fclose(f);
                    }
                    std::fprintf(stderr, "pipeline warm-up: installed the shipped DXMT cache %s\n",
                                 dst.filename().c_str());
                }
            }
    }
    setenv("DXMT_PIPELINE_WARMUP", dxmt_warmup.c_str(), 0);
    // MetalFX on the DX11 path: DXMT's own scaler, to the window's drawable
    // size (dxmt/0005; the bridge sets the target and the on/off setting).
    if (platform::metalfx_supported()) setenv("DXMT_METALFX_SPATIAL_NATIVE", "1", 0);
    setenv("DXMT_PIPELINE_RECORD", dxmt_recorded.c_str(), 0);
}

}  // namespace

#if defined(SDL_PLATFORM_SWITCH)
// Everything lives on the SD card: the game in sdmc:/switch/wrc4/WRC 4, our
// data (log, saves, settings) in sdmc:/switch/wrc4.
#if defined(__SWITCH2__)
constexpr const char* kSwitchDataDir = "sdmc:/switch/wrc4";
#elif defined(WRC4_SWITCH_DXVK)
constexpr const char* kSwitchDataDir = "sdmc:/switch/wrc4";
#else
constexpr const char* kSwitchDataDir = "sdmc:/switch/wrc4";
#endif
#endif

#if defined(WRC4_SWITCH_DXVK)
namespace switch_platform { bool check_c11_abis(); void start_dx11_startup_watchdog(); }
#endif

int main(int argc, char** argv) {
#if defined(SDL_PLATFORM_SWITCH)
    const bool force_graphics_menu=switch_platform::graphics_menu_override();
#endif
    std::string dir;
    if (const char* e = std::getenv("WRC4_GAME_DIR")) dir = e;
    bool verify_modules = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--game") && i + 1 < argc) dir = argv[++i];
        else if (!std::strcmp(argv[i], "--verify-modules")) verify_modules = true;
        else { std::fprintf(stderr, "usage: %s --game <folder> [--verify-modules]\n", argv[0]); return 2; }
    }
#if defined(SDL_PLATFORM_SWITCH)
    if (!switch_platform::check_launch_mode()) return 1;
    setenv("WRC4_DATA_DIR", kSwitchDataDir, 0);
    // No environment on Horizon: <data>/env.txt holds KEY=VALUE lines (the debug
    // switches: WRC4_COUNT_CALLS=1, WRC4_LOG_LOCKS=1, ...).
    if (std::FILE* f = std::fopen((std::string(kSwitchDataDir) + "/env.txt").c_str(), "r")) {
        char line[1024];
        while (std::fgets(line, sizeof line, f)) {
            std::string l = line;
            while (!l.empty() && (l.back() == '\n' || l.back() == '\r' || l.back() == ' ')) l.pop_back();
            const size_t eq = l.find('=');
            if (l.empty() || l[0] == '#' || eq == std::string::npos) continue;
            setenv(l.substr(0, eq).c_str(), l.substr(eq + 1).c_str(), 1);
        }
        std::fclose(f);
    }
    if (dir.empty()) {
#if defined(WRC4_SWITCH_DXVK)
        dir = "sdmc:/switch/wrc4/WRC 4";
#else
        dir = std::string(kSwitchDataDir) + "/WRC 4";
#endif
        if (!std::filesystem::exists(dir + "/WRC4.exe")) {
            switch_platform::report_missing_game(dir);
            return 2;
        }
    }
#elif defined(SDL_PLATFORM_ANDROID)
    // Private app storage has stable POSIX ownership. Shell-created external
    // directories can remain inaccessible under Android scoped-storage rules.
    const char* internal = SDL_GetAndroidInternalStoragePath();
    if (!internal) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "WRC 4", "App storage is unavailable.", nullptr);
        return 2;
    }
    const std::string storage = internal;
    const std::string android_data = storage + "/WRC4Data";
    std::error_code storage_error;
    std::filesystem::create_directories(android_data, storage_error);
    if (storage_error) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "WRC 4", storage_error.message().c_str(), nullptr);
        return 2;
    }
    setenv("WRC4_DATA_DIR", android_data.c_str(), 1);
    if (dir.empty()) dir = storage + "/WRC 4";
    if (!std::filesystem::exists(dir + "/WRC4.exe", storage_error)) {
        const std::string message = "Use the installation helper to copy your PC game's WRC 4 folder, including WRC4.exe, to:\n\n" + dir + "\n\nThen reopen WRC 4. Touch controls are available when no gamepad, keyboard or mouse is connected.";
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "WRC 4: game data missing", message.c_str(), nullptr);
        return 2;
    }
    setenv("WRC4_DX11_FRESH_EXPOSURE", "1", 0);
    setenv("WRC4_DX11_ASYNC_EXPOSURE", "1", 0);
    setenv("DXVK_HUD", "fps,compiler", 0);
    // Qualcomm's Android compositor can retain a MAILBOX frame for tens of
    // seconds (SF-BufferCheck / QTI frame early check) even while Vulkan
    // presents keep succeeding. Use FIFO independently of the PC game's
    // default sync interval. External DXVK_CONFIG can override this default.
    setenv("DXVK_CONFIG", "dxgi.syncInterval = 1", 0);
#elif defined(SDL_PLATFORM_IOS) || defined(SDL_PLATFORM_TVOS) || defined(SDL_PLATFORM_VISIONOS)
    // The game data is copied into the app's Documents folder (Finder or the
    // Files app): either the "WRC 4" folder itself or its contents.
    if (dir.empty())
        if (const char* docs = SDL_GetUserFolder(SDL_FOLDER_DOCUMENTS)) {
            for (std::string d : {std::string(docs) + "WRC 4", std::string(docs)})
                if (std::filesystem::exists(d + "/WRC4.exe")) {
                    dir = d;
                    break;
                }
            if (dir.empty()) {
                // The Files app lists an app's folder only once Documents holds
                // something: leave the instructions there.
                if (FILE* f = std::fopen((std::string(docs) + "put your game here.txt").c_str(), "w")) {
                    std::fputs("Copy the \"WRC 4\" game folder (the one with WRC4.exe) into this folder, "
                               "then start WRC 4 again. Saves sync through iCloud.\n", f);
                    std::fclose(f);
                }
                const std::string msg = "Copy the \"WRC 4\" game folder (the one with WRC4.exe) into this app's "
                                        "Documents with Finder or the Files app, then start the app again.\n\n" +
                                        std::string(docs);
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "WRC 4: game data missing", msg.c_str(), nullptr);
                return 2;
            }
        }
#else
    // macOS without --game (the .app): "WRC 4" next to the app, the folder chosen
    // last time, or a folder picker; the choice is remembered.
    if (dir.empty()) {
        namespace fs = std::filesystem;
        std::error_code ec;
        const std::string data_dir = std::getenv("WRC4_DATA_DIR") ? std::getenv("WRC4_DATA_DIR")
                                     : std::string(std::getenv("HOME") ? std::getenv("HOME") : ".") +
                                           "/Library/Application Support/WRC4Recomp";
        const std::string saved = data_dir + "/game_dir.txt";
        auto valid = [&](const std::string& d) { return !d.empty() && fs::exists(d + "/WRC4.exe", ec); };
        if (const char* b = SDL_GetBasePath()) {
            // Contents/Resources/ inside the .app; the folder that holds the .app.
            for (const fs::path& p : {fs::path(b) / "../../../WRC 4", fs::path(b) / "WRC 4"})
                if (valid(p.lexically_normal().string())) {
                    dir = p.lexically_normal().string();
                    break;
                }
        }
        if (dir.empty())
            if (FILE* f = std::fopen(saved.c_str(), "r")) {
                char buf[4096] = {};
                if (std::fgets(buf, sizeof buf, f)) {
                    std::string d = buf;
                    while (!d.empty() && (d.back() == '\n' || d.back() == '\r')) d.pop_back();
                    if (valid(d)) dir = d;
                }
                std::fclose(f);
            }
        while (dir.empty()) {
            std::string picked;
            if (!platform::choose_folder("Select the WRC 4 game folder (the one with WRC4.exe)", picked)) {
                std::fprintf(stderr, "usage: %s --game <folder with WRC4.exe>\n", argv[0]);
                return 2;
            }
            if (valid(picked)) {
                dir = picked;
                fs::create_directories(data_dir, ec);
                if (FILE* f = std::fopen(saved.c_str(), "w")) {
                    std::fputs(dir.c_str(), f);
                    std::fclose(f);
                }
            }
        }
    }
#endif
    if (dir.empty()) {
        std::fprintf(stderr, "usage: %s --game <folder with WRC4.exe>\n", argv[0]);
        return 2;
    }
    rt::set_game_dir(dir);
    // Expose the already registered, hash-verified runtime DLL locations through
    // the same virtual install paths that GetModuleFileName returns.
    if (const char* runtime_dir = std::getenv("WRC4_RUNTIME_DIR")) {
        for (uint32_t i = 1; i < recomp_module_count; ++i) {
            const std::string name = recomp_modules[i].name;
            const auto source = std::filesystem::path(runtime_dir) / name;
            if (!std::filesystem::exists(std::filesystem::path(dir) / name) && std::filesystem::is_regular_file(source))
                vfs::set_override(name, std::filesystem::absolute(source).string());
        }
    }
    rt::install_crash_handler();
    if (verify_modules) {
        if (!rt::mem_init()) return 1;
        rt::set_import_resolver([](const char* dll, const char* name, uint16_t ordinal) {
            return shim::resolve_export(dll, name, ordinal);
        });
        std::string error;
        if (!rt::load_image(dir + "/WRC4.exe", error)) {
            std::fprintf(stderr, "module verification failed: %s\n", error.c_str()); return 1;
        }
        unsigned missing = 0;
        for (uint32_t i = 0; i < recomp_module_count; ++i) {
            const auto& module = recomp_modules[i];
            unsigned module_missing = 0;
            for (uint32_t j = 0; j < module.import_count; ++j) {
                const auto& imp = module.imports[j];
                if (rt::guest_module_handle(imp.dll)) continue;
                if (!shim::resolve_export(imp.dll, *imp.name ? imp.name : nullptr, imp.ordinal)) {
                    std::fprintf(stderr, "missing host import: %s: %s!%s (#%u)\n",
                                 module.name, imp.dll, imp.name, imp.ordinal);
                    ++module_missing;
                }
            }
            missing += module_missing;
            rt::log("verified %s: %u functions, %u unresolved host imports", module.name, module.function_count, module_missing);
        }
        rt::log("verified all %u modules; %u unresolved host imports", recomp_module_count, missing);
        return missing ? 3 : 0;
    }

    // DXVK native needs to know its window system. Its log and caches, and our
    // discovery log, go to the data directory: the process chdirs into the game
    // folder, which must stay untouched.
    setenv("DXVK_WSI_DRIVER", "SDL3", 0);
    std::string data;
    {
        if (const char* e = std::getenv("WRC4_DATA_DIR")) data = e;
        else if (const char* h = std::getenv("HOME")) data = std::string(h) + "/Library/Application Support/WRC4Recomp";
        else data = ".";
        std::error_code ec;
        std::filesystem::create_directories(data, ec);
        setenv("DXVK_LOG_PATH", data.c_str(), 0);
        // Defaults to $HOME/.cache, which is not writable on iOS (HOME is the container root).
        setenv("DXVK_SHADER_CACHE_PATH", data.c_str(), 0);
#if defined(WRC4_SWITCH_DXVK)
        const std::string mesa_cache = data + "/mesa-cache";
        std::filesystem::create_directories(mesa_cache, ec);
        setenv("MESA_SHADER_CACHE_DIR", mesa_cache.c_str(), 0);
#if defined(__SWITCH2__)
        rt::log("Switch 2: Direct3D 9 -> DXVK -> OunceVK");
#else
        rt::log("Switch: Direct3D 9 -> DXVK -> NVK");
#endif
#endif
        rt::set_discovery_log(data + "/recomp_discovered.txt");
        tee_stderr(data + "/wrc4.log");
#if defined(__SWITCH2__)
        switch_platform::boost_clocks();
#endif
#if defined(WRC4_SWITCH_DXVK)
        if (!switch_platform::check_c11_abis()) {
            rt::log("Stopping before GPU initialization: C11 ABI self-check failed");
            return 1;
        }
#endif
        platform::metalfx_init();
        // WRC4_PROFILE=1, or a file named "profile" in the data folder (iOS has no environment).
        if (std::getenv("WRC4_PROFILE") || std::filesystem::exists(data + "/profile")) rt::start_profiler();
        setup_pipeline_warmup(data);
    }
    // SDL's GameController (MFi) driver reports some pads (Backbone One) as
    // connected but never delivers their input. Without it, Xbox/PlayStation/
    // Switch pads still use SDL's HIDAPI drivers and others use IOKit HID with
    // the gamecontrollerdb.txt mappings below. WRC4_JOYSTICK_MFI=1 restores it.
#if defined(SDL_PLATFORM_IOS) || defined(SDL_PLATFORM_TVOS) || defined(SDL_PLATFORM_VISIONOS)
    // On iOS GameController (MFi) is the only way controllers reach an app.
    SDL_SetHint(SDL_HINT_JOYSTICK_MFI, "1");
#else
    SDL_SetHint(SDL_HINT_JOYSTICK_MFI, std::getenv("WRC4_JOYSTICK_MFI") ? "1" : "0");
#endif
#if defined(SDL_PLATFORM_SWITCH)
    // The D3D9-on-deko3d device owns the NWindow's buffers: SDL must not put an EGL surface on it.
    SDL_SetHint("SDL_SWITCH_NATIVE_WINDOW", "1");
#endif
#if defined(SDL_PLATFORM_ANDROID)
    // The JNI launcher has configured this bridge before SDL's game thread.
    // SDL surface creation must use the very same loader as DXVK.
    SDL_SetHint(SDL_HINT_VULKAN_LIBRARY, "libwrc4_driver.so");
#endif
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_EVENTS)) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
#if defined(SDL_PLATFORM_SWITCH)
    // Borealis owns its window/GPU only until Start, before guest memory and
    // module initialization. Its completed main loop destroys those resources.
    if(!switch_platform::show_graphics_menu(force_graphics_menu)) return 0;
#if defined(WRC4_SWITCH_DXVK)
    platform::configure_console_output();
#endif
#endif
#if defined(WRC4_SWITCH_DXVK)
    if (const char* test = std::getenv("WRC4_DX11_PREFLIGHT_ONLY"); test && std::strcmp(test, "0")) {
        const char* message = "DX11 preflight is not part of the D3D9 game; use the standalone graphics probe NRO";
        rt::log("%s", message);
        std::fprintf(stderr, "%s\n", message);
        return 2;
    }
#endif
    SDL_AddEventWatch(lifecycle_watch, nullptr);
    platform::set_app_icon(dir + "/wrc4.ico");
    // Community mappings shipped next to the executable, then optional user
    // additions in the data directory (later entries override earlier ones).
    // The Switch's own controllers need none (SDL's Switch joystick driver).
#if !defined(SDL_PLATFORM_SWITCH)
    if (const char* base = SDL_GetBasePath()) {
        const std::string db = std::string(base) + "gamecontrollerdb.txt";
        const int n = SDL_AddGamepadMappingsFromFile(db.c_str());
        if (n < 0) rt::log("gamepad mappings: cannot load %s: %s", db.c_str(), SDL_GetError());
        else rt::log("gamepad mappings: %d from %s", n, db.c_str());
    }
#endif
    if (std::filesystem::exists(data + "/gamecontrollerdb.txt"))
        SDL_AddGamepadMappingsFromFile((data + "/gamecontrollerdb.txt").c_str());

    g_saves_dir = data + "/C/Users/Player/Documents/My Games/WRC4/savegame";
#if defined(WRC4_SWITCH_DXVK)
    vfs::set_save_dir("sdmc:/switch/wrc4/C/Users/Player/Documents/My Games/WRC4/savegame");
    g_saves_dir = vfs::save_dir();
    rt::log("Switch D3D9: shared saves at %s", vfs::save_dir().c_str());
#endif

    rt::startup_trace("startup.guest-memory.begin");
    if (!rt::mem_init()) return 1;
    rt::startup_trace("startup.guest-memory.end");
    std::string err;
    rt::set_import_resolver([](const char* dll, const char* name, uint16_t ordinal) {
        return shim::resolve_export(dll, name, ordinal);
    });
    if (!rt::load_image(dir + "/WRC4.exe", err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    if (chdir(dir.c_str()) != 0) rt::log("warning: cannot chdir to %s", dir.c_str());
#if defined(SDL_PLATFORM_SWITCH)
#endif

#if defined(WRC4_SWITCH_DXVK)
    switch_platform::start_dx11_startup_watchdog();
#endif
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    // Guest call depth nests host frames. Horizon commits the whole stack up front.
#if defined(SDL_PLATFORM_SWITCH)
    pthread_attr_setstacksize(&attr, 64u << 20);
#else
    pthread_attr_setstacksize(&attr, 256u << 20);
#endif
    pthread_t th;
    pthread_create(&th, &attr, game_main, nullptr);

    // Main thread: pump events (this also runs SDL_RunOnMainThread callbacks).
    while (!g_guest_done) {
        platform::touch::update();
        SDL_Event e;
        if (SDL_WaitEventTimeout(&e, 10)) {
            translate(e);
            while (SDL_PollEvent(&e)) translate(e);
        }
    }
    return g_guest_exit_code;
}
