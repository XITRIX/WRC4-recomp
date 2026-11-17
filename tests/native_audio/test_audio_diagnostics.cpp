#include "../../shims/audio/audio_diagnostics.h"
#include <cassert>
#include <limits>
#include <iterator>
using namespace wrc4::audio_diag;
int main(int argc,char**argv){
 assert(argc==2);setenv("WRC4_AUDIO_DIAGNOSTICS","1",1);setenv("WRC4_AUDIO_CAPTURE_SECONDS","0.02",1);
 float values[]={0,.5f,-.5f,1,-1,2,-3,std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity()};
 auto s=measure(values,9);assert(s.samples==9&&s.nonfinite==2&&s.clipped==2&&s.peak==3&&s.energy==15.5&&std::abs(s.rms()-std::sqrt(15.5/7))<1e-12);
 auto zero=measure(values,9,true);assert(zero.samples==9&&!zero.peak&&!zero.energy&&!zero.nonfinite);
 Queue queue;float block[960];for(auto&v:block)v=.25f;
 for(int i=0;i<8;++i){block[0]=float(i);assert(queue.push(block,480,2,48000,i,1,10,true));}
 assert(!queue.push(block,480,2,48000,8,1,10,true)&&queue.dropped==1);
 for(int i=0;i<8;++i){auto b=queue.front();assert(b&&b->samples==960&&b->pcm[0]==i&&b->pcm[1]==.25f);queue.pop();}assert(!queue.front());
 assert(queue.push(block,480,2,48000,0,1,10,false));assert(!queue.front()->samples);queue.pop();assert(!queue.push(block,65536,2,48000,0,1,10,true));
 const std::string directory=argv[1];std::filesystem::create_directories(directory);
 {WaveWriter wave;assert(wave.open(directory+"/exact.wav",2,48000));wave.append(values,8);wave.checkpoint();}
 std::ifstream exact(directory+"/exact.wav",std::ios::binary);std::vector<char> bytes((std::istreambuf_iterator<char>(exact)),{});assert(bytes.size()==76&&!std::memcmp(bytes.data(),"RIFF",4)&&uint8_t(bytes[20])==3&&uint8_t(bytes[40])==32&&!std::memcmp(bytes.data()+44,values,32));
 {Mixer mixer(0x1234,directory,[&](const std::string& path){return path.starts_with(directory+"/");});mixer.configure(2);std::this_thread::sleep_for(std::chrono::milliseconds(25));
  for(unsigned i=0;i<10;++i){auto begin=Clock::now();mixer.observe(block,480,48000,begin,begin+std::chrono::microseconds(100));std::this_thread::sleep_for(std::chrono::milliseconds(10));}
 }
 std::ifstream capture(directory+"/audio-00001234-capture-001.wav",std::ios::binary);bytes.assign(std::istreambuf_iterator<char>(capture),{});assert(bytes.size()==44+1920*4);
 assert(std::filesystem::file_size(directory+"/audio-00001234-levels.csv")>100);assert(std::filesystem::file_size(directory+"/audio-00001234-timing.csv")>100);
 std::puts("Audio diagnostics passed: peak/RMS/nonfinite/clipping, silent flags, bounded nonblocking queue/drop count, exact raw-float WAV, final-mix capture/timing/levels");
}
