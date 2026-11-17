#pragma once
#include "recomp/x86.h"
namespace shim::launcher {
// Seed the original launcher's private INI before its real initialization.
// Existing valid selections are preserved; WRC4_RESOLUTION=WIDTHxHEIGHT[@HZ]
// explicitly persists a different render size for the original game to read.
void initialize_display_config(X86* cpu);
}
