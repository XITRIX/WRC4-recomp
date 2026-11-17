// Bounded shell deletion for the guest's private temporary files. This never
// exposes native shell/device deletion and never deletes install assets, saves,
// settings, runtime overrides, symbolic links or hard-linked originals.
#include "../shim.h"
#include "../vfs.h"
#include <algorithm>
#include <cerrno>
#include <cctype>
#include <filesystem>
#include <set>
#include <new>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
using namespace shim;
namespace {
namespace fs=std::filesystem;
bool span(uint32_t pointer,uint64_t bytes) {
    if(!pointer || uint64_t(pointer)+bytes>(uint64_t(1)<<32))return false;
    for(uint64_t at=pointer,end=uint64_t(pointer)+bytes;at<end;) {
        const auto region=rt::vm_query(uint32_t(at));const uint64_t next=uint64_t(region.base)+region.size;
        if(region.free || !region.committed || next<=at)return false;at=std::min(next,end);
    }
    return true;
}
std::string lower(std::string text){for(char& c:text)c=char(std::tolower(static_cast<unsigned char>(c)));return text;}
uint32_t error_code(int value) {
    switch(value){case ENOENT:return ERROR_FILE_NOT_FOUND;case ENOTDIR:return ERROR_PATH_NOT_FOUND;
        case EACCES:case EPERM:case EROFS:case ELOOP:return ERROR_ACCESS_DENIED;
        case ENOTEMPTY:return 145;default:return ERROR_INVALID_PARAMETER;}
}
bool source_names(uint32_t pointer,bool wide,std::vector<std::string>& names) {
    if(!pointer)return false;uint32_t start=0;const uint32_t stride=wide?2:1;
    for(uint32_t i=0;i<65536;++i) {
        const uint64_t at=uint64_t(pointer)+uint64_t(i)*stride;
        if(at>0xFFFFFFFF || !span(uint32_t(at),stride))return false;
        if((wide?rd16(uint32_t(at)):rd8(uint32_t(at)))!=0)continue;
        if(i==start)return !names.empty();
        if(i-start>32767 || names.size()>=1024)return false;
        names.push_back(wide?from_utf16(pointer+start*stride,int(i-start)):std::string(rt::host_str(pointer+start),i-start));
        start=i+1;
    }
    return false;
}
bool private_temp_name(const std::string& name) {
    // Restrict this implemented shell capability to generated Temp children;
    // ordinary file deletion elsewhere goes through DeleteFile/RemoveDirectory.
    const auto full=lower(vfs::full_path(name));
    const std::string prefix="c:\\users\\player\\appdata\\local\\temp\\";
    return full.size()>prefix.size() && full.compare(0,prefix.size(),prefix)==0;
}
struct Entry {std::string path;bool directory;};
uint32_t preflight(const std::string& host,std::vector<Entry>& entries,std::set<std::string>& seen,unsigned depth=0) {
    if(depth>128 || entries.size()>100000)return ERROR_NOT_ENOUGH_MEMORY;
    if(!vfs::writable_host_path(host))return ERROR_ACCESS_DENIED;
    const auto key=fs::path(host).lexically_normal().string();if(!seen.insert(key).second)return 0;
    struct stat info{};if(lstat(host.c_str(),&info)!=0)return error_code(errno);
    if(S_ISLNK(info.st_mode) || (!S_ISREG(info.st_mode)&&!S_ISDIR(info.st_mode)))return ERROR_ACCESS_DENIED;
    if(S_ISDIR(info.st_mode)) {
        std::error_code error;fs::directory_iterator iterator(host,error);if(error)return error_code(error.value());
        const fs::directory_iterator end;
        while(iterator!=end) {
            const auto result=preflight(iterator->path().string(),entries,seen,depth+1);if(result)return result;
            iterator.increment(error);if(error)return error_code(error.value());
        }
    }
    entries.push_back({host,S_ISDIR(info.st_mode)});return 0;
}
uint32_t operation(uint32_t structure,bool wide) {
    // shellapi's x86 SHFILEOPSTRUCT uses 1-byte packing: 30 bytes, unaligned
    // BOOL fAnyOperationsAborted at +18 (not +20 as in a natural C struct).
    if(!span(structure,30))return ERROR_INVALID_PARAMETER;
    wr32(structure+18,1);
    const uint32_t function=rd32(structure+4),from=rd32(structure+8);const uint16_t flags=rd16(structure+16);
    if(g_trace)rt::log("SHFileOperation%s func=%u flags=%04X pFrom=%08X",wide?"W":"A",function,flags,from);
    // No recycle bin/undo implementation: ALLOWUNDO explicitly fails before
    // deleting anything. Only the observed noninteractive flags are supported.
    if(function!=3 || (flags&~uint16_t(0x614)) || !(flags&0x10))return ERROR_NOT_SUPPORTED;
    if(rd32(structure+12))return ERROR_INVALID_PARAMETER; // FO_DELETE has no destination.
    std::vector<std::string> names;if(!source_names(from,wide,names))return ERROR_INVALID_PARAMETER;
    std::vector<Entry> entries;std::set<std::string> seen;
    for(const auto& name:names) {
        if(g_trace)rt::log("SHFileOperation%s private delete source=%s",wide?"W":"A",name.c_str());
        if(name.size()<3 || name[1]!=':' || (name[2]!='\\' && name[2]!='/') || name.rfind("\\\\?\\",0)==0)return ERROR_INVALID_PARAMETER;
        std::string normalized=vfs::full_path(name),pattern;
        const auto split=normalized.find_last_of('\\');
        const auto leaf=normalized.substr(split+1);
        if(leaf.find_first_of("*?")!=std::string::npos) {
            if(leaf!="*" && leaf!="*.*")return ERROR_NOT_SUPPORTED;
            normalized=normalized.substr(0,split);pattern=leaf;
            // A wildcard selects directory contents, retaining the parent.
            if(!private_temp_name(normalized+"\\placeholder"))return ERROR_ACCESS_DENIED;
        }else if(!private_temp_name(normalized))return ERROR_ACCESS_DENIED;
        std::string host;if(!vfs::removable_path(normalized,host))return ERROR_ACCESS_DENIED;
        if(!pattern.empty()) {
            if(!vfs::writable_host_path(host))return ERROR_ACCESS_DENIED;
            struct stat info{};if(lstat(host.c_str(),&info)!=0)return error_code(errno);
            if(!S_ISDIR(info.st_mode))return ERROR_PATH_NOT_FOUND;
            std::error_code error;fs::directory_iterator iterator(host,error);if(error)return error_code(error.value());
            const fs::directory_iterator end;
            while(iterator!=end) {
                const auto result=preflight(iterator->path().string(),entries,seen);if(result)return result;
                iterator.increment(error);if(error)return error_code(error.value());
            }
        }else {const auto result=preflight(host,entries,seen);if(result)return result;}
    }
    // All sources and descendants are checked before the first mutation. Remove
    // only that fixed postorder plan; new entries cause rmdir failure rather
    // than a later recursive walk through unvalidated filesystem objects.
    for(const auto& entry:entries) {
        if(!vfs::writable_host_path(entry.path))return ERROR_ACCESS_DENIED;
        if((entry.directory ? ::rmdir(entry.path.c_str()) : ::unlink(entry.path.c_str()))!=0)return error_code(errno);
        vfs::invalidate(fs::path(entry.path).parent_path().string());
    }
    wr32(structure+18,0);return 0;
}
}
STDCALL(shell32, SHFileOperationA, 1) {try{return operation(a[0],false);}catch(const std::bad_alloc&){return ERROR_NOT_ENOUGH_MEMORY;}}
STDCALL(shell32, SHFileOperationW, 1) {try{return operation(a[0],true);}catch(const std::bad_alloc&){return ERROR_NOT_ENOUGH_MEMORY;}}
