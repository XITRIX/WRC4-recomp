// Production shell/file/VFS shims; every deletion target is a synthetic /tmp
// fixture. The original game installation is never a test fixture or target.
#include "shims/shim.h"
#include "shims/vfs.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
namespace fs=std::filesystem;
namespace {fs::path root,game,data;uint32_t teb;X86 cpu;uint32_t saved_esp;}
extern "C" {
const RecompImageInfo recomp_image_info={"",0x400000,0x4000,0,0,0,0,0,0};
const RecompModule recomp_modules[]={{"test.exe",&recomp_image_info,nullptr,0,nullptr,0,nullptr,0}};
const uint32_t recomp_module_count=1;void recomp_resume_at(uint32_t){std::abort();}
}
namespace rt {
std::string game_dir(){return game.string();}uint32_t current_teb(){return teb;}uint32_t current_thread_id(){return 1;}
void log(const char*,...){}[[noreturn]]void fatal(const char*,...){std::abort();}
}
namespace shim {bool set_event(uint32_t){return false;}}
namespace {
const std::string temp_win="C:\\Users\\Player\\AppData\\Local\\Temp\\";
uint32_t call(const char* dll,const char* name,std::initializer_list<uint32_t> args){const auto fn=rt::lookup(shim::resolve_export(dll,name,0));assert(fn);for(auto it=std::rbegin(args);it!=std::rend(args);++it)push32(&cpu,*it);push32(&cpu,rt::kReturnSentinel);fn(&cpu);assert(cpu.esp==saved_esp);return cpu.eax;}
void put(const fs::path& file,const std::string& text="fixture"){fs::create_directories(file.parent_path());std::ofstream out(file);out<<text;assert(out.good());}
std::string contents(const fs::path& file){std::ifstream in(file);return {std::istreambuf_iterator<char>(in),{}};}
uint32_t strings(const std::vector<std::string>& names,bool wide){std::string packed;for(const auto& name:names){packed+=name;packed+='\0';}packed+='\0';if(!wide){auto p=rt::heap_alloc(uint32_t(packed.size()),false);std::memcpy(rt::host_ptr(p),packed.data(),packed.size());return p;}const auto w=shim::to_utf16(packed);auto p=rt::heap_alloc(uint32_t(w.size()*2),false);std::memcpy(rt::host_ptr(p),w.data(),w.size()*2);return p;}
uint32_t operate(uint32_t op,const std::vector<std::string>& names,bool wide=false,uint16_t flags=0x614,uint32_t function=3){std::memset(rt::host_ptr(op),0xA5,64);wr32(op,0);wr32(op+4,function);wr32(op+8,strings(names,wide));wr32(op+12,0);wr16(op+16,flags);wr32(op+18,0xDEADBEEF);wr32(op+22,0xCAFEBABE);wr32(op+26,0);const auto result=call("shell32",wide?"SHFileOperationW":"SHFileOperationA",{op});assert(rd16(op+16)==flags && rd32(op+22)==0xCAFEBABE);for(unsigned i=30;i<64;++i)assert(rd8(op+i)==0xA5);assert(rd32(op+18)==(result?1:0));return result;}
}
int main(){
 char pattern[]="/tmp/wrc4-shell-XXXXXX";root=mkdtemp(pattern);game=root/"game";data=root/"data";put(game/"Data/original.ini","original");vfs::set_data_dir(data.string());
 assert(rt::mem_init());teb=rt::vm_alloc(0,4096,true);cpu.esp=rt::vm_alloc(0,0x10000,true)+0xF000;saved_esp=cpu.esp;const auto op=rt::heap_alloc(64,true);
 const fs::path temp=vfs::host_path(temp_win),cache=temp/"Wrc4";fs::create_directories(cache);
 const auto cache_name=rt::guest_strdup(temp_win+"Wrc4");struct stat before{},after{};assert(!stat(cache.c_str(),&before));
 assert(call("kernel32","GetFileAttributesA",{cache_name})==16);
 assert(call("kernel32","SetFileAttributesA",{cache_name,16})==1 && !stat(cache.c_str(),&after) && before.st_mode==after.st_mode);
 assert(!operate(op,{temp_win+"Wrc4"}) && !fs::exists(cache));
 put(cache/"nested/a.bin");put(cache/"noextension");assert(!operate(op,{temp_win+"Wrc4\\*"}));assert(fs::is_directory(cache)&&fs::is_empty(cache));
 put(cache/"nested/a.bin");put(cache/"noextension");assert(!operate(op,{temp_win+"Wrc4\\*.*"},true));assert(fs::is_empty(cache));
 put(cache/"a/one.log");put(cache/"b/two.log");assert(!operate(op,{temp_win+"Wrc4/a",temp_win+"Wrc4/b"}));assert(fs::is_empty(cache));
 put(cache/"Ω 🐾/雪.log");assert(!operate(op,{temp_win+"Wrc4/Ω 🐾"},true));assert(fs::is_empty(cache));
 put(cache/"keep.log","keep");
 assert(operate(op,{temp_win+"Wrc4"},false,0x654)==50 && contents(cache/"keep.log")=="keep"); // ALLOWUNDO must not permanently delete.
 assert(operate(op,{temp_win+"Wrc4"},false,0x604)==50 && fs::exists(cache/"keep.log")); // Confirmation UI is unsupported.
 assert(operate(op,{temp_win+"Wrc4"},false,0x614,2)==50 && fs::exists(cache/"keep.log")); // FO_COPY unsupported.
 assert(operate(op,{temp_win+"Wrc4/*.log"})==50 && fs::exists(cache/"keep.log"));
 assert(operate(op,{temp_win+"missing"})==2);
 assert(operate(op,{"C:/WRC4/Data/original.ini"})==5 && contents(game/"Data/original.ini")=="original");
 assert(operate(op,{"C:/Users/Player/Documents/My Games/WRC4/savegame"})==5);
 assert(operate(op,{temp_win+"Wrc4", "C:/WRC4/Data/original.ini"})==5 && contents(cache/"keep.log")=="keep");
 fs::create_symlink(game/"Data/original.ini",cache/"symlink");assert(operate(op,{temp_win+"Wrc4"})==5 && fs::exists(cache/"keep.log"));fs::remove(cache/"symlink");
 fs::create_directory_symlink(game,cache/"linked-dir");assert(operate(op,{temp_win+"Wrc4\\*"})==5 && fs::exists(cache/"keep.log"));fs::remove(cache/"linked-dir");
 fs::create_hard_link(game/"Data/original.ini",cache/"hardlink");assert(operate(op,{temp_win+"Wrc4"})==5 && fs::exists(cache/"keep.log"));fs::remove(cache/"hardlink");
 put(cache/"runtime.bin","runtime");vfs::set_override("protected.dll",(cache/"runtime.bin").string());
 assert(operate(op,{temp_win+"Wrc4"})==5 && contents(cache/"runtime.bin")=="runtime" && fs::exists(cache/"keep.log"));
 assert(call("shell32","SHFileOperationA",{0x1234})==87); // Invalid struct returns an error without touching memory.
 const auto page=rt::vm_alloc(0,4096,true);const std::string single=temp_win+"Wrc4";const uint32_t one=page+4096-uint32_t(single.size()+1);std::memcpy(rt::host_ptr(one),single.c_str(),single.size()+1);
 wr32(op+8,one);assert(call("shell32","SHFileOperationA",{op})==87 && fs::exists(cache/"keep.log"));
 assert(call("shell32","SHFileOperationA",{page+4096-29})==87);rt::vm_free(page,0,true);
 const fs::path unsafe=game/"unsafe-data";vfs::set_data_dir(unsafe.string());const auto unsafe_cache=fs::path(vfs::host_path(temp_win+"Wrc4"));put(unsafe_cache/"keep.log","unsafe fixture");
 assert(operate(op,{temp_win+"Wrc4"})==5 && contents(unsafe_cache/"keep.log")=="unsafe fixture");
 assert(contents(game/"Data/original.ini")=="original");fs::remove_all(root);
 std::puts("PASS: real private Temp FO_DELETE, packed Win32 offsets, wildcard/multistring/Unicode, no-undo fallback, preflight and source/override/link protection");
}
