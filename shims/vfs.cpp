#include "vfs.h"
#include "vfs_host_path.h"
#include "vfs_device_path.h"
#if defined(__SWITCH__)
#include <switch.h>
#include <sys/iosupport.h>
#include <reent.h>
#endif
#include <atomic>

#include <dirent.h>
#include <sys/stat.h>
#include <cerrno>
#include <filesystem>
#include <set>

#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "recomp/host.h"

namespace vfs {

namespace {

std::mutex g_mu;
std::mutex g_copy_mu; // Complete a first private copy before another opener sees it.
std::string g_data;
std::string g_saves;
constexpr const char* kSaveRelative = "/C/Users/Player/Documents/My Games/WRC4/savegame";
std::string g_cwd = kInstallDir;
std::unordered_map<std::string, std::vector<std::string>> g_dirs;  // host dir -> entries
std::unordered_map<std::string, std::string> g_overrides;          // lower-case "dir/file" -> host file

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char ch) { return std::tolower(ch); });
    return s;
}

bool iequals(const std::string& a, const std::string& b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) { return std::tolower(x) == std::tolower(y); });
}

std::vector<std::string> split(const std::string& p) {
    std::vector<std::string> out;
    std::string cur;
    for (char ch : p) {
        if (ch == '\\' || ch == '/') {
            if (!cur.empty()) out.push_back(cur);
            cur.clear();
        } else {
            cur += ch;
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

const std::vector<std::string>& listing(const std::string& dir) {
    auto it = g_dirs.find(dir);
    if (it != g_dirs.end()) return it->second;
    std::vector<std::string> names;
    if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d)) names.emplace_back(e->d_name);
        closedir(d);
    }
    return g_dirs[dir] = std::move(names);
}

std::string default_data_dir() {
    if (const char* e = std::getenv("WRC4_DATA_DIR")) return e;
    if (const char* h = std::getenv("HOME")) return std::string(h) + "/Library/Application Support/WRC4Recomp";
    return "./wrc4_data";
}

}  // namespace

void set_data_dir(const std::string& d) {
    std::lock_guard lk(g_mu);
    g_data = d;
    g_dirs.clear();
}

std::string data_dir() {
    std::lock_guard lk(g_mu);
    if (g_data.empty()) g_data = default_data_dir();
    return g_data;
}

void set_save_dir(const std::string& d) {
    std::lock_guard lk(g_mu);
    g_saves = d;
    while (g_saves.size() > 1 && g_saves.back() == '/') g_saves.pop_back();
    g_dirs.clear();
}

std::string save_dir() {
    std::lock_guard lk(g_mu);
    if (!g_saves.empty()) return g_saves;
    if (g_data.empty()) g_data = default_data_dir();
    return g_data + kSaveRelative;
}

namespace fs = std::filesystem;
#if defined(WRC4_TEST_DEVOPTAB)
extern bool test_sdmc_link_free();
#endif
std::string canonical_host_path(const std::string& value) {
    if(value.empty())return {};
#if defined(__SWITCH__) || defined(WRC4_TEST_DEVOPTAB)
    const auto normalized=device_path::canonical_sdmc(value);
    if(normalized.empty()){errno=EINVAL;return {};}
#if defined(WRC4_TEST_DEVOPTAB)
    if(!test_sdmc_link_free()){errno=ENOTSUP;return {};}
#else
    // SDK fs_dev.o: lstat aliases stat; symlink/readlink are absent; link is an
    // ENOSYS stub. Verify those capabilities on the actual mounted device too.
    const auto* ops=GetDeviceOpTab("sdmc:/");
    auto* filesystem=fsdevGetDeviceFileSystem("sdmc");
    if(!ops||!filesystem||!ops->stat_r||ops->lstat_r!=ops->stat_r||ops->symlink_r||ops->readlink_r){errno=ENOTSUP;return {};}
    if(ops->link_r){
        struct _reent state;_REENT_INIT_PTR(&state);
        // Existing mount root as both operands cannot create or replace a link.
        const int status=ops->link_r(&state,"sdmc:/","sdmc:/");
        const int error=state._errno;_reclaim_reent(&state);
        if(status!=-1||error!=ENOSYS){errno=ENOTSUP;return {};}
    }
    char translated[FS_MAX_PATH]{};FsFileSystem* actual=nullptr;
    if(fsdevTranslatePath(normalized.c_str(),&actual,translated)!=0||actual!=filesystem)return {};
    if(device_path::canonical_sdmc(std::string("sdmc:")+translated)!=normalized){errno=EINVAL;return {};}
#endif
    return normalized;
#else
    std::error_code ec;
    const auto result=fs::weakly_canonical(fs::absolute(value,ec),ec);
    return ec?std::string():result.generic_string();
#endif
}
bool host_path_inside(const std::string& path,const std::string& root) {
#if defined(__SWITCH__) || defined(WRC4_TEST_DEVOPTAB)
    return device_path::inside(path,root);
#else
    return !root.empty()&&(path==root||(path.size()>root.size()&&path.compare(0,root.size(),root)==0&&path[root.size()]=='/'));
#endif
}
namespace {
std::string canonical(const std::string& value){return canonical_host_path(value);}
bool inside(const std::string& path,const std::string& root){return host_path_inside(path,root);}
void denied(const char* reason,const std::string& path) {
#if defined(__SWITCH__) || defined(WRC4_TEST_DEVOPTAB)
    static std::atomic<unsigned> count{0};
    if(count.fetch_add(1)<8)rt::log("VFS: private path denied (%s): %s",reason,path.c_str());
#else
    (void)reason;(void)path;
#endif
}
}
bool is_data_path(const std::string& host) {
    const auto candidate=canonical(host),data=canonical(data_dir()),saves=canonical(save_dir()),game=canonical(rt::game_dir());
#if defined(__SWITCH__) || defined(WRC4_TEST_DEVOPTAB)
    if(game.empty()){denied("installation identity unavailable",host);return false;}
#endif
    if(candidate.empty()||data.empty()){denied("canonical path unavailable",host);return false;}
    if(inside(candidate,game)){denied("original installation",host);return false;}
    if(!inside(candidate,data)&&!inside(candidate,saves)){denied("outside private roots",host);return false;}
    std::lock_guard lk(g_mu);
    for(const auto& entry:g_overrides)if(inside(candidate,canonical(entry.second)))return false;
    return true;
}

