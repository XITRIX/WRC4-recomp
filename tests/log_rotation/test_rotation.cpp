#include "recomp/log_rotation.h"
#include <cassert>
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>
#include <unistd.h>
namespace fs=std::filesystem;
std::string bytes(const fs::path& p){std::ifstream f(p);return {std::istreambuf_iterator<char>(f),{}};}
void put(const fs::path& p,const std::string& data){std::ofstream f(p);f<<data;assert(bool(f));}
struct Operations {
    bool horizon=false;std::string denied,probe_error,erase_error;
    unsigned removes=0,renames=0;
    struct Failure {std::string source,target;unsigned call;int error;};
    std::vector<Failure> failures;
    std::map<std::pair<std::string,std::string>,unsigned> calls;
    bool allowed(const char* path){return path!=denied;}
    int regular(const char* path,bool& exists){if(path==probe_error)return EIO;return rt::logs::NativeOperations::regular(path,exists);}
    int rename(const char* from,const char* to){
        ++renames;const auto number=++calls[{from,to}];
        for(const auto& failure:failures)if(failure.source==from&&failure.target==to&&failure.call==number)return failure.error;
        if(horizon&&fs::exists(to))return EEXIST;
        return rt::logs::NativeOperations::rename(from,to);
    }
    int remove(const char* path){++removes;if(path==erase_error)return EIO;return rt::logs::NativeOperations::remove(path);}
};
int main(){
    char name[]="/tmp/wrc4-logs-XXXXXX";const fs::path root=mkdtemp(name);
    const auto current=(root/"current.log").string(),previous=(root/"previous.log").string(),backup=previous+".rotate-backup";
    auto reset=[&]{fs::remove_all(root);fs::create_directories(root);};
    auto rotate=[&](Operations& op){return rt::logs::rotate(current.c_str(),previous.c_str(),backup.c_str(),op);};
    {Operations op;put(previous,"older");auto r=rotate(op);assert(r.fresh_file&&!r.error&&bytes(previous)=="older"&&!op.renames&&!op.removes);}
    reset();{Operations op;put(current,"latest");auto r=rotate(op);assert(r.fresh_file&&!r.error&&!fs::exists(current)&&bytes(previous)=="latest");}
    reset();{Operations op;put(current,"latest");put(previous,"older");auto r=rotate(op);assert(r.fresh_file&&!r.error&&bytes(previous)=="latest"&&!fs::exists(current)&&!fs::exists(backup));}
    reset();{Operations op;op.horizon=true;put(current,"latest");put(previous,"older");auto r=rotate(op);assert(r.fresh_file&&!r.error&&bytes(previous)=="latest"&&!fs::exists(backup));
        put(current,"next");r=rotate(op);assert(r.fresh_file&&!r.error&&bytes(previous)=="next"&&!fs::exists(backup));}
    // Unexpected errors never justify deleting the existing previous log.
    for(const int failure:{EACCES,EIO,ENOENT}){
        reset();Operations op;put(current,"latest");put(previous,"older");op.failures.push_back({current,previous,1,failure});
        const auto r=rotate(op);assert(!r.fresh_file&&r.error==failure&&!op.removes&&bytes(current)=="latest"&&bytes(previous)=="older");
        // The production integration chooses append on failure, preserving all
        // prior evidence even if a new process begins logging immediately.
        std::ofstream f(current,r.fresh_file?std::ios::trunc:std::ios::app);f<<" new run";f.close();assert(bytes(current)=="latest new run");
    }
    reset();{Operations op;op.horizon=true;put(current,"latest");put(previous,"older");op.failures.push_back({current,previous,2,EIO});auto r=rotate(op);assert(!r.fresh_file&&r.error==EIO&&!op.removes&&bytes(current)=="latest"&&bytes(previous)=="older"&&!fs::exists(backup));}
    reset();{Operations op;op.horizon=true;put(current,"latest");put(previous,"older");op.failures={{current,previous,2,EIO},{backup,previous,1,EACCES}};auto r=rotate(op);assert(!r.fresh_file&&r.error==EACCES&&bytes(current)=="latest"&&bytes(backup)=="older"&&!fs::exists(previous)&&!op.removes);}
    reset();{Operations op;op.horizon=true;put(current,"latest");put(previous,"older");put(backup,"interrupted");auto r=rotate(op);assert(!r.fresh_file&&r.error==EEXIST&&!op.removes&&bytes(current)=="latest"&&bytes(previous)=="older"&&bytes(backup)=="interrupted");}
    reset();{Operations op;op.horizon=true;op.erase_error=backup;put(current,"latest");put(previous,"older");auto r=rotate(op);assert(r.fresh_file&&r.error==EIO&&bytes(previous)=="latest"&&bytes(backup)=="older"&&!fs::exists(current));}
    // Missing current must retain previous and any interrupted backup untouched.
    reset();{Operations op;op.horizon=true;put(previous,"older");put(backup,"interrupted");auto r=rotate(op);assert(r.fresh_file&&!r.error&&!op.renames&&!op.removes&&bytes(previous)=="older"&&bytes(backup)=="interrupted");}
    for(const auto& path:{current,previous,backup}){
        reset();Operations op;op.horizon=true;op.denied=path;put(current,"latest");put(previous,"older");auto r=rotate(op);assert(!r.fresh_file&&r.error==EACCES&&!op.removes&&bytes(current)=="latest"&&bytes(previous)=="older");
    }
    for(const auto& path:{current,previous}){
        reset();Operations op;op.probe_error=path;put(current,"latest");put(previous,"older");auto r=rotate(op);assert(!r.fresh_file&&r.error==EIO&&!op.renames&&!op.removes&&bytes(current)=="latest"&&bytes(previous)=="older");
    }
    reset();{Operations op;put(current,"latest");put(previous,"older");const auto r=rt::logs::rotate(current.c_str(),current.c_str(),backup.c_str(),op);assert(!r.fresh_file&&r.error==EINVAL&&!op.renames&&!op.removes);}
    // Native operations reject symlinks/hardlinks/directories before rotation.
    for(unsigned kind=0;kind<3;++kind){
        reset();Operations op;put(root/"protected","untouched");put(previous,"older");
        if(kind==0)fs::create_symlink(root/"protected",current);if(kind==1)fs::create_hard_link(root/"protected",current);if(kind==2)fs::create_directory(current);
        auto r=rotate(op);assert(!r.fresh_file&&r.error==EACCES&&!op.renames&&!op.removes&&bytes(root/"protected")=="untouched"&&bytes(previous)=="older");
        unsigned opens=0;
        if(rt::logs::check_current(current.c_str(),op)==0){++opens;std::ofstream f(current,r.fresh_file?std::ios::trunc:std::ios::app);f<<"BAD";}
        assert(!opens&&bytes(root/"protected")=="untouched");
    }
    fs::remove_all(root);std::puts("PASS: POSIX/Horizon rotation, latest previous retention, append after errors, rollback/backup failure, missing source, guards and alias rejection");
}
