// Guest threads: each host thread owns an X86 context, a guest stack, a TEB
// and a copy of the image's static TLS block.
#include <pthread.h>
#include <cstdio>
#include <cstdlib>
#include <cerrno>
#include <setjmp.h>
#if defined(__APPLE__)
#include <pthread/qos.h>
#include <mach/mach.h>
#include <mach/thread_info.h>
#endif

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <unordered_map>

#include "recomp/host.h"
#include "recomp/thread_scheduling.h"
#include "recomp/thread_priority.h"

#if defined(__SWITCH__)
namespace platform {[[noreturn]] void exit_process(uint32_t code);}
#endif

namespace rt {

struct Thread {
    X86 cpu{};
    uint32_t id = 0;
    uint32_t teb = 0, stack_base = 0, stack_size = 0;
    uint32_t entry = 0, param = 0;
    pthread_t host{};
    std::function<void(uint32_t)> on_exit;
    // CREATE_SUSPENDED gate.
    std::mutex gate_mu;
    std::condition_variable gate_cv;
    int suspend_count = 0;
    bool initially_suspended = false;
    jmp_buf exit_jmp;
    uint32_t exit_code = 0;
    bool foreign = false;
    bool detaching = false;
    // Diagnostic-only fields, protected by g_mu. Finishing is published before
    // native exit so a reader cannot query a dead/recycled pthread handle.
    bool native_finished = false;
    int32_t diagnostic_requested_priority = INT32_MIN;
    int32_t accepted_priority = 0, applied_priority = 0;
    bool priority_requested = false;
    uint32_t priority_error = 0;
    std::atomic<int32_t> pending_priority{INT32_MIN};
};

namespace {

constexpr uint32_t kTebSize = 0x1000;
// Guest call depth maps onto the host stack. Horizon commits a thread's whole
// stack up front (from the heap), so guest threads get less there.
#if defined(__SWITCH__)
constexpr size_t kHostStack = 16u << 20;
#else
constexpr size_t kHostStack = 64u << 20;
#endif

thread_local Thread* t_cur = nullptr;
std::atomic<uint32_t> g_next_id{0x100};
uint32_t g_peb = 0;
std::once_flag g_peb_once;
std::mutex g_mu;
std::unordered_map<uint32_t, Thread*> g_threads;

void init_peb() {
    std::call_once(g_peb_once, [] {
        g_peb = vm_alloc(0, kPage, true);
        if (!g_peb) fatal("cannot allocate guest PEB");
        wr32(g_peb + 0x08, recomp_image_info.image_base);  // ImageBaseAddress
    });
}

Thread* make_thread(uint32_t stack_size, bool foreign = false) {
    init_peb();
    auto* t = new Thread;
    t->foreign = foreign;
    t->id = g_next_id += 4;
    t->stack_size = stack_size ? (stack_size + 0xFFFF) & ~0xFFFFu : 1u << 20;
    if (t->stack_size < (256u << 10)) t->stack_size = 256u << 10;
    t->stack_base = vm_alloc(0, t->stack_size, true);
    t->teb = vm_alloc(0, kTebSize, true);
    if (!t->stack_base || !t->teb) fatal("cannot allocate thread stack/TEB");
    const uint32_t top = t->stack_base + t->stack_size;
    wr32(t->teb + 0x00, 0xFFFFFFFF);    // SEH chain end
    wr32(t->teb + 0x04, top);           // StackBase
    wr32(t->teb + 0x08, t->stack_base); // StackLimit
    wr32(t->teb + 0x18, t->teb);        // Self
    wr32(t->teb + 0x20, 0x10);          // ClientId.UniqueProcess
    wr32(t->teb + 0x24, t->id);         // ClientId.UniqueThread
    wr32(t->teb + 0x30, g_peb);

    // One stable static TLS index per registered module, shared by every thread.
    const uint32_t tls_count = std::max<uint32_t>(64, recomp_module_count);
    const uint32_t vec = heap_alloc(tls_count * 4, true);
    if (!vec) fatal("cannot allocate static TLS vector");
    wr32(t->teb + 0x2C, vec);
    for (uint32_t i = 0; i < recomp_module_count; ++i) {
        const RecompImageInfo& ii = *recomp_modules[i].image;
        if (ii.tls_end > ii.tls_start || ii.tls_zero_fill) {
            const uint64_t size = uint64_t(ii.tls_end) - ii.tls_start + ii.tls_zero_fill;
            if (size > UINT32_MAX - 16) fatal("static TLS block too large");
            const uint32_t block = heap_alloc(uint32_t(size) + 16, true);
            if (!block) fatal("cannot allocate static TLS block");
            std::memcpy(host_ptr(block), host_ptr(ii.tls_start), ii.tls_end - ii.tls_start);
            wr32(vec + 4 * i, block);
        }
    }

    X86& c = t->cpu;
    c.esp = (top - 64) & ~15u;
    c.fs_base = t->teb;
    c.fcw = 0x027F;   // Windows default: 53-bit precision, exceptions masked
    c.ftag = 0xFFFF;
    c.mxcsr = 0x1F80;
    c.host = t;
    std::lock_guard lk(g_mu);
    g_threads[t->id] = t;
    return t;
}

void* thread_main(void* arg) {
    auto* t = static_cast<Thread*>(arg);
    t_cur = t;
#if defined(__SWITCH__)
    profile_register_thread(t->entry, t->id);
#endif
    {
        // Named by guest entry point, for profilers and debuggers.
        char name[32];
        std::snprintf(name, sizeof name, "guest %08X", t->entry);
#if defined(__APPLE__)
        pthread_setname_np(name);
#elif defined(__SWITCH__)
        (void)name;  // newlib only declares pthread_setname_np for _GNU_SOURCE; not worth it here
#else
        pthread_setname_np(pthread_self(), name);
#endif
    }
    apply_pending_thread_priority();
    trace_thread_scheduling(t->id, "worker-entry", INT32_MIN);
    {
        std::unique_lock lk(t->gate_mu);
        t->gate_cv.wait(lk, [&] { return t->suspend_count <= 0; });
    }
    // Resume may beat this thread to its gate. Always apply after the gate,
    // including that race, before executing any DLL callback or guest entry.
    apply_pending_thread_priority();
    if(t->initially_suspended)trace_thread_scheduling(t->id,"after-suspended",INT32_MIN);
    if (setjmp(t->exit_jmp) == 0) {
        notify_modules(&t->cpu, 2);
        t->exit_code = invoke(&t->cpu, t->entry, {t->param}, true);
    }
    notify_modules(&t->cpu, 3);
    if (t->on_exit) t->on_exit(t->exit_code);
#if defined(__SWITCH__)
    profile_unregister_thread();
#endif
    { std::lock_guard lk(g_mu); t->native_finished = true; }
    return nullptr;
}

}  // namespace

X86* current_cpu() { return t_cur ? &t_cur->cpu : nullptr; }
Thread* current_thread() { return t_cur; }
uint32_t current_thread_id() { return t_cur ? t_cur->id : 0; }
uint32_t current_teb() { return t_cur ? t_cur->teb : 0; }

X86* create_main_thread() {
    Thread* t = make_thread(recomp_image_info.image_size ? (2u << 20) : (1u << 20));
    t_cur = t;
    t->host = pthread_self();
    trace_thread_scheduling(t->id, "main-entry", INT32_MIN);
#if defined(__SWITCH__)
    profile_register_thread(recomp_image_info.entry, t->id);
#endif
    return &t->cpu;
}

X86* attach_foreign_thread() {
    if (t_cur) return &t_cur->cpu;
    Thread* t = make_thread(1u << 20, true);
    t->host = pthread_self();
    t_cur = t;
#if defined(__SWITCH__)
    profile_register_thread(0, t->id);
#endif
    notify_modules(&t->cpu, 2);
    return &t->cpu;
}

void detach_foreign_thread() {
    Thread* t = t_cur;
    if (!t || !t->foreign || t->detaching) return;
    t->detaching = true;
    notify_modules(&t->cpu, 3);
#if defined(__SWITCH__)
    profile_unregister_thread();
#endif
    {
        std::lock_guard lk(g_mu);
        g_threads.erase(t->id);
    }
    const uint32_t vec = rd32(t->teb + 0x2C);
    for (uint32_t i = 0; i < recomp_module_count; ++i) heap_free(rd32(vec + i * 4));
    heap_free(vec);
    vm_free(t->teb, 0, true);
    vm_free(t->stack_base, 0, true);
    t_cur = nullptr;
    delete t;
}

uint32_t start_thread(uint32_t entry, uint32_t param, uint32_t stack_size, bool suspended,
                      std::function<void(uint32_t)> on_exit) {
    Thread* t = make_thread(stack_size);
    t->entry = entry;
    t->param = param;
    t->on_exit = std::move(on_exit);
    t->suspend_count = suspended ? 1 : 0;
    t->initially_suspended = suspended;
#if defined(__APPLE__)
    // Win32 creates a thread at NORMAL priority regardless of its creator's
    // priority. An explicit request before entry replaces this initial value.
    t->pending_priority.store(0,std::memory_order_relaxed);
#endif
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, kHostStack);
    if (pthread_create(&t->host, &attr, thread_main, t) != 0) fatal("pthread_create failed");
    pthread_attr_destroy(&attr);
    return t->id;
}

