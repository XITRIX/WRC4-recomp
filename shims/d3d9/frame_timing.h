#pragma once

#include "../vfs.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <map>
#include <mutex>
#include <utility>

// Optional CPU-side presentation telemetry. It measures intervals between
// application Presents and time spent inside the native Present call, rather
// than claiming to measure GPU completion or display scanout. Capture runs
// should be assessed separately because backbuffer readbacks serialize work.
class PresentTiming {
    using Clock = std::chrono::steady_clock;
    FILE* file_ = nullptr;
    Clock::time_point origin_{};
    std::mutex mutex_;
    std::map<std::pair<uint32_t,uint32_t>,Clock::time_point> previous_;
    uint64_t frame_ = 0;
public:
    struct Token {Clock::time_point start{};double interval_ms=0;uint32_t device=0,thread=0;bool enabled=false;};
    PresentTiming() {
        if (!std::getenv("WRC4_FRAME_TIMES")) return;
        const auto path = vfs::data_dir() + "/frame-times.csv";
        if (!vfs::writable_host_path(path)) return;
        file_ = std::fopen(path.c_str(), "w");
        if (file_) {
            origin_=Clock::now();
            std::fputs("frame,time_s,interval_ms,present_ms,hresult,device,thread\n", file_);
            std::fflush(file_);
        }
    }
    ~PresentTiming() { if (file_) std::fclose(file_); }
    Token begin(uint32_t device,uint32_t thread) {
        if(!file_)return {};
        std::lock_guard lock(mutex_);Token token;token.start=Clock::now();token.device=device;token.thread=thread;token.enabled=true;
        auto [previous,inserted]=previous_.try_emplace({device,thread},token.start);
        if(!inserted){token.interval_ms=std::chrono::duration<double,std::milli>(token.start-previous->second).count();previous->second=token.start;}
        return token;
    }
    void end(const Token& token,unsigned result) {
        if (!token.enabled) return;
        const auto end = Clock::now();
        std::lock_guard lock(mutex_);
        const auto ms = [](auto d) { return std::chrono::duration<double, std::milli>(d).count(); };
        std::fprintf(file_, "%llu,%.6f,%.6f,%.6f,%08X,0x%08X,%u\n", static_cast<unsigned long long>(++frame_), ms(token.start-origin_)/1000,
                     token.interval_ms,ms(end-token.start),result,token.device,token.thread);
        // Bounded runs terminate the process; retain samples without a flush
        // syscall in every frame of the measured workload.
        if (frame_ % 120 == 0) std::fflush(file_);
    }
};
