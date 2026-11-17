#include "shim.h"
#include "vfs.h"
#include "launcher/display_config.h"
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <unistd.h>
extern "C" {
const RecompFnEntry recomp_fn_table[]={{0,nullptr}};const uint32_t recomp_fn_count=0;
const RecompImport recomp_import_table[]={{0,nullptr,nullptr,0,nullptr}};const uint32_t recomp_import_count=0;
const RecompImageInfo recomp_image_info={};const RecompModule recomp_modules[]={{}};const uint32_t recomp_module_count=0;
}
namespace {std::filesystem::path root;}
namespace rt {std::string game_dir(){return (root/"game").string();}}
namespace {
constexpr const char* config="C:\\Users\\Player\\AppData\\Roaming\\Milestone\\WRC4\\Config.ini";
uint32_t wide(const char* value){const auto text=shim::to_utf16(value);auto p=rt::heap_alloc(uint32_t(text.size()*2+2),true);std::memcpy(rt::host_ptr(p),text.data(),text.size()*2);return p;}
std::string contents(const std::filesystem::path& p){std::ifstream file(p);return std::string((std::istreambuf_iterator<char>(file)),{});}
}
int main(){
 root=std::filesystem::temp_directory_path()/("wrc4-display-config-"+std::to_string(getpid()));std::filesystem::create_directories(root/"game");
 const std::string original="[Video Configuration]\nWidth=640\nHeight=480\nRefreshRate=60\n";
 {std::ofstream file(root/"game/Config.ini");file<<original;}
 vfs::set_data_dir((root/"data").string());assert(rt::mem_init());auto* cpu=rt::create_main_thread();
 const auto get=shim::resolve_export("kernel32.dll","GetPrivateProfileIntW",0);
 const auto path=wide(config),section=wide("Video Configuration"),width=wide("Width"),height=wide("Height"),refresh=wide("RefreshRate");
 auto read=[&](uint32_t key){return rt::invoke(cpu,get,{section,key,0,path},true);};
 auto initialize=[&]{cpu->eax=0xaabbccdd;cpu->ecx=0x11223344;cpu->edx=0x55667788;const auto stack=cpu->esp;
  shim::launcher::initialize_display_config(cpu);assert(cpu->eax==0xaabbccdd&&cpu->ecx==0x11223344&&cpu->edx==0x55667788&&cpu->esp==stack);};
 unsetenv("WRC4_RESOLUTION");initialize();assert(read(width)==1920&&read(height)==1080&&read(refresh)==60);
 const auto private_path=std::filesystem::path(vfs::host_path(config));assert(std::filesystem::is_regular_file(private_path));
 assert(contents(root/"game/Config.ini")==original);
 auto before=contents(private_path);initialize();assert(contents(private_path)==before); // Existing valid settings are stable.
 setenv("WRC4_RESOLUTION","1280x720@75",1);initialize();assert(read(width)==1280&&read(height)==720&&read(refresh)==75);
 unsetenv("WRC4_RESOLUTION");initialize();assert(read(width)==1280&&read(height)==720&&read(refresh)==75); // Persists after relaunch.
 for(const char* invalid:{"0x0","1920x","1920x1080junk","8193x1080","1920x1080@999","-1x1080","1920x1080@"}){
  setenv("WRC4_RESOLUTION",invalid,1);initialize();assert(read(width)==1280&&read(height)==720&&read(refresh)==75);
 }
 // Repair malformed private values without changing unrelated settings.
 {std::ofstream file(private_path);file<<"[Video Configuration]\nWidth=0\nHeight=1080\nRefreshRate=0\nVSync=0\n";}
 unsetenv("WRC4_RESOLUTION");initialize();assert(read(width)==1920&&read(height)==1080&&read(refresh)==60);assert(contents(private_path).find("VSync=0")!=std::string::npos);
 // Private destinations linked back to owned game files are not writable.
 std::filesystem::remove(private_path);std::filesystem::create_hard_link(root/"game/Config.ini",private_path);
 setenv("WRC4_RESOLUTION","2560x1440",1);initialize();assert(contents(root/"game/Config.ini")==original);
 std::filesystem::remove(private_path);std::filesystem::create_symlink(root/"game/Config.ini",private_path);initialize();assert(contents(root/"game/Config.ini")==original);
 // Even a misconfigured data root inside the game directory cannot create settings there.
 vfs::set_data_dir((root/"game/unsafe-data").string());initialize();assert(!std::filesystem::exists(root/"game/unsafe-data"));
 unsetenv("WRC4_RESOLUTION");std::filesystem::remove_all(root);
 std::puts("Launcher display config passed: original INI getters, 1080p60 default, persistence/override/invalid values, CPU ABI, original-file and link protection");
}
