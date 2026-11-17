// Local, offline Steamworks compatibility for the WRC4 Steam interface versions.
// This does not connect to Steam or upload statistics. Online/session/overlay/DLC
// operations report unavailable. Guest methods are MSVC x86 thiscall (ECX=this),
// while exported SteamAPI_* entry points are cdecl.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>
#include <fcntl.h>
#include <unistd.h>

#include "../shim.h"
#include "../vfs.h"

using namespace shim;
#if defined(WRC4_TEST_STEAM_RENAME)
namespace shim::steam_test {int commit_failures=0,rollback_failures=0,preserve_failures=0;}
#endif
namespace {
constexpr uint32_t kAppId = 256330;
// Synthetic local profile; never used as an authenticated online identity.
constexpr uint64_t kLocalUser = 0x0110000100000001ull;
constexpr uint32_t kStatsReceived=1101,kStatsStored=1102,kAchievementStored=1103;
constexpr uint64_t kMaxProfileBytes=16u<<20;
constexpr size_t kMaxProfileRecords=100000;
struct Stat { bool floating=false; uint32_t bits=0; };
struct Rate { double count=0, seconds=0; };
struct Event { uint32_t id; std::string name; uint32_t current=0,maximum=0; };
std::mutex g_mu;
bool g_initialized=false,g_stats_ready=false;
bool g_profile_valid=true;
uint32_t g_stats=0,g_utils=0,g_user=0,g_apps=0;
std::chrono::steady_clock::time_point g_started;
std::filesystem::path g_profile;
std::map<std::string,Stat> g_values;
std::map<std::string,Rate> g_rates;
std::map<std::string,uint32_t> g_achievements; // unlock Unix time, zero = locked
std::set<std::string> g_pending_achievements;
std::map<uint32_t,uint32_t> g_callbacks; // guest CCallbackBase* -> callback ID
std::vector<Event> g_events;
std::map<std::string,uint32_t> g_strings;

bool ready() { return g_initialized && g_stats_ready; }
std::string name_arg(const Args& a,unsigned i) {
    if(!a[i])return {};
    const char* p=a.str(i);const size_t n=strnlen(p,256);
    if(!n||n==256)return {};
    for(size_t j=0;j<n;j++)if(static_cast<unsigned char>(p[j])<32)return {};
    return std::string(p,n);
}
uint32_t string_pointer(const std::string& s) {
    auto [it,inserted]=g_strings.try_emplace(s,0);
    if(inserted){it->second=rt::heap_alloc(uint32_t(s.size()+1),true);std::memcpy(rt::host_ptr(it->second),s.c_str(),s.size()+1);}
    return it->second;
}
std::filesystem::path profile_path() {
    return std::filesystem::path(vfs::data_dir())/"steam-offline.txt";
}
int rename_profile(const std::filesystem::path& from,const std::filesystem::path& to) {
#if defined(WRC4_TEST_STEAM_RENAME)
    // Model HOS fsFsRenameFile without changing production rename semantics.
    if(std::filesystem::exists(to)){errno=EEXIST;return -1;}
    int* failures=from.extension()==".tmp"?&shim::steam_test::commit_failures:
        from.extension()==".wrc4-backup"?&shim::steam_test::rollback_failures:
        to.extension()==".wrc4-backup"?&shim::steam_test::preserve_failures:nullptr;
    if(failures&&*failures){--*failures;errno=EIO;return -1;}
#endif
    return std::rename(from.c_str(),to.c_str());
}
bool profile_file(const std::filesystem::path& path,bool& exists) {
    if(!vfs::writable_host_path(path.string()))return false;
    std::error_code ec;const auto state=std::filesystem::symlink_status(path,ec);
    exists=state.type()!=std::filesystem::file_type::not_found;
    if(ec==std::errc::no_such_file_or_directory){exists=false;return true;}
    if(ec)return false;
    if(!exists)return true;
    if(state.type()!=std::filesystem::file_type::regular)return false;
    const auto size=std::filesystem::file_size(path,ec);
    return !ec&&size<=kMaxProfileBytes;
}
bool profile_paths() {
    bool exists=false;
    for(const auto& path:{g_profile,std::filesystem::path(g_profile.string()+".tmp"),std::filesystem::path(g_profile.string()+".wrc4-backup")})
        if(!profile_file(path,exists)){rt::log("offline Steam: profile path is not writable private regular data: %s",path.c_str());return false;}
    return true;
}
bool recover_profile() {
    if(!profile_paths())return false;
    const auto backup=std::filesystem::path(g_profile.string()+".wrc4-backup");bool saved=false,current=false;
    if(!profile_file(backup,saved)||!profile_file(g_profile,current))return false;
    if(!saved)return true;
    if(current){rt::log("offline Steam: interrupted save has both profile and backup; preserving both");return false;}
    if(rename_profile(backup,g_profile)!=0){rt::log("offline Steam: cannot restore retained profile: %s",std::strerror(errno));return false;}
    vfs::invalidate(g_profile.parent_path().string());return true;
}
void load_profile() {
    g_values.clear();g_rates.clear();g_achievements.clear();g_pending_achievements.clear();
    g_profile_valid=false;
    if(!recover_profile())return;
    bool exists=false;if(!profile_file(g_profile,exists))return;
    if(!exists){g_profile_valid=true;return;}
    std::ifstream in(g_profile);std::string header;
    if(!std::getline(in,header)||header!="WRC4_LOCAL_STATS_V1")return;
    std::map<std::string,Stat> values;std::map<std::string,Rate> rates;std::map<std::string,uint32_t> achievements;
    char kind;std::string name;size_t records=0;
    for(;;){
        in>>std::ws;if(in.bad())return;
        if(in.eof()){g_values.swap(values);g_rates.swap(rates);g_achievements.swap(achievements);g_profile_valid=true;return;}
        if(records++>=kMaxProfileRecords||!(in>>kind>>std::quoted(name))||name.empty()||name.size()>255||
           std::any_of(name.begin(),name.end(),[](unsigned char ch){return ch<32;}))return;
        if(kind=='I'||kind=='F'){uint32_t value;if(!(in>>value))return;values[name]={kind=='F',value};}
        else if(kind=='A'){uint32_t time;if(!(in>>time))return;achievements[name]=time;}
        else if(kind=='R'){Rate r;if(!(in>>r.count>>r.seconds)||!std::isfinite(r.count)||!std::isfinite(r.seconds)||r.seconds<=0)return;rates[name]=r;}
        else return;
    }
}
bool save_profile() {
    if(!g_profile_valid){rt::log("offline Steam: refusing to overwrite an unreadable or interrupted profile; reload after recovery");return false;}
    const auto temp=std::filesystem::path(g_profile.string()+".tmp"),backup=std::filesystem::path(g_profile.string()+".wrc4-backup");
    if(!recover_profile())return false;
    if(g_values.size()>kMaxProfileRecords||g_achievements.size()>kMaxProfileRecords-g_values.size()||
       g_rates.size()>kMaxProfileRecords-g_values.size()-g_achievements.size()){
        rt::log("offline Steam: profile exceeds 100000 records");return false;
    }
    std::error_code ec;std::filesystem::create_directories(g_profile.parent_path(),ec);
    if(ec){rt::log("offline Steam: cannot create profile directory: %s",ec.message().c_str());return false;}
    if(!profile_paths())return false;
    std::ostringstream out;out<<"WRC4_LOCAL_STATS_V1\n";
        for(const auto& [name,s]:g_values)out<<(s.floating?'F':'I')<<' '<<std::quoted(name)<<' '<<s.bits<<'\n';
        for(const auto& [name,time]:g_achievements)out<<"A "<<std::quoted(name)<<' '<<time<<'\n';
        out<<std::setprecision(17);for(const auto& [name,r]:g_rates)out<<"R "<<std::quoted(name)<<' '<<r.count<<' '<<r.seconds<<'\n';
    const auto bytes=out.str();if(!out||bytes.size()>kMaxProfileBytes){rt::log("offline Steam: serialized profile exceeds 16 MiB");return false;}
    // A leftover uncommitted temporary is disposable, after the same alias
    // checks used for the destination. Exclusive creation never follows a link.
    bool exists=false;if(!profile_file(temp,exists))return false;
    if(exists&&std::remove(temp.c_str())!=0)return false;
    const int fd=::open(temp.c_str(),O_WRONLY|O_CREAT|O_EXCL,0600);if(fd<0)return false;
    struct Cleanup {std::filesystem::path path;~Cleanup(){bool exists=false;if(!path.empty()&&profile_file(path,exists)&&exists)std::remove(path.c_str());}} cleanup{temp};
    size_t offset=0;bool complete=true;
    while(offset<bytes.size()){
        const auto count=::write(fd,bytes.data()+offset,bytes.size()-offset);
        if(count<0&&errno==EINTR)continue;
        if(count<=0){complete=false;break;}offset+=size_t(count);
    }
    if(::close(fd)!=0)complete=false;if(!complete||!profile_paths())return false;
    if(rename_profile(temp,g_profile)!=0){
        const int failure=errno;
        if(failure!=EEXIST&&failure!=ENOTEMPTY){rt::log("offline Steam: cannot save profile: %s",std::strerror(failure));return false;}
        bool current=false,saved=false;
        if(!profile_paths()||!profile_file(g_profile,current)||!current||!profile_file(backup,saved)||saved)return false;
        if(rename_profile(g_profile,backup)!=0){rt::log("offline Steam: cannot preserve previous profile: %s",std::strerror(errno));return false;}
        if(!profile_paths()||rename_profile(temp,g_profile)!=0){
            const int commit_error=errno;
            if(!profile_paths()||!profile_file(g_profile,current)||current||rename_profile(backup,g_profile)!=0)
                rt::log("offline Steam: commit and rollback failed; retained backup: %s",backup.c_str());
            else rt::log("offline Steam: save failed; previous profile restored: %s",std::strerror(commit_error));
            return false;
        }
        cleanup.path.clear();
        if(!profile_paths()||std::remove(backup.c_str())!=0){rt::log("offline Steam: profile saved but backup cleanup failed");return false;}
    }
    cleanup.path.clear();vfs::invalidate(g_profile.parent_path().string());return true;
}

// thiscall excludes ECX=this from the stack argument count. A 64-bit scalar
// return uses EDX:EAX; ordinary 32-bit results naturally have a zero high word.
template<unsigned N,uint64_t (*Fn)(X86*,const Args&)>void method(X86* c) {
    const Args a{c};const uint64_t r=Fn(c,a);c->eax=uint32_t(r);c->edx=uint32_t(r>>32);c->esp+=4+4*N;
}
template<unsigned Interface,unsigned Slot>void unknown_method(X86* c) {
    static constexpr const char* names[]={"SteamUserStats011","SteamUtils006","SteamUser017","SteamApps006"};
    rt::fatal("offline %s: unsupported vtable slot %u (this %08X, caller %08X)",names[Interface],Slot,c->ecx,rd32(c->esp));
}
template<unsigned Interface,size_t...I>std::array<recomp_fn,sizeof...(I)> unknown_table(std::index_sequence<I...>) {return {&unknown_method<Interface,I>...};}
template<unsigned Interface>uint32_t new_interface() {
    const auto methods=unknown_table<Interface>(std::make_index_sequence<64>{});
    const uint32_t table=rt::heap_alloc(uint32_t(methods.size()*4),true),object=rt::heap_alloc(4,true);
    for(unsigned i=0;i<methods.size();i++)wr32(table+4*i,rt::alloc_thunk(methods[i]));wr32(object,table);return object;
}
void install(uint32_t object,unsigned slot,recomp_fn fn){wr32(rd32(object)+4*slot,rt::alloc_thunk(fn));}
uint64_t zero(X86*,const Args&){return 0;}
uint64_t one(X86*,const Args&){return 1;}
uint64_t app_id(X86*,const Args&){return kAppId;}
uint64_t request_stats(X86*,const Args&){std::lock_guard lock(g_mu);if(!g_initialized)return 0;g_stats_ready=true;g_events.push_back({kStatsReceived,{}});return 1;}
uint64_t get_stat(const Args& a,bool floating){std::lock_guard lock(g_mu);const auto name=name_arg(a,0);if(!ready()||name.empty()||!a[1])return 0;auto [it,added]=g_values.try_emplace(name,Stat{floating,0});if(it->second.floating!=floating)return 0;wr32(a[1],it->second.bits);return 1;}
uint64_t get_int(X86*,const Args&a){return get_stat(a,false);}
uint64_t get_float(X86*,const Args&a){return get_stat(a,true);}
uint64_t set_stat(const Args& a,bool floating){std::lock_guard lock(g_mu);const auto name=name_arg(a,0);if(!ready()||name.empty())return 0;if(floating){float v;uint32_t b=a[1];std::memcpy(&v,&b,4);if(!std::isfinite(v))return 0;}auto it=g_values.find(name);if(it!=g_values.end()&&it->second.floating!=floating)return 0;g_values[name]={floating,a[1]};return 1;}
uint64_t set_int(X86*,const Args&a){return set_stat(a,false);}
uint64_t set_float(X86*,const Args&a){return set_stat(a,true);}
uint64_t update_rate(X86*,const Args&a){
    std::lock_guard lock(g_mu);const auto name=name_arg(a,0);if(!ready()||name.empty())return 0;
    float count;uint32_t bits=a[1];std::memcpy(&count,&bits,4);const uint64_t dbits=uint64_t(a[2])|(uint64_t(a[3])<<32);double seconds;std::memcpy(&seconds,&dbits,8);
    if(!std::isfinite(count)||!std::isfinite(seconds)||seconds<=0)return 0;auto& r=g_rates[name];r.count+=count;r.seconds+=seconds;
    const float value=float(r.count/r.seconds);uint32_t out;std::memcpy(&out,&value,4);g_values[name]={true,out};return 1;
}
uint64_t get_achievement(X86*,const Args&a){std::lock_guard lock(g_mu);const auto name=name_arg(a,0);if(!ready()||name.empty()||!a[1])return 0;wr8(a[1],g_achievements[name]!=0);return 1;}
uint64_t set_achievement(X86*,const Args&a){std::lock_guard lock(g_mu);const auto name=name_arg(a,0);if(!ready()||name.empty()||name.size()>127)return 0;auto& time=g_achievements[name];if(!time){time=std::max<uint32_t>(1,uint32_t(std::time(nullptr)));g_pending_achievements.insert(name);}return 1;}
uint64_t clear_achievement(X86*,const Args&a){std::lock_guard lock(g_mu);const auto name=name_arg(a,0);if(!ready()||name.empty())return 0;g_achievements[name]=0;g_pending_achievements.erase(name);return 1;}
uint64_t get_achievement_time(X86*,const Args&a){std::lock_guard lock(g_mu);const auto name=name_arg(a,0);if(!ready()||name.empty()||!a[1]||!a[2])return 0;const uint32_t time=g_achievements[name];wr8(a[1],time!=0);wr32(a[2],time);return 1;}
uint64_t store_stats(X86*,const Args&){std::lock_guard lock(g_mu);if(!ready()||!save_profile())return 0;g_events.push_back({kStatsStored,{}});for(const auto& name:g_pending_achievements)g_events.push_back({kAchievementStored,name});g_pending_achievements.clear();return 1;}
uint64_t achievement_attribute(X86*,const Args&a){std::lock_guard lock(g_mu);const auto name=name_arg(a,0),key=name_arg(a,1);return string_pointer(key=="name"?name:key=="hidden"?"0":"");}
uint64_t achievement_progress(X86*,const Args&a){std::lock_guard lock(g_mu);const auto name=name_arg(a,0);if(!ready()||name.empty()||name.size()>127||!a[2]||a[1]>=a[2])return 0;g_achievements.try_emplace(name,0);g_events.push_back({kAchievementStored,name,a[1],a[2]});return 1;}
uint64_t achievement_count(X86*,const Args&){std::lock_guard lock(g_mu);return ready()?g_achievements.size():0;}
uint64_t achievement_name(X86*,const Args&a){std::lock_guard lock(g_mu);if(!ready()||a[0]>=g_achievements.size())return 0;auto it=g_achievements.begin();std::advance(it,a[0]);return string_pointer(it->first);}
uint64_t reset_stats(X86*,const Args&a){std::lock_guard lock(g_mu);if(!ready())return 0;g_values.clear();g_rates.clear();if(a[0]){for(auto& [name,time]:g_achievements)time=0;g_pending_achievements.clear();}return 1;}
uint64_t user_stat_unavailable(X86*,const Args&a){if(a[3])wr32(a[3],0);return 0;}
uint64_t user_achievement_unavailable(X86*,const Args&a){if(a[3])wr8(a[3],0);return 0;}
uint64_t user_achievement_time_unavailable(X86*,const Args&a){if(a[3])wr8(a[3],0);if(a[4])wr32(a[4],0);return 0;}
uint64_t seconds_active(X86*,const Args&){std::lock_guard lock(g_mu);return uint64_t(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now()-g_started).count());}
uint64_t unix_time(X86*,const Args&){return uint32_t(std::time(nullptr));}
uint64_t country(X86*,const Args&){std::lock_guard lock(g_mu);return string_pointer("ZZ");}
uint64_t language(X86*,const Args&){std::lock_guard lock(g_mu);return string_pointer("english");}
uint64_t languages(X86*,const Args&){std::lock_guard lock(g_mu);return string_pointer("english,french,italian,german,spanish");}
uint64_t no_image(X86*,const Args&a){if(a[1])wr32(a[1],0);if(a[2])wr32(a[2],0);return 0;}
uint64_t no_ip(X86*,const Args&a){if(a[0])wr32(a[0],0);if(a[1])wr16(a[1],0);return 0;}
uint64_t battery(X86*,const Args&){return 255;}
uint64_t no_call(X86*,const Args&a){if(a[2])wr8(a[2],1);return 0;}
uint64_t call_failure(X86*,const Args&){return 2; /* invalid handle */}
uint64_t no_call_result(X86*,const Args&a){if(a[5])wr8(a[5],1);return 0;}
// CSteamID is a non-POD MSVC x86 return: caller supplies the return object's
// address on the stack; the callee writes eight bytes and returns that pointer.
uint64_t local_user(X86*,const Args&a){if(!a[0])return 0;wr64(a[0],kLocalUser);return a[0];}
uint64_t subscribed_app(X86*,const Args&a){return a[0]==kAppId;}
uint64_t no_dlc_data(X86*,const Args&a){if(a[1])wr32(a[1],0);if(a[2])wr8(a[2],0);if(a[3]&&a[4])wr8(a[3],0);return 0;}
void init_interfaces(){
    if(g_stats)return;
    g_stats=new_interface<0>();g_utils=new_interface<1>();g_user=new_interface<2>();g_apps=new_interface<3>();
#define M(obj,slot,n,fn) install(obj,slot,&method<n,fn>)
    M(g_stats,0,0,request_stats);M(g_stats,1,2,get_int);M(g_stats,2,2,get_float);M(g_stats,3,2,set_int);M(g_stats,4,2,set_float);M(g_stats,5,4,update_rate);
    M(g_stats,6,2,get_achievement);M(g_stats,7,1,set_achievement);M(g_stats,8,1,clear_achievement);M(g_stats,9,3,get_achievement_time);M(g_stats,10,0,store_stats);
    M(g_stats,11,1,zero);M(g_stats,12,2,achievement_attribute);M(g_stats,13,3,achievement_progress);M(g_stats,14,0,achievement_count);M(g_stats,15,1,achievement_name);
    M(g_stats,16,2,zero);M(g_stats,17,4,user_stat_unavailable);M(g_stats,18,4,user_stat_unavailable);M(g_stats,19,4,user_achievement_unavailable);M(g_stats,20,5,user_achievement_time_unavailable);M(g_stats,21,1,reset_stats);
    M(g_utils,0,0,seconds_active);M(g_utils,1,0,seconds_active);M(g_utils,2,0,one);M(g_utils,3,0,unix_time);M(g_utils,4,0,country);M(g_utils,5,3,no_image);M(g_utils,6,3,zero);M(g_utils,7,2,no_ip);
    M(g_utils,8,0,battery);M(g_utils,9,0,app_id);M(g_utils,10,1,zero);M(g_utils,11,3,no_call);M(g_utils,12,2,call_failure);M(g_utils,13,6,no_call_result);M(g_utils,14,0,zero);M(g_utils,15,0,zero);M(g_utils,16,1,zero);M(g_utils,17,0,zero);M(g_utils,18,0,zero);
    M(g_user,0,0,one);M(g_user,1,0,zero);M(g_user,2,1,local_user);
    M(g_apps,0,0,one);M(g_apps,1,0,zero);M(g_apps,2,0,zero);M(g_apps,3,0,zero);M(g_apps,4,0,language);M(g_apps,5,0,languages);M(g_apps,6,1,subscribed_app);M(g_apps,7,1,zero);M(g_apps,8,1,zero);M(g_apps,9,0,zero);M(g_apps,10,0,zero);M(g_apps,11,5,no_dlc_data);
#undef M
}
uint32_t callback_payload(const Event& event,uint32_t size){
    const bool small=size==(event.id==kStatsReceived?20:event.id==kStatsStored?12:148);
    const uint32_t expected=event.id==kStatsReceived?(small?20:24):event.id==kStatsStored?(small?12:16):(small?148:152);
    if(size!=expected)return 0;
    const uint32_t p=rt::heap_alloc(size,true);wr64(p,kAppId);
    if(event.id==kStatsReceived){wr32(p+8,1);wr64(p+(small?12:16),kLocalUser);}
    else if(event.id==kStatsStored)wr32(p+8,1);
    else{wr8(p+8,0);std::memcpy(rt::host_ptr(p+9),event.name.c_str(),std::min<size_t>(event.name.size()+1,128));wr32(p+140,event.current);wr32(p+144,event.maximum);}
    return p;
}
void pump_callbacks(X86* cpu){
    static thread_local bool pumping=false;if(pumping)return;
    struct Guard{bool& value;explicit Guard(bool&v):value(v){value=true;}~Guard(){value=false;}}guard(pumping);
    std::vector<Event> events;{std::lock_guard lock(g_mu);if(!g_initialized)return;events.swap(g_events);}
    for(const auto& event:events){
        std::vector<uint32_t> callbacks;{std::lock_guard lock(g_mu);for(auto [object,id]:g_callbacks)if(id==event.id)callbacks.push_back(object);}
        for(uint32_t object:callbacks){
            {std::lock_guard lock(g_mu);auto it=g_callbacks.find(object);if(it==g_callbacks.end()||it->second!=event.id)continue;}
            // MSVC orders the overloaded CCallbackBase virtuals as
            // Run(void*, bool, SteamAPICall_t), Run(void*), then GetCallbackSizeBytes.
            // Broadcast callbacks have no asynchronous-call handle and use slot 1;
            // slot 0 consumes four stack words, including the 64-bit handle.
            const uint32_t table=rd32(object),size_fn=rd32(table+8),run_fn=rd32(table+4);cpu->ecx=object;
            const uint32_t size=rt::invoke(cpu,size_fn,{},true),payload=callback_payload(event,size);
            if(!payload){rt::log("offline Steam callback %u: unsupported guest payload size %u",event.id,size);continue;}
            cpu->ecx=object;rt::invoke(cpu,run_fn,{payload},true);rt::heap_free(payload);
        }
    }
}
}

