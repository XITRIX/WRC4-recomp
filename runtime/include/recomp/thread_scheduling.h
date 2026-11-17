#pragma once

#include <cstdint>

namespace rt {
// Opt-in, bounded, read-only host scheduler diagnostics. INT32_MIN means that
// this event does not request a Windows priority. This never changes scheduling.
void trace_thread_scheduling(uint32_t id, const char* event, int32_t requested_priority,
                             uint32_t caller = 0, uint32_t handle = 0);
}
