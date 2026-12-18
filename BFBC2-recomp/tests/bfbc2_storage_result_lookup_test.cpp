#include "bfbc2_storage_result_lookup.h"

#include <cstdio>

namespace {

bool Check(bool condition, const char *expression, int line) {
  if (!condition) {
    std::fprintf(stderr, "line %d: %s\n", line, expression);
  }
  return condition;
}

#define CHECK(expression)                                                      \
  do {                                                                         \
    if (!Check((expression), #expression, __LINE__)) {                         \
      return 1;                                                                \
    }                                                                          \
  } while (false)

} // namespace

int main() {
  const auto positive =
      bfbc2::DecodeStorageResultLookupInstructions(0x3D6082AA, 0x386B1234);
  CHECK(positive.has_value());
  CHECK(static_cast<uint32_t>(positive->r11) == 0x82AA0000);
  CHECK(static_cast<uint32_t>(positive->r3) == 0x82AA1234);

  const auto negative =
      bfbc2::DecodeStorageResultLookupInstructions(0x3D6082AA, 0x386BFF80);
  CHECK(negative.has_value());
  CHECK(static_cast<uint32_t>(negative->r3) == 0x82A9FF80);

  const auto low_half =
      bfbc2::DecodeStorageResultLookupInstructions(0x3D600001, 0x386B8000);
  CHECK(low_half.has_value());
  CHECK(static_cast<uint32_t>(low_half->r3) == 0x00008000);

  CHECK(!bfbc2::DecodeStorageResultLookupInstructions(0x3D4082AA, 0x386B1234));
  CHECK(!bfbc2::DecodeStorageResultLookupInstructions(0x3D6082AA, 0x386A1234));
  return 0;
}
