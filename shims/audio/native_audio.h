#pragma once
#include "../shim.h"

namespace shim::audio {
// CoCreateInstance arguments: CLSID, outer, context, IID, guest32 ppv.
// Returns false only when the CLSID belongs to a different COM subsystem.
bool create_instance(X86* cpu, const Args& args, uint32_t& result);
}
