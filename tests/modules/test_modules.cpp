// Synthetic PE32 inputs exercise the real loader, dispatcher and guest thread TLS.
// Contains no game executable, asset, address, hash or generated game code.
#include "recomp/host.h"
#include "recomp/thread_scheduling.h"
#include "recomp/thread_priority.h"
#include "recomp/sha256.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <sys/mman.h>
#include <unistd.h>
#include <pthread.h>
#if defined(__APPLE__)
#include <pthread/qos.h>
#endif

namespace {
constexpr uint32_t bases[] = {0x00400000, 0x10000000, 0x20000000};
constexpr uint32_t image_size = 0x4000;
RecompImageInfo images[3];
std::array<std::string, 3> hashes;
std::mutex event_mutex;
std::vector<std::pair<uint32_t,uint32_t>> events;
bool fail_attach = false;
uint32_t main_blocks[3];
std::string scenario;
std::mutex diagnostic_mutex;
std::vector<std::string> diagnostics;
std::promise<void> priority_started,priority_continue;
std::future<void> priority_continue_signal=priority_continue.get_future();

void record(X86* cpu, uint32_t id, bool dll) {
    const uint32_t reason = rd32(cpu->esp + 8);
    if (scenario == "foreign-thread" && (reason == 2 || reason == 3)) {
        assert(rt::current_cpu() == cpu && rt::current_teb() == cpu->fs_base);
        assert(rt::attach_foreign_thread() == cpu); // Reentrant notification callback.
        if (reason == 3) {
            rt::detach_foreign_thread(); // A detach callback cannot destroy itself recursively.
            assert(rt::current_cpu() == cpu);
        }
    }
    assert(rd32(cpu->esp + 4) == bases[id / 2]);
    { std::lock_guard lock(event_mutex); events.emplace_back(id, reason); }
    cpu->eax = !(dll && fail_attach && reason == 1 && id == 3);
    cpu->esp += 16;  // callback/DllMain stdcall: return address plus three args.
}
void main_tls(X86* cpu) { record(cpu, 0, false); }
void a_tls(X86* cpu) { record(cpu, 2, false); }
void a_entry(X86* cpu) {
    if (scenario == "disable-notifications" && rd32(cpu->esp+8) != 1)
        assert(rt::disable_thread_library_calls(bases[2])); // Reentrant notification bookkeeping.
    record(cpu, 3, true);
}
void b_tls(X86* cpu) { record(cpu, 4, false); }
void b_entry(X86* cpu) {
    if (scenario == "disable-notifications" && rd32(cpu->esp+8) == 1) {
        assert(rt::disable_thread_library_calls(bases[2]));
        assert(rt::disable_thread_library_calls(bases[2])); // Idempotent, including during DLL_PROCESS_ATTACH.
    }
    record(cpu, 5, true);
}
void worker(X86* cpu) {
#if defined(__APPLE__)
    if(scenario=="thread-priority") {
        int32_t priority=99;assert(!rt::get_thread_priority(rt::current_thread_id(),priority)&&priority==1);
#if defined(__APPLE__)
        qos_class_t qos=QOS_CLASS_UNSPECIFIED;int relative=0;
        assert(!pthread_get_qos_class_np(pthread_self(),&qos,&relative));
        assert(qos==QOS_CLASS_USER_INITIATED&&relative==-1);
#endif
        priority_started.set_value();priority_continue_signal.wait();
        rt::apply_pending_thread_priority();
        assert(!rt::get_thread_priority(rt::current_thread_id(),priority)&&priority==2);
#if defined(__APPLE__)
        assert(!pthread_get_qos_class_np(pthread_self(),&qos,&relative));
        assert(qos==QOS_CLASS_USER_INITIATED&&relative==0);
#endif
    }
#endif
    const uint32_t vec = rd32(cpu->fs_base + 0x2C);
    for (uint32_t i = 0; i < 3; ++i) {
        const uint32_t block = rd32(vec + 4 * i);
        if (scenario == "disable-notifications" && i == 2) { assert(!block); continue; }
        assert(block && block != main_blocks[i]);
        assert(rd32(block) == 0xABCD0000u + i);
        assert(rd32(bases[i] + 0x1300) == i);
    }
    cpu->eax = 42;
    cpu->esp += 8;
}
const RecompFnEntry main_functions[] = {{bases[0]+0x1000, main_tls}, {bases[0]+0x1010, worker}};
const RecompFnEntry a_functions[] = {{bases[1]+0x1000, a_tls}, {bases[1]+0x1010, a_entry}};
const RecompFnEntry b_functions[] = {{bases[2]+0x1000, b_tls}, {bases[2]+0x1010, b_entry}};
const RecompExport a_exports[] = {{"named", 7, bases[1]+0x1010}};
const RecompExport b_exports[] = {{"dependency", 9, bases[2]+0x1010}};
const RecompImport main_imports[] = {
    {bases[0]+0x1400, "a.dll", "named", 0, nullptr},
    {bases[0]+0x1404, "A.DLL", "", 7, nullptr},
    {bases[0]+0x1408, "host.dll", "native", 0, nullptr},
};
const RecompImport a_imports[] = {{bases[1]+0x1400, "b.dll", "dependency", 0, nullptr}};
void host_fn(X86*) {}
uint32_t override_address=0;
uint32_t guest_override(const char* dll,const char* name,uint16_t ordinal) {
    if(std::string(dll)!="a.dll")return 0;
    assert(name&&std::string(name)=="named"&&ordinal==7);
    if(!override_address)override_address=rt::alloc_thunk(host_fn);
    return override_address;
}
uint32_t host_resolver(const char* dll, const char* name, uint16_t) {
    assert(std::string(dll)=="host.dll" && std::string(name)=="native");
    return rt::alloc_thunk(host_fn);
}
void put16(std::vector<uint8_t>& bytes, size_t at, uint16_t value) { std::memcpy(bytes.data()+at,&value,2); }
void put32(std::vector<uint8_t>& bytes, size_t at, uint32_t value) { std::memcpy(bytes.data()+at,&value,4); }
std::vector<uint8_t> pe(uint32_t i) {
    const uint32_t base = i == 2 ? bases[1] : bases[i];  // B requires rebasing.
    std::vector<uint8_t> bytes(0x3200);
    put16(bytes,0,0x5A4D); put32(bytes,0x3C,0x80);
    put32(bytes,0x80,0x4550); put16(bytes,0x84,0x14C); put16(bytes,0x86,1); put16(bytes,0x94,224);
    const size_t opt=0x98, section=opt+224;
    put16(bytes,opt,0x10B); put32(bytes,opt+16,i ? 0x1010 : 0x1000);
    put32(bytes,opt+28,base); put32(bytes,opt+56,image_size); put32(bytes,opt+60,0x200); put32(bytes,opt+92,16);
    put32(bytes,opt+96+5*8,0x1600); put32(bytes,opt+100+5*8,12);
    std::memcpy(bytes.data()+section,".text",5);
    put32(bytes,section+8,0x3000); put32(bytes,section+12,0x1000); put32(bytes,section+16,0x3000); put32(bytes,section+20,0x200);
    auto data = [](uint32_t rva) { return size_t(rva - 0x1000 + 0x200); };
    put32(bytes,data(0x1100),base+0x1000); // Null-terminated callback array.
    put32(bytes,data(0x1200),0xABCD0000+i);
    put32(bytes,data(0x1500),base+0x1234);
    put32(bytes,data(0x1600),0x1000); put32(bytes,data(0x1604),12);
    put16(bytes,data(0x1608),0x3100); put16(bytes,data(0x160A),0x3500);
    return bytes;
}
}  // namespace

