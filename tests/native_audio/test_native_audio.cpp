// Includes the actual production adapter to instrument FAudio's real output
// through its supported EngineProcedureEXT, without exporting test-only APIs.
#include "../../shims/audio/native_audio.cpp"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <thread>
#include <iterator>

// This isolated target does not link the filesystem shim. Diagnostics stay
// disabled unless explicitly requested, and can write only this private tree.
namespace vfs {
std::string data_dir(){return (std::filesystem::current_path()/"private-audio-test").string();}
bool writable_host_path(const std::string& path){return path.starts_with(data_dir()+"/");}
}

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
void capture(FAudioEngineCallEXT render,FAudio* audio,float* output,void* diagnostic){
 if(diagnostic)shim::audio::diagnostic_engine_output(render,audio,output,diagnostic);else render(audio,output);uint32_t frames=0;FAudio_GetProcessingQuantum(audio,&frames,nullptr);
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
uint32_t test_xapo=0;
std::atomic<unsigned> xapo_processes{0},xapo_unlocks{0};
std::atomic<uint32_t> xapo_teb{0};
std::atomic<float> xapo_gain{0.5f};
bool xapo_locked=false,nearest_format=false;
std::array<uint32_t,5> parameter_words{};unsigned initialize20=0,set20=0;
uint32_t xapo_base(uint32_t p){assert(p==test_xapo||p==test_xapo+8);return test_xapo;}
void xapo_qi(X86* c){const shim::Args a{c};uint32_t base=xapo_base(a[0]);auto iid=shim::audio::guid(a[1]);
 uint32_t result=iid==shim::audio::iid_xapo27||iid==shim::audio::unknown?base:iid==shim::audio::iid_xapo_parameters27?base+8:0;
 wr32(a[2],result);if(result)wr32(base+4,rd32(base+4)+1);c->eax=result?0:0x80004002;c->esp+=16;
}
void xapo_addref(X86* c){uint32_t base=xapo_base(rd32(c->esp+4));c->eax=rd32(base+4)+1;wr32(base+4,c->eax);c->esp+=8;}
void xapo_release(X86* c){uint32_t base=xapo_base(rd32(c->esp+4));assert(rd32(base+4)>0);c->eax=rd32(base+4)-1;wr32(base+4,c->eax);c->esp+=8;}
void xapo_properties(X86* c){const shim::Args a{c};assert(a[0]==test_xapo);uint32_t p=rt::heap_alloc(sizeof(FAPORegistrationProperties),true);
 wr32(p+1048,0x1F);wr32(p+1052,1);wr32(p+1056,1);wr32(p+1060,1);wr32(p+1064,1);wr32(a[1],p);c->eax=0;c->esp+=12;
}
void xapo_format(X86* c){const shim::Args a{c};assert(a[0]==test_xapo&&rd16(a[1]+2)==2&&rd16(a[2]+2)==2);
 if(nearest_format&&a[3]){uint32_t p=rt::heap_alloc(18);std::memcpy(rt::host_ptr(p),rt::host_ptr(a[2]),18);wr32(a[3],p);c->eax=0x88970001;}
 else c->eax=0;c->esp+=20;
}
void xapo_initialize(X86* c){const shim::Args a{c};assert(a[0]==test_xapo&&(a[2]==4||a[2]==20));if(a[2]==20){for(unsigned i=0;i<5;++i)assert(rd32(a[1]+i*4)==parameter_words[i]);++initialize20;}else xapo_gain=shim::audio::number(rd32(a[1]));c->eax=0;c->esp+=16;}
void xapo_reset(X86* c){assert(rd32(c->esp+4)==test_xapo);c->esp+=8;}
void xapo_lock(X86* c){const shim::Args a{c};assert(a[0]==test_xapo&&a[1]==1&&a[3]==1&&!xapo_locked);
 assert(rd16(rd32(a[2])+2)==2&&rd16(rd32(a[4])+2)==2&&rd32(a[2]+4)>0&&rd32(a[4]+4)>0);xapo_locked=true;c->eax=0;c->esp+=24;
}
void xapo_unlock(X86* c){assert(rd32(c->esp+4)==test_xapo&&xapo_locked);xapo_locked=false;++xapo_unlocks;c->esp+=8;}
void xapo_process(X86* c){const shim::Args a{c};assert(a[0]==test_xapo&&xapo_locked&&a[1]==1&&a[3]==1);
 assert(c==rt::current_cpu()&&c->fs_base==rt::current_teb());xapo_teb=c->fs_base;++xapo_processes;
 uint32_t src=rd32(a[2]),dst=rd32(a[4]),frames=rd32(a[2]+8);assert((src&15)==0&&(dst&15)==0);
 for(uint32_t i=0;i<frames*2;++i){float v=shim::audio::number(rd32(src+i*4));shim::audio::put_float(dst+i*4,v*(a[5]?xapo_gain.load():1.0f));}
 wr32(a[4]+4,rd32(a[2]+4));wr32(a[4]+8,frames);c->esp+=28;
}
void xapo_frames(X86* c){assert(rd32(c->esp+4)==test_xapo);c->eax=rd32(c->esp+8);c->esp+=12;}
void xapo_set(X86* c){const shim::Args a{c};assert(a[0]==test_xapo+8&&(a[2]==4||a[2]==20));if(a[2]==20){for(unsigned i=0;i<5;++i)assert(rd32(a[1]+i*4)==parameter_words[i]);++set20;}else xapo_gain=shim::audio::number(rd32(a[1]));c->esp+=16;}
void xapo_get(X86* c){const shim::Args a{c};assert(a[0]==test_xapo+8&&a[2]==4);shim::audio::put_float(a[1],xapo_gain.load());c->esp+=16;}
void xapo_check(uint32_t xa,uint32_t master,uint32_t out,uint32_t format){
 using namespace shim::audio;
 test_xapo=rt::heap_alloc(16,true);wr32(test_xapo,shim::make_vtable({xapo_qi,xapo_addref,xapo_release,xapo_properties,xapo_format,xapo_format,xapo_initialize,xapo_reset,xapo_lock,xapo_unlock,xapo_process,xapo_frames,xapo_frames}));
 wr32(test_xapo+4,1);wr32(test_xapo+8,shim::make_vtable({xapo_qi,xapo_addref,xapo_release,xapo_set,xapo_get}));wr32(test_xapo+12,0xCAFEF00D);
 bool parameters=false;FAPO* adapter=guest_effect(test_xapo,parameters);assert(adapter&&parameters&&rd32(test_xapo+4)==3);
 parameter_words={fbits(-12.5f),fbits(1.5f),fbits(3.0f),0x80000000u,0x7FC12345u};const auto original_words=parameter_words;
 for(unsigned i=0;i<6;++i){assert(adapter->Initialize(adapter,parameter_words.data(),20)==0);adapter->SetParameters(adapter,parameter_words.data(),20);}
 assert(initialize20==6&&set20==6&&parameter_words==original_words); // logs never clamp/re-encode raw parameters
 if(wrc4::audio_diag::enabled()){auto* effect=reinterpret_cast<GuestEffect*>(adapter);assert(effect->initialize_parameter_logs==6&&effect->set_parameter_logs==6);}
 FAPORegistrationProperties* props=nullptr;assert(adapter->GetRegistrationProperties(adapter,&props)==0&&props->Flags==0x1F);std::free(props);
 FAudioWaveFormatEx f{};f.wFormatTag=3;f.nChannels=2;f.nSamplesPerSec=48000;f.nAvgBytesPerSec=384000;f.nBlockAlign=8;f.wBitsPerSample=32;
 FAudioWaveFormatEx* supported=reinterpret_cast<FAudioWaveFormatEx*>(uintptr_t(1));
 assert(adapter->IsInputFormatSupported(adapter,&f,&f,&supported)==0&&supported==reinterpret_cast<FAudioWaveFormatEx*>(uintptr_t(1)));
 nearest_format=true;assert(adapter->IsOutputFormatSupported(adapter,&f,&f,&supported)==0x88970001&&supported->nChannels==2);std::free(supported);nearest_format=false;
 float gain=0.25f;assert(adapter->Initialize(adapter,&gain,4)==0);assert(adapter->CalcInputFrames(adapter,19)==19&&adapter->CalcOutputFrames(adapter,23)==23);
 FAPOLockForProcessBufferParameters lock{&f,8};assert(adapter->LockForProcess(adapter,1,&lock,1,&lock)==0);
 assert(adapter->LockForProcess(adapter,1,&lock,1,&lock)==0);
 float input[16],output[18];std::fill(std::begin(input),std::end(input),0.8f);std::fill(std::begin(output),std::end(output),123.0f);
 FAPOProcessBufferParameters in{input,FAPO_BUFFER_VALID,8},dest{output,FAPO_BUFFER_VALID,8};
 X86 saved=*cpu;adapter->Process(adapter,1,&in,1,&dest,1);assert(!std::memcmp(&saved,cpu,sizeof saved));
 assert(std::abs(output[0]-0.2f)<0.00001f&&output[16]==123.0f&&output[17]==123.0f);
 dest={input,FAPO_BUFFER_VALID,8};adapter->Process(adapter,1,&in,1,&dest,0);assert(std::abs(input[0]-0.8f)<0.00001f);
 adapter->SetParameters(adapter,&gain,4);float got=0;adapter->GetParameters(adapter,&got,4);assert(got==gain);
 adapter->Reset(adapter);adapter->UnlockForProcess(adapter);adapter->Release(adapter);assert(rd32(test_xapo+4)==1&&!xapo_locked);
 // Exercise the exact observed SetEffectChain and CreateSubmixVoice routes.
 uint32_t desc=rt::heap_alloc(12,true),chain=rt::heap_alloc(8,true);wr32(desc,test_xapo);wr32(desc+4,0);wr32(desc+8,2);wr32(chain,1);wr32(chain+4,desc);
 assert(call(master,2,{chain})==0&&rd32(test_xapo+4)==3);assert(call(master,2,{0})==0&&rd32(test_xapo+4)==1);
 wr32(desc+4,1);assert(call(xa,9,{out,2,48000,0,0,0,chain})==0);uint32_t submix=rd32(out);assert(submix&&rd32(test_xapo+4)==3);
 uint32_t parameter=rt::heap_alloc(8,true);wr32(parameter,fbits(0.25f));wr32(parameter+4,0xF00DBABE);
 assert(call(submix,6,{0,parameter,4,0})==0&&call(submix,7,{0,parameter,4})==0&&rd32(parameter+4)==0xF00DBABE);
 uint32_t sends=rt::heap_alloc(16,true);wr32(sends,1);wr32(sends+4,sends+8);wr32(sends+12,submix);
 assert(call(xa,8,{out,format,0,fbits(2),0,sends,0})==0);uint32_t source=rd32(out);
 uint32_t pcm=rt::heap_alloc(4800*4);for(unsigned i=0;i<4800*2;++i)wr16(pcm+i*2,20000);
 uint32_t buffer=rt::heap_alloc(36,true);wr32(buffer,0x40);wr32(buffer+4,4800*4);wr32(buffer+8,pcm);
 output_peak=0;xapo_teb=0;unsigned before=xapo_processes;
 assert(call(source,21,{buffer,0})==0&&call(source,19,{0,0})==0);wait_audio(0.15f);
 assert(output_peak<0.154f&&xapo_processes>before&&xapo_teb&&xapo_teb!=cpu->fs_base);
 assert(call(source,18)==0&&call(submix,18)==0&&rd32(test_xapo+4)==1&&!xapo_locked&&rd32(test_xapo+12)==0xCAFEF00D);
 assert(xapo_unlocks==3);std::puts("Guest XAPO COM ownership, format conversion, in-place/separate PCM, parameters and real FAudio submix processing passed");
}
}
int main(int argc,char**argv){
 SDL_SetHint(SDL_HINT_AUDIO_DRIVER,"dummy");assert(rt::mem_init());cpu=rt::create_main_thread();
 using namespace shim::audio;
 assert(!create(cls_xa,iid_xa,1));
 uint32_t xa=create(cls_xa,iid_xa),out=rt::heap_alloc(2048,true);
 assert(call(xa,5,{0,0xFFFFFFFF})==0);assert(call(xa,3,{out})==0&&rd32(out)>0);
 wr32(out+1068,0xDEADBEEF);assert(call(xa,4,{0,out})==0&&rd32(out+1068)==0xDEADBEEF);
 FAudio_SetEngineProcedureEXT(get(xa)->xa,capture,get(xa)->diagnostic.get());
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
 xapo_check(xa,master,out,format);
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
