#include "bfbc2_normal_menu_gate.h"

#include <cstdio>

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
      return 1;                                       \
  } while (false)

}  // namespace

int main() {
  bfbc2::NormalMenuReadinessGate fresh(3);
  CHECK(!fresh.Observe(0x83000000, 0, 3, 0));
  CHECK(!fresh.Observe(0x83000000, 0, 3, 0));
  CHECK(fresh.Observe(0x83000000, 0, 3, 0));

  bfbc2::NormalMenuReadinessGate loaded(3);
  CHECK(!loaded.Observe(0x83000000, 0, 0, 0));
  CHECK(loaded.consecutive_samples() == 1);
  CHECK(!loaded.Observe(0x83000000, 0, 0, 1));
  CHECK(loaded.consecutive_samples() == 0);
  CHECK(!loaded.Observe(0x83000000, 0, 0, 0));
  CHECK(!loaded.Observe(0x83000000, 0, 0, 0));
  CHECK(loaded.Observe(0x83000000, 0, 0, 0));

  bfbc2::NormalMenuReadinessGate invalid(2);
  CHECK(!invalid.Observe(0, 0, 3, 0));
  CHECK(!invalid.Observe(0x83000000, -1, 3, 0));
  CHECK(!invalid.Observe(0x83000000, 0, 2, 0));
  CHECK(!invalid.Observe(0x83000000, 0, 3, 1));
  CHECK(!invalid.Observe(0x83000000, 0, 0, 0));
  CHECK(invalid.Observe(0x83000000, 0, 3, 0));
  return 0;
}
