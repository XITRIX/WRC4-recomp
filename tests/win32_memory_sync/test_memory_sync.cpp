// Exercise the production memory/wait shims through their guest stdcall ABI.
#include "recomp/host.h"
#include "../../shims/shim.h"
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace {
thread_local uint32_t teb = 0;
thread_local uint32_t tid = 0;
std::atomic<uint32_t> next_tid{1};
std::atomic<unsigned> scheduling_traces{0};
uint32_t scheduling_target=0;
int32_t scheduling_request=0;
int32_t accepted_priority=0;
X86 cpu_for_thread() {
    if (!tid) tid = next_tid++;
    if (!teb) teb = rt::vm_alloc(0, 0x1000, true);
    X86 cpu{};
    cpu.esp = rt::vm_alloc(0, 0x10000, true) + 0xF000;
    return cpu;
}
uint32_t wide(const std::string& text) {
    const uint32_t count = uint32_t(shim::to_utf16(text).size() + 1);
    const uint32_t result = rt::heap_alloc(count * 2, true);
    shim::copy_out_w(result, count, text);
    return result;
}
uint32_t call(X86& cpu, const char* name, std::initializer_list<uint32_t> args) {
    const uint32_t target = shim::resolve_export("kernel32.dll", name, 0);
    assert(target && rt::lookup(target));
    return rt::invoke(&cpu, target, args, true);
}
}
extern "C" {
const RecompImageInfo recomp_image_info={"",0x400000,0x1000,0,0,0,0,0,0};
const RecompModule recomp_modules[]={{"WRC4.exe",&recomp_image_info,nullptr,0,nullptr,0,nullptr,0}};
const uint32_t recomp_module_count=1;
void recomp_resume_at(uint32_t) { std::abort(); }
}
namespace rt {
uint32_t current_teb() { return teb; }
uint32_t current_thread_id() { return tid; }
void log(const char*, ...) {}
void set_guest_export_resolver(ImportResolver) {}
[[noreturn]] void fatal(const char*, ...) { std::abort(); }
uint32_t start_thread(uint32_t,uint32_t,uint32_t,bool,std::function<void(uint32_t)>) { std::abort(); }
int resume_thread(uint32_t) { std::abort(); }
void trace_thread_scheduling(uint32_t id,const char*,int32_t request,uint32_t,uint32_t) {
    scheduling_target=id;scheduling_request=request;++scheduling_traces;
}
uint32_t set_thread_priority(uint32_t id,int32_t priority) {
    if(id!=tid)return 6;
    if(priority!=0&&priority!=-1&&priority!=1)return 87;
    accepted_priority=priority;return 0;
}
uint32_t get_thread_priority(uint32_t id,int32_t& priority) {
    if(id!=tid)return 6;
    priority=accepted_priority;return 0;
}
void apply_pending_thread_priority() {}
[[noreturn]] void exit_current_thread(uint32_t) { std::abort(); }
void raise_exception(X86*,uint32_t,uint32_t,uint32_t,uint32_t) { std::abort(); }
void rtl_unwind(X86*,uint32_t,uint32_t,uint32_t) { std::abort(); }
}

