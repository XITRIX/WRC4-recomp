#include "../../platform/switch/application_exit.h"

#include <cassert>
#include <cstdint>
#include <string>

struct Finished { bool waited; };
struct Operations {
    switch_platform::ApplicationExitRequest request;
    std::string sequence;
    uint32_t code = 0;
    void restore_cpu_clock() { sequence += "restore;"; }
    switch_platform::ApplicationExitRequest request_exit() {
        sequence += "request;";
        return request;
    }
    void report_and_flush(switch_platform::ApplicationExitRequest actual) {
        assert(actual.active == request.active && actual.result == request.result);
        sequence += "report-flush;";
    }
    [[noreturn]] void wait_for_termination() {
        sequence += "wait;";
        throw Finished{true};
    }
    [[noreturn]] void kernel_exit(uint32_t value) {
        code = value;
        sequence += "kernel;";
        throw Finished{false};
    }
};

int main() {
    for (const auto request : {switch_platform::ApplicationExitRequest{true, 0},
                              switch_platform::ApplicationExitRequest{true, 0x1234},
                              switch_platform::ApplicationExitRequest{false, 0}}) {
        Operations operations{request, {}, 0};
        try { switch_platform::exit_application(operations, 7); assert(false); }
        catch (Finished finish) {
            const bool success = request.active && request.result == 0;
            assert(finish.waited == success);
            assert(operations.sequence == (success ? "restore;request;report-flush;wait;"
                                                    : "restore;request;report-flush;kernel;"));
            if (!success) assert(operations.code == 7);
        }
    }
}
