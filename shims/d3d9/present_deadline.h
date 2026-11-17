#pragma once
#include <chrono>

namespace shim {

// One application Present stream, owned by its submitting thread (or protected
// by the caller). This schedules host submissions; it does not modify a guest
// clock, replay a frame, or guarantee display scanout timing. Disable the DXVK
// internal frame-rate limit when using it, to avoid two independent limiters.
class PresentDeadline {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;
    using Duration = Clock::duration;

    explicit PresentDeadline(Duration interval = Duration::zero()) { set_interval(interval); }

    // Zero/negative is an explicit opt-out. Changing rate or resuming a paused
    // stream starts a fresh schedule; the first submission is never delayed.
    void set_interval(Duration interval) {
        interval_ = interval > Duration::zero() ? interval : Duration::zero();
        reset();
    }
    void reset() { started_ = false; }
    bool enabled() const { return interval_ > Duration::zero(); }

    TimePoint deadline(TimePoint now) const {
        if (!enabled() || !started_) return now;
        const auto next = last_submission_ + interval_;
        return next > now ? next : now;
    }

    // Call immediately before the actual native Present, after any wait. Anchor
    // to the actual release time, including late wakes/CPU or GPU overruns:
    // a missed deadline must never generate a short catch-up frame afterwards.
    void submitted(TimePoint now) {
        last_submission_ = now;
        started_ = enabled();
    }

    // Callbacks keep scheduling deterministic in tests and leave the platform's
    // sleeping primitive with its owner. Recheck early wakes, without spinning
    // on purpose or assuming that sleep_until reached its requested deadline.
    template<class Now, class SleepUntil>
    TimePoint pace(Now now, SleepUntil sleep_until) {
        auto actual = now();
        const auto target = deadline(actual);
        while (actual < target) {
            sleep_until(target);
            actual = now();
        }
        submitted(actual);
        return actual;
    }

private:
    Duration interval_{};
    TimePoint last_submission_{};
    bool started_ = false;
};

} // namespace shim
