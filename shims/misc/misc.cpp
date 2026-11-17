// advapi32, shell32, shlwapi, version, ole32, oleaut32, imagehlp, crypt32,
// wintrust, winmm: the small DLLs.
#include <sys/stat.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <memory>
#include <cstdlib>
#include <map>
#include <mutex>
#include <vector>

#include "../shim.h"
#include "../vfs.h"
#include "../video/directshow.h"
#include "../audio/native_audio.h"
#include "../msxml/msxml.h"

using namespace shim;

namespace {

// ---- registry: in-memory, per run (the game only probes optional keys) ----
struct Key {
    std::string path;
    std::map<std::string, std::vector<uint8_t>> values;
    std::map<std::string, uint32_t> types;
};
std::mutex g_reg_mu;
std::map<std::string, Key> g_keys;          // lower-case full path -> key
std::map<uint32_t, std::string> g_open;     // HKEY -> path
uint32_t g_next_key = 0x1100;

bool reg_trace() {
    static const bool on = std::getenv("WRC4_LOG_REG") != nullptr;
    return on;
}

std::string root_name(uint32_t hkey) {
    switch (hkey) {
        case 0x80000000: return "hkcr";
        case 0x80000001: return "hkcu";
        case 0x80000002: return "hklm";
        case 0x80000003: return "hku";
        default: {
            auto it = g_open.find(hkey);
            return it == g_open.end() ? "" : it->second;
        }
    }
}

std::string lower(std::string s) {
    for (char& ch : s) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

std::string ansi_utf8(const char* text) {
    std::string result;
    if (text) for (const unsigned char* p = reinterpret_cast<const unsigned char*>(text); *p; ++p) {
        if (*p < 0x80) result += char(*p);
        else { result += char(0xC0 | (*p >> 6)); result += char(0x80 | (*p & 0x3F)); }
    }
    return result;
}

uint32_t open_key(uint32_t parent, const char* sub, uint32_t out, bool create, uint32_t disposition = 0) {
    if (!out) return ERROR_INVALID_PARAMETER;
    std::lock_guard lk(g_reg_mu);
    const std::string base = root_name(parent);
    if (base.empty()) return ERROR_INVALID_HANDLE;
    if (parent >= 0x80000000 && parent <= 0x80000003) g_keys.try_emplace(base, Key{base,{},{}});
    const std::string path = lower(sub && *sub ? base + "\\" + sub : base);
    const bool existed = g_keys.count(path) != 0;
    if (!existed) {
        if (!create) return ERROR_FILE_NOT_FOUND;
        // RegCreateKeyEx creates missing intermediate subkeys too.
        for (size_t pos = path.find('\\'); ; pos = path.find('\\', pos + 1)) {
            const std::string name = pos == std::string::npos ? path : path.substr(0,pos);
            g_keys.try_emplace(name, Key{name,{},{}});
            if (pos == std::string::npos) break;
        }
    }
    const uint32_t handle = g_next_key += 4;
    g_open[handle] = path; wr32(out, handle);
    if (disposition) wr32(disposition, existed ? 2 : 1);
    return ERROR_SUCCESS;
}

bool registry_span(uint32_t pointer,uint64_t bytes) {
    if(!pointer || uint64_t(pointer)+bytes>(uint64_t(1)<<32))return false;
    for(uint64_t at=pointer,end=uint64_t(pointer)+bytes;at<end;) {
        const auto region=rt::vm_query(uint32_t(at));const uint64_t next=uint64_t(region.base)+region.size;
        if(region.free || !region.committed || next<=at)return false;at=std::min(next,end);
    }
    return true;
}
uint32_t open_legacy_key(uint32_t parent,uint32_t name,uint32_t output,bool wide) {
    if(!registry_span(output,4))return ERROR_INVALID_PARAMETER;
    std::string sub;
    if(name) {
        const uint32_t stride=wide?2:1;bool terminated=false;
        for(uint32_t i=0;i<32768;++i) {
            const uint64_t at=uint64_t(name)+uint64_t(i)*stride;
            if(at>0xFFFFFFFF || !registry_span(uint32_t(at),stride))return ERROR_INVALID_PARAMETER;
            if((wide?rd16(uint32_t(at)):rd8(uint32_t(at)))==0) {
                if(wide)sub=from_utf16(name,int(i));
                else {const std::string bounded(rt::host_str(name),i);sub=ansi_utf8(bounded.c_str());}
                terminated=true;break;
            }
        }
        if(!terminated)return ERROR_INVALID_PARAMETER;
    }
    // Unlike the Ex helper's ordinary subkey-open path, the legacy API must
    // return the exact input handle for a NULL or empty subkey.
    if(sub.empty()) {
        std::lock_guard lock(g_reg_mu);if(root_name(parent).empty())return ERROR_INVALID_HANDLE;
        wr32(output,parent);return ERROR_SUCCESS;
    }
    return open_key(parent,sub.c_str(),output,false);
}

bool registry_string(uint32_t type) { return type == 1 || type == 2 || type == 7; }
// Registry string bytes are stored as UTF-16LE, including exactly the supplied
// null terminators. ANSI queries convert back to the shim's Latin-1 ACP.
uint32_t reg_query(const Args& a, bool wide) {
    if (a[2] || (a[4] && !a[5])) return ERROR_INVALID_PARAMETER;
    const std::string name = lower(a[1] ? (wide ? from_utf16(a[1]) : ansi_utf8(a.str(1))) : "");
    std::lock_guard lk(g_reg_mu);
    const std::string root = root_name(a[0]);
    if (root.empty()) return ERROR_INVALID_HANDLE;
    const auto key = g_keys.find(root);
    if (key == g_keys.end()) return ERROR_FILE_NOT_FOUND;
    const auto value = key->second.values.find(name);
    if (value == key->second.values.end()) return ERROR_FILE_NOT_FOUND;
    const uint32_t type = key->second.types.at(name);
    std::vector<uint8_t> data = value->second;
    if (!wide && registry_string(type)) {
        std::vector<uint8_t> ansi;
        for (size_t i = 0; i + 1 < data.size(); i += 2) {
            const uint16_t unit = uint16_t(data[i]) | uint16_t(data[i+1]) << 8;
            ansi.push_back(unit <= 255 ? uint8_t(unit) : '?');
            if (unit >= 0xD800 && unit <= 0xDBFF && i + 3 < data.size()) {
                const uint16_t next = uint16_t(data[i+2]) | uint16_t(data[i+3]) << 8;
                if (next >= 0xDC00 && next <= 0xDFFF) i += 2;
            }
        }
        data = std::move(ansi);
    }
    if (a[3]) wr32(a[3], type);
    if (!a[5]) return ERROR_SUCCESS;
    const uint32_t capacity = rd32(a[5]); wr32(a[5], uint32_t(data.size()));
    if (!a[4]) return ERROR_SUCCESS;
    if (capacity < data.size()) return ERROR_MORE_DATA;
    if (!data.empty()) std::memcpy(rt::host_ptr(a[4]), data.data(), data.size());
    return ERROR_SUCCESS;
}
uint32_t reg_set(const Args& a, bool wide) {
    if (a[2] || (a[5] && !a[4]) || (wide && registry_string(a[3]) && (a[5]&1))) return ERROR_INVALID_PARAMETER;
    const std::string name = lower(a[1] ? (wide ? from_utf16(a[1]) : ansi_utf8(a.str(1))) : "");
    std::lock_guard lk(g_reg_mu);
    const auto key = g_keys.find(root_name(a[0]));
    if (key == g_keys.end()) return ERROR_INVALID_HANDLE;
    std::vector<uint8_t> data;
    if (!wide && registry_string(a[3])) {
        data.reserve(uint64_t(a[5])*2);
        for (uint32_t i=0;i<a[5];++i) { data.push_back(rd8(a[4]+i)); data.push_back(0); }
    } else if (a[5]) data.assign(rt::host_ptr(a[4]), rt::host_ptr(a[4])+a[5]);
    key->second.values[name] = std::move(data); key->second.types[name] = a[3];
    return ERROR_SUCCESS;
}
uint32_t reg_delete_value(uint32_t handle, const std::string& name) {
    std::lock_guard lk(g_reg_mu);
    const auto key = g_keys.find(root_name(handle));
    if (key == g_keys.end()) return ERROR_INVALID_HANDLE;
    const auto normalized = lower(name);
    if (!key->second.values.erase(normalized)) return ERROR_FILE_NOT_FOUND;
    key->second.types.erase(normalized); return ERROR_SUCCESS;
}

constexpr uint32_t CSIDL_COMMON_DOCUMENTS = 0x2E, CSIDL_PERSONAL = 0x05, CSIDL_APPDATA = 0x1A, CSIDL_LOCAL_APPDATA = 0x1C,
                   CSIDL_COMMON_APPDATA = 0x23, CSIDL_PROFILE = 0x28;

std::string folder_path(uint32_t csidl) {
    switch (csidl & 0xFF) {
        case CSIDL_PERSONAL: return "C:\\Users\\Player\\Documents";
        case CSIDL_APPDATA: return "C:\\Users\\Player\\AppData\\Roaming";
        case CSIDL_LOCAL_APPDATA: return "C:\\Users\\Player\\AppData\\Local";
        case CSIDL_COMMON_APPDATA: return "C:\\ProgramData";
        case CSIDL_PROFILE: return "C:\\Users\\Player";
        case CSIDL_COMMON_DOCUMENTS: return "C:\\Users\\Public\\Documents";
        default: return "";
    }
}

uint32_t directory_error(const std::error_code& error) {
    if (!error) return ERROR_SUCCESS;
    if (error == std::errc::permission_denied || error == std::errc::read_only_file_system) return ERROR_ACCESS_DENIED;
    if (error == std::errc::no_such_file_or_directory || error == std::errc::not_a_directory) return ERROR_PATH_NOT_FOUND;
    if (error == std::errc::file_exists) return ERROR_ALREADY_EXISTS;
    return ERROR_INVALID_PARAMETER;
}
uint32_t shell_directory(const std::string& win) {
    const std::string host = vfs::host_path(win);
    if (!vfs::is_data_path(host)) return ERROR_ACCESS_DENIED;
    std::error_code error;
    const bool created = std::filesystem::create_directories(host,error);
    if (error) return directory_error(error);
    vfs::invalidate(std::filesystem::path(host).parent_path().string());
    return created ? ERROR_SUCCESS : ERROR_ALREADY_EXISTS;
}
uint32_t shell_folder(uint32_t csidl, uint32_t output, bool wide, const std::string& sub = "") {
    if (!output) return 0x80070057;
    std::string path = folder_path(csidl);
    if (path.empty()) return 0x80070057;
    if (!sub.empty()) {
        if (sub.front() == '\\' || sub.front() == '/' || sub.find(':') != std::string::npos) return 0x80070057;
        const std::string combined = vfs::full_path(path + "\\" + sub);
        if (combined.compare(0,path.size()+1,path+"\\") != 0) return 0x80070057;
        path = combined;
    }
    if ((wide ? to_utf16(path).size() : path.size()) >= 260) return 0x8007007A;
    const uint32_t result = shell_directory(path);
    if (result != ERROR_SUCCESS && result != ERROR_ALREADY_EXISTS) return 0x80070000 | result;
    if (wide) copy_out_w(output,260,path); else copy_out(output,260,path);
    return 0;
}

thread_local uint32_t g_com_count = 0;
thread_local uint32_t g_com_model = 0;
uint32_t initialize_com(uint32_t reserved, uint32_t flags) {
    if (reserved || (flags & ~0xEu)) return 0x80070057;
    const uint32_t model = flags & 2;
    if (g_com_count && g_com_model != model) return 0x80010106; // RPC_E_CHANGED_MODE
    const uint32_t result = g_com_count ? 1 : 0;
    ++g_com_count; g_com_model = model; return result;
}

}  // namespace

// ---- advapi32 ----
STDCALL(advapi32, RegOpenKeyA, 3) {return open_legacy_key(a[0],a[1],a[2],false);}
STDCALL(advapi32, RegOpenKeyW, 3) {return open_legacy_key(a[0],a[1],a[2],true);}
STDCALL(advapi32, RegOpenKeyExA, 5) { const auto sub=ansi_utf8(a.str(1));return a[2] ? ERROR_INVALID_PARAMETER : open_key(a[0], sub.c_str(), a[4], false); }
STDCALL(advapi32, RegOpenKeyExW, 5) { const auto sub = from_utf16(a[1]); return a[2] ? ERROR_INVALID_PARAMETER : open_key(a[0], sub.c_str(), a[4], false); }
STDCALL(advapi32, RegCreateKeyExA, 9) { const auto sub=ansi_utf8(a.str(1));return a[2] ? ERROR_INVALID_PARAMETER : open_key(a[0], sub.c_str(), a[7], true, a[8]); }
STDCALL(advapi32, RegCreateKeyExW, 9) { const auto sub = from_utf16(a[1]); return a[2] ? ERROR_INVALID_PARAMETER : open_key(a[0], sub.c_str(), a[7], true, a[8]); }
STDCALL(advapi32, RegCloseKey, 1) {
    std::lock_guard lk(g_reg_mu);
    if (a[0] >= 0x80000000 && a[0] <= 0x80000003) return ERROR_SUCCESS;
    return g_open.erase(a[0]) ? ERROR_SUCCESS : ERROR_INVALID_HANDLE;
}
STDCALL(advapi32, RegQueryValueExA, 6) { return reg_query(a,false); }
STDCALL(advapi32, RegQueryValueExW, 6) { return reg_query(a,true); }
STDCALL(advapi32, RegSetValueExA, 6) { return reg_set(a,false); }
STDCALL(advapi32, RegSetValueExW, 6) { return reg_set(a,true); }
STDCALL(advapi32, RegDeleteValueA, 2) { return reg_delete_value(a[0],ansi_utf8(a.str(1))); }
STDCALL(advapi32, RegDeleteValueW, 2) { return reg_delete_value(a[0],from_utf16(a[1])); }
STDCALL(advapi32, RegEnumKeyA, 4) { return ERROR_NO_MORE_ITEMS; }
STDCALL(advapi32, GetUserNameA, 2) {
    const uint32_t n = copy_out(a[0], rd32(a[1]), "Player");
    wr32(a[1], n + 1);
    return 1;
}

// ---- shell32 ----
STDCALL(shell32, SHGetFolderPathA, 5) { return shell_folder(a[1],a[4],false); }
STDCALL(shell32, SHGetFolderPathW, 5) { return shell_folder(a[1],a[4],true); }
STDCALL(shell32, SHGetFolderPathAndSubDirA, 6) { return shell_folder(a[1],a[5],false,a[4]?a.str(4):""); }
STDCALL(shell32, SHGetFolderPathAndSubDirW, 6) { return shell_folder(a[1],a[5],true,from_utf16(a[4])); }
STDCALL(shell32, SHCreateDirectoryExA, 3) { return !a[1] ? ERROR_INVALID_PARAMETER : a[2] ? ERROR_NOT_SUPPORTED : shell_directory(a.str(1)); }
STDCALL(shell32, SHCreateDirectoryExW, 3) { return !a[1] ? ERROR_INVALID_PARAMETER : a[2] ? ERROR_NOT_SUPPORTED : shell_directory(from_utf16(a[1])); }
STDCALL(shell32, ExtractIconW, 3) { set_last_error(ERROR_NOT_SUPPORTED); return 0; }
STDCALL(shell32, ShellExecuteA, 6) {
    rt::log("ShellExecuteA(%s, %s) ignored", a.str(1) ? a.str(1) : "", a.str(2) ? a.str(2) : "");
    return 2;  // SE_ERR_FNF
}
STDCALL(shell32, CommandLineToArgvW, 2) {
    // One argument: the executable path.
    const std::string exe = std::string(vfs::kInstallDir) + "\\WRC4.exe";
    const uint32_t block = rt::heap_alloc(uint32_t(8 + (exe.size() + 1) * 2), true);
    wr32(block, block + 8);
    wr32(block + 4, 0);
    copy_out_w(block + 8, uint32_t(exe.size() + 1), exe);
    if (a[1]) wr32(a[1], 1);
    return block;
}

// ---- shlwapi ----
STDCALL(shlwapi, PathRemoveFileSpecA, 1) {
    std::string s = a.str(0);
    const size_t p = s.find_last_of("\\/");
    if (p == std::string::npos) return 0;
    wr8(a[0] + uint32_t(p == 2 && s[1] == ':' ? 3 : p), 0);
    return 1;
}
STDCALL(shlwapi, PathStripPathW, 1) {
    const std::string s = from_utf16(a[0]);
    const size_t p = s.find_last_of("\\/");
    if (p != std::string::npos) copy_out_w(a[0], uint32_t(s.size() + 1), s.substr(p + 1));
    return 0;
}
STDCALL(shlwapi, StrStrIA, 2) {
    const char* hay = a.str(0);
    const char* needle = a.str(1);
    const size_t n = std::strlen(needle);
    for (const char* p = hay; *p; ++p)
        if (strncasecmp(p, needle, n) == 0) return a[0] + uint32_t(p - hay);
    return 0;
}

STDCALL(shlwapi, PathAppendA, 2) {
    if(!a[0] || !a[1]){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
    std::string path=a.str(0),more=a.str(1);
    while(!more.empty() && (more.front()=='\\' || more.front()=='/'))more.erase(0,1);
    if(!path.empty() && path.back()!='\\' && path.back()!='/')path+='\\';
    path+=more;
    if(path.size()>=260){set_last_error(ERROR_INSUFFICIENT_BUFFER);return 0;}
    copy_out(a[0],260,path);return 1;
}
STDCALL(shlwapi, PathQuoteSpacesW, 1) {
    if(!a[0])return 0;const auto path=from_utf16(a[0]);
    if(path.find(' ')==std::string::npos || (!path.empty() && path.front()=='"'))return 0;
    if(to_utf16(path).size()+3>260){set_last_error(ERROR_INSUFFICIENT_BUFFER);return 0;}
    copy_out_w(a[0],260,"\""+path+"\"");return 0;
}

// ---- ole32 / oleaut32 ----
STDCALL(ole32, CoInitialize, 1) { return initialize_com(a[0],2); }
STDCALL(ole32, CoInitializeEx, 2) { return initialize_com(a[0],a[1]); }
STDCALL(ole32, OleInitialize, 1) { return initialize_com(a[0],2); }
STDCALL(ole32, CoUninitialize, 0) { if(g_com_count)--g_com_count;return 0; }
STDCALL(ole32, OleUninitialize, 0) { if(g_com_count)--g_com_count;return 0; }
STDCALL(ole32, CoTaskMemAlloc, 1) { return a[0]>0x7FFFFFF0u ? 0 : rt::heap_alloc(a[0]); }
STDCALL(ole32, CoTaskMemRealloc, 2) { if(!a[1]){rt::heap_free(a[0]);return 0;}return a[1]>0x7FFFFFF0u ? 0 : rt::heap_realloc(a[0],a[1]); }
STDCALL(ole32, CoTaskMemFree, 1) { rt::heap_free(a[0]);return 0; }
STDCALL(ole32, CoFreeUnusedLibraries, 0) { return 0; } // Registered guest modules have process lifetime.
STDCALL(ole32, CoCreateInstance, 5) {
    uint32_t result;
    if (directshow::create_instance(c, a, result)) return result;
    if (audio::create_instance(c, a, result)) return result;
    result = msxml_create_instance(a[0], a[1], a[2], a[3], a[4]);
    if (result != 0x80040154) return result;
    if (a[4]) wr32(a[4], 0);
    return 0x80040154;  // REGDB_E_CLASSNOTREG for an unregistered class.
}
STDCALL(ole32, CoSetProxyBlanket, 8) { return 0x80004001; }
// Optional Windows Media recording is unavailable; never return an invalid COM object.
STDCALL(wmvcore, WMCreateWriter, 2) { if(!a[1])return 0x80070057;wr32(a[1],0);return a[0]?0x80070057:0x80004001; }
STDCALL(wmvcore, WMCreateProfileManager, 1) { if(!a[0])return 0x80070057;wr32(a[0],0);return 0x80004001; }

// ---- imagehlp / crypt32 / wintrust: the game checks its own signature ----
STDCALL(imagehlp, SymInitialize, 3) { return 1; }
STDCALL(imagehlp, SymSetOptions, 1) { return a[0]; }
STDCALL(imagehlp, SymFromAddr, 4) { return 0; }
STDCALL(imagehlp, ImageEnumerateCertificates, 5) {
    if (a[2]) wr32(a[2], 0);
    return 1;
}
STDCALL(imagehlp, ImageGetCertificateHeader, 3) { return 0; }
STDCALL(imagehlp, ImageGetCertificateData, 4) { return 0; }
STDCALL(wintrust, WinVerifyTrust, 3) { return 0; }  // trusted
STDCALL(crypt32, CryptVerifyMessageSignature, 7) { return 0; }
STDCALL(crypt32, CertGetNameStringA, 6) { return copy_out(a[4], a[5], "Codemasters Software Company Limited") + 1; }
STDCALL(crypt32, CertFreeCertificateContext, 1) { return 1; }

// ---- winmm ----
STDCALL(winmm, timeGetTime, 0) {
    return uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

namespace {
// Host condition-variable deadlines already provide millisecond timer service.
// Requested periods are balanced per process; no host-wide clock is changed.
constexpr uint32_t kTimerMin = 1, kTimerMax = 1000000, kTimerCannotDo = 97;
std::mutex g_timer_mu;
std::map<uint32_t,uint32_t> g_timer_periods;
struct MultimediaTimer {
    uint32_t id, delay, procedure, user, flags;
    uint32_t worker = 0;
    std::mutex mutex;
    std::condition_variable changed;
    bool cancelled = false, finished = false;
};
std::map<uint32_t,std::shared_ptr<MultimediaTimer>> g_timers;
std::atomic<uint32_t> g_timer_id{1};
void multimedia_timer_worker(X86* cpu) {
    const uint32_t id = rd32(cpu->esp + 4);
    std::shared_ptr<MultimediaTimer> timer;
    { std::lock_guard lk(g_timer_mu); const auto it = g_timers.find(id); if(it!=g_timers.end())timer=it->second; }
    if (timer) {
        std::unique_lock lk(timer->mutex);
        timer->worker = rt::current_thread_id();
        auto due = std::chrono::steady_clock::now() + std::chrono::milliseconds(timer->delay);
        while (!timer->cancelled) {
            if (timer->changed.wait_until(lk,due,[&]{return timer->cancelled;})) break;
            lk.unlock();
            if (timer->flags & 0x10) set_event(timer->procedure);
            else callback(cpu,timer->procedure,{timer->id,0,timer->user,0,0});
            lk.lock();
            if (!(timer->flags & 1)) break;
            due += std::chrono::milliseconds(timer->delay);
            // Do not replay an unbounded burst after suspension/backgrounding.
            if (due < std::chrono::steady_clock::now()) due = std::chrono::steady_clock::now() + std::chrono::milliseconds(timer->delay);
        }
    }
    cpu->eax = 0;
    cpu->esp += 8; // The runtime thread entry is stdcall(entry_parameter).
}
}
STDCALL(winmm, timeGetDevCaps, 2) {
    if (!a[0] || a[1] < 8) return kTimerCannotDo;
    wr32(a[0],kTimerMin);wr32(a[0]+4,kTimerMax);return 0;
}
STDCALL(winmm, timeBeginPeriod, 1) {
    if (a[0] < kTimerMin || a[0] > kTimerMax) return kTimerCannotDo;
    std::lock_guard lk(g_timer_mu);++g_timer_periods[a[0]];return 0;
}
STDCALL(winmm, timeEndPeriod, 1) {
    std::lock_guard lk(g_timer_mu);const auto it=g_timer_periods.find(a[0]);
    if(it==g_timer_periods.end())return kTimerCannotDo;
    if(!--it->second)g_timer_periods.erase(it);return 0;
}
STDCALL(winmm, timeSetEvent, 5) {
    // Function callbacks and event-set callbacks are supported. PulseEvent has
    // no safe host equivalent and unsupported callback flags fail explicitly.
    if(a[0]<kTimerMin || a[0]>kTimerMax || a[1]>kTimerMax || !a[2] || (a[4]&~0x111u))return 0;
    if(a[4]&0x10){const auto event=handle_get(a[2]);if(!event || event->kind!=Kind::Event)return 0;}
    else if(!rt::lookup(a[2]))return 0;
    auto timer=std::make_shared<MultimediaTimer>();
    timer->id=g_timer_id.fetch_add(1);timer->delay=a[0];timer->procedure=a[2];timer->user=a[3];timer->flags=a[4];
    {std::lock_guard lk(g_timer_mu);g_timers[timer->id]=timer;}
    static const uint32_t entry=rt::alloc_thunk(multimedia_timer_worker);
    rt::start_thread(entry,timer->id,0,false,[timer](uint32_t){
        {std::lock_guard lk(timer->mutex);timer->finished=true;timer->changed.notify_all();}
        std::lock_guard lk(g_timer_mu);const auto it=g_timers.find(timer->id);
        if(it!=g_timers.end() && it->second==timer)g_timers.erase(it);
    });
    return timer->id;
}
STDCALL(winmm, timeKillEvent, 1) {
    std::shared_ptr<MultimediaTimer> timer;
    {std::lock_guard lk(g_timer_mu);const auto it=g_timers.find(a[0]);if(it==g_timers.end())return kTimerCannotDo;timer=it->second;g_timers.erase(it);}
    std::unique_lock lk(timer->mutex);timer->cancelled=true;timer->changed.notify_all();
    if((timer->flags&0x100) && timer->worker!=rt::current_thread_id())timer->changed.wait(lk,[&]{return timer->finished;});
    return 0;
}

// ---- psapi: the process list contains only the game itself ----
STDCALL(psapi, EnumProcesses, 3) {  // (pids, cb, *needed)
    if (a[1] >= 4 && a[0]) wr32(a[0], 0x10);
    if (a[2]) wr32(a[2], 4);
    return 1;
}
STDCALL(psapi, EnumProcessModules, 4) {  // (process, modules, cb, *needed)
    if (a[2] >= 4 && a[1]) wr32(a[1], recomp_image_info.image_base);
    if (a[3]) wr32(a[3], 4);
    return 1;
}
STDCALL(psapi, GetModuleBaseNameA, 4) { return copy_out(a[2], a[3], "WRC4.exe"); }  // (process, module, name, size)
STDCALL(psapi, GetProcessMemoryInfo, 3) {  // (process, PROCESS_MEMORY_COUNTERS*, cb)
    if (a[1] && a[2] >= 40) {
        std::memset(rt::host_ptr(a[1]), 0, a[2]);
        wr32(a[1], a[2]);
        wr32(a[1] + 12, 512u << 20);  // WorkingSetSize
    }
    return 1;
}
