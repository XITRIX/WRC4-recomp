#pragma once

#include <cstdint>

namespace switch_platform {

struct ApplicationExitRequest {
    bool active;
    uint32_t result;
};

// No service teardown or loader return is permitted between requesting AM exit
// and waiting for process termination: guest/GPU threads may still be live.
// Operations are injectable so the actual production ordering is host-tested.
template <typename Operations>
void exit_application(Operations& operations, uint32_t code) {
    operations.restore_cpu_clock();
    const ApplicationExitRequest request = operations.request_exit();
    operations.report_and_flush(request);
    if (request.active && request.result == 0)
        operations.wait_for_termination();
    operations.kernel_exit(code);
}

}  // namespace switch_platform
