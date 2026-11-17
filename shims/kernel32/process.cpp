// kernel32: process, modules, environment, system information, time.
#include <unistd.h>
#if defined(__SWITCH__)
#include "../../platform/platform.h"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <mutex>
#include <thread>
#include <unordered_set>

#include "../shim.h"
#include "../../platform/platform.h"
#include "../vfs.h"

using namespace shim;

namespace {

const std::string kExePath = std::string(vfs::kInstallDir) + "\\WRC4.exe";
const std::string& guest_command_line() {
    static const std::string line = [] {
        std::string result = "\"" + kExePath + "\"";
        // The game's shipped example_benchmark.xml documents this native mode.
        // Opt-in only; the normal launcher, settings and save flow are unchanged.
        if (const char* file = std::getenv("WRC4_BENCHMARK_FILE"); file && *file) {
            if (std::strlen(file) > 512 || std::strpbrk(file, "\"\r\n"))
                rt::fatal("Invalid benchmark filename");
            result += " -benchmark \"" + std::string(file) + "\"";
        }
        return result;
    }();
    return line;
}

// Module handles for DLLs we provide: base addresses that never hold memory.
struct Module {
    const char* name;
    uint32_t handle;
};
const Module kModules[] = {
    {"msvcrt.dll", 0x67000000}, {"x3daudio1_7.dll", 0x67100000}, {"wmvcore.dll", 0x67200000},
    {"kernel32.dll", 0x7C800000}, {"user32.dll", 0x7E410000}, {"gdi32.dll", 0x77F10000},
    {"advapi32.dll", 0x77DD0000}, {"ntdll.dll", 0x7C900000}, {"ole32.dll", 0x774E0000},
    {"oleaut32.dll", 0x77120000}, {"shell32.dll", 0x7C9C0000}, {"shlwapi.dll", 0x77F60000},
    {"version.dll", 0x77C00000}, {"winmm.dll", 0x76B40000}, {"ws2_32.dll", 0x71AB0000},
    {"d3d9.dll", 0x4FDD0000}, {"d3dx9_43.dll", 0x3FE10000}, {"d3dx9_42.dll", 0x3FE00000}, {"d3dcompiler_42.dll", 0x3F700000},
    {"xinput1_3.dll", 0x6B000000}, {"dinput8.dll", 0x6F000000}, {"dsound.dll", 0x73F10000},
    {"openal32.dll", 0x6E000000}, {"binkw32.dll", 0x6D000000}, {"xlive.dll", 0x6C000000},
    {"ddraw.dll", 0x73760000}, {"imagehlp.dll", 0x76C90000}, {"crypt32.dll", 0x77AA0000},
    {"wintrust.dll", 0x76C30000}, {"dbghelp.dll", 0x59A60000}, {"psapi.dll", 0x76BF0000}, {"vorbisfile.dll", 0x6A000000},
    {"d3d11.dll", 0x69800000}, {"dxgi.dll", 0x69900000},
    {"steam_api.dll", 0x3B400000},
};

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char ch) { return std::tolower(ch); });
    return s;
}

std::string module_key(const char* name) {
    std::string n = lower(name ? name : "");
    if (const size_t s = n.find_last_of("\\/"); s != std::string::npos) n = n.substr(s + 1);
    if (n.find('.') == std::string::npos) n += ".dll";
    return n;
}

const Module* find_module(const std::string& key) {
    for (const Module& m : kModules)
        if (key == m.name) return &m;
    return nullptr;
}

const Module* module_by_handle(uint32_t h) {
    for (const Module& m : kModules)
        if (m.handle == h) return &m;
    return nullptr;
}

// Registered guest images and host DLL shims have process lifetime. These
// helpers resolve both ANSI and UTF-16 calls without allocating guest strings.
uint32_t get_module_handle(const char* name) {
    if (!name) return recomp_image_info.image_base;
    const std::string key = module_key(name);
    if (const uint32_t handle = rt::guest_module_handle(key)) return handle;
    if (const Module* module = find_module(key)) return module->handle;
    set_last_error(ERROR_MOD_NOT_FOUND);
    return 0;
}

