// Real pinned FACT APIs and FAudio mixer, with synthetic cue/wave state. No
// original settings/banks are needed to expose the former success-only stubs.
extern "C" {
#include "FACT_internal.h"
}
#include <SDL3/SDL.h>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace {
std::atomic<unsigned> blocks{0};std::atomic<float> left_peak{0},right_peak{0};
unsigned allocations=0;bool fail_allocation=false;
void* allocate(size_t n){if(fail_allocation){fail_allocation=false;return nullptr;}void*p=std::malloc(n);if(p)++allocations;return p;}
void release(void*p){if(p){assert(allocations);--allocations;std::free(p);}}
void maximum(std::atomic<float>& a,float n){float old=a.load();while(old<n&&!a.compare_exchange_weak(old,n)){} }
void capture(FAudioEngineCallEXT render,FAudio* audio,float*out,void*){
 render(audio,out);uint32_t frames=0;FAudio_GetProcessingQuantum(audio,&frames,nullptr);
 float l=0,r=0;for(unsigned i=0;i<frames;++i){assert(std::isfinite(out[i*2])&&std::isfinite(out[i*2+1]));l=std::max(l,std::abs(out[i*2]));r=std::max(r,std::abs(out[i*2+1]));}
 maximum(left_peak,l);maximum(right_peak,r);++blocks;
}
void expect_audio(FAudio* audio,float left,float right){
 FAudio_StopEngine(audio);std::this_thread::sleep_for(std::chrono::milliseconds(25));left_peak=0;right_peak=0;blocks=0;assert(!FAudio_StartEngine(audio));
 for(unsigned i=0;i<200&&blocks<8;++i)std::this_thread::sleep_for(std::chrono::milliseconds(2));assert(blocks>=8);
 FAudio_StopEngine(audio);std::this_thread::sleep_for(std::chrono::milliseconds(20));
 assert(std::abs(left_peak.load()-left)<.00001f&&std::abs(right_peak.load()-right)<.00001f);
}
void expect_matrix(FAudioVoice* voice,FAudioVoice* destination,const float* want){float actual[4]{};FAudioVoice_GetOutputMatrix(voice,destination,2,2,actual);for(unsigned i=0;i<4;++i)assert(actual[i]==want[i]);}
}
int main(){
 SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER,"dummy",SDL_HINT_OVERRIDE);
 FAudio*audio=nullptr;assert(!FAudioCOMConstructEXT(&audio,7));assert(!FAudio_Initialize(audio,0,FAUDIO_DEFAULT_PROCESSOR));FAudio_SetEngineProcedureEXT(audio,capture,nullptr);
 FAudioMasteringVoice*master=nullptr;assert(!FAudio_CreateMasteringVoice(audio,&master,2,48000,0,0,nullptr));FAudio_StopEngine(audio);
 FAudioSubmixVoice*a=nullptr,*b=nullptr;assert(!FAudio_CreateSubmixVoice(audio,&a,2,48000,0,0,nullptr,nullptr));assert(!FAudio_CreateSubmixVoice(audio,&b,2,48000,0,0,nullptr,nullptr));assert(!FAudioVoice_SetVolume(a,.25f,0));assert(!FAudioVoice_SetVolume(b,.5f,0));
 FACTAudioEngine engine{};engine.audio=audio;engine.master=master;engine.apiLock=FAudio_PlatformCreateMutex();engine.pMalloc=allocate;engine.pFree=release;
 FACTSoundBank bank{};bank.parentEngine=&engine;FACTWaveBank wavebank{};wavebank.parentEngine=&engine;FACTCue cue{};cue.parentBank=&bank;
 FAudioSendDescriptor descriptors[]={{0,a},{0,b}};FAudioVoiceSends sends{2,descriptors};
 assert(!FACTCue_SetOutputVoices(&cue,&sends));descriptors[0].pOutputVoice=master;assert(cue.routingSends.pSends[0].pOutputVoice==a); // copied ownership
 float first[]={.25f,0,0,.5f},second[]={.1f,0,0,.2f};assert(!FACTCue_SetOutputVoiceMatrix(&cue,a,2,2,first));assert(!FACTCue_SetOutputVoiceMatrix(&cue,b,2,2,second));
 FAudioWaveFormatEx format{};format.wFormatTag=3;format.nChannels=2;format.nSamplesPerSec=48000;format.nAvgBytesPerSec=384000;format.nBlockAlign=8;format.wBitsPerSample=32;
 float pcm[9600];for(auto&v:pcm)v=.8f;FAudioBuffer buffer{};buffer.AudioBytes=sizeof pcm;buffer.pAudioData=reinterpret_cast<const uint8_t*>(pcm);buffer.LoopCount=255;
 FACTWave waves[3]{};for(auto&w:waves){w.parentBank=&wavebank;w.parentCue=&cue;w.srcChannels=2;w.state=FACT_STATE_PREPARED;assert(!FAudio_CreateSourceVoice(audio,&w.voice,&format,0,2,nullptr,nullptr,nullptr));assert(!FAudioSourceVoice_SubmitSourceBuffer(w.voice,&buffer,nullptr));}
 // Existing simple, active and upcoming sources are all routed. Upcoming is
 // not playing yet; it must retain the same matrices when it becomes active.
 FACTTrackInstance track{};FACTSound sound{};sound.trackCount=1;FACTSoundInstance instance{};instance.sound=&sound;instance.tracks=&track;cue.simpleWave=&waves[0];cue.playingSound=&instance;track.activeWave.wave=&waves[1];track.upcomingWave.wave=&waves[2];
 descriptors[0].pOutputVoice=a;assert(!FACTCue_SetOutputVoices(&cue,&sends));assert(!cue.routingMatrices); // invalidated by new send list
 assert(!FACTCue_SetOutputVoiceMatrix(&cue,a,2,2,first));assert(!FACTCue_SetOutputVoiceMatrix(&cue,b,2,2,second));
 for(auto&w:waves){expect_matrix(w.voice,a,first);expect_matrix(w.voice,b,second);}
 assert(!FACTWave_Play(&waves[0]));expect_audio(audio,.09f,.18f);assert(!FAudioSourceVoice_Stop(waves[0].voice,0,0));
 float live[]={.5f,0,0,.5f};assert(!FACTWave_SetMatrixCoefficients(&waves[0],2,2,live));assert(!FACT_INTERNAL_ApplyCueRouting(&cue,&waves[0]));expect_matrix(waves[0].voice,a,live);
 assert(!FAudioSourceVoice_Start(waves[0].voice,0,0));expect_audio(audio,.14f,.18f);assert(!FAudioSourceVoice_Stop(waves[0].voice,0,0));assert(!FACTCue_SetOutputVoiceMatrix(&cue,a,2,2,first));
 // Future loop/variation source: apply persisted state after its creation.
 cue.simpleWave=nullptr;cue.playingSound=nullptr;waves[2].routingApplied=false;assert(!FAudioVoice_SetOutputVoices(waves[2].voice,nullptr));assert(!FACT_INTERNAL_ApplyCueRouting(&cue,&waves[2]));assert(!FAudioSourceVoice_Start(waves[2].voice,0,0));expect_audio(audio,.09f,.18f);assert(!FAudioSourceVoice_Stop(waves[2].voice,0,0));
 // Failed validation/allocation must not replace the current route/matrix.
 FAudioSendDescriptor invalid_desc{1,a};FAudioVoiceSends invalid_sends{1,&invalid_desc};assert(FACTCue_SetOutputVoices(&cue,&invalid_sends)==FAUDIO_E_INVALID_CALL);assert(cue.routingSends.SendCount==2);
 FAudioSendDescriptor one_desc{0,a};FAudioVoiceSends one{1,&one_desc};fail_allocation=true;assert(FACTCue_SetOutputVoices(&cue,&one)==FAUDIO_E_OUT_OF_MEMORY);assert(cue.routingSends.SendCount==2);
 float invalid_matrix[]={NAN,0,0,1};assert(FACTCue_SetOutputVoiceMatrix(&cue,a,2,2,invalid_matrix)==FAUDIO_E_INVALID_CALL);
 // No current source reveals its format yet: retain the supplied dimensions,
 // then report a real error if a future variation's source format mismatches.
 assert(!FACTCue_SetOutputVoiceMatrix(&cue,a,1,2,first));assert(FACT_INTERNAL_ApplyCueRouting(&cue,&waves[2])==FAUDIO_E_INVALID_CALL);assert(!FACTCue_SetOutputVoiceMatrix(&cue,a,2,2,first));
 // Reattach known sources so mismatched channel counts can be rejected now.
 cue.simpleWave=&waves[0];assert(FACTCue_SetOutputVoiceMatrix(&cue,a,1,2,first)==FAUDIO_E_INVALID_CALL);assert(FACTCue_SetOutputVoiceMatrix(&cue,master,2,2,first)==FAUDIO_E_INVALID_CALL);
 fail_allocation=true;assert(FACTCue_SetOutputVoiceMatrix(&cue,a,2,2,first)==FAUDIO_E_OUT_OF_MEMORY);
 // Explicit zero sends is real disconnection. NULL restores the master.
 FAudioVoiceSends empty{};assert(!FACTCue_SetOutputVoices(&cue,&empty));assert(!FAudioSourceVoice_Start(waves[0].voice,0,0));expect_audio(audio,0,0);
 assert(!FACTCue_SetOutputVoices(&cue,nullptr));assert(!cue.routingMatrices);expect_audio(audio,.8f,.8f);
 assert(!FACTCue_SetOutputVoices(&cue,&one));assert(!FACTCue_SetOutputVoiceMatrix(&cue,nullptr,2,2,first));expect_audio(audio,.05f,.1f);
 FACT_INTERNAL_ClearCueRouting(&cue);assert(!allocations);for(auto&w:waves)FAudioVoice_DestroyVoice(w.voice);FAudioVoice_DestroyVoice(a);FAudioVoice_DestroyVoice(b);FAudioVoice_DestroyVoice(master);FAudio_Release(audio);FAudio_PlatformDestroyMutex(engine.apiLock);
 std::puts("FACT cue routing passed: copied persistent sends/matrices; simple/active/upcoming/new sources; actual stereo attenuation and no master bypass; invalidation, NULL/empty, validation/OOM and allocation cleanup");
}
