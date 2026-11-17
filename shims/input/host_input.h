#pragma once
namespace shim {
// Physical SDL input/focus changes invalidate each guest thread's short-lived
// host snapshot. Virtual text packets have their own polling lifetime.
void invalidate_host_input_snapshot();
}