uint32_t load_library(const char* name) {
    if (!name || !*name) { set_last_error(ERROR_INVALID_PARAMETER); return 0; }
    const std::string key = module_key(name);
    const bool dx11 = platform::renderer() == platform::Renderer::DX11;
    if ((!dx11 && (key == "d3d11.dll" || key == "dxgi.dll")) || key == "d3d10.dll" || key == "d3d10_1.dll") {
        set_last_error(ERROR_MOD_NOT_FOUND);
        return 0;
    }
    const uint32_t handle = get_module_handle(name);
    if (!handle) rt::log("LoadLibrary(%s): not available", name);
    return handle;
}

uint32_t load_library_ex(uint32_t name_pointer,uint32_t reserved_file,uint32_t flags,bool wide) {
    if(reserved_file || !name_pointer){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
    // The static runtime can reuse registered executable modules; it cannot
    // create separate resource/data-file mappings or change DLL search policy.
    // The MFC translation lookup at 20030D06 uses flags=0, explicitly identical
    // to LoadLibrary. Missing translation DLLs must return MOD_NOT_FOUND so
    // MFC can keep its real built-in resources.
    constexpr uint32_t known_flags=0x3FFB; // documented LoadLibraryEx behaviors
    if((flags&~known_flags) || ((flags&8) && (flags&0x1F00)) || ((flags&2) && (flags&0x40))) {
        set_last_error(ERROR_INVALID_PARAMETER);return 0;
    }
    if(flags){set_last_error(ERROR_NOT_SUPPORTED);return 0;}
    const uint32_t stride=wide?2:1;
    for(uint32_t i=0;i<32768;++i) {
        const uint64_t pointer=uint64_t(name_pointer)+uint64_t(i)*stride;
        if(pointer+stride>(uint64_t(1)<<32)){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
        const auto region=rt::vm_query(uint32_t(pointer));
        if(region.free || !region.committed || pointer+stride>uint64_t(region.base)+region.size){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
        if((wide?rd16(uint32_t(pointer)):rd8(uint32_t(pointer)))==0) {
            const std::string name=wide?from_utf16(name_pointer,int(i)):std::string(rt::host_str(name_pointer),i);
            return load_library(name.c_str());
        }
    }
    set_last_error(ERROR_INVALID_PARAMETER);return 0;
}

bool module_path(uint32_t handle, std::string& path) {
    if (!handle || handle == recomp_image_info.image_base) { path = kExePath; return true; }
    for (uint32_t i = 0; i < recomp_module_count; ++i) {
        const RecompModule& module = recomp_modules[i];
        if (module.image->image_base == handle) {
            path = std::string(vfs::kInstallDir) + "\\" + module.name;
            return true;
        }
    }
    if (const Module* module = module_by_handle(handle)) {
        path = std::string("C:\\Windows\\system32\\") + module->name;
        return true;
    }
    set_last_error(ERROR_MOD_NOT_FOUND);
    return false;
}

uint32_t module_filename(uint32_t handle, uint32_t output, uint32_t capacity, bool wide) {
    if (!capacity) { set_last_error(ERROR_INSUFFICIENT_BUFFER); return 0; }
    if (!output) { set_last_error(ERROR_INVALID_PARAMETER); return 0; }
    std::string path;
    if (!module_path(handle, path)) return 0;
    const uint32_t length = uint32_t(wide ? to_utf16(path).size() : path.size());
    const uint32_t copied = wide ? copy_out_w(output, capacity, path) : copy_out(output, capacity, path);
    if (length >= capacity) {
        set_last_error(ERROR_INSUFFICIENT_BUFFER);
        return capacity;
    }
    return copied;
}

uint32_t module_handle_ex(uint32_t flags, uint32_t name_or_address, uint32_t output, bool wide) {
    constexpr uint32_t pin = 1, unchanged_refcount = 2, from_address = 4;
    if (!output || (flags & ~7u) || ((flags & pin) && (flags & unchanged_refcount))) {
        set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    wr32(output, 0);
    uint32_t handle = 0;
    if (flags & from_address) {
        for (uint32_t i = 0; i < recomp_module_count; ++i) {
            const RecompImageInfo& image = *recomp_modules[i].image;
            if (name_or_address >= image.image_base && uint64_t(name_or_address) < uint64_t(image.image_base) + image.image_size) {
                handle = image.image_base;
                break;
            }
        }
        if (!handle) set_last_error(ERROR_MOD_NOT_FOUND);
    } else if (!name_or_address) {
        handle = recomp_image_info.image_base;
    } else {
        const std::string name = wide ? from_utf16(name_or_address) : rt::host_str(name_or_address);
        handle = get_module_handle(name.c_str());
    }
    if (!handle) return 0;
    // All available modules are permanently resident, so neither PIN nor an
    // incremented reference can change their lifetime; no guest DLL is unloaded.
    wr32(output, handle);
    return 1;
}

uint32_t startup_info(uint32_t output) {
    if (!output) { set_last_error(ERROR_INVALID_PARAMETER); return 0; }
    // STARTUPINFOA and STARTUPINFOW have identical PE32 layout. No standard
    // handles are inherited and STARTF_USESTDHANDLES is clear.
    std::memset(rt::host_ptr(output), 0, 68);
    wr32(output, 68);
    return 0;
}

uint64_t now_filetime() {
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    return uint64_t(ns / 100) + 116444736000000000ull;
}

void write_systemtime(uint32_t d, const std::tm& t, int ms) {
    wr16(d + 0, uint16_t(t.tm_year + 1900));
    wr16(d + 2, uint16_t(t.tm_mon + 1));
    wr16(d + 4, uint16_t(t.tm_wday));
    wr16(d + 6, uint16_t(t.tm_mday));
    wr16(d + 8, uint16_t(t.tm_hour));
    wr16(d + 10, uint16_t(t.tm_min));
    wr16(d + 12, uint16_t(t.tm_sec));
    wr16(d + 14, uint16_t(ms));
}

void systemtime_now(uint32_t d, bool local) {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    const int ms = int(std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000);
    std::tm t{};
    if (local) localtime_r(&tt, &t);
    else gmtime_r(&tt, &t);
    write_systemtime(d, t, ms);
}

uint32_t g_env_a = 0, g_env_w = 0;
uint32_t g_cmd_a = 0, g_cmd_w = 0;
uint32_t g_exception_filter = 0;
std::atomic<uint32_t> g_error_mode{0};

uint32_t processor_count() {
    // The game picks workerMap{2,4,8}Core.xml from this; cap at 8.
    if (const char* e = std::getenv("WRC4_CPUS")) return std::clamp<uint32_t>(uint32_t(std::atoi(e)), 1, 8);
    const unsigned n = std::thread::hardware_concurrency();
    return std::clamp<uint32_t>(n ? n : 4, 1, 8);
}

}  // namespace

// ---- process and modules ----
STDCALL(kernel32, GetErrorMode, 0) { return g_error_mode.load(); }
STDCALL(kernel32, SetErrorMode, 1) {
    uint32_t previous=g_error_mode.load();
    // Windows makes SEM_NOALIGNMENTFAULTEXCEPT sticky once enabled. Guest
    // memory accesses already support unaligned addresses on all host CPUs.
    while(!g_error_mode.compare_exchange_weak(previous,a[0]|(previous&4u))){}
    return previous;
}
STDCALL(kernel32, GetCommandLineA, 0) {
    if (!g_cmd_a) g_cmd_a = rt::guest_strdup(guest_command_line());
    return g_cmd_a;
}
STDCALL(kernel32, GetCommandLineW, 0) {
    if (!g_cmd_w) {
        const std::string& line = guest_command_line();
        g_cmd_w = rt::heap_alloc(uint32_t(line.size() * 2 + 2));
        copy_out_w(g_cmd_w, uint32_t(line.size() + 1), line);
    }
    return g_cmd_w;
}
STDCALL(kernel32, DisableThreadLibraryCalls, 1) {
    if (rt::disable_thread_library_calls(a[0])) return 1;
    set_last_error(ERROR_INVALID_PARAMETER); // Requires a registered DLL without static TLS.
    return 0;
}
STDCALL(kernel32, GetModuleHandleA, 1) { return get_module_handle(a.str(0)); }
STDCALL(kernel32, GetModuleHandleW, 1) {
    if (!a[0]) return get_module_handle(nullptr);
    const std::string name = from_utf16(a[0]);
    return get_module_handle(name.c_str());
}
STDCALL(kernel32, GetModuleHandleExA, 3) { return module_handle_ex(a[0], a[1], a[2], false); }
STDCALL(kernel32, GetModuleHandleExW, 3) { return module_handle_ex(a[0], a[1], a[2], true); }
STDCALL(kernel32, GetModuleFileNameA, 3) { return module_filename(a[0], a[1], a[2], false); }
STDCALL(kernel32, GetModuleFileNameW, 3) { return module_filename(a[0], a[1], a[2], true); }
STDCALL(kernel32, LoadLibraryA, 1) { return load_library(a.str(0)); }
STDCALL(kernel32, LoadLibraryW, 1) {
    if (!a[0]) return load_library(nullptr);
    const std::string name = from_utf16(a[0]);
    return load_library(name.c_str());
}
STDCALL(kernel32, LoadLibraryExA, 3) {return load_library_ex(a[0],a[1],a[2],false);}
STDCALL(kernel32, LoadLibraryExW, 3) {return load_library_ex(a[0],a[1],a[2],true);}
STDCALL(kernel32, FreeLibrary, 1) { return 1; }
STDCALL(kernel32, GetProcAddress, 2) {
    const Module* m = module_by_handle(a[0]);
    const bool by_ordinal = a[1] < 0x10000;
    const char* name = by_ordinal ? nullptr : a.str(1);
    uint32_t r = rt::resolve_guest_module_export(a[0], name, uint16_t(a[1]));
    if (!r && m) r = resolve_export(m->name, name, uint16_t(a[1]));
    if (!r) {
        // D3DX probes optional debug exports every frame. Keep the first
        // diagnostic without flooding normal logs; full tracing keeps all.
        static std::mutex missing_mutex;
        static std::unordered_set<std::string> missing;
        const std::string symbol = name ? name : "#" + std::to_string(uint16_t(a[1]));
        bool report = g_trace;
        if (!report) {
            std::lock_guard lock(missing_mutex);
            report = missing.insert(std::to_string(a[0]) + "!" + symbol).second;
        }
        if (report) rt::log("GetProcAddress(%s, %s): not found", m ? m->name : "?", symbol.c_str());
        set_last_error(ERROR_PROC_NOT_FOUND);
    }
    return r;
}
STDCALL(kernel32, GetCurrentProcess, 0) { return kCurrentProcess; }
STDCALL(kernel32, GetCurrentProcessId, 0) { return 0x10; }
STDCALL(kernel32, OpenProcess, 3) { return a[2] == 0x10 ? kCurrentProcess : 0; }  // only our own process
STDCALL(kernel32, GetExitCodeProcess, 2) { return 0; }
STDCALL(kernel32, CreateProcessA, 10) {
    rt::log("CreateProcessA(%s, %s) not supported", a.str(0) ? a.str(0) : "", a.str(1) ? a.str(1) : "");
    set_last_error(ERROR_NOT_SUPPORTED);
    return 0;
}
STDCALL(kernel32, CreateProcessW, 10) {
    set_last_error(ERROR_NOT_SUPPORTED);
    return 0;
}
STDCALL(kernel32, ExitProcess, 1) {
    rt::log("ExitProcess(%u)", a[0]);
    std::fflush(nullptr);
#if defined(__SWITCH__)
    platform::exit_process(a[0]);
#else
    std::_Exit(int(a[0]));
#endif
}
STDCALL(kernel32, TerminateProcess, 2) {
    rt::log("TerminateProcess(%u)", a[1]);
    // The CRT ends here on an invalid parameter (0xC000000D) or abort: the code
    // addresses on the guest stack name the game functions on the way in.
    std::string chain;
    for (uint32_t k = 0; k < 256; ++k) {
        const uint32_t v = rd32(c->esp + 4 * k);
        if (!rt::lookup(v)) continue;
        char s[24];
        std::snprintf(s, sizeof s, " +%X:%08X", 4 * k, v);
        chain += s;
    }
    rt::log("TerminateProcess: return addresses on the guest stack:%s", chain.c_str());
    std::fflush(nullptr);
#if defined(__SWITCH__)
    platform::exit_process(a[1]);
#else
    std::_Exit(int(a[1]));
#endif
}
STDCALL(kernel32, FatalAppExitA, 2) { rt::fatal("FatalAppExitA: %s", a.str(1)); }
STDCALL(kernel32, GetStartupInfoA, 1) { return startup_info(a[0]); }
STDCALL(kernel32, GetStartupInfoW, 1) { return startup_info(a[0]); }
STDCALL(kernel32, GetProcessAffinityMask, 3) {
    const uint32_t mask = (1u << processor_count()) - 1;
    wr32(a[1], mask);
    wr32(a[2], mask);
    return 1;
}
STDCALL(kernel32, SetProcessAffinityMask, 2) { return 1; }
STDCALL(kernel32, SetThreadAffinityMask, 2) { return 1; }
STDCALL(kernel32, SetThreadIdealProcessor, 2) { return 0; }
STDCALL(kernel32, SetThreadPriority, 2) { return 1; }
STDCALL(kernel32, GetThreadPriority, 1) { return 0; }
STDCALL(kernel32, SetThreadExecutionState, 1) { return 0x80000000; }

// ---- environment ----
STDCALL(kernel32, GetEnvironmentStrings, 0) {
    if (!g_env_a) g_env_a = rt::heap_alloc(16, true);
    return g_env_a;
}
STDCALL(kernel32, GetEnvironmentStringsW, 0) {
    if (!g_env_w) g_env_w = rt::heap_alloc(16, true);
    return g_env_w;
}
STDCALL(kernel32, FreeEnvironmentStringsA, 1) { return 1; }
STDCALL(kernel32, FreeEnvironmentStringsW, 1) { return 1; }
STDCALL(kernel32, GetEnvironmentVariableA, 3) {
    set_last_error(ERROR_ENVVAR_NOT_FOUND);
    return 0;
}
STDCALL(kernel32, GetEnvironmentVariableW, 3) {
    set_last_error(ERROR_ENVVAR_NOT_FOUND);
    return 0;
}
STDCALL(kernel32, SetEnvironmentVariableA, 2) { return 1; }
STDCALL(kernel32, ExpandEnvironmentStringsA, 3) {
    const std::string s = a.str(0);
    if (a[2] > s.size()) copy_out(a[1], a[2], s);
    return uint32_t(s.size() + 1);
}
STDCALL(kernel32, GetComputerNameA, 2) {
    const uint32_t n = copy_out(a[0], rd32(a[1]), "WRC4PC");
    wr32(a[1], n);
    return 1;
}
STDCALL(kernel32, GetComputerNameExA, 3) {
    const uint32_t n = copy_out(a[1], rd32(a[2]), "WRC4PC");
    wr32(a[2], n);
    return 1;
}

// ---- system information ----
STDCALL(kernel32, GetVersion, 0) { return (7601u << 16) | (1u << 8) | 6u; }  // Windows 7 SP1
namespace {
uint32_t version_info(uint32_t output, bool wide) {
    if (!output) { set_last_error(ERROR_INVALID_PARAMETER); return 0; }
    const uint32_t size = rd32(output), basic = wide ? 276 : 148, extended = wide ? 284 : 156;
    if (size != basic && size != extended) { set_last_error(ERROR_INVALID_PARAMETER); return 0; }
    std::memset(rt::host_ptr(output + 4), 0, size - 4);
    wr32(output + 4, 6); wr32(output + 8, 1); wr32(output + 12, 7601); wr32(output + 16, 2);
    if (wide) copy_out_w(output + 20, 128, "Service Pack 1"); else copy_out(output + 20, 128, "Service Pack 1");
    if (size == extended) { wr16(output + basic, 1); wr8(output + basic + 6, 1); }
    return 1;
}
}
STDCALL(kernel32, GetVersionExA, 1) { return version_info(a[0], false); }
STDCALL(kernel32, GetVersionExW, 1) { return version_info(a[0], true); }
STDCALL(kernel32, MulDiv, 3) {
    const int64_t product = int64_t(int32_t(a[0])) * int32_t(a[1]), divisor = int32_t(a[2]);
    if (!divisor) return 0xFFFFFFFF;
    const bool negative = (product < 0) != (divisor < 0);
    const uint64_t numerator = product < 0 ? uint64_t(-product) : uint64_t(product);
    const uint64_t denominator = divisor < 0 ? uint64_t(-divisor) : uint64_t(divisor);
    const uint64_t rounded = (numerator + denominator / 2) / denominator;
    if (rounded > (negative ? 0x80000000ull : 0x7FFFFFFFull)) return 0xFFFFFFFF;
    return negative ? uint32_t(-int64_t(rounded)) : uint32_t(rounded);
}
static void fill_system_info(uint32_t d) {
    std::memset(rt::host_ptr(d), 0, 36);
    wr32(d + 4, rt::kPage);
    wr32(d + 8, 0x10000);
    wr32(d + 12, 0x7FFEFFFF);
    wr32(d + 16, (1u << processor_count()) - 1);
    wr32(d + 20, processor_count());
    wr32(d + 24, 586);
    wr32(d + 28, rt::kGranularity);
    wr16(d + 32, 6);
}
STDCALL(kernel32, GetSystemInfo, 1) {
    fill_system_info(a[0]);
    return 0;
}
STDCALL(kernel32, GetNativeSystemInfo, 1) {
    fill_system_info(a[0]);
    return 0;
}
STDCALL(kernel32, IsProcessorFeaturePresent, 1) {
    switch (a[0]) {
        case 0:   // PF_FLOATING_POINT_PRECISION_ERRATA
        case 1:   // PF_FLOATING_POINT_EMULATED
            return 0;
        case 3:   // PF_MMX_INSTRUCTIONS_AVAILABLE
        case 6:   // PF_XMMI_INSTRUCTIONS_AVAILABLE (SSE)
        case 8:   // PF_RDTSC_INSTRUCTION_AVAILABLE
        case 10:  // PF_XMMI64_INSTRUCTIONS_AVAILABLE (SSE2)
            return 1;
        default: return 0;
    }
}
STDCALL(kernel32, IsDebuggerPresent, 0) { return 0; }
STDCALL(kernel32, DebugBreak, 0) {
    rt::log("DebugBreak ignored (caller 0x%08X)", rd32(c->esp));
    return 0;
}
STDCALL(kernel32, OutputDebugStringA, 1) {
    std::string s = a.str(0) ? a.str(0) : "";
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    rt::log("ODS: %s", s.c_str());
    return 0;
}
STDCALL(kernel32, FormatMessageA, 7) {
    const std::string s = "Error " + std::to_string(a[2]);
    if (a[0] & 0x100) {  // FORMAT_MESSAGE_ALLOCATE_BUFFER
        wr32(a[4], rt::guest_strdup(s));
        return uint32_t(s.size());
    }
    return copy_out(a[4], a[5], s);
}

// ---- errors and exceptions ----
STDCALL(kernel32, GetLastError, 0) { return last_error(); }
STDCALL(kernel32, SetLastError, 1) {
    set_last_error(a[0]);
    return 0;
}
STDCALL(kernel32, SetUnhandledExceptionFilter, 1) {
    const uint32_t prev = g_exception_filter;
    g_exception_filter = a[0];
    return prev;
}
STDCALL(kernel32, UnhandledExceptionFilter, 1) { return 1; }  // EXCEPTION_EXECUTE_HANDLER

// ---- time ----
STDCALL(kernel32, GetTickCount, 0) {
    return uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
STDCALL(kernel32, QueryPerformanceFrequency, 1) {
    wr64(a[0], 10000000);
    return 1;
}
STDCALL(kernel32, QueryPerformanceCounter, 1) {
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    wr64(a[0], uint64_t(ns / 100));
    return 1;
}
STDCALL(kernel32, GetSystemTimeAsFileTime, 1) {
    wr64(a[0], now_filetime());
    return 0;
}
STDCALL(kernel32, GetSystemTime, 1) {
    systemtime_now(a[0], false);
    return 0;
}
STDCALL(kernel32, GetLocalTime, 1) {
    systemtime_now(a[0], true);
    return 0;
}
STDCALL(kernel32, FileTimeToLocalFileTime, 2) {
    wr64(a[1], rd64(a[0]));
    return 1;
}
STDCALL(kernel32, FileTimeToSystemTime, 2) {
    const uint64_t ft = rd64(a[0]);
    const std::time_t tt = std::time_t(ft / 10000000ull - 11644473600ull);
    std::tm t{};
    gmtime_r(&tt, &t);
    write_systemtime(a[1], t, int((ft / 10000) % 1000));
    return 1;
}
STDCALL(kernel32, GetTimeZoneInformation, 1) {
    std::memset(rt::host_ptr(a[0]), 0, 172);
    return 0;  // TIME_ZONE_ID_UNKNOWN
}

// ---- structured exceptions ----
STDCALL(kernel32, RaiseException, 4) {
    if (a[0] == 0x406D1388) return 0;  // MSVC SetThreadName: only meaningful to debuggers
    rt::raise_exception(c, a[0], a[1], a[2], a[3]);
    return c->eax;
}
STDCALL(kernel32, RtlUnwind, 4) {
    rt::rtl_unwind(c, a[0], a[2], a[3]);
    return a[3];
}
