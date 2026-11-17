#include "shim.h"
#include "vfs.h"
#include <cassert>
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
uint32_t call(X86* c,const char* name,std::initializer_list<uint32_t> args){auto fn=shim::resolve_export("kernel32.dll",name,0);assert(fn);return rt::invoke(c,fn,args,true);}
uint32_t wide(const std::u16string& text){auto p=rt::heap_alloc(uint32_t(text.size()*2+2),true);std::memcpy(rt::host_ptr(p),text.data(),text.size()*2);return p;}
std::string contents(const std::filesystem::path& p){std::ifstream f(p);return std::string((std::istreambuf_iterator<char>(f)),{});}
}
int main(){
 root=std::filesystem::temp_directory_path()/("wrc4-profile-"+std::to_string(getpid()));std::filesystem::create_directories(root/"game");
 vfs::set_data_dir((root/"data").string());
 const std::string original="[Video]\nWidth=1280\nName=\"Original\"\nLeading=08\n";{std::ofstream f(root/"game/settings.ini");f<<original;}
 assert(rt::mem_init());auto* c=rt::create_main_thread();const auto file=rt::guest_strdup("settings.ini"),section=rt::guest_strdup("video"),width=rt::guest_strdup("WIDTH"),name=rt::guest_strdup("Name"),out=rt::heap_alloc(256,true);
 assert(call(c,"GetPrivateProfileIntA",{section,width,800,file})==1280);assert(call(c,"GetPrivateProfileIntA",{section,rt::guest_strdup("Leading"),0,file})==8);
 assert(call(c,"GetPrivateProfileStringA",{section,name,0,out,64,file})==8);assert(!std::strcmp(rt::host_str(out),"Original"));
 assert(call(c,"WritePrivateProfileStringW",{wide(u"Video"),wide(u"Name"),wide(u"\u03a9"),wide(u"settings.ini")})==1);
 assert(contents(root/"game/settings.ini")==original);assert(std::filesystem::exists(root/"data/ini/settings.ini"));
 assert(call(c,"GetPrivateProfileStringW",{wide(u"video"),wide(u"name"),0,out,64,wide(u"settings.ini")})==1);assert(rd16(out)==0x03A9&&rd16(out+2)==0);
 std::memset(rt::host_ptr(out),0xCC,16);assert(call(c,"GetPrivateProfileStringA",{0,0,0,out,4,file})==2);assert(rd8(out+2)==0&&rd8(out+3)==0&&rd8(out+4)==0xCC);
 assert(call(c,"WritePrivateProfileStringA",{section,width,0,file})==1);assert(call(c,"GetPrivateProfileIntA",{section,width,800,file})==800);
 assert(call(c,"WritePrivateProfileStringA",{section,0,0,file})==1);std::memset(rt::host_ptr(out),0xCC,8);assert(call(c,"GetPrivateProfileStringA",{0,0,0,out,8,file})==0);assert(!rd8(out)&&!rd8(out+1)&&rd8(out+2)==0xCC);
 assert(call(c,"GetProfileIntW",{wide(u"Windows"),wide(u"DragScroll"),2})==2);
 assert(call(c,"WriteProfileStringA",{rt::guest_strdup("Windows"),rt::guest_strdup("DragScroll"),rt::guest_strdup("7")})==1);
 assert(call(c,"GetProfileIntW",{wide(u"windows"),wide(u"dragscroll"),2})==7);
 assert(call(c,"GetProfileStringA",{rt::guest_strdup("Windows"),rt::guest_strdup("DragScroll"),0,out,64})==1 && !std::strcmp(rt::host_str(out),"7"));
 assert(call(c,"WriteProfileStringW",{wide(u"Windows"),wide(u"DragScroll"),0})==1);
 assert(call(c,"GetProfileIntA",{rt::guest_strdup("windows"),rt::guest_strdup("dragscroll"),2})==2);
 std::filesystem::remove_all(root);std::puts("INI profile A/W, case, lengths, enumeration, deletion, and read-only game shadow passed");
}
