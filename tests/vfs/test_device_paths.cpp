#include "shims/shim.h"
#include "shims/vfs.h"
#include "shims/vfs_host_path.h"
#include "shims/vfs_device_path.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <unistd.h>
namespace fs=std::filesystem;
namespace { std::string game="sdmc:/switch/wrc4/WRC 4";bool link_free=true;uint32_t teb; }
namespace vfs {bool test_sdmc_link_free(){return link_free;}}
namespace rt {
std::string game_dir(){return game;}uint32_t current_teb(){return teb;}uint32_t current_thread_id(){return 1;}
void log(const char*,...){}[[noreturn]]void fatal(const char*,...){std::abort();}
}
extern "C" {
const RecompImageInfo recomp_image_info={"",0x400000,0x4000,0,0,0,0,0,0};
const RecompModule recomp_modules[]={{"synthetic.exe",&recomp_image_info,nullptr,0,nullptr,0,nullptr,0}};
const uint32_t recomp_module_count=1;
void recomp_resume_at(uint32_t){std::abort();}
}
uint32_t str(const char* s){return rt::guest_strdup(s);}
std::string read(const fs::path& p){std::ifstream f(p);return {std::istreambuf_iterator<char>(f),{}};}
int main(){
 using vfs::device_path::canonical_sdmc;
 assert(canonical_sdmc("SDMC:/Switch/WRC4/C/../C/AppData")=="sdmc:/switch/wrc4/c/appdata");
 assert(canonical_sdmc("sdmc:/a//./b/../c/")=="sdmc:/a/c");
 assert(canonical_sdmc("sdmc:/")=="sdmc:/");
 for(const char* bad:{"romfs:/switch/wrc4","sdmc:relative","sdmc:/../escape","sdmc:/x/sdmc:/y","sdmc:/x/dir.","sdmc:/x/dir ","C:/x","sdmc:/x/\xC3\xA9"})assert(canonical_sdmc(bad).empty());
 const auto previous=fs::current_path();char pattern[]="/tmp/wrc4-device-vfs-XXXXXX";const fs::path root=mkdtemp(pattern);fs::current_path(root);
 fs::create_directories(game);std::ofstream(game+"/Profile.ini")<<"[Video]\nWidth=640\n";
 fs::create_directories("sdmc:/switch/wrc4");vfs::set_data_dir("sdmc:/switch/wrc4");
 assert(vfs::is_data_path("SDMC:/SWITCH/WRC4/C/Users/Player/AppData/Local"));
 assert(!vfs::is_data_path("sdmc:/switch/wrc4/WrC 4/new.log"));
 assert(!vfs::is_data_path("sdmc:/switch/wrc4/c/../WRC 4/new.log"));
 assert(!vfs::is_data_path("sdmc:/switch/wrc4-other/new.log"));
 assert(!vfs::is_data_path("romfs:/switch/wrc4/C/new.log"));
 std::string host;
 assert(vfs::prepare_write("C:/Users/Player/AppData/Local/new.log",host));
 fs::create_directories(fs::path(host).parent_path());std::ofstream(host)<<"private";assert(read(host)=="private");
 assert(rt::mem_init());teb=rt::vm_alloc(0,4096,true);X86 cpu{};cpu.esp=rt::vm_alloc(0,0x10000,true)+0xF000;
 const auto fn=shim::resolve_export("kernel32","WritePrivateProfileStringA",0);assert(fn);
 assert(rt::invoke(&cpu,fn,{str("Video"),str("Width"),str("1280"),str("C:/Users/Player/AppData/Roaming/Milestone/WRC4/Config.ini")},true));
 assert(fs::exists("sdmc:/switch/wrc4/C/Users/Player/AppData/Roaming/Milestone/WRC4/Config.ini"));
 assert(rt::invoke(&cpu,fn,{str("Video"),str("Width"),str("1920"),str("C:/WRC4/Profile.ini")},true));
 assert(read(game+"/Profile.ini")=="[Video]\nWidth=640\n");assert(fs::exists("sdmc:/switch/wrc4/ini/profile.ini"));
 vfs::set_override("protected.log","sdmc:/switch/wrc4/protected.log");assert(!vfs::writable_host_path("SDMC:/switch/wrc4/PROTECTED.LOG"));
 link_free=false;assert(!vfs::is_data_path("sdmc:/switch/wrc4/C/private.log"));link_free=true;
 fs::current_path(previous);fs::remove_all(root);std::puts("PASS: devoptab mount identity, private profiles, mixed-case boundaries, traversal, unsupported mounts/link capabilities");
}
