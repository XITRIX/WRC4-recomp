#pragma once
#include <cstdint>
#include <string_view>

namespace shim::automation {
// Host-side allocation for COM backends; contains raw UTF-16 code units.
uint32_t allocate_bstr(std::u16string_view text);
uint32_t bstr_byte_length(uint32_t bstr);
bool free_bstr(uint32_t bstr);
}
