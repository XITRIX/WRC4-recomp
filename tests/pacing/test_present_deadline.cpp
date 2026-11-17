#include "shims/d3d9/present_deadline.h"
#include <cstdlib>
#include <iostream>

using namespace std::chrono_literals;
using Pacer = shim::PresentDeadline;
static void require(bool condition) {
    if (!condition) { std::cerr << "Present deadline assertion failed\n"; std::abort(); }
}

int main() {
    const auto period = std::chrono::duration_cast<Pacer::Duration>(std::chrono::duration<double>(1.0 / 60.0));
    Pacer pacer(period);
    Pacer::TimePoint now{};
    unsigned sleeps = 0;
    auto clock = [&] { return now; };
    auto sleep = [&](auto target) { require(target > now); ++sleeps; now = target; };

    require(pacer.pace(clock, sleep) == now && sleeps == 0);
    auto previous = now;
    // Vary CPU work. Every normal submission is evenly spaced, and querying
    // deadlines repeatedly before waiting cannot advance the schedule.
    for (unsigned frame = 0; frame < 6000; ++frame) {
        now += std::chrono::microseconds(frame % 12000);
        const auto target = pacer.deadline(now);
        require(pacer.deadline(now) == target);
        const auto actual = pacer.pace(clock, sleep);
        require(actual - previous == period);
        previous = actual;
    }

    // A 100ms CPU stall is retained. The following frame waits a full interval
    // from that late submission, rather than catching up to an old phase.
    now += 100ms;
    const auto before_overrun = sleeps;
    auto actual = pacer.pace(clock, sleep);
    require(actual - previous == 100ms && sleeps == before_overrun);
    previous = actual;
    now += 1ms;
    actual = pacer.pace(clock, sleep);
    require(actual - previous == period);

    // Oversleep is real elapsed time. Reanchor to it, with no next-frame burst.
    previous = actual;
    auto late_sleep = [&](auto target) { ++sleeps; now = target + 4ms; };
    now += 1ms;
    actual = pacer.pace(clock, late_sleep);
    require(actual - previous == period + 4ms);
    previous = actual;
    now += 1ms;
    require(pacer.pace(clock, sleep) - previous == period);

    // Early wake is retried against the SAME deadline.
    previous = now;
    unsigned attempts = 0;
    auto early_sleep = [&](auto target) {
        ++attempts;
        if (attempts == 1) now = target - 1ms;
        else now = target;
    };
    now += 1ms;
    require(pacer.pace(clock, early_sleep) - previous == period && attempts == 2);

    // A blocking native Present happens after submitted(), and cannot cause a
    // catch-up release. Already-slow streams receive no additional artificial wait.
    now += 35ms;
    const auto before_native_stall = sleeps;
    previous = pacer.pace(clock, sleep);
    require(sleeps == before_native_stall);
    now += 1ms;
    require(pacer.pace(clock, sleep) - previous == period);

    // Explicit opt-out/reset/rate change never inherits a stale future deadline.
    pacer.set_interval(Pacer::Duration::zero());
    require(!pacer.enabled());
    auto count = sleeps;
    require(pacer.pace(clock, sleep) == now && sleeps == count);
    pacer.set_interval(-period);
    require(!pacer.enabled());
    pacer.set_interval(period / 2);
    require(pacer.pace(clock, sleep) == now && sleeps == count);
    previous = now;
    require(pacer.pace(clock, sleep) - previous == period / 2);
    pacer.reset();
    count = sleeps;
    require(pacer.pace(clock, sleep) == now && sleeps == count);
}
