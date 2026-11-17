// Exercise the actual native Steam shim's guest cdecl/thiscall boundaries.
#include <array>
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <map>
#include <string>
#include <vector>
#include "../../shims/shim.h"
#include "../../shims/vfs.h"
#if defined(WRC4_TEST_STEAM_RENAME)
namespace shim::steam_test {extern int commit_failures,rollback_failures,preserve_failures;}
#endif

uint8_t* recomp_mem;
namespace {
std::map<uint32_t,recomp_fn>& thunks(){static std::map<uint32_t,recomp_fn> v;return v;}
uint32_t next_memory=0x10000,next_thunk=0xfff00000;
std::string original_game;
std::map<std::string,recomp_fn>& exports(){static std::map<std::string,recomp_fn> v;return v;}
}
namespace shim {
bool g_trace=false;
void register_shim(const char*,const char* name,uint16_t,recomp_fn fn){exports()[name]=fn;}
void trace_call(const char*,uint32_t,const Args&,uint32_t){}
}
namespace rt {
std::string game_dir(){return original_game;}
uint32_t heap_alloc(uint32_t size,bool zero){uint32_t p=next_memory;next_memory=(p+size+15)&~15u;assert(next_memory<(1<<20));if(zero)std::memset(host_ptr(p),0,size);return p;}
void heap_free(uint32_t){}
uint32_t alloc_thunk(recomp_fn fn){uint32_t p=next_thunk;next_thunk+=16;thunks()[p]=fn;return p;}
void log(const char*,...){}
[[noreturn]]void fatal(const char* fmt,...){va_list ap;va_start(ap,fmt);std::vfprintf(stderr,fmt,ap);va_end(ap);std::abort();}
uint32_t invoke(X86* c,uint32_t fn,std::initializer_list<uint32_t> args,bool callee_pops){uint32_t old=c->esp;for(auto i=std::rbegin(args);i!=std::rend(args);++i)push32(c,*i);push32(c,0xdeadbeef);thunks().at(fn)(c);if(!callee_pops)c->esp+=uint32_t(args.size())*4;assert(c->esp==old);return c->eax;}
}
namespace {
constexpr uint64_t USER=0x0110000100000001ull;
uint32_t string(const char* s){uint32_t p=rt::heap_alloc(uint32_t(std::strlen(s)+1),true);std::memcpy(rt::host_ptr(p),s,std::strlen(s)+1);return p;}
uint32_t ccall(const char* name,std::initializer_list<uint32_t> args,X86* state=nullptr){X86 local{};X86* c=state?state:&local;c->esp=0xf000;unsigned n=0;wr32(c->esp,0xdeadbeef);for(uint32_t v:args)wr32(c->esp+4+4*n++,v);exports().at(name)(c);assert(c->esp==0xf004);return c->eax;}
uint64_t method(uint32_t object,unsigned slot,std::initializer_list<uint32_t> args){X86 c{};c.ecx=object;c.esp=0xf000;unsigned n=0;wr32(c.esp,0xdeadbeef);for(uint32_t v:args)wr32(c.esp+4+4*n++,v);thunks().at(rd32(rd32(object)+4*slot))(&c);assert(c.esp==0xf004+4*args.size());return uint64_t(c.eax)|(uint64_t(c.edx)<<32);}
uint32_t floatbits(float v){uint32_t b;std::memcpy(&b,&v,4);return b;}
struct Delivery{uint32_t id;std::vector<uint8_t> data;};
std::vector<Delivery> deliveries;
uint32_t callbacks[3]{};bool reenter=false,unregister_next=false;
void callback_call_result(X86* c){
    // The call-result overload is a distinct thiscall ABI: payload, bool,
    // and uint64 call handle. Broadcast delivery must never select this slot.
    assert(!"broadcast callback selected the call-result overload");
    c->esp+=20;
}
void callback_size(X86* c){const uint32_t id=rd32(c->ecx+8);c->eax=id==1101?24:id==1102?16:152;c->esp+=4;}
void callback_run(X86* c){
    const uint32_t id=rd32(c->ecx+8),p=rd32(c->esp+4),size=id==1101?24:id==1102?16:152;
    deliveries.push_back({id,std::vector<uint8_t>(rt::host_ptr(p),rt::host_ptr(p)+size)});
    // All callbacks use ECX=this, with exactly one pointer argument on stack.
    assert(rd64(p)==256330);
    if(id==1101){assert(rd32(p+8)==1&&rd64(p+16)==USER);}
    if(id==1102){assert(rd32(p+8)==1);}
    if(reenter){reenter=false;X86 nested{};ccall("SteamAPI_RunCallbacks",{},&nested);}
    if(unregister_next&&id==1102){unregister_next=false;ccall("SteamAPI_UnregisterCallback",{callbacks[2]});}
    c->esp+=8;
}
uint32_t new_callback(uint32_t id){uint32_t table=rt::heap_alloc(12,true),object=rt::heap_alloc(12,true);wr32(table,rt::alloc_thunk(callback_call_result));wr32(table+4,rt::alloc_thunk(callback_run));wr32(table+8,rt::alloc_thunk(callback_size));wr32(object,table);wr32(object+8,id);return object;}
void pump(){ccall("SteamAPI_RunCallbacks",{});}
std::string contents(const std::filesystem::path& path){std::ifstream in(path,std::ios::binary);return {std::istreambuf_iterator<char>(in),{}};}
void put(const std::filesystem::path& path,const std::string& value){std::ofstream out(path,std::ios::binary);out<<value;out.close();assert(out);}
}
int main(int argc,char**argv){assert(argc==2);setenv("WRC4_DATA_DIR",argv[1],1);std::vector<uint8_t> memory(1<<20);recomp_mem=memory.data();
    vfs::set_data_dir(argv[1]);original_game=(std::filesystem::path(argv[1]).parent_path()/"original-game").string();std::filesystem::create_directories(original_game);
    assert(!ccall("SteamUserStats",{}));assert(!ccall("SteamAPI_IsSteamRunning",{}));assert(ccall("SteamAPI_Init",{})==1);
    uint32_t stats=ccall("SteamUserStats",{}),utils=ccall("SteamUtils",{}),user=ccall("SteamUser",{}),apps=ccall("SteamApps",{});assert(stats&&utils&&user&&apps);
    assert(method(utils,9,{})==256330);assert(method(utils,10,{3})==0);assert(method(utils,17,{})==0);assert(method(user,1,{})==0);
    assert(method(apps,7,{123})==0&&method(apps,10,{})==0);uint32_t text=rt::heap_alloc(128,true),out=rt::heap_alloc(32,true);
    wr32(out,99);wr8(out+4,1);assert(!method(apps,11,{0,out,out+4,text,128}));assert(!rd32(out)&&!rd8(out+4)&&!rd8(text));
    assert(method(user,2,{out})==out&&rd64(out)==USER);
    for(unsigned i=0;i<3;i++){callbacks[i]=new_callback(1101+i);ccall("SteamAPI_RegisterCallback",{callbacks[i],1101+i});assert((rd8(callbacks[i]+4)&1)&&rd32(callbacks[i]+8)==1101+i);}
    assert(method(stats,0,{})==1&&deliveries.empty());reenter=true;pump();assert(deliveries.size()==1&&deliveries[0].id==1101);
    const uint32_t intname=string("races"),floatname=string("distance"),ach=string("finish_first"),rate=string("average");
    assert(method(stats,3,{intname,42}));assert(method(stats,1,{intname,out})&&rd32(out)==42);
    assert(method(stats,4,{floatname,floatbits(12.5f)}));assert(method(stats,2,{floatname,out})&&rdf32(out)==12.5f);
    assert(!method(stats,1,{floatname,out}));
    double seconds=2;uint64_t dbits;std::memcpy(&dbits,&seconds,8);
    assert(method(stats,5,{rate,floatbits(6),uint32_t(dbits),uint32_t(dbits>>32)}));assert(method(stats,2,{rate,out})&&rdf32(out)==3);
    assert(method(stats,6,{ach,out})&&!rd8(out));assert(method(stats,7,{ach}));assert(method(stats,9,{ach,out,out+4})&&rd8(out)&&rd32(out+4));
    size_t old=deliveries.size();assert(method(stats,10,{}));assert(deliveries.size()==old);pump();assert(deliveries.size()==old+2&&deliveries[old].id==1102&&deliveries[old+1].id==1103);
    const auto& payload=deliveries.back().data;assert(!std::strcmp(reinterpret_cast<const char*>(payload.data()+9),"finish_first"));assert(payload[8]==0);
    assert(method(stats,13,{ach,3,10}));pump();const auto progress=deliveries.back().data;uint32_t current,maximum;std::memcpy(&current,progress.data()+140,4);std::memcpy(&maximum,progress.data()+144,4);assert(current==3&&maximum==10);
    // An unregister during callback delivery suppresses a later pending callback.
    assert(method(stats,8,{ach}));assert(method(stats,7,{ach}));assert(method(stats,10,{}));old=deliveries.size();unregister_next=true;pump();assert(deliveries.size()==old+1&&deliveries.back().id==1102);assert(!(rd8(callbacks[2]+4)&1));
    ccall("SteamAPI_Shutdown",{});assert(!ccall("SteamUserStats",{}));assert(std::filesystem::is_regular_file(std::filesystem::path(argv[1])/"steam-offline.txt"));
    assert(ccall("SteamAPI_Init",{}));stats=ccall("SteamUserStats",{});assert(method(stats,0,{}));assert(method(stats,1,{intname,out})&&rd32(out)==42);assert(method(stats,2,{floatname,out})&&rdf32(out)==12.5f);assert(method(stats,6,{ach,out})&&rd8(out));
    assert(method(stats,21,{1}));assert(method(stats,1,{intname,out})&&!rd32(out));assert(method(stats,6,{ach,out})&&!rd8(out));
    const auto asset=std::filesystem::path(original_game)/"fixture.txt",profile=std::filesystem::path(argv[1])/"steam-offline.txt";
    {std::ofstream file(asset);file<<"original fixture";}
    std::filesystem::remove(profile);std::filesystem::create_hard_link(asset,profile);assert(!method(stats,10,{}));
    std::filesystem::remove(profile);std::filesystem::create_symlink(asset,profile.string()+".tmp");assert(!method(stats,10,{}));
    std::filesystem::remove(profile.string()+".tmp");{std::ifstream file(asset);std::string text;std::getline(file,text);assert(text=="original fixture");}
    assert(method(stats,10,{}));ccall("SteamAPI_Shutdown",{});
    const auto backup=std::filesystem::path(profile.string()+".wrc4-backup"),temporary=std::filesystem::path(profile.string()+".tmp");
    auto start=[&]{assert(ccall("SteamAPI_Init",{}));stats=ccall("SteamUserStats",{});assert(method(stats,0,{}));};
    auto value=[&](uint32_t expected){assert(method(stats,1,{intname,out})&&rd32(out)==expected);};
    start();assert(method(stats,3,{intname,51}));assert(method(stats,10,{}));
    assert(method(stats,3,{intname,52}));assert(method(stats,10,{}));
    ccall("SteamAPI_Shutdown",{});start();value(52);
    // Guards apply to the retained backup and legacy temporary as well as the
    // primary, before any rename/remove/open touches their contents.
    const auto saved=contents(profile);
    for(const auto& path:{backup,temporary}){
        std::filesystem::create_hard_link(asset,path);assert(!method(stats,10,{}));assert(contents(profile)==saved&&contents(asset)=="original fixture");std::filesystem::remove(path);
        std::filesystem::create_symlink(asset,path);assert(!method(stats,10,{}));assert(contents(profile)==saved&&contents(asset)=="original fixture");std::filesystem::remove(path);
        std::filesystem::create_directory(path);assert(!method(stats,10,{}));assert(std::filesystem::is_directory(path)&&contents(profile)==saved);std::filesystem::remove(path);
    }
    // A prior temporary was never committed; a new complete save replaces it.
    put(temporary,"incomplete temporary");assert(method(stats,10,{}));assert(!std::filesystem::exists(temporary)&&!std::filesystem::exists(backup));
#if defined(WRC4_TEST_STEAM_RENAME)
    using namespace shim::steam_test;
    // HOS replacement must succeed even though direct rename returns EEXIST.
    assert(method(stats,3,{intname,53}));assert(method(stats,10,{}));const auto previous=contents(profile);
    ccall("SteamAPI_RegisterCallback",{callbacks[1],1102});
    pump();const auto callbacks_before=deliveries.size();
    assert(method(stats,3,{intname,54}));commit_failures=1;
    assert(!method(stats,10,{}));pump();assert(deliveries.size()==callbacks_before);
    assert(contents(profile)==previous&&!std::filesystem::exists(backup)&&!std::filesystem::exists(temporary));
    preserve_failures=1;assert(!method(stats,10,{}));assert(contents(profile)==previous&&!std::filesystem::exists(backup));
    // Failed rollback retains the old complete bytes for the next load, never
    // publishing current in-memory stats as a successful StoreStats callback.
    commit_failures=1;rollback_failures=1;assert(!method(stats,10,{}));
    assert(!std::filesystem::exists(profile)&&contents(backup)==previous&&!std::filesystem::exists(temporary));
    rollback_failures=1;ccall("SteamAPI_Shutdown",{});assert(contents(backup)==previous);
    start();value(53);assert(contents(profile)==previous&&!std::filesystem::exists(backup));
    assert(method(stats,3,{intname,55}));assert(method(stats,10,{}));
#endif
    ccall("SteamAPI_Shutdown",{});const auto committed=contents(profile);
    std::filesystem::rename(profile,backup);put(temporary,"interrupted new data");
    start();assert(contents(profile)==committed&&!std::filesystem::exists(backup));assert(method(stats,10,{}));assert(!std::filesystem::exists(temporary));
    // Both complete files after interruption are ambiguous. Preserve both and
    // refuse writes until the user resolves/reloads instead of losing stats.
    put(backup,committed);const auto ambiguous=contents(profile);assert(!method(stats,10,{}));ccall("SteamAPI_Shutdown",{});
    start();assert(!method(stats,10,{}));assert(contents(profile)==ambiguous&&contents(backup)==committed);ccall("SteamAPI_Shutdown",{});std::filesystem::remove(backup);
    // An oversized or malformed input must not be truncated to default stats
    // on shutdown, and a partial record load must never overwrite the file.
    const std::vector<std::string> malformed={"WRC4_LOCAL_STATS_V1\nI \"races\" 7\nI \"broken\"", "WRONG_HEADER\n"};
    for(const auto& bytes:malformed){put(profile,bytes);start();assert(!method(stats,10,{}));ccall("SteamAPI_Shutdown",{});assert(contents(profile)==bytes);}
    {std::ofstream huge(profile,std::ios::binary);huge.seekp(16u<<20);huge.put('x');}
    start();assert(!method(stats,10,{}));ccall("SteamAPI_Shutdown",{});assert(std::filesystem::file_size(profile)==(16u<<20)+1);
    std::string records="WRC4_LOCAL_STATS_V1\n";for(unsigned i=0;i<=100000;i++)records+="I \"races\" 1\n";
    put(profile,records);start();assert(!method(stats,10,{}));ccall("SteamAPI_Shutdown",{});assert(contents(profile)==records);
    put(profile,committed);start();assert(method(stats,10,{}));ccall("SteamAPI_Shutdown",{});
    assert(!std::filesystem::exists(backup)&&!std::filesystem::exists(temporary)&&contents(asset)=="original fixture");
    std::puts("Offline Steam passed: guest ABI/callbacks, offline state, guarded bounded persistence, no-overwrite replacement, rollback and interrupted-save recovery");
}
