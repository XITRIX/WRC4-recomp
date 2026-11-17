// This suite tests the Win32 baseline and unregistered COM-class failures.
// Real decoded-video and native-audio factories have separate production-source
// integration tests; do not pull their multimedia dependencies into this suite.
#include "../../shims/shim.h"

namespace shim::directshow {
bool create_instance(X86*, const Args&, uint32_t&) { return false; }
}
namespace shim::audio {
bool create_instance(X86*, const Args&, uint32_t&) { return false; }
}
namespace shim {
uint32_t msxml_create_instance(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {
    return 0x80040154; // No registered XML class in this isolated baseline suite.
}
}
