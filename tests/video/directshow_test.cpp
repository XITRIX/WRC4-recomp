// Real ASF/WMV decoding through native graph COM into a guest-style RGB sink.
// SDL's device is replaced only by a PCM tap; the production decoder is linked.
#include "../../shims/video/directshow.h"
#include "../../shims/video/wmv_decoder.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

uint8_t* recomp_mem;
namespace {
std::mutex memory_mutex,thunk_mutex;uint32_t next_memory=0x10000,next_thunk=0xfff00000;
std::map<uint32_t,uint32_t> allocations;std::map<uint32_t,std::vector<uint32_t>> free_blocks;std::map<uint32_t,recomp_fn> thunks;
uint64_t live_bytes=0,peak_bytes=0;unsigned live_large=0,peak_large=0;
std::vector<std::thread> threads;std::atomic<uint64_t> pcm_bytes{0};
recomp_fn lookup(uint32_t a){std::lock_guard lock(thunk_mutex);return thunks.at(a);}
}
namespace rt {
recomp_fn lookup(uint32_t address){return ::lookup(address);}
uint32_t heap_alloc(uint32_t size,bool zero){std::lock_guard lock(memory_mutex);size=(size+15)&~15u;uint32_t p;if(!free_blocks[size].empty()){p=free_blocks[size].back();free_blocks[size].pop_back();}else{p=next_memory;next_memory+=size;assert(next_memory<(60u<<20));}allocations[p]=size;live_bytes+=size;peak_bytes=std::max(peak_bytes,live_bytes);if(size>1048576)peak_large=std::max(peak_large,++live_large);if(zero)std::memset(host_ptr(p),0,size);return p;}
void heap_free(uint32_t p){if(!p)return;std::lock_guard lock(memory_mutex);auto i=allocations.find(p);assert(i!=allocations.end());live_bytes-=i->second;if(i->second>1048576)--live_large;free_blocks[i->second].push_back(p);allocations.erase(i);}
uint32_t alloc_thunk(recomp_fn fn){std::lock_guard lock(thunk_mutex);uint32_t a=next_thunk;next_thunk+=16;thunks[a]=fn;return a;}
uint32_t invoke(X86*c,uint32_t fn,std::initializer_list<uint32_t> args,bool pops){const uint32_t old=c->esp;for(auto i=std::rbegin(args);i!=std::rend(args);++i)push32(c,*i);push32(c,0xdeadbeef);lookup(fn)(c);if(!pops)c->esp+=uint32_t(args.size()*4);assert(c->esp==old);return c->eax;}
uint32_t start_thread(uint32_t entry,uint32_t parameter,uint32_t,bool,std::function<void(uint32_t)> exit){threads.emplace_back([=]{X86 c{};c.esp=63u<<20;const uint32_t value=invoke(&c,entry,{parameter},true);if(exit)exit(value);});return uint32_t(threads.size());}
void log(const char* format,...){va_list ap;va_start(ap,format);std::vfprintf(stderr,format,ap);std::fputc('\n',stderr);va_end(ap);}
[[noreturn]]void fatal(const char* format,...){va_list ap;va_start(ap,format);std::vfprintf(stderr,format,ap);va_end(ap);std::abort();}
}
namespace shim {
std::string from_utf16(uint32_t p,int count){std::string s;if(!p)return s;for(int i=0;(count<0||i<count)&&rd16(p+2*i);i++)s+=char(rd16(p+2*i));return s;}
std::u16string to_utf16(const std::string&s){return std::u16string(s.begin(),s.end());}
uint32_t resolve_export(const std::string&,const char*,uint16_t){return 0;}
bool set_event(uint32_t){return true;}
}
namespace vfs {std::string host_path(const std::string&s){return s;}}
extern "C" {
bool SDL_InitSubSystem(SDL_InitFlags){return true;}
SDL_AudioStream* SDL_OpenAudioDeviceStream(SDL_AudioDeviceID,const SDL_AudioSpec*spec,SDL_AudioStreamCallback,void*){assert(spec->format==SDL_AUDIO_F32&&spec->channels==2&&spec->freq==48000);return reinterpret_cast<SDL_AudioStream*>(new int(1));}
bool SDL_ResumeAudioStreamDevice(SDL_AudioStream*){return true;}
bool SDL_PauseAudioStreamDevice(SDL_AudioStream*){return true;}
bool SDL_ClearAudioStream(SDL_AudioStream*){return true;}
bool SDL_SetAudioStreamGain(SDL_AudioStream*,float){return true;}
bool SDL_PutAudioStreamData(SDL_AudioStream*,const void*data,int bytes){assert(bytes>=0&&bytes%8==0);const float* samples=static_cast<const float*>(data);for(int i=0;i<bytes/4;i++)assert(std::isfinite(samples[i]));pcm_bytes+=bytes;return true;}
int SDL_GetAudioStreamQueued(SDL_AudioStream*){return 0;}
void SDL_DestroyAudioStream(SDL_AudioStream*s){delete reinterpret_cast<int*>(s);}
const char* SDL_GetError(){return "test audio tap";}
}
namespace {
uint32_t call(X86*c,uint32_t object,unsigned slot,std::initializer_list<uint32_t> args){const uint32_t old=c->esp;for(auto i=std::rbegin(args);i!=std::rend(args);++i)push32(c,*i);push32(c,object);push32(c,0xdeadbeef);lookup(rd32(rd32(object)+4*slot))(c);assert(c->esp==old);return c->eax;}
uint32_t wide(const std::string&s){uint32_t p=rt::heap_alloc(uint32_t(s.size()*2+2),true);for(unsigned i=0;i<s.size();i++)wr16(p+2*i,uint16_t(s[i]));return p;}
void guid(uint32_t p,uint32_t a,uint16_t b,uint16_t c,const std::array<uint8_t,8>&tail){wr32(p,a);wr16(p+4,b);wr16(p+6,c);std::memcpy(rt::host_ptr(p+8),tail.data(),8);}
uint32_t filter=0,pin=0,enumerator=0,mem_input=0,peer=0,preferred_allocator=0,inner_allocator=0,issued_sample=0,event_sink=0;
std::atomic<unsigned> allocator_buffers{0},allocator_commits{0};bool allocator_ready=false;
std::atomic<unsigned> flushed_samples{0},unexpected_samples{0};
std::atomic<bool> sink_eof{false},sink_flushing{false},segment_ready{false};
std::atomic<unsigned> flush_begins{0},flush_ends{0},segments{0},eofs{0};
std::atomic<bool> running{false};std::mutex frames_mutex;std::condition_variable frames_ready;
struct Frame {uint64_t hash;double pts;bool discontinuity;};std::vector<Frame> frames;
unsigned width=0,height=0,stride=0;std::vector<uint8_t> first_pixels,reference_pixels;unsigned cursor=0;bool top_down=false;
std::set<uint32_t> sample_buffers;uint64_t warm_live_bytes=0;
uint32_t query(X86*,const shim::Args&a){if(!a[2])return 0x80004003;wr32(a[2],mem_input);return 0;}
uint32_t ref(X86*,const shim::Args&){return 1;}
uint32_t success(X86*,const shim::Args&){return 0;}
uint32_t filter_enum(X86*,const shim::Args&a){cursor=0;wr32(a[1],enumerator);return 0;}
uint32_t next(X86*,const shim::Args&a){if(cursor++){if(a[3])wr32(a[3],0);wr32(a[2],0);return 1;}wr32(a[2],pin);if(a[3])wr32(a[3],1);return 0;}
uint32_t direction(X86*,const shim::Args&a){wr32(a[1],0);return 0;}
uint32_t accept(X86*,const shim::Args&a){uint32_t info=rd32(a[1]+68);return rd16(info+62)==32&&(!std::getenv("WRC4_VIDEO_TEST_BOTTOM_UP")||int32_t(rd32(info+56))>0)?0:1;}
uint32_t connect(X86*,const shim::Args&a){peer=a[1];uint32_t info=rd32(a[2]+68);assert(rd32(a[2]+64)==88&&rd32(info+48)==40);width=rd32(info+52);int32_t h=int32_t(rd32(info+56));top_down=h<0;height=unsigned(top_down?-h:h);stride=width*4;assert(width&&height&&rd16(info+62)==32);return 0;}
uint32_t pause_filter(X86*,const shim::Args&){running=false;return 0;}
uint32_t run_filter(X86*,const shim::Args&){running=true;return 0;}
uint32_t end_of_stream(X86*c,const shim::Args&){if(sink_flushing)return 1;sink_eof=true;++eofs;
 // A real renderer may synchronously send completion before EndOfStream
 // returns. The application then immediately starts its next playback cycle.
 assert(call(c,event_sink,3,{1,0,0})==0);
 for(unsigned i=0;i<1000&&!sink_flushing;++i)std::this_thread::sleep_for(std::chrono::milliseconds(1));
 assert(sink_flushing);return 0;}
uint32_t begin_flush(X86*,const shim::Args&){assert(!sink_flushing);sink_flushing=true;segment_ready=false;++flush_begins;return 0;}
uint32_t end_flush(X86*,const shim::Args&){assert(sink_flushing);sink_eof=false;sink_flushing=false;++flush_ends;return 0;}
uint32_t new_segment(X86*,const shim::Args&a){assert(!sink_flushing);assert((uint64_t(a[3])|(uint64_t(a[4])<<32))>(uint64_t(a[1])|(uint64_t(a[2])<<32)));segment_ready=true;++segments;return 0;}
uint32_t allocator_get(X86*,const shim::Args&a){assert(preferred_allocator);wr32(a[1],preferred_allocator);return 0;}
uint32_t allocator_requirements(X86*,const shim::Args&){return 0x80004001;}
uint32_t allocator_notify(X86*c,const shim::Args&a){assert(a[1]==preferred_allocator);uint32_t p=rt::heap_alloc(16,true);assert(call(c,a[1],4,{p})==0);assert(rd32(p+4)==stride*height&&rd32(p+8)==16);rt::heap_free(p);return 0;}
uint32_t allocator_set(X86*c,const shim::Args&a){assert(rd32(a[1])==1); // Do not impose an arbitrary three-buffer minimum.
 uint32_t copy=rt::heap_alloc(16);std::memcpy(rt::host_ptr(copy),rt::host_ptr(a[1]),16);wr32(copy,2);wr32(copy+8,16);
 uint32_t result=call(c,inner_allocator,3,{copy,a[2]});rt::heap_free(copy);return result;}
uint32_t allocator_properties(X86*c,const shim::Args&a){return call(c,inner_allocator,4,{a[1]});}
uint32_t allocator_commit(X86*c,const shim::Args&){allocator_ready=true;++allocator_commits;return call(c,inner_allocator,5,{});}
uint32_t allocator_decommit(X86*c,const shim::Args&){allocator_ready=false;return call(c,inner_allocator,6,{});}
uint32_t allocator_buffer(X86*c,const shim::Args&a){assert(allocator_ready);uint32_t hr=call(c,inner_allocator,7,{a[1],0,0,a[4]});issued_sample=rd32(a[1]);++allocator_buffers;
 // Pooled allocators need not initialize these for the producer.
 assert(call(c,issued_sample,8,{0})==0&&call(c,issued_sample,10,{1})==0&&call(c,issued_sample,12,{0})==0);return hr;}
uint32_t receive(X86*c,const shim::Args&a){if(sink_flushing){++flushed_samples;return 1;}if(sink_eof||!segment_ready){++unexpected_samples;return 0x80004005;}assert(running&&allocator_ready&&a[1]==issued_sample);uint32_t scratch=rt::heap_alloc(32,true);assert(call(c,a[1],3,{scratch})==0);uint32_t buffer=rd32(scratch);assert(call(c,a[1],11,{})==stride*height);assert(call(c,a[1],5,{scratch+8,scratch+16})==0);assert(int64_t(rd64(scratch+16))>int64_t(rd64(scratch+8)));double pts=double(int64_t(rd64(scratch+8)))/10000000.0;bool discontinuity=call(c,a[1],15,{})==0;assert(call(c,a[1],7,{})==0&&call(c,a[1],9,{})==1);uint64_t hash=1469598103934665603ull;for(unsigned i=0;i<stride*height;i++)hash=(hash^rd8(buffer+i))*1099511628211ull;
    {std::lock_guard lock(memory_mutex);if(!warm_live_bytes)warm_live_bytes=live_bytes;assert(live_bytes<=warm_live_bytes+4096);assert(live_large==1&&peak_large==1);}
    {std::lock_guard lock(frames_mutex);sample_buffers.insert(buffer);assert(sample_buffers.size()<=2);if(frames.empty()){first_pixels.assign(rt::host_ptr(buffer),rt::host_ptr(buffer)+stride*height);for(unsigned y=0;y<height;++y)assert(!std::memcmp(first_pixels.data()+size_t(top_down?y:height-1-y)*stride,reference_pixels.data()+size_t(y)*stride,stride));}frames.push_back({hash,pts,discontinuity});frames_ready.notify_all();}rt::heap_free(scratch);return 0;}
template<unsigned N,uint32_t(*F)(X86*,const shim::Args&)>void function(X86*c){const uint32_t value=F(c,shim::Args{c});c->eax=value;c->esp+=4+4*N;}
uint32_t object(unsigned slots){uint32_t o=rt::heap_alloc(4,true),table=rt::heap_alloc(slots*4,true);wr32(o,table);return o;}
void slot(uint32_t o,unsigned i,recomp_fn fn){wr32(rd32(o)+i*4,rt::alloc_thunk(fn));}
void sink(){
 filter=object(15);pin=object(18);enumerator=object(7);mem_input=object(9);
 for(uint32_t o:{filter,pin,enumerator,mem_input}){slot(o,0,function<3,query>);slot(o,1,function<1,ref>);slot(o,2,function<1,ref>);}
 slot(filter,4,function<1,pause_filter>);slot(filter,5,function<1,pause_filter>);slot(filter,6,function<3,run_filter>);slot(filter,8,function<2,success>);slot(filter,10,function<2,filter_enum>);slot(filter,13,function<3,success>);
 slot(enumerator,3,function<4,next>);slot(pin,4,function<3,connect>);slot(pin,5,function<1,success>);slot(pin,9,function<2,direction>);slot(pin,11,function<2,accept>);slot(pin,14,function<1,end_of_stream>);slot(pin,15,function<1,begin_flush>);slot(pin,16,function<1,end_flush>);slot(pin,17,function<7,new_segment>);
 slot(mem_input,3,function<2,allocator_get>);slot(mem_input,4,function<3,allocator_notify>);slot(mem_input,5,function<2,allocator_requirements>);slot(mem_input,6,function<2,receive>);
 preferred_allocator=object(9);slot(preferred_allocator,0,function<3,query>);slot(preferred_allocator,1,function<1,ref>);slot(preferred_allocator,2,function<1,ref>);
 slot(preferred_allocator,3,function<3,allocator_set>);slot(preferred_allocator,4,function<2,allocator_properties>);slot(preferred_allocator,5,function<1,allocator_commit>);slot(preferred_allocator,6,function<1,allocator_decommit>);slot(preferred_allocator,7,function<5,allocator_buffer>);
}
void write_bitmap(const std::string&path){std::vector<uint8_t> header(54);header[0]='B';header[1]='M';auto u32=[&](unsigned p,uint32_t v){std::memcpy(header.data()+p,&v,4);};auto u16=[&](unsigned p,uint16_t v){std::memcpy(header.data()+p,&v,2);};u32(2,uint32_t(54+first_pixels.size()));u32(10,54);u32(14,40);u32(18,width);u32(22,top_down?uint32_t(-int32_t(height)):height);u16(26,1);u16(28,32);u32(34,uint32_t(first_pixels.size()));std::ofstream out(path,std::ios::binary);out.write(reinterpret_cast<char*>(header.data()),header.size());out.write(reinterpret_cast<char*>(first_pixels.data()),first_pixels.size());assert(out);}
}
int main(int argc,char**argv){assert(argc==3);std::vector<uint8_t> memory(64u<<20);recomp_mem=memory.data();sink();X86 c{};c.esp=0xf000;
 {wrc4::media::Decoder decoder;wrc4::media::Frame f;std::string error;assert(decoder.open(argv[1],error));while(decoder.next(f,error))if(f.kind==wrc4::media::Frame::Video){reference_pixels=std::move(f.pixels);break;}assert(!reference_pixels.empty());}
 uint32_t clsid=rt::heap_alloc(16,true),iid=rt::heap_alloc(16,true),out=rt::heap_alloc(32,true),scratch=rt::heap_alloc(32,true);
 constexpr std::array<uint8_t,8>tail{0xb0,0x3a,0,0x20,0xaf,0x0b,0xa7,0x70};guid(clsid,0xe436ebb3,0x524f,0x11ce,{0x9f,0x53,0,0x20,0xaf,0x0b,0xa7,0x70});guid(iid,0x56a868a9,0x0ad4,0x11ce,tail);
 wr32(c.esp+4,clsid);wr32(c.esp+8,0);wr32(c.esp+12,1);wr32(c.esp+16,iid);wr32(c.esp+20,out);uint32_t hr=0;assert(shim::directshow::create_instance(&c,shim::Args{&c},hr)&&hr==0);uint32_t graph=rd32(out);
 guid(clsid,0x1e651cc0,0xb199,0x11d0,{0x82,0x12,0,0xc0,0x4f,0xc3,0x2c,0x45});guid(iid,0x56a8689c,0x0ad4,0x11ce,tail);assert(shim::directshow::create_instance(&c,shim::Args{&c},hr)&&hr==0);inner_allocator=rd32(out);
 assert(call(&c,graph,3,{filter,wide("TextureRenderer")})==0);assert(call(&c,graph,13,{wide(argv[1]),0})==0);assert(width==1280&&height==720&&peer);
 guid(iid,0x56a868b1,0x0ad4,0x11ce,tail);assert(call(&c,graph,0,{iid,out})==0);uint32_t control=rd32(out);
 guid(iid,0x36b73880,0xc2c8,0x11cf,{0x8b,0x46,0,0x80,0x5f,0x6c,0xef,0x60});assert(call(&c,graph,0,{iid,out})==0);uint32_t seeking=rd32(out);
 guid(iid,0x56a868b6,0x0ad4,0x11ce,tail);assert(call(&c,graph,0,{iid,out})==0);uint32_t events=rd32(out);
 guid(iid,0x56a868a2,0x0ad4,0x11ce,tail);assert(call(&c,graph,0,{iid,out})==0);event_sink=rd32(out);
 assert(call(&c,seeking,10,{scratch})==0);int64_t duration=int64_t(rd64(scratch));assert(duration>10000000);
 const char* stress_env=std::getenv("WRC4_VIDEO_STRESS_FRAMES");const unsigned stress=stress_env?unsigned(std::strtoul(stress_env,nullptr,10)):0;
 const unsigned target=stress?std::min(stress,std::max(12u,unsigned(double(duration)/10000000.0*25))):12;
 assert(call(&c,control,7,{})==0);{std::unique_lock lock(frames_mutex);assert(frames_ready.wait_for(lock,std::chrono::seconds(10+target/20),[&]{return frames.size()>=target;}));}assert(pcm_bytes>0);
 // Run is idempotent while running: resetting its epoch without advancing the
 // anchor would move the clock backwards and stall subsequent delivery.
 assert(call(&c,seeking,12,{scratch})==0);int64_t position_before=int64_t(rd64(scratch));assert(position_before>1000000);
 assert(call(&c,control,7,{})==0);assert(call(&c,seeking,12,{scratch})==0);assert(int64_t(rd64(scratch))>=position_before);
 size_t before;uint64_t first;{std::lock_guard lock(frames_mutex);before=frames.size();first=frames[0].hash;}
 wr64(scratch,0);assert(call(&c,seeking,14,{scratch,1,0,0})==0);
 {std::unique_lock lock(frames_mutex);assert(frames_ready.wait_for(lock,std::chrono::seconds(4),[&]{return std::any_of(frames.begin()+before,frames.end(),[&](const Frame&f){return f.discontinuity&&f.pts<.05&&f.hash==first;});}));}
 assert(call(&c,control,8,{})==0);assert(call(&c,control,10,{0,scratch})==0&&rd32(scratch)==1);assert(call(&c,control,7,{})==0);
 if(stress)for(unsigned cycle=0;cycle<3;++cycle){size_t base;{std::lock_guard lock(frames_mutex);base=frames.size();}
  assert(call(&c,control,9,{})==0);wr64(scratch,0);assert(call(&c,seeking,14,{scratch,1,0,0})==0);assert(call(&c,control,7,{})==0);
  std::unique_lock lock(frames_mutex);assert(frames_ready.wait_for(lock,std::chrono::seconds(10),[&]{return frames.size()>=base+120;}));}
 wr64(scratch,uint64_t(duration-400000));assert(call(&c,seeking,14,{scratch,1,0,0})==0);
 bool complete=false;for(unsigned i=0;i<400&&!complete;i++){uint32_t result=call(&c,events,8,{scratch,scratch+4,scratch+8,0});if(result==0&&rd32(scratch)==1)complete=true;else std::this_thread::sleep_for(std::chrono::milliseconds(10));}assert(complete);
 {size_t base;{std::lock_guard lock(frames_mutex);base=frames.size();}assert(sink_eof&&eofs>=1);assert(call(&c,control,7,{})==0);
  std::unique_lock lock(frames_mutex);assert(frames_ready.wait_for(lock,std::chrono::seconds(5),[&]{return frames.size()>=base+12;}));assert(!sink_eof&&frames[base].discontinuity&&frames[base].pts<.05);}
 call(&c,event_sink,2,{});call(&c,events,2,{});call(&c,seeking,2,{});call(&c,control,2,{});assert(call(&c,graph,2,{})==0);for(auto&t:threads)t.join();assert(flush_begins==flush_ends&&flush_ends>=3&&segments==flush_ends+1);
 // BeginFlush intentionally precedes waiting for an in-flight delivery. Its
 // final sample may receive S_FALSE; it still must be released, not leaked.
 assert(allocator_commits==flush_ends+1&&allocator_buffers==frames.size()+flushed_samples&&!unexpected_samples&&!allocator_ready);call(&c,inner_allocator,2,{});write_bitmap(argv[2]);
 std::printf("DirectShow real-media bridge passed: %zu renderer-allocated RGB samples, %llu decoded PCM bytes, explicit timestamps/flags, seek/rewind/discontinuity, pause/resume, EOS and teardown; frame %s\n",frames.size(),static_cast<unsigned long long>(pcm_bytes.load()),argv[2]);
 {std::lock_guard lock(memory_mutex);assert(live_large==0);std::printf("Guest allocation bounds: %zu distinct frame buffers, peak large buffers %u, peak bytes %llu, final bytes %llu\n",sample_buffers.size(),peak_large,static_cast<unsigned long long>(peak_bytes),static_cast<unsigned long long>(live_bytes));}
}
