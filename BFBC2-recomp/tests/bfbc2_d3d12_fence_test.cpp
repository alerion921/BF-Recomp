#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <rex/graphics/d3d12/queue_fence.h>
#include <rex/graphics/util/readback.h>

namespace {

using Microsoft::WRL::ComPtr;
using rex::graphics::readback::DelayedReadbackAction;
using rex::graphics::readback::SelectDelayedReadback;
using rex::graphics::readback::SlotState;

bool Check(bool condition, const char *expression, int line) {
  if (!condition) {
    std::fprintf(stderr, "line %d: %s\n", line, expression);
  }
  return condition;
}

bool CheckResult(HRESULT result, const char *expression, int line) {
  if (FAILED(result)) {
    std::fprintf(stderr, "line %d: %s failed: 0x%08X\n", line, expression,
                 uint32_t(result));
    return false;
  }
  return true;
}

#define CHECK(expression)                                                      \
  do {                                                                         \
    if (!Check((expression), #expression, __LINE__))                           \
      return false;                                                            \
  } while (false)
#define CHECK_HR(expression)                                                   \
  do {                                                                         \
    if (!CheckResult((expression), #expression, __LINE__))                     \
      return false;                                                            \
  } while (false)

struct EventHandle {
  HANDLE value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  ~EventHandle() {
    if (value) {
      CloseHandle(value);
    }
  }
};

struct GateRelease {
  ID3D12Fence *fence;
  ~GateRelease() {
    if (fence) {
      fence->Signal(1);
    }
  }
};

bool Run() {
  constexpr uint32_t kSize = 256;
  constexpr uint64_t kSubmission = 5;

  ComPtr<IDXGIFactory4> factory;
  CHECK_HR(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
  ComPtr<IDXGIAdapter> adapter;
  CHECK_HR(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)));
  ComPtr<ID3D12Device> device;
  CHECK_HR(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0,
                             IID_PPV_ARGS(&device)));

  D3D12_COMMAND_QUEUE_DESC queue_desc = {};
  queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
  ComPtr<ID3D12CommandQueue> queue;
  CHECK_HR(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue)));
  ComPtr<ID3D12Fence> gate;
  ComPtr<ID3D12Fence> completion;
  CHECK_HR(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate)));
  CHECK_HR(
      device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&completion)));
  EventHandle completion_event;
  CHECK(completion_event.value != nullptr);

  D3D12_RESOURCE_DESC buffer_desc = {};
  buffer_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
  buffer_desc.Width = kSize;
  buffer_desc.Height = 1;
  buffer_desc.DepthOrArraySize = 1;
  buffer_desc.MipLevels = 1;
  buffer_desc.SampleDesc.Count = 1;
  buffer_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
  D3D12_HEAP_PROPERTIES upload_heap = {};
  upload_heap.Type = D3D12_HEAP_TYPE_UPLOAD;
  upload_heap.CreationNodeMask = 1;
  upload_heap.VisibleNodeMask = 1;
  D3D12_HEAP_PROPERTIES readback_heap = upload_heap;
  readback_heap.Type = D3D12_HEAP_TYPE_READBACK;
  ComPtr<ID3D12Resource> upload;
  ComPtr<ID3D12Resource> readback;
  CHECK_HR(device->CreateCommittedResource(
      &upload_heap, D3D12_HEAP_FLAG_NONE, &buffer_desc,
      D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload)));
  CHECK_HR(device->CreateCommittedResource(
      &readback_heap, D3D12_HEAP_FLAG_NONE, &buffer_desc,
      D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback)));

  std::array<uint8_t, kSize> expected;
  for (uint32_t i = 0; i < kSize; ++i) {
    expected[i] = uint8_t(i ^ 0xA5);
  }
  void *upload_mapping = nullptr;
  D3D12_RANGE no_read = {0, 0};
  CHECK_HR(upload->Map(0, &no_read, &upload_mapping));
  CHECK(upload_mapping != nullptr);
  std::memcpy(upload_mapping, expected.data(), expected.size());
  D3D12_RANGE uploaded_range = {0, kSize};
  upload->Unmap(0, &uploaded_range);

  void *readback_mapping = nullptr;
  D3D12_RANGE readback_range = {0, kSize};
  CHECK_HR(readback->Map(0, &readback_range, &readback_mapping));
  CHECK(readback_mapping != nullptr);
  ComPtr<ID3D12CommandAllocator> allocator;
  CHECK_HR(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                          IID_PPV_ARGS(&allocator)));
  ComPtr<ID3D12GraphicsCommandList> list;
  CHECK_HR(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                     allocator.Get(), nullptr,
                                     IID_PPV_ARGS(&list)));
  list->CopyBufferRegion(readback.Get(), 0, upload.Get(), 0, kSize);
  CHECK_HR(list->Close());

  CHECK_HR(queue->Wait(gate.Get(), 1));
  GateRelease release_gate{gate.Get()};
  ID3D12CommandList *lists[] = {list.Get()};
  queue->ExecuteCommandLists(1, lists);
  CHECK_HR(rex::graphics::d3d12::SignalQueueFenceAndArmEvent(
      queue.Get(), completion.Get(), kSubmission, completion_event.value));

  const uint64_t before = completion->GetCompletedValue();
  CHECK(before == 0);
  CHECK(WaitForSingleObject(completion_event.value, 0) == WAIT_TIMEOUT);
  const SlotState pending{true, true, kSize, kSize, kSubmission, before};
  CHECK(SelectDelayedReadback(pending, kSize, true) ==
        DelayedReadbackAction::kWaitForCurrent);
  CHECK(SelectDelayedReadback(pending, kSize, false) ==
        DelayedReadbackAction::kSkipPrevious);

  CHECK_HR(gate->Signal(1));
  release_gate.fence = nullptr;
  CHECK(WaitForSingleObject(completion_event.value, 10000) == WAIT_OBJECT_0);
  const uint64_t after = completion->GetCompletedValue();
  CHECK(after >= kSubmission && after != UINT64_MAX);
  const SlotState complete{true, true, kSize, kSize, kSubmission, after};
  CHECK(SelectDelayedReadback(complete, kSize, true) ==
        DelayedReadbackAction::kCopyPrevious);
  CHECK(std::memcmp(readback_mapping, expected.data(), expected.size()) == 0);

  D3D12_RANGE no_write = {0, 0};
  readback->Unmap(0, &no_write);
  return true;
}

} // namespace

int main() {
  if (!Run()) {
    return EXIT_FAILURE;
  }
  std::puts("D3D12 blocked-queue readback checks passed.");
  return EXIT_SUCCESS;
}
