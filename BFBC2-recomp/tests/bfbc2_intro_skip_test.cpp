#include "bfbc2_intro_skip.h"

#include <chrono>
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
  using Gate = bfbc2::IntroSkipGate;
  using namespace std::chrono_literals;
  const Gate::TimePoint start{};

  Gate unsupported;
  CHECK(!unsupported.Arm("SP_03", start));
  CHECK(unsupported.phase() == Gate::Phase::kFailed);
  CHECK(!unsupported.TryQueue(1, "CS_11", true, false, 4, UINT32_MAX, start));
  CHECK(!unsupported.Arm("SP_02", start));

  Gate gate;
  Gate sp04;
  CHECK(sp04.Arm("SP_04", start));
  CHECK(sp04.expected_scene() == "CS_26 - Intro");
  CHECK(!sp04.TryQueue(1, "CS_11", true, false, 4, UINT32_MAX, start));
  CHECK(sp04.TryQueue(1, "CS_26 - Intro", true, false, 4, UINT32_MAX, start));

  Gate sp01;
  CHECK(sp01.ArmScene("CS_03", start, 10min));
  CHECK(sp01.expected_scene() == "CS_03");
  CHECK(sp01.Expire(start + 9min) == Gate::Timeout::kNone);
  CHECK(sp01.TryQueue(1, "CS_03", true, false, 4, UINT32_MAX,
                      start + 9min));

  CHECK(gate.Arm("SP_02", start));
  CHECK(gate.expected_scene() == "CS_11");
  CHECK(!gate.TryQueue(1, "CS_12", true, false, 4, UINT32_MAX, start));
  CHECK(!gate.TryQueue(0, "CS_11", true, false, 4, UINT32_MAX, start));
  CHECK(!gate.TryQueue(1, "CS_11", false, false, 4, UINT32_MAX, start));
  CHECK(!gate.TryQueue(1, "CS_11", true, true, 4, UINT32_MAX, start));
  CHECK(!gate.TryQueue(1, "CS_11", true, false, 2, UINT32_MAX, start));
  CHECK(!gate.TryQueue(1, "CS_11", true, false, 4, 5, start));
  CHECK(gate.TryQueue(1, "CS_11", true, false, 4, UINT32_MAX, start + 1s));
  CHECK(!gate.TryQueue(2, "CS_11", true, false, 4, UINT32_MAX, start + 2s));
  CHECK(!gate.Confirm(2, UINT32_MAX, 5));
  CHECK(!gate.Confirm(1, 5, 5));
  CHECK(!gate.Confirm(1, UINT32_MAX, UINT32_MAX));
  CHECK(gate.Confirm(1, UINT32_MAX, 5));
  CHECK(gate.phase() == Gate::Phase::kConfirmed);
  CHECK(!gate.TryQueue(1, "CS_11", true, false, 4, UINT32_MAX, start + 3s));
  CHECK(!gate.Arm("SP_02", start + 3s));
  CHECK(!gate.Cancel());

  Gate discovery_timeout;
  CHECK(discovery_timeout.Arm("SP_02", start));
  CHECK(discovery_timeout.Expire(start + 179s) == Gate::Timeout::kNone);
  CHECK(!discovery_timeout.TryQueue(1, "CS_11", true, false, 4, UINT32_MAX,
                                    start + 180s));
  CHECK(discovery_timeout.Expire(start + 180s) == Gate::Timeout::kIntroNotFound);
  CHECK(discovery_timeout.phase() == Gate::Phase::kFailed);

  Gate input_timeout;
  CHECK(input_timeout.Arm("SP_02", start));
  CHECK(input_timeout.TryQueue(1, "CS_11", true, false, 4, UINT32_MAX, start));
  CHECK(input_timeout.Expire(start + 4999ms) == Gate::Timeout::kNone);
  CHECK(input_timeout.Expire(start + 5s) == Gate::Timeout::kSkipUnconfirmed);
  CHECK(!input_timeout.Confirm(1, UINT32_MAX, 5));

  Gate cancel_queued;
  CHECK(cancel_queued.Arm("SP_02", start));
  CHECK(cancel_queued.TryQueue(1, "CS_11", true, false, 4, UINT32_MAX, start));
  CHECK(cancel_queued.Cancel());
  CHECK(!cancel_queued.Cancel());
  return 0;
}