CDECL(steam_api,SteamAPI_Init){std::lock_guard lock(g_mu);if(g_initialized)return 1;init_interfaces();g_profile=profile_path();load_profile();g_started=std::chrono::steady_clock::now();g_initialized=true;g_stats_ready=false;rt::log("Steamworks: local offline profile; online services, overlay and DLC unavailable");return 1;}
CDECL(steam_api,SteamAPI_InitSafe){return imp_steam_api_SteamAPI_Init_impl(c,a);}
CDECL(steam_api,SteamAPI_Shutdown){std::lock_guard lock(g_mu);if(g_initialized)save_profile();for(auto [object,id]:g_callbacks)wr8(object+4,rd8(object+4)&~1u);g_callbacks.clear();g_events.clear();g_initialized=false;g_stats_ready=false;return 0;}
CDECL(steam_api,SteamAPI_RunCallbacks){pump_callbacks(c);return 0;}
CDECL(steam_api,SteamAPI_RegisterCallback){std::lock_guard lock(g_mu);if(a[0]){g_callbacks[a[0]]=a[1];wr8(a[0]+4,rd8(a[0]+4)|1);wr32(a[0]+8,a[1]);}return 0;}
CDECL(steam_api,SteamAPI_UnregisterCallback){std::lock_guard lock(g_mu);if(a[0]){g_callbacks.erase(a[0]);wr8(a[0]+4,rd8(a[0]+4)&~1u);}return 0;}
CDECL(steam_api,SteamAPI_IsSteamRunning){return 0;}
CDECL(steam_api,SteamAPI_GetHSteamUser){std::lock_guard lock(g_mu);return g_initialized?1:0;}
CDECL(steam_api,SteamAPI_GetHSteamPipe){std::lock_guard lock(g_mu);return g_initialized?1:0;}
CDECL(steam_api,SteamUserStats){std::lock_guard lock(g_mu);return g_initialized?g_stats:0;}
CDECL(steam_api,SteamUtils){std::lock_guard lock(g_mu);return g_initialized?g_utils:0;}
CDECL(steam_api,SteamUser){std::lock_guard lock(g_mu);return g_initialized?g_user:0;}
CDECL(steam_api,SteamApps){std::lock_guard lock(g_mu);return g_initialized?g_apps:0;}
