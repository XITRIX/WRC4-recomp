// Compile the actual Switch2 startup logger on a synthetic POSIX mount-shaped
// fixture. No SDK, game, console or live application is involved.
#include "recomp/startup_trace.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <unistd.h>
namespace fs=std::filesystem;
std::string bytes(const fs::path& path){std::ifstream f(path);return {std::istreambuf_iterator<char>(f),{}};}
void put(const fs::path& path,const std::string& data){std::ofstream f(path);f<<data;assert(bool(f));}
int main(int argc,char** argv){
    assert(argc==2);char pattern[]="/tmp/wrc4-startup-log-XXXXXX";const fs::path root=mkdtemp(pattern),original=fs::current_path();
    fs::current_path(root);const fs::path dir="sdmc:/switch/wrc4";fs::create_directories(dir);
    const auto current=dir/"startup-stage.log",previous=dir/"startup-stage.prev.log";
    put(previous,"older startup\n");
    const bool alias=std::string(argv[1])=="alias";
    if(alias){put(root/"protected","original unchanged\n");fs::create_hard_link(root/"protected",current);}else put(current,"latest previous startup\n");
    rt::startup_trace("synthetic.begin",0x1234,0x5678,0);
    if(alias){assert(bytes(root/"protected")=="original unchanged\n"&&bytes(previous)=="older startup\n");}
    else{assert(bytes(previous)=="latest previous startup\n");const auto log=bytes(current);assert(log.find("synthetic.begin value=0x1234 bytes=0x5678 result=0x0\n")!=log.npos&&log.find("latest previous")==log.npos);}
    fs::current_path(original);fs::remove_all(root);
}
