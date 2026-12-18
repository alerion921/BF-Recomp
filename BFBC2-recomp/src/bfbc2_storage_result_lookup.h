#pragma once

#include <cstdint>
#include <optional>

namespace bfbc2 {

struct StorageResultLookupDecode {
  int64_t r11 = 0;
  int64_t r3 = 0;
};

inline std::optional<StorageResultLookupDecode>
DecodeStorageResultLookupInstructions(uint32_t lis, uint32_t addi) {
  if ((lis & 0xFFFF0000) != 0x3D600000 || (addi & 0xFFFF0000) != 0x386B0000) {
    return std::nullopt;
  }

  StorageResultLookupDecode result;
  result.r11 = static_cast<int32_t>((lis & 0xFFFF) << 16);
  result.r3 = result.r11 + static_cast<int16_t>(addi & 0xFFFF);
  return result;
}

} // namespace bfbc2
