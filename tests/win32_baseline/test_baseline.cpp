// Tests production COM, registry, shell/VFS, string/math and multimedia timer shims.
#include "recomp/host.h"
#include "../../shims/shim.h"
#include "../../shims/vfs.h"
#include "../../platform/platform.h"
#include <atomic>
#include <cassert>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <future>
#include <mutex>
#include <thread>
#include <unistd.h>
namespace {
std::string game;
std::mutex timer_mutex;
std::condition_variable timer_changed;
std::atomic<unsigned> fires{0},event_fires{0};
uint32_t call(X86* cpu,const char* dll,const char* name,std::initializer_list<uint32_t> args){const auto address=shim::resolve_export(dll,name,0);assert(address);return rt::invoke(cpu,address,args,true);}
uint32_t wide(const std::string& s){const uint32_t size=uint32_t(shim::to_utf16(s).size()+1),p=rt::heap_alloc(size*2,true);shim::copy_out_w(p,size,s);return p;}
void timer_proc(X86* cpu){assert(rd32(cpu->esp+12)==0xCAFE);assert(rd32(cpu->esp+8)==0);assert(rd32(cpu->esp+16)==0 && rd32(cpu->esp+20)==0);{std::lock_guard lock(timer_mutex);++fires;timer_changed.notify_all();}cpu->eax=0;cpu->esp+=24;}
void wait_fired(const std::atomic<unsigned>& count,unsigned target){std::unique_lock lock(timer_mutex);assert(timer_changed.wait_for(lock,std::chrono::seconds(30),[&]{return count.load()>=target;}));}
}
extern "C" {
const RecompImageInfo recomp_image_info={"",0x400000,0x4000,0,0,0,0,0,0};
const RecompModule recomp_modules[]={{"main.exe",&recomp_image_info,nullptr,0,nullptr,0,nullptr,0}};
const uint32_t recomp_module_count=1;
void recomp_resume_at(uint32_t){std::abort();}
}
namespace rt {
void log(const char*,...){}[[noreturn]]void fatal(const char*,...){std::abort();}
std::string game_dir(){return game;}void set_game_dir(const std::string& value){game=value;}
void raise_exception(X86*,uint32_t,uint32_t,uint32_t,uint32_t){std::abort();}
void rtl_unwind(X86*,uint32_t,uint32_t,uint32_t){std::abort();}
}
namespace platform {Renderer renderer(){return Renderer::DX9;}}
namespace shim {bool set_event(uint32_t handle){const auto event=handle_get(handle);if(!event || event->kind!=Kind::Event)return false;{std::lock_guard lock(timer_mutex);++event_fires;timer_changed.notify_all();}return true;}}
int main(){
 assert(rt::mem_init());X86* cpu=rt::create_main_thread();
 assert(call(cpu,"kernel32","GetModuleHandleW",{wide("steam_api.dll")})==0x3B400000);
 const uint32_t buffer=rt::heap_alloc(2048,true),key_out=buffer+1024,size_out=buffer+1028,type_out=buffer+1032;
 assert(call(cpu,"ole32","CoInitializeEx",{0,0})==0);
 assert(call(cpu,"ole32","CoInitializeEx",{0,0})==1);
 assert(call(cpu,"ole32","CoInitializeEx",{0,2})==0x80010106);
 call(cpu,"ole32","CoUninitialize",{});assert(call(cpu,"ole32","CoInitialize",{0})==0x80010106);
 call(cpu,"ole32","CoUninitialize",{});assert(call(cpu,"ole32","CoInitialize",{0})==0);
 std::thread other([&]{X86* c=rt::create_main_thread();assert(call(c,"ole32","CoInitializeEx",{0,0})==0);call(c,"ole32","CoUninitialize",{});});other.join();
 assert(call(cpu,"ole32","CoInitializeEx",{1,2})==0x80070057);call(cpu,"ole32","CoUninitialize",{});
 assert(!call(cpu,"ole32","CoTaskMemAlloc",{0xFFFFFFFF}));
 const uint32_t memory=call(cpu,"ole32","CoTaskMemAlloc",{17});assert(memory && rt::heap_size(memory)==17);wr32(memory,0xDEADBEEF);
 const uint32_t grown=call(cpu,"ole32","CoTaskMemRealloc",{memory,64});assert(grown && rd32(grown)==0xDEADBEEF);call(cpu,"ole32","CoTaskMemFree",{grown});
 const uint32_t sub=wide("Software\\Rally\\Settings"),name=wide("Greeting");
 assert(call(cpu,"advapi32","RegCreateKeyExW",{0x80000001,sub,0,0,0,0,0,key_out,size_out})==0);assert(rd32(size_out)==1);const uint32_t key=rd32(key_out);
 assert(call(cpu,"advapi32","RegCreateKeyExW",{0x80000001,sub,0,0,0,0,0,key_out,size_out})==0);assert(rd32(size_out)==2);
 assert(call(cpu,"advapi32","RegOpenKeyExA",{0x80000001,rt::guest_strdup("software\\rally\\settings"),0,0,key_out})==0);
 // Legacy RegOpenKey shares the virtual database but returns the exact input
 // handle for NULL/empty subkeys, as documented for the older API.
 for(const bool is_wide:{false,true}) {
   const char* api=is_wide?"RegOpenKeyW":"RegOpenKeyA";
   const auto text=[&](const std::string& name){return is_wide?wide(name):rt::guest_strdup(name);};
   assert(call(cpu,"advapi32",api,{0x80000001,text("software\\rally\\settings"),key_out})==0);
   const uint32_t opened=rd32(key_out);assert(opened!=key && call(cpu,"advapi32","RegCloseKey",{opened})==0);
   assert(call(cpu,"advapi32",api,{key,0,key_out})==0 && rd32(key_out)==key);
   assert(call(cpu,"advapi32",api,{key,text(""),key_out})==0 && rd32(key_out)==key);
   assert(call(cpu,"advapi32",api,{0x80000002,0,key_out})==0 && rd32(key_out)==0x80000002);
   wr32(key_out,0xA5A5A5A5);wr32(key_out+4,0xB6B6B6B6);
   assert(call(cpu,"advapi32",api,{0x80000002,text("Software\\Microsoft\\Direct3D"),key_out})==shim::ERROR_FILE_NOT_FOUND);
   assert(rd32(key_out)==0xA5A5A5A5 && rd32(key_out+4)==0xB6B6B6B6);
   assert(call(cpu,"advapi32",api,{0xDEADBEEF,0,key_out})==shim::ERROR_INVALID_HANDLE && rd32(key_out)==0xA5A5A5A5);
   assert(call(cpu,"advapi32",api,{key,0,0})==shim::ERROR_INVALID_PARAMETER);
   assert(call(cpu,"advapi32",api,{key,0,0x1234})==shim::ERROR_INVALID_PARAMETER);
   assert(call(cpu,"advapi32",api,{key,0x1234,key_out})==shim::ERROR_INVALID_PARAMETER);
   const auto page=rt::vm_alloc(0,4096,true),edge=page+4096-(is_wide?2:1);
   if(is_wide)wr16(edge,'a');else wr8(edge,'a');
   assert(call(cpu,"advapi32",api,{key,edge,key_out})==shim::ERROR_INVALID_PARAMETER);rt::vm_free(page,0,true);
 }
 const uint32_t before_esp=cpu->esp;
 push32(cpu,key_out);push32(cpu,0);push32(cpu,key);push32(cpu,rt::kReturnSentinel);
 rt::lookup(shim::resolve_export("advapi32","RegOpenKeyW",0))(cpu);
 assert(cpu->eax==0 && cpu->esp==before_esp && rd32(key_out)==key);

 const char ansi[]={'H',char(0xE9),0};std::memcpy(rt::host_ptr(buffer),ansi,sizeof ansi);
 assert(call(cpu,"advapi32","RegSetValueExA",{key,rt::guest_strdup("GREETING"),0,1,buffer,3})==0);
 assert(call(cpu,"advapi32","RegQueryValueExW",{key,name,0,type_out,0,size_out})==0);assert(rd32(size_out)==6 && rd32(type_out)==1);
 std::memset(rt::host_ptr(buffer),0xA5,16);wr32(size_out,5);
 assert(call(cpu,"advapi32","RegQueryValueExW",{key,name,0,type_out,buffer,size_out})==shim::ERROR_MORE_DATA);assert(rd32(size_out)==6 && rd32(buffer)==0xA5A5A5A5);
 assert(call(cpu,"advapi32","RegQueryValueExW",{key,name,0,type_out,buffer,size_out})==0);assert(rd16(buffer)=='H' && rd16(buffer+2)==0xE9 && rd16(buffer+4)==0 && rd16(buffer+6)==0xA5A5);
 wr32(size_out,16);assert(call(cpu,"advapi32","RegQueryValueExA",{key,rt::guest_strdup("greeting"),0,type_out,buffer,size_out})==0);assert(rd32(size_out)==3 && std::memcmp(rt::host_ptr(buffer),ansi,3)==0);
 const uint32_t unicode_value=wide("Wide \xF0\x9F\x90\xBE");const uint32_t bytes=uint32_t((shim::to_utf16("Wide \xF0\x9F\x90\xBE").size()+1)*2);
 assert(call(cpu,"advapi32","RegSetValueExW",{key,name,0,1,unicode_value,bytes})==0);wr32(size_out,128);
 assert(call(cpu,"advapi32","RegQueryValueExW",{key,name,0,type_out,buffer,size_out})==0);assert(rd32(size_out)==bytes && shim::from_utf16(buffer)=="Wide \xF0\x9F\x90\xBE");
 wr32(buffer,0x12345678);
 assert(call(cpu,"advapi32","RegSetValueExA",{key,rt::guest_strdup("R\xE9glage"),0,4,buffer,4})==0);wr32(size_out,4);
 assert(call(cpu,"advapi32","RegQueryValueExW",{key,wide("R\xC3\xA9glage"),0,type_out,buffer,size_out})==0 && rd32(buffer)==0x12345678 && rd32(size_out)==4);
 assert(call(cpu,"advapi32","RegQueryValueExW",{key,name,0,0,buffer,0})==shim::ERROR_INVALID_PARAMETER);
 assert(call(cpu,"advapi32","RegOpenKeyExW",{0x80000001,wide("missing"),0,0,key_out})==shim::ERROR_FILE_NOT_FOUND);
 assert(call(cpu,"advapi32","RegCloseKey",{key})==0);assert(call(cpu,"advapi32","RegCloseKey",{key})==shim::ERROR_INVALID_HANDLE);
 std::memset(rt::host_ptr(buffer),0xA5,300);wr32(buffer,284);assert(call(cpu,"kernel32","GetVersionExW",{buffer}));
 assert(rd32(buffer+4)==6 && rd32(buffer+8)==1 && rd16(buffer+276)==1 && rd8(buffer+282)==1 && rd32(buffer+284)==0xA5A5A5A5);
 wr32(buffer,275);assert(!call(cpu,"kernel32","GetVersionExW",{buffer}));assert(shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 assert(call(cpu,"kernel32","MulDiv",{3,1,2})==2);assert(int32_t(call(cpu,"kernel32","MulDiv",{uint32_t(-3),1,2}))==-2);
 assert(call(cpu,"kernel32","MulDiv",{0x7FFFFFFF,2,1})==0xFFFFFFFF);assert(call(cpu,"kernel32","MulDiv",{1,1,0})==0xFFFFFFFF);
 assert(call(cpu,"kernel32","lstrcmpW",{wide("abc"),wide("abc")})==0);assert(int32_t(call(cpu,"kernel32","lstrcmpW",{wide("a"),wide("b")}))<0);
 assert(call(cpu,"kernel32","GetUserDefaultUILanguage",{})==0x0809);
 assert(call(cpu,"kernel32","ConvertDefaultLocale",{0x400})==0x0809 && call(cpu,"kernel32","ConvertDefaultLocale",{0x800})==0x0809);
 assert(call(cpu,"kernel32","ConvertDefaultLocale",{0x0809})==0x0809 && call(cpu,"kernel32","ConvertDefaultLocale",{0x0407})==0x0407);
 assert(call(cpu,"kernel32","ConvertDefaultLocale",{9})==0x0409 && call(cpu,"kernel32","ConvertDefaultLocale",{0x007F})==0x007F);
 for(const bool is_wide:{false,true}) {
  for(const auto& sample:{std::pair<const char*,unsigned>{"C:\\dir.name\\file.dll",16},{"file",4},{"file.tar.gz",8},{"file.ext space",14},{"file.",4}}) {
   const uint32_t p=is_wide?wide(sample.first):rt::guest_strdup(sample.first);
   assert(call(cpu,"shlwapi",is_wide?"PathFindExtensionW":"PathFindExtensionA",{p})==p+sample.second*(is_wide?2:1));
  }
 }
 for(const bool is_wide:{false,true}) {
  for(const auto& sample:{std::pair<const char*,unsigned>{R"(C:\dir\file.txt)",7},{R"(C:relative.txt)",2},{"file",0},{"",0},
    {R"(C:\)",0},{R"(C:\dir\)",3},{"a/b//c",5},{R"(\\server\share\file)",15},{"a:b:c",4},
    {"file.ext:stream",9},{R"(dir name\my file)",9},{R"(a\\)",0},{R"(a\\b)",3}}) {
   const uint32_t p=is_wide?wide(sample.first):rt::guest_strdup(sample.first);
   const uint32_t bytes=uint32_t((std::strlen(sample.first)+1)*(is_wide?2:1));
   const std::vector<uint8_t> original(rt::host_ptr(p),rt::host_ptr(p)+bytes);
   assert(call(cpu,"shlwapi",is_wide?"PathFindFileNameW":"PathFindFileNameA",{p})==p+sample.second*(is_wide?2:1));
   assert(std::memcmp(rt::host_ptr(p),original.data(),bytes)==0);
  }
  const std::string boundary(259,'a'),too_long(260,'a');
  const uint32_t p=is_wide?wide(boundary):rt::guest_strdup(boundary);
  assert(call(cpu,"shlwapi",is_wide?"PathFindFileNameW":"PathFindFileNameA",{p})==p);
  const uint32_t long_p=is_wide?wide(too_long):rt::guest_strdup(too_long);
  assert(!call(cpu,"shlwapi",is_wide?"PathFindFileNameW":"PathFindFileNameA",{long_p}) && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
  assert(!call(cpu,"shlwapi",is_wide?"PathFindFileNameW":"PathFindFileNameA",{0}));
  assert(!call(cpu,"shlwapi",is_wide?"PathFindFileNameW":"PathFindFileNameA",{0x1234}));
  const uint32_t page=rt::vm_alloc(0,0x1000,true),edge=page+0x1000-(is_wide?2:1);
  if(is_wide)wr16(edge,'a');else wr8(edge,'a');
  assert(!call(cpu,"shlwapi",is_wide?"PathFindFileNameW":"PathFindFileNameA",{edge}));
  rt::vm_free(page,0,true);
 }
 const uint32_t unicode_path=wide("C:\\🐾\\file");
 assert(call(cpu,"shlwapi","PathFindFileNameW",{unicode_path})==unicode_path+12);
 for(const bool is_wide:{false,true}) {
  const uint32_t src=is_wide?wide("a\xF0\x9F\x90\xBE"):rt::guest_strdup("abc");
  const uint32_t suffix=is_wide?wide("z"):rt::guest_strdup("z");
  std::memset(rt::host_ptr(buffer),0xA5,300);
  assert(call(cpu,"kernel32",is_wide?"lstrcpyW":"lstrcpyA",{buffer,src})==buffer);
  assert((is_wide?shim::from_utf16(buffer):std::string(rt::host_str(buffer)))==(is_wide?"a\xF0\x9F\x90\xBE":"abc"));
  assert(call(cpu,"kernel32",is_wide?"lstrcatW":"lstrcatA",{buffer,suffix})==buffer);
  assert((is_wide?shim::from_utf16(buffer):std::string(rt::host_str(buffer)))==(is_wide?"a\xF0\x9F\x90\xBEz":"abcz"));
  std::memset(rt::host_ptr(buffer),0xA5,300);
  assert(call(cpu,"kernel32",is_wide?"lstrcpynW":"lstrcpynA",{buffer,src,2})==buffer);
  assert((is_wide?shim::from_utf16(buffer):std::string(rt::host_str(buffer)))=="a");
  assert(rd8(buffer+(is_wide?4:2))==0xA5);
  assert(call(cpu,"kernel32",is_wide?"lstrcpynW":"lstrcpynA",{buffer,src,0})==buffer && rd8(buffer)=='a');
 }
 char temp[]="/tmp/wrc4-baseline-XXXXXX";const char* root=mkdtemp(temp);assert(root);const std::string data=std::string(root)+"/data";game=std::string(root)+"/game";std::filesystem::create_directories(game);vfs::set_data_dir(data);
 for(const char* name:{"GetWindowsDirectoryA","GetWindowsDirectoryW","GetSystemWindowsDirectoryA","GetSystemWindowsDirectoryW","GetSystemDirectoryA","GetSystemDirectoryW"}) {
  const bool wide_api=name[std::strlen(name)-1]=='W';const std::string expected=std::strstr(name,"GetSystemDirectory")?"C:\\Windows\\system32":"C:\\Windows";
  const uint32_t n=uint32_t(expected.size());assert(call(cpu,"kernel32",name,{0,0})==n+1);
  std::memset(rt::host_ptr(buffer),0xA5,300);assert(call(cpu,"kernel32",name,{buffer,n})==n+1 && rd8(buffer)==0xA5);
  assert(call(cpu,"kernel32",name,{buffer,n+1})==n);
  assert((wide_api?shim::from_utf16(buffer):std::string(rt::host_str(buffer)))==expected);
  assert(rd8(buffer+(n+1)*(wide_api?2:1))==0xA5);
 }
 const uint32_t temp_size=call(cpu,"kernel32","GetTempPathW",{0,0});assert(temp_size>1);assert(call(cpu,"kernel32","GetTempPathW",{temp_size,buffer})==temp_size-1);
 const std::string temp_path=shim::from_utf16(buffer);assert(temp_path.back()=='\\' && std::filesystem::is_directory(vfs::host_path(temp_path)));
 const std::string cwd="C:\\work-\xF0\x9F\x90\xBE";std::filesystem::create_directories(vfs::host_path(cwd));assert(call(cpu,"kernel32","SetCurrentDirectoryW",{wide(cwd)}));
 const uint32_t cwd_size=uint32_t(shim::to_utf16(cwd).size());assert(call(cpu,"kernel32","GetCurrentDirectoryW",{0,0})==cwd_size+1);
 assert(call(cpu,"kernel32","GetCurrentDirectoryW",{cwd_size+1,buffer})==cwd_size && shim::from_utf16(buffer)==cwd);
 assert(call(cpu,"shell32","SHGetFolderPathAndSubDirA",{0,0x1C,0,0,rt::guest_strdup("Rally\\Config"),buffer})==0);
 assert(std::filesystem::is_directory(vfs::host_path(rt::host_str(buffer))));
 assert(call(cpu,"shell32","SHGetFolderPathAndSubDirW",{0,0x1C,0,0,wide("..\\..\\escape"),buffer})==0x80070057);
 assert(call(cpu,"shell32","SHCreateDirectoryExA",{0,rt::guest_strdup(std::string(vfs::kInstallDir)+"\\should-not-write"),0})==shim::ERROR_ACCESS_DENIED);
 wr32(buffer,0xFFFFFFFF);assert(call(cpu,"wmvcore","WMCreateWriter",{0,buffer})==0x80004001 && rd32(buffer)==0);
 assert(call(cpu,"winmm","timeBeginPeriod",{1})==0);assert(call(cpu,"winmm","timeBeginPeriod",{1})==0);
 assert(call(cpu,"winmm","timeEndPeriod",{1})==0);assert(call(cpu,"winmm","timeEndPeriod",{1})==0);assert(call(cpu,"winmm","timeEndPeriod",{1})==97);
 const uint32_t callback=rt::alloc_thunk(timer_proc);const uint32_t once=call(cpu,"winmm","timeSetEvent",{5,0,callback,0xCAFE,0x100});assert(once);wait_fired(fires,1);
 const uint32_t ended=call(cpu,"winmm","timeKillEvent",{once});assert(ended==0 || ended==97);
 const uint32_t periodic=call(cpu,"winmm","timeSetEvent",{5,0,callback,0xCAFE,0x101});assert(periodic);wait_fired(fires,3);
 assert(call(cpu,"winmm","timeKillEvent",{periodic})==0);const unsigned stopped=fires;std::this_thread::sleep_for(std::chrono::milliseconds(20));assert(fires==stopped);
 assert(call(cpu,"winmm","timeKillEvent",{periodic})==97);
 const uint32_t event=shim::handle_new(std::make_shared<shim::KObject>(shim::Kind::Event));const uint32_t event_timer=call(cpu,"winmm","timeSetEvent",{5,0,event,0,0x110});assert(event_timer);wait_fired(event_fires,1);
 const uint32_t event_ended=call(cpu,"winmm","timeKillEvent",{event_timer});assert(event_ended==0 || event_ended==97);
 assert(!call(cpu,"winmm","timeSetEvent",{5,0,callback,0,0x20}));assert(!call(cpu,"winmm","timeSetEvent",{0,0,callback,0,0}));
 std::filesystem::remove_all(root);
 puts("PASS: production COM/registry/VFS/Unicode/math APIs and actual multimedia timers/cancellation");
}
