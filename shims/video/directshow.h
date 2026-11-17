#pragma once
#include "../shim.h"
namespace shim::directshow {
// Handles native FilterGraph/MemoryAllocator classes. Other CLSIDs fall through
// to the normal COM registry. All interface methods use x86 COM stdcall.
bool create_instance(X86* cpu, const Args& args, uint32_t& result);
}
