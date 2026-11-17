#pragma once
// Durable startup checkpoints: direct writes avoid stdio allocation while the
// virtual-memory manager is locked. Only Switch 2 bring-up uses this file.
#if defined(__SWITCH2__)
#include <cstdio>
#include <cstdint>
#include <fcntl.h>
#include <unistd.h>
#include <cstring>
#include "recomp/log_rotation.h"
namespace rt {
inline void startup_trace(const char* stage, uint64_t value=0, uint64_t bytes=0, uint32_t result=0) {
    static const int fd=[] {
        // Fixed private SD paths only, before VFS/game initialization. The
        // rotation helper additionally rejects non-files and hardlink aliases.
        constexpr const char* current="sdmc:/switch/wrc4/startup-stage.log";
        constexpr const char* previous="sdmc:/switch/wrc4/startup-stage.prev.log";
        constexpr const char* backup="sdmc:/switch/wrc4/startup-stage.prev.log.rotate-backup";
        logs::NativeOperations files{[](const char* name){
            return !std::strcmp(name,"sdmc:/switch/wrc4/startup-stage.log")||
                !std::strcmp(name,"sdmc:/switch/wrc4/startup-stage.prev.log")||
                !std::strcmp(name,"sdmc:/switch/wrc4/startup-stage.prev.log.rotate-backup");
        }};
        const auto rotation=logs::rotate(current,previous,backup,files);
        if(logs::check_current(current,files)!=0)return -1; // Never append through an alias/error.
        const int descriptor=::open(current,O_WRONLY|O_CREAT|(rotation.fresh_file?O_TRUNC:O_APPEND),0666);
        if(descriptor>=0&&rotation.error){
            char warning[180];const int size=std::snprintf(warning,sizeof warning,"log rotation: %s errno=%d; preserving existing logs\n",rotation.operation,rotation.error);
            if(size>0&&size<int(sizeof warning))::write(descriptor,warning,size);
        }
        return descriptor;
    }();
    if(fd<0) return;
    char line[240];
    const int count=std::snprintf(line,sizeof line,"%s value=0x%llX bytes=0x%llX result=0x%X\n",stage,
        (unsigned long long)value,(unsigned long long)bytes,unsigned(result));
    if(count<=0 || count>=int(sizeof line)) return;
    for(int at=0;at<count;) {
        const auto written=::write(fd,line+at,count-at);
        if(written<=0) break;
        at+=int(written);
    }
    ::fsync(fd);
}
}
#else
namespace rt { inline void startup_trace(const char*, unsigned long long=0, unsigned long long=0, unsigned=0) {} }
#endif
