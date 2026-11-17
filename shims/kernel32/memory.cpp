// kernel32: heaps and virtual memory.
#include <algorithm>
#include <limits>
#include <map>
#include <mutex>
#include <vector>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach/mach.h>
#include <sys/sysctl.h>
#elif defined(__SWITCH__)
#include <switch.h>
#endif
#include "../shim.h"

using namespace shim;

namespace {
constexpr uint32_t kProcessHeap = 0x00150000;  // any non-zero value; all heaps share the runtime heap
constexpr uint32_t HEAP_ZERO_MEMORY = 0x8;
constexpr uint32_t MEM_COMMIT = 0x1000, MEM_RESERVE = 0x2000, MEM_DECOMMIT = 0x4000, MEM_RELEASE = 0x8000;
constexpr uint32_t MEM_FREE = 0x10000, MEM_PRIVATE = 0x20000, MEM_IMAGE = 0x1000000;
constexpr uint32_t PAGE_READWRITE = 0x04, PAGE_EXECUTE_READWRITE = 0x40, PAGE_NOACCESS = 0x01;

bool valid_span(uint32_t p, uint64_t bytes) {
    if (!p || uint64_t(p) + bytes > (uint64_t(1) << 32)) return false;
    const uint64_t end = uint64_t(p) + bytes;
    for (uint64_t at = p; at < end;) {
        const auto region = rt::vm_query(uint32_t(at));
        const uint64_t next = uint64_t(region.base) + region.size;
        if (region.free || !region.committed || next <= at) return false;
        at = std::min(next, end);
    }
    return true;
}

bool known_heap(uint32_t heap) {
    // The current runtime has one allocator shared by the process/private heap.
    return heap == kProcessHeap || heap == kProcessHeap + 0x10000;
}

// Local/global movable handles refer to real guest descriptors containing a
// backing pointer. Fixed blocks remain ordinary runtime-heap pointers. Windows
// has no separate local/global heaps, so both API families share this registry.
constexpr uint32_t kMoveable=0x2,kZeroInit=0x40,kModify=0x80,kDiscarded=0x4000;
constexpr uint32_t kDiscardedError=157,kNotLocked=158,kLocked=212;
struct MemoryBlock {
    uint32_t data=0,size=0,capacity=0,descriptor=0;
    uint8_t locks=0;bool discardable=false;
    bool movable()const{return descriptor!=0;}
};
std::mutex g_memory_mu;
std::map<uint32_t,MemoryBlock> g_memory;
std::map<uint32_t,uint32_t> g_memory_pointers;

void describe(const MemoryBlock& block) {
    if(!block.descriptor)return;
    wr16(block.descriptor,uint16_t(1|2|(block.discardable?4:0)|(!block.data?8:0)));
    wr8(block.descriptor+2,block.locks);wr8(block.descriptor+3,0);
    wr32(block.descriptor+4,block.data);
}
bool raw_heap_pointer(uint32_t p,uint32_t& bytes) {
    // LocalFree also receives the direct rt::heap_alloc blocks returned by
    // CommandLineToArgvW/FormatMessage. Validate the existing runtime's 16-byte
    // HEAP header and committed payload before asking that allocator to free it.
    // A random mapped address, interior pointer, or movable handle is not a heap
    // allocation. runtime/src/heap.cpp owns this header layout and size classes.
    if((p&15) || p<0x10010 || !valid_span(p-16,16) || rd32(p-8)!=0x48454150u)return false;
    bytes=rd32(p-16);const uint32_t cls=rd32(p-12);
    if(cls==0xFFFFFFFFu) {
        const auto region=rt::vm_query(p-16);
        if(region.alloc_base!=p-16 || uint64_t(bytes)+16>region.size)return false;
    }else {
        static const std::vector<uint32_t> sizes=[] {
            std::vector<uint32_t> result;
            for(uint32_t size=16;size<=65536;size=size<256?size+16:(size+size/4+15)&~15u)result.push_back(size);
            result.back()=65536;return result;
        }();
        if(cls>=sizes.size() || bytes>sizes[cls])return false;
    }
    return valid_span(p,std::max(bytes,1u));
}
bool untracked_fixed(uint32_t handle,MemoryBlock& block) {
    // A pointer obtained by locking a movable allocation must first go through
    // GlobalHandle/LocalHandle; it is not a second independently owned block.
    if(g_memory_pointers.count(handle))return false;
    uint32_t bytes;
    if(!raw_heap_pointer(handle,bytes))return false;
    block={handle,bytes,std::max(bytes,1u),0,0,false};return true;
}
uint32_t memory_error(uint32_t error,uint32_t result=0){set_last_error(error);return result;}
bool memory_options(uint32_t flags,bool global,bool reallocating) {
    const uint32_t allowed=(global?0x7F72u:0x0F72u)|(reallocating?kModify:0);
    if(flags&~allowed)return false;
    if(reallocating && (flags&kModify) && (flags&kZeroInit))return false;
    return true;
}
bool possible_size(uint32_t bytes){return bytes<=0x7FFC0000u;}
struct HeapGuard {
    uint32_t p=0;
    ~HeapGuard(){if(p)rt::heap_free(p);}
    uint32_t release(){const uint32_t result=p;p=0;return result;}
};
uint32_t allocate_memory(uint32_t flags,uint32_t bytes,bool global) {
    if(!memory_options(flags,global,false))return memory_error(ERROR_INVALID_PARAMETER);
    if(!possible_size(bytes))return memory_error(ERROR_NOT_ENOUGH_MEMORY);
    const bool movable=(flags&kMoveable)!=0;
    if(global && !movable && !bytes)bytes=1;
    std::lock_guard lock(g_memory_mu);
    HeapGuard data{!movable || bytes?rt::heap_alloc(std::max(bytes,1u),(flags&kZeroInit)!=0):0};
    if((!movable || bytes) && !data.p)return memory_error(ERROR_NOT_ENOUGH_MEMORY);
    HeapGuard descriptor{movable?rt::heap_alloc(8,true):0};
    if(movable && !descriptor.p)return memory_error(ERROR_NOT_ENOUGH_MEMORY);
    const uint32_t handle=movable?descriptor.p+4:data.p;
    MemoryBlock block{data.p,bytes,data.p?std::max(bytes,1u):0,descriptor.p,0,(flags&(global?0x100u:0xF00u))!=0};
    const auto entry=g_memory.emplace(handle,block).first;
    try {if(data.p)g_memory_pointers.emplace(data.p,handle);}catch(...){g_memory.erase(entry);throw;}
    describe(block);data.release();descriptor.release();return handle;
}
uint32_t free_memory(uint32_t handle) {
    if(!handle)return 0;
    std::lock_guard lock(g_memory_mu);const auto found=g_memory.find(handle);
    if(found==g_memory.end()) {
        MemoryBlock fixed;
        if(!untracked_fixed(handle,fixed))return memory_error(ERROR_INVALID_HANDLE,handle);
        rt::heap_free(fixed.data);return 0;
    }
    const auto block=found->second;
    if(block.data){g_memory_pointers.erase(block.data);rt::heap_free(block.data);}
    if(block.descriptor)rt::heap_free(block.descriptor);
    g_memory.erase(found);return 0;
}
uint32_t lock_memory(uint32_t handle) {
    std::lock_guard lock(g_memory_mu);const auto found=g_memory.find(handle);
    if(found==g_memory.end()) {
        MemoryBlock fixed;return untracked_fixed(handle,fixed)?fixed.data:memory_error(ERROR_INVALID_HANDLE);
    }
    auto& block=found->second;
    if(!block.data)return memory_error(kDiscardedError);
    if(block.movable() && block.locks<255)++block.locks;
    describe(block);return block.data;
}
uint32_t unlock_memory(uint32_t handle,bool global) {
    std::lock_guard lock(g_memory_mu);const auto found=g_memory.find(handle);
    if(found==g_memory.end()) {
        MemoryBlock fixed;if(!untracked_fixed(handle,fixed))return memory_error(ERROR_INVALID_HANDLE);
        return global?1:memory_error(kNotLocked);
    }
    auto& block=found->second;
    if(!block.movable())return global?1:memory_error(kNotLocked);
    if(!block.locks)return memory_error(kNotLocked);
    --block.locks;describe(block);set_last_error(ERROR_SUCCESS);return block.locks?1:0;
}
uint32_t size_memory(uint32_t handle) {
    std::lock_guard lock(g_memory_mu);const auto found=g_memory.find(handle);
    if(found!=g_memory.end()){if(!found->second.size)set_last_error(ERROR_SUCCESS);return found->second.size;}
    MemoryBlock fixed;return untracked_fixed(handle,fixed)?fixed.size:memory_error(ERROR_INVALID_HANDLE);
}
uint32_t flags_memory(uint32_t handle,bool global) {
    std::lock_guard lock(g_memory_mu);const auto found=g_memory.find(handle);
    if(found==g_memory.end()) {
        MemoryBlock fixed;return untracked_fixed(handle,fixed)?0:memory_error(ERROR_INVALID_HANDLE,0x8000);
    }
    const auto& block=found->second;
    return block.movable()?uint32_t(block.locks)|(!block.data?kDiscarded:0)|(!global&&block.discardable?0xF00u:0):0;
}
uint32_t handle_memory(uint32_t pointer) {
    std::lock_guard lock(g_memory_mu);
    if(const auto found=g_memory_pointers.find(pointer);found!=g_memory_pointers.end())return found->second;
    if(g_memory.count(pointer))return pointer;
    MemoryBlock fixed;return untracked_fixed(pointer,fixed)?pointer:memory_error(ERROR_INVALID_HANDLE);
}
uint32_t reallocate_memory(uint32_t handle,uint32_t bytes,uint32_t flags,bool global) {
    if(!memory_options(flags,global,true))return memory_error(ERROR_INVALID_PARAMETER);
    std::lock_guard lock(g_memory_mu);
    auto found=g_memory.find(handle);
    if(found==g_memory.end()) {
        MemoryBlock fixed;if(!untracked_fixed(handle,fixed))return memory_error(ERROR_INVALID_HANDLE);
        found=g_memory.emplace(handle,fixed).first;
        try{g_memory_pointers.emplace(handle,handle);}catch(...){g_memory.erase(found);throw;}
    }
    auto& block=found->second;
    if(flags&kModify) {
        if(global && !block.movable() && (flags&kMoveable)) {
            HeapGuard descriptor{rt::heap_alloc(8,true)};if(!descriptor.p)return memory_error(ERROR_NOT_ENOUGH_MEMORY);
            const uint32_t movable_handle=descriptor.p+4;auto replacement=block;replacement.descriptor=descriptor.p;
            replacement.discardable=(flags&0x100)!=0;
            g_memory.emplace(movable_handle,replacement);g_memory_pointers[block.data]=movable_handle;
            describe(replacement);g_memory.erase(found);descriptor.release();return movable_handle;
        }
        block.discardable=(flags&(global?0x100u:0xF00u))!=0;describe(block);return handle;
    }
    if(flags&(global?0x100u:0xF00u))return memory_error(ERROR_INVALID_PARAMETER);
    if(!possible_size(bytes))return memory_error(ERROR_NOT_ENOUGH_MEMORY);
    if(block.movable() && !bytes) {
        if(!(flags&kMoveable))return memory_error(ERROR_INVALID_PARAMETER);
        if(block.locks)return memory_error(kLocked);
        if(block.data){g_memory_pointers.erase(block.data);rt::heap_free(block.data);}
        block.data=block.size=block.capacity=0;describe(block);return handle;
    }
    if(!block.movable() && global && !bytes)bytes=1;
    if(bytes<=block.capacity && block.data) {
        if(bytes>block.size && (flags&kZeroInit))std::memset(rt::host_ptr(block.data+block.size),0,bytes-block.size);
        block.size=bytes;describe(block);return handle;
    }
    if(!(flags&kMoveable) && (!block.movable() || block.locks))return memory_error(ERROR_NOT_ENOUGH_MEMORY);
    HeapGuard data{rt::heap_alloc(std::max(bytes,1u),(flags&kZeroInit)!=0)};
    if(!data.p)return memory_error(ERROR_NOT_ENOUGH_MEMORY);
    if(block.data)std::memcpy(rt::host_ptr(data.p),rt::host_ptr(block.data),std::min(bytes,block.size));
    const uint32_t result=block.movable()?handle:data.p;
    g_memory_pointers.emplace(data.p,result);
    auto replacement=block;replacement.data=data.p;replacement.size=bytes;replacement.capacity=std::max(bytes,1u);
    if(!block.movable()) {
        try{g_memory.emplace(result,replacement);}catch(...){g_memory_pointers.erase(data.p);throw;}
    }
    if(block.data){g_memory_pointers.erase(block.data);rt::heap_free(block.data);}
    if(block.movable())block=replacement;else g_memory.erase(found);
    describe(replacement);data.release();return result;
}
template<class Function>uint32_t memory_api(Function function,uint32_t failure=0) {
    try{return function();}catch(const std::bad_alloc&){return memory_error(ERROR_NOT_ENOUGH_MEMORY,failure);}
}

struct MemoryStatus {
    uint64_t total_phys = 0, avail_phys = 0;
    uint64_t total_virtual = 0x7FFD0000u, avail_virtual = 0;
};

bool memory_status(MemoryStatus& status) {
#if defined(__APPLE__)
    size_t length = sizeof(status.total_phys);
    if (sysctlbyname("hw.memsize", &status.total_phys, &length, nullptr, 0)) return false;
    vm_statistics64_data_t statistics{};
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    vm_size_t page_size = 0;
    const mach_port_t host = mach_host_self();
    const bool ok = host_page_size(host, &page_size) == KERN_SUCCESS &&
        host_statistics64(host, HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&statistics), &count) == KERN_SUCCESS;
    mach_port_deallocate(mach_task_self(), host);
    if (!ok) return false;
    status.avail_phys = (uint64_t(statistics.free_count) + statistics.inactive_count) * page_size;
#elif defined(__SWITCH__)
    uint64_t used = 0;
    if (R_FAILED(svcGetInfo(&status.total_phys, InfoType_TotalMemorySize, envGetOwnProcessHandle(), 0)) ||
        R_FAILED(svcGetInfo(&used, InfoType_UsedMemorySize, envGetOwnProcessHandle(), 0))) return false;
    status.avail_phys = status.total_phys > used ? status.total_phys - used : 0;
#else
    const long page_size = sysconf(_SC_PAGESIZE), pages = sysconf(_SC_PHYS_PAGES), available = sysconf(_SC_AVPHYS_PAGES);
    if (page_size <= 0 || pages <= 0 || available < 0) return false;
    status.total_phys = uint64_t(pages) * uint64_t(page_size);
    status.avail_phys = uint64_t(available) * uint64_t(page_size);
#endif
    status.avail_phys = std::min(status.avail_phys, status.total_phys);
    // This guest is a non-LAA 32-bit process. Count its actual free regions,
    // rather than reporting a fixed amount regardless of game allocations.
    constexpr uint64_t limit = 0x7FFE0000u;
    for (uint64_t at = 0x10000; at < limit;) {
        const auto region = rt::vm_query(uint32_t(at));
        const uint64_t next = std::min(limit, uint64_t(region.base) + region.size);
        if (next <= at) return false;
        if (region.free) status.avail_virtual += next - at;
        at = next;
    }
    return status.total_phys != 0;
}
}  // namespace