int resume_thread(uint32_t id) {
    Thread* t;
    {
        std::lock_guard lk(g_mu);
        auto it = g_threads.find(id);
        if (it == g_threads.end() || it->second->foreign) return -1;
        t = it->second;
    }
    std::lock_guard lk(t->gate_mu);
    const int prev = t->suspend_count;
    if (t->suspend_count > 0 && --t->suspend_count == 0) t->gate_cv.notify_all();
    return prev;
}

namespace {
// Windows priorities are relative scheduling roles, not Darwin scheduler
// numbers. Use public QoS requests only; never legacy priority zero or realtime.
uint32_t validate_priority(int32_t priority) {
    switch (priority) {
        case -15: case -2: case -1: case 0: case 1: case 2: return 0;
        case 15: case 0x10000: case 0x20000: return 50; // Not supported.
        default: return 87; // Invalid parameter.
    }
}

uint32_t apply_native_priority(int32_t priority) {
#if defined(__APPLE__)
    qos_class_t qos=QOS_CLASS_DEFAULT;
    int relative=0;
    switch(priority) {
        // THREAD_PRIORITY_* lowers CPU scheduling priority, not resource/I/O
        // service. Keep negative hints in DEFAULT: BACKGROUND would also
        // throttle a resource loader's I/O. These relative biases approximate
        // normal-process Windows base priorities 8/7/6/1; they do not equate
        // the two schedulers. Explicit Windows background mode is unsupported.
        case -15: relative=-7; break;
        case -2: relative=-2; break;
        case -1: relative=-1; break;
        case 1: qos=QOS_CLASS_USER_INITIATED; relative=-1; break;
        case 2: qos=QOS_CLASS_USER_INITIATED; break;
        default: break;
    }
    return pthread_set_qos_class_self_np(qos,relative)==0?0:50;
#else
    (void)priority;
    return 50; // No native backend implemented for this platform.
#endif
}
}