std::string full_path(const std::string& in) {
    std::string p = in;
    if (p.rfind("\\\\?\\", 0) == 0) p = p.substr(4);
    std::string base;
    std::string rest;
    if (p.size() >= 2 && p[1] == ':') {
        base = std::string(1, char(std::toupper(static_cast<unsigned char>(p[0])))) + ":";
        rest = p.substr(2);
        if (rest.empty() || (rest[0] != '\\' && rest[0] != '/')) rest = cwd().substr(2) + "\\" + rest;  // drive-relative
    } else if (!p.empty() && (p[0] == '\\' || p[0] == '/')) {
        base = cwd().substr(0, 2);
        rest = p;
    } else {
        base = cwd().substr(0, 2);
        rest = cwd().substr(2) + "\\" + p;
    }
    std::vector<std::string> parts;
    for (const std::string& s : split(rest)) {
        if (s == ".") continue;
        if (s == "..") {
            if (!parts.empty()) parts.pop_back();
            continue;
        }
        parts.push_back(s);
    }
    std::string out = base;
    for (const std::string& s : parts) out += "\\" + s;
    if (parts.empty()) out += "\\";
    return out;
}

namespace {
struct Mapping {std::vector<std::string> parts;std::string root,overlay,relative,override_file;bool install=false;};
Mapping mapping(const std::string& win) {
    const std::string full=full_path(win);
    Mapping m;auto parts=split(full.substr(2));
    const auto install=split(std::string(kInstallDir).substr(2));
    size_t skip=0;
    m.install=full[0]=='C'&&parts.size()>=install.size()&&std::equal(install.begin(),install.end(),parts.begin(),iequals);
    if(m.install){m.root=rt::game_dir();m.overlay=data_dir()+"/install-overlay";skip=install.size();}
    else{
        m.root=data_dir()+"/"+full.substr(0,1);
        std::string saves;{std::lock_guard lk(g_mu);saves=g_saves;}
        const auto save_parts=split(std::string(kSaveRelative).substr(3));
        if(!saves.empty()&&full[0]=='C'&&parts.size()>=save_parts.size()&&std::equal(save_parts.begin(),save_parts.end(),parts.begin(),iequals)){
            m.root=saves;skip=save_parts.size();
        }
    }
    m.parts.assign(parts.begin()+skip,parts.end());
    for(const auto& part:m.parts)m.relative+=(m.relative.empty()?"":"/")+lower(part);
    if(m.install){std::lock_guard lk(g_mu);const auto i=g_overrides.find(m.relative);if(i!=g_overrides.end())m.override_file=i->second;}
    return m;
}
// Caller holds the case-cache mutex.
std::string resolve(const std::string& root,const std::vector<std::string>& parts) {
    std::string current=root;bool exists=true;
    for(auto name:parts){
        if(exists){const auto& entries=listing(current);auto i=std::find(entries.begin(),entries.end(),name);
            if(i==entries.end())i=std::find_if(entries.begin(),entries.end(),[&](const auto& e){return iequals(e,name);});
            if(i!=entries.end())name=*i;else exists=false;
        }
        current+="/"+name;
    }
    return current;
}
std::string resolved(const std::string& root,const std::vector<std::string>& parts) {std::lock_guard lk(g_mu);return resolve(root,parts);}
bool mutable_name(const std::string& relative) {
    const auto slash=relative.rfind('/'),dot=relative.rfind('.');
    if(dot==std::string::npos||(slash!=std::string::npos&&dot<slash))return true;
    const auto extension=relative.substr(dot);
    static const std::set<std::string> extensions={".ini",".cfg",".conf",".config",".log",".txt",".xml",".json",".tmp",".bak",".old"};
    return extensions.count(extension)!=0;
}
bool safe_target(const std::string& path) {
    if(!is_data_path(path)){errno=EACCES;return false;}
    struct stat st{};
    // Reject hard links as well as symlinks, including ones created externally.
    if(lstat(path.c_str(),&st)==0 &&
       ((!S_ISREG(st.st_mode)&&!S_ISDIR(st.st_mode)) || (S_ISREG(st.st_mode)&&st.st_nlink>1))){errno=EACCES;return false;}
    return true;
}
}
bool writable_host_path(const std::string& host) {return safe_target(host);}