STDCALL(kernel32, GetProcessHeap, 0) { return kProcessHeap; }
STDCALL(kernel32, HeapCreate, 3) { return kProcessHeap + 0x10000; }
STDCALL(kernel32, HeapDestroy, 1) { return 1; }
STDCALL(kernel32, HeapAlloc, 3) {
    const uint32_t p = rt::heap_alloc(a[2], (a[1] & HEAP_ZERO_MEMORY) != 0);
    if (!p) set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    return p;
}
STDCALL(kernel32, HeapFree, 3) {
    rt::heap_free(a[2]);
    return 1;
}
STDCALL(kernel32, HeapReAlloc, 4) {
    const uint32_t old = rt::heap_size(a[2]);
    const uint32_t p = rt::heap_realloc(a[2], a[3]);
    if (p && (a[1] & HEAP_ZERO_MEMORY) && a[3] > old) std::memset(rt::host_ptr(p + old), 0, a[3] - old);
    return p;
}
STDCALL(kernel32, HeapSize, 3) { return a[2] ? rt::heap_size(a[2]) : 0xFFFFFFFF; }
// https://learn.microsoft.com/windows/win32/api/heapapi/nf-heapapi-heapqueryinformation
STDCALL(kernel32, HeapQueryInformation, 5) {
    if (!known_heap(a[0])) { set_last_error(ERROR_INVALID_HANDLE); return 0; }
    if (a[1] != 0) { set_last_error(ERROR_NOT_SUPPORTED); return 0; }
    if (a[4] && !valid_span(a[4], 4)) { set_last_error(998); return 0; }
    if (a[4]) wr32(a[4], 4);
    if (a[3] < 4) { set_last_error(ERROR_INSUFFICIENT_BUFFER); return 0; }
    if (!valid_span(a[2], 4)) { set_last_error(ERROR_INVALID_PARAMETER); return 0; }
    wr32(a[2], 0);  // Standard heap; the runtime does not implement Windows LFH.
    return 1;
}
STDCALL(kernel32, HeapSetInformation, 4) {
    if (a[0] && !known_heap(a[0])) { set_last_error(ERROR_INVALID_HANDLE); return 0; }
    if (a[1] == 0 && (a[3] < 4 || !valid_span(a[2], 4))) {
        set_last_error(ERROR_INVALID_PARAMETER); return 0;
    }
    if (a[1] == 1 && (a[2] || a[3])) { set_last_error(ERROR_INVALID_PARAMETER); return 0; }
    // LFH controls, WER fail-fast and heap resource optimization have no host
    // implementation. The CRT may ignore this optional capability failure.
    set_last_error(ERROR_NOT_SUPPORTED);
    return 0;
}
STDCALL(kernel32, LocalFree, 1) {
    return memory_api([&]{return free_memory(a[0]);},a[0]);
}
STDCALL(kernel32, GlobalAlloc, 2){return memory_api([&]{return allocate_memory(a[0],a[1],true);});}
STDCALL(kernel32, GlobalReAlloc, 3){return memory_api([&]{return reallocate_memory(a[0],a[1],a[2],true);});}
STDCALL(kernel32, GlobalFree, 1){return memory_api([&]{return free_memory(a[0]);},a[0]);}
STDCALL(kernel32, GlobalLock, 1){return memory_api([&]{return lock_memory(a[0]);});}
STDCALL(kernel32, GlobalUnlock, 1){return memory_api([&]{return unlock_memory(a[0],true);});}
STDCALL(kernel32, GlobalSize, 1){return memory_api([&]{return size_memory(a[0]);});}
STDCALL(kernel32, GlobalFlags, 1){return memory_api([&]{return flags_memory(a[0],true);},0x8000);}
STDCALL(kernel32, GlobalHandle, 1){return memory_api([&]{return handle_memory(a[0]);});}
STDCALL(kernel32, LocalAlloc, 2){return memory_api([&]{return allocate_memory(a[0],a[1],false);});}
STDCALL(kernel32, LocalReAlloc, 3){return memory_api([&]{return reallocate_memory(a[0],a[1],a[2],false);});}
STDCALL(kernel32, LocalLock, 1){return memory_api([&]{return lock_memory(a[0]);});}
STDCALL(kernel32, LocalUnlock, 1){return memory_api([&]{return unlock_memory(a[0],false);});}
STDCALL(kernel32, LocalSize, 1){return memory_api([&]{return size_memory(a[0]);});}
STDCALL(kernel32, LocalFlags, 1){return memory_api([&]{return flags_memory(a[0],false);},0x8000);}
STDCALL(kernel32, LocalHandle, 1){return memory_api([&]{return handle_memory(a[0]);});}

