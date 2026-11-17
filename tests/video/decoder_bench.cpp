// Read locally owned media; report host decode/copy cost, without SDL pacing,
// guest rendering, GPU work, or persistent decoded media output.
#include "../../shims/video/wmv_decoder.h"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
using Clock=std::chrono::steady_clock;
double milliseconds(Clock::time_point a,Clock::time_point b){return std::chrono::duration<double,std::milli>(b-a).count();}
int main(int argc,char**argv){
    if(argc<2){std::fprintf(stderr,"usage: decoder_bench <owned.wmv> [video-frames]\n");return 2;}
    const unsigned limit=argc>2?unsigned(std::strtoul(argv[2],nullptr,10)):600;assert(limit);
    wrc4::media::Decoder decoder;std::string error;if(!decoder.open(argv[1],error)){std::fprintf(stderr,"%s\n",error.c_str());return 1;}
    wrc4::media::Frame frame;unsigned videos=0,audios=0;uint64_t samples=0,checksum=0;
    double next_ms=0,contiguous_ms=0,bottom_up_ms=0,first_pts=0,last_pts=0,latest_pts=0,reorder_max=0;unsigned reorder_late=0;std::vector<double> video_next;std::vector<uint8_t> copy;
    auto began=Clock::now();
    while(videos<limit){auto before=Clock::now();bool got=decoder.next(frame,error);auto after=Clock::now();next_ms+=milliseconds(before,after);
        if(!got){if(!error.empty()){std::fprintf(stderr,"%s\n",error.c_str());return 1;}break;}
        double reorder=std::max(0.0,(latest_pts-frame.pts)*1000);latest_pts=std::max(latest_pts,frame.pts);
        if(frame.kind==wrc4::media::Frame::Audio){++audios;samples+=frame.samples.size()/2;continue;}
        reorder_max=std::max(reorder_max,reorder);if(reorder>frame.duration*1000)++reorder_late;
        if(!videos)first_pts=frame.pts;last_pts=frame.pts;video_next.push_back(milliseconds(before,after));++videos;
        copy.resize(frame.pixels.size());before=Clock::now();std::memcpy(copy.data(),frame.pixels.data(),copy.size());after=Clock::now();contiguous_ms+=milliseconds(before,after);checksum+=copy[videos%copy.size()];
        before=Clock::now();for(int y=0;y<frame.height;++y)std::memcpy(copy.data()+size_t(frame.height-1-y)*frame.width*4,frame.pixels.data()+size_t(y)*frame.width*4,size_t(frame.width)*4);after=Clock::now();bottom_up_ms+=milliseconds(before,after);checksum+=copy[(videos*17)%copy.size()];
    }
    assert(videos);std::sort(video_next.begin(),video_next.end());
    std::printf("Host decoder: %u video %u audio frames, %llu stereo48k samples, %.3fs source, %.3fs measured wall\n",videos,audios,static_cast<unsigned long long>(samples),last_pts-first_pts,std::chrono::duration<double>(Clock::now()-began).count());
    std::printf("Per video: demux/decode/BGRA/resample total %.3fms; video-next p50 %.3fms p95 %.3fms; contiguous copy %.3fms vs bottom-up rows %.3fms; checksum %llu\n",next_ms/videos,video_next[video_next.size()/2],video_next[(video_next.size()-1)*95/100],contiguous_ms/videos,bottom_up_ms/videos,static_cast<unsigned long long>(checksum));
    std::printf("Decoded delivery order: %u/%u video frames trail an earlier audio/video timestamp by >one frame; maximum head-of-line lead %.3fms\n",reorder_late,videos,reorder_max);
}
