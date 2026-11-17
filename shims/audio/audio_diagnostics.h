#pragma once
// Opt-in diagnostics only. Audio callbacks do no file I/O and never wait for
// the writer; a full bounded queue drops diagnostic blocks, never audio.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace wrc4::audio_diag {
using Clock=std::chrono::steady_clock;
inline bool enabled(){static const bool value=std::getenv("WRC4_AUDIO_DIAGNOSTICS")!=nullptr;return value;}
struct Summary {uint64_t blocks=0,samples=0,nonfinite=0,clipped=0;double peak=0,energy=0;double rms()const{return samples>nonfinite?std::sqrt(energy/double(samples-nonfinite)):0;}};
inline Summary measure(const float* data,size_t count,bool silent=false){
 Summary s;s.blocks=1;s.samples=count;if(silent)return s;
 for(size_t i=0;i<count;++i){double v=data[i];if(!std::isfinite(v)){++s.nonfinite;continue;}double a=std::abs(v);s.peak=std::max(s.peak,a);s.energy+=v*v;s.clipped+=a>1.0;}return s;
}
inline void atomic_max(std::atomic<double>& value,double n){double previous=value.load(std::memory_order_relaxed);while(n>previous&&!value.compare_exchange_weak(previous,n,std::memory_order_relaxed)){} }
struct Probe {
 std::string label;uint32_t object=0;std::atomic<uint32_t> channels{0},rate{0};
 std::atomic<uint64_t> blocks{0},samples{0},nonfinite{0},clipped{0};std::atomic<double> peak{0},energy{0};
 Probe(std::string name,uint32_t id):label(std::move(name)),object(id){}
 void observe(const float* data,size_t count,uint32_t ch,uint32_t hz,bool silent=false){
  auto s=measure(data,count,silent);channels=ch;rate=hz;blocks.fetch_add(1,std::memory_order_relaxed);samples.fetch_add(s.samples,std::memory_order_relaxed);
  nonfinite.fetch_add(s.nonfinite,std::memory_order_relaxed);clipped.fetch_add(s.clipped,std::memory_order_relaxed);energy.fetch_add(s.energy,std::memory_order_relaxed);atomic_max(peak,s.peak);
 }
 Summary summary()const{return {blocks.load(),samples.load(),nonfinite.load(),clipped.load(),peak.load(),energy.load()};}
};
inline std::mutex probes_mutex;
inline std::vector<std::weak_ptr<Probe>> probes;
inline std::shared_ptr<Probe> make_probe(const char* label,uint32_t id){
 if(!enabled())return {};auto p=std::make_shared<Probe>(label,id);std::lock_guard lock(probes_mutex);probes.push_back(p);return p;
}
inline std::vector<std::shared_ptr<Probe>> snapshot_probes(){
 std::vector<std::shared_ptr<Probe>> result;std::lock_guard lock(probes_mutex);
 for(auto i=probes.begin();i!=probes.end();)if(auto p=i->lock()){result.push_back(std::move(p));++i;}else i=probes.erase(i);return result;
}
struct Block {
 static constexpr size_t max_samples=65536;
 uint32_t frames=0,channels=0,rate=0,samples=0;double time=0,render_ms=0,interval_ms=0;
 std::array<float,max_samples> pcm;
};
class Queue {
 static constexpr unsigned count=8;
 std::unique_ptr<Block[]> data_{new Block[count]};std::atomic<uint64_t> write_{0},read_{0};
public:
 std::atomic<uint64_t> dropped{0};
 bool push(const float* pcm,uint32_t frames,uint32_t ch,uint32_t hz,double time,double render,double interval,bool capture){
  uint64_t w=write_.load(std::memory_order_relaxed);uint64_t samples=uint64_t(frames)*ch;
  if(w-read_.load(std::memory_order_acquire)>=count||samples>Block::max_samples){++dropped;return false;}
  auto& b=data_[w%count];b.frames=frames;b.channels=ch;b.rate=hz;b.samples=capture?uint32_t(samples):0;b.time=time;b.render_ms=render;b.interval_ms=interval;
  if(b.samples)std::memcpy(b.pcm.data(),pcm,b.samples*sizeof(float));write_.store(w+1,std::memory_order_release);return true;
 }
 const Block* front(){uint64_t r=read_.load(std::memory_order_relaxed);return r==write_.load(std::memory_order_acquire)?nullptr:&data_[r%count];}
 void pop(){read_.fetch_add(1,std::memory_order_release);}
};
class WaveWriter {
 FILE* file_=nullptr;uint32_t bytes_=0,channels_=0,rate_=0;
 static void le16(uint8_t*p,uint16_t n){p[0]=uint8_t(n);p[1]=uint8_t(n>>8);}
 static void le32(uint8_t*p,uint32_t n){for(unsigned i=0;i<4;++i)p[i]=uint8_t(n>>(8*i));}
public:
 ~WaveWriter(){close();}
 bool open(const std::string& path,uint32_t channels,uint32_t rate){close();channels_=channels;rate_=rate;file_=std::fopen(path.c_str(),"wb+");if(!file_)return false;checkpoint();return true;}
 void append(const float* pcm,size_t count){if(!file_)return;count=std::min<size_t>(count,(64u*1024u*1024u-bytes_)/4);size_t written=std::fwrite(pcm,4,count,file_);bytes_+=uint32_t(written*4);}
 void checkpoint(){if(!file_)return;uint8_t h[44]{};std::memcpy(h,"RIFF",4);le32(h+4,36+bytes_);std::memcpy(h+8,"WAVEfmt ",8);le32(h+16,16);le16(h+20,3);le16(h+22,uint16_t(channels_));le32(h+24,rate_);le32(h+28,rate_*channels_*4);le16(h+32,uint16_t(channels_*4));le16(h+34,32);std::memcpy(h+36,"data",4);le32(h+40,bytes_);std::fseek(file_,0,SEEK_SET);std::fwrite(h,1,44,file_);std::fseek(file_,0,SEEK_END);std::fflush(file_);}
 void close(){if(file_){checkpoint();std::fclose(file_);file_=nullptr;}bytes_=0;}
};
class Mixer {
 uint32_t object_;std::string directory_;std::function<bool(const std::string&)> writable_;
 std::atomic<bool> stop_{false},capture_{false};std::atomic<uint32_t> channels_{0};
 Queue queue_;std::thread writer_;Clock::time_point origin_=Clock::now(),previous_{};
 void run(){
  auto name=[&](const char* suffix){char value[96];std::snprintf(value,sizeof value,"/audio-%08X-%s",object_,suffix);return directory_+value;};
  auto open=[&](const std::string& path){return writable_(path)?std::fopen(path.c_str(),"w"):nullptr;};
  FILE* timing=open(name("timing.csv")),*stats=open(name("levels.csv"));
  if(timing)std::fputs("time_s,frames,channels,rate,render_ms,interval_ms,diagnostic_dropped\n",timing);
  if(stats)std::fputs("time_s,object,stage,channels,rate,blocks,samples,peak,rms,nonfinite,over_one\n",stats);
  WaveWriter wave;uint64_t remaining=0,budget=64u*1024u*1024u/4;uint32_t capture_channels=0,capture_rate=0,serial=0;double pending=0;
  const char* automatic=std::getenv("WRC4_AUDIO_CAPTURE_SECONDS");if(automatic)pending=std::clamp(std::strtod(automatic,nullptr),0.0,30.0);
  std::filesystem::file_time_type request_time{};auto next_report=Clock::now(),next_request=next_report;uint32_t timing_rows=0,stats_rows=0;
  for(;;){
   auto now=Clock::now();if(now>=next_request){next_request=now+std::chrono::milliseconds(100);std::error_code error;
    auto request=directory_+"/audio-capture.request";auto changed=std::filesystem::last_write_time(request,error);
    if(!error&&changed!=request_time){request_time=changed;std::ifstream in(request);double duration=0;if(in>>duration&&std::isfinite(duration)&&duration>0&&!remaining&&budget&&serial<8)pending=std::min(duration,30.0);}
    if(pending>0)capture_.store(true,std::memory_order_release);
   }
   bool consumed=false;
   while(const Block* b=queue_.front()){
    consumed=true;if(timing&&timing_rows++<100000)std::fprintf(timing,"%.6f,%u,%u,%u,%.6f,%.6f,%llu\n",b->time,b->frames,b->channels,b->rate,b->render_ms,b->interval_ms,(unsigned long long)queue_.dropped.load());
    if(b->samples&&pending>0){wave.close();capture_channels=b->channels;capture_rate=b->rate;remaining=uint64_t(pending*b->rate)*b->channels;
     remaining=std::min<uint64_t>(remaining,budget);char suffix[64];std::snprintf(suffix,sizeof suffix,"capture-%03u.wav",++serial);auto path=name(suffix);
     if(!writable_(path)||!wave.open(path,b->channels,b->rate))remaining=0;pending=0;
    }
    if(remaining&&b->samples){
     if(capture_channels!=b->channels||capture_rate!=b->rate){wave.close();remaining=0;}
     else{size_t count=size_t(std::min<uint64_t>(remaining,b->samples));wave.append(b->pcm.data(),count);remaining-=count;budget-=count;if(!remaining)wave.close();}
    }
    if(!remaining&&!pending)capture_.store(false,std::memory_order_release);queue_.pop();
   }
   if(now>=next_report||stop_.load()){
    next_report=now+std::chrono::seconds(1);double seconds=std::chrono::duration<double>(now-origin_).count();
    if(stats){for(auto& p:snapshot_probes()){auto s=p->summary();if(s.blocks&&stats_rows++<100000)std::fprintf(stats,"%.6f,%08X,%s,%u,%u,%llu,%llu,%.9g,%.9g,%llu,%llu\n",seconds,p->object,p->label.c_str(),p->channels.load(),p->rate.load(),(unsigned long long)s.blocks,(unsigned long long)s.samples,s.peak,s.rms(),(unsigned long long)s.nonfinite,(unsigned long long)s.clipped);}std::fflush(stats);}
    if(timing)std::fflush(timing);wave.checkpoint();
   }
   if(stop_.load()&&!queue_.front())break;
   if(!consumed)std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  wave.close();if(stats)std::fclose(stats);if(timing)std::fclose(timing);
 }
public:
 std::shared_ptr<Probe> final;
 Mixer(uint32_t object,std::string directory,std::function<bool(const std::string&)> writable):object_(object),directory_(std::move(directory)),writable_(std::move(writable)),final(make_probe("final-mix",object)){writer_=std::thread([this]{run();});}
 ~Mixer(){stop_=true;if(writer_.joinable())writer_.join();}
 void configure(uint32_t channels){channels_.store(channels<=8?channels:0,std::memory_order_release);}
 void observe(const float* output,uint32_t frames,uint32_t rate,Clock::time_point begin,Clock::time_point end){
  uint32_t channels=channels_.load(std::memory_order_acquire);if(!channels||!frames||!rate)return;
  if(final)final->observe(output,size_t(frames)*channels,channels,rate);
  double interval=previous_==Clock::time_point{}?0:std::chrono::duration<double,std::milli>(begin-previous_).count();previous_=begin;
  queue_.push(output,frames,channels,rate,std::chrono::duration<double>(begin-origin_).count(),std::chrono::duration<double,std::milli>(end-begin).count(),interval,capture_.load(std::memory_order_acquire));
 }
};
} // namespace wrc4::audio_diag