std::string host_path(const std::string& win) {
    auto m=mapping(win);
    if(!m.override_file.empty())return m.override_file;
    if(m.install){const auto overlay=resolved(m.overlay,m.parts);struct stat st{};if(stat(overlay.c_str(),&st)==0)return overlay;}
    return resolved(m.root,m.parts);
}

bool prepare_write(const std::string& win,std::string& host,bool preserve,bool directory) {
    std::lock_guard copy_lock(g_copy_mu);
    const auto m=mapping(win);
    if(!m.override_file.empty()){errno=EACCES;return false;}
    const auto source=resolved(m.root,m.parts);
    struct stat original{};const bool original_exists=stat(source.c_str(),&original)==0;
    if(m.install){
        if(m.parts.empty()||(!directory&&!mutable_name(m.relative))){errno=EACCES;return false;}
        host=resolved(m.overlay,m.parts);
    }else host=source;
    if(!safe_target(host))return false;
    if(m.install&&original_exists&&!directory&&!S_ISREG(original.st_mode)){errno=EACCES;return false;}
    struct stat target{};
    if(stat(host.c_str(),&target)==0)return true;
    if(!m.install||!preserve||!original_exists||directory)return true;
    // Only ordinary small settings/logs are copied, never large game archives.
    if(original.st_size<0||uint64_t(original.st_size)>(8u<<20)){errno=EACCES;return false;}
    std::error_code ec;fs::create_directories(fs::path(host).parent_path(),ec);
    if(ec){errno=ec.value();return false;}
    if(!safe_target(host))return false;
    fs::copy_file(source,host,fs::copy_options::none,ec);
    if(ec&&ec!=std::errc::file_exists){errno=ec.value();return false;}
    invalidate(fs::path(host).parent_path().string());return true;
}

bool removable_path(const std::string& win,std::string& host) {
    const auto m=mapping(win);
    if(!m.override_file.empty()){errno=EACCES;return false;}
    if(m.install){
        struct stat st{};
        // Removing/renaming an original-backed file would require a persistent
        // whiteout. Reject it rather than revealing the original unexpectedly.
        if(m.parts.empty()||stat(resolved(m.root,m.parts).c_str(),&st)==0){errno=EACCES;return false;}
        host=resolved(m.overlay,m.parts);
    }else host=resolved(m.root,m.parts);
    return safe_target(host);
}

std::vector<std::string> directory_entries(const std::string& win) {
    const auto m=mapping(win);std::vector<std::string> result;std::set<std::string> seen;
    const auto append=[&](const std::string& path){if(DIR* d=opendir(path.c_str())){while(auto* e=readdir(d)){const std::string name=e->d_name;if(name=="."||name=="..")continue;if(seen.insert(lower(name)).second)result.push_back(name);}closedir(d);}};
    if(m.install)append(resolved(m.overlay,m.parts));
    append(resolved(m.root,m.parts));return result;
}

void set_override(const std::string& install_relative, const std::string& host_file) {
    std::lock_guard lk(g_mu);
    g_overrides[lower(install_relative)] = host_file;
}

void invalidate(const std::string& host_dir) {
    std::lock_guard lk(g_mu);
    // Parent creation can invalidate every cached missing ancestor, while
    // case-only renames may invalidate two branches. Keep this small cache
    // coherent rather than retaining paths resolved before the mutation.
    g_dirs.clear();
}

std::string cwd() {
    std::lock_guard lk(g_mu);
    return g_cwd;
}

bool set_cwd(const std::string& win) {
    const std::string f = full_path(win);
    struct stat st;
    if (stat(host_path(f).c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return false;
    std::lock_guard lk(g_mu);
    g_cwd = f;
    if (g_cwd.size() > 3 && g_cwd.back() == '\\') g_cwd.pop_back();
    return true;
}

}  // namespace vfs
