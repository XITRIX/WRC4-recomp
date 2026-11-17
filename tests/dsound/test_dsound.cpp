// Production DirectSound guest COM calls and mixer, using SDL's dummy backend.
// Disable only the automatic scheduling of SDL callbacks so PCM is deterministic.
#include "../../shims/audio/dsound.cpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <chrono>
#include <future>
#include <thread>

namespace {
uint32_t test_teb=0;
X86 cpu{};
uint32_t invoke_guest(uint32_t target,std::initializer_list<uint32_t> args,bool cdecl=false) {
    const uint32_t saved=cpu.esp;
    for(auto i=std::rbegin(args);i!=std::rend(args);++i)push32(&cpu,*i);
    push32(&cpu,rt::kReturnSentinel);
    auto fn=rt::lookup(target);assert(fn);fn(&cpu);
    assert(cpu.esp==saved-(cdecl?uint32_t(args.size())*4:0));
    cpu.esp=saved;return cpu.eax;
}
uint32_t api(const char* name,std::initializer_list<uint32_t> args) {
    const uint32_t target=shim::resolve_export("dsound.dll",name,0);assert(target);return invoke_guest(target,args);
}
uint32_t method(uint32_t guest,uint32_t slot,std::initializer_list<uint32_t> args) {
    // Build this+arguments without depending on rt::invoke's imbalance repair.
    const uint32_t saved=cpu.esp;
    for(auto i=std::rbegin(args);i!=std::rend(args);++i)push32(&cpu,*i);
    push32(&cpu,guest);push32(&cpu,rt::kReturnSentinel);
    auto fn=rt::lookup(rd32(rd32(guest)+slot*4));assert(fn);fn(&cpu);
    assert(cpu.esp==saved);return cpu.eax;
}
uint32_t kernel(const char* name,std::initializer_list<uint32_t> args) {
    const uint32_t target=shim::resolve_export("kernel32.dll",name,0);assert(target);return invoke_guest(target,args);
}
uint32_t guest_guid(const Guid& guid) {const uint32_t p=rt::heap_alloc(16);std::memcpy(rt::host_ptr(p),guid.data(),16);return p;}
uint32_t wave(uint16_t tag,uint16_t channels,uint16_t bits,uint32_t rate=48000) {
    const uint32_t p=rt::heap_alloc(18,true),align=channels*(bits/8);
    wr16(p,tag);wr16(p+2,channels);wr32(p+4,rate);wr32(p+8,rate*align);wr16(p+12,uint16_t(align));wr16(p+14,bits);return p;
}
uint32_t buffer(uint32_t ds,uint32_t format,uint32_t bytes,uint32_t flags) {
    const uint32_t desc=rt::heap_alloc(36,true),out=rt::heap_alloc(4,true);
    wr32(desc,36);wr32(desc+4,flags);wr32(desc+8,bytes);wr32(desc+16,format);
    assert(method(ds,3,{desc,out,0})==0);return rd32(out);
}
void pause_callbacks(const std::shared_ptr<Device>& d) {
    if(!d->stream)return;
    assert(SDL_PauseAudioStreamDevice(d->stream));
    assert(SDL_SetAudioStreamGetCallback(d->stream,nullptr,nullptr));
}
unsigned enumeration_count=0;bool enumerate_wide=false;
void enumeration(X86* c) {
    const shim::Args a{c};
    const std::string description=enumerate_wide?shim::from_utf16(a[1]):std::string(rt::host_str(a[1]));
    assert(!description.empty());
    if(!enumeration_count)assert(!a[0] && description=="Primary Sound Driver");
    else assert(a[0] && rd32(a[0])==0x53444C33u);
    ++enumeration_count;c->eax=enumeration_count<2;c->esp+=20;
}
}
extern "C" {
const RecompImageInfo recomp_image_info={"",0x400000,0x1000,0,0,0,0,0,0};
const RecompModule recomp_modules[]={{"WRC4.exe",&recomp_image_info,nullptr,0,nullptr,0,nullptr,0}};
const uint32_t recomp_module_count=1;
void recomp_resume_at(uint32_t) {std::abort();}
}
namespace rt {
uint32_t current_teb(){return test_teb;}uint32_t current_thread_id(){return 1;}
void log(const char*,...){}[[noreturn]]void fatal(const char*,...){std::abort();}
void set_guest_export_resolver(ImportResolver){}
uint32_t start_thread(uint32_t,uint32_t,uint32_t,bool,std::function<void(uint32_t)>){std::abort();}
int resume_thread(uint32_t){std::abort();}[[noreturn]]void exit_current_thread(uint32_t){std::abort();}
void trace_thread_scheduling(uint32_t,const char*,int32_t,uint32_t,uint32_t){}
uint32_t set_thread_priority(uint32_t,int32_t){return 50;}
uint32_t get_thread_priority(uint32_t,int32_t&){return 50;}
void apply_pending_thread_priority(){}
void raise_exception(X86*,uint32_t,uint32_t,uint32_t,uint32_t){std::abort();}
void rtl_unwind(X86*,uint32_t,uint32_t,uint32_t){std::abort();}
}
void test_spatial_audio();
int main() {
    assert(rt::mem_init());test_teb=rt::vm_alloc(0,0x1000,true);
    cpu.esp=rt::vm_alloc(0,0x10000,true)+0xF000;
    const uint32_t out=rt::heap_alloc(128,true);
    assert(SDL_SetHint(SDL_HINT_AUDIO_DRIVER,"this-driver-does-not-exist"));
    assert(api("DirectSoundCreate",{0,out,0})==NODRIVER && !rd32(out));
    assert(SDL_SetHint(SDL_HINT_AUDIO_DRIVER,"dummy"));
    assert(api("DirectSoundCreate",{0,out,0})==0);const uint32_t ds=rd32(out);
    auto device=object<Device>(ds);assert(device && !device->stream); // Capability probes acquire no playback hardware.
    assert(method(ds,0,{guest_guid(iid_device8),out})==0 && rd32(out)==ds);
    assert(method(ds,2,{})==1);
    assert(method(ds,0,{guest_guid(Guid{0xEF}),out})==NOINTERFACE && !rd32(out));
    wr32(out,96);assert(method(ds,4,{out})==0 && rd32(out+20)==0); // No invented hardware voices.
    assert(method(ds,6,{0,2})==0);
    const uint32_t cb=rt::alloc_thunk(enumeration);
    assert(api("DirectSoundEnumerateA",{cb,0})==0 && enumeration_count==2);
    enumeration_count=0;enumerate_wide=true;
    assert(invoke_guest(shim::resolve_export("dsound.dll",nullptr,3),{cb,0})==0 && enumeration_count==2);
    assert(api("GetDeviceID",{guest_guid(default_playback),out})==0 && rd32(out)==0x53444C33u);
    assert(api("DirectSoundCreate",{guest_guid(Guid{0x7F}),out,0})==NODRIVER && !rd32(out));

    const uint32_t mono=buffer(ds,wave(1,1,16),8,FREQUENCY|PAN|VOLUME|NOTIFY);
    assert(method(mono,5,{0,0,out})==0 && rd32(out)==18);
    assert(method(mono,5,{out+4,18,out})==0 && rd16(out+4)==1 && rd16(out+6)==1);
    assert(method(mono,11,{0,0,out,out+4,out+8,out+12,2})==0);
    const uint32_t first=rd32(out),first_bytes=rd32(out+4);
    assert(first_bytes==8 && !rd32(out+8) && !rd32(out+12));
    const int16_t samples[4]={16384,-16384,32767,0};std::memcpy(rt::host_ptr(first),samples,8);
    assert(object<Buffer>(mono)->storage->pcm[1]==0); // Locked writes are staged until Unlock.
    assert(method(mono,19,{first,8,0,0})==0);
    assert(method(mono,12,{0,0,1})==0);pause_callbacks(device);assert(method(mono,13,{0})==0);
    float mixed[16]{};device->render(mixed,4);
    assert(std::abs(mixed[0]-.5f)<1e-6f && std::abs(mixed[1]-.5f)<1e-6f);
    assert(std::abs(mixed[2]+.5f)<1e-6f && mixed[4]>.99f && mixed[6]==0);
    assert(method(mono,9,{out})==0 && (rd32(out)&5)==5);
    assert(method(mono,15,{uint32_t(-2000)})==0 && method(mono,16,{10000})==0 && method(mono,17,{24000})==0);
    assert(method(mono,13,{0})==0);device->render(mixed,2);
    assert(std::abs(mixed[1]-.05f)<1e-5f && std::abs(mixed[0])<1e-5f && std::abs(mixed[3])<1e-6f);
    assert(method(mono,4,{out,out+4})==0 && rd32(out)==2 && rd32(out+4)<8);
    assert(method(mono,6,{out})==0 && int32_t(rd32(out))==-2000);
    assert(method(mono,7,{out})==0 && rd32(out)==10000);
    assert(method(mono,8,{out})==0 && rd32(out)==24000);
    assert(method(mono,18,{})==0);
    assert(method(mono,15,{0})==0 && method(mono,16,{0})==0 && method(mono,17,{0})==0);
    assert(method(mono,13,{8})==INVALID);
    assert(method(mono,11,{6,4,out,out+4,out+8,out+12,0})==0);
    assert(rd32(out+4)==2 && rd32(out+12)==2);
    wr16(rd32(out),8192);wr16(rd32(out+8),uint16_t(-8192));
    assert(method(mono,19,{rd32(out),2,rd32(out+8),2})==0);
    assert(method(ds,5,{mono,out})==0);const uint32_t duplicate=rd32(out);
    assert(method(duplicate,12,{0,0,1})==0);pause_callbacks(device);assert(method(duplicate,13,{0})==0);
    device->render(mixed,4);assert(std::abs(mixed[0]+.25f)<1e-6f && std::abs(mixed[6]-.25f)<1e-6f);
    assert(method(duplicate,18,{})==0);

    const uint32_t start=kernel("CreateEventW",{0,0,0,0}),stop=kernel("CreateEventW",{0,0,0,0});
    assert(method(mono,0,{guest_guid(iid_notify),out})==0);const uint32_t notification=rd32(out);
    assert(method(notification,0,{guest_guid(iid_unknown),out})==0 && rd32(out)==mono);
    assert(method(mono,2,{})==2); // Original reference + notify's canonical-IUnknown lifetime.
    wr32(out,0);wr32(out+4,start);wr32(out+8,0xFFFFFFFFu);wr32(out+12,stop);
    assert(method(notification,3,{2,out})==0);
    assert(method(mono,13,{0})==0 && method(mono,12,{0,0,0})==0);pause_callbacks(device);
    device->render(mixed,4);
    assert(kernel("WaitForSingleObject",{start,0})==0 && kernel("WaitForSingleObject",{stop,0})==0);
    assert(method(mono,9,{out})==0 && !(rd32(out)&1));
    assert(method(notification,2,{})==0);
    assert(method(mono,2,{})==0 && method(duplicate,2,{})==0);

    // IEEE float stereo takes the same real playback path and clamps NaNs.
    const uint32_t floating=buffer(ds,wave(3,2,32),16,FREQUENCY|PAN|VOLUME);
    assert(method(floating,11,{0,0,out,out+4,out+8,out+12,2})==0);
    const float values[4]={.125f,-.25f,.5f,-.75f};std::memcpy(rt::host_ptr(rd32(out)),values,sizeof(values));
    assert(method(floating,19,{rd32(out),16,0,0})==0);
    assert(method(floating,12,{0,0,1})==0);pause_callbacks(device);assert(method(floating,13,{0})==0);
    device->render(mixed,2);for(int i=0;i<4;++i)assert(std::abs(mixed[i]-values[i])<1e-6f);
    audio_callback(device.get(),device->stream,64,64);assert(SDL_GetAudioStreamQueued(device->stream)>0);
    assert(method(floating,18,{})==0 && method(floating,2,{})==0);
    assert(method(ds,2,{})==0);assert(!device->stream);device.reset();
    // A live SDL callback must finish before the final guest Release returns.
    // Keeping a host shared_ptr models a transient mixer owner: closure must
    // follow guest object lifetimes, not wait for a C++ destructor on that owner.
    struct Gate { Device* device;std::atomic<bool> entered{false},open{false}; };
    for(unsigned iteration=0;iteration<16;++iteration){
        assert(api("DirectSoundCreate",{0,out,0})==0);uint32_t probe=rd32(out);
        auto live=object<Device>(probe);assert(live&&!live->stream);
        uint32_t sound=buffer(probe,wave(1,1,16),4800,0);
        assert(live->ensure_stream());Gate gate{live.get()};
        assert(SDL_SetAudioStreamGetCallback(live->stream,[](void* value,SDL_AudioStream* stream,int additional,int total){
            auto& g=*static_cast<Gate*>(value);g.entered=true;
            while(!g.open.load())std::this_thread::yield();
            audio_callback(g.device,stream,additional,total);
        },&gate));
        assert(method(sound,12,{0,0,1})==0);
        for(unsigned i=0;i<200&&!gate.entered;++i)std::this_thread::sleep_for(std::chrono::milliseconds(5));
        assert(gate.entered);
        std::atomic<bool> releasing{false};
        auto close=std::async(std::launch::async,[&]{releasing=true;assert(release_object(probe)==0);assert(release_object(sound)==0);});
        while(!releasing.load())std::this_thread::yield();
        assert(close.wait_for(std::chrono::milliseconds(10))==std::future_status::timeout);
        gate.open=true;
        assert(close.wait_for(std::chrono::seconds(2))==std::future_status::ready);close.get();
        assert(!live->stream);
    }
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    test_spatial_audio();
    puts("PASS: real PCM mixer, SDL stream, guest COM32/ordinal ABI, ring locks, controls, notifications and spatial math");
}

