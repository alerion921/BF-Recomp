#include <cstdio>
#include <cstdlib>

#include <rex/graphics/util/readback.h>

#ifdef _WIN32
#include <rex/graphics/d3d12/queue_fence.h>
#endif

namespace {

using rex::graphics::readback::DelayedReadbackAction;
using rex::graphics::readback::HasPendingSubmission;
using rex::graphics::readback::SelectDelayedReadback;
using rex::graphics::readback::SlotState;

bool Check(bool condition, const char* expression, int line) {
  if (!condition) {
    std::fprintf(stderr, "line %d: %s\n", line, expression);
  }
  return condition;
}

#define CHECK(expression)                            \
  do {                                               \
    if (!Check((expression), #expression, __LINE__)) \
      return false;                                  \
  } while (false)

bool Run() {
  constexpr uint32_t kSize = 4096;
  const SlotState complete{true, true, kSize, kSize, 7, 7};
  const SlotState pending{true, true, kSize, kSize, 7, 6};
  const SlotState unwritten{true, true, kSize, kSize, 0, 7};
  const SlotState missing{false, true, kSize, kSize, 7, 7};
  const SlotState unmapped{true, false, kSize, kSize, 7, 7};
  const SlotState undersized_allocation{true, true, kSize - 1, kSize, 7, 7};
  const SlotState undersized_write{true, true, kSize, kSize - 1, 7, 7};

  CHECK(SelectDelayedReadback(complete, kSize, true) == DelayedReadbackAction::kCopyPrevious);
  CHECK(SelectDelayedReadback(pending, kSize, true) == DelayedReadbackAction::kWaitForCurrent);
  CHECK(SelectDelayedReadback(unwritten, kSize, true) == DelayedReadbackAction::kWaitForCurrent);
  CHECK(SelectDelayedReadback(missing, kSize, true) == DelayedReadbackAction::kWaitForCurrent);
  CHECK(SelectDelayedReadback(unmapped, kSize, true) == DelayedReadbackAction::kWaitForCurrent);
  CHECK(SelectDelayedReadback(undersized_allocation, kSize, true) ==
        DelayedReadbackAction::kWaitForCurrent);
  CHECK(SelectDelayedReadback(undersized_write, kSize, true) ==
        DelayedReadbackAction::kWaitForCurrent);
  CHECK(SelectDelayedReadback(complete, kSize, false) == DelayedReadbackAction::kSkipPrevious);
  CHECK(SelectDelayedReadback(pending, kSize, false) == DelayedReadbackAction::kSkipPrevious);
  CHECK(SelectDelayedReadback(unwritten, kSize, false) == DelayedReadbackAction::kWaitForCurrent);
  CHECK(SelectDelayedReadback(missing, kSize, false) == DelayedReadbackAction::kWaitForCurrent);

  CHECK(HasPendingSubmission(7, 6));
  CHECK(!HasPendingSubmission(7, 7));
  CHECK(!HasPendingSubmission(0, 0));
  return true;
}

#ifdef _WIN32
struct FakeFence {
  HRESULT result = S_OK;
  int calls = 0;

  HRESULT SetEventOnCompletion(uint64_t, HANDLE) {
    ++calls;
    return result;
  }
};

struct FakeQueue {
  HRESULT result = S_OK;
  int calls = 0;

  HRESULT Signal(FakeFence*, uint64_t) {
    ++calls;
    return result;
  }
};

bool FenceSignalResults() {
  FakeQueue queue;
  FakeFence fence;
  HANDLE event = nullptr;

  CHECK(rex::graphics::d3d12::SignalQueueFenceAndArmEvent(&queue, &fence, 1, event) == S_OK);
  CHECK(queue.calls == 1);
  CHECK(fence.calls == 1);
  queue.result = E_FAIL;
  CHECK(rex::graphics::d3d12::SignalQueueFenceAndArmEvent(&queue, &fence, 2, event) == E_FAIL);
  CHECK(queue.calls == 2);
  CHECK(fence.calls == 1);
  queue.result = S_OK;
  fence.result = E_FAIL;
  CHECK(rex::graphics::d3d12::SignalQueueFenceAndArmEvent(&queue, &fence, 3, event) == E_FAIL);
  CHECK(queue.calls == 3);
  CHECK(fence.calls == 2);
  return true;
}
#endif

}  // namespace

int main() {
  if (!Run()) {
    return EXIT_FAILURE;
  }
#ifdef _WIN32
  if (!FenceSignalResults()) {
    return EXIT_FAILURE;
  }
#endif
  std::puts("Readback readiness checks passed.");
  return EXIT_SUCCESS;
}
