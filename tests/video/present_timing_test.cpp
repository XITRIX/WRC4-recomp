#include "../../shims/d3d9/frame_timing.h"
#include <cassert>
#include <fstream>
#include <string>
#include <thread>
std::string directory;
namespace vfs {std::string data_dir(){return directory;}bool writable_host_path(const std::string& p){return p==directory+"/frame-times.csv";}}
int main(int argc,char**argv){assert(argc==2);directory=argv[1];setenv("WRC4_FRAME_TIMES","1",1);
 {PresentTiming timing;
  // Overlapping calls must keep their own starts, without a lock held across
  // the simulated native Present. Completion can occur in reverse order.
  auto a=timing.begin(1,10),b=timing.begin(2,11);timing.end(b,0);timing.end(a,0x80004005);
  std::thread first([&]{for(unsigned i=0;i<128;++i){auto t=timing.begin(1,10);std::this_thread::yield();timing.end(t,0);}});
  std::thread second([&]{for(unsigned i=0;i<128;++i){auto t=timing.begin(2,11);std::this_thread::yield();timing.end(t,0);}});first.join();second.join();
 }
 std::ifstream csv(directory+"/frame-times.csv");std::string line;unsigned rows=0;while(std::getline(csv,line))++rows;assert(rows==259);
}
