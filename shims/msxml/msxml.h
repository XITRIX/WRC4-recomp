#pragma once
#include <cstdint>
namespace shim {
// Native DOMDocument COM subset. Unknown CLSIDs return REGDB_E_CLASSNOTREG so
// CoCreateInstance can continue through other native factories.
uint32_t msxml_create_instance(uint32_t clsid,uint32_t outer,uint32_t context,uint32_t iid,uint32_t output);
}