STDCALL(kernel32, VirtualAlloc, 4) {
    const uint32_t addr = a[0], size = a[1], type = a[2];
    const uint32_t r = rt::vm_alloc(addr, size, (type & MEM_COMMIT) != 0);
    if (!r) {
        set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        rt::log("VirtualAlloc(0x%08X, 0x%X, 0x%X) failed", addr, size, type);
    }
    return r;
}
STDCALL(kernel32, VirtualFree, 3) {
    const bool release = (a[2] & MEM_RELEASE) != 0;
    return rt::vm_free(a[0], release ? 0 : a[1], release) ? 1 : 0;
}
STDCALL(kernel32, VirtualProtect, 4) {
    if (a[3]) wr32(a[3], PAGE_EXECUTE_READWRITE);
    return 1;
}
STDCALL(kernel32, VirtualQuery, 3) {
    const rt::VmInfo i = rt::vm_query(a[0]);
    const uint32_t m = a[1];
    if (!m || a[2] < 28 || !valid_span(m, 28)) { set_last_error(ERROR_INVALID_PARAMETER); return 0; }
    bool image = false;
    for (uint32_t j = 0; j < recomp_module_count; ++j)
        image = image || i.alloc_base == recomp_modules[j].image->image_base;
    wr32(m + 0, i.base);
    wr32(m + 4, i.free ? 0 : i.alloc_base);
    wr32(m + 8, i.free ? 0 : (image ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE));
    wr32(m + 12, i.size);
    wr32(m + 16, i.free ? MEM_FREE : (i.committed ? MEM_COMMIT : MEM_RESERVE));
    wr32(m + 20, i.free ? PAGE_NOACCESS : (image ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE));
    wr32(m + 24, i.free ? 0 : (image ? MEM_IMAGE : MEM_PRIVATE));
    return 28;
}
STDCALL(kernel32, GlobalMemoryStatus, 1) {
    const uint32_t m = a[0];
    MemoryStatus status;
    if (!valid_span(m, 32)) { set_last_error(ERROR_INVALID_PARAMETER); return 0; }
    if (!memory_status(status)) { set_last_error(ERROR_NOT_SUPPORTED); return 0; }
    auto narrow = [](uint64_t size) { return uint32_t(std::min<uint64_t>(size, 0xFFFFFFFFu)); };
    wr32(m + 0, 32);
    wr32(m + 4, uint32_t(100 - status.avail_phys * 100 / status.total_phys));
    wr32(m + 8, narrow(status.total_phys));
    wr32(m + 12, narrow(status.avail_phys));
    wr32(m + 16, narrow(status.total_virtual));
    wr32(m + 20, narrow(std::min(status.avail_virtual, status.avail_phys)));
    wr32(m + 24, narrow(status.total_virtual));
    wr32(m + 28, narrow(status.avail_virtual));
    return 0;
}
// MEMORYSTATUSEX is 64 bytes even in the 32-bit guest ABI.
STDCALL(kernel32, GlobalMemoryStatusEx, 1) {
    const uint32_t m = a[0];
    if (!valid_span(m, 64) || rd32(m) != 64) { set_last_error(ERROR_INVALID_PARAMETER); return 0; }
    MemoryStatus status;
    if (!memory_status(status)) { set_last_error(ERROR_NOT_SUPPORTED); return 0; }
    wr32(m + 4, uint32_t(100 - status.avail_phys * 100 / status.total_phys));
    wr64(m + 8, status.total_phys);
    wr64(m + 16, status.avail_phys);
    // Page-file fields represent this emulated process's commit budget; the
    // host's swap storage is not part of the guest virtual memory allocator.
    wr64(m + 24, status.total_virtual);
    wr64(m + 32, std::min(status.avail_virtual, status.avail_phys));
    wr64(m + 40, status.total_virtual);
    wr64(m + 48, status.avail_virtual);
    wr64(m + 56, 0);
    return 1;
}

// Named shared mappings are not available until the generic mapping layer
// implements their lifetime. No game-specific launcher handshakes are emulated.
namespace {
struct Mapping : KObject {
    Mapping() : KObject(Kind::Other) {}
    uint32_t base = 0, size = 0;
};
}  // namespace

STDCALL(kernel32, OpenFileMappingW, 3) {
    set_last_error(ERROR_FILE_NOT_FOUND);
    return 0;
}
STDCALL(kernel32, MapViewOfFile, 5) {
    auto m = handle_as<Mapping>(a[0]);
    return m ? m->base : 0;
}
STDCALL(kernel32, UnmapViewOfFile, 1) { return 1; }