uint32_t set_thread_priority(uint32_t id,int32_t priority) {
    std::lock_guard lk(g_mu);
    const auto it=g_threads.find(id);
    if(it==g_threads.end()||it->second->native_finished)return 6;
    Thread* t=it->second;
    const uint32_t validation=validate_priority(priority);
    if(validation)return validation;
#if !defined(__APPLE__)
    return 50;
#else
    // An adopted SDL/CoreAudio/library callback is still a host-managed thread.
    // Guest NORMAL/restoration and positive hints must not replace its existing
    // QoS or realtime role. We have no supported role-preserving native backend
    // for those callbacks, so reject the mutation instead of claiming success.
    if(t->foreign)return 50;
    if(t==t_cur) {
        const uint32_t error=apply_native_priority(priority);
        if(error)return error;
        t->accepted_priority=t->applied_priority=priority;
        t->priority_requested=true;
        t->priority_error=0;
        t->pending_priority.store(INT32_MIN,std::memory_order_release);
    } else {
        // Runtime threads never opt out of QoS via legacy sched APIs. Applying
        // on the target itself avoids unsupported cross-thread QoS mutation.
        t->accepted_priority=priority;
        t->priority_requested=true;
        t->priority_error=0;
        t->pending_priority.store(priority,std::memory_order_release);
    }
    return 0;
#endif
}

