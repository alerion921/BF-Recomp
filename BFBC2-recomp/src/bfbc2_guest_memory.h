#pragma once

#include <cstdint>
#include <optional>

namespace bfbc2 {

inline constexpr uint64_t kLowGuestPhysicalMemoryBytes = 32 * 1024 * 1024;

struct GuestPhysicalMemorySnapshot {
  uint64_t total_bytes;
  uint64_t reserved_bytes;
  uint64_t free_bytes;

  bool IsLow() const { return free_bytes < kLowGuestPhysicalMemoryBytes; }
};

inline std::optional<GuestPhysicalMemorySnapshot> MakeGuestPhysicalMemorySnapshot(
    uint32_t total_pages, uint32_t free_pages, uint32_t page_size) {
  if (!total_pages || !page_size || free_pages > total_pages) {
    return std::nullopt;
  }
  return GuestPhysicalMemorySnapshot{
      uint64_t(total_pages) * page_size,
      uint64_t(total_pages - free_pages) * page_size,
      uint64_t(free_pages) * page_size,
  };
}

}  // namespace bfbc2
