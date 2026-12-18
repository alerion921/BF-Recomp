#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <crtdbg.h>
#endif

#include <rex/graphics/shared_memory.h>
#include <rex/graphics/util/draw.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/system/flags.h>
#include <rex/system/xmemory.h>

namespace {

bool Check(bool condition, const char *expression, int line) {
  if (!condition) {
    std::fprintf(stderr, "line %d: %s\n", line, expression);
  }
  return condition;
}

#define CHECK(expression)                                                      \
  do {                                                                         \
    if (!Check((expression), #expression, __LINE__))                           \
      return false;                                                            \
  } while (false)

class TestSharedMemory final : public rex::graphics::SharedMemory {
public:
  explicit TestSharedMemory(rex::memory::Memory &memory)
      : SharedMemory(memory) {
    InitializeCommon();
  }

  uint32_t page_size() const { return uint32_t(1) << page_size_log2(); }
  size_t upload_count() const { return upload_count_; }
  void PrepareTrace() { PrepareForTraceDownload(); }
  uint32_t trace_page_count() const { return trace_download_page_count(); }
  const std::vector<std::pair<uint32_t, uint32_t>> &trace_ranges() {
    return trace_download_ranges();
  }

private:
  bool UploadRanges(
      const std::vector<std::pair<uint32_t, uint32_t>> &ranges) override {
    for (const auto &[first_page, page_count] : ranges) {
      ++upload_count_;
      MakeRangeValid(first_page << page_size_log2(),
                     page_count << page_size_log2(), false);
    }
    return true;
  }

  size_t upload_count_ = 0;
};

#if defined(_WIN32)
class TestPhysicalHeap final : public rex::memory::PhysicalHeap {
public:
  using PhysicalHeap::ProtectWatchRange;
};

int ExerciseWatchProtectionFailure(rex::memory::Memory &memory) {
  _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
  const uint32_t page = uint32_t(rex::memory::page_size());
  void *reserved = rex::memory::AllocFixed(
      nullptr, page, rex::memory::AllocationType::kReserve,
      rex::memory::PageAccess::kNoAccess);
  if (!reserved) {
    std::fprintf(stderr, "Failed to reserve the failure-test page\n");
    return EXIT_FAILURE;
  }
  TestPhysicalHeap heap;
  heap.Initialize(&memory, static_cast<uint8_t *>(reserved),
                  rex::memory::HeapType::kGuestPhysical, 0, page, page,
                  memory.GetPhysicalHeap());
  heap.ProtectWatchRange(0, 1, rex::memory::PageAccess::kReadOnly);
  std::fprintf(stderr, "Watch-protection failure was ignored\n");
  return EXIT_FAILURE;
}
#endif

struct PhysicalAllocationGuard {
  rex::memory::PhysicalHeap *heap;
  uint32_t address = 0;
  bool allocated = false;

  bool Release() {
    if (!allocated)
      return true;
    if (!heap->Release(address, nullptr))
      return false;
    allocated = false;
    return true;
  }

  ~PhysicalAllocationGuard() {
    if (!Release())
      std::fprintf(stderr, "Failed to release test physical allocation\n");
  }
};

enum class PhysicalAllocationMethod { Fixed, Any, Range };

bool FindFreePhysicalRange(rex::memory::PhysicalHeap &heap, uint32_t size,
                           uint32_t alignment, uint32_t &address) {
  const uint32_t allocation =
      rex::memory::kMemoryAllocationReserve | rex::memory::kMemoryAllocationCommit;
  const uint32_t protection =
      rex::memory::kMemoryProtectRead | rex::memory::kMemoryProtectWrite;
  PhysicalAllocationGuard guard{&heap};
  CHECK(heap.Alloc(size, alignment, allocation, protection, false,
                   &guard.address));
  guard.allocated = true;
  address = guard.address;
  CHECK(guard.Release());
  return true;
}

bool FixedAllocationRespectsHeapBounds(rex::memory::Memory &memory) {
  constexpr uint32_t page = 4096;
  constexpr uint32_t base = 0x10000;
  constexpr uint32_t reserve = rex::memory::kMemoryAllocationReserve;
  constexpr uint32_t protection = rex::memory::kMemoryProtectNoAccess;
  rex::memory::VirtualHeap valid_heap;
  valid_heap.Initialize(&memory, memory.virtual_membase(),
                        rex::memory::HeapType::kGuestVirtual, base, 2 * page,
                        page);
  CHECK(valid_heap.AllocFixed(base + page, page, page, reserve, protection));
  CHECK(valid_heap.GetUnreservedPageCount() == 1);

  rex::memory::VirtualHeap full_heap;
  full_heap.Initialize(&memory, memory.virtual_membase(),
                       rex::memory::HeapType::kGuestVirtual, base, 2 * page,
                       page);
  CHECK(full_heap.AllocFixed(base, 2 * page, page, reserve, protection));
  CHECK(full_heap.GetUnreservedPageCount() == 0);

  rex::memory::VirtualHeap heap;
  heap.Initialize(&memory, memory.virtual_membase(),
                  rex::memory::HeapType::kGuestVirtual, base, 2 * page, page);
  CHECK(!heap.AllocFixed(base + page, 2 * page, page, reserve, protection));
  CHECK(!heap.AllocFixed(base, 3 * page, page, reserve, protection));
  CHECK(!heap.AllocFixed(base + 2 * page, page, page, reserve, protection));
  CHECK(!heap.AllocFixed(base - page, page, page, reserve, protection));
  CHECK(heap.GetUnreservedPageCount() == 2);

  rex::memory::VirtualHeap zero_size_heap;
  zero_size_heap.Initialize(&memory, memory.virtual_membase(),
                            rex::memory::HeapType::kGuestVirtual, base,
                            2 * page, page);
  CHECK(zero_size_heap.AllocFixed(base, 0, page, reserve, protection));
  CHECK(zero_size_heap.GetUnreservedPageCount() == 1);
  return true;
}

bool CpuOnlyPagesAreInvalidatedOnRefresh(rex::memory::Memory &memory) {
  TestSharedMemory shared(memory);
  const uint32_t page = shared.page_size();
  const uint32_t cpu_address = 16 * page;

  CHECK(shared.RequestRange(cpu_address, page));
  CHECK(shared.upload_count() == 1);
  shared.SetSystemPageBlocksValidWithGpuDataWritten();
  CHECK(shared.RequestRange(cpu_address, page));
  CHECK(shared.upload_count() == 2);
  return true;
}

bool MultipleCpuRangesAreInvalidatedOnCacheClear(rex::memory::Memory &memory) {
  TestSharedMemory shared(memory);
  const uint32_t page = shared.page_size();
  const std::pair<uint32_t, uint32_t> ranges[] = {{16 * page, page},
                                                  {64 * page, page}};

  CHECK(shared.RequestRanges(ranges, 2));
  CHECK(shared.upload_count() == 2);
  shared.ClearCache();
  CHECK(shared.RequestRanges(ranges, 2));
  CHECK(shared.upload_count() == 4);
  return true;
}

bool OldCpuPagesDoNotReappearAfterMultipleRefreshes(
    rex::memory::Memory &memory) {
  TestSharedMemory shared(memory);
  const uint32_t page = shared.page_size();
  const uint32_t dirty_block_size = 64 * 64 * page;
  CHECK(dirty_block_size <=
        rex::graphics::SharedMemory::kBufferSize - 17 * page);
  const uint32_t cpu_address = 16 * page;
  const uint32_t gpu_address = 32 * page;
  const uint32_t other_gpu_address = dirty_block_size + 16 * page;

  CHECK(shared.RequestRange(cpu_address, page));
  CHECK(shared.RequestRange(gpu_address, page));
  shared.RangeWrittenByGpu(gpu_address, page);
  shared.SetSystemPageBlocksValidWithGpuDataWritten();
  CHECK(shared.RequestRange(gpu_address, page));
  CHECK(shared.upload_count() == 2);
  CHECK(shared.RequestRange(cpu_address, page));
  CHECK(shared.upload_count() == 3);

  CHECK(shared.RequestRange(other_gpu_address, page));
  shared.RangeWrittenByGpu(other_gpu_address, page);
  shared.SetSystemPageBlocksValidWithGpuDataWritten();
  CHECK(shared.RequestRange(gpu_address, page));
  CHECK(shared.RequestRange(other_gpu_address, page));
  CHECK(shared.upload_count() == 4);
  CHECK(shared.RequestRange(cpu_address, page));
  CHECK(shared.upload_count() == 5);
  return true;
}

bool CpuInvalidationRemovesGpuWrittenPages(rex::memory::Memory &memory) {
  TestSharedMemory shared(memory);
  const uint32_t page = shared.page_size();
  const uint32_t address = 64 * page;

  CHECK(shared.RequestRange(address, page));
  shared.RangeWrittenByGpu(address, page);
  shared.SetSystemPageBlocksValidWithGpuDataWritten();
  CHECK(shared.RequestRange(address, page));
  CHECK(shared.upload_count() == 1);
  shared.MemoryInvalidationCallback(address, page, true);
  shared.SetSystemPageBlocksValidWithGpuDataWritten();
  CHECK(shared.RequestRange(address, page));
  CHECK(shared.upload_count() == 2);
  return true;
}

bool CpuTextureSnapshotsRequireResidentCpuPages(rex::memory::Memory &memory) {
  auto *heap = static_cast<rex::memory::PhysicalHeap *>(
      memory.LookupHeapByType(true, 4096));
  CHECK(heap != nullptr);
  const uint32_t page = uint32_t(rex::memory::page_size());
  const uint32_t allocation =
      rex::memory::kMemoryAllocationReserve | rex::memory::kMemoryAllocationCommit;
  const uint32_t protection =
      rex::memory::kMemoryProtectRead | rex::memory::kMemoryProtectWrite;
  PhysicalAllocationGuard guard{heap};
  CHECK(heap->Alloc(2 * page, page, allocation, protection, false,
                    &guard.address));
  guard.allocated = true;
  const uint32_t physical = heap->GetPhysicalAddress(guard.address);
  uint8_t *bytes = memory.TranslateVirtual(guard.address);
  bytes[0] = 0x31;
  bytes[page - 1] = 0x72;
  bytes[page] = 0x95;

  TestSharedMemory shared(memory);
  std::vector<uint8_t> snapshot{0xFF};
  std::vector<uint8_t> mip_snapshot{0xFF};
  CHECK(!shared.CopyCpuBackedTexture(physical, page, physical + page, page,
                                     snapshot, mip_snapshot));
  CHECK(snapshot.empty());
  CHECK(mip_snapshot.empty());
  CHECK(shared.RequestRange(physical, 2 * page));
  CHECK(shared.CopyCpuBackedTexture(physical, page, physical + page, page,
                                    snapshot, mip_snapshot));
  CHECK(snapshot.size() == page);
  CHECK(snapshot.front() == 0x31 && snapshot.back() == 0x72);
  CHECK(mip_snapshot.size() == page && mip_snapshot.front() == 0x95);

  shared.RangeWrittenByGpu(physical + page, page);
  CHECK(!shared.CopyCpuBackedTexture(physical, page, physical + page, page,
                                     snapshot, mip_snapshot));
  CHECK(snapshot.empty());
  CHECK(mip_snapshot.empty());
  CHECK(shared.CopyCpuBackedTexture(physical, page, 0, 0, snapshot, mip_snapshot));
  CHECK(mip_snapshot.empty());
  bytes[0] = 0xA6;
  CHECK(!shared.CopyCpuBackedTexture(physical, page, 0, 0, snapshot, mip_snapshot));
  CHECK(shared.RequestRange(physical, page));
  CHECK(shared.CopyCpuBackedTexture(physical, page, 0, 0, snapshot, mip_snapshot));
  CHECK(snapshot.front() == 0xA6);
  CHECK(!shared.CopyCpuBackedTexture(
      rex::graphics::SharedMemory::kBufferSize - 1, 2, 0, 0, snapshot, mip_snapshot));
  CHECK(snapshot.empty());
  CHECK(mip_snapshot.empty());
  CHECK(!shared.CopyCpuBackedTexture(
      physical, page, rex::graphics::SharedMemory::kBufferSize - 1, 2,
      snapshot, mip_snapshot));
  CHECK(snapshot.empty());
  CHECK(mip_snapshot.empty());
  CHECK(guard.Release());
  return true;
}

bool AllocatingCachedPhysicalPagesInvalidatesThem(rex::memory::Memory &memory) {
  auto *heap = static_cast<rex::memory::PhysicalHeap *>(
      memory.LookupHeapByType(true, 4096));
  CHECK(heap != nullptr);
  const uint32_t page = uint32_t(rex::memory::page_size());
  const uint32_t allocation =
      rex::memory::kMemoryAllocationReserve | rex::memory::kMemoryAllocationCommit;
  const uint32_t protection =
      rex::memory::kMemoryProtectRead | rex::memory::kMemoryProtectWrite;
  uint32_t address = 0;
  CHECK(heap->Alloc(page, page, allocation, protection, false, &address));
  const uint32_t physical = heap->GetPhysicalAddress(address);
  CHECK(heap->Release(address, nullptr));
  CHECK(heap->QueryRangeAccess(address, address + page - 1) ==
        rex::memory::PageAccess::kNoAccess);

  TestSharedMemory shared(memory);
  CHECK(shared.RequestRange(physical, page));
  CHECK(shared.upload_count() == 1);
  CHECK(heap->AllocFixed(address, page, page, allocation, protection));
  PhysicalAllocationGuard allocation_guard{heap, address, true};

  *memory.TranslateVirtual(address) = 0x5A;
  CHECK(shared.RequestRange(physical, page));
  CHECK(shared.upload_count() == 2);
  *memory.TranslateVirtual(address) = 0xA5;
  CHECK(shared.RequestRange(physical, page));
  CHECK(shared.upload_count() == 3);
  CHECK(allocation_guard.Release());
  return true;
}

bool DeferredWatchesPreserveGpuPages(rex::memory::Memory &memory,
                                    uint32_t guest_page_size,
                                    PhysicalAllocationMethod method) {
  auto *heap = static_cast<rex::memory::PhysicalHeap *>(
      memory.LookupHeapByType(true, guest_page_size));
  CHECK(heap != nullptr);
  const uint32_t allocation =
      rex::memory::kMemoryAllocationReserve | rex::memory::kMemoryAllocationCommit;
  const uint32_t protection =
      rex::memory::kMemoryProtectRead | rex::memory::kMemoryProtectWrite;
  const uint32_t size = 2 * guest_page_size;
  uint32_t address = 0;
  CHECK(FindFreePhysicalRange(*heap, size, guest_page_size, address));
  const uint32_t physical = heap->GetPhysicalAddress(address);

  TestSharedMemory shared(memory);
  const uint32_t page = shared.page_size();
  CHECK(size >= 2 * page);
  CHECK(shared.RequestRange(physical, 2 * page));
  CHECK(shared.upload_count() == 1);
  shared.RangeWrittenByGpu(physical, 2 * page);

  PhysicalAllocationGuard guard{heap, address};
  switch (method) {
  case PhysicalAllocationMethod::Fixed:
    CHECK(heap->AllocFixed(address, size, guest_page_size, allocation,
                           protection));
    break;
  case PhysicalAllocationMethod::Any:
    CHECK(heap->Alloc(size, guest_page_size, allocation, protection, false,
                      &guard.address));
    guard.allocated = true;
    CHECK(guard.address == address);
    break;
  case PhysicalAllocationMethod::Range:
    CHECK(heap->AllocRange(address, address + size - 1, size, guest_page_size,
                           allocation, protection, false, &guard.address));
    guard.allocated = true;
    CHECK(guard.address == address);
    break;
  }
  guard.allocated = true;

  CHECK(shared.RequestRange(physical, 2 * page));
  CHECK(shared.upload_count() == 1);
  *memory.TranslateVirtual(address) = 0x39;
  CHECK(shared.RequestRange(physical + page, page));
  CHECK(shared.upload_count() == 1);
  CHECK(shared.RequestRange(physical, page));
  CHECK(shared.upload_count() == 2);
  *memory.TranslateVirtual(address) = 0x93;
  CHECK(shared.RequestRange(physical, page));
  CHECK(shared.upload_count() == 3);
  CHECK(guard.Release());
  return true;
}

bool DeferredWatchesSurviveReserveAndRecommit(rex::memory::Memory &memory) {
  auto *heap = static_cast<rex::memory::PhysicalHeap *>(
      memory.LookupHeapByType(true, 4096));
  CHECK(heap != nullptr);
  const uint32_t page = uint32_t(rex::memory::page_size());
  const uint32_t protection =
      rex::memory::kMemoryProtectRead | rex::memory::kMemoryProtectWrite;
  uint32_t address = 0;
  CHECK(FindFreePhysicalRange(*heap, page, page, address));
  const uint32_t physical = heap->GetPhysicalAddress(address);
  TestSharedMemory shared(memory);
  CHECK(shared.RequestRange(physical, page));
  shared.RangeWrittenByGpu(physical, page);

  PhysicalAllocationGuard guard{heap, address};
  CHECK(heap->AllocFixed(address, page, page,
                         rex::memory::kMemoryAllocationReserve, protection));
  guard.allocated = true;
  CHECK(shared.RequestRange(physical, page));
  CHECK(shared.upload_count() == 1);
  CHECK(heap->AllocFixed(address, page, page,
                         rex::memory::kMemoryAllocationCommit, protection));
  CHECK(shared.RequestRange(physical, page));
  CHECK(shared.upload_count() == 1);
  *memory.TranslateVirtual(address) = 0x17;
  CHECK(shared.RequestRange(physical, page));
  CHECK(shared.upload_count() == 2);

  CHECK(heap->Decommit(address, page));
  CHECK(shared.RequestRange(physical, page));
  CHECK(shared.upload_count() == 3);
  CHECK(heap->AllocFixed(address, page, page,
                         rex::memory::kMemoryAllocationCommit, protection));
  CHECK(shared.RequestRange(physical, page));
  CHECK(shared.upload_count() == 3);
  *memory.TranslateVirtual(address) = 0x71;
  CHECK(shared.RequestRange(physical, page));
  CHECK(shared.upload_count() == 4);
  CHECK(guard.Release());
  return true;
}

bool DeferredWatchesSurviveProtectionChanges(rex::memory::Memory &memory) {
  auto *heap = static_cast<rex::memory::PhysicalHeap *>(
      memory.LookupHeapByType(true, 4096));
  CHECK(heap != nullptr);
  const uint32_t page = uint32_t(rex::memory::page_size());
  const uint32_t allocation =
      rex::memory::kMemoryAllocationReserve | rex::memory::kMemoryAllocationCommit;
  const uint32_t read_only = rex::memory::kMemoryProtectRead;
  const uint32_t write_combined =
      read_only | rex::memory::kMemoryProtectWriteCombine;
  uint32_t address = 0;
  CHECK(FindFreePhysicalRange(*heap, page, page, address));
  const uint32_t physical = heap->GetPhysicalAddress(address);
  PhysicalAllocationGuard guard{heap, address};
  CHECK(heap->AllocFixed(address, page, page, allocation, read_only));
  guard.allocated = true;

  TestSharedMemory shared(memory);
  CHECK(shared.RequestRange(physical, page));
  shared.RangeWrittenByGpu(physical, page);
  CHECK(heap->Protect(address, page, write_combined));
  CHECK(shared.RequestRange(physical, page));
  CHECK(shared.upload_count() == 1);
  *memory.TranslateVirtual(address) = 0x4A;
  CHECK(shared.RequestRange(physical, page));
  CHECK(shared.upload_count() == 2);

  CHECK(heap->Protect(address, page, read_only));
  shared.RangeWrittenByGpu(physical, page);
  CHECK(heap->Protect(address, page, write_combined));
  CHECK(shared.RequestRange(physical, page));
  CHECK(shared.upload_count() == 3);
  *memory.TranslateVirtual(address) = 0xA4;
  CHECK(shared.RequestRange(physical, page));
  CHECK(shared.upload_count() == 4);
  CHECK(guard.Release());
  return true;
}

bool FailedProtectionPreservesDeferredWatches(rex::memory::Memory &memory) {
  auto *heap = static_cast<rex::memory::PhysicalHeap *>(
      memory.LookupHeapByType(true, 4096));
  CHECK(heap != nullptr);
  const uint32_t page = uint32_t(rex::memory::page_size());
  const uint32_t allocation =
      rex::memory::kMemoryAllocationReserve | rex::memory::kMemoryAllocationCommit;
  const uint32_t protection =
      rex::memory::kMemoryProtectRead | rex::memory::kMemoryProtectWrite;
  uint32_t address = 0;
  CHECK(FindFreePhysicalRange(*heap, 2 * page, page, address));
  const uint32_t physical = heap->GetPhysicalAddress(address);
  PhysicalAllocationGuard guard{heap, address};
  CHECK(heap->AllocFixed(address, page, page, allocation, protection));
  guard.allocated = true;

  TestSharedMemory shared(memory);
  CHECK(shared.RequestRange(physical, page));
  CHECK(shared.upload_count() == 1);
  CHECK(!heap->Protect(address, 2 * page, protection));
  CHECK(shared.RequestRange(physical, page));
  CHECK(shared.upload_count() == 1);
  *memory.TranslateVirtual(address) = 0x5C;
  CHECK(shared.RequestRange(physical, page));
  CHECK(shared.upload_count() == 2);
  CHECK(guard.Release());
  return true;
}

bool HeapScribbleInvalidatesDeferredWatches(rex::memory::Memory &memory) {
  auto *heap = static_cast<rex::memory::PhysicalHeap *>(
      memory.LookupHeapByType(true, 4096));
  CHECK(heap != nullptr);
  const uint32_t page = uint32_t(rex::memory::page_size());
  const uint32_t allocation =
      rex::memory::kMemoryAllocationReserve | rex::memory::kMemoryAllocationCommit;
  const uint32_t protection =
      rex::memory::kMemoryProtectRead | rex::memory::kMemoryProtectWrite;
  uint32_t address = 0;
  CHECK(FindFreePhysicalRange(*heap, page, page, address));
  const uint32_t physical = heap->GetPhysicalAddress(address);
  TestSharedMemory shared(memory);
  CHECK(shared.RequestRange(physical, page));
  shared.RangeWrittenByGpu(physical, page);

  struct ScribbleGuard {
    bool previous = REXCVAR_GET(scribble_heap);
    ~ScribbleGuard() { REXCVAR_SET(scribble_heap, previous); }
  } scribble_guard;
  REXCVAR_SET(scribble_heap, true);
  PhysicalAllocationGuard guard{heap, address};
  CHECK(heap->AllocFixed(address, page, page, allocation, protection));
  guard.allocated = true;
  REXCVAR_SET(scribble_heap, scribble_guard.previous);
  CHECK(*memory.TranslateVirtual(address) == 0xCD);
  CHECK(shared.RequestRange(physical, page));
  CHECK(shared.upload_count() == 2);
  *memory.TranslateVirtual(address) = 0x21;
  CHECK(shared.RequestRange(physical, page));
  CHECK(shared.upload_count() == 3);
  CHECK(guard.Release());
  return true;
}

bool RefreshNotifiesOnlyDiscardedCpuPages(rex::memory::Memory &memory,
                                          bool for_trace) {
  struct Notifications {
    std::vector<std::tuple<uint32_t, uint32_t, bool>> global;
    std::vector<bool> cpu_first;
    std::vector<bool> cpu_second;
    std::vector<bool> cpu_cross_block;
    std::vector<bool> cpu_last;
    std::vector<bool> gpu_first;
    std::vector<bool> gpu_second;
  } notifications;
  TestSharedMemory shared(memory);
  const uint32_t page = shared.page_size();
  const uint32_t first = 62 * page;
  const uint32_t last = shared.kBufferSize - page;

  CHECK(shared.RequestRange(first, 6 * page));
  CHECK(shared.RequestRange(127 * page, 2 * page));
  CHECK(shared.RequestRange(last, page));
  shared.RangeWrittenByGpu(64 * page, page);
  shared.RangeWrittenByGpu(67 * page, page);
  CHECK(shared.upload_count() == 3);

  auto global_callback = [](const std::unique_lock<std::recursive_mutex> &,
                            void *context, uint32_t first_address,
                            uint32_t last_address, bool by_gpu) {
    auto &events = static_cast<Notifications *>(context)->global;
    events.emplace_back(first_address, last_address, by_gpu);
  };
  auto range_callback = [](const std::unique_lock<std::recursive_mutex> &,
                           void *context, void *, uint64_t, bool by_gpu) {
    static_cast<std::vector<bool> *>(context)->push_back(by_gpu);
  };
  auto global_handle =
      shared.RegisterGlobalWatch(global_callback, &notifications);
  struct GlobalWatchGuard {
    TestSharedMemory &shared;
    rex::graphics::SharedMemory::GlobalWatchHandle handle;
    ~GlobalWatchGuard() { shared.UnregisterGlobalWatch(handle); }
  } global_guard{shared, global_handle};

  CHECK(shared.WatchMemoryRange(62 * page, 2 * page, range_callback,
                                &notifications.cpu_first, nullptr, 0));
  CHECK(shared.WatchMemoryRange(65 * page, 2 * page, range_callback,
                                &notifications.cpu_second, nullptr, 0));
  CHECK(shared.WatchMemoryRange(127 * page, 2 * page, range_callback,
                                &notifications.cpu_cross_block, nullptr, 0));
  CHECK(shared.WatchMemoryRange(last, page, range_callback,
                                &notifications.cpu_last, nullptr, 0));
  CHECK(shared.WatchMemoryRange(64 * page, page, range_callback,
                                &notifications.gpu_first, nullptr, 0));
  CHECK(shared.WatchMemoryRange(67 * page, page, range_callback,
                                &notifications.gpu_second, nullptr, 0));

  auto refresh = [&] {
    if (for_trace) {
      shared.PrepareTrace();
    } else {
      shared.SetSystemPageBlocksValidWithGpuDataWritten();
    }
  };
  refresh();
  CHECK(notifications.cpu_first == std::vector<bool>{false});
  CHECK(notifications.cpu_second == std::vector<bool>{false});
  CHECK(notifications.cpu_cross_block == std::vector<bool>{false});
  CHECK(notifications.cpu_last == std::vector<bool>{false});
  CHECK(notifications.gpu_first.empty());
  CHECK(notifications.gpu_second.empty());
  CHECK(notifications.global.size() == 4);
  CHECK(notifications.global[0] ==
        std::make_tuple(62 * page, 64 * page - 1, false));
  CHECK(notifications.global[1] ==
        std::make_tuple(65 * page, 67 * page - 1, false));
  CHECK(notifications.global[2] ==
        std::make_tuple(127 * page, 129 * page - 1, false));
  CHECK(notifications.global[3] ==
        std::make_tuple(last, shared.kBufferSize - 1, false));
  if (for_trace) {
    CHECK(shared.trace_page_count() == 2);
    CHECK(shared.trace_ranges().size() == 2);
    CHECK(shared.trace_ranges()[0] == std::make_pair(64 * page, page));
    CHECK(shared.trace_ranges()[1] == std::make_pair(67 * page, page));
  }

  refresh();
  CHECK(notifications.global.size() == 4);
  CHECK(shared.RequestRange(64 * page, page));
  CHECK(shared.RequestRange(67 * page, page));
  CHECK(shared.upload_count() == 3);
  CHECK(shared.RequestRange(62 * page, 2 * page));
  CHECK(shared.RequestRange(65 * page, 2 * page));
  CHECK(shared.upload_count() == 5);

  shared.ClearCache();
  CHECK(notifications.global.size() == 5);
  CHECK(notifications.global.back() ==
        std::make_tuple(uint32_t{0}, shared.kBufferSize - 1, true));
  CHECK(notifications.gpu_first == std::vector<bool>{true});
  CHECK(notifications.gpu_second == std::vector<bool>{true});
  CHECK(shared.RequestRange(64 * page, page));
  CHECK(shared.RequestRange(67 * page, page));
  CHECK(shared.upload_count() == 5);
  return true;
}

bool VertexBuffersAreRequestedAfterGuestWrites(rex::memory::Memory &memory) {
  using rex::graphics::RegisterFile;
  using rex::graphics::Shader;
  using rex::graphics::XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0;
  using rex::graphics::xenos::FetchConstantType;
  using rex::graphics::xenos::xe_gpu_vertex_fetch_t;

  TestSharedMemory shared(memory);
  RegisterFile registers;
  Shader::ConstantRegisterMap constants{};
  const uint32_t page = shared.page_size();
  const uint32_t first_address = 16 * page;
  const uint32_t second_address = 32 * page;
  const uint32_t replacement_address = 48 * page;
  constexpr uint32_t kFirstIndex = 3;
  constexpr uint32_t kSecondIndex = 34;
  constants.vertex_fetch_bitmap[kFirstIndex / 32] |= 1u << (kFirstIndex % 32);
  constants.vertex_fetch_bitmap[kSecondIndex / 32] |= 1u << (kSecondIndex % 32);

  auto set_fetch = [&](uint32_t index, uint32_t address,
                       FetchConstantType type) {
    xe_gpu_vertex_fetch_t fetch{};
    fetch.type = type;
    fetch.address = address >> 2;
    fetch.size = page >> 2;
    registers[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + index * 2] =
        fetch.dword_0;
    registers[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + index * 2 + 1] =
        fetch.dword_1;
  };
  set_fetch(kFirstIndex, first_address, FetchConstantType::kVertex);
  set_fetch(kSecondIndex, second_address, FetchConstantType::kVertex);

  auto request = [&] {
    return rex::graphics::draw_util::RequestVertexBuffers(constants, registers,
                                                          shared);
  };
  CHECK(request());
  CHECK(shared.upload_count() == 2);
  CHECK(request());
  CHECK(shared.upload_count() == 2);

  shared.MemoryInvalidationCallback(first_address, page, true);
  CHECK(request());
  CHECK(shared.upload_count() == 3);

  shared.SetSystemPageBlocksValidWithGpuDataWritten();
  CHECK(request());
  CHECK(shared.upload_count() == 5);

  shared.RangeWrittenByGpu(first_address, page);
  shared.SetSystemPageBlocksValidWithGpuDataWritten();
  CHECK(request());
  CHECK(shared.upload_count() == 6);

  set_fetch(kFirstIndex, replacement_address, FetchConstantType::kVertex);
  CHECK(request());
  CHECK(shared.upload_count() == 7);
  set_fetch(kFirstIndex, replacement_address, FetchConstantType::kTexture);
  CHECK(!request());
  CHECK(shared.upload_count() == 7);
  return true;
}

} // namespace

int main(int argc, char **argv) {
  using rex::X_STATUS;
  rex::LogConfig log_config;
  log_config.log_to_console = argc > 1;
  rex::InitLogging(log_config);
  rex::Runtime runtime({});
  rex::RuntimeConfig config;
  config.tool_mode = true;
  if (runtime.Setup(std::move(config)) != X_STATUS_SUCCESS ||
      !runtime.memory()) {
    std::fprintf(stderr, "Failed to initialize the test runtime\n");
    return EXIT_FAILURE;
  }
  if (argc != 1) {
    if (argc == 2 &&
        std::string_view(argv[1]) == "--exercise-fixed-heap-bounds") {
#if defined(_WIN32)
      _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
      _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
      _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
#endif
      return FixedAllocationRespectsHeapBounds(*runtime.memory())
                 ? EXIT_SUCCESS
                 : EXIT_FAILURE;
    }
#if defined(_WIN32)
    if (argc == 2 &&
        std::string_view(argv[1]) == "--exercise-watch-protection-failure") {
      return ExerciseWatchProtectionFailure(*runtime.memory());
    }
#endif
    std::fprintf(stderr, "Unknown test argument\n");
    return EXIT_FAILURE;
  }
  const bool heap_bounds = FixedAllocationRespectsHeapBounds(*runtime.memory());
  const bool cpu_only = CpuOnlyPagesAreInvalidatedOnRefresh(*runtime.memory());
  const bool multiple_ranges =
      MultipleCpuRangesAreInvalidatedOnCacheClear(*runtime.memory());
  const bool no_stale_pages =
      OldCpuPagesDoNotReappearAfterMultipleRefreshes(*runtime.memory());
  const bool cpu_invalidation =
      CpuInvalidationRemovesGpuWrittenPages(*runtime.memory());
  const bool texture_snapshots =
      CpuTextureSnapshotsRequireResidentCpuPages(*runtime.memory());
  const bool allocation_invalidation =
      AllocatingCachedPhysicalPagesInvalidatesThem(*runtime.memory());
  const bool deferred_fixed =
      DeferredWatchesPreserveGpuPages(*runtime.memory(), 4096,
                                      PhysicalAllocationMethod::Fixed);
  const bool deferred_any =
      DeferredWatchesPreserveGpuPages(*runtime.memory(), 4096,
                                      PhysicalAllocationMethod::Any);
  const bool deferred_range =
      DeferredWatchesPreserveGpuPages(*runtime.memory(), 4096,
                                      PhysicalAllocationMethod::Range);
  const bool deferred_64k =
      DeferredWatchesPreserveGpuPages(*runtime.memory(), 64 * 1024,
                                      PhysicalAllocationMethod::Fixed);
  const bool deferred_16m =
      DeferredWatchesPreserveGpuPages(*runtime.memory(), 16 * 1024 * 1024,
                                      PhysicalAllocationMethod::Fixed);
  const bool recommit =
      DeferredWatchesSurviveReserveAndRecommit(*runtime.memory());
  const bool protection =
      DeferredWatchesSurviveProtectionChanges(*runtime.memory());
  const bool failed_protection =
      FailedProtectionPreservesDeferredWatches(*runtime.memory());
  const bool scribble = HeapScribbleInvalidatesDeferredWatches(*runtime.memory());
  const bool refresh_watches =
      RefreshNotifiesOnlyDiscardedCpuPages(*runtime.memory(), false);
  const bool trace_watches =
      RefreshNotifiesOnlyDiscardedCpuPages(*runtime.memory(), true);
  const bool vertex_buffers =
      VertexBuffersAreRequestedAfterGuestWrites(*runtime.memory());
  if (!heap_bounds || !cpu_only || !multiple_ranges || !no_stale_pages ||
      !cpu_invalidation || !texture_snapshots || !allocation_invalidation ||
      !deferred_fixed || !deferred_any || !deferred_range || !deferred_64k ||
      !deferred_16m || !recommit || !protection || !failed_protection || !scribble ||
      !refresh_watches || !trace_watches || !vertex_buffers) {
    return EXIT_FAILURE;
  }
  std::puts("Shared-memory refresh checks passed.");
  return EXIT_SUCCESS;
}
