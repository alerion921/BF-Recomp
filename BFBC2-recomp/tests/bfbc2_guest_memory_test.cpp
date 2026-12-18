#include "bfbc2_guest_memory.h"

#include <cstdio>
#include <limits>

namespace {

bool Check(bool condition, const char* expression, int line) {
  if (!condition) {
    std::fprintf(stderr, "line %d: %s\n", line, expression);
  }
  return condition;
}

#define CHECK(expression)                             \
  do {                                                \
    if (!Check((expression), #expression, __LINE__)) \
      return 1;                                      \
  } while (false)

}  // namespace

int main() {
  using bfbc2::MakeGuestPhysicalMemorySnapshot;
  constexpr uint32_t page_size = 4096;
  constexpr uint32_t total_pages = 512 * 1024 * 1024 / page_size;
  constexpr uint32_t low_pages = 32 * 1024 * 1024 / page_size;

  const auto full = MakeGuestPhysicalMemorySnapshot(total_pages, total_pages, page_size);
  CHECK(full.has_value());
  CHECK(full->total_bytes == 512ull * 1024 * 1024);
  CHECK(full->reserved_bytes == 0);
  CHECK(full->free_bytes == full->total_bytes);
  CHECK(!full->IsLow());

  const auto boundary = MakeGuestPhysicalMemorySnapshot(total_pages, low_pages, page_size);
  CHECK(boundary.has_value());
  CHECK(boundary->free_bytes == 32ull * 1024 * 1024);
  CHECK(!boundary->IsLow());
  const auto low = MakeGuestPhysicalMemorySnapshot(total_pages, low_pages - 1, page_size);
  CHECK(low.has_value());
  CHECK(low->IsLow());
  CHECK(low->reserved_bytes + low->free_bytes == low->total_bytes);
  CHECK(MakeGuestPhysicalMemorySnapshot(total_pages, 0, page_size)->IsLow());

  CHECK(!MakeGuestPhysicalMemorySnapshot(0, 0, page_size));
  CHECK(!MakeGuestPhysicalMemorySnapshot(total_pages, total_pages + 1, page_size));
  CHECK(!MakeGuestPhysicalMemorySnapshot(total_pages, 0, 0));
  const uint32_t maximum = std::numeric_limits<uint32_t>::max();
  const auto large = MakeGuestPhysicalMemorySnapshot(maximum, maximum, maximum);
  CHECK(large.has_value());
  CHECK(large->total_bytes == uint64_t(maximum) * maximum);
  return 0;
}
