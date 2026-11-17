#pragma once

#include <cstdint>

namespace rt {
// Return Win32 error codes (zero on success). Other-thread requests are applied
// cooperatively at that runtime thread's next entry/resume/wait boundary.
// Adopted foreign callback threads reject mutations to preserve their host role.
uint32_t set_thread_priority(uint32_t id, int32_t priority);
uint32_t get_thread_priority(uint32_t id, int32_t& priority);
void apply_pending_thread_priority();
}
