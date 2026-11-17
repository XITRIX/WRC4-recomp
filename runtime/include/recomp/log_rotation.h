#pragma once
// Allocation-free, single-startup log rotation. All paths are supplied by the
// caller, whose guard must permit every mutation. No game/VFS dependency here.
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>

namespace rt::logs {
struct RotationResult {
    bool fresh_file; // False: append current; never truncate after a failure.
    int error;
    const char* operation;
};
struct NativeOperations {
    bool (*guard)(const char*);
    bool allowed(const char* path) const {return guard&&guard(path);}
    static int regular(const char* path,bool& exists) {
        struct stat state{};
        if(::lstat(path,&state)!=0){const int error=errno;exists=false;return error==ENOENT?0:error;}
        exists=true;
        return S_ISREG(state.st_mode)&&state.st_nlink<=1?0:EACCES;
    }
    static int rename(const char* source,const char* target) {return ::rename(source,target)==0?0:errno;}
    static int remove(const char* path) {return std::remove(path)==0?0:errno;}
};
template<class Operations>
int check_current(const char* current,Operations& operations) {
    if(!current||!*current||!operations.allowed(current))return EACCES;
    bool exists=false;return operations.regular(current,exists);
}
template<class Operations>
RotationResult rotate(const char* current,const char* previous,const char* backup,Operations& operations) {
    auto failure=[](int error,const char* where){return RotationResult{false,error,where};};
    if(!current||!previous||!backup||!*current||!*previous||!*backup||
       !std::strcmp(current,previous)||!std::strcmp(current,backup)||!std::strcmp(previous,backup))return failure(EINVAL,"invalid rotation paths");
    if(!operations.allowed(current))return failure(EACCES,"guard current");
    bool exists=false;int error=operations.regular(current,exists);
    if(error)return failure(error,"inspect current");
    // A missing current is not evidence that an existing previous is obsolete.
    if(!exists)return {true,0,"no current"};
    if(!operations.allowed(previous))return failure(EACCES,"guard previous");
    bool previous_exists=false;error=operations.regular(previous,previous_exists);
    if(error)return failure(error,"inspect previous");
    error=operations.rename(current,previous);
    if(!error)return {true,0,"rotated"};
    if(error!=EEXIST&&error!=ENOTEMPTY)return failure(error,"move current");
    // Horizon's rename cannot overwrite. Preserve the old previous until the
    // current log has successfully taken its place; never unlink it first.
    if(!operations.allowed(current)||!operations.allowed(previous)||!operations.allowed(backup))return failure(EACCES,"guard fallback paths");
    error=operations.regular(current,exists);if(error||!exists)return failure(error?error:ENOENT,"recheck current");
    error=operations.regular(previous,previous_exists);if(error||!previous_exists)return failure(error?error:ENOENT,"recheck previous");
    bool backup_exists=false;error=operations.regular(backup,backup_exists);
    if(error||backup_exists)return failure(error?error:EEXIST,"rotation backup retained");
    error=operations.rename(previous,backup);if(error)return failure(error,"preserve previous");
    // Recheck guards immediately before moving or restoring either log.
    error=operations.allowed(current)&&operations.allowed(previous)?operations.rename(current,previous):EACCES;
    if(error){
        const int restore=operations.allowed(previous)&&operations.allowed(backup)?operations.rename(backup,previous):EACCES;
        return restore?failure(restore,"restore previous failed; backup retained"):failure(error,"move current failed; previous restored");
    }
    error=operations.allowed(backup)?operations.remove(backup):EACCES;
    // The latest prior log is already safe at previous. A cleanup failure must
    // not turn the newly empty current into an append-only stale-run artifact.
    return {true,error,error?"older backup cleanup failed":"rotated without replacement"};
}
}