uint32_t get_thread_priority(uint32_t id,int32_t& priority) {
    std::lock_guard lk(g_mu);
    const auto it=g_threads.find(id);
    if(it==g_threads.end()||it->second->native_finished)return 6;
    if(it->second->priority_error)return it->second->priority_error;
    priority=it->second->accepted_priority;
    return 0;
}

void apply_pending_thread_priority() {
    Thread* t=t_cur;
    if(!t||t->pending_priority.load(std::memory_order_acquire)==INT32_MIN)return;
    int32_t requested=INT32_MIN;
    uint32_t error=0;
    bool explicit_request=false;
    {
        std::lock_guard lk(g_mu);
        requested=t->pending_priority.exchange(INT32_MIN,std::memory_order_acq_rel);
        if(requested==INT32_MIN||t->native_finished)return;
        explicit_request=t->priority_requested;
        error=apply_native_priority(requested);
        t->priority_error=error;
        if(!error)t->applied_priority=requested;
        else t->accepted_priority=t->applied_priority;
    }
    if(error)log("thread priority: guest=%u entry=%08X request=%d deferred native application failed (%u)",t->id,t->entry,requested,error);
    if(explicit_request||error)trace_thread_scheduling(t->id,error?"priority-failed":"priority-applied",INT32_MIN);
}

