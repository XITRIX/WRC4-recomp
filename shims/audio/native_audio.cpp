// Guest32 XAudio2.7/XACT3.7 COM adapters over pinned FAudio/FACT.
// Every native pointer stays in host state; only guest proxies cross the ABI.
#include "native_audio.h"
#include "../guest_com.h"
#include "../vfs.h"
#include "audio_diagnostics.h"
#include <FAudio.h>
#include <FACT.h>
#include <FAudioFX.h>
#include <FAPO.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>
#include <SDL3/SDL.h>

namespace shim::audio {
namespace {
namespace diag=wrc4::audio_diag;
void diagnostic_engine_output(FAudioEngineCallEXT render,FAudio* audio,float* output,void* user){
 auto* diagnostic=static_cast<diag::Mixer*>(user);auto begin=diag::Clock::now();render(audio,output);auto end=diag::Clock::now();
 uint32_t frames=0,rate=0;FAudio_GetProcessingQuantum(audio,&frames,&rate);diagnostic->observe(output,frames,rate,begin,end);
}
constexpr uint32_t OK=0, INVALID=0x80070057u, POINTER=0x80004003u,
 NOINTERFACE=0x80004002u, NOTIMPL=0x80004001u, NOMEMORY=0x8007000Eu,
 NOAGG=0x80040110u, NOTINIT=0x8AC70002u, INVALIDDATA=0x8AC70007u;
using Guid=std::array<uint8_t,16>;
const Guid unknown={0,0,0,0,0,0,0,0,0xC0,0,0,0,0,0,0,0x46};
const Guid cls_xa={0x85,0x86,0x50,0x5A,0x54,0xA2,0xBA,0x4F,0x9B,0x82,0x9A,0x24,0xB0,0x03,0x06,0xAF};
const Guid cls_xa_debug={0x35,0xEA,0x05,0xDB,0x29,0x03,0x4B,0x4D,0xA5,0x3A,0x6D,0xEA,0xD0,0x3D,0x38,0x52};
const Guid iid_xa={0x58,0x1F,0xCF,0x8B,0xE7,0x9F,0x83,0x45,0x8A,0xC6,0xE2,0xAD,0xC4,0x65,0xC8,0xBB};
const Guid cls_fact={0xBC,0x82,0xC7,0xBC,0x92,0x64,0x22,0x4C,0x8C,0x35,0xF5,0xD7,0x2F,0xE7,0x3C,0x6E};
const Guid cls_fact_debug={0x30,0x06,0x86,0x02,0x3B,0xBF,0xA8,0x42,0xB1,0x4E,0x91,0xED,0xA2,0xF5,0x1E,0xA5};
const Guid cls_fact_audition={0x0D,0xD8,0xCD,0x9E,0x81,0x0E,0xD8,0x40,0x89,0x03,0x2B,0xF7,0xB1,0x31,0xAC,0x43};
const Guid cls_reverb={0x0E,0x13,0x93,0x6A,0x53,0x1D,0xD1,0x41,0xA9,0xCF,0xE7,0x58,0x80,0x0B,0xB1,0x79};
const Guid iid_fact={0x6A,0x67,0xEE,0xB1,0xCD,0xD9,0x2A,0x4D,0x89,0xA8,0xFA,0x53,0xEB,0x9E,0x48,0x0B};

bool span(uint32_t p,uint64_t n) {
 if(!p||uint64_t(p)+n>(uint64_t(1)<<32))return false;
 for(uint64_t at=p,end=uint64_t(p)+n;at<end;){
  auto region=rt::vm_query(uint32_t(at));uint64_t next=uint64_t(region.base)+region.size;
  if(region.free||!region.committed||next<=at)return false;
  at=std::min(next,end);
 }
 return true;
}
Guid guid(uint32_t p){Guid value{};if(span(p,16))std::memcpy(value.data(),rt::host_ptr(p),16);return value;}
float number(uint32_t bits){float value;std::memcpy(&value,&bits,4);return value;}
void put_float(uint32_t p,float value){uint32_t bits;std::memcpy(&bits,&value,4);wr32(p,bits);}
bool string_at(uint32_t p,std::string& value){
 value.clear();for(unsigned i=0;i<4096;++i){if(!span(p+i,1))return false;char c=char(rd8(p+i));if(!c)return true;value+=c;}return false;
}

enum class Type { XAudio,Master,Submix,Source,Engine,SoundBank,WaveBank,Cue,Wave,Effect };
const char* type_name(Type type){
 switch(type){
 case Type::XAudio:return "XAudio2";case Type::Master:return "MasterVoice";
 case Type::Submix:return "SubmixVoice";case Type::Source:return "SourceVoice";
 case Type::Engine:return "XACTEngine";case Type::SoundBank:return "SoundBank";
 case Type::WaveBank:return "WaveBank";case Type::Cue:return "Cue";
 case Type::Wave:return "Wave";case Type::Effect:return "Effect";
 }return "Unknown";
}
template<size_t N> std::string trace_arguments(const std::array<uint32_t,N>& args){
 std::string text;char word[12];
 for(size_t i=0;i<N;++i){std::snprintf(word,sizeof word,i?",%08X":"%08X",args[i]);text+=word;}
 return text;
}
struct VoiceCallbacks;
struct EngineCallbacks;
struct Notification;
struct FileIO;
struct Object {
 Type type;uint32_t guest=0;std::atomic<uint32_t> refs{1};
 FAudio* xa=nullptr;FAudioVoice* voice=nullptr;FACTAudioEngine* fact=nullptr;FAPO* effect=nullptr;uint32_t effect_count=0;
 std::vector<uint32_t> effect_parameter_sizes;
 FACTSoundBank* soundbank=nullptr;FACTWaveBank* wavebank=nullptr;FACTCue* cue=nullptr;FACTWave* wave=nullptr;
 std::shared_ptr<Object> parent,external_master,external_xa;
 std::vector<uint8_t> storage;
 std::shared_ptr<VoiceCallbacks> callbacks;
 std::unordered_map<uint32_t,std::shared_ptr<EngineCallbacks>> engine_callbacks;
 std::vector<std::shared_ptr<Notification>> notifications;
 std::shared_ptr<FileIO> file;
 uint32_t notification_callback=0;uint64_t started_at=0;
 bool initialized=false;
 std::shared_ptr<diag::Mixer> diagnostic;
 explicit Object(Type t):type(t){}
};
std::mutex objects_mutex;
std::unordered_map<uint32_t,std::shared_ptr<Object>> objects;
std::shared_ptr<Object> get(uint32_t p){std::lock_guard lock(objects_mutex);auto it=objects.find(p);return it==objects.end()?nullptr:it->second;}
std::shared_ptr<Object> get(uint32_t p,Type type){auto value=get(p);return value&&value->type==type?value:nullptr;}
uint32_t execute(X86*,Type,unsigned,const Args&);
template<Type T,unsigned Slot,unsigned N> void method(X86* cpu){
 const Args a{cpu};uint32_t result;bool routing_trace=false;
 if constexpr(T==Type::Cue&&(Slot==10||Slot==11)){static std::atomic<unsigned> diagnostic_calls{0};routing_trace=diag::enabled()&&diagnostic_calls.fetch_add(1)<32;}
 const bool tracing=g_trace||routing_trace;
 const uint32_t caller=tracing?rd32(cpu->esp):0;
 std::string arguments;
 if(tracing){std::array<uint32_t,N+1> captured{};for(unsigned i=0;i<=N;++i)captured[i]=a[i];
  arguments=trace_arguments(captured);
  rt::log("audio COM t%u %s slot=%u(%s) enter [from %08X]",rt::current_thread_id(),type_name(T),Slot,arguments.c_str(),caller);
 }
 try{result=execute(cpu,T,Slot,a);}catch(const std::bad_alloc&){result=NOMEMORY;}
 if(tracing)rt::log("audio COM t%u %s slot=%u(%s) = %08X [from %08X]",rt::current_thread_id(),type_name(T),Slot,arguments.c_str(),result,caller);
 cpu->eax=result;cpu->esp+=4+4*(N+1);
}
uint32_t vtable(Type);
uint32_t publish(std::shared_ptr<Object> value){
 uint32_t vt=vtable(value->type);if(!vt)return 0;
 value->guest=rt::heap_alloc(8,true);if(!value->guest)return 0;
 wr32(value->guest,vt);wr32(value->guest+4,1);
 std::lock_guard lock(objects_mutex);objects.emplace(value->guest,value);return value->guest;
}
void erase(const std::shared_ptr<Object>& value){
 std::lock_guard lock(objects_mutex);objects.erase(value->guest);
 wr32(value->guest,0);wr32(value->guest+4,0);rt::heap_free(value->guest);
}
void invalidate_children(const std::shared_ptr<Object>& owner){
 std::lock_guard lock(objects_mutex);
 for(auto& [id,item]:objects){
  for(auto parent=item->parent;parent;parent=parent->parent)if(parent==owner){
   item->voice=nullptr;item->wave=nullptr;item->cue=nullptr;item->wavebank=nullptr;item->soundbank=nullptr;break;
  }
 }
}
uint32_t qi(const std::shared_ptr<Object>& o,const Args&a){
 if(!span(a[2],4))return POINTER;wr32(a[2],0);
 if(!span(a[1],16))return POINTER;
 const Guid requested=guid(a[1]);
 if(requested!=unknown&&(o->type==Type::Effect||requested!=(o->type==Type::XAudio?iid_xa:iid_fact)))return NOINTERFACE;
 wr32(a[2],o->guest);++o->refs;wr32(o->guest+4,o->refs);return OK;
}
uint32_t ref(const std::shared_ptr<Object>& o,bool add){
 uint32_t count=add?++o->refs:--o->refs;
 wr32(o->guest+4,count);
 if(count)return count;
 if(o->type==Type::XAudio&&o->xa)FAudio_Release(o->xa);
 if(o->type==Type::Effect&&o->effect)o->effect->Release(o->effect);
 if(o->type==Type::Engine&&o->fact){
  FACTAudioEngine_Release(o->fact);o->fact=nullptr;invalidate_children(o);
  if(o->initialized&&o->external_master)o->external_master->voice=nullptr;
 }
 erase(o);return 0;
}
bool no_effects(uint32_t p){return !p||(span(p,8)&&rd32(p)==0);}
FAPO* guest_effect(uint32_t guest,bool& parameters);
bool read_effects(uint32_t p,FAudioEffectChain& chain,std::vector<FAudioEffectDescriptor>& effects,
 std::vector<std::shared_ptr<FAPO>>& adapters,std::vector<uint32_t>& parameter_sizes){
 chain={};if(!p)return true;if(!span(p,8))return false;
 const uint32_t count=rd32(p),items=rd32(p+4);if(count>64||(count&&!span(items,uint64_t(count)*12)))return false;
 effects.resize(count);parameter_sizes.resize(count);
 for(uint32_t i=0;i<count;++i){
  const uint32_t guest=rd32(items+i*12);auto effect=get(guest,Type::Effect);uint32_t channels=rd32(items+i*12+8);
  if(channels<1||channels>64||rd32(items+i*12+4)>1)return false;
  FAPO* native=effect?effect->effect:nullptr;
  if(native)parameter_sizes[i]=sizeof(FAudioFXReverbParameters);
  else {bool parameters=false;native=guest_effect(guest,parameters);
   if(native){adapters.emplace_back(native,[](FAPO* p){p->Release(p);});parameter_sizes[i]=parameters?65536:0;}
  }
  if(!native){
   if(g_trace)rt::log("audio effect chain rejected index=%u object=%08X vtable=%08X enabled=%u channels=%u native=%u",i,guest,span(guest,4)?rd32(guest):0,rd32(items+i*12+4),channels,bool(effect&&effect->effect));
   return false;
  }
  effects[i]={native,int32_t(rd32(items+i*12+4)),channels};
 }
 chain.EffectCount=count;chain.pEffectDescriptors=effects.data();return true;
}
bool read_sends(uint32_t p,FAudioVoiceSends& sends,std::vector<FAudioSendDescriptor>& data){
 sends={};if(!p)return true;if(!span(p,8))return false;
 uint32_t n=rd32(p),items=rd32(p+4);if(n>64||(n&&!span(items,uint64_t(n)*8)))return false;
 data.resize(n);
 for(uint32_t i=0;i<n;++i){auto voice=get(rd32(items+i*8+4));if(!voice||!voice->voice)return false;data[i]={rd32(items+i*8),voice->voice};}
 sends.SendCount=n;sends.pSends=data.data();return true;
}
bool read_waveformat(uint32_t p,std::vector<uint8_t>& data){
 if(!span(p,18))return false;uint32_t size=18+rd16(p+16);
 if(size>4096||!span(p,size))return false;
 uint16_t tag=rd16(p),channels=rd16(p+2);uint32_t rate=rd32(p+4);
 if(!channels||channels>8||rate<1000||rate>200000)return false;
 if(tag!=1&&tag!=2&&tag!=3&&tag!=0xFFFE)return false;
 if(tag==2&&size<50)return false;
 if(tag==0xFFFE&&size<40)return false;
 data.assign(rt::host_ptr(p),rt::host_ptr(p)+size);return true;
}
struct CallbackThread {
 bool foreign=false;
 X86* cpu(){
  if(auto* c=rt::current_cpu())return c;
  foreign=true;return rt::attach_foreign_thread();
 }
 ~CallbackThread(){if(foreign)rt::detach_foreign_thread();}
};
X86* callback_cpu(){thread_local CallbackThread thread;return thread.cpu();}
// Public IXAPO 2.7 ABI: IUnknown followed by the ten IXAPO methods.
// https://learn.microsoft.com/windows/win32/api/xapo/nn-xapo-ixapo
// The 2.7 interface IDs are also recorded in Wine's public include/xapo.idl.
const Guid iid_xapo27={1,0xC0,0x0B,0xA9,0x97,0xE8,0x97,0xE8,0x55,0xE4,0x9E,0x47,0,0,0,0};
const Guid iid_xapo_parameters27={1,0xC0,0x0B,0xA9,0x97,0xE8,0x97,0xE8,0x55,0xE4,0x9E,0x47,0,0,0,1};
struct GuestMemory {
 uint32_t allocation=0,address=0;uint32_t size=0;
 GuestMemory()=default;
 explicit GuestMemory(uint32_t bytes):size(bytes){
  if(bytes>0x7FFFFFE0u)throw std::bad_alloc();
  allocation=rt::heap_alloc(bytes+15,true);if(!allocation)throw std::bad_alloc();
  address=(allocation+15)&~15u;
 }
 GuestMemory(const GuestMemory&)=delete;
 GuestMemory& operator=(const GuestMemory&)=delete;
 GuestMemory(GuestMemory&& other)noexcept:allocation(other.allocation),address(other.address),size(other.size){other.allocation=0;}
 GuestMemory& operator=(GuestMemory&& other)noexcept{
  if(this!=&other){if(allocation)rt::heap_free(allocation);allocation=other.allocation;address=other.address;size=other.size;other.allocation=0;}return *this;
 }
 ~GuestMemory(){if(allocation)rt::heap_free(allocation);}
};
uint32_t effect_invoke(uint32_t guest,unsigned slot,std::initializer_list<uint32_t> args){
 X86* cpu=callback_cpu();if(!cpu||!span(guest,4))return INVALID;
 uint32_t table=rd32(guest);if(!span(table+slot*4,4))return INVALID;
 uint32_t target=rd32(table+slot*4);if(!rt::lookup(target))return NOTIMPL;
 // Native FAudio is below a guest COM call on control threads. Preserve that
 // guest context across the nested callback, including its flags and XMM/x87.
 X86 saved=*cpu;uint32_t result=rt::invoke(cpu,target,args,true);*cpu=saved;return result;
}
uint32_t query_effect(uint32_t object,const Guid& iid){
 GuestMemory memory(20);std::memcpy(rt::host_ptr(memory.address),iid.data(),16);
 uint32_t rc=effect_invoke(object,0,{object,memory.address,memory.address+16});
 return rc?0:rd32(memory.address+16);
}
uint32_t effect_callback(uint32_t guest,unsigned slot,std::initializer_list<uint32_t> args){
 if(!span(guest,4)||!span(rd32(guest)+slot*4,4)||!rt::lookup(rd32(rd32(guest)+slot*4)))
  rt::fatal("guest XAPO callback became invalid: object=%08X slot=%u",guest,slot);
 return effect_invoke(guest,slot,args);
}
struct GuestEffect {
 FAPO native{};std::atomic<int32_t> refs{1};uint32_t xapo=0,parameters=0;
 struct Port {GuestMemory format,audio;uint32_t frames=0,align=0,channels=0,rate=0;bool floating=false;};
 std::vector<Port> input,output;GuestMemory input_descriptors,output_descriptors,parameter_data,parameter_result;
 bool locked=false;std::atomic<bool> first_process{true};
 std::atomic<unsigned> initialize_parameter_logs{0},set_parameter_logs{0};
 std::shared_ptr<diag::Probe> input_probe,output_probe;
 void trace_parameters(const char* operation,const void* data,uint32_t bytes,std::atomic<unsigned>& calls){
  if(!diag::enabled()||bytes!=20||!data||calls.fetch_add(1)>=4)return;
  std::array<uint32_t,5> words{};std::memcpy(words.data(),data,20);
  rt::log("audio XAPO %s object=%08X bytes=20 values=[%.9g,%.9g,%.9g,%.9g,%.9g] words=[%08X,%08X,%08X,%08X,%08X]",operation,xapo,
   number(words[0]),number(words[1]),number(words[2]),number(words[3]),number(words[4]),words[0],words[1],words[2],words[3],words[4]);
 }
 explicit GuestEffect(uint32_t p,uint32_t params):xapo(p),parameters(params),parameter_data(65536),parameter_result(65536){
  input_probe=diag::make_probe("xapo-input",p);output_probe=diag::make_probe("xapo-output",p);
  if(input_probe)rt::log("audio XAPO probe object=%08X vtable=%08X parameters=%08X",p,rd32(p),params);
  native.AddRef=[](void* p)->int32_t{return ++static_cast<GuestEffect*>(p)->refs;};
  native.Release=[](void* p)->int32_t{auto* self=static_cast<GuestEffect*>(p);int32_t n=--self->refs;if(!n)delete self;return n;};
  native.GetRegistrationProperties=[](void* p,FAPORegistrationProperties** out)->uint32_t{
   if(!out)return POINTER;try{auto* self=static_cast<GuestEffect*>(p);GuestMemory result(4);
   uint32_t rc=effect_callback(self->xapo,3,{self->xapo,result.address});uint32_t guest=rd32(result.address);
   if(rc)return rc;
   if(!span(guest,sizeof(FAPORegistrationProperties))){if(guest)rt::heap_free(guest);return INVALID;}
   // XAPOAlloc/Free is CoTaskMemAlloc/Free; the guest allocator uses rt::heap.
   auto* copy=static_cast<FAPORegistrationProperties*>(std::malloc(sizeof(FAPORegistrationProperties)));
   if(copy)std::memcpy(copy,rt::host_ptr(guest),sizeof *copy);rt::heap_free(guest);
   if(!copy)return NOMEMORY;*out=copy;return OK;}catch(const std::bad_alloc&){return NOMEMORY;}
  };
  native.IsInputFormatSupported=[](void* p,const FAudioWaveFormatEx* a,const FAudioWaveFormatEx* b,FAudioWaveFormatEx** out)->uint32_t{try{return static_cast<GuestEffect*>(p)->format_supported(4,a,b,out);}catch(const std::bad_alloc&){return NOMEMORY;}};
  native.IsOutputFormatSupported=[](void* p,const FAudioWaveFormatEx* a,const FAudioWaveFormatEx* b,FAudioWaveFormatEx** out)->uint32_t{try{return static_cast<GuestEffect*>(p)->format_supported(5,a,b,out);}catch(const std::bad_alloc&){return NOMEMORY;}};
  native.Initialize=[](void* p,const void* data,uint32_t bytes)->uint32_t{
   if(bytes>(16u<<20)||(!data&&bytes))return INVALID;try{auto* self=static_cast<GuestEffect*>(p);GuestMemory copy(bytes);
   if(bytes)std::memcpy(rt::host_ptr(copy.address),data,bytes);
   self->trace_parameters("Initialize",data,bytes,self->initialize_parameter_logs);
   return effect_callback(self->xapo,6,{self->xapo,bytes?copy.address:0,bytes});}catch(const std::bad_alloc&){return NOMEMORY;}
  };
  native.Reset=[](void* p){auto* self=static_cast<GuestEffect*>(p);effect_callback(self->xapo,7,{self->xapo});};
  native.LockForProcess=[](void* p,uint32_t ni,const FAPOLockForProcessBufferParameters* in,uint32_t no,const FAPOLockForProcessBufferParameters* out)->uint32_t{
   try{return static_cast<GuestEffect*>(p)->lock(ni,in,no,out);}catch(const std::bad_alloc&){return NOMEMORY;}
  };
  native.UnlockForProcess=[](void* p){static_cast<GuestEffect*>(p)->unlock();};
  native.Process=[](void* p,uint32_t ni,const FAPOProcessBufferParameters* in,uint32_t no,FAPOProcessBufferParameters* out,int32_t enabled){static_cast<GuestEffect*>(p)->process(ni,in,no,out,enabled);};
  native.CalcInputFrames=[](void* p,uint32_t n)->uint32_t{auto* self=static_cast<GuestEffect*>(p);return effect_callback(self->xapo,11,{self->xapo,n});};
  native.CalcOutputFrames=[](void* p,uint32_t n)->uint32_t{auto* self=static_cast<GuestEffect*>(p);return effect_callback(self->xapo,12,{self->xapo,n});};
  native.SetParameters=[](void* p,const void* data,uint32_t bytes){auto* self=static_cast<GuestEffect*>(p);
   if(!self->parameters||bytes>self->parameter_data.size||(!data&&bytes))rt::fatal("invalid guest XAPO SetParameters");
   if(bytes)std::memcpy(rt::host_ptr(self->parameter_data.address),data,bytes);
   self->trace_parameters("SetParameters",data,bytes,self->set_parameter_logs);
   effect_callback(self->parameters,3,{self->parameters,self->parameter_data.address,bytes});
  };
  native.GetParameters=[](void* p,void* data,uint32_t bytes){auto* self=static_cast<GuestEffect*>(p);
   if(!self->parameters||bytes>65536||(!data&&bytes))rt::fatal("invalid guest XAPO GetParameters");
   effect_callback(self->parameters,4,{self->parameters,self->parameter_result.address,bytes});
   if(bytes)std::memcpy(data,rt::host_ptr(self->parameter_result.address),bytes);
  };
 }
 ~GuestEffect(){unlock();if(parameters)effect_callback(parameters,2,{parameters});if(xapo)effect_callback(xapo,2,{xapo});}
 static GuestMemory format_copy(const FAudioWaveFormatEx* format){
  if(!format||format->cbSize>4078)throw std::bad_alloc();GuestMemory copy(18+format->cbSize);
  std::memcpy(rt::host_ptr(copy.address),format,copy.size);return copy;
 }
 uint32_t format_supported(unsigned slot,const FAudioWaveFormatEx* a,const FAudioWaveFormatEx* b,FAudioWaveFormatEx** out){
  if(!a||!b||a->cbSize>4078||b->cbSize>4078)return INVALID;
  GuestMemory first=format_copy(a),second=format_copy(b),result(4);
  uint32_t rc=effect_callback(xapo,slot,{xapo,first.address,second.address,out?result.address:0});
  // On S_OK the optional supported-format output remains untouched.
  if(rc==0x88970001u&&out&&rd32(result.address)){
   uint32_t at=rd32(result.address);if(!span(at,18)){rt::heap_free(at);return INVALID;}
   uint32_t size=18+rd16(at+16);if(size>4096||!span(at,size)){rt::heap_free(at);return INVALID;}
   auto* copy=static_cast<FAudioWaveFormatEx*>(std::malloc(size));if(copy)std::memcpy(copy,rt::host_ptr(at),size);rt::heap_free(at);
   if(!copy)return NOMEMORY;*out=copy;
  }return rc;
 }
 static bool prepare_ports(uint32_t n,const FAPOLockForProcessBufferParameters* parameters,std::vector<Port>& ports,GuestMemory& descriptions){
  if(n>64||(n&&!parameters))return false;descriptions=GuestMemory(n*8);ports.reserve(n);
  uint64_t total=0;
  for(uint32_t i=0;i<n;++i){const auto* f=parameters[i].pFormat;
   if(!f||f->cbSize>4078||!f->nBlockAlign||f->nChannels<1||f->nChannels>64)return false;
   uint64_t capacity=uint64_t(parameters[i].MaxFrameCount)*f->nBlockAlign;total+=capacity;
   if(total>(64u<<20))return false;Port port;port.format=format_copy(f);port.audio=GuestMemory(uint32_t(capacity));port.frames=parameters[i].MaxFrameCount;port.align=f->nBlockAlign;port.channels=f->nChannels;port.rate=f->nSamplesPerSec;
   uint32_t subtype=0;if(f->cbSize>=22)std::memcpy(&subtype,reinterpret_cast<const uint8_t*>(f)+24,4);
   port.floating=f->wBitsPerSample==32&&f->nBlockAlign==f->nChannels*4&&(f->wFormatTag==3||(f->wFormatTag==0xFFFE&&subtype==3));
   wr32(descriptions.address+i*8,port.format.address);wr32(descriptions.address+i*8+4,port.frames);ports.push_back(std::move(port));
  }return true;
 }
 uint32_t lock(uint32_t ni,const FAPOLockForProcessBufferParameters* in,uint32_t no,const FAPOLockForProcessBufferParameters* out){
  if(locked)return OK; // IXAPO: subsequent locks leave the current configuration unchanged.
  std::vector<Port> inputs,outputs;GuestMemory in_lock,out_lock;
  if(!prepare_ports(ni,in,inputs,in_lock)||!prepare_ports(no,out,outputs,out_lock))return INVALID;
  if(input_probe&&ni&&no)rt::log("audio XAPO format object=%08X input=%uch/%uHz/%ualign/%uframes output=%uch/%uHz/%ualign/%uframes",xapo,inputs[0].channels,inputs[0].rate,inputs[0].align,inputs[0].frames,outputs[0].channels,outputs[0].rate,outputs[0].align,outputs[0].frames);
  GuestMemory in_process(ni*12),out_process(no*12);
  uint32_t rc=effect_callback(xapo,8,{xapo,ni,ni?in_lock.address:0,no,no?out_lock.address:0});
  if(g_trace)rt::log("audio guest XAPO LockForProcess object=%08X input=%u output=%u = %08X",xapo,ni,no,rc);
  if(rc)return rc;input=std::move(inputs);output=std::move(outputs);input_descriptors=std::move(in_process);output_descriptors=std::move(out_process);locked=true;return OK;
 }
 void unlock(){if(locked){effect_callback(xapo,9,{xapo});locked=false;}input.clear();output.clear();input_descriptors=GuestMemory();output_descriptors=GuestMemory();}
 void process(uint32_t ni,const FAPOProcessBufferParameters* in,uint32_t no,FAPOProcessBufferParameters* out,int32_t enabled){
  if(!locked||ni!=input.size()||no!=output.size()||(ni&&!in)||(no&&!out))rt::fatal("guest XAPO Process without matching locked buffers");
  for(uint32_t i=0;i<ni;++i){const auto& port=input[i];if(in[i].ValidFrameCount>port.frames||!in[i].pBuffer||in[i].BufferFlags>FAPO_BUFFER_VALID)rt::fatal("invalid guest XAPO input buffer");
   if(input_probe&&port.floating)input_probe->observe(static_cast<const float*>(in[i].pBuffer),size_t(in[i].ValidFrameCount)*port.channels,port.channels,port.rate,in[i].BufferFlags==FAPO_BUFFER_SILENT);
   uint32_t bytes=in[i].ValidFrameCount*port.align;
   if(in[i].BufferFlags==FAPO_BUFFER_SILENT)std::memset(rt::host_ptr(port.audio.address),0,bytes);
   else std::memcpy(rt::host_ptr(port.audio.address),in[i].pBuffer,bytes);
   uint32_t d=input_descriptors.address+i*12;wr32(d,port.audio.address);wr32(d+4,in[i].BufferFlags);wr32(d+8,in[i].ValidFrameCount);
  }
  for(uint32_t i=0;i<no;++i){const auto& port=output[i];if(out[i].ValidFrameCount>port.frames||!out[i].pBuffer)rt::fatal("invalid guest XAPO output buffer");
   uint32_t address=port.audio.address;
   for(uint32_t j=0;j<ni;++j)if(out[i].pBuffer==in[j].pBuffer){if(port.audio.size>input[j].audio.size)rt::fatal("incompatible guest XAPO aliased buffers");address=input[j].audio.address;break;}
   uint32_t d=output_descriptors.address+i*12;wr32(d,address);wr32(d+4,out[i].BufferFlags);wr32(d+8,out[i].ValidFrameCount);
  }
  if(g_trace&&first_process.exchange(false))rt::log("audio guest XAPO first Process object=%08X enabled=%d input=%u output=%u",xapo,enabled,ni,no);
  effect_callback(xapo,10,{xapo,ni,ni?input_descriptors.address:0,no,no?output_descriptors.address:0,uint32_t(enabled)});
  for(uint32_t i=0;i<no;++i){uint32_t d=output_descriptors.address+i*12,at=rd32(d),flags=rd32(d+4),frames=rd32(d+8);
   if(frames>output[i].frames||flags>FAPO_BUFFER_VALID||!span(at,uint64_t(frames)*output[i].align))rt::fatal("invalid guest XAPO Process result");
   uint32_t bytes=frames*output[i].align;
   if(flags==FAPO_BUFFER_SILENT)std::memset(out[i].pBuffer,0,bytes);else std::memcpy(out[i].pBuffer,rt::host_ptr(at),bytes);
   out[i].BufferFlags=static_cast<FAPOBufferFlags>(flags);out[i].ValidFrameCount=frames;
   if(output_probe&&output[i].floating)output_probe->observe(static_cast<const float*>(out[i].pBuffer),size_t(frames)*output[i].channels,output[i].channels,output[i].rate,flags==FAPO_BUFFER_SILENT);
  }
 }
};
FAPO* guest_effect(uint32_t guest,bool& parameters){
 parameters=false;if(!span(guest,4))return nullptr;
 uint32_t xapo=query_effect(guest,iid_xapo27);if(!xapo)return nullptr;
 if(!span(xapo,4)||!span(rd32(xapo),13*4)){effect_invoke(xapo,2,{xapo});return nullptr;}
 for(unsigned i=0;i<13;++i)if(!rt::lookup(rd32(rd32(xapo)+i*4))){effect_invoke(xapo,2,{xapo});return nullptr;}
 uint32_t params=query_effect(guest,iid_xapo_parameters27);
 if(params&&(!span(params,4)||!span(rd32(params),5*4)||!rt::lookup(rd32(rd32(params)+12))||!rt::lookup(rd32(rd32(params)+16)))){effect_invoke(params,2,{params});params=0;}
 try{auto* adapter=new GuestEffect(xapo,params);parameters=params!=0;return &adapter->native;}
 catch(...){if(params)effect_invoke(params,2,{params});effect_invoke(xapo,2,{xapo});throw;}
}
bool callback_object(uint32_t guest,unsigned slots){
 if(!span(guest,4))return false;uint32_t table=rd32(guest);
 if(!span(table,uint64_t(slots)*4))return false;
 for(unsigned i=0;i<slots;++i)if(!rt::lookup(rd32(table+i*4)))return false;
 return true;
}
void call_method(uint32_t guest,unsigned slot,std::initializer_list<uint32_t> args){
 X86* c=callback_cpu();if(!c||!span(guest,4))return;
 const uint32_t table=rd32(guest);if(!span(table+slot*4,4))return;
 const uint32_t fn=rd32(table+slot*4);if(!rt::lookup(fn))return;
 auto at=args.begin();
 if(args.size()==0)rt::invoke(c,fn,{guest},true);
 else if(args.size()==1)rt::invoke(c,fn,{guest,at[0]},true);
 else if(args.size()==2)rt::invoke(c,fn,{guest,at[0],at[1]},true);
}
struct VoiceCallbacks {
 FAudioVoiceCallback native{};uint32_t guest=0;
 explicit VoiceCallbacks(uint32_t p):guest(p){
  native.OnVoiceProcessingPassStart=[](FAudioVoiceCallback*p,uint32_t n){call_method(reinterpret_cast<VoiceCallbacks*>(p)->guest,0,{n});};
  native.OnVoiceProcessingPassEnd=[](FAudioVoiceCallback*p){call_method(reinterpret_cast<VoiceCallbacks*>(p)->guest,1,{});};
  native.OnStreamEnd=[](FAudioVoiceCallback*p){call_method(reinterpret_cast<VoiceCallbacks*>(p)->guest,2,{});};
  native.OnBufferStart=[](FAudioVoiceCallback*p,void*ctx){call_method(reinterpret_cast<VoiceCallbacks*>(p)->guest,3,{uint32_t(uintptr_t(ctx))});};
  native.OnBufferEnd=[](FAudioVoiceCallback*p,void*ctx){call_method(reinterpret_cast<VoiceCallbacks*>(p)->guest,4,{uint32_t(uintptr_t(ctx))});};
  native.OnLoopEnd=[](FAudioVoiceCallback*p,void*ctx){call_method(reinterpret_cast<VoiceCallbacks*>(p)->guest,5,{uint32_t(uintptr_t(ctx))});};
  native.OnVoiceError=[](FAudioVoiceCallback*p,void*ctx,uint32_t error){call_method(reinterpret_cast<VoiceCallbacks*>(p)->guest,6,{uint32_t(uintptr_t(ctx)),error});};
 }
};
struct EngineCallbacks {
 FAudioEngineCallback native{};uint32_t guest=0;
 explicit EngineCallbacks(uint32_t p):guest(p){
  native.OnProcessingPassStart=[](FAudioEngineCallback*p){call_method(reinterpret_cast<EngineCallbacks*>(p)->guest,0,{});};
  native.OnProcessingPassEnd=[](FAudioEngineCallback*p){call_method(reinterpret_cast<EngineCallbacks*>(p)->guest,1,{});};
  native.OnCriticalError=[](FAudioEngineCallback*p,uint32_t error){call_method(reinterpret_cast<EngineCallbacks*>(p)->guest,2,{error});};
 }
};
uint32_t create_voice(const std::shared_ptr<Object>& engine,Type type,const Args&a){
 if(!span(a[1],4))return POINTER;wr32(a[1],0);
 auto value=std::make_shared<Object>(type);value->parent=engine;
 uint32_t rc=INVALID;std::vector<uint8_t> format;
 FAudioEffectChain chain{};std::vector<FAudioEffectDescriptor> effects;std::vector<std::shared_ptr<FAPO>> adapters;std::vector<uint32_t> parameter_sizes;
 const uint32_t fx=a[type==Type::Master?6:7];
 if(!read_effects(fx,chain,effects,adapters,parameter_sizes))return fx&&!no_effects(fx)?NOTIMPL:INVALID;
 FAudioVoiceSends sends{};std::vector<FAudioSendDescriptor> descriptors;
 if(type==Type::Master){
  if(engine->diagnostic){uint32_t channels=a[2];if(!channels){FAudioDeviceDetails details{};if(!FAudio_GetDeviceDetails(engine->xa,a[5],&details))channels=details.OutputFormat.Format.nChannels;}
   if(chain.EffectCount)channels=chain.pEffectDescriptors[chain.EffectCount-1].OutputChannels;engine->diagnostic->configure(channels);}
  rc=FAudio_CreateMasteringVoice(engine->xa,reinterpret_cast<FAudioMasteringVoice**>(&value->voice),a[2],a[3],a[4],a[5],chain.EffectCount?&chain:nullptr);
 }else if(type==Type::Submix){
  if(!read_sends(a[6],sends,descriptors))return INVALID;
  rc=FAudio_CreateSubmixVoice(engine->xa,reinterpret_cast<FAudioSubmixVoice**>(&value->voice),a[2],a[3],a[4],a[5],a[6]?&sends:nullptr,chain.EffectCount?&chain:nullptr);
 }else{
  if(a[5]){if(!callback_object(a[5],7))return INVALID;value->callbacks=std::make_shared<VoiceCallbacks>(a[5]);}
  if(!read_waveformat(a[2],format)||!read_sends(a[6],sends,descriptors)||!std::isfinite(number(a[4])))return INVALID;
  rc=FAudio_CreateSourceVoice(engine->xa,reinterpret_cast<FAudioSourceVoice**>(&value->voice),reinterpret_cast<const FAudioWaveFormatEx*>(format.data()),a[3],number(a[4]),value->callbacks?&value->callbacks->native:nullptr,a[6]?&sends:nullptr,chain.EffectCount?&chain:nullptr);
 }
 if(rc)return rc;value->effect_count=chain.EffectCount;value->effect_parameter_sizes=std::move(parameter_sizes);
 const uint32_t proxy=publish(value);
 if(!proxy){FAudioVoice_DestroyVoice(value->voice);return NOMEMORY;}
 if(diag::enabled()){
  FAudioVoiceDetails details{};FAudioVoice_GetVoiceDetails(value->voice,&details);
  rt::log("audio voice probe type=%s object=%08X channels=%u rate=%u flags=%08X effects=%u",type_name(type),proxy,details.InputChannels,details.InputSampleRate,details.CreationFlags,chain.EffectCount);
  if(type==Type::Source)rt::log("audio source format object=%08X tag=%u channels=%u rate=%u align=%u bits=%u maxRatio=%.9g",proxy,rd16(a[2]),rd16(a[2]+2),rd32(a[2]+4),rd16(a[2]+12),rd16(a[2]+14),number(a[4]));
 }
 wr32(a[1],proxy);return OK;
}
uint32_t xa_method(const std::shared_ptr<Object>& o,unsigned slot,const Args&a){
 switch(slot){
 case 3:{if(!span(a[1],4))return POINTER;uint32_t n=0,rc=FAudio_GetDeviceCount(o->xa,&n);if(!rc)wr32(a[1],n);return rc;}
 case 4:{if(!span(a[2],1068))return POINTER;FAudioDeviceDetails details{};uint32_t rc=FAudio_GetDeviceDetails(o->xa,a[1],&details);
  static_assert(sizeof(FAudioDeviceDetails)==1068);if(!rc)std::memcpy(rt::host_ptr(a[2]),&details,sizeof details);return rc;}
 case 5:return FAudio_Initialize(o->xa,a[1],a[2]);
 case 6:{if(!callback_object(a[1],3)||o->engine_callbacks.count(a[1]))return INVALID;
  auto cb=std::make_shared<EngineCallbacks>(a[1]);uint32_t rc=FAudio_RegisterForCallbacks(o->xa,&cb->native);if(!rc)o->engine_callbacks.emplace(a[1],cb);return rc;}
 case 7:{auto it=o->engine_callbacks.find(a[1]);if(it==o->engine_callbacks.end())return INVALID;FAudio_UnregisterForCallbacks(o->xa,&it->second->native);o->engine_callbacks.erase(it);return OK;}
 case 8:return create_voice(o,Type::Source,a);
 case 9:return create_voice(o,Type::Submix,a);
 case 10:return create_voice(o,Type::Master,a);
 case 11:return FAudio_StartEngine(o->xa);
 case 12:FAudio_StopEngine(o->xa);return OK;
 case 13:return FAudio_CommitOperationSet(o->xa,a[1]);
 case 14:{if(!span(a[1],64))return POINTER;FAudioPerformanceData data{};FAudio_GetPerformanceData(o->xa,&data);static_assert(sizeof data==64);std::memcpy(rt::host_ptr(a[1]),&data,64);return OK;}
 case 15:{if(!span(a[1],24)||a[2])return INVALID;FAudioDebugConfiguration config{};std::memcpy(&config,rt::host_ptr(a[1]),24);FAudio_SetDebugConfiguration(o->xa,&config,nullptr);return OK;}
 default:return NOTIMPL;
 }
}
uint32_t voice_method(const std::shared_ptr<Object>& o,unsigned slot,const Args&a){
 if(!o->voice)return INVALID;
 auto* voice=o->voice;
 switch(slot){
 case 0:{if(!span(a[1],12))return POINTER;FAudioVoiceDetails d{};FAudioVoice_GetVoiceDetails(voice,&d);wr32(a[1],d.CreationFlags);wr32(a[1]+4,d.InputChannels);wr32(a[1]+8,d.InputSampleRate);return OK;}
 case 1:{FAudioVoiceSends sends{};std::vector<FAudioSendDescriptor> data;if(!read_sends(a[1],sends,data))return INVALID;return FAudioVoice_SetOutputVoices(voice,a[1]?&sends:nullptr);}
 case 2:{FAudioEffectChain chain{};std::vector<FAudioEffectDescriptor> effects;std::vector<std::shared_ptr<FAPO>> adapters;std::vector<uint32_t> parameter_sizes;
  if(!read_effects(a[1],chain,effects,adapters,parameter_sizes))return NOTIMPL;
  uint32_t rc=FAudioVoice_SetEffectChain(voice,chain.EffectCount?&chain:nullptr);if(!rc){o->effect_count=chain.EffectCount;o->effect_parameter_sizes=std::move(parameter_sizes);}return rc;}
 case 3:case 4:if(a[1]>=o->effect_count)return INVALID;
  return slot==3?FAudioVoice_EnableEffect(voice,a[1],a[2]):FAudioVoice_DisableEffect(voice,a[1],a[2]);
 case 5:{if(a[1]>=o->effect_count)return INVALID;if(!span(a[2],4))return POINTER;int32_t enabled=0;FAudioVoice_GetEffectState(voice,a[1],&enabled);wr32(a[2],enabled!=0);return OK;}
 case 6:case 7:{if(a[1]>=o->effect_count)return INVALID;
  uint32_t limit=o->effect_parameter_sizes[a[1]];
  if(!limit)return NOTIMPL;if(a[3]>limit||(limit==sizeof(FAudioFXReverbParameters)&&a[3]!=limit))return INVALID;
  if(!span(a[2],a[3]))return POINTER;
  if(slot==6)return FAudioVoice_SetEffectParameters(voice,a[1],rt::host_ptr(a[2]),a[3],a[4]);
  return FAudioVoice_GetEffectParameters(voice,a[1],rt::host_ptr(a[2]),a[3]);}

 case 8:{if(!span(a[1],12))return POINTER;FAudioFilterParameters p{};std::memcpy(&p,rt::host_ptr(a[1]),12);return FAudioVoice_SetFilterParameters(voice,&p,a[2]);}
 case 9:{if(!span(a[1],12))return POINTER;FAudioFilterParameters p{};FAudioVoice_GetFilterParameters(voice,&p);std::memcpy(rt::host_ptr(a[1]),&p,12);return OK;}
 case 10:case 11:{auto destination=get(a[1]);if(!destination||!destination->voice||!span(a[2],12))return INVALID;FAudioFilterParameters p{};
  if(slot==10){std::memcpy(&p,rt::host_ptr(a[2]),12);return FAudioVoice_SetOutputFilterParameters(voice,destination->voice,&p,a[3]);}
  FAudioVoice_GetOutputFilterParameters(voice,destination->voice,&p);std::memcpy(rt::host_ptr(a[2]),&p,12);return OK;}
 case 12:if(!std::isfinite(number(a[1])))return INVALID;return FAudioVoice_SetVolume(voice,number(a[1]),a[2]);
 case 13:{if(!span(a[1],4))return POINTER;float value=0;FAudioVoice_GetVolume(voice,&value);put_float(a[1],value);return OK;}
 case 14:case 15:{if(a[1]>64||!a[1]||!span(a[2],uint64_t(a[1])*4))return INVALID;std::vector<float> values(a[1]);
  if(slot==14){std::memcpy(values.data(),rt::host_ptr(a[2]),values.size()*4);for(float v:values)if(!std::isfinite(v))return INVALID;return FAudioVoice_SetChannelVolumes(voice,a[1],values.data(),a[3]);}
  FAudioVoice_GetChannelVolumes(voice,a[1],values.data());std::memcpy(rt::host_ptr(a[2]),values.data(),values.size()*4);return OK;}
 case 16:case 17:{auto destination=get(a[1]);if(a[1]&&(!destination||!destination->voice))return INVALID;
  uint64_t count=uint64_t(a[2])*a[3];if(!count||a[2]>64||a[3]>64||!span(a[4],count*4))return INVALID;
  std::vector<float> values(count);if(slot==16){std::memcpy(values.data(),rt::host_ptr(a[4]),count*4);for(float v:values)if(!std::isfinite(v))return INVALID;return FAudioVoice_SetOutputMatrix(voice,destination?destination->voice:nullptr,a[2],a[3],values.data(),a[5]);}
  FAudioVoice_GetOutputMatrix(voice,destination?destination->voice:nullptr,a[2],a[3],values.data());std::memcpy(rt::host_ptr(a[4]),values.data(),count*4);return OK;}
 case 18:FAudioVoice_DestroyVoice(voice);o->voice=nullptr;erase(o);return OK;
 default:break;
 }
 if(o->type!=Type::Source)return NOTIMPL;
 auto* source=static_cast<FAudioSourceVoice*>(voice);
 switch(slot){
 case 19:return FAudioSourceVoice_Start(source,a[1],a[2]);
 case 20:return FAudioSourceVoice_Stop(source,a[1],a[2]);
 case 21:{if(!span(a[1],36))return POINTER;FAudioBuffer b{};b.Flags=rd32(a[1]);b.AudioBytes=rd32(a[1]+4);
  uint32_t data=rd32(a[1]+8);if(!span(data,b.AudioBytes))return INVALID;
  b.pAudioData=rt::host_ptr(data);b.PlayBegin=rd32(a[1]+12);b.PlayLength=rd32(a[1]+16);b.LoopBegin=rd32(a[1]+20);b.LoopLength=rd32(a[1]+24);b.LoopCount=rd32(a[1]+28);b.pContext=reinterpret_cast<void*>(uintptr_t(rd32(a[1]+32)));
  if(a[2])return NOTIMPL;return FAudioSourceVoice_SubmitSourceBuffer(source,&b,nullptr);}
 case 22:return FAudioSourceVoice_FlushSourceBuffers(source);
 case 23:return FAudioSourceVoice_Discontinuity(source);
 case 24:return FAudioSourceVoice_ExitLoop(source,a[1]);
 case 25:{if(!span(a[1],16))return POINTER;FAudioVoiceState state{};FAudioSourceVoice_GetState(source,&state,0);wr32(a[1],uint32_t(uintptr_t(state.pCurrentBufferContext)));wr32(a[1]+4,state.BuffersQueued);wr32(a[1]+8,uint32_t(state.SamplesPlayed));wr32(a[1]+12,uint32_t(state.SamplesPlayed>>32));return OK;}
 case 26:if(!std::isfinite(number(a[1])))return INVALID;return FAudioSourceVoice_SetFrequencyRatio(source,number(a[1]),a[2]);
 case 27:{if(!span(a[1],4))return POINTER;float value=0;FAudioSourceVoice_GetFrequencyRatio(source,&value);put_float(a[1],value);return OK;}
 case 28:return FAudioSourceVoice_SetSourceSampleRate(source,a[1]);
 default:return NOTIMPL;
 }
}
struct FileIO { uint32_t handle=0; };
int32_t read_file(void* file,void* buffer,uint32_t bytes,uint32_t* transferred,FACTOverlapped* overlap){
 auto* io=static_cast<FileIO*>(file);if(!io||!buffer||!overlap)return 0;
 X86* c=callback_cpu();const uint32_t fn=resolve_export("kernel32.dll","ReadFile",0);
 if(!c||!fn||bytes>(64u<<20))return 0;
 const uint32_t memory=rt::heap_alloc(bytes+32,true);if(!memory)return 0;
 const uint32_t count=memory+bytes,ov=count+4;
 wr32(ov+8,overlap->Offset);wr32(ov+12,overlap->OffsetHigh);
 const uint32_t result=rt::invoke(c,fn,{io->handle,memory,bytes,count,ov},true);
 const uint32_t actual=std::min(rd32(count),bytes);
 std::memset(buffer,0,bytes);if(result)std::memcpy(buffer,rt::host_ptr(memory),actual);
 if(transferred)*transferred=result?actual:0;
 overlap->Internal=reinterpret_cast<void*>(uintptr_t(result?0:last_error()));
 overlap->InternalHigh=reinterpret_cast<void*>(uintptr_t(result?actual:0));
 rt::heap_free(memory);return result!=0;
}
int32_t read_result(void*,FACTOverlapped* overlap,uint32_t* transferred,int32_t){
 if(!overlap||!transferred)return 0;
 *transferred=uint32_t(uintptr_t(overlap->InternalHigh));return overlap->Internal==nullptr;
}
uint32_t guest_for(const void* native){
 if(!native)return 0;std::lock_guard lock(objects_mutex);
 for(const auto&[guest,item]:objects)
  if(native==item->soundbank||native==item->wavebank||native==item->cue||native==item->wave)return guest;
 return 0;
}
struct Notification {
 FACTNotificationDescription native{};
 std::weak_ptr<Object> engine;
 uint32_t context=0;std::array<uint8_t,26> description{};std::atomic<bool> active{true};
};
void notify(const FACTNotification* event){
 auto* registration=static_cast<Notification*>(event->pvContext);
 if(!registration||!registration->active.load())return;auto engine=registration->engine.lock();
 if(!engine||!engine->notification_callback)return;
 X86* c=callback_cpu();if(!c)return;
 const uint32_t p=rt::heap_alloc(29,true);if(!p)return;
 wr8(p,event->type);wr32(p+1,uint32_t(SDL_GetTicks()-engine->started_at));wr32(p+5,registration->context);
 if(event->type<=5||event->type==8){
  wr16(p+9,event->cue.cueIndex);wr32(p+11,guest_for(event->cue.pSoundBank));wr32(p+15,guest_for(event->cue.pCue));
  if(event->type==5)wr32(p+19,event->marker.marker);
 }else if(event->type==6)wr32(p+9,guest_for(event->soundBank.pSoundBank));
 else if(event->type==7||event->type==17||event->type==18)wr32(p+9,guest_for(event->waveBank.pWaveBank));
 else if(event->type>=12&&event->type<=16){
  wr32(p+9,guest_for(event->wave.pWaveBank));wr16(p+13,event->wave.waveIndex);wr16(p+15,event->wave.cueIndex);
  wr32(p+17,guest_for(event->wave.pSoundBank));wr32(p+21,guest_for(event->wave.pCue));wr32(p+25,guest_for(event->wave.pWave));
 }
 rt::invoke(c,engine->notification_callback,{p},true);rt::heap_free(p);
}
bool valid_settings(uint32_t p,uint32_t size){
 if(size<77||rd32(p)!=0x46534758u||rd16(p+6)!=42||(rd8(p+18)!=3&&rd8(p+18)!=7))return false;
 uint32_t counts[7],offset[11];for(unsigned i=0;i<7;++i)counts[i]=rd16(p+19+i*2);
 for(unsigned i=0;i<11;++i)offset[i]=rd32(p+33+i*4);
 auto region=[&](uint64_t at,uint64_t n){return at<=size&&n<=size-at;};
 if(!region(offset[0],uint64_t(counts[0])*10)||!region(offset[1],uint64_t(counts[1])*13))return false;
 for(unsigned field:{0u,1u}){
  const uint32_t index=offset[field?5:3];if(!region(index,uint64_t(counts[field])*6))return false;
  for(uint32_t i=0;i<counts[field];++i){uint32_t name=rd32(p+index+i*6);if(name>=size||!std::memchr(rt::host_ptr(p+name),0,size-name))return false;}
 }
 uint64_t rpc=offset[8];for(uint32_t i=0;i<counts[4];++i){if(!region(rpc,5))return false;uint32_t points=rd8(p+uint32_t(rpc)+2);rpc+=5;if(!region(rpc,uint64_t(points)*9))return false;rpc+=uint64_t(points)*9;}
 if(!region(offset[9],uint64_t(counts[5])*5))return false;
 uint64_t parameters=0;for(uint32_t i=0;i<counts[5];++i)parameters+=rd16(p+offset[9]+i*5+1);
 return region(offset[10],parameters*15);
}
uint32_t initialize_fact(const std::shared_ptr<Object>& o,const Args&a){
 if(o->initialized)return 0x8AC70001u;
 if(!span(a[1],44))return POINTER;
 const uint32_t p=a[1];FACTRuntimeParameters params{};
 params.lookAheadTime=rd32(p);uint32_t data=rd32(p+4),size=rd32(p+8);
 if(rd32(p+12)&1)return NOTIMPL;
 if(size){if(size>(64u<<20)||!span(data,size)||!valid_settings(data,size))return INVALIDDATA;
  o->storage.assign(rt::host_ptr(data),rt::host_ptr(data)+size);params.pGlobalSettingsBuffer=o->storage.data();params.globalSettingsBufferSize=size;
 }
 // Native allocators cannot free guest heap addresses. Retain a private copy.
 params.globalSettingsFlags=0;params.globalSettingsAllocAttributes=rd32(p+16);
 if(rd32(p+20)||rd32(p+24))return NOTIMPL;
 params.fileIOCallbacks={read_file,read_result};
 o->notification_callback=rd32(p+28);
 if(o->notification_callback&&!rt::lookup(o->notification_callback))return INVALID;
 params.fnNotificationCallback=o->notification_callback?notify:nullptr;
 std::u16string renderer;
 if(uint32_t text=rd32(p+32)){
  for(unsigned i=0;i<256;++i){if(!span(text+i*2,2))return INVALID;uint16_t ch=rd16(text+i*2);renderer+=char16_t(ch);if(!ch)break;}
  if(renderer.empty()||renderer.back()!=0)return INVALID;
  params.pRendererID=reinterpret_cast<int16_t*>(renderer.data());
 }
 auto xa=get(rd32(p+36),Type::XAudio),master=get(rd32(p+40),Type::Master);
 if(rd32(p+36)&&(!xa||!xa->xa))return INVALID;
 if(rd32(p+40)&&(!master||!master->voice||master->parent!=xa))return INVALID;
 if(!xa)return NOTIMPL; // The game's path supplies its initialized engine.
 params.pXAudio2=xa->xa;params.pMasteringVoice=master?static_cast<FAudioMasteringVoice*>(master->voice):nullptr;
 // FACT releases the supplied audio object during shutdown.
 FAudio_AddRef(xa->xa);
 const uint32_t rc=FACTAudioEngine_Initialize(o->fact,&params);
 if(g_trace)rt::log("audio FACT Initialize object=%08X settings=%08X bytes=%u xa=%08X master=%08X = %08X",o->guest,data,size,xa->guest,master?master->guest:0,rc);
 if(rc){FAudio_Release(xa->xa);return rc;}
 o->initialized=true;o->started_at=SDL_GetTicks();o->external_xa=xa;o->external_master=master;return OK;
}
uint32_t publish_child(const std::shared_ptr<Object>& value,uint32_t output){
 const uint32_t guest=publish(value);if(!guest){
  if(value->soundbank)FACTSoundBank_Destroy(value->soundbank);
  if(value->wavebank)FACTWaveBank_Destroy(value->wavebank);
  if(value->cue)FACTCue_Destroy(value->cue);
  if(value->wave)FACTWave_Destroy(value->wave);
  return NOMEMORY;
 }
 wr32(output,guest);return OK;
}
uint32_t fact_notification(const std::shared_ptr<Object>& o,unsigned slot,const Args&a){
 if(!span(a[1],26))return POINTER;
 if(!rd8(a[1])||rd8(a[1])>18)return INVALID;
 if(rd8(a[1])==8||rd8(a[1])==9||rd8(a[1])==10||rd8(a[1])==11)return NOTIMPL;
 if(slot==16){
  for(auto it=o->notifications.begin();it!=o->notifications.end();++it){
   auto& n=**it;const uint32_t p=a[1];
   if(n.active.load()&&!std::memcmp(n.description.data(),rt::host_ptr(p),26)){
    uint32_t rc=FACTAudioEngine_UnRegisterNotification(o->fact,&n.native);
    if(!rc)n.active=false;return rc;
   }
  }
  return 0x8AC70006u;
 }
 auto n=std::make_shared<Notification>();n->engine=o;
 const uint32_t p=a[1];std::memcpy(n->description.data(),rt::host_ptr(p),26);n->native.type=rd8(p);n->native.flags=rd8(p+1);
 auto sb=get(rd32(p+2),Type::SoundBank),wb=get(rd32(p+6),Type::WaveBank),cue=get(rd32(p+10),Type::Cue),wave=get(rd32(p+14),Type::Wave);
 if((rd32(p+2)&&!sb)||(rd32(p+6)&&!wb)||(rd32(p+10)&&!cue)||(rd32(p+14)&&!wave))return INVALID;
 n->native.pSoundBank=sb?sb->soundbank:nullptr;n->native.pWaveBank=wb?wb->wavebank:nullptr;
 n->native.pCue=cue?cue->cue:nullptr;n->native.pWave=wave?wave->wave:nullptr;
 n->native.cueIndex=rd16(p+18);n->native.waveIndex=rd16(p+20);n->context=rd32(p+22);n->native.pvContext=n.get();
 uint32_t rc=FACTAudioEngine_RegisterNotification(o->fact,&n->native);if(!rc)o->notifications.push_back(n);return rc;
}
bool valid_wavebank(uint32_t p,uint32_t size){
 if(size<148||rd32(p+4)!=46||rd32(p+8)!=44)return false;
 uint32_t offset[5],length[5];
 for(unsigned i=0;i<5;++i){offset[i]=rd32(p+12+i*8);length[i]=rd32(p+16+i*8);
  if(uint64_t(offset[i])+length[i]>size)return false;}
 if(length[0]<96)return false;
 const uint32_t data=p+offset[0],flags=rd32(data),count=rd32(data+4),stride=rd32(data+72);
 if(!count||count>1048576||stride<((flags&0x20000)?4u:24u)||uint64_t(count)*stride>length[1])return false;
 if(!(flags&0x20000))for(uint32_t i=0;i<count;++i){
  uint32_t entry=p+offset[1]+i*stride,format=rd32(entry+4),channels=(format>>2)&7,rate=(format>>5)&0x3FFFF;
  if(!channels||rate<1000||rate>200000)return false;
  if(uint64_t(rd32(entry+8))+rd32(entry+12)>length[4])return false;
 }
 return true;
}
uint32_t engine_method(const std::shared_ptr<Object>& o,unsigned slot,const Args&a){
 switch(slot){
 case 3:{if(!span(a[1],2))return POINTER;uint16_t count=0;uint32_t rc=FACTAudioEngine_GetRendererCount(o->fact,&count);if(!rc)wr16(a[1],count);return rc;}
 case 4:{if(!span(a[2],1024))return POINTER;FACTRendererDetails d{};static_assert(sizeof d==1024);uint32_t rc=FACTAudioEngine_GetRendererDetails(o->fact,uint16_t(a[1]),&d);if(!rc)std::memcpy(rt::host_ptr(a[2]),&d,1024);return rc;}
 case 5:{if(!o->initialized)return NOTINIT;if(!span(a[1],40))return POINTER;FAudioWaveFormatExtensible f{};static_assert(sizeof f==40);uint32_t rc=FACTAudioEngine_GetFinalMixFormat(o->fact,&f);if(!rc)std::memcpy(rt::host_ptr(a[1]),&f,40);return rc;}
 case 6:return initialize_fact(o,a);
 case 7:{uint32_t rc=FACTAudioEngine_ShutDown(o->fact);invalidate_children(o);if(o->initialized&&o->external_master)o->external_master->voice=nullptr;o->initialized=false;o->external_master.reset();o->external_xa.reset();return rc;}
 default:break;
 }
 if(!o->initialized)return NOTINIT;
 switch(slot){
 case 8:return FACTAudioEngine_DoWork(o->fact);
 case 9:case 10:{
  if(!span(a[5],4))return POINTER;wr32(a[5],0);
  if(a[3]&1)return NOTIMPL;
  if(a[2]<52||a[2]>(512u<<20)||!span(a[1],a[2]))return INVALIDDATA;
  const uint32_t signature=rd32(a[1]);
  if((slot==9&&signature!=0x4B424453u)||(slot==10&&signature!=0x444E4257u))return INVALIDDATA;
  if(slot==10&&!valid_wavebank(a[1],a[2]))return INVALIDDATA;
  auto child=std::make_shared<Object>(slot==9?Type::SoundBank:Type::WaveBank);child->parent=o;
  child->storage.assign(rt::host_ptr(a[1]),rt::host_ptr(a[1])+a[2]);
  uint32_t rc=slot==9?FACTAudioEngine_CreateSoundBank(o->fact,child->storage.data(),a[2],a[3]&~1u,a[4],&child->soundbank):
   FACTAudioEngine_CreateInMemoryWaveBank(o->fact,child->storage.data(),a[2],a[3]&~1u,a[4],&child->wavebank);
  if(rc)return rc;return publish_child(child,a[5]);
 }
 case 11:{
  if(!span(a[2],4))return POINTER;wr32(a[2],0);if(!span(a[1],14))return POINTER;
  auto child=std::make_shared<Object>(Type::WaveBank);child->parent=o;child->file=std::make_shared<FileIO>();child->file->handle=rd32(a[1]);
  FACTStreamingParameters p{};p.file=child->file.get();p.offset=rd32(a[1]+4);p.flags=rd32(a[1]+8);p.packetSize=rd16(a[1]+12);
  std::array<uint8_t,52> header{};FACTOverlapped overlap{};overlap.Offset=p.offset;uint32_t transferred=0;
  if(!read_file(p.file,header.data(),52,&transferred,&overlap)||transferred!=52)return INVALIDDATA;
  uint32_t magic=0;std::memcpy(&magic,header.data(),4);if(magic!=0x444E4257u)return INVALIDDATA;

  uint32_t rc=FACTAudioEngine_CreateStreamingWaveBank(o->fact,&p,&child->wavebank);if(rc)return rc;return publish_child(child,a[2]);
 }
 case 12:case 13:case 14:return NOTIMPL;
 case 15:case 16:return fact_notification(o,slot,a);
 case 17:{std::string name;if(!string_at(a[1],name))return 0xFFFF;return FACTAudioEngine_GetCategory(o->fact,name.c_str());}
 case 18:return FACTAudioEngine_Stop(o->fact,uint16_t(a[1]),a[2]);
 case 19:if(!std::isfinite(number(a[2])))return INVALID;return FACTAudioEngine_SetVolume(o->fact,uint16_t(a[1]),number(a[2]));
 case 20:return FACTAudioEngine_Pause(o->fact,uint16_t(a[1]),a[2]!=0);
 case 21:{std::string name;if(!string_at(a[1],name))return 0xFFFF;return FACTAudioEngine_GetGlobalVariableIndex(o->fact,name.c_str());}
 case 22:if(!std::isfinite(number(a[2])))return INVALID;return FACTAudioEngine_SetGlobalVariable(o->fact,uint16_t(a[1]),number(a[2]));
 case 23:{if(!span(a[2],4))return POINTER;float value=0;uint32_t rc=FACTAudioEngine_GetGlobalVariable(o->fact,uint16_t(a[1]),&value);if(!rc)put_float(a[2],value);return rc;}
 default:return NOTIMPL;
 }
}
uint32_t bank_method(const std::shared_ptr<Object>& o,unsigned slot,const Args&a){
 const bool sound=o->type==Type::SoundBank;
 if((sound&&!o->soundbank)||(!sound&&!o->wavebank))return INVALID;
 const unsigned destroy_slot=sound?6:0;
 if(slot==destroy_slot){uint32_t rc=sound?FACTSoundBank_Destroy(o->soundbank):FACTWaveBank_Destroy(o->wavebank);if(!rc){invalidate_children(o);erase(o);}return rc;}
 if((sound&&slot==0)||(!sound&&slot==2)){
  std::string name;if(!string_at(a[1],name))return 0xFFFF;
  return sound?FACTSoundBank_GetCueIndex(o->soundbank,name.c_str()):FACTWaveBank_GetWaveIndex(o->wavebank,name.c_str());
 }
 if(slot==1){if(!span(a[1],2))return POINTER;uint16_t count=0;uint32_t rc=sound?FACTSoundBank_GetNumCues(o->soundbank,&count):FACTWaveBank_GetNumWaves(o->wavebank,&count);if(!rc)wr16(a[1],count);return rc;}
 if((sound&&slot==2)||(!sound&&slot==3)){
  if(sound){FACTCueProperties properties{};static_assert(sizeof properties==268);if(!span(a[2],sizeof properties))return POINTER;
   uint32_t rc=FACTSoundBank_GetCueProperties(o->soundbank,uint16_t(a[1]),&properties);if(!rc)std::memcpy(rt::host_ptr(a[2]),&properties,sizeof properties);return rc;}
  FACTWaveProperties properties{};static_assert(sizeof properties==84);if(!span(a[2],sizeof properties))return POINTER;
  uint32_t rc=FACTWaveBank_GetWaveProperties(o->wavebank,uint16_t(a[1]),&properties);if(!rc)std::memcpy(rt::host_ptr(a[2]),&properties,sizeof properties);return rc;
 }
 const bool prepare=(sound&&slot==3)||(!sound&&slot==4);
 const bool play=(sound&&slot==4)||(!sound&&slot==5);
 if(prepare||play){
  const uint32_t output=a[sound?4:5];if((prepare&&!output)||(output&&!span(output,4)))return POINTER;if(output)wr32(output,0);
  auto child=std::make_shared<Object>(sound?Type::Cue:Type::Wave);child->parent=o;uint32_t rc;
  if(sound){rc=prepare?FACTSoundBank_Prepare(o->soundbank,uint16_t(a[1]),a[2],int32_t(a[3]),&child->cue):
   FACTSoundBank_Play(o->soundbank,uint16_t(a[1]),a[2],int32_t(a[3]),output?&child->cue:nullptr);}
  else{rc=prepare?FACTWaveBank_Prepare(o->wavebank,uint16_t(a[1]),a[2],a[3],uint8_t(a[4]),&child->wave):
   FACTWaveBank_Play(o->wavebank,uint16_t(a[1]),a[2],a[3],uint8_t(a[4]),output?&child->wave:nullptr);}
  if(rc||!output)return rc;return publish_child(child,output);
 }
 if((sound&&slot==5)||(!sound&&slot==6))return sound?FACTSoundBank_Stop(o->soundbank,uint16_t(a[1]),a[2]):FACTWaveBank_Stop(o->wavebank,uint16_t(a[1]),a[2]);
 if(slot==7){if(!span(a[1],4))return POINTER;uint32_t state=0;uint32_t rc=sound?FACTSoundBank_GetState(o->soundbank,&state):FACTWaveBank_GetState(o->wavebank,&state);if(!rc)wr32(a[1],state);return rc;}
 return NOTIMPL;
}
uint32_t playable_method(const std::shared_ptr<Object>& o,unsigned slot,const Args&a){
 const bool cue=o->type==Type::Cue;
 if((cue&&!o->cue)||(!cue&&!o->wave))return INVALID;
 const unsigned destroy=cue?3:0;
 if(slot==destroy){uint32_t rc=cue?FACTCue_Destroy(o->cue):FACTWave_Destroy(o->wave);if(!rc)erase(o);return rc;}
 if((cue&&slot==0)||(!cue&&slot==1))return cue?FACTCue_Play(o->cue):FACTWave_Play(o->wave);
 if((cue&&slot==1)||(!cue&&slot==2))return cue?FACTCue_Stop(o->cue,a[1]):FACTWave_Stop(o->wave,a[1]);
 if((cue&&slot==8)||(!cue&&slot==3))return cue?FACTCue_Pause(o->cue,a[1]!=0):FACTWave_Pause(o->wave,a[1]!=0);
 if((cue&&slot==2)||(!cue&&slot==4)){
  if(!span(a[1],4))return POINTER;uint32_t state=0;uint32_t rc=cue?FACTCue_GetState(o->cue,&state):FACTWave_GetState(o->wave,&state);if(!rc)wr32(a[1],state);return rc;
 }
 if((cue&&slot==4)||(!cue&&slot==7)){
  uint64_t count=uint64_t(a[1])*a[2];if(!count||a[1]>64||a[2]>64||!span(a[3],count*4))return INVALID;
  std::vector<float> matrix(count);std::memcpy(matrix.data(),rt::host_ptr(a[3]),count*4);
  for(float v:matrix)if(!std::isfinite(v))return INVALID;
  return cue?FACTCue_SetMatrixCoefficients(o->cue,a[1],a[2],matrix.data()):FACTWave_SetMatrixCoefficients(o->wave,a[1],a[2],matrix.data());
 }
 if(cue){switch(slot){
  case 5:{std::string name;if(!string_at(a[1],name))return 0xFFFF;return FACTCue_GetVariableIndex(o->cue,name.c_str());}
  case 6:if(!std::isfinite(number(a[2])))return INVALID;return FACTCue_SetVariable(o->cue,uint16_t(a[1]),number(a[2]));
  case 7:{if(!span(a[2],4))return POINTER;float value=0;uint32_t rc=FACTCue_GetVariable(o->cue,uint16_t(a[1]),&value);if(!rc)put_float(a[2],value);return rc;}
  case 9:return NOTIMPL; // Contains a variable-length nested property allocation.
  case 10:{FAudioVoiceSends sends{};std::vector<FAudioSendDescriptor> data;if(!read_sends(a[1],sends,data))return INVALID;return FACTCue_SetOutputVoices(o->cue,a[1]?&sends:nullptr);}
  case 11:{auto voice=get(a[1]);uint64_t count=uint64_t(a[2])*a[3];if((a[1]&&(!voice||!voice->voice))||!count||a[2]>64||a[3]>64||!span(a[4],count*4))return INVALID;
   std::vector<float> matrix(count);std::memcpy(matrix.data(),rt::host_ptr(a[4]),count*4);for(float v:matrix)if(!std::isfinite(v))return INVALID;
   return FACTCue_SetOutputVoiceMatrix(o->cue,voice?voice->voice:nullptr,a[2],a[3],matrix.data());}
  default:return NOTIMPL;
 }}
 switch(slot){
 case 5:return FACTWave_SetPitch(o->wave,int16_t(a[1]));
 case 6:if(!std::isfinite(number(a[1])))return INVALID;return FACTWave_SetVolume(o->wave,number(a[1]));
 case 8:{FACTWaveInstanceProperties p{};static_assert(sizeof p==88);if(!span(a[1],sizeof p))return POINTER;
  uint32_t rc=FACTWave_GetProperties(o->wave,&p);if(!rc)std::memcpy(rt::host_ptr(a[1]),&p,sizeof p);return rc;}
 default:return NOTIMPL;
 }
}
uint32_t execute(X86* c,Type type,unsigned slot,const Args&a){
 auto o=get(a[0],type);if(!o)return INVALID;
 if(type==Type::XAudio||type==Type::Engine||type==Type::Effect){
  if(slot==0)return qi(o,a);
  if(slot==1)return ref(o,true);
  if(slot==2)return ref(o,false);
 }
 switch(type){
 case Type::XAudio:return xa_method(o,slot,a);
 case Type::Master:case Type::Submix:case Type::Source:return voice_method(o,slot,a);
 case Type::Engine:return engine_method(o,slot,a);
 case Type::SoundBank:case Type::WaveBank:return bank_method(o,slot,a);
 case Type::Cue:case Type::Wave:return playable_method(o,slot,a);
 case Type::Effect:return NOTIMPL;
 }
 return NOTIMPL;
}

uint32_t vtable(Type type){
 static std::mutex mutex;static std::unordered_map<int,uint32_t> tables;std::lock_guard lock(mutex);
 auto it=tables.find(int(type));if(it!=tables.end())return it->second;uint32_t table=0;
 switch(type){
 case Type::XAudio: table=make_vtable({&method<Type::XAudio,0,2>,&method<Type::XAudio,1,0>,&method<Type::XAudio,2,0>,&method<Type::XAudio,3,1>,&method<Type::XAudio,4,2>,&method<Type::XAudio,5,2>,&method<Type::XAudio,6,1>,&method<Type::XAudio,7,1>,&method<Type::XAudio,8,7>,&method<Type::XAudio,9,7>,&method<Type::XAudio,10,6>,&method<Type::XAudio,11,0>,&method<Type::XAudio,12,0>,&method<Type::XAudio,13,1>,&method<Type::XAudio,14,1>,&method<Type::XAudio,15,2>});break;
 case Type::Master: table=make_vtable({&method<Type::Master,0,1>,&method<Type::Master,1,1>,&method<Type::Master,2,1>,&method<Type::Master,3,2>,&method<Type::Master,4,2>,&method<Type::Master,5,2>,&method<Type::Master,6,4>,&method<Type::Master,7,3>,&method<Type::Master,8,2>,&method<Type::Master,9,1>,&method<Type::Master,10,3>,&method<Type::Master,11,2>,&method<Type::Master,12,2>,&method<Type::Master,13,1>,&method<Type::Master,14,3>,&method<Type::Master,15,2>,&method<Type::Master,16,5>,&method<Type::Master,17,4>,&method<Type::Master,18,0>});break;
 case Type::Submix: table=make_vtable({&method<Type::Submix,0,1>,&method<Type::Submix,1,1>,&method<Type::Submix,2,1>,&method<Type::Submix,3,2>,&method<Type::Submix,4,2>,&method<Type::Submix,5,2>,&method<Type::Submix,6,4>,&method<Type::Submix,7,3>,&method<Type::Submix,8,2>,&method<Type::Submix,9,1>,&method<Type::Submix,10,3>,&method<Type::Submix,11,2>,&method<Type::Submix,12,2>,&method<Type::Submix,13,1>,&method<Type::Submix,14,3>,&method<Type::Submix,15,2>,&method<Type::Submix,16,5>,&method<Type::Submix,17,4>,&method<Type::Submix,18,0>});break;
 case Type::Source: table=make_vtable({&method<Type::Source,0,1>,&method<Type::Source,1,1>,&method<Type::Source,2,1>,&method<Type::Source,3,2>,&method<Type::Source,4,2>,&method<Type::Source,5,2>,&method<Type::Source,6,4>,&method<Type::Source,7,3>,&method<Type::Source,8,2>,&method<Type::Source,9,1>,&method<Type::Source,10,3>,&method<Type::Source,11,2>,&method<Type::Source,12,2>,&method<Type::Source,13,1>,&method<Type::Source,14,3>,&method<Type::Source,15,2>,&method<Type::Source,16,5>,&method<Type::Source,17,4>,&method<Type::Source,18,0>,&method<Type::Source,19,2>,&method<Type::Source,20,2>,&method<Type::Source,21,2>,&method<Type::Source,22,0>,&method<Type::Source,23,0>,&method<Type::Source,24,1>,&method<Type::Source,25,1>,&method<Type::Source,26,2>,&method<Type::Source,27,1>,&method<Type::Source,28,1>});break;
 case Type::Engine: table=make_vtable({&method<Type::Engine,0,2>,&method<Type::Engine,1,0>,&method<Type::Engine,2,0>,&method<Type::Engine,3,1>,&method<Type::Engine,4,2>,&method<Type::Engine,5,1>,&method<Type::Engine,6,1>,&method<Type::Engine,7,0>,&method<Type::Engine,8,0>,&method<Type::Engine,9,5>,&method<Type::Engine,10,5>,&method<Type::Engine,11,2>,&method<Type::Engine,12,7>,&method<Type::Engine,13,12>,&method<Type::Engine,14,16>,&method<Type::Engine,15,1>,&method<Type::Engine,16,1>,&method<Type::Engine,17,1>,&method<Type::Engine,18,2>,&method<Type::Engine,19,2>,&method<Type::Engine,20,2>,&method<Type::Engine,21,1>,&method<Type::Engine,22,2>,&method<Type::Engine,23,2>});break;
 case Type::SoundBank: table=make_vtable({&method<Type::SoundBank,0,1>,&method<Type::SoundBank,1,1>,&method<Type::SoundBank,2,2>,&method<Type::SoundBank,3,4>,&method<Type::SoundBank,4,4>,&method<Type::SoundBank,5,2>,&method<Type::SoundBank,6,0>,&method<Type::SoundBank,7,1>});break;
 case Type::WaveBank: table=make_vtable({&method<Type::WaveBank,0,0>,&method<Type::WaveBank,1,1>,&method<Type::WaveBank,2,1>,&method<Type::WaveBank,3,2>,&method<Type::WaveBank,4,5>,&method<Type::WaveBank,5,5>,&method<Type::WaveBank,6,2>,&method<Type::WaveBank,7,1>});break;
 case Type::Cue: table=make_vtable({&method<Type::Cue,0,0>,&method<Type::Cue,1,1>,&method<Type::Cue,2,1>,&method<Type::Cue,3,0>,&method<Type::Cue,4,3>,&method<Type::Cue,5,1>,&method<Type::Cue,6,2>,&method<Type::Cue,7,2>,&method<Type::Cue,8,1>,&method<Type::Cue,9,1>,&method<Type::Cue,10,1>,&method<Type::Cue,11,4>});break;
 case Type::Effect: table=make_vtable({&method<Type::Effect,0,2>,&method<Type::Effect,1,0>,&method<Type::Effect,2,0>});break;
 case Type::Wave: table=make_vtable({&method<Type::Wave,0,0>,&method<Type::Wave,1,0>,&method<Type::Wave,2,1>,&method<Type::Wave,3,1>,&method<Type::Wave,4,1>,&method<Type::Wave,5,1>,&method<Type::Wave,6,1>,&method<Type::Wave,7,3>,&method<Type::Wave,8,1>});break;
 }
 if(table)tables.emplace(int(type),table);return table;
}
} // namespace

bool create_instance(X86*,const Args&a,uint32_t& result){
 if(!span(a[0],16))return false;
 const Guid requested=guid(a[0]);
 const bool xa=requested==cls_xa||requested==cls_xa_debug;
 const bool fact=requested==cls_fact||requested==cls_fact_debug||requested==cls_fact_audition;
 const bool reverb=requested==cls_reverb;
 if(!xa&&!fact&&!reverb)return false;
 result=POINTER;if(!span(a[4],4))return true;wr32(a[4],0);
 if(a[1]){result=NOAGG;return true;}
 if(!(a[2]&1)||!span(a[3],16)){result=INVALID;return true;}
 const Guid iid=guid(a[3]);if(iid!=unknown&&(reverb||iid!=(xa?iid_xa:iid_fact))){result=NOINTERFACE;return true;}
 // Debug/audition services need their real external protocols, not aliases.
 if(requested==cls_fact_audition||requested==cls_fact_debug||requested==cls_xa_debug){result=NOTIMPL;return true;}
 try{
  auto object=std::make_shared<Object>(xa?Type::XAudio:reverb?Type::Effect:Type::Engine);
  result=xa?FAudioCOMConstructEXT(&object->xa,7):reverb?FAudioCreateReverb(&object->effect,0):FACTCreateEngine(0,&object->fact);
  if(result)return true;
  uint32_t proxy=publish(object);
  if(!proxy){if(xa)FAudio_Release(object->xa);else if(reverb)object->effect->Release(object->effect);else FACTAudioEngine_Release(object->fact);result=NOMEMORY;return true;}
  if(xa&&diag::enabled()){
   try{
   const auto directory=vfs::data_dir()+"/audio-diagnostics";std::error_code error;
   if(vfs::writable_host_path(directory)){std::filesystem::create_directories(directory,error);
    if(!error){object->diagnostic=std::make_shared<diag::Mixer>(proxy,directory,[](const std::string& path){return vfs::writable_host_path(path);});
     FAudio_SetEngineProcedureEXT(object->xa,diagnostic_engine_output,object->diagnostic.get());rt::log("audio diagnostics enabled: private directory %s (raw float captures may be over-range; inspect levels before listening)",directory.c_str());}
   }
   }catch(const std::exception& e){FAudio_SetEngineProcedureEXT(object->xa,nullptr,nullptr);rt::log("audio diagnostics disabled: %s",e.what());object->diagnostic.reset();}
  }
  wr32(a[4],proxy);result=OK;
 }catch(const std::bad_alloc&){result=NOMEMORY;}
 return true;
}
} // namespace shim::audio