extern "C" {
const RecompImageInfo recomp_image_info = {"", bases[0], image_size, bases[0]+0x1000,0,0,0,0,0};
const RecompModule recomp_modules[] = {
    {"main.exe", &images[0], main_functions,2, main_imports,3, nullptr,0},
    {"a.dll", &images[1], a_functions,2, a_imports,1, a_exports,1},
    {"b.dll", &images[2], b_functions,2, nullptr,0, b_exports,1},
};
const uint32_t recomp_module_count = 3;
void recomp_resume_at(uint32_t) {}
}
namespace rt {
void log(const char* format, ...) {
    if(scenario!="thread-scheduling")return;
    char message[2048];va_list args;va_start(args,format);vsnprintf(message,sizeof message,format,args);va_end(args);
    std::lock_guard lock(diagnostic_mutex);diagnostics.emplace_back(message);
}
[[noreturn]] void fatal(const char* format, ...) {
    va_list args;va_start(args,format);vfprintf(stderr,format,args);va_end(args);std::abort();
}
}
int main(int argc,char** argv) {
    assert(argc==2);scenario=argv[1];fail_attach=scenario=="attach-failure";
    if(scenario=="thread-scheduling")setenv("WRC4_LOG_THREAD_SCHEDULING","1",1);
    char pattern[]="/tmp/wrc4-modules-XXXXXX";
    const char* temp=mkdtemp(pattern); assert(temp);
    const std::filesystem::path dir(temp);
    for(uint32_t i=0;i<3;++i) {
        auto bytes=pe(i);
        if(scenario=="malformed" && i==2)put32(bytes,0x98+224+12,image_size+1);
        hashes[i]=recomp::sha256_hex(bytes.data(),bytes.size());
        images[i]={hashes[i].c_str(),bases[i],image_size,bases[i]+(i?0x1010:0x1000),
                   bases[i]+0x1200,bases[i]+0x1204,bases[i]+0x1300,12,bases[i]+0x1100};
        std::ofstream output(dir/recomp_modules[i].name,std::ios::binary);
        output.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    }
    if(scenario=="disable-notifications") {
        images[2].tls_start=images[2].tls_end=images[2].tls_index=images[2].tls_zero_fill=images[2].tls_callbacks=0;
        assert(!rt::disable_thread_library_calls(0));
        assert(!rt::disable_thread_library_calls(bases[0]));
        assert(!rt::disable_thread_library_calls(bases[1]));
        assert(!rt::disable_thread_library_calls(0xDEADBEEF));
        const RecompImageInfo saved=images[1];
        images[1].tls_start=images[1].tls_end=images[1].tls_index=images[1].tls_zero_fill=0;
        assert(!rt::disable_thread_library_calls(bases[1])); // Callback-only TLS is still active TLS.
        images[1]=saved;
    }
    if(scenario=="hash")images[1].sha256="incorrect hash";
    if(scenario=="overlap")images[2].image_base=bases[1];
    assert(rt::mem_init());
    rt::set_import_resolver(host_resolver);
    if(scenario=="export-override")rt::set_guest_export_resolver(guest_override);
    std::string error;
    const bool loaded=rt::load_image((dir/"main.exe").string(),error);
    if(scenario=="hash" || scenario=="overlap" || scenario=="malformed") {
        assert(!loaded && !error.empty());
        // Validation must finish before any image is committed.
        for (uint32_t base : bases) assert(rt::vm_query(base).free);
        assert(error.find(scenario=="hash"?"SHA-256":scenario=="overlap"?"overlapping":"section extent")!=std::string::npos);
    } else {
        assert(loaded && error.empty());
        const auto imported=scenario=="export-override"?override_address:bases[1]+0x1010;
        assert(imported&&rd32(bases[0]+0x1400)==imported);
        assert(rd32(bases[0]+0x1404)==imported);
        assert(rt::lookup(rd32(bases[0]+0x1408))==host_fn);
        assert(rd32(bases[1]+0x1400)==bases[2]+0x1010);
        assert(rd32(bases[2]+0x1500)==bases[2]+0x1234);
        assert(rd32(bases[2]+0x1100)==bases[2]+0x1000);
        assert(rt::guest_module_handle("C:\\path\\A.DLL")==bases[1]);
        assert(rt::guest_module_export(bases[1],nullptr,7)==bases[1]+0x1010);
        assert(rt::guest_module_export(bases[1],"named",0)==bases[1]+0x1010);
        assert(rt::resolve_guest_module_export(bases[1],"named",0)==imported);
        assert(rt::resolve_guest_module_export(bases[1],nullptr,7)==imported);
        assert(rt::resolve_guest_module_export(bases[1],"absent",0)==0);
        assert(rt::resolve_guest_module_export(bases[2],"dependency",0)==bases[2]+0x1010);
        X86* cpu=rt::create_main_thread();
        const uint32_t vec=rd32(cpu->fs_base+0x2C);
        for(uint32_t i=0;i<3;++i) {
            main_blocks[i]=rd32(vec+i*4);
            if(scenario=="disable-notifications" && i==2){assert(!main_blocks[i]);continue;}
            assert(rd32(main_blocks[i])==0xABCD0000u+i);
            assert(rd32(main_blocks[i]+4)==0 && rd32(main_blocks[i]+12)==0);
        }
        const bool attached=rt::initialize_modules(cpu,error);
        assert(attached!=fail_attach);
        const std::vector<std::pair<uint32_t,uint32_t>> expected = scenario=="disable-notifications" ?
            std::vector<std::pair<uint32_t,uint32_t>>{{5,1},{2,1},{3,1},{0,1}} :
            std::vector<std::pair<uint32_t,uint32_t>>{{4,1},{5,1},{2,1},{3,1},{0,1}};
        if(fail_attach) {
            assert(!error.empty()); assert(events.size()==4);
        } else {
            assert(events==expected);
            assert(rt::initialize_modules(cpu,error));assert(events==expected);
            if(scenario=="disable-notifications") {
                std::vector<std::thread> callers;
                for(unsigned i=0;i<8;++i)callers.emplace_back([]{for(unsigned n=0;n<1000;++n)assert(rt::disable_thread_library_calls(bases[2]));});
                for(auto& caller:callers)caller.join();
            }
            for(uint32_t i=0;i<3;++i)if(main_blocks[i])wr32(main_blocks[i],0xDEADBEEF);
            std::promise<uint32_t> done;auto completed=done.get_future();
            const bool scheduling=scenario=="thread-scheduling";
            bool priority_testing=scenario=="thread-priority";
#if !defined(__APPLE__)
            if(priority_testing){
                assert(rt::set_thread_priority(rt::current_thread_id(),1)==50);
                priority_testing=false; // Unsupported backends must not claim native success.
            }
#endif
            int policy_before=0; sched_param priority_before{};
            assert(!pthread_getschedparam(pthread_self(),&policy_before,&priority_before));
#if defined(__APPLE__)
            qos_class_t qos_before=QOS_CLASS_UNSPECIFIED;int relative_before=0;
            assert(!pthread_get_qos_class_np(pthread_self(),&qos_before,&relative_before));
#endif
            if(priority_testing){
                int32_t accepted=99;
                for(int32_t value:{-15,-2,-1,0,1,2}){
                    assert(!rt::set_thread_priority(rt::current_thread_id(),value));
                    assert(!rt::get_thread_priority(rt::current_thread_id(),accepted)&&accepted==value);
#if defined(__APPLE__)
                    qos_class_t qos=QOS_CLASS_UNSPECIFIED;int relative=0;
                    assert(!pthread_get_qos_class_np(pthread_self(),&qos,&relative));
                    const qos_class_t expected=value>0?QOS_CLASS_USER_INITIATED:QOS_CLASS_DEFAULT;
                    const int expected_relative=value==-15?-7:value<0?value:value==1?-1:0;
                    assert(qos==expected&&relative==expected_relative);
#endif
                }
                assert(rt::set_thread_priority(rt::current_thread_id(),99)==87);
                assert(rt::set_thread_priority(rt::current_thread_id(),15)==50);
                assert(rt::set_thread_priority(rt::current_thread_id(),0x10000)==50);
                assert(rt::set_thread_priority(0xDEAD,0)==6);
                assert(rt::get_thread_priority(0xDEAD,accepted)==6);
                assert(!rt::set_thread_priority(rt::current_thread_id(),0));
#if defined(__APPLE__)
                // Restore the caller's genuine requested QoS, including any
                // ambient class chosen by the test runner, before proceeding.
                assert(!pthread_set_qos_class_self_np(qos_before,relative_before));
#endif
            }
            const auto child=rt::start_thread(bases[0]+0x1010,0,0,scheduling||priority_testing,[&](uint32_t code){done.set_value(code);});
            if(scheduling){
                assert(completed.wait_for(std::chrono::milliseconds(20))==std::future_status::timeout);
                rt::trace_thread_scheduling(child,"SetThreadPriority",1,0x12345678,0x1000);
                assert(rt::resume_thread(child)==1);
            }
            if(priority_testing){
                int32_t accepted=99;
                assert(!rt::set_thread_priority(child,1));
                assert(!rt::get_thread_priority(child,accepted)&&accepted==1);
                assert(rt::resume_thread(child)==1);
                priority_started.get_future().get();
                assert(!rt::set_thread_priority(child,2));
                assert(!rt::get_thread_priority(child,accepted)&&accepted==2);
                priority_continue.set_value();
            }
            assert(completed.get()==42);
            if(priority_testing){
                int32_t accepted=99;
                for(unsigned i=0;i<100&&rt::get_thread_priority(child,accepted)==0;++i)
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                assert(rt::get_thread_priority(child,accepted)==6);
                assert(rt::set_thread_priority(child,0)==6);
            }
            if(scheduling){
                rt::trace_thread_scheduling(rt::current_thread_id(),"SetThreadPriority",2,0x12345679,0xFFFFFFFE);
                rt::trace_thread_scheduling(0xDEAD,"GetThreadPriority",INT32_MIN,0,0xBAD);
                int policy_after=0;sched_param priority_after{};
                assert(!pthread_getschedparam(pthread_self(),&policy_after,&priority_after));
                assert(policy_before==policy_after&&priority_before.sched_priority==priority_after.sched_priority);
#if defined(__APPLE__)
                qos_class_t qos_after=QOS_CLASS_UNSPECIFIED;int relative_after=0;
                assert(!pthread_get_qos_class_np(pthread_self(),&qos_after,&relative_after));
                assert(qos_before==qos_after&&relative_before==relative_after);
#endif
                bool main=false,entry=false,gate=false,request=false,unknown=false;
                {std::lock_guard lock(diagnostic_mutex);
                    for(const auto& line:diagnostics){
                        main|=line.find("event=main-entry")!=std::string::npos;
                        entry|=line.find("event=worker-entry")!=std::string::npos;
                        gate|=line.find("event=after-suspended")!=std::string::npos&&line.find("last_requested_win=1")!=std::string::npos;
                        request|=line.find("caller=12345678 handle=00001000")!=std::string::npos;
                        unknown|=line.find("target=unknown")!=std::string::npos;
                    }
                }
                assert(main&&entry&&gate&&request&&unknown);
                for(unsigned i=0;i<300;++i)rt::trace_thread_scheduling(0,"GetThreadPriority",INT32_MIN);
                // Saturated priority polling cannot hide a later entry, and
                // request bookkeeping continues without more native queries.
                rt::trace_thread_scheduling(rt::current_thread_id(),"SetThreadPriority",-1);
                rt::trace_thread_scheduling(rt::current_thread_id(),"worker-entry",INT32_MIN);
                {std::lock_guard lock(diagnostic_mutex);assert(std::count_if(diagnostics.begin(),diagnostics.end(),
                    [](const std::string& line){return line.find("thread scheduling:")==0;})==133);
                    assert(diagnostics.back().find("last_requested_win=-1")!=std::string::npos);}
            }
            const std::vector<std::pair<uint32_t,uint32_t>> notifications = scenario=="disable-notifications" ?
                std::vector<std::pair<uint32_t,uint32_t>>{{2,2},{3,2},{0,2},{0,3},{2,3},{3,3}} :
                std::vector<std::pair<uint32_t,uint32_t>>{{4,2},{5,2},{2,2},{3,2},{0,2},{0,3},{2,3},{3,3},{4,3},{5,3}};
            assert(events.size()==expected.size()+notifications.size());
            assert(std::equal(notifications.begin(),notifications.end(),events.begin()+expected.size()));
            if(scenario=="thread-priority") {
                std::thread foreign_priority([] {
#if defined(__APPLE__)
                    qos_class_t original=QOS_CLASS_UNSPECIFIED;int original_relative=0;
                    assert(!pthread_get_qos_class_np(pthread_self(),&original,&original_relative));
                    // Model a high-priority host callback role. Guest NORMAL or
                    // HIGHEST must not demote it to DEFAULT/USER_INITIATED.
                    assert(!pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE,0));
                    int policy_before=0;sched_param priority_before{};
                    assert(!pthread_getschedparam(pthread_self(),&policy_before,&priority_before));
#endif
                    assert(!rt::current_cpu());rt::attach_foreign_thread();
                    const uint32_t id=rt::current_thread_id();int32_t accepted=99;
                    assert(!rt::get_thread_priority(id,accepted)&&accepted==0);
                    for(int32_t request:{0,1,2,-1,-2,-15}) {
                        assert(rt::set_thread_priority(id,request)==50);
                        assert(!rt::get_thread_priority(id,accepted)&&accepted==0);
                    }
                    rt::apply_pending_thread_priority();
#if defined(__APPLE__)
                    qos_class_t after=QOS_CLASS_UNSPECIFIED;int relative=0;
                    assert(!pthread_get_qos_class_np(pthread_self(),&after,&relative));
                    assert(after==QOS_CLASS_USER_INTERACTIVE&&relative==0);
                    int policy_after=0;sched_param priority_after{};
                    assert(!pthread_getschedparam(pthread_self(),&policy_after,&priority_after));
                    assert(policy_before==policy_after&&priority_before.sched_priority==priority_after.sched_priority);
#endif
                    rt::detach_foreign_thread();
                    assert(rt::get_thread_priority(id,accepted)==6);
#if defined(__APPLE__)
                    assert(!pthread_set_qos_class_self_np(original,original_relative));
#endif
                });
                foreign_priority.join();
            }
            if(scenario=="foreign-thread") {
                assert(rt::attach_foreign_thread()==cpu);
                rt::detach_foreign_thread();assert(rt::current_cpu()==cpu);
                const size_t before=events.size();
                std::thread foreign([] {
                    assert(!rt::current_cpu());
                    for(unsigned pass=0;pass<2;++pass) {
                        X86* adopted=rt::attach_foreign_thread();assert(adopted);
                        const uint32_t teb=adopted->fs_base,stack=rd32(teb+8),tls=rd32(teb+0x2C);
                        uint32_t blocks[3];for(unsigned i=0;i<3;++i)blocks[i]=rd32(tls+i*4);
                        assert(rt::current_cpu()==adopted && rt::current_teb()==teb);
                        assert(rt::current_thread_id()==rd32(teb+0x24));
                        assert(rt::attach_foreign_thread()==adopted);
                        assert(rt::resume_thread(rt::current_thread_id())==-1);
                        assert(rt::invoke(adopted,bases[0]+0x1010,{0},true)==42);
                        rt::detach_foreign_thread();assert(!rt::current_cpu() && !rt::current_teb() && !rt::current_thread_id());
                        assert(rt::vm_query(teb).free && rt::vm_query(stack).free && !rt::heap_size(tls));
                        for(auto block:blocks)assert(!rt::heap_size(block));
                        rt::detach_foreign_thread();
                    }
                });
                foreign.join();
                assert(rt::current_cpu()==cpu && events.size()==before+notifications.size()*2);
                for(unsigned pass=0;pass<2;++pass)assert(std::equal(notifications.begin(),notifications.end(),events.begin()+before+pass*notifications.size()));
                for(auto block:main_blocks)assert(rd32(block)==0xDEADBEEF);
            }
        }
    }
    std::filesystem::remove_all(dir);
    std::printf("PASS: synthetic module %s\n",scenario.c_str());
}