void test_spatial_audio() {
    auto bits=[](float value){uint32_t result;std::memcpy(&result,&value,4);return result;};
    auto put_float=[&](uint32_t p,float value){wr32(p,bits(value));};
    auto read_float=[](uint32_t p){float result;uint32_t raw=rd32(p);std::memcpy(&result,&raw,4);return result;};
    auto spatial=[&](const char* name,std::initializer_list<uint32_t> args){
        const uint32_t target=shim::resolve_export("x3daudio1_7.dll",name,0);assert(target);return invoke_guest(target,args,true);
    };
    const uint32_t instance=rt::heap_alloc(24,true),listener=rt::heap_alloc(52,true),emitter=rt::heap_alloc(100,true);
    const uint32_t settings=rt::heap_alloc(52,true),matrix=rt::heap_alloc(64,true),delay=rt::heap_alloc(12,true);
    wr32(instance+20,0xAABBCCDD);
    assert(spatial("X3DAudioInitialize",{3,bits(343.5f),instance})==0 && rd32(instance+20)==0xAABBCCDD);
    assert(spatial("X3DAudioInitialize",{0,bits(343.5f),instance})==0x80070057u);
    assert(spatial("X3DAudioInitialize",{3,bits(-1.0f),instance})==0x80070057u);
    assert(spatial("X3DAudioInitialize",{3,bits(343.5f),instance})==0);
    put_float(listener+8,1);put_float(listener+16,1); // Front +Z, top +Y.
    put_float(emitter+12,1);put_float(emitter+20,1);
    put_float(emitter+36,10); // Source ten units in front.
    wr32(emitter+60,1);put_float(emitter+92,1);put_float(emitter+96,1);
    wr32(settings,matrix);wr32(settings+4,delay);wr32(settings+8,1);wr32(settings+12,2);
    wr32(settings+48,0xAABBCCDD);wr32(matrix+8,0xAABBCCDD);wr32(delay+8,0xAABBCCDD);
    const uint32_t all=0x7F;
    spatial("X3DAudioCalculate",{instance,listener,emitter,all,settings});
    assert(std::abs(read_float(settings+36)-10.0f)<1e-5f && std::abs(read_float(settings+28)-1.0f)<1e-5f);
    assert(read_float(matrix)>0 && std::abs(read_float(matrix)-read_float(matrix+4))<1e-5f);
    assert(read_float(delay)>=0 && read_float(delay+4)>=0 && rd32(delay+8)==0xAABBCCDD);
    assert(rd32(settings+48)==0xAABBCCDD && rd32(matrix+8)==0xAABBCCDD);
    put_float(emitter+28,10);put_float(emitter+36,0); // Move source right.
    spatial("X3DAudioCalculate",{instance,listener,emitter,1,settings});
    assert(read_float(matrix+4)>read_float(matrix));
    put_float(emitter+28,0);put_float(emitter+36,10);put_float(emitter+48,-50); // Moving toward listener.
    spatial("X3DAudioCalculate",{instance,listener,emitter,0x20,settings});assert(read_float(settings+28)>1);
    put_float(emitter+48,50);
    spatial("X3DAudioCalculate",{instance,listener,emitter,0x20,settings});assert(read_float(settings+28)<1);
    const uint32_t curve=rt::heap_alloc(8,true),points=rt::heap_alloc(16,true);
    wr32(curve,points);wr32(curve+4,2);put_float(points,0);put_float(points+4,1);put_float(points+8,1);put_float(points+12,0);
    wr32(emitter+72,curve);put_float(emitter+92,20); // distance/scaler = .5, volume curve = .5.
    spatial("X3DAudioCalculate",{instance,listener,emitter,1,settings});
    const float attenuated=read_float(matrix)+read_float(matrix+4);assert(std::abs(attenuated-.5f)<1e-4f);
    // Invalid guest pointers and NaNs must not reach the audio graph or touch outputs.
    wr32(matrix,0x12345678);put_float(emitter+28,std::nanf(""));
    spatial("X3DAudioCalculate",{instance,listener,emitter,1,settings});assert(rd32(matrix)==0x12345678);
    put_float(emitter+28,0);wr32(settings,0);
    spatial("X3DAudioCalculate",{instance,listener,emitter,1,settings});assert(rd32(matrix)==0x12345678);
    wr32(settings,matrix);
    // A multichannel emitter containing LFE is valid even with stereo output;
    // it must drop LFE rather than index a nonexistent destination channel.
    const uint32_t azimuths=rt::heap_alloc(8,true);put_float(azimuths,0);put_float(azimuths+4,6.283185307f);
    wr32(emitter+60,2);wr32(emitter+68,azimuths);wr32(settings+8,2);
    spatial("X3DAudioCalculate",{instance,listener,emitter,1,settings});
    assert(read_float(matrix+4)==0 && read_float(matrix+12)==0);
    assert(std::isfinite(read_float(matrix)) && std::isfinite(read_float(matrix+8)));
}