int main() {
    assert(rt::mem_init());
    X86 cpu=cpu_for_thread();
    shim::set_last_error(1234);
    assert(call(cpu,"SetThreadPriority",{shim::kCurrentThread,uint32_t(-1)})==1);
    assert(scheduling_target==tid&&scheduling_request==-1&&shim::last_error()==1234);
    assert(call(cpu,"GetThreadPriority",{shim::kCurrentThread})==uint32_t(-1));
    assert(scheduling_target==tid&&scheduling_request==INT32_MIN&&shim::last_error()==1234);
    assert(!call(cpu,"SetThreadPriority",{0xBAD,2})&&scheduling_target==0&&shim::last_error()==6);
    assert(call(cpu,"GetThreadPriority",{0xBAD})==0x7FFFFFFF&&scheduling_target==0&&shim::last_error()==6);
    assert(!call(cpu,"SetThreadPriority",{shim::kCurrentThread,99})&&shim::last_error()==87);
    assert(scheduling_traces==5);
    shim::set_last_error(1234);assert(call(cpu,"SetThreadPriority",{shim::kCurrentThread,0}));
    assert(call(cpu,"GetThreadPriority",{shim::kCurrentThread})==0&&shim::last_error()==1234);
    const uint32_t output=rt::heap_alloc(128,true);
    const uint32_t heap=call(cpu,"GetProcessHeap",{});
    wr32(output,0xCAFEBABE);
    assert(call(cpu,"HeapQueryInformation",{heap,0,output,4,output+4}));
    assert(rd32(output)==0 && rd32(output+4)==4);
    wr32(output,0xCAFEBABE);
    assert(!call(cpu,"HeapQueryInformation",{heap,0,output,3,output+4}));
    assert(shim::last_error()==shim::ERROR_INSUFFICIENT_BUFFER && rd32(output)==0xCAFEBABE && rd32(output+4)==4);
    assert(!call(cpu,"HeapQueryInformation",{0xBAD,0,output,4,0}));
    assert(shim::last_error()==shim::ERROR_INVALID_HANDLE);
    assert(!call(cpu,"HeapQueryInformation",{heap,0,0,4,0}));
    assert(shim::last_error()==shim::ERROR_INVALID_PARAMETER);
    assert(!call(cpu,"HeapSetInformation",{0,1,0,0}));
    assert(shim::last_error()==shim::ERROR_NOT_SUPPORTED);
    assert(!call(cpu,"HeapSetInformation",{0,1,output,4}));
    assert(shim::last_error()==shim::ERROR_INVALID_PARAMETER);
    std::memset(rt::host_ptr(output),0xCC,72);
    assert(!call(cpu,"GlobalMemoryStatusEx",{output}));
    assert(shim::last_error()==shim::ERROR_INVALID_PARAMETER && rd32(output+4)==0xCCCCCCCC);
    wr32(output,64);
    assert(call(cpu,"GlobalMemoryStatusEx",{output}));
    assert(rd32(output)==64 && rd32(output+4)<=100 && rd64(output+8)>0 && rd64(output+16)<=rd64(output+8));
    assert(rd64(output+48)<=rd64(output+40) && !rd64(output+56) && rd32(output+64)==0xCCCCCCCC);
    const uint64_t before=rd64(output+48);
    const uint32_t reservation=rt::vm_alloc(0,0x100000,false);
    assert(reservation && call(cpu,"GlobalMemoryStatusEx",{output}));
    assert(before-rd64(output+48)==0x100000);
    assert(rt::vm_free(reservation,0,true));
    assert(!call(cpu,"GlobalMemoryStatusEx",{0}));

    // Global/Local movable handles own real backing data and remain stable.
    const uint32_t movable=call(cpu,"GlobalAlloc",{0x42,0x100});
    assert(movable && call(cpu,"GlobalSize",{movable})==0x100 && !call(cpu,"GlobalFlags",{movable}));
    const uint32_t data=call(cpu,"GlobalLock",{movable});
    assert(data && data!=movable && !(data&7) && rd32(movable)==data);
    for(uint32_t i=0;i<0x100;++i)assert(rd8(data+i)==0);
    std::memset(rt::host_ptr(data),0x5A,0x100);
    assert(call(cpu,"GlobalHandle",{data})==movable && call(cpu,"GlobalLock",{movable})==data);
    assert((call(cpu,"GlobalFlags",{movable})&0xFF)==2);
    assert(!call(cpu,"GlobalReAlloc",{movable,0x200,0}));
    assert(shim::last_error()==shim::ERROR_NOT_ENOUGH_MEMORY && call(cpu,"GlobalSize",{movable})==0x100 && rd8(data+255)==0x5A);
    assert(!call(cpu,"GlobalReAlloc",{movable,0,2}) && shim::last_error()==212);
    assert(call(cpu,"GlobalUnlock",{movable}) && !call(cpu,"GlobalUnlock",{movable}) && shim::last_error()==shim::ERROR_SUCCESS);
    assert(!call(cpu,"GlobalUnlock",{movable}) && shim::last_error()==158);
    assert(call(cpu,"GlobalReAlloc",{movable,0x200,0x42})==movable);
    const uint32_t larger=call(cpu,"GlobalLock",{movable});
    assert(larger && call(cpu,"GlobalHandle",{larger})==movable);
    for(uint32_t i=0;i<0x100;++i)assert(rd8(larger+i)==0x5A);
    for(uint32_t i=0x100;i<0x200;++i)assert(rd8(larger+i)==0);
    assert(!call(cpu,"GlobalUnlock",{movable}));
    assert(call(cpu,"GlobalReAlloc",{movable,0,2})==movable);
    assert(call(cpu,"GlobalSize",{movable})==0 && (call(cpu,"GlobalFlags",{movable})&0x4000));
    assert(!call(cpu,"GlobalLock",{movable}) && shim::last_error()==157);
    assert(call(cpu,"GlobalReAlloc",{movable,32,0x42})==movable);
    const uint32_t restored=call(cpu,"GlobalLock",{movable});assert(restored);
    for(unsigned i=0;i<32;++i)assert(rd8(restored+i)==0);
    assert(!call(cpu,"GlobalFree",{movable})); // Free is permitted even while locked.
    assert(call(cpu,"GlobalFlags",{movable})==0x8000 && shim::last_error()==shim::ERROR_INVALID_HANDLE);

    const uint32_t discarded=call(cpu,"LocalAlloc",{2,0});assert(discarded);
    assert(!call(cpu,"LocalSize",{discarded}) && (call(cpu,"LocalFlags",{discarded})&0x4000));
    assert(!call(cpu,"LocalLock",{discarded}) && shim::last_error()==157);
    assert(call(cpu,"LocalReAlloc",{discarded,8,0x42})==discarded);
    const uint32_t local_data=call(cpu,"LocalLock",{discarded});assert(local_data && rd64(local_data)==0);
    assert(call(cpu,"LocalHandle",{local_data})==discarded);
    assert(!call(cpu,"LocalUnlock",{discarded}) && shim::last_error()==0);
    assert(call(cpu,"LocalReAlloc",{discarded,0xFFFFFFFF,0xF80})==discarded); // MODIFY ignores size.
    assert(call(cpu,"LocalSize",{discarded})==8 && (call(cpu,"LocalFlags",{discarded})&0xF00)==0xF00);
    assert(!call(cpu,"LocalFree",{discarded}));

    const uint32_t fixed=call(cpu,"GlobalAlloc",{0x40,16});assert(fixed && !rd64(fixed) && !rd64(fixed+8));
    wr32(fixed,0xAABBCCDD);assert(call(cpu,"GlobalLock",{fixed})==fixed && call(cpu,"GlobalHandle",{fixed})==fixed);
    assert(call(cpu,"GlobalUnlock",{fixed}) && !call(cpu,"GlobalFlags",{fixed}));
    assert(!call(cpu,"LocalUnlock",{fixed}) && shim::last_error()==158);
    assert(call(cpu,"GlobalReAlloc",{fixed,8,0})==fixed && rd32(fixed)==0xAABBCCDD);
    assert(call(cpu,"GlobalReAlloc",{fixed,16,0x40})==fixed);
    for(unsigned i=8;i<16;++i)assert(rd8(fixed+i)==0);
    assert(!call(cpu,"GlobalReAlloc",{fixed,32,0}) && rd32(fixed)==0xAABBCCDD);
    const uint32_t fixed_grown=call(cpu,"GlobalReAlloc",{fixed,32,0x42});assert(fixed_grown && rd32(fixed_grown)==0xAABBCCDD);
    assert(call(cpu,"GlobalHandle",{fixed_grown})==fixed_grown);
    const uint32_t promoted=call(cpu,"GlobalReAlloc",{fixed_grown,0xFFFFFFFF,0x82});assert(promoted && promoted!=fixed_grown);
    assert(call(cpu,"GlobalLock",{promoted})==fixed_grown && rd32(fixed_grown)==0xAABBCCDD);
    assert(call(cpu,"GlobalHandle",{fixed_grown})==promoted);
    assert(!call(cpu,"GlobalFree",{promoted}));
    assert(!call(cpu,"GlobalFree",{0}) && !call(cpu,"LocalFree",{0}));
    const uint32_t global_zero=call(cpu,"GlobalAlloc",{0,0});assert(global_zero && call(cpu,"GlobalSize",{global_zero})>=1);
    assert(!call(cpu,"GlobalFree",{global_zero}));
    const uint32_t local_zero=call(cpu,"LocalAlloc",{0,0});assert(local_zero && !call(cpu,"LocalSize",{local_zero}));
    assert(!call(cpu,"LocalFree",{local_zero}));
    assert(!call(cpu,"GlobalAlloc",{0,0xFFFFFFFF}) && shim::last_error()==shim::ERROR_NOT_ENOUGH_MEMORY);
    assert(!call(cpu,"GlobalAlloc",{0x80000000,16}) && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
    assert(call(cpu,"GlobalFree",{0xFFFF0000})==0xFFFF0000 && shim::last_error()==shim::ERROR_INVALID_HANDLE);

    // Preserve direct runtime-heap interop without freeing random/interior pointers.
    const uint32_t argv_like=rt::heap_alloc(32,true);wr32(argv_like+28,0xAABBCCDD);
    assert(call(cpu,"LocalLock",{argv_like})==argv_like && call(cpu,"LocalSize",{argv_like})==32);
    assert(call(cpu,"LocalFree",{argv_like+1})==argv_like+1 && rd32(argv_like+28)==0xAABBCCDD);
    assert(!call(cpu,"LocalFree",{argv_like}));
    assert(call(cpu,"LocalFree",{argv_like})==argv_like && shim::last_error()==shim::ERROR_INVALID_HANDLE);

    const uint32_t name=rt::guest_strdup("WRC4-production-event");
    const uint32_t event=call(cpu,"CreateEventW",{0,1,1,wide("WRC4-production-event")});
    assert(event);
    const uint32_t alias=call(cpu,"CreateEventA",{0,0,0,name});
    assert(alias && alias!=event && shim::last_error()==shim::ERROR_ALREADY_EXISTS);
    assert(!call(cpu,"CreateMutexW",{0,0,wide("WRC4-production-event")}));
    assert(shim::last_error()==shim::ERROR_INVALID_HANDLE);
    assert(call(cpu,"WaitForSingleObjectEx",{alias,0,1})==0);
    assert(call(cpu,"WaitForSingleObjectEx",{alias,0,0})==0); // Initial manual-reset mode survives reopen.
    assert(call(cpu,"ResetEvent",{event}));
    assert(call(cpu,"WaitForSingleObjectEx",{alias,0,1})==0x102); // No invented APC completion.
    assert(shim::handle_close(event));
    assert(call(cpu,"SetEvent",{alias}));
    assert(call(cpu,"WaitForSingleObject",{alias,0})==0);
    assert(shim::handle_close(alias));
    assert(!call(cpu,"OpenEventW",{0,0,wide("WRC4-production-event")}));
    assert(shim::last_error()==shim::ERROR_FILE_NOT_FOUND);

    const uint32_t automatic=call(cpu,"CreateEventW",{0,0,0,0});
    assert(call(cpu,"SetEvent",{automatic}));
    assert(call(cpu,"WaitForSingleObjectEx",{automatic,0,0})==0);
    assert(call(cpu,"WaitForSingleObjectEx",{automatic,0,0})==0x102);
    std::atomic<bool> waiting{false};
    std::thread worker([&] {
        X86 other=cpu_for_thread();
        waiting=true;
        assert(call(other,"WaitForSingleObjectEx",{automatic,1000,1})==0);
    });
    while(!waiting.load()) std::this_thread::yield();
    assert(call(cpu,"SetEvent",{automatic}));
    worker.join();

    const uint32_t semaphore=call(cpu,"CreateSemaphoreW",{0,0,2,wide("shared-semaphore")});
    assert(semaphore);
    assert(!call(cpu,"CreateSemaphoreW",{0,3,2,0}));
    assert(shim::last_error()==shim::ERROR_INVALID_PARAMETER);
    wr32(output,0xCAFE);
    assert(!call(cpu,"ReleaseSemaphore",{semaphore,3,output}));
    assert(shim::last_error()==298 && rd32(output)==0xCAFE);
    assert(call(cpu,"ReleaseSemaphore",{semaphore,2,output}) && rd32(output)==0);
    assert(call(cpu,"WaitForSingleObject",{semaphore,0})==0);
    assert(call(cpu,"WaitForSingleObject",{semaphore,0})==0);
    assert(call(cpu,"WaitForSingleObject",{semaphore,0})==0x102);
    assert(!call(cpu,"ReleaseSemaphore",{semaphore,0xFFFFFFFF,output}));
    assert(shim::last_error()==shim::ERROR_INVALID_PARAMETER);

    const uint32_t handles=output+16;
    wr32(handles,automatic);wr32(handles+4,semaphore);
    assert(call(cpu,"SetEvent",{automatic}));
    assert(call(cpu,"WaitForMultipleObjectsEx",{2,handles,1,0,1})==0x102);
    assert(call(cpu,"WaitForSingleObject",{automatic,0})==0); // wait-all timeout consumed neither object.
    assert(call(cpu,"ReleaseSemaphore",{semaphore,1,0}));
    assert(call(cpu,"WaitForMultipleObjectsEx",{2,handles,0,0,0})==1);
    assert(call(cpu,"WaitForMultipleObjects",{0,handles,1,0})==0xFFFFFFFF);
    assert(shim::last_error()==shim::ERROR_INVALID_PARAMETER);
    assert(call(cpu,"WaitForMultipleObjectsEx",{65,handles,0,0,0})==0xFFFFFFFF);
    wr32(handles+4,automatic);
    assert(call(cpu,"WaitForMultipleObjects",{2,handles,1,0})==0xFFFFFFFF);
    assert(shim::last_error()==shim::ERROR_INVALID_PARAMETER);
    assert(call(cpu,"WaitForSingleObjectEx",{0xBAD,0,0})==0xFFFFFFFF);
    assert(shim::last_error()==shim::ERROR_INVALID_HANDLE);

    const uint32_t mutex=call(cpu,"CreateMutexW",{0,1,0});
    assert(call(cpu,"WaitForSingleObject",{mutex,0})==0); // Recursive owner.
    assert(call(cpu,"ReleaseMutex",{mutex}) && call(cpu,"ReleaseMutex",{mutex}));
    assert(!call(cpu,"ReleaseMutex",{mutex}) && shim::last_error()==288);
    const uint32_t timer=call(cpu,"CreateWaitableTimerW",{0,0,0});
    wr64(output,uint64_t(-10000ll)); // One millisecond, relative.
    assert(!call(cpu,"SetWaitableTimer",{timer,output,0,0x1234,0,0}));
    assert(shim::last_error()==shim::ERROR_NOT_SUPPORTED);
    assert(call(cpu,"SetWaitableTimer",{timer,output,0,0,0,0}));
    assert(call(cpu,"WaitForSingleObjectEx",{timer,1000,0})==0);
    assert(call(cpu,"WaitForSingleObjectEx",{timer,0,0})==0x102);
    assert(call(cpu,"SleepEx",{0,1})==0);
    puts("PASS: production heap/memory status, named A/W objects, actual waits, semaphore bounds and timer APC failures");
}