void trace_thread_scheduling(uint32_t id, const char* event, int32_t requested,
                             uint32_t caller, uint32_t handle) {
    static const bool enabled = [] {
        const char* value = std::getenv("WRC4_LOG_THREAD_SCHEDULING");
        return value && std::strcmp(value, "1") == 0;
    }();
    if (!enabled) return;
    // Priority polling must not consume the entry budget before a later stage
    // creates its critical workers. Continue remembering requests after the
    // API log budget is exhausted, without further native scheduler queries.
    const bool api = std::strcmp(event, "SetThreadPriority") == 0 ||
                     std::strcmp(event, "GetThreadPriority") == 0;
    static std::atomic<uint32_t> api_lines{0}, entry_lines{0};
    const uint32_t line = (api ? api_lines : entry_lines).fetch_add(1);
    const bool emit = line < 128;
    if (line == 128) log("thread scheduling: %s diagnostic limit reached (128 events)", api ? "API" : "entry");
    if (!emit && requested == INT32_MIN) return;
    // Keep lookup, liveness and the read-only native query in one lifetime
    // critical section. Foreign detach and normal worker completion also hold
    // g_mu before invalidating the corresponding native-thread record.
    std::lock_guard lk(g_mu);
    const auto found = g_threads.find(id);
    Thread* t = found == g_threads.end() ? nullptr : found->second;
    if (!emit) {
        if (t && !t->native_finished) t->diagnostic_requested_priority = requested;
        return;
    }
    if (!t || t->native_finished) {
        log("thread scheduling: event=%s caller=%08X handle=%08X guest=%u requested_win=%d target=%s",
            event, caller, handle, id, requested, t ? "finished" : "unknown");
        return;
    }
    if (requested != INT32_MIN) t->diagnostic_requested_priority = requested;
    const pthread_t host = t == t_cur ? pthread_self() : t->host;
    if (!host) {
        log("thread scheduling: event=%s caller=%08X handle=%08X guest=%u requested_win=%d target=not-published",
            event, caller, handle, id, requested);
        return;
    }
    int policy = -1;
    sched_param scheduling{};
#if defined(__SWITCH__)
    // libnx/libounce expose thread creation attributes, not the POSIX query.
    // Keep this diagnostic explicitly unavailable without changing requests.
    const int scheduling_error = ENOTSUP;
#else
    const int scheduling_error = pthread_getschedparam(host, &policy, &scheduling);
#endif
    const uint32_t entry = t->entry ? t->entry : (t->foreign ? 0 : recomp_image_info.entry);
#if defined(__APPLE__)
    qos_class_t qos = QOS_CLASS_UNSPECIFIED;
    int relative = 0;
    const int qos_error = pthread_get_qos_class_np(host, &qos, &relative);
    const char* qos_name = "UNSPECIFIED";
    switch (qos) {
        case QOS_CLASS_USER_INTERACTIVE: qos_name = "USER_INTERACTIVE"; break;
        case QOS_CLASS_USER_INITIATED: qos_name = "USER_INITIATED"; break;
        case QOS_CLASS_DEFAULT: qos_name = "DEFAULT"; break;
        case QOS_CLASS_UTILITY: qos_name = "UTILITY"; break;
        case QOS_CLASS_BACKGROUND: qos_name = "BACKGROUND"; break;
        default: break;
    }
    uint64_t native_id = 0;
    const int id_error = pthread_threadid_np(host, &native_id);
    thread_extended_info_data_t info{};
    mach_msg_type_number_t count = THREAD_EXTENDED_INFO_COUNT;
    const mach_port_t port = pthread_mach_thread_np(host);
    const kern_return_t info_error = port ? thread_info(port, THREAD_EXTENDED_INFO,
        reinterpret_cast<thread_info_t>(&info), &count) : KERN_INVALID_ARGUMENT;
    // pthread_get_qos_class_np reports requested QoS, not proof of an effective
    // override/boost. THREAD_EXTENDED_INFO supplies the observed priority.
    log("thread scheduling: event=%s caller=%08X handle=%08X guest=%u entry=%08X requested_win=%d last_requested_win=%d native=%llu requested_qos=%s(%u) relative=%d qos_error=%d policy=%d sched_priority=%d sched_error=%d observed_current_priority=%d observed_base_priority=%d info_error=%d id_error=%d accepted_win=%d pending_win=%d priority_error=%u",
        event, caller, handle, id, entry, requested, t->diagnostic_requested_priority,
        static_cast<unsigned long long>(native_id), qos_name, unsigned(qos), relative, qos_error,
        policy, scheduling_error ? -1 : scheduling.sched_priority, scheduling_error,
        info_error ? -1 : info.pth_curpri, info_error ? -1 : info.pth_priority, info_error, id_error,
        t->accepted_priority,t->pending_priority.load(std::memory_order_acquire),t->priority_error);
#else
    log("thread scheduling: event=%s caller=%08X handle=%08X guest=%u entry=%08X requested_win=%d last_requested_win=%d requested_qos=unavailable policy=%d sched_priority=%d sched_error=%d",
        event, caller, handle, id, entry, requested, t->diagnostic_requested_priority,
        policy, scheduling_error ? -1 : scheduling.sched_priority, scheduling_error);
#endif
}

void exit_current_thread(uint32_t code) {
    Thread* t = t_cur;
    if (t && t->foreign) fatal("ExitThread from a native callback is unsupported (code %u)", code);
    if (!t || !t->entry) {
        log("ExitThread on main thread: exiting process with %u", code);
#if defined(__SWITCH__)
        platform::exit_process(code);
#else
        std::exit(int(code));
#endif
    }
    t->exit_code = code;
    longjmp(t->exit_jmp, 1);
}

}  // namespace rt
