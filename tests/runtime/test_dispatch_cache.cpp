// Links the real dispatcher; no substitute cache implementation.
#include "recomp/host.h"
#include <array>
#include <atomic>
#include <barrier>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

void first(X86*) {}
void second(X86*) {}
namespace {
constexpr uint32_t guest_function = 0x11000000;
constexpr uint32_t colliding_thunk = rt::kThunkBase + 0x1230;
}

extern "C" {
uint8_t* recomp_mem = nullptr;
const RecompFnEntry recomp_fn_table[] = {
    {guest_function, first},
#if defined(TEST_THUNK_MODULE_OVERLAP)
    {colliding_thunk, first},
#endif
};
const uint32_t recomp_fn_count = sizeof recomp_fn_table / sizeof recomp_fn_table[0];
const RecompModule recomp_modules[] = {{"test", nullptr, recomp_fn_table, recomp_fn_count, nullptr, 0, nullptr, 0}};
const uint32_t recomp_module_count = 1;
void recomp_resume_at(uint32_t) {}
}
namespace rt {
void log(const char*, ...) {}
[[noreturn]] void fatal(const char*, ...) { std::abort(); }
}
namespace {
void check_dispatch_cache() {
    // Collide in both the former shared65536-slot and new4096-slot hashes.
    const uint32_t a = 0x1000;
    const auto bucket = [](uint32_t k) { return (k * 0x9E3779B1u) >> 16; };
    uint32_t b = a + 1;
    while (bucket(b) != bucket(a)) ++b;
    rt::register_thunk(a, first); rt::register_thunk(b, second);
    std::atomic<unsigned> wrong{0};
    std::barrier ready(8);
    std::vector<std::thread> threads;
    for (unsigned t = 0; t < 8; ++t) threads.emplace_back([&, t] {
        ready.arrive_and_wait();
        for (unsigned i = 0; i < 500000; ++i) {
            const bool which = (i + t) & 1;
            if (rt::lookup(which ? a : b) != (which ? first : second)) ++wrong;
        }
    });
    for (auto& t : threads) t.join();
    if (wrong) std::fprintf(stderr,"Wrong function lookups: %u\n",wrong.load());
    assert(wrong == 0);
    // A different thread must retire an already hot mapping after registration.
    std::barrier sync(2);
    std::thread reader([&] {
        assert(rt::lookup(a) == first);
        sync.arrive_and_wait(); sync.arrive_and_wait();
        assert(rt::lookup(a) == second);
        assert(rt::lookup(b) == second);
        assert(rt::lookup(0x12345678) == nullptr);
    });
    sync.arrive_and_wait(); rt::register_thunk(a, second); sync.arrive_and_wait();
    reader.join();
    std::puts("PASS: 4 million colliding lookups and cross-thread invalidation");
}

void check_reserved_thunks() {
    assert(rt::lookup(guest_function) == first);
    rt::register_thunk(guest_function, second);
    assert(rt::lookup(guest_function) == first);

    // Include both ends of the reserved window, a hole and an unaligned
    // address. The latter must use the legacy map even with the index enabled.
    const uint32_t edge = UINT32_MAX & ~15u;
    const uint32_t hole = rt::kThunkBase + 16;
    const uint32_t unaligned = rt::kThunkBase + 15;
    assert(!rt::lookup(hole));
    rt::register_thunk(rt::kThunkBase, first);
    rt::register_thunk(edge, second);
    rt::register_thunk(unaligned, first);
    assert(rt::lookup(rt::kThunkBase) == first);
    assert(rt::lookup(edge) == second);
    assert(rt::lookup(unaligned) == first);
    assert(!rt::lookup(hole));
    rt::register_thunk(hole, second);
    assert(rt::lookup(hole) == second);
    rt::register_thunk(colliding_thunk, second);
#if defined(TEST_THUNK_MODULE_OVERLAP)
    assert(rt::lookup(colliding_thunk) == first);
#else
    assert(rt::lookup(colliding_thunk) == second);
#endif

    std::barrier phase(2);
    std::thread reader([&] {
        for (auto fn : {first, second, static_cast<recomp_fn>(nullptr), first}) {
            phase.arrive_and_wait();
            assert(rt::lookup(edge) == fn);
            phase.arrive_and_wait();
        }
    });
    for (auto fn : {first, second, static_cast<recomp_fn>(nullptr), first}) {
        rt::register_thunk(edge, fn);
        phase.arrive_and_wait();
        phase.arrive_and_wait();
    }
    reader.join();
    const uint32_t allocated = rt::alloc_thunk(second);
    assert(allocated >= rt::kThunkBase && allocated % 16 == 0);
    assert(rt::lookup(allocated) == second);
    std::puts("PASS: reserved, unaligned and missing slots, guest precedence and concurrent replacement");
}

void benchmark_lookup() {
    constexpr unsigned size = 1024;
    constexpr unsigned iterations = 4'000'000;
    std::array<uint32_t, size> thunks{};
    std::array<uint32_t, size> mixed{};
    for (unsigned i = 0; i < size; ++i) {
        // Mimic contiguous import and COM bridge thunk ranges.
        const uint32_t addr = rt::kThunkBase + (i % 2 ? 0xc0000 : 0x80000) + 16 * i;
        rt::register_thunk(addr, i % 2 ? first : second);
        thunks[i] = addr;
        mixed[i] = i % 2 ? addr : guest_function;
    }
    for (const auto* workload : {&thunks, &mixed}) {
        for (auto addr : *workload) assert(rt::lookup(addr));
        uintptr_t checksum = 0;
        const auto begin = std::chrono::steady_clock::now();
        for (unsigned i = 0; i < iterations; ++i)
            checksum += reinterpret_cast<uintptr_t>(rt::lookup((*workload)[(i * 137) & (size - 1)]));
        const auto elapsed = std::chrono::duration<double, std::nano>(
            std::chrono::steady_clock::now() - begin).count();
        assert(checksum);
        std::printf("%.3f\n", elapsed / iterations);
    }
}
}

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--bench") == 0) {
        benchmark_lookup();
        return 0;
    }
    check_dispatch_cache();
    check_reserved_thunks();
}
