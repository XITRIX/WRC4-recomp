// Includes the actual production adapter to instrument FAudio's real output
// through its supported EngineProcedureEXT, without exporting test-only APIs.
#include "../../shims/audio/native_audio.cpp"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <thread>
#include <iterator>

extern "C" {
const RecompFnEntry recomp_fn_table[]={{0,nullptr}};const uint32_t recomp_fn_count=0;
const RecompImport recomp_import_table[]={{0,nullptr,nullptr,0,nullptr}};const uint32_t recomp_import_count=0;
const RecompImageInfo recomp_image_info={};
const RecompModule recomp_modules[]={{}};const uint32_t recomp_module_count=0;
}
namespace {
X86* cpu;
std::atomic<unsigned> callback_calls{0},buffer_ends{0},notification_calls{0};
std::atomic<uint32_t> callback_teb{0};
std::atomic<float> output_peak{0};
std::vector<uint8_t> stream_bytes;
void capture(FAudioEngineCallEXT render,FAudio* audio,float* output,void*){
 render(audio,output);uint32_t frames=0;FAudio_GetProcessingQuantum(audio,&frames,nullptr);
 float peak=0;for(uint32_t i=0;i<frames*2;++i){assert(std::isfinite(output[i]));peak=std::max(peak,std::abs(output[i]));}
 float old=output_peak.load();while(peak>old&&!output_peak.compare_exchange_weak(old,peak)){}
}
void callback0(X86*c){assert(c==rt::current_cpu()&&c->fs_base==rt::current_teb());callback_teb=c->fs_base;++callback_calls;c->esp+=8;}
void callback1(X86*c){callback0(c);c->esp+=4;}
void callback2(X86*c){callback0(c);c->esp+=8;}
void end_callback(X86*c){assert(rd32(c->esp+8)==0x12345678);++buffer_ends;callback1(c);}
void notification_callback(X86*c){
 uint32_t p=rd32(c->esp+4);assert(rd8(p)==17&&rd32(p+5)==0xCAFEBABE);
 assert(shim::audio::get(rd32(p+9),shim::audio::Type::WaveBank));
 ++notification_calls;c->esp+=8;
}
void read_stub(X86*c){
 const shim::Args a{c};assert(a[0]==77);uint32_t count=0;
 const uint64_t at=uint64_t(rd32(a[4]+8))|(uint64_t(rd32(a[4]+12))<<32);
 if(at<stream_bytes.size())count=uint32_t(std::min<uint64_t>(a[2],stream_bytes.size()-at));
 if(count)std::memcpy(rt::host_ptr(a[1]),stream_bytes.data()+at,count);
 wr32(a[3],count);c->eax=1;c->esp+=24;
}
const shim::Registrar read_registration("kernel32.dll","ReadFile",0,read_stub);
uint32_t call(uint32_t object,unsigned slot,std::initializer_list<uint32_t> values={}){
 uint32_t saved=cpu->esp;cpu->esp-=4*(uint32_t(values.size())+2);wr32(cpu->esp,0);wr32(cpu->esp+4,object);
 unsigned i=0;for(uint32_t v:values)wr32(cpu->esp+8+4*i++,v);
 auto fn=rt::lookup(rd32(rd32(object)+slot*4));assert(fn);fn(cpu);assert(cpu->esp==saved);return cpu->eax;
}
uint32_t guest_guid(const std::array<uint8_t,16>& g){uint32_t p=rt::heap_alloc(16);std::memcpy(rt::host_ptr(p),g.data(),16);return p;}
uint32_t create(const std::array<uint8_t,16>& cls,const std::array<uint8_t,16>& iid,uint32_t outer=0){
 const uint32_t saved=cpu->esp;cpu->esp-=24;uint32_t out=rt::heap_alloc(8,true);wr32(out+4,0xAABBCCDD);
 wr32(cpu->esp+4,guest_guid(cls));wr32(cpu->esp+8,outer);wr32(cpu->esp+12,1);wr32(cpu->esp+16,guest_guid(iid));wr32(cpu->esp+20,out);
 uint32_t rc=0xFFFFFFFF;assert(shim::audio::create_instance(cpu,shim::Args{cpu},rc));cpu->esp=saved;
 assert(rd32(out+4)==0xAABBCCDD);if(outer){assert(rc==0x80040110&&rd32(out)==0);return 0;}
 assert(rc==0);return rd32(out);
}
uint32_t fbits(float v){uint32_t bits;std::memcpy(&bits,&v,4);return bits;}
void put(std::vector<uint8_t>& v,size_t at,uint32_t value){std::memcpy(v.data()+at,&value,4);}
std::vector<uint8_t> fixture(){
 const uint32_t frames=4800,data_size=frames*4;std::vector<uint8_t> v(172+data_size);
 put(v,0,0x444E4257);put(v,4,46);put(v,8,44);
 put(v,12,52);put(v,16,96);put(v,20,148);put(v,24,24);put(v,44,172);put(v,48,data_size);
 put(v,52,0);put(v,56,1);std::memcpy(v.data()+60,"Synthetic PCM bank",19);put(v,124,24);put(v,132,4);
 put(v,148,frames<<4);put(v,152,(2u<<2)|(48000u<<5)|(4u<<23)|(1u<<31));put(v,156,0);put(v,160,data_size);
 for(uint32_t i=0;i<frames;++i){int16_t sample=int16_t(std::sin(double(i)*0.1)*12000);
  std::memcpy(v.data()+172+i*4,&sample,2);std::memcpy(v.data()+174+i*4,&sample,2);}
 return v;
}
void wait_audio(float threshold){
 for(unsigned i=0;i<200&&output_peak.load()<threshold;++i)std::this_thread::sleep_for(std::chrono::milliseconds(5));
 assert(output_peak.load()>=threshold);
}
void bank_check(uint32_t engine,const std::vector<uint8_t>& bytes,bool streaming){
 uint32_t output=rt::heap_alloc(128,true);wr32(output+4,0xBADC0FFE);uint32_t bank=0;
 if(streaming){stream_bytes=bytes;
  if(!std::memcmp(stream_bytes.data()+60,"Synthetic PCM bank",18))put(stream_bytes,52,1);uint32_t params=rt::heap_alloc(14,true);wr32(params,77);wr16(params+12,2);
  uint32_t rc=call(engine,11,{params,output});assert(rc==0);bank=rd32(output);
 }else{uint32_t data=rt::heap_alloc(uint32_t(bytes.size()));std::memcpy(rt::host_ptr(data),bytes.data(),bytes.size());
  assert(call(engine,10,{data,uint32_t(bytes.size()),0,0,output})==0);bank=rd32(output);}
 assert(bank&&rd32(output+4)==0xBADC0FFE);assert(call(engine,8)==0);
 wr32(output,0xA5A5A5A5);assert(call(bank,1,{output})==0);assert(rd16(output)>0&&rd16(output+2)==0xA5A5);
 assert(call(bank,3,{0,output})==0);assert(rd32(output+68)>0); // durationInSamples
 uint32_t wave_out=rt::heap_alloc(4,true);output_peak=0;
 assert(call(bank,5,{0,0,0,0,wave_out})==0);uint32_t wave=rd32(wave_out);assert(wave);
 wait_audio(0.001f);
 assert(call(wave,4,{output})==0);
 assert(call(wave,0)==0);assert(call(bank,0)==0);
}
}
int main(int argc,char**argv){
 SDL_SetHint(SDL_HINT_AUDIO_DRIVER,"dummy");assert(rt::mem_init());cpu=rt::create_main_thread();
 using namespace shim::audio;
 assert(!create(cls_xa,iid_xa,1));
 uint32_t xa=create(cls_xa,iid_xa),out=rt::heap_alloc(2048,true);
 assert(call(xa,5,{0,0xFFFFFFFF})==0);assert(call(xa,3,{out})==0&&rd32(out)>0);
 wr32(out+1068,0xDEADBEEF);assert(call(xa,4,{0,out})==0&&rd32(out+1068)==0xDEADBEEF);
 FAudio_SetEngineProcedureEXT(get(xa)->xa,capture,nullptr);
 assert(call(xa,10,{out,2,48000,0,0,0})==0);uint32_t master=rd32(out);assert(master);
 wr32(out+12,0xDEADBEEF);assert(call(master,0,{out})==0&&rd32(out+4)==2&&rd32(out+8)==48000&&rd32(out+12)==0xDEADBEEF);
 const uint32_t callback_table=shim::make_vtable({callback1,callback0,callback0,callback1,end_callback,callback1,callback2});
 const uint32_t cb=shim::new_object(callback_table,0);
 uint32_t format=rt::heap_alloc(18,true);wr16(format,1);wr16(format+2,2);wr32(format+4,48000);wr32(format+8,192000);wr16(format+12,4);wr16(format+14,16);
 uint32_t effect=create(cls_reverb,unknown),effect_desc=rt::heap_alloc(12,true),effect_chain=rt::heap_alloc(8,true);
 wr32(effect_desc,effect);wr32(effect_desc+4,1);wr32(effect_desc+8,2);wr32(effect_chain,1);wr32(effect_chain+4,effect_desc);
 assert(call(xa,8,{out,format,0,fbits(2),cb,0,effect_chain})==0);uint32_t source=rd32(out);
 assert(call(effect,2)==0); // The native voice must retain the real reverb.
 assert(call(source,5,{0,out})==0&&rd32(out)==1);
 assert(call(source,4,{0,0})==0);assert(call(source,5,{0,out})==0&&rd32(out)==0);
 assert(call(source,3,{0,0})==0);
 FAudioFXReverbI3DL2Parameters i3d=FAUDIOFX_I3DL2_PRESET_DEFAULT;
 FAudioFXReverbParameters reverb{};ReverbConvertI3DL2ToNative(&i3d,&reverb);reverb.WetDryMix=30;
 static_assert(sizeof reverb==52);uint32_t parameters=rt::heap_alloc(56,true);std::memcpy(rt::host_ptr(parameters),&reverb,52);wr32(parameters+52,0xCAFEBABE);
 assert(call(source,6,{0,parameters,52,0})==0);assert(call(source,7,{0,parameters,52})==0&&rd32(parameters+52)==0xCAFEBABE);
 assert(call(source,3,{99,0})==0x80070057);

 uint32_t pcm=rt::heap_alloc(4800*4);for(unsigned i=0;i<4800;++i){int16_t sample=int16_t(std::sin(i*0.1)*14000);wr16(pcm+i*4,uint16_t(sample));wr16(pcm+i*4+2,uint16_t(sample));}
 uint32_t buffer=rt::heap_alloc(36,true);wr32(buffer,0x40);wr32(buffer+4,4800*4);wr32(buffer+8,pcm);wr32(buffer+32,0x12345678);
 assert(call(source,21,{buffer,0})==0);assert(call(source,19,{0,0})==0);wait_audio(0.01f);
 for(unsigned i=0;i<200&&!buffer_ends;++i)std::this_thread::sleep_for(std::chrono::milliseconds(5));
 assert(buffer_ends==1&&callback_calls>0&&callback_teb&&callback_teb!=cpu->fs_base);
 wr32(out+16,0xDEADBEEF);uint32_t state_rc=call(source,25,{out});assert(state_rc==0&&rd32(out+4)==0&&rd32(out+8)==0&&rd32(out+12)==0&&rd32(out+16)==0xDEADBEEF); // EOS resets SamplesPlayed.
 assert(call(source,18)==0);
 uint32_t engine=create(cls_fact,iid_fact),params=rt::heap_alloc(44,true);wr32(params,250);wr32(params+28,rt::alloc_thunk(notification_callback));wr32(params+36,xa);wr32(params+40,master);
 assert(call(engine,6,{params})==0);assert(call(engine,5,{out})==0&&rd32(out+4)==48000);
 uint32_t global=rt::guest_strdup("Global");assert(call(engine,17,{global})!=0xFFFF);
 // Output bounds and malformed resource offsets must fail before FACT parses.
 auto broken=fixture();put(broken,44,0xFFFFFFFC);uint32_t bad=rt::heap_alloc(uint32_t(broken.size()));std::memcpy(rt::host_ptr(bad),broken.data(),broken.size());
 wr32(out+4,0xDEADBEEF);assert(call(engine,10,{bad,uint32_t(broken.size()),0,0,out})==0x8AC70007&&rd32(out)==0&&rd32(out+4)==0xDEADBEEF);
 assert(call(xa,4,{0,0x1000})==0x80004003);
 assert(call(engine,6,{params})==0x8AC70001);
 uint32_t description=rt::heap_alloc(26,true);wr8(description,17);wr8(description+1,1);wr16(description+18,0xFFFF);wr16(description+20,0xFFFF);wr32(description+22,0xCAFEBABE);
 assert(call(engine,15,{description})==0);
 bank_check(engine,fixture(),false);
 bank_check(engine,fixture(),true);
 assert(call(engine,8)==0&&notification_calls>=2);
 assert(call(engine,16,{description})==0);
 for(int i=1;i<argc;++i){std::ifstream file(argv[i],std::ios::binary);assert(file);std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)),{});bank_check(engine,bytes,true);std::printf("Real ADPCM wave bank metadata/playback passed: %s\n",argv[i]);}
 assert(call(engine,7)==0);assert(call(engine,2)==0);
 assert(call(xa,2)==0);
 std::puts("Guest32 XAudio2/XACT COM, native-thread callback TEB, PCM mixer output, bank metadata and streaming passed");
 SDL_QuitSubSystem(SDL_INIT_AUDIO);
}
