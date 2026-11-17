// DirectSound's 32-bit COM ABI, mixed to an actual SDL3 playback stream.
// API layouts/ordinals: Wine include/dsound.h and dlls/dsound/dsound.spec.
// Unsupported hardware/3D/effect controls return errors, never silent devices.
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>
#include "../guest_com.h"

using namespace shim;
namespace {
constexpr uint32_t OK=0, INVALID=0x80070057u, NOINTERFACE=0x80004002u,
    UNSUPPORTED=0x80004001u, NODRIVER=0x88780078u, CONTROL=0x8878001Eu,
    BADFORMAT=0x88780064u, INVALIDCALL=0x88780032u, PRIORITY=0x88780046u,
    NOMEMORY=0x8007000Eu, ALREADY=0x88780082u;
constexpr uint32_t PRIMARY=1, HARDWARE=4, SOFTWARE=8, CTRL3D=0x10,
    FREQUENCY=0x20, PAN=0x40, VOLUME=0x80, NOTIFY=0x100, FX=0x200;
constexpr uint32_t kRate=48000;
using Guid=std::array<uint8_t,16>;
const Guid iid_unknown={0,0,0,0,0,0,0,0,0xC0,0,0,0,0,0,0,0x46};
const Guid iid_device={0x83,0xFA,0x9A,0x27,0x81,0x49,0xCE,0x11,0xA5,0x21,0,0x20,0xAF,0x0B,0xE5,0x60};
const Guid iid_device8={0x93,0x7E,0x0A,0xC5,0x95,0xF3,0x34,0x48,0x9E,0xF6,0x7F,0xA9,0x9D,0xE5,0x09,0x66};
const Guid iid_buffer={0x85,0xFA,0x9A,0x27,0x81,0x49,0xCE,0x11,0xA5,0x21,0,0x20,0xAF,0x0B,0xE5,0x60};
const Guid iid_buffer8={0x49,0xA4,0x25,0x68,0x24,0x75,0x82,0x4D,0x92,0x0F,0x50,0xE3,0x6A,0xB3,0xAB,0x1E};
const Guid iid_notify={0x83,0x07,0x21,0xB0,0xCD,0x89,0xD0,0x11,0xAF,0x08,0,0xA0,0xC9,0x25,0xCD,0x16};
const Guid default_playback={0,0,0xF0,0xDE,0x6D,0x9C,0xED,0x47,0xAA,0xF1,0x4D,0xDA,0x8F,0x2B,0x5C,0x03};
const Guid default_voice={2,0,0xF0,0xDE,0x6D,0x9C,0xED,0x47,0xAA,0xF1,0x4D,0xDA,0x8F,0x2B,0x5C,0x03};

bool span(uint32_t p,uint64_t size) {
    if(!p || uint64_t(p)+size>(uint64_t(1)<<32)) return false;
    for(uint64_t at=p,end=uint64_t(p)+size;at<end;) {
        const auto region=rt::vm_query(uint32_t(at));
        const uint64_t next=uint64_t(region.base)+region.size;
        if(region.free || !region.committed || next<=at) return false;
        at=std::min(next,end);
    }
    return true;
}
Guid guid_at(uint32_t p) { Guid g{};if(p && span(p,16))std::memcpy(g.data(),rt::host_ptr(p),16);return g; }
Guid device_guid(SDL_AudioDeviceID id) {
    Guid g={0x33,0x4C,0x44,0x53};
    const char* name=SDL_GetAudioDeviceName(id);
    uint64_t hash=1469598103934665603ull;
    for(const unsigned char* s=reinterpret_cast<const unsigned char*>(name?name:"");*s;++s) hash=(hash^*s)*1099511628211ull;
    std::memcpy(g.data()+4,&id,4);std::memcpy(g.data()+8,&hash,8);return g;
}
bool audio_init() { return (SDL_WasInit(SDL_INIT_AUDIO)&SDL_INIT_AUDIO) || SDL_InitSubSystem(SDL_INIT_AUDIO); }
bool select_device(uint32_t guid,SDL_AudioDeviceID& selected) {
    if(!audio_init()) return false;
    if(guid && !span(guid,16)) return false;
    const Guid requested=guid_at(guid);
    if(!guid || requested==Guid{} || requested==default_playback || requested==default_voice) {
        selected=SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;return true;
    }
    int count=0;SDL_AudioDeviceID* ids=SDL_GetAudioPlaybackDevices(&count);
    bool found=false;
    for(int i=0;i<count;++i)if(device_guid(ids[i])==requested){selected=ids[i];found=true;break;}
    SDL_free(ids);return found;
}

struct Format {
    uint16_t tag=1,channels=2,bits=16,align=4;
    uint32_t rate=kRate,channel_mask=3;
    std::vector<uint8_t> wave;
};
void canonical_wave(Format& f) {
    f.wave.assign(18,0);
    auto put=[&](size_t at,auto value){std::memcpy(f.wave.data()+at,&value,sizeof(value));};
    put(0,f.tag);put(2,f.channels);put(4,f.rate);put(8,uint32_t(f.rate*f.align));put(12,f.align);put(14,f.bits);
}
bool read_format(uint32_t p,Format& f) {
    if(!span(p,16))return false;
    f.tag=rd16(p);f.channels=rd16(p+2);f.rate=rd32(p+4);f.align=rd16(p+12);f.bits=rd16(p+14);
    const uint32_t default_masks[]={0,4,3,7,0x33,0x37,0x3F,0x70F,0x63F};
    f.channel_mask=f.channels<=8?default_masks[f.channels]:0;
    uint32_t size=16;
    if(f.tag!=1) {
        if(!span(p,18))return false;
        const uint32_t extra=rd16(p+16);size=18+extra;
        if(extra>256 || !span(p,size))return false;
        if(f.tag==0xFFFE) {
            if(extra<22)return false;
            Guid sub=guid_at(p+24);
            const Guid pcm={1,0,0,0,0,0,0x10,0,0x80,0,0,0xAA,0,0x38,0x9B,0x71};
            Guid flt=pcm;flt[0]=3;
            if(sub==pcm)f.tag=1;else if(sub==flt)f.tag=3;else return false;
            const uint16_t valid_bits=rd16(p+18);
            if(valid_bits>f.bits || (f.tag==3 && valid_bits && valid_bits!=32))return false;
            if(rd32(p+20))f.channel_mask=rd32(p+20);
        }
    }
    if(!f.channels || f.channels>8 || f.rate<100 || f.rate>200000 ||
       (f.tag!=1 && f.tag!=3) || (f.tag==3 && f.bits!=32) ||
       (f.tag==1 && f.bits!=8 && f.bits!=16 && f.bits!=24 && f.bits!=32) ||
       f.align!=f.channels*(f.bits/8) || rd32(p+8)!=uint64_t(f.rate)*f.align ||
       (f.channel_mask&~0x3FFFFu) || uint32_t(__builtin_popcount(f.channel_mask))!=f.channels) return false;
    f.wave.assign(rt::host_ptr(p),rt::host_ptr(p)+size);
    if(size==16)f.wave.resize(18,0);
    return true;
}
float sample(const uint8_t* p,const Format& format) {
    if(format.tag==3){float v;std::memcpy(&v,p,4);return std::isfinite(v)?v:0;}
    if(format.bits==8)return (int(*p)-128)/128.0f;
    if(format.bits==16){int16_t v;std::memcpy(&v,p,2);return v/32768.0f;}
    if(format.bits==24){int32_t v=int32_t(p[0])|(int32_t(p[1])<<8)|(int32_t(p[2])<<16);if(v&0x800000)v|=int32_t(0xFF000000u);return v/8388608.0f;}
    int32_t v;std::memcpy(&v,p,4);return float(double(v)/2147483648.0);
}
struct Device;
struct Buffer;
void SDLCALL audio_callback(void*,SDL_AudioStream*,int,int);
enum class ObjectKind { Device,Buffer,Notify };
struct Object {
    explicit Object(ObjectKind k):kind(k){} virtual ~Object()=default;
    ObjectKind kind;uint32_t guest=0;std::atomic<uint32_t> references{1};
};
struct Storage { explicit Storage(uint32_t size):pcm(size){} std::vector<uint8_t> pcm; };
struct Notification { uint32_t offset,event; };
struct Device:Object {
    Device():Object(ObjectKind::Device){}
    ~Device()override { shutdown(); }
    // Guest device/buffer lifetimes, independent of transient shared_ptrs held
    // by the mixer. The final guest Release closes the stream on its caller's
    // thread before a mixer-held Buffer can become the final Device owner.
    std::atomic<uint32_t> live_objects{1};
    std::mutex shutdown_mutex;
    void shutdown() {
        std::lock_guard lock(shutdown_mutex);
        if(stream){SDL_DestroyAudioStream(stream);stream=nullptr;}
    }
    void release_owner() { if(live_objects.fetch_sub(1)==1)shutdown(); }
    bool ensure_stream() {
        std::lock_guard lock(shutdown_mutex);
        if(stream)return true;
        const SDL_AudioSpec spec{SDL_AUDIO_F32,2,int(kRate)};
        stream=SDL_OpenAudioDeviceStream(playback_device,&spec,audio_callback,this);
        if(!stream){rt::log("DirectSound: audio open failed: %s",SDL_GetError());return false;}
        rt::log("DirectSound: opened SDL3 float stereo mixer at %u Hz",kRate);
        return true;
    }
    std::mutex mutex;
    SDL_AudioStream* stream=nullptr;
    SDL_AudioDeviceID playback_device=SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    uint32_t cooperative=1,speakers=4;
    std::vector<std::weak_ptr<Buffer>> buffers;
    void render(float* output,uint32_t frames);
};
struct Buffer:Object {
    explicit Buffer(std::shared_ptr<Device> d):Object(ObjectKind::Buffer),device(std::move(d)){}
    ~Buffer()override { if(staging)rt::heap_free(staging); }
    std::shared_ptr<Device> device;
    std::shared_ptr<Storage> storage;
    Format format;
    uint32_t flags=0,bytes=0,frequency=kRate,staging=0;
    int32_t volume=0,pan=0;
    double position=0;
    bool playing=false,looping=false,locked=false;
    uint32_t lock_offset=0,lock_first=0,lock_second=0;
    std::vector<Notification> notifications;
};
struct Notify:Object {
    explicit Notify(std::shared_ptr<Buffer> b):Object(ObjectKind::Notify),buffer(std::move(b)){}
    std::shared_ptr<Buffer> buffer;
};
std::mutex objects_mutex;
std::unordered_map<uint32_t,std::shared_ptr<Object>> objects;
template<class T>std::shared_ptr<T> object(uint32_t guest) {
    std::lock_guard lock(objects_mutex);const auto found=objects.find(guest);
    return found==objects.end()?nullptr:std::dynamic_pointer_cast<T>(found->second);
}
uint32_t remember(const std::shared_ptr<Object>& object,uint32_t vtable) {
    const uint32_t guest=rt::heap_alloc(8,true);if(!guest)return 0;
    wr32(guest,vtable);wr32(guest+4,1);
    object->guest=guest;std::lock_guard lock(objects_mutex);objects[guest]=object;return guest;
}
void stop_notifications(const Buffer& b,std::vector<uint32_t>& events) {
    for(const auto& n:b.notifications)if(n.offset==0xFFFFFFFFu)events.push_back(n.event);
}
void signal(const std::vector<uint32_t>& events) { for(uint32_t event:events)set_event(event); }
void Device::render(float* output,uint32_t frames) {
    std::fill(output,output+size_t(frames)*2,0.0f);
    std::vector<uint32_t> events;
    {
        std::lock_guard lock(mutex);
        for(auto it=buffers.begin();it!=buffers.end();) {
            auto b=it->lock();if(!b){it=buffers.erase(it);continue;}++it;
            if(!b->playing || (b->flags&PRIMARY && cooperative!=4))continue;
            const uint32_t length=b->bytes/b->format.align;
            if(!length)continue;
            const double step=double(b->frequency)/kRate;
            const float gain=b->volume<=-10000?0.0f:std::pow(10.0f,float(b->volume)/2000.0f);
            const float left=gain*(b->pan>0?std::pow(10.0f,float(-b->pan)/2000.0f):1.0f);
            const float right=gain*(b->pan<0?std::pow(10.0f,float(b->pan)/2000.0f):1.0f);
            auto stereo=[&](uint32_t frame,float& l,float& r) {
                const uint8_t* p=b->storage->pcm.data()+size_t(frame)*b->format.align;
                const uint32_t stride=b->format.bits/8;
                float v[8]{};for(uint32_t ch=0;ch<b->format.channels;++ch)v[ch]=sample(p+ch*stride,b->format);
                if(b->format.channels==1){l=r=v[0];return;}
                l=r=0;uint32_t channel=0;
                for(uint32_t bit=1;bit<=0x20000;bit<<=1)if(b->format.channel_mask&bit) {
                    const float value=v[channel++];
                    if(bit==1)l+=value;
                    else if(bit==2)r+=value;
                    else if(bit==4){l+=value*.70710678f;r+=value*.70710678f;}
                    else if(bit==0x10 || bit==0x40 || bit==0x200 || bit==0x1000 || bit==0x8000)l+=value*.70710678f;
                    else if(bit==0x20 || bit==0x80 || bit==0x400 || bit==0x4000 || bit==0x20000)r+=value*.70710678f;
                    else {l+=value*.5f;r+=value*.5f;}
                }
            };
            for(uint32_t frame=0;frame<frames && b->playing;++frame) {
                const uint32_t at=uint32_t(b->position)%length;
                const uint32_t next=at+1<length?at+1:(b->looping?0:at);
                const float fraction=float(b->position-std::floor(b->position));
                float l,r,nl,nr;stereo(at,l,r);stereo(next,nl,nr);
                output[frame*2]+=(l+(nl-l)*fraction)*left;
                output[frame*2+1]+=(r+(nr-r)*fraction)*right;
                const double old=b->position,new_position=old+step;
                for(const auto& n:b->notifications)if(n.offset!=0xFFFFFFFFu) {
                    const double notification=double(n.offset)/b->format.align;
                    if((notification>=old && notification<new_position) ||
                       (b->looping && new_position>=length && (new_position-old>=length || notification<std::fmod(new_position,length))))events.push_back(n.event);
                }
                if(new_position>=length) {
                    if(b->looping)b->position=std::fmod(new_position,length);
                    else {b->position=0;b->playing=false;stop_notifications(*b,events);}
                }else b->position=new_position;
            }
        }
    }
    for(size_t i=0;i<size_t(frames)*2;++i)output[i]=std::clamp(output[i],-1.0f,1.0f);
    signal(events);
}
void SDLCALL audio_callback(void* userdata,SDL_AudioStream* stream,int additional,int) {
    if(additional<=0)return;
    auto& device=*static_cast<Device*>(userdata);
    uint32_t remaining=(uint32_t(additional)+7)/8;
    float output[1024*2];
    while(remaining){const uint32_t frames=std::min(remaining,1024u);device.render(output,frames);if(!SDL_PutAudioStreamData(stream,output,int(frames*8)))break;remaining-=frames;}
}
uint32_t addref(X86*,const Args& a) {
    auto o=object<Object>(a[0]);if(!o)return 0;
    const uint32_t refs=++o->references;wr32(a[0]+4,refs);return refs;
}
uint32_t release_object(uint32_t guest) {
    std::shared_ptr<Object> o;uint32_t refs;
    {
        std::lock_guard lock(objects_mutex);const auto found=objects.find(guest);if(found==objects.end())return 0;
        o=found->second;refs=--o->references;wr32(guest+4,refs);if(!refs)objects.erase(found);
    }
    if(!refs) {
        if(auto b=std::dynamic_pointer_cast<Buffer>(o)) {
            std::vector<uint32_t> events;{std::lock_guard lock(b->device->mutex);if(b->playing)stop_notifications(*b,events);b->playing=false;}signal(events);
            b->device->release_owner();
        }
        if(auto d=std::dynamic_pointer_cast<Device>(o))d->release_owner();
        if(auto n=std::dynamic_pointer_cast<Notify>(o))release_object(n->buffer->guest);
        rt::heap_free(guest);
    }
    return refs;
}
uint32_t release(X86*,const Args& a) {return release_object(a[0]);}
uint32_t notify_vtable();
uint32_t query(X86* c,const Args& a) {
    if(!span(a[2],4))return INVALID;wr32(a[2],0);
    if(!span(a[1],16))return INVALID;
    const auto o=object<Object>(a[0]);if(!o)return INVALID;
    const Guid iid=guid_at(a[1]);
    if(o->kind==ObjectKind::Notify && (iid==iid_unknown || iid==iid_buffer || iid==iid_buffer8)) {
        const auto b=std::static_pointer_cast<Notify>(o)->buffer;
        wr32(a[2],b->guest);wr32(b->guest+4,++b->references);return OK;
    }
    bool self=iid==iid_unknown || (o->kind==ObjectKind::Device && (iid==iid_device || iid==iid_device8)) ||
        (o->kind==ObjectKind::Buffer && (iid==iid_buffer || iid==iid_buffer8)) || (o->kind==ObjectKind::Notify && iid==iid_notify);
    if(self){wr32(a[2],a[0]);addref(c,a);return OK;}
    if(o->kind==ObjectKind::Buffer && iid==iid_notify) {
        auto b=std::static_pointer_cast<Buffer>(o);if(!(b->flags&NOTIFY))return CONTROL;
        const uint32_t guest=remember(std::make_shared<Notify>(b),notify_vtable());if(!guest)return NOMEMORY;
        wr32(b->guest+4,++b->references);wr32(a[2],guest);return OK;
    }
    return NOINTERFACE;
}
uint32_t buffer_vtable();
uint32_t create_buffer(std::shared_ptr<Device> device,uint32_t description,uint32_t out,uint32_t outer) {
    if(!span(out,4))return INVALID;wr32(out,0);
    if(outer)return 0x80040110u;
    if(!span(description,20) || rd32(description)<20)return INVALID;
    const uint32_t flags=rd32(description+4),bytes=rd32(description+8),wave=rd32(description+16);
    if(flags&(HARDWARE|CTRL3D|FX))return CONTROL;
    auto b=std::make_shared<Buffer>(device);b->flags=(flags&~HARDWARE)|SOFTWARE;
    if(flags&PRIMARY) {canonical_wave(b->format);b->bytes=4096;}
    else {
        if(bytes<4 || bytes>0x0FFFFFFFu || !read_format(wave,b->format) || bytes%b->format.align)return BADFORMAT;
        b->bytes=bytes;
    }
    b->frequency=b->format.rate;b->storage=std::make_shared<Storage>(b->bytes);
    if(b->format.tag==1 && b->format.bits==8)std::fill(b->storage->pcm.begin(),b->storage->pcm.end(),128);
    b->staging=rt::heap_alloc(b->bytes,true);if(!b->staging)return NOMEMORY;
    const uint32_t guest=remember(b,buffer_vtable());if(!guest)return NOMEMORY;
    ++device->live_objects;
    {std::lock_guard lock(device->mutex);device->buffers.push_back(b);}
    wr32(out,guest);return OK;
}
uint32_t ds_create_buffer(X86*,const Args& a) {auto d=object<Device>(a[0]);return d?create_buffer(d,a[1],a[2],a[3]):INVALID;}
uint32_t ds_caps(X86*,const Args& a) {
    if(!object<Device>(a[0]) || !span(a[1],96) || rd32(a[1])<96)return INVALID;
    std::memset(rt::host_ptr(a[1]),0,96);wr32(a[1],96);wr32(a[1]+4,0xF3Fu);
    wr32(a[1]+8,100);wr32(a[1]+12,200000);wr32(a[1]+16,1);return OK;
}
uint32_t ds_duplicate(X86*,const Args& a) {
    auto d=object<Device>(a[0]);auto b=object<Buffer>(a[1]);
    if(!span(a[2],4))return INVALID;wr32(a[2],0);
    if(!d || !b || b->device!=d || b->flags&PRIMARY)return INVALID;
    auto copy=std::make_shared<Buffer>(d);
    {std::lock_guard lock(d->mutex);copy->format=b->format;copy->flags=b->flags;copy->bytes=b->bytes;copy->storage=b->storage;copy->frequency=b->format.rate;}
    copy->staging=rt::heap_alloc(copy->bytes,true);if(!copy->staging)return NOMEMORY;
    const uint32_t guest=remember(copy,buffer_vtable());if(!guest)return NOMEMORY;
    ++d->live_objects;
    {std::lock_guard lock(d->mutex);d->buffers.push_back(copy);}wr32(a[2],guest);return OK;
}
uint32_t ds_cooperative(X86*,const Args& a) {auto d=object<Device>(a[0]);if(!d || a[2]<1 || a[2]>4)return INVALID;std::lock_guard lock(d->mutex);d->cooperative=a[2];return OK;}
uint32_t ds_compact(X86*,const Args& a) {auto d=object<Device>(a[0]);if(!d)return INVALID;std::lock_guard lock(d->mutex);return d->cooperative>=2?OK:PRIORITY;}
uint32_t ds_speakers(X86*,const Args& a) {auto d=object<Device>(a[0]);if(!d || !span(a[1],4))return INVALID;std::lock_guard lock(d->mutex);wr32(a[1],d->speakers);return OK;}
uint32_t ds_set_speakers(X86*,const Args& a) {auto d=object<Device>(a[0]);if(!d)return INVALID;if((a[1]&0xFF)!=1 && (a[1]&0xFF)!=4)return CONTROL;std::lock_guard lock(d->mutex);d->speakers=a[1];return OK;}
uint32_t already_initialized(X86*,const Args&){return ALREADY;}
uint32_t ds_certification(X86*,const Args& a){if(!object<Device>(a[0]) || !span(a[1],4))return INVALID;wr32(a[1],0);return OK;}
uint32_t device_vtable() {
    static const uint32_t table=make_vtable({COM_FN<2,query>,COM_FN<0,addref>,COM_FN<0,release>,COM_FN<3,ds_create_buffer>,
        COM_FN<1,ds_caps>,COM_FN<2,ds_duplicate>,COM_FN<2,ds_cooperative>,COM_FN<0,ds_compact>,
        COM_FN<1,ds_speakers>,COM_FN<1,ds_set_speakers>,COM_FN<1,already_initialized>,COM_FN<1,ds_certification>});return table;
}
uint32_t buffer_caps(X86*,const Args& a) {
    auto b=object<Buffer>(a[0]);if(!b || !span(a[1],20) || rd32(a[1])<20)return INVALID;
    std::lock_guard lock(b->device->mutex);wr32(a[1],20);wr32(a[1]+4,b->flags);wr32(a[1]+8,b->bytes);wr32(a[1]+12,0);wr32(a[1]+16,0);return OK;
}
uint32_t cursor(const Buffer& b) {return uint32_t(b.position)*b.format.align%b.bytes;}
uint32_t write_cursor(const Buffer& b) {return (cursor(b)+(b.playing?std::max(1u,b.frequency/100)*b.format.align:0))%b.bytes;}
uint32_t buffer_position(X86*,const Args& a) {
    auto b=object<Buffer>(a[0]);if(!b || (a[1]&&!span(a[1],4)) || (a[2]&&!span(a[2],4)))return INVALID;
    std::lock_guard lock(b->device->mutex);if(a[1])wr32(a[1],cursor(*b));if(a[2])wr32(a[2],write_cursor(*b));return OK;
}
uint32_t buffer_format(X86*,const Args& a) {
    auto b=object<Buffer>(a[0]);if(!b || (a[3]&&!span(a[3],4)))return INVALID;
    std::lock_guard lock(b->device->mutex);const uint32_t size=uint32_t(b->format.wave.size());if(a[3])wr32(a[3],size);
    if(!a[1])return a[3]?OK:INVALID;
    if(a[2]<size || !span(a[1],size))return INVALID;
    std::memcpy(rt::host_ptr(a[1]),b->format.wave.data(),size);return OK;
}
uint32_t get_volume(X86*,const Args& a) {auto b=object<Buffer>(a[0]);if(!b || !span(a[1],4))return INVALID;std::lock_guard lock(b->device->mutex);if(!(b->flags&VOLUME))return CONTROL;wr32(a[1],uint32_t(b->volume));return OK;}
uint32_t get_pan(X86*,const Args& a) {auto b=object<Buffer>(a[0]);if(!b || !span(a[1],4))return INVALID;std::lock_guard lock(b->device->mutex);if(!(b->flags&PAN))return CONTROL;wr32(a[1],uint32_t(b->pan));return OK;}
uint32_t get_frequency(X86*,const Args& a) {auto b=object<Buffer>(a[0]);if(!b || !span(a[1],4))return INVALID;std::lock_guard lock(b->device->mutex);if(!(b->flags&FREQUENCY))return CONTROL;wr32(a[1],b->frequency);return OK;}
uint32_t buffer_status(X86*,const Args& a) {auto b=object<Buffer>(a[0]);if(!b || !span(a[1],4))return INVALID;std::lock_guard lock(b->device->mutex);wr32(a[1],(b->playing?1u:0u)|(b->playing&&b->looping?4u:0u)|0x10u);return OK;}
uint32_t buffer_lock(X86*,const Args& a) {
    auto b=object<Buffer>(a[0]);if(!b || !span(a[3],4) || !span(a[4],4) ||
        bool(a[5])!=bool(a[6]) || (a[5]&&(!span(a[5],4)||!span(a[6],4))) || a[7]&~3u)return INVALID;
    std::lock_guard lock(b->device->mutex);
    if(b->flags&PRIMARY && b->device->cooperative!=4)return PRIORITY;
    if(b->locked)return INVALIDCALL;
    uint32_t offset=a[1],bytes=a[2];if(a[7]&1)offset=write_cursor(*b);if(a[7]&2){offset=0;bytes=b->bytes;}
    if(offset>=b->bytes || !bytes || bytes>b->bytes)return INVALID;
    const uint32_t first=std::min(bytes,b->bytes-offset),second=bytes-first;
    if(second && !a[5])return INVALID;
    std::memcpy(rt::host_ptr(b->staging+offset),b->storage->pcm.data()+offset,first);
    if(second)std::memcpy(rt::host_ptr(b->staging),b->storage->pcm.data(),second);
    b->locked=true;b->lock_offset=offset;b->lock_first=first;b->lock_second=second;
    wr32(a[3],b->staging+offset);wr32(a[4],first);if(a[5]){wr32(a[5],second?b->staging:0);wr32(a[6],second);}return OK;
}
uint32_t buffer_unlock(X86*,const Args& a) {
    auto b=object<Buffer>(a[0]);if(!b)return INVALID;
    std::lock_guard lock(b->device->mutex);
    if(!b->locked || a[1]!=b->staging+b->lock_offset || a[2]>b->lock_first || a[4]>b->lock_second ||
       (a[4] && a[3]!=b->staging) || (!b->lock_second && a[3]))return INVALID;
    std::memcpy(b->storage->pcm.data()+b->lock_offset,rt::host_ptr(a[1]),a[2]);
    if(a[4])std::memcpy(b->storage->pcm.data(),rt::host_ptr(a[3]),a[4]);b->locked=false;return OK;
}
uint32_t buffer_play(X86*,const Args& a) {
    auto b=object<Buffer>(a[0]);if(!b || a[1] || a[3]&~7u)return INVALID;
    if(a[3]&2)return CONTROL;
    if(!b->device->ensure_stream())return NODRIVER;
    {std::lock_guard lock(b->device->mutex);b->playing=true;b->looping=(a[3]&1)!=0;}
    if(!SDL_ResumeAudioStreamDevice(b->device->stream)) {std::lock_guard lock(b->device->mutex);b->playing=false;return NODRIVER;}return OK;
}
uint32_t set_position(X86*,const Args& a) {auto b=object<Buffer>(a[0]);if(!b)return INVALID;std::lock_guard lock(b->device->mutex);if(a[1]>=b->bytes || b->flags&PRIMARY)return INVALID;b->position=a[1]/b->format.align;return OK;}
uint32_t set_format(X86*,const Args& a) {
    auto b=object<Buffer>(a[0]);if(!b)return INVALID;
    Format format;if(!read_format(a[1],format))return BADFORMAT;
    std::lock_guard lock(b->device->mutex);if(!(b->flags&PRIMARY))return INVALIDCALL;if(b->device->cooperative<2)return PRIORITY;
    if(b->locked)return INVALIDCALL;
    b->format=format;b->frequency=format.rate;b->position=0;
    const uint32_t aligned=b->bytes/b->format.align*b->format.align;
    if(!aligned)return BADFORMAT;b->bytes=aligned;b->storage->pcm.resize(aligned);
    std::fill(b->storage->pcm.begin(),b->storage->pcm.end(),format.tag==1&&format.bits==8?128:0);return OK;
}
uint32_t set_volume(X86*,const Args& a) {auto b=object<Buffer>(a[0]);if(!b || int32_t(a[1])<-10000 || int32_t(a[1])>0)return INVALID;std::lock_guard lock(b->device->mutex);if(!(b->flags&VOLUME))return CONTROL;b->volume=int32_t(a[1]);return OK;}
uint32_t set_pan(X86*,const Args& a) {auto b=object<Buffer>(a[0]);if(!b || int32_t(a[1])<-10000 || int32_t(a[1])>10000)return INVALID;std::lock_guard lock(b->device->mutex);if(!(b->flags&PAN))return CONTROL;b->pan=int32_t(a[1]);return OK;}
uint32_t set_frequency(X86*,const Args& a) {auto b=object<Buffer>(a[0]);if(!b || (a[1] && (a[1]<100 || a[1]>200000)))return INVALID;std::lock_guard lock(b->device->mutex);if(!(b->flags&FREQUENCY))return CONTROL;b->frequency=a[1]?a[1]:b->format.rate;return OK;}
uint32_t buffer_stop(X86*,const Args& a) {auto b=object<Buffer>(a[0]);if(!b)return INVALID;std::vector<uint32_t> events;{std::lock_guard lock(b->device->mutex);if(b->playing)stop_notifications(*b,events);b->playing=false;}signal(events);return OK;}
uint32_t restore(X86*,const Args& a) {return object<Buffer>(a[0])?OK:INVALID;}
uint32_t no_effects(X86*,const Args& a) {return !object<Buffer>(a[0])?INVALID:(a[1]?CONTROL:OK);}
uint32_t acquire_resources(X86*,const Args& a) {return !object<Buffer>(a[0])?INVALID:(a[2]?CONTROL:OK);}
uint32_t no_object(X86*,const Args& a) {if(span(a[4],4))wr32(a[4],0);return NOINTERFACE;}
uint32_t notify_positions(X86*,const Args& a) {
    auto n=object<Notify>(a[0]);if(!n || a[1]>1024 || (a[1]&&!span(a[2],uint64_t(a[1])*8)))return INVALID;
    std::vector<Notification> positions;
    for(uint32_t i=0;i<a[1];++i) {
        Notification item{rd32(a[2]+i*8),rd32(a[2]+i*8+4)};
        auto event=handle_get(item.event);
        if((item.offset!=0xFFFFFFFFu && item.offset>=n->buffer->bytes) || !event || event->kind!=Kind::Event)return INVALID;
        positions.push_back(item);
    }
    std::lock_guard lock(n->buffer->device->mutex);if(n->buffer->playing)return INVALIDCALL;n->buffer->notifications=std::move(positions);return OK;
}
uint32_t notify_vtable() {static const uint32_t table=make_vtable({COM_FN<2,query>,COM_FN<0,addref>,COM_FN<0,release>,COM_FN<2,notify_positions>});return table;}
uint32_t buffer_vtable() {
    static const uint32_t table=make_vtable({COM_FN<2,query>,COM_FN<0,addref>,COM_FN<0,release>,COM_FN<1,buffer_caps>,
        COM_FN<2,buffer_position>,COM_FN<3,buffer_format>,COM_FN<1,get_volume>,COM_FN<1,get_pan>,COM_FN<1,get_frequency>,
        COM_FN<1,buffer_status>,COM_FN<2,already_initialized>,COM_FN<7,buffer_lock>,COM_FN<3,buffer_play>,
        COM_FN<1,set_position>,COM_FN<1,set_format>,COM_FN<1,set_volume>,COM_FN<1,set_pan>,COM_FN<1,set_frequency>,
        COM_FN<0,buffer_stop>,COM_FN<4,buffer_unlock>,COM_FN<0,restore>,COM_FN<3,no_effects>,COM_FN<3,acquire_resources>,COM_FN<4,no_object>});return table;
}
uint32_t create_sound(const Args& a) {
    if(!span(a[1],4))return INVALID;wr32(a[1],0);if(a[2])return 0x80040110u;
    SDL_AudioDeviceID id=0;if(!select_device(a[0],id)){rt::log("DirectSound: no playback device: %s",SDL_GetError());return NODRIVER;}
    // Probing capabilities during enumeration must not acquire playback
    // hardware. Open the selected, validated SDL device when a buffer plays.
    auto d=std::make_shared<Device>();d->playback_device=id;
    const uint32_t guest=remember(d,device_vtable());if(!guest)return NOMEMORY;wr32(a[1],guest);
    return OK;
}
uint32_t enumerate_sound(X86* c,const Args& a,bool wide) {
    if(!a[0] || !rt::lookup(a[0]))return INVALID;
    if(!audio_init())return NODRIVER;
    int count=0;SDL_AudioDeviceID* ids=SDL_GetAudioPlaybackDevices(&count);
    if(!ids)return NODRIVER;
    if(!count){SDL_free(ids);return OK;}
    auto text=[&](const char* value) {if(!wide)return rt::guest_strdup(value);const uint32_t length=uint32_t(to_utf16(value).size()+1),p=rt::heap_alloc(length*2,true);copy_out_w(p,length,value);return p;};
    const uint32_t description=text("Primary Sound Driver"),module=text("SDL3");
    const bool more=callback(c,a[0],{0,description,module,a[1]})!=0;rt::heap_free(description);rt::heap_free(module);if(!more){SDL_free(ids);return OK;}
    for(int i=0;i<count;++i) {
        const Guid guid=device_guid(ids[i]);const uint32_t gp=rt::heap_alloc(16);std::memcpy(rt::host_ptr(gp),guid.data(),16);
        const char* name=SDL_GetAudioDeviceName(ids[i]);const uint32_t desc=text(name?name:"SDL playback device"),driver=text("SDL3");
        const bool next=callback(c,a[0],{gp,desc,driver,a[1]})!=0;rt::heap_free(gp);rt::heap_free(desc);rt::heap_free(driver);if(!next)break;
    }
    SDL_free(ids);return OK;
}
uint32_t get_device_id(const Args& a) {
    if(!span(a[0],16) || !span(a[1],16))return INVALID;
    SDL_AudioDeviceID selected;if(!select_device(a[0],selected))return NODRIVER;
    if(selected==SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK) {
        const char* name=SDL_GetAudioDeviceName(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
        if(!name)return NODRIVER;
        const std::string default_name=name;
        int count=0;SDL_AudioDeviceID* ids=SDL_GetAudioPlaybackDevices(&count);
        selected=0;
        for(int i=0;i<count;++i) {
            const char* current=SDL_GetAudioDeviceName(ids[i]);
            if(current && default_name==current){selected=ids[i];break;}
        }
        SDL_free(ids);if(!selected)return NODRIVER;
    }
    const Guid guid=device_guid(selected);std::memcpy(rt::host_ptr(a[1]),guid.data(),16);return OK;
}
} // namespace

STDCALL(dsound, DirectSoundCreate,3){return create_sound(a);}
STDCALL_ORD(dsound,1,3){return create_sound(a);}
STDCALL(dsound, DirectSoundCreate8,3){return create_sound(a);}
STDCALL_ORD(dsound,11,3){return create_sound(a);}
STDCALL(dsound, DirectSoundEnumerateA,2){return enumerate_sound(c,a,false);}
STDCALL_ORD(dsound,2,2){return enumerate_sound(c,a,false);}
STDCALL(dsound, DirectSoundEnumerateW,2){return enumerate_sound(c,a,true);}
STDCALL_ORD(dsound,3,2){return enumerate_sound(c,a,true);}
STDCALL(dsound, GetDeviceID,2){return get_device_id(a);}
STDCALL_ORD(dsound,9,2){return get_device_id(a);}
STDCALL(dsound, DllGetClassObject,3){if(span(a[2],4))wr32(a[2],0);return 0x80040111u;}
