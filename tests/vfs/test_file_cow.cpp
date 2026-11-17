// Every original/install file is a synthetic fixture. Links deliberately model
// unsafe output configurations; no fixture points at the user's game copy.
#include "shims/shim.h"
#include "shims/vfs.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <unistd.h>
namespace fs=std::filesystem;
namespace {
fs::path root,game,data;
uint32_t teb;
std::string contents(const fs::path& path){std::ifstream input(path,std::ios::binary);return {std::istreambuf_iterator<char>(input),{}};}
void put(const fs::path& path,const std::string& text){fs::create_directories(path.parent_path());std::ofstream out(path,std::ios::binary);out<<text;assert(out.good());}
uint32_t call(X86& cpu,const char* api,std::initializer_list<uint32_t> args){const auto fn=shim::resolve_export("kernel32",api,0);assert(fn);return rt::invoke(&cpu,fn,args,true);}
uint32_t text(const std::string& value,bool wide=false){if(!wide)return rt::guest_strdup(value);const auto value16=shim::to_utf16(value);const auto p=rt::heap_alloc(uint32_t((value16.size()+1)*2),true);std::memcpy(rt::host_ptr(p),value16.data(),value16.size()*2);return p;}
uint32_t open(X86& cpu,const std::string& path,uint32_t access,uint32_t disposition,bool wide=false){const auto name=text(path,wide);const auto result=call(cpu,wide?"CreateFileW":"CreateFileA",{name,access,3,0,disposition,0,0});rt::heap_free(name);return result;}
void close(uint32_t handle){assert(shim::handle_close(handle));}
std::string read(X86& cpu,uint32_t handle,uint32_t buffer){assert(call(cpu,"ReadFile",{handle,buffer,128,buffer+256,0}));return {reinterpret_cast<char*>(rt::host_ptr(buffer)),rd32(buffer+256)};}
void write(X86& cpu,uint32_t handle,uint32_t buffer,const std::string& value){std::memcpy(rt::host_ptr(buffer),value.data(),value.size());assert(call(cpu,"WriteFile",{handle,buffer,uint32_t(value.size()),buffer+256,0}) && rd32(buffer+256)==value.size());}
constexpr uint32_t invalid=0xFFFFFFFF,read_access=0x80000000,write_access=0x40000000;
}
extern "C" {
const RecompImageInfo recomp_image_info={"",0x400000,0x4000,0,0,0,0,0,0};
const RecompModule recomp_modules[]={{"test.exe",&recomp_image_info,nullptr,0,nullptr,0,nullptr,0}};
const uint32_t recomp_module_count=1;
void recomp_resume_at(uint32_t){std::abort();}
}
namespace rt {
std::string game_dir(){return game.string();}uint32_t current_teb(){return teb;}uint32_t current_thread_id(){return 1;}
void log(const char*,...){}[[noreturn]]void fatal(const char*,...){std::abort();}
}
namespace shim {bool set_event(uint32_t){return false;}}
int main(){
 char pattern[]="/tmp/wrc4-cow-XXXXXX";root=mkdtemp(pattern);game=root/"game";data=root/"data";
 put(game/"Data/Settings.ini","abcdef\n");put(game/"Data/pack.bin","asset");put(game/"Profile.ini","[Video]\nWidth=1280\n");
 put(game/"Data/Config.xml","<original/>\n");put(root/"runtime.dll","runtime-original");
 fs::create_directories(data);vfs::set_data_dir(data.string());vfs::set_override("runtime.dll",(root/"runtime.dll").string());
 assert(rt::mem_init());teb=rt::vm_alloc(0,4096,true);X86 cpu{};cpu.esp=rt::vm_alloc(0,0x10000,true)+0xF000;
 const uint32_t buffer=rt::heap_alloc(1024,true);const auto overlay=data/"install-overlay";
 uint32_t h=open(cpu,"C:/WRC4/data/SETTINGS.INI",read_access,3,true);assert(h!=invalid && read(cpu,h,buffer)=="abcdef\n");close(h);
 h=open(cpu,"Data/Settings.ini",read_access|write_access,3);assert(h!=invalid);assert(contents(overlay/"Data/Settings.ini")=="abcdef\n");write(cpu,h,buffer,"Z");close(h);
 assert(contents(game/"Data/Settings.ini")=="abcdef\n" && contents(overlay/"Data/Settings.ini")=="Zbcdef\n");
 h=open(cpu,"data/settings.ini",read_access,3);assert(h!=invalid && read(cpu,h,buffer)=="Zbcdef\n");assert(!call(cpu,"SetEndOfFile",{h}) && shim::last_error()==5);close(h);
 assert(open(cpu,"Data/Config.xml",write_access,1)==invalid && shim::last_error()==80 && !fs::exists(overlay/"Data/Config.xml"));
 h=open(cpu,"Data/pack.bin",read_access,4);assert(h!=invalid && read(cpu,h,buffer)=="asset");close(h);
 assert(open(cpu,"Data/pack.bin",write_access,2)==invalid && shim::last_error()==5 && !fs::exists(overlay/"Data/pack.bin"));
 assert(open(cpu,"Data/missing.log",write_access,3)==invalid && shim::last_error()==2);
 assert(open(cpu,"Data/missing.log",write_access,5)==invalid && shim::last_error()==2);
 assert(open(cpu,"Data/Settings.ini",read_access,5)==invalid && shim::last_error()==5);
 assert(open(cpu,"Data/Settings.ini",write_access,0)==invalid && shim::last_error()==87);
 h=open(cpu,"Data/Config.xml",write_access,4);assert(h!=invalid && shim::last_error()==183);close(h);
 assert(contents(game/"Data/Config.xml")=="<original/>\n" && contents(overlay/"Data/Config.xml")=="<original/>\n");

 h=open(cpu,"Data/Settings.ini",write_access,2);assert(h!=invalid);close(h);assert(fs::file_size(overlay/"Data/Settings.ini")==0);
 h=open(cpu,"Data/private.log",write_access,1,true);assert(h!=invalid);write(cpu,h,buffer,"private");close(h);
 assert(open(cpu,"Data/private.log",write_access,1)==invalid && shim::last_error()==80);
 assert(call(cpu,"MoveFileW",{text("Data/private.log",true),text("Data/moved.log",true)}));
 assert(!call(cpu,"MoveFileA",{text("Data/moved.log"),text("Data/Config.xml")}) && shim::last_error()==183);
 assert(contents(overlay/"Data/moved.log")=="private" && !fs::exists(game/"Data/private.log"));
 assert(!call(cpu,"DeleteFileA",{text("Data/Settings.ini")}) && shim::last_error()==5); // No whiteouts yet.
 assert(!call(cpu,"MoveFileA",{text("Data/Config.xml"),text("Data/no.log")}) && shim::last_error()==5);
 assert(call(cpu,"DeleteFileW",{text("Data/moved.log",true)}) && !fs::exists(overlay/"Data/moved.log"));
 assert(call(cpu,"CreateDirectoryW",{text("Data/private-dir",true),0}));assert(fs::is_directory(overlay/"Data/private-dir") && !fs::exists(game/"Data/private-dir"));
 h=open(cpu,"Data/private-dir/child.log",write_access,2);assert(h!=invalid);close(h);
 assert(!call(cpu,"RemoveDirectoryA",{text("Data/private-dir")}) && shim::last_error()==145);
 assert(call(cpu,"DeleteFileA",{text("Data/private-dir/child.log")}));assert(call(cpu,"RemoveDirectoryW",{text("Data/private-dir",true)}));
 assert(!call(cpu,"RemoveDirectoryA",{text("Data")}) && shim::last_error()==5);
 put(game/"Data/large.log","");fs::resize_file(game/"Data/large.log",9u<<20);
 assert(open(cpu,"Data/large.log",write_access,3)==invalid && shim::last_error()==5);
 assert(!fs::exists(overlay/"Data/large.log"));
 h=open(cpu,"Data/large.log",write_access,2);assert(h!=invalid);close(h);
 assert(fs::file_size(game/"Data/large.log")==9u<<20 && fs::file_size(overlay/"Data/large.log")==0);
 assert(open(cpu,"runtime.dll",write_access,2)==invalid && shim::last_error()==5);
 assert(!call(cpu,"DeleteFileA",{text("runtime.dll")}) && shim::last_error()==5);
 assert(!call(cpu,"SetFileAttributesA",{text("runtime.dll"),0x80}) && shim::last_error()==5);
 assert(contents(root/"runtime.dll")=="runtime-original");
 fs::create_symlink(game/"Data/Settings.ini",overlay/"Data/evil.ini");
 assert(open(cpu,"Data/evil.ini",write_access,2)==invalid && shim::last_error()==5);
 fs::create_directory_symlink(game/"Data",overlay/"escape");
 assert(open(cpu,"escape/new.log",write_access,2)==invalid && shim::last_error()==5 && !fs::exists(game/"Data/new.log"));
 fs::create_hard_link(game/"Data/Settings.ini",overlay/"Data/link.ini");
 assert(open(cpu,"Data/link.ini",write_access,2)==invalid && shim::last_error()==5);
 assert(contents(game/"Data/Settings.ini")=="abcdef\n");fs::remove(overlay/"Data/link.ini");
 // Union directory snapshots report shadow metadata once, plus original-only
 // assets and new private files. Neither host nor guest sees a copied archive.
 h=open(cpu,"Data/new.log",write_access,2);assert(h!=invalid);write(cpu,h,buffer,"new");close(h);
 std::map<std::string,uint64_t> found;
 h=call(cpu,"FindFirstFileW",{text("Data/*",true),buffer});assert(h!=invalid);
 do {const auto name=shim::from_utf16(buffer+44);assert(!found.count(name));found[name]=(uint64_t(rd32(buffer+28))<<32)|rd32(buffer+32);}while(call(cpu,"FindNextFileW",{h,buffer}));
 assert(shim::last_error()==18);close(h);
 assert(found["Settings.ini"]==0 && found["pack.bin"]==5 && found["new.log"]==3 && !found.count("."));
 h=open(cpu,"Data/new.log",read_access|write_access,3);assert(h!=invalid);
 assert(call(cpu,"SetFilePointer",{h,1,0,0})==1 && call(cpu,"SetEndOfFile",{h}));close(h);
 assert(contents(overlay/"Data/new.log")=="n");
 assert(call(cpu,"SetFileAttributesW",{text("Data/Config.xml",true),1}));
 assert((fs::status(overlay/"Data/Config.xml").permissions()&fs::perms::owner_write)==fs::perms::none);
 assert((fs::status(game/"Data/Config.xml").permissions()&fs::perms::owner_write)!=fs::perms::none);
 assert(call(cpu,"SetFileAttributesA",{text("Data/Config.xml"),0x80}));

 // The original INI shadow remains private and its destination receives the
 // same canonical/link validation as CreateFile.
 const auto section=text("Video"),key=text("Width"),value=text("1920"),profile=text("Profile.ini");
 assert(call(cpu,"WritePrivateProfileStringA",{section,key,value,profile}));
 assert(contents(game/"Profile.ini")=="[Video]\nWidth=1280\n");assert(fs::exists(data/"ini/Profile.ini"));
 fs::remove(data/"ini/Profile.ini");fs::create_symlink(game/"Profile.ini",data/"ini/Profile.ini");
 assert(!call(cpu,"WritePrivateProfileStringA",{section,key,value,profile}) && shim::last_error()==5);
 fs::remove(data/"ini/Profile.ini");fs::create_hard_link(game/"Profile.ini",data/"ini/Profile.ini");
 assert(!call(cpu,"WritePrivateProfileStringA",{section,key,value,profile}) && shim::last_error()==5);fs::remove(data/"ini/Profile.ini");
 vfs::set_data_dir((game/"unsafe-data").string());
 assert(open(cpu,"C:/Users/Player/new.log",write_access,2)==invalid && shim::last_error()==5);
 assert(!call(cpu,"GetTempPathA",{512,buffer}) && shim::last_error()==5);
 assert(!call(cpu,"WritePrivateProfileStringA",{section,key,value,profile}) && shim::last_error()==5);
 assert(!fs::exists(game/"unsafe-data"));
 fs::create_directory_symlink(game,root/"unsafe-data-link");vfs::set_data_dir((root/"unsafe-data-link").string());
 assert(open(cpu,"C:/Users/Player/new.log",write_access,2)==invalid && shim::last_error()==5);
 assert(!call(cpu,"WritePrivateProfileStringA",{section,key,value,profile}) && shim::last_error()==5);
 vfs::set_data_dir(data.string());vfs::set_save_dir((game/"Data").string());
 assert(open(cpu,"C:/Users/Player/Documents/My Games/WRC4/savegame/new.sav",write_access,2)==invalid && shim::last_error()==5);
 assert(!fs::exists(game/"Data/new.sav"));vfs::set_save_dir("");
 fs::create_directory_symlink(game/"Data",root/"unsafe-save-link");vfs::set_save_dir((root/"unsafe-save-link").string());
 assert(open(cpu,"C:/Users/Player/Documents/My Games/WRC4/savegame/new.sav",write_access,2)==invalid && shim::last_error()==5);vfs::set_save_dir("");
 // An override in the data tree is still immutable through any API/path alias.
 put(data/"protected.log","override");vfs::set_override("protected.log",(data/"protected.log").string());
 assert(!vfs::writable_host_path((data/"protected.log").string()));
 assert(open(cpu,"protected.log",write_access,2)==invalid && shim::last_error()==5);
 assert(contents(game/"Data/Settings.ini")=="abcdef\n" && contents(game/"Data/pack.bin")=="asset");
 assert(contents(game/"Data/Config.xml")=="<original/>\n" && contents(game/"Profile.ini")=="[Video]\nWidth=1280\n");
 assert(contents(data/"protected.log")=="override" && contents(root/"runtime.dll")=="runtime-original");
 fs::remove_all(root);std::puts("PASS: real file/INI shims keep original install and overrides unchanged; persistent COW, union find, bounds, configured-root/link guards");
}
