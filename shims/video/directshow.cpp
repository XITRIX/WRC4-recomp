// Native DirectShow graph for decoded file playback. The guest's own renderer
// remains the sink: its public IBaseFilter/IPin/IMemInputPin methods negotiate
// RGB media and receive real decoded IMediaSample frames. No game addresses or
// renderer-specific layouts are used here.
#include "directshow.h"
#include "wmv_decoder.h"
#include "../vfs.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cctype>
#include <cstring>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace shim::directshow {
namespace {
using Clock=std::chrono::steady_clock;
using Guid=std::array<uint8_t,16>;
constexpr uint32_t OK=0,FALSE_RESULT=1,NO_INTERFACE=0x80004002,POINTER=0x80004003,FAIL=0x80004005,NOT_IMPL=0x80004001,INVALID=0x80070057,ABORT=0x80004004;
constexpr int64_t TICKS=10000000;
constexpr Guid guid(uint32_t a,uint16_t b,uint16_t c,std::array<uint8_t,8>d){return {uint8_t(a),uint8_t(a>>8),uint8_t(a>>16),uint8_t(a>>24),uint8_t(b),uint8_t(b>>8),uint8_t(c),uint8_t(c>>8),d[0],d[1],d[2],d[3],d[4],d[5],d[6],d[7]};}
constexpr auto DS_TAIL=std::array<uint8_t,8>{0xb0,0x3a,0x00,0x20,0xaf,0x0b,0xa7,0x70};
constexpr auto CLASS_TAIL=std::array<uint8_t,8>{0x9f,0x53,0x00,0x20,0xaf,0x0b,0xa7,0x70};
constexpr Guid UNKNOWN=guid(0,0,0,{0xc0,0,0,0,0,0,0,0x46});
constexpr Guid FILTER_GRAPH=guid(0xe436ebb3,0x524f,0x11ce,CLASS_TAIL);
constexpr Guid MEMORY_ALLOCATOR=guid(0x1e651cc0,0xb199,0x11d0,{0x82,0x12,0,0xc0,0x4f,0xc3,0x2c,0x45});
constexpr Guid GRAPH_BUILDER=guid(0x56a868a9,0x0ad4,0x11ce,DS_TAIL),FILTER_GRAPH_IID=guid(0x56a8689f,0x0ad4,0x11ce,DS_TAIL);
constexpr Guid MEDIA_CONTROL=guid(0x56a868b1,0x0ad4,0x11ce,DS_TAIL),MEDIA_EVENT=guid(0x56a868b6,0x0ad4,0x11ce,DS_TAIL),MEDIA_EVENT_EX=guid(0x56a868c0,0x0ad4,0x11ce,DS_TAIL);
constexpr Guid MEDIA_SEEKING=guid(0x36b73880,0xc2c8,0x11cf,{0x8b,0x46,0,0x80,0x5f,0x6c,0xef,0x60}),BASIC_AUDIO=guid(0x56a868b3,0x0ad4,0x11ce,DS_TAIL);
constexpr Guid BASE_FILTER=guid(0x56a86895,0x0ad4,0x11ce,DS_TAIL),PIN=guid(0x56a86891,0x0ad4,0x11ce,DS_TAIL),MEM_INPUT=guid(0x56a8689d,0x0ad4,0x11ce,DS_TAIL),MEM_ALLOCATOR=guid(0x56a8689c,0x0ad4,0x11ce,DS_TAIL),MEDIA_SAMPLE=guid(0x56a8689a,0x0ad4,0x11ce,DS_TAIL);
constexpr Guid VIDEO=guid(0x73646976,0,0x0010,{0x80,0,0,0xaa,0,0x38,0x9b,0x71});
constexpr Guid RGB32=guid(0xe436eb7e,0x524f,0x11ce,CLASS_TAIL),RGB24=guid(0xe436eb7d,0x524f,0x11ce,CLASS_TAIL),VIDEO_INFO=guid(0x05589f80,0xc356,0x11ce,{0xbf,0x01,0,0xaa,0,0x55,0x59,0x5a});
constexpr Guid TIME_MEDIA=guid(0x7b785574,0x8c82,0x11cf,{0xbc,0x0c,0,0xaa,0,0xac,0x74,0xf6});
Guid read_guid(uint32_t p){Guid v{};if(p)std::memcpy(v.data(),rt::host_ptr(p),16);return v;}
void write_guid(uint32_t p,const Guid&v){std::memcpy(rt::host_ptr(p),v.data(),16);}
uint32_t guest_guid(const Guid&v){uint32_t p=rt::heap_alloc(16);write_guid(p,v);return p;}
uint32_t wide(const std::string& value){const auto v=to_utf16(value);uint32_t p=rt::heap_alloc(uint32_t((v.size()+1)*2),true);std::memcpy(rt::host_ptr(p),v.data(),v.size()*2);return p;}
uint32_t guest_call(X86*c,uint32_t object,unsigned slot,std::initializer_list<uint32_t> args){if(!object)return POINTER;return rt::invoke(c,rd32(rd32(object)+slot*4),args,true);}

enum class Kind {Graph,Control,Event,Seeking,Audio,EventSink,SourceFilter,SourcePin,Allocator,Sample,EnumPins,EnumFilters,EnumMedia,AudioFilter};
struct Graph;
struct Object {
    Kind kind;uint32_t address=0;std::atomic<uint32_t> refs{1};std::shared_ptr<Graph> graph;
    uint32_t buffer=0,capacity=0,length=0;int64_t start=0,end=0;bool discontinuity=false,preroll=false,sync=true;
    unsigned cursor=0;bool diagnostic=false;std::atomic<uint32_t> pointer_queries{0},length_queries{0},time_queries{0};
    std::array<uint32_t,4> properties{3,4096,1,0};
};
struct Graph {
    std::mutex mutex,seek_mutex,delivery_mutex;std::condition_variable wake;std::atomic<uint32_t> refs{1};bool disposing=false,resources_disposed=false,playing=false,stop_worker=false,worker_active=false,eof=false,audio_enabled=true,flushing=false;
    uint32_t token=0,input_filter=0,input_pin=0,mem_input=0,delivery_allocator=0,event_handle=0,notify_flags=0;
    uint32_t graph=0,control=0,event=0,seeking=0,audio=0,event_sink=0,source_filter=0,source_pin=0,allocator=0,audio_filter=0;
    uint32_t media_type=0,format=0,stride=0,pixel_bytes=4,sample_size=0;int width=0,height=0;bool top_down=true;
    int32_t volume=0,balance=0,state=0;double duration=0,anchor=0,rate=1,seek_target=0,segment_start=0;uint64_t seek_generation=0;
    Clock::time_point clock=Clock::now();SDL_AudioStream* stream=nullptr;std::unique_ptr<wrc4::media::Decoder> decoder;
    std::string filename;uint64_t video_frames=0;bool nonblack_reported=false;
    const bool profile=std::getenv("WRC4_VIDEO_PROFILE")!=nullptr;
    uint32_t perf_frames=0,perf_late=0,perf_bursts=0;double perf_decode=0,perf_setup=0,perf_getbuffer=0,perf_copy=0,perf_receive=0,perf_receive_max=0,perf_late_max=0,perf_audio_queue_max=0;
    Clock::time_point perf_last_delivery{};
    std::vector<uint32_t> addresses;std::vector<std::array<int32_t,3>> events;
    double position()const {return std::clamp(anchor+(playing?std::chrono::duration<double>(Clock::now()-clock).count()*rate:0.0),0.0,duration>0?duration:1e30);}
};
std::mutex g_mutex;std::map<uint32_t,std::shared_ptr<Object>> g_objects;
std::shared_ptr<Object> object(uint32_t address){std::lock_guard lock(g_mutex);auto i=g_objects.find(address);return i==g_objects.end()?nullptr:i->second;}
uint32_t dispatch(Kind kind,unsigned slot,X86*c,const Args&a);
unsigned argc(Kind kind,unsigned slot){
    if(slot==0)return 3;if(slot<3)return 1;
    static constexpr unsigned graph[]={3,2,2,3,4,2,2,1,3,2,3,4,2,1,1};
    static constexpr unsigned control[]={2,4,6,9,1,1,1,3,2,3,2,2,1};
    static constexpr unsigned events[]={2,4,6,9,2,5,3,2,2,4,4,2,2};
    static constexpr unsigned seeking[]={2,2,2,2,2,2,2,2,2,2,6,5,3,3,3,2,2};
    static constexpr unsigned audio[]={2,4,6,9,2,2,2,2};
    static constexpr unsigned filter[]={2,1,1,3,3,2,2,2,3,2,3,2};
    static constexpr unsigned pin[]={3,3,1,2,2,2,2,2,2,2,3,1,1,1,7};
    static constexpr unsigned allocator[]={3,2,1,1,5,2};
    static constexpr unsigned sample[]={2,1,3,3,1,2,1,2,1,2,2,2,1,2,3,3};
    const unsigned index=slot-3;
#define COUNT(table) if(index<std::size(table))return table[index];break
    switch(kind){case Kind::EventSink:if(slot==3)return 4;break;case Kind::Graph:COUNT(graph);case Kind::Control:COUNT(control);case Kind::Event:COUNT(events);case Kind::Seeking:COUNT(seeking);case Kind::Audio:COUNT(audio);case Kind::SourceFilter:case Kind::AudioFilter:COUNT(filter);case Kind::SourcePin:COUNT(pin);case Kind::Allocator:COUNT(allocator);case Kind::Sample:COUNT(sample);case Kind::EnumPins:case Kind::EnumFilters:case Kind::EnumMedia:if(slot==3)return 4;if(slot==4||slot==6)return 2;if(slot==5)return 1;break;}
#undef COUNT
    return 0;
}
template<Kind K,unsigned Slot>void entry(X86*c){const Args a{c};const unsigned n=argc(K,Slot);if(!n)rt::fatal("DirectShow unsupported method %u/%u",unsigned(K),Slot);const uint32_t result=dispatch(K,Slot,c,a);c->eax=result;c->esp+=4+4*n;}
template<Kind K,size_t...I>auto methods(std::index_sequence<I...>){return std::array<recomp_fn,sizeof...(I)>{&entry<K,I>...};}
template<Kind K>uint32_t table(){static uint32_t p=[](){auto f=methods<K>(std::make_index_sequence<24>{});uint32_t v=rt::heap_alloc(uint32_t(f.size()*4));for(unsigned i=0;i<f.size();i++)wr32(v+4*i,rt::alloc_thunk(f[i]));return v;}();return p;}
uint32_t table_for(Kind k){switch(k){
#define T(K) case Kind::K:return table<Kind::K>()
T(Graph);T(Control);T(Event);T(Seeking);T(Audio);T(EventSink);T(SourceFilter);T(SourcePin);T(Allocator);T(Sample);T(EnumPins);T(EnumFilters);T(EnumMedia);T(AudioFilter);
#undef T
}return 0;}
uint32_t create_object(Kind kind,const std::shared_ptr<Graph>& graph){auto o=std::make_shared<Object>();o->kind=kind;o->graph=graph;o->address=rt::heap_alloc(4,true);wr32(o->address,table_for(kind));{std::lock_guard lock(g_mutex);g_objects[o->address]=o;}if(kind<=Kind::EventSink||kind==Kind::SourceFilter||kind==Kind::SourcePin||kind==Kind::Allocator||kind==Kind::AudioFilter)graph->addresses.push_back(o->address);return o->address;}
bool graph_interface(Kind k){return k<=Kind::EventSink;}
uint32_t addref(const std::shared_ptr<Object>&o){return graph_interface(o->kind)?++o->graph->refs:++o->refs;}
void erase_object(uint32_t address){std::shared_ptr<Object> o;{std::lock_guard lock(g_mutex);auto it=g_objects.find(address);if(it==g_objects.end())return;o=it->second;g_objects.erase(it);}if(o->buffer)rt::heap_free(o->buffer);rt::heap_free(address);}
bool stop_graph(X86*c,const std::shared_ptr<Graph>&g,bool terminate){
    {std::lock_guard lock(g->mutex);g->anchor=g->position();g->clock=Clock::now();g->playing=false;g->state=0;if(terminate)g->stop_worker=true;g->wake.notify_all();if(g->stream)SDL_PauseAudioStreamDevice(g->stream);}
    if(g->input_filter)guest_call(c,g->input_filter,4,{g->input_filter});
    if(terminate){std::unique_lock lock(g->mutex);return g->wake.wait_for(lock,std::chrono::seconds(3),[&]{return !g->worker_active;});}return true;
}
void dispose_resources(X86*c,const std::shared_ptr<Graph>&g){
    {std::lock_guard lock(g->mutex);if(g->resources_disposed)return;g->resources_disposed=true;}
    if(g->input_pin){guest_call(c,g->input_pin,5,{g->input_pin});guest_call(c,g->input_pin,2,{g->input_pin});g->input_pin=0;}
    if(g->mem_input){guest_call(c,g->mem_input,2,{g->mem_input});g->mem_input=0;}
    if(g->delivery_allocator){guest_call(c,g->delivery_allocator,6,{g->delivery_allocator});guest_call(c,g->delivery_allocator,2,{g->delivery_allocator});g->delivery_allocator=0;}
    if(g->input_filter){guest_call(c,g->input_filter,13,{g->input_filter,0,0});guest_call(c,g->input_filter,2,{g->input_filter});g->input_filter=0;}
    if(g->stream){SDL_DestroyAudioStream(g->stream);g->stream=nullptr;}
    if(g->event_handle){uint32_t close=resolve_export("kernel32.dll","CloseHandle",0);if(close)rt::invoke(c,close,{g->event_handle},true);}
    for(auto address:g->addresses)erase_object(address);
    if(g->format)rt::heap_free(g->format);if(g->media_type)rt::heap_free(g->media_type);
}
void dispose(X86*c,const std::shared_ptr<Graph>&g){
    {std::lock_guard lock(g->mutex);if(g->disposing)return;g->disposing=true;}
    if(stop_graph(c,g,true))dispose_resources(c,g);else rt::log("DirectShow: deferring graph teardown until decoder worker returns");
}
uint32_t release(X86*c,const std::shared_ptr<Object>&o){if(graph_interface(o->kind)){uint32_t current=o->graph->refs.load();while(current&& !o->graph->refs.compare_exchange_weak(current,current-1)){}if(current==1)dispose(c,o->graph);return current?current-1:0;}const uint32_t n=--o->refs;if(!n)erase_object(o->address);return n;}
uint32_t query_interface(const std::shared_ptr<Object>&o,const Args&a){if(!a[2])return POINTER;wr32(a[2],0);const Guid iid=read_guid(a[1]);uint32_t result=0;const auto&g=o->graph;
    if(graph_interface(o->kind)){if(iid==UNKNOWN||iid==GRAPH_BUILDER||iid==FILTER_GRAPH_IID)result=g->graph;else if(iid==MEDIA_CONTROL)result=g->control;else if(iid==MEDIA_EVENT||iid==MEDIA_EVENT_EX)result=g->event;else if(iid==MEDIA_SEEKING)result=g->seeking;else if(iid==BASIC_AUDIO)result=g->audio;else if(iid==guid(0x56a868a2,0x0ad4,0x11ce,DS_TAIL))result=g->event_sink;}
    else if(iid==UNKNOWN)result=o->address;
    else if((o->kind==Kind::SourceFilter||o->kind==Kind::AudioFilter)&&iid==BASE_FILTER)result=o->address;
    else if(o->kind==Kind::SourcePin&&iid==PIN)result=o->address;
    else if(o->kind==Kind::Allocator&&iid==MEM_ALLOCATOR)result=o->address;
    else if(o->kind==Kind::Sample&&iid==MEDIA_SAMPLE)result=o->address;
    if(!result)return NO_INTERFACE;addref(object(result));wr32(a[2],result);return OK;
}
uint32_t new_graph(){auto g=std::make_shared<Graph>();g->graph=create_object(Kind::Graph,g);g->token=g->graph;g->control=create_object(Kind::Control,g);g->event=create_object(Kind::Event,g);g->seeking=create_object(Kind::Seeking,g);g->audio=create_object(Kind::Audio,g);g->event_sink=create_object(Kind::EventSink,g);g->source_filter=create_object(Kind::SourceFilter,g);g->source_pin=create_object(Kind::SourcePin,g);g->allocator=create_object(Kind::Allocator,g);g->audio_filter=create_object(Kind::AudioFilter,g);return g->graph;}
uint32_t copy_media_type(const std::shared_ptr<Graph>&g,uint32_t destination){if(!destination||!g->media_type)return POINTER;std::memcpy(rt::host_ptr(destination),rt::host_ptr(g->media_type),72);const uint32_t size=rd32(g->media_type+64),format=rt::heap_alloc(size);std::memcpy(rt::host_ptr(format),rt::host_ptr(g->format),size);wr32(destination+68,format);wr32(destination+60,0);return OK;}
void make_media_type(const std::shared_ptr<Graph>&g,unsigned bytes,bool top_down){
    g->pixel_bytes=bytes;g->top_down=top_down;g->stride=(uint32_t(g->width)*bytes+3)&~3u;g->sample_size=g->stride*uint32_t(g->height);
    if(!g->format)g->format=rt::heap_alloc(88,true);if(!g->media_type)g->media_type=rt::heap_alloc(72,true);
    std::memset(rt::host_ptr(g->format),0,88);std::memset(rt::host_ptr(g->media_type),0,72);
    write_guid(g->media_type,VIDEO);write_guid(g->media_type+16,bytes==4?RGB32:RGB24);wr32(g->media_type+32,1);wr32(g->media_type+40,g->sample_size);write_guid(g->media_type+44,VIDEO_INFO);wr32(g->media_type+64,88);wr32(g->media_type+68,g->format);
    wr64(g->format+40,TICKS/30);wr32(g->format+48,40);wr32(g->format+52,uint32_t(g->width));wr32(g->format+56,uint32_t(top_down?-g->height:g->height));wr16(g->format+60,1);wr16(g->format+62,uint16_t(bytes*8));wr32(g->format+68,g->sample_size);
    auto allocator=object(g->allocator);allocator->properties={3,g->sample_size,1,0};
}
uint32_t connect_renderer(X86*c,const std::shared_ptr<Graph>&g){
    if(!g->input_filter)return OK;
    const uint32_t scratch=rt::heap_alloc(32,true);uint32_t result=guest_call(c,g->input_filter,10,{g->input_filter,scratch});
    if(int32_t(result)<0||!rd32(scratch)){rt::heap_free(scratch);return FAIL;}
    const uint32_t enumeration=rd32(scratch);uint32_t pin=0;
    for(unsigned i=0;i<16;i++){
        wr32(scratch+4,0);wr32(scratch+8,0);const uint32_t hr=guest_call(c,enumeration,3,{enumeration,1,scratch+4,scratch+8});
        const uint32_t candidate=rd32(scratch+4);if(!candidate)break;
        wr32(scratch+12,0xffffffffu);const uint32_t direction=guest_call(c,candidate,9,{candidate,scratch+12});
        if(int32_t(direction)>=0&&rd32(scratch+12)==0){pin=candidate;break;}
        guest_call(c,candidate,2,{candidate});if(hr!=OK)break;
    }
    guest_call(c,enumeration,2,{enumeration});if(!pin){rt::heap_free(scratch);return FAIL;}
    bool connected=false;
    for(unsigned bytes:{4u,3u}){
        // RGB DIBs permit negative biHeight. Prefer top-down so BGRA output can
        // be copied contiguously and the original renderer uses positive pitch.
        // Retain bottom-up negotiation for sinks that do not accept it.
        for(bool top_down:{true,false}){
            make_media_type(g,bytes,top_down);
            const uint32_t accept=guest_call(c,pin,11,{pin,g->media_type});if(accept!=OK)continue;
            result=guest_call(c,pin,4,{pin,g->source_pin,g->media_type});if(int32_t(result)>=0){connected=true;break;}
        }if(connected)break;
    }
    if(!connected){guest_call(c,pin,2,{pin});rt::heap_free(scratch);rt::log("DirectShow renderer rejected decoded RGB32/RGB24 media");return FAIL;}
    g->input_pin=pin;const uint32_t iid=guest_guid(MEM_INPUT);wr32(scratch,0);
    result=guest_call(c,pin,0,{pin,iid,scratch});rt::heap_free(iid);
    if(int32_t(result)<0||!rd32(scratch)){rt::heap_free(scratch);return NO_INTERFACE;}
    g->mem_input=rd32(scratch);rt::heap_free(scratch);
    // A renderer may supply an allocator with custom sample/texture lifetime
    // semantics. Negotiate it through the public interfaces instead of replacing
    // it with independent native samples merely because Receive accepts them.
    const uint32_t properties=rt::heap_alloc(52,true);wr32(properties,1);wr32(properties+4,g->sample_size);wr32(properties+8,1);
    uint32_t requirements=guest_call(c,g->mem_input,5,{g->mem_input,properties+16});
    if(int32_t(requirements)>=0){
        for(unsigned i=0;i<4;++i)wr32(properties+i*4,std::max(rd32(properties+i*4),rd32(properties+16+i*4)));
    }
    result=guest_call(c,g->mem_input,3,{g->mem_input,properties+48});
    if(int32_t(result)>=0&&rd32(properties+48))g->delivery_allocator=rd32(properties+48);
    else {g->delivery_allocator=g->allocator;guest_call(c,g->delivery_allocator,1,{g->delivery_allocator});}
    result=guest_call(c,g->delivery_allocator,3,{g->delivery_allocator,properties,properties+32});
    if(int32_t(result)>=0&&(int32_t(rd32(properties+36))<int32_t(g->sample_size)||!rd32(properties+32)))result=FAIL;
    rt::heap_free(properties);if(int32_t(result)<0)return result;
    result=guest_call(c,g->mem_input,4,{g->mem_input,g->delivery_allocator,0});if(int32_t(result)<0)return result;
    result=guest_call(c,g->delivery_allocator,5,{g->delivery_allocator});if(int32_t(result)<0)return result;
    rt::log("DirectShow connected graph=%08X filter=%08X pin=%08X meminput=%08X Receive=%08X RGB%u %dx%d %s stride=%u allocator=%08X guestAllocator=%u Commit=%08X",g->graph,g->input_filter,g->input_pin,g->mem_input,rd32(rd32(g->mem_input)+24),g->pixel_bytes*8,g->width,g->height,g->top_down?"top-down":"bottom-up",g->stride,g->delivery_allocator,g->delivery_allocator!=g->allocator,result);
    guest_call(c,g->input_filter,8,{g->input_filter,0}); // Native worker owns pacing; no Windows reference-clock thread.
    guest_call(c,g->input_filter,5,{g->input_filter});
    const int64_t stop=int64_t(g->duration*TICKS);const double rate=1;uint64_t rate_bits;std::memcpy(&rate_bits,&rate,8);
    guest_call(c,pin,17,{pin,0,0,uint32_t(stop),uint32_t(uint64_t(stop)>>32),uint32_t(rate_bits),uint32_t(rate_bits>>32)});
    return OK;
}
uint32_t new_sample(const std::shared_ptr<Graph>&g,uint32_t size){uint32_t address=create_object(Kind::Sample,g);auto sample=object(address);sample->capacity=size;sample->length=size;sample->buffer=rt::heap_alloc(size,true);return address;}
void event(const std::shared_ptr<Graph>&g,int32_t code,int32_t p1=0,int32_t p2=0){std::lock_guard lock(g->mutex);if(code==1&&std::any_of(g->events.begin(),g->events.end(),[](auto e){return e[0]==1;}))return;g->events.push_back({code,p1,p2});if(g->event_handle)set_event(g->event_handle);g->wake.notify_all();}
double elapsed_ms(Clock::time_point start){return std::chrono::duration<double,std::milli>(Clock::now()-start).count();}
void report_video_profile(const std::shared_ptr<Graph>&g){
    if(!g->profile||!g->perf_frames)return;double n=g->perf_frames;
    rt::log("DirectShow perf graph=%08X frames=%u decode=%.3fms setup=%.3fms GetBuffer=%.3fms copy=%.3fms Receive=%.3fms ReceiveMax=%.3fms late=%u lateMax=%.3fms burstGaps=%u audioQueueMax=%.3fms",g->graph,g->perf_frames,g->perf_decode/n,g->perf_setup/n,g->perf_getbuffer/n,g->perf_copy/n,g->perf_receive/n,g->perf_receive_max,g->perf_late,g->perf_late_max,g->perf_bursts,g->perf_audio_queue_max);
    g->perf_frames=g->perf_late=g->perf_bursts=0;g->perf_decode=g->perf_setup=g->perf_getbuffer=g->perf_copy=g->perf_receive=g->perf_receive_max=g->perf_late_max=g->perf_audio_queue_max=0;
}
void video_frame(X86*c,const std::shared_ptr<Graph>&g,const wrc4::media::Frame&frame,bool discontinuity){
    if(!g->mem_input)return;
    if(frame.width!=g->width||frame.height!=g->height||frame.pixels.size()<size_t(g->width)*g->height*4){rt::log("DirectShow decoder changed frame dimensions unexpectedly");return;}
    const int64_t start=int64_t((frame.pts-g->segment_start)*TICKS),end=start+int64_t(std::max(frame.duration,1.0/120)*TICKS);
    const auto setup_started=g->profile?Clock::now():Clock::time_point{};
    const uint32_t scratch=rt::heap_alloc(24,true);wr64(scratch+8,uint64_t(start));wr64(scratch+16,uint64_t(end));
    const auto getbuffer_started=g->profile?Clock::now():Clock::time_point{};
    uint32_t hr=guest_call(c,g->delivery_allocator,7,{g->delivery_allocator,scratch,scratch+8,scratch+16,0});
    if(g->profile)g->perf_getbuffer+=elapsed_ms(getbuffer_started);
    const uint32_t address=rd32(scratch);uint32_t buffer=0;
    if(int32_t(hr)>=0&&address){hr=guest_call(c,address,3,{address,scratch+4});buffer=rd32(scratch+4);
        if(int32_t(hr)>=0&&(!buffer||int32_t(guest_call(c,address,4,{address}))<int32_t(g->sample_size)))hr=FAIL;
        if(int32_t(hr)>=0)hr=guest_call(c,address,12,{address,g->sample_size});
        if(int32_t(hr)>=0)hr=guest_call(c,address,6,{address,scratch+8,scratch+16});
        if(int32_t(hr)>=0)hr=guest_call(c,address,8,{address,1});
        if(int32_t(hr)>=0)hr=guest_call(c,address,10,{address,0});
        if(int32_t(hr)>=0)hr=guest_call(c,address,16,{address,uint32_t(discontinuity)});
    }else if(int32_t(hr)>=0)hr=FAIL;
    rt::heap_free(scratch);
    if(int32_t(hr)<0){rt::log("DirectShow sample allocation/setup failed graph=%08X allocator=%08X hr=%08X",g->graph,g->delivery_allocator,hr);if(address)guest_call(c,address,2,{address});event(g,3,int32_t(hr));return;}
    auto sample=object(address);
    if(g->profile)g->perf_setup+=elapsed_ms(setup_started);
    const auto copy_started=g->profile?Clock::now():Clock::time_point{};
    if(g->top_down&&g->pixel_bytes==4&&g->stride==uint32_t(g->width)*4)std::memcpy(rt::host_ptr(buffer),frame.pixels.data(),g->sample_size);
    else for(int y=0;y<g->height;y++){
        const uint8_t* source=frame.pixels.data()+size_t(y)*g->width*4;uint8_t* destination=rt::host_ptr(buffer)+size_t(g->top_down?y:g->height-1-y)*g->stride;
        if(g->pixel_bytes==4)std::memcpy(destination,source,size_t(g->width)*4);
        else for(int x=0;x<g->width;x++)std::memcpy(destination+x*3,source+x*4,3);
    }
    if(g->profile)g->perf_copy+=elapsed_ms(copy_started);
    const uint64_t index=++g->video_frames;uint64_t nonzero=0;uint8_t maximum=0;
    if(index==1||index%120==0||!g->nonblack_reported){for(size_t i=0;i<frame.pixels.size();i+=4)for(unsigned ch=0;ch<3;++ch){nonzero+=frame.pixels[i+ch]!=0;maximum=std::max(maximum,frame.pixels[i+ch]);}}
    const bool diagnostic=index==1||index%120==0||(!g->nonblack_reported&&nonzero);if(nonzero)g->nonblack_reported=true;if(sample)sample->diagnostic=diagnostic;
    const auto receive_started=g->profile?Clock::now():Clock::time_point{};
    hr=guest_call(c,g->mem_input,6,{g->mem_input,address});
    if(g->profile){double receive_ms=elapsed_ms(receive_started);g->perf_receive+=receive_ms;g->perf_receive_max=std::max(g->perf_receive_max,receive_ms);++g->perf_frames;
        auto now=Clock::now();if(!discontinuity&&g->perf_last_delivery!=Clock::time_point{}&&std::chrono::duration<double>(now-g->perf_last_delivery).count()<frame.duration*0.5)++g->perf_bursts;g->perf_last_delivery=now;
        std::lock_guard lock(g->mutex);if(!g->flushing){double clock=g->anchor+(g->playing?std::chrono::duration<double>(now-g->clock).count()*g->rate:0.0);double late=std::max(0.0,(clock-frame.pts)*1000);g->perf_late_max=std::max(g->perf_late_max,late);if(late>frame.duration*1000)++g->perf_late;}
    }
    if(int32_t(hr)<0&&!diagnostic){for(size_t i=0;i<frame.pixels.size();i+=4)for(unsigned ch=0;ch<3;++ch){nonzero+=frame.pixels[i+ch]!=0;maximum=std::max(maximum,frame.pixels[i+ch]);}}
    if(diagnostic||int32_t(hr)<0)rt::log("DirectShow frame graph=%08X file=%s frame=%llu pts=%.3f stream=%.3f sample=%08X buffer=%08X bytes=%u BGRnonzero=%llu max=%u Receive=%08X nativeSample=%u GetPointer=%u GetLength=%u GetTime=%u",g->graph,g->filename.c_str(),static_cast<unsigned long long>(index),frame.pts,double(start)/TICKS,address,buffer,g->sample_size,static_cast<unsigned long long>(nonzero),maximum,hr,bool(sample),sample?sample->pointer_queries.load()-1:0,sample?sample->length_queries.load():0,sample?sample->time_queries.load():0);
    guest_call(c,address,2,{address});
    if(g->profile&&g->perf_frames>=120)report_video_profile(g);
}
uint32_t seek_graph(X86*c,const std::shared_ptr<Graph>&g,double position){
    // BeginFlush must precede waiting for streaming calls, because Receive or
    // GetBuffer may be blocked. Never hold the graph mutex across guest calls.
    // https://learn.microsoft.com/windows/win32/directshow/supporting-seeking-in-a-source-filter
    std::lock_guard serialize(g->seek_mutex);
    {std::lock_guard lock(g->mutex);if(g->disposing||g->stop_worker)return ABORT;
        g->flushing=true;g->seek_target=position;g->anchor=position;g->clock=Clock::now();++g->seek_generation;g->eof=false;g->wake.notify_all();}
    uint32_t begin=OK,end=OK,commit=OK,segment=OK;
    if(g->input_pin)begin=guest_call(c,g->input_pin,15,{g->input_pin});
    std::lock_guard delivery(g->delivery_mutex);
    if(int32_t(begin)>=0){
        if(g->input_pin)end=guest_call(c,g->input_pin,16,{g->input_pin});
        if(int32_t(end)>=0&&g->delivery_allocator)commit=guest_call(c,g->delivery_allocator,5,{g->delivery_allocator});
        if(int32_t(end)>=0&&int32_t(commit)>=0&&g->input_pin){
            const int64_t start=int64_t(position*TICKS),stop=int64_t(g->duration*TICKS);double rate=1;uint64_t bits;std::memcpy(&bits,&rate,8);
            segment=guest_call(c,g->input_pin,17,{g->input_pin,uint32_t(start),uint32_t(uint64_t(start)>>32),uint32_t(stop),uint32_t(uint64_t(stop)>>32),uint32_t(bits),uint32_t(bits>>32)});
        }
    }
    uint32_t result=int32_t(begin)<0?begin:int32_t(end)<0?end:int32_t(commit)<0?commit:segment;
    {std::lock_guard lock(g->mutex);g->segment_start=position;g->events.clear();if(g->stream)SDL_ClearAudioStream(g->stream);
        g->clock=Clock::now();g->flushing=false;if(int32_t(result)<0){g->playing=false;g->state=0;}g->wake.notify_all();}
    rt::log("DirectShow seek graph=%08X position=%.3f BeginFlush=%08X EndFlush=%08X Commit=%08X NewSegment=%08X",g->graph,position,begin,end,commit,segment);
    return result;
}
void worker_loop(X86*c,const std::shared_ptr<Graph>&g){
    uint64_t seen_seek=0;bool discontinuity=true;std::string error;
    for(;;){
        {std::unique_lock lock(g->mutex);g->wake.wait(lock,[&]{return g->stop_worker||(!g->flushing&&(g->playing||g->seek_generation!=seen_seek));});if(g->stop_worker)break;}
        double seek=0;bool do_seek=false;
        {std::lock_guard lock(g->mutex);if(g->seek_generation!=seen_seek){seen_seek=g->seek_generation;seek=g->seek_target;do_seek=true;if(g->stream)SDL_ClearAudioStream(g->stream);}}
        if(do_seek){if(!g->decoder->seek(seek,error)){rt::log("DirectShow seek: %s",error.c_str());event(g,3,int32_t(FAIL));break;}discontinuity=true;}
        wrc4::media::Frame frame;
        const auto decode_started=g->profile?Clock::now():Clock::time_point{};
        bool decoded=g->decoder->next(frame,error);if(g->profile)g->perf_decode+=elapsed_ms(decode_started);
        if(!decoded){
            report_video_profile(g);
            std::lock_guard delivery(g->delivery_mutex);
            {std::lock_guard lock(g->mutex);if(g->flushing||seen_seek!=g->seek_generation)continue;
                // The guest pin may synchronously notify EC_COMPLETE. Publish
                // EOF first so an immediate Run from that event seeks/restarts
                // rather than racing the old worker's completion state.
                g->anchor=g->duration;g->playing=false;g->state=0;g->eof=error.empty();}
            if(!error.empty()){rt::log("DirectShow decode: %s",error.c_str());event(g,3,int32_t(FAIL));}
            else{uint32_t hr=g->input_pin?guest_call(c,g->input_pin,14,{g->input_pin}):OK;rt::log("DirectShow EOF graph=%08X generation=%llu EndOfStream=%08X",g->graph,static_cast<unsigned long long>(seen_seek),hr);
                bool current;{std::lock_guard lock(g->mutex);current=seen_seek==g->seek_generation&&!g->flushing;}if(current)event(g,1);}
            continue;
        }
        bool discard=false;
        {std::unique_lock lock(g->mutex);
            for(;;){
                if(g->stop_worker||seen_seek!=g->seek_generation){discard=true;break;}
                // A removed audio renderer must not pace future audio packets
                // ahead of video. Still decode/demux them to advance the file.
                if(frame.kind==wrc4::media::Frame::Audio&&!g->audio_enabled){discard=true;break;}
                if(!g->playing){g->wake.wait(lock);continue;}
                // Demuxed timestamps may extend past the advertised duration
                // (codec padding). Public seeking positions are clamped, but
                // pacing must keep advancing so the decoder can flush to EOF.
                const double now=g->anchor+std::chrono::duration<double>(Clock::now()-g->clock).count()*g->rate;if(frame.pts+std::max(frame.duration,0.001)<g->seek_target){discard=true;break;}
                if(frame.pts<=now+0.015)break;
                g->wake.wait_for(lock,std::chrono::milliseconds(10));
            }
        }
        if(discard)continue;
        std::lock_guard delivery(g->delivery_mutex);
        {std::lock_guard lock(g->mutex);if(g->flushing||seen_seek!=g->seek_generation)continue;}
        if(frame.kind==wrc4::media::Frame::Video){video_frame(c,g,frame,discontinuity);discontinuity=false;}
        else{
            std::lock_guard lock(g->mutex);
            if(g->audio_enabled&&!g->stream&&SDL_InitSubSystem(SDL_INIT_AUDIO)){
                SDL_AudioSpec spec{SDL_AUDIO_F32,2,48000};g->stream=SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,&spec,nullptr,nullptr);
                if(g->stream){SDL_SetAudioStreamGain(g->stream,float(std::pow(10.0,g->volume/2000.0)));SDL_ResumeAudioStreamDevice(g->stream);}else rt::log("DirectShow audio: %s",SDL_GetError());
            }
            if(g->audio_enabled&&g->stream&&!frame.samples.empty())SDL_PutAudioStreamData(g->stream,frame.samples.data(),int(frame.samples.size()*sizeof(float)));
            if(g->profile&&g->stream){int bytes=SDL_GetAudioStreamQueued(g->stream);if(bytes>0)g->perf_audio_queue_max=std::max(g->perf_audio_queue_max,double(bytes)*1000/(48000*2*sizeof(float)));}
        }
    }
    bool cleanup;
    {std::lock_guard lock(g->mutex);g->worker_active=false;cleanup=g->disposing;g->wake.notify_all();}
    if(cleanup)dispose_resources(c,g);
}
void worker_entry(X86*c){auto o=object(rd32(c->esp+4));if(o)worker_loop(c,o->graph);c->eax=0;c->esp+=8;}
uint32_t play(X86*c,const std::shared_ptr<Graph>&g){
    if(!g->decoder)return FAIL;
    bool restart;{std::lock_guard lock(g->mutex);restart=g->eof;}
    if(restart){uint32_t hr=seek_graph(c,g,0);if(int32_t(hr)<0)return hr;}
    if(g->input_filter){const uint32_t hr=guest_call(c,g->input_filter,6,{g->input_filter,0,0});rt::log("DirectShow Run graph=%08X filter=%08X = %08X",g->graph,g->input_filter,hr);if(int32_t(hr)<0)return hr;}
    bool launch=false;
    {std::lock_guard lock(g->mutex);if(!g->playing)g->clock=Clock::now();g->playing=true;g->state=2;if(!g->worker_active){g->worker_active=true;g->stop_worker=false;launch=true;}if(g->stream)SDL_ResumeAudioStreamDevice(g->stream);g->wake.notify_all();}
    if(launch){static uint32_t thunk=rt::alloc_thunk(worker_entry);if(!rt::start_thread(thunk,g->token,2u<<20,false,{})){std::lock_guard lock(g->mutex);g->worker_active=false;g->playing=false;return FAIL;}}
    return OK;
}
uint32_t render_file(X86*c,const std::shared_ptr<Graph>&g,uint32_t path){
    if(!path)return POINTER;std::string filename=from_utf16(path),error;
    auto decoder=std::make_unique<wrc4::media::Decoder>();if(!decoder->open(vfs::host_path(filename),error)){rt::log("DirectShow open %s: %s",filename.c_str(),error.c_str());return FAIL;}
    if(g->worker_active)return FAIL;
    g->width=decoder->width();g->height=decoder->height();g->duration=decoder->duration();g->decoder=std::move(decoder);g->anchor=0;g->seek_target=0;g->seek_generation=0;g->eof=false;g->filename=filename;g->video_frames=0;g->nonblack_reported=false;
    if(g->width<=0||g->height<=0||g->width>16384||g->height>16384)return FAIL;
    const uint32_t result=connect_renderer(c,g);if(int32_t(result)<0)return result;
    rt::log("DirectShow decoded media: %s, %dx%d, %.3fs, guest renderer %08X",filename.c_str(),g->width,g->height,g->duration,g->input_filter);return OK;
}
uint32_t enum_next(X86*c,const std::shared_ptr<Object>&o,const Args&a){
    if(!a[2]||(!a[3]&&a[1]!=1))return POINTER;const auto&g=o->graph;std::vector<uint32_t> values;
    if(o->kind==Kind::EnumPins)values.push_back(g->source_pin);
    else if(o->kind==Kind::EnumFilters){if(g->input_filter)values.push_back(g->input_filter);if(g->audio_enabled)values.push_back(g->audio_filter);values.push_back(g->source_filter);}
    else if(g->media_type)values.push_back(g->media_type);
    unsigned fetched=0;
    while(fetched<a[1]&&o->cursor<values.size()){
        uint32_t value=values[o->cursor++];
        if(o->kind==Kind::EnumMedia){uint32_t copy=rt::heap_alloc(72,true);copy_media_type(g,copy);value=copy;}
        else if(auto host=object(value))addref(host);else guest_call(c,value,1,{value});
        wr32(a[2]+4*fetched++,value);
    }
    if(a[3])wr32(a[3],fetched);return fetched==a[1]?OK:FALSE_RESULT;
}
uint32_t sample_method(const std::shared_ptr<Object>&o,unsigned slot,const Args&a){
    switch(slot){
    case 3:if(!a[1])return POINTER;wr32(a[1],o->buffer);++o->pointer_queries;
        if(o->diagnostic&&o->pointer_queries==1)rt::log("DirectShow sample GetPointer graph=%08X sample=%08X buffer=%08X caller=%08X",o->graph->graph,o->address,o->buffer,rd32(a.c->esp));return OK;
    case 4:return o->capacity;
    case 5:case 17:if(a[1])wr64(a[1],uint64_t(o->start));if(a[2])wr64(a[2],uint64_t(o->end));++o->time_queries;return OK;
    case 6:case 18:if(a[1])o->start=int64_t(rd64(a[1]));if(a[2])o->end=int64_t(rd64(a[2]));return OK;
    case 7:return o->sync?OK:FALSE_RESULT;
    case 8:o->sync=a[1]!=0;return OK;
    case 9:return o->preroll?OK:FALSE_RESULT;
    case 10:o->preroll=a[1]!=0;return OK;
    case 11:++o->length_queries;return o->length;
    case 12:if(a[1]>o->capacity)return INVALID;o->length=a[1];return OK;
    case 13:if(!a[1])return POINTER;wr32(a[1],0);return FALSE_RESULT;
    case 14:return a[1]?NOT_IMPL:OK;
    case 15:return o->discontinuity?OK:FALSE_RESULT;
    case 16:o->discontinuity=a[1]!=0;return OK;
    default:return NOT_IMPL;
    }
}
uint32_t allocator_method(const std::shared_ptr<Object>&o,unsigned slot,const Args&a){
    switch(slot){
    case 3:if(!a[1]||!a[2])return POINTER;for(unsigned i=0;i<4;i++)o->properties[i]=rd32(a[1]+4*i);if(!o->properties[0])o->properties[0]=1;if(!o->properties[1])o->properties[1]=4096;if(!o->properties[2])o->properties[2]=1;for(unsigned i=0;i<4;i++)wr32(a[2]+4*i,o->properties[i]);return OK;
    case 4:if(!a[1])return POINTER;for(unsigned i=0;i<4;i++)wr32(a[1]+4*i,o->properties[i]);return OK;
    case 5:case 6:return OK;
    case 7:{if(!a[1])return POINTER;uint32_t value=new_sample(o->graph,o->properties[1]);auto sample=object(value);if(a[2])sample->start=int64_t(rd64(a[2]));if(a[3])sample->end=int64_t(rd64(a[3]));wr32(a[1],value);return OK;}
    case 8:return OK; // Samples own their backing and release it at final Release.
    default:return NOT_IMPL;
    }
}
uint32_t filter_method(X86*c,const std::shared_ptr<Object>&o,unsigned slot,const Args&a){const auto&g=o->graph;
    switch(slot){
    case 3:if(!a[1])return POINTER;write_guid(a[1],FILTER_GRAPH);return OK;
    case 4:case 5:case 6:return OK;
    case 7:if(!a[2])return POINTER;wr32(a[2],uint32_t(g->state));return OK;
    case 8:return OK;
    case 9:if(!a[1])return POINTER;wr32(a[1],0);return OK;
    case 10:if(!a[1])return POINTER;wr32(a[1],create_object(Kind::EnumPins,g));return OK;
    case 11:if(!a[2])return POINTER;addref(object(g->source_pin));wr32(a[2],g->source_pin);return OK;
    case 12:{if(!a[1])return POINTER;std::memset(rt::host_ptr(a[1]),0,260);const auto name=to_utf16(o->kind==Kind::AudioFilter?"Default DirectSound Device":"Decoded ASF Source");std::memcpy(rt::host_ptr(a[1]),name.data(),std::min<size_t>(name.size(),127)*2);wr32(a[1]+256,g->graph);if(g->graph)addref(object(g->graph));return OK;}
    case 13:return OK;
    case 14:if(a[1])wr32(a[1],0);return NOT_IMPL;
    default:return NOT_IMPL;
    }
}
uint32_t pin_method(X86*c,const std::shared_ptr<Object>&o,unsigned slot,const Args&a){const auto&g=o->graph;
    switch(slot){
    case 3:case 4:return NOT_IMPL;
    case 5:return OK;
    case 6:if(!a[1])return POINTER;wr32(a[1],g->input_pin);if(g->input_pin)guest_call(c,g->input_pin,1,{g->input_pin});return g->input_pin?OK:0x80040209u;
    case 7:return copy_media_type(g,a[1]);
    case 8:{if(!a[1])return POINTER;std::memset(rt::host_ptr(a[1]),0,264);wr32(a[1],g->source_filter);wr32(a[1]+4,1);const auto name=to_utf16("Output");std::memcpy(rt::host_ptr(a[1]+8),name.data(),name.size()*2);addref(object(g->source_filter));return OK;}
    case 9:if(!a[1])return POINTER;wr32(a[1],1);return OK;
    case 10:if(!a[1])return POINTER;wr32(a[1],wide("Output"));return OK;
    case 11:return a[1]&&read_guid(a[1])==VIDEO?OK:FALSE_RESULT;
    case 12:if(!a[1])return POINTER;wr32(a[1],create_object(Kind::EnumMedia,g));return OK;
    case 13:return NOT_IMPL;
    case 14:case 15:case 16:case 17:return OK;
    default:return NOT_IMPL;
    }
}
uint32_t graph_method(X86*c,const std::shared_ptr<Graph>&g,unsigned slot,const Args&a){
    switch(slot){
    case 3:{if(!a[1])return POINTER;if(g->input_filter)return FAIL;g->input_filter=a[1];guest_call(c,a[1],1,{a[1]});return guest_call(c,a[1],13,{a[1],g->graph,a[2]});}
    case 4:if(a[1]==g->audio_filter){std::lock_guard lock(g->mutex);g->audio_enabled=false;if(g->stream)SDL_ClearAudioStream(g->stream);return OK;}return NOT_IMPL;
    case 5:if(!a[1])return POINTER;wr32(a[1],create_object(Kind::EnumFilters,g));return OK;
    case 6:{if(!a[2])return POINTER;wr32(a[2],0);std::string name=from_utf16(a[1]);std::transform(name.begin(),name.end(),name.begin(),[](unsigned char v){return std::tolower(v);});if(name.find("directsound")!=std::string::npos||name.find("wmaudio")!=std::string::npos){addref(object(g->audio_filter));wr32(a[2],g->audio_filter);return OK;}return 0x80040216u;}
    case 7:case 11:return a[1]==g->source_pin&&a[2]==g->input_pin&&g->input_pin?OK:NOT_IMPL;
    case 8:return NOT_IMPL;
    case 9:if(a[1]==g->source_pin)return OK;if(a[1]==g->input_pin)return guest_call(c,g->input_pin,5,{g->input_pin});return INVALID;
    case 10:return OK;
    case 12:return g->decoder?OK:FAIL;
    case 13:return render_file(c,g,a[1]);
    case 14:{if(!a[3])return POINTER;wr32(a[3],0);uint32_t result=render_file(c,g,a[1]);if(int32_t(result)>=0){addref(object(g->source_filter));wr32(a[3],g->source_filter);}return result;}
    case 15:return OK;
    case 16:stop_graph(c,g,true);return OK;
    case 17:return g->stop_worker?ABORT:OK;
    default:return NOT_IMPL;
    }
}
uint32_t control_method(X86*c,const std::shared_ptr<Graph>&g,unsigned slot,const Args&a){
    switch(slot){
    case 7:return play(c,g);
    case 8:{std::lock_guard lock(g->mutex);g->anchor=g->position();g->clock=Clock::now();g->playing=false;g->state=1;if(g->stream)SDL_PauseAudioStreamDevice(g->stream);g->wake.notify_all();break;}
    case 9:case 15:stop_graph(c,g,false);return OK;
    case 10:if(!a[2])return POINTER;{std::lock_guard lock(g->mutex);wr32(a[2],uint32_t(g->state));}return OK;
    case 11:return render_file(c,g,a[1]);
    default:return NOT_IMPL;
    }
    if(g->input_filter)return guest_call(c,g->input_filter,5,{g->input_filter});return OK;
}
uint32_t event_method(X86*c,const std::shared_ptr<Graph>&g,unsigned slot,const Args&a){
    switch(slot){
    case 7:{if(!a[1])return POINTER;if(!g->event_handle){uint32_t create=resolve_export("kernel32.dll","CreateEventA",0);if(!create)return NOT_IMPL;g->event_handle=rt::invoke(c,create,{0,1,0,0},true);}wr32(a[1],g->event_handle);return g->event_handle?OK:FAIL;}
    case 8:{if(!a[1]||!a[2]||!a[3])return POINTER;std::unique_lock lock(g->mutex);if(g->events.empty()&&a[4]){if(int32_t(a[4])<0)g->wake.wait(lock,[&]{return !g->events.empty()||g->disposing;});else g->wake.wait_for(lock,std::chrono::milliseconds(a[4]),[&]{return !g->events.empty()||g->disposing;});}if(g->events.empty())return ABORT;auto e=g->events.front();g->events.erase(g->events.begin());wr32(a[1],uint32_t(e[0]));wr32(a[2],uint32_t(e[1]));wr32(a[3],uint32_t(e[2]));if(g->events.empty()&&g->event_handle){uint32_t reset=resolve_export("kernel32.dll","ResetEvent",0);if(reset){lock.unlock();rt::invoke(c,reset,{g->event_handle},true);}}return OK;}
    case 9:{if(!a[2])return POINTER;std::unique_lock lock(g->mutex);const auto completed=[&]{return g->eof||g->disposing;};if(!completed()){if(int32_t(a[1])<0)g->wake.wait(lock,completed);else g->wake.wait_for(lock,std::chrono::milliseconds(a[1]),completed);}if(!g->eof)return ABORT;wr32(a[2],1);return OK;}
    case 10:case 11:case 12:case 13:return OK;
    case 14:g->notify_flags=a[1];return OK;
    case 15:if(!a[1])return POINTER;wr32(a[1],g->notify_flags);return OK;
    default:return NOT_IMPL;
    }
}
uint32_t seeking_method(X86*c,const std::shared_ptr<Graph>&g,unsigned slot,const Args&a){std::unique_lock lock(g->mutex);
    switch(slot){
    case 3:if(!a[1])return POINTER;wr32(a[1],0x1f);return OK;
    case 4:if(!a[1])return POINTER;{uint32_t requested=rd32(a[1]);wr32(a[1],requested&0x1f);return (requested&~0x1fu)?FALSE_RESULT:OK;}
    case 5:case 8:return a[1]&&read_guid(a[1])==TIME_MEDIA?OK:FALSE_RESULT;
    case 6:case 7:if(!a[1])return POINTER;write_guid(a[1],TIME_MEDIA);return OK;
    case 9:return !a[1]||read_guid(a[1])==TIME_MEDIA?OK:INVALID;
    case 10:case 11:if(!a[1])return POINTER;wr64(a[1],uint64_t(g->duration*TICKS));return OK;
    case 12:if(!a[1])return POINTER;wr64(a[1],uint64_t(g->position()*TICKS));return OK;
    case 13:if(!a[1])return POINTER;if((a[2]&&read_guid(a[2])!=TIME_MEDIA)||(a[5]&&read_guid(a[5])!=TIME_MEDIA))return INVALID;wr64(a[1],uint64_t(a[3])|(uint64_t(a[4])<<32));return OK;
    case 14:{if(a[4]&3)return NOT_IMPL;if((a[2]&3)==3)return INVALID;if((a[2]&3)&&!a[1])return POINTER;if(a[1]&&(a[2]&3)){double p=double(int64_t(rd64(a[1])))/TICKS;if((a[2]&3)!=1)p+=g->position();p=std::clamp(p,0.0,g->duration>0?g->duration:1e30);lock.unlock();uint32_t hr=seek_graph(c,g,p);if(int32_t(hr)>=0&&(a[2]&8))wr64(a[1],uint64_t(p*TICKS));return hr;}return OK;}
    case 15:if(!a[1]||!a[2])return POINTER;wr64(a[1],uint64_t(g->position()*TICKS));wr64(a[2],uint64_t(g->duration*TICKS));return OK;
    case 16:if(!a[1]||!a[2])return POINTER;wr64(a[1],0);wr64(a[2],uint64_t(g->duration*TICKS));return OK;
    case 17:{uint64_t bits=uint64_t(a[1])|(uint64_t(a[2])<<32);double rate;std::memcpy(&rate,&bits,8);return rate==1.0?OK:NOT_IMPL;}
    case 18:if(!a[1])return POINTER;{double rate=1;uint64_t bits;std::memcpy(&bits,&rate,8);wr64(a[1],bits);}return OK;
    case 19:if(!a[1])return POINTER;wr64(a[1],0);return OK;
    default:return NOT_IMPL;
    }
}
uint32_t audio_method(const std::shared_ptr<Graph>&g,unsigned slot,const Args&a){std::lock_guard lock(g->mutex);
    switch(slot){case 7:if(int32_t(a[1])>0||int32_t(a[1])< -10000)return INVALID;g->volume=int32_t(a[1]);if(g->stream)SDL_SetAudioStreamGain(g->stream,float(std::pow(10.0,g->volume/2000.0)));return OK;case 8:if(!a[1])return POINTER;wr32(a[1],uint32_t(g->volume));return OK;case 9:return int32_t(a[1])==0?OK:NOT_IMPL;case 10:if(!a[1])return POINTER;wr32(a[1],0);return OK;default:return NOT_IMPL;}
}
uint32_t dispatch(Kind kind,unsigned slot,X86*c,const Args&a){auto o=object(a[0]);if(!o||o->kind!=kind)return INVALID;
    if(slot==0)return query_interface(o,a);if(slot==1)return addref(o);if(slot==2)return release(c,o);const auto&g=o->graph;
    if((kind==Kind::Control||kind==Kind::Event||kind==Kind::Audio)&&slot<7){if(slot==3&&a[1]){wr32(a[1],0);return OK;}return NOT_IMPL;}
    switch(kind){
    case Kind::Graph:return graph_method(c,g,slot,a);
    case Kind::Control:return control_method(c,g,slot,a);
    case Kind::Event:return event_method(c,g,slot,a);
    case Kind::Seeking:return seeking_method(c,g,slot,a);
    case Kind::Audio:return audio_method(g,slot,a);
    case Kind::EventSink:if(slot==3){event(g,int32_t(a[1]),int32_t(a[2]),int32_t(a[3]));return OK;}return NOT_IMPL;
    case Kind::SourceFilter:case Kind::AudioFilter:return filter_method(c,o,slot,a);
    case Kind::SourcePin:return pin_method(c,o,slot,a);
    case Kind::Allocator:return allocator_method(o,slot,a);
    case Kind::Sample:return sample_method(o,slot,a);
    case Kind::EnumPins:case Kind::EnumFilters:case Kind::EnumMedia:
        if(slot==3)return enum_next(c,o,a);if(slot==4){o->cursor+=a[1];return o->cursor<=1?OK:FALSE_RESULT;}if(slot==5){o->cursor=0;return OK;}if(slot==6){if(!a[1])return POINTER;uint32_t clone=create_object(kind,g);object(clone)->cursor=o->cursor;wr32(a[1],clone);return OK;}return NOT_IMPL;
    }
    return NOT_IMPL;
}
} // namespace

bool create_instance(X86*cpu,const Args&args,uint32_t&result){
    const Guid clsid=read_guid(args[0]);if(clsid!=FILTER_GRAPH&&clsid!=MEMORY_ALLOCATOR)return false;
    if(!args[3]||!args[4]){result=POINTER;return true;}wr32(args[4],0);if(args[1]){result=0x80040110;return true;}
    uint32_t address;
    if(clsid==FILTER_GRAPH)address=new_graph();else{auto graph=std::make_shared<Graph>();address=create_object(Kind::Allocator,graph);graph->allocator=address;}
    // Reuse QueryInterface without fabricating or changing the caller's stack.
    const uint32_t scratch=rt::heap_alloc(16,true);X86 call=*cpu;call.esp=scratch;wr32(scratch+4,address);wr32(scratch+8,args[3]);wr32(scratch+12,args[4]);result=query_interface(object(address),Args{&call});release(cpu,object(address));rt::heap_free(scratch);return true;
}
} // namespace shim::directshow
