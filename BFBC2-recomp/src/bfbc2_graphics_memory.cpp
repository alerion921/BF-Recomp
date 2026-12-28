// Compiled into GameDlc (Title Update 6). Keeps room in the console's 512 MB for what only fits there.
//
// Textures, meshes, shaders and the shadow maps have to lie in physical memory, and the game goes on with address 0
// when they get none. Its general memory (objects, documents, animations, sounds) takes blocks from the same 512 MB:
// sub_82B75AD0 asks XPhysicalAlloc (sub_8321A1C8) first, and only when nothing is left VirtualAlloc (sub_82B72B70). It
// notes which of the two a block is from and gives it back the right way. On the console that order costs nothing, here
// it is the wrong one: ordinary memory does not count against the 512 MB (runtime.title_memory_mb is 0).
//
// Strike at Karkand with the weapons of every DLC was the first level that filled them: 448 MB of files, where 428 had
// gone well. The general memory had it all when the match began, and the shadow maps (12 MB) and what draws the objects
// got nothing: a read of 0x4 in sub_82B628D0 (log 158, 28 December 2026). So the general memory stops asking for
// physical blocks a little earlier now, and goes on the way that the game has for it.
//
// Sounds are the one thing in it that the hardware reads itself. The XMA decoder is given a physical address, which
// ordinary memory has not. sub_8322F1F0(contexts, number, data, bytes) hands the decoder its next piece, in the first of
// its two places that is free. Data from ordinary memory is copied to a physical block that belongs to the place.
#include "bfbc2_recomp_init.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <unordered_map>

#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging/log_category.h>
#include <rex/ppc/recompiled_code.h>

namespace {
constexpr uint64_t kMegabyte = 1u << 20;
constexpr uint64_t kPhysical = 512 * kMegabyte;
// What the general memory leaves alone: a level's last textures, the shadow maps, the streamed weapons.
constexpr uint64_t kKept = 96 * kMegabyte;
constexpr uint32_t kFirstPhysical = 0xA0000000;  // the addresses below are ordinary memory

std::atomic<uint64_t> g_used{0};
std::mutex g_mutex;
std::unordered_map<uint32_t, uint32_t> g_blocks;  // the physical blocks that are out, and how long they are
std::atomic<bool> g_told{false};
thread_local bool t_general = false;  // sub_82B75AD0 is asking

// XPhysicalAlloc's pages: 16 MB, 64 KB or 4 KB.
uint32_t WholePages(uint32_t size, uint32_t protect) {
  const uint64_t page = protect & 0x80000000 ? 16 * kMegabyte : protect & 0x20000000 ? 65536 : 4096;
  return static_cast<uint32_t>((size + page - 1) / page * page);
}

// The physical copy for one place of a decoder. Its data was played when the place is free again.
uint32_t CopyFor(uint32_t place, uint32_t size) {
  struct Copy {
    uint32_t address = 0, size = 0;
  };
  static std::mutex mutex;
  static std::unordered_map<uint32_t, Copy> copies;
  std::lock_guard lock(mutex);
  Copy& copy = copies[place];
  if (copy.size >= size) return copy.address;
  auto* memory = REX_GUEST_MEMORY();
  if (!memory) return 0;
  const uint32_t wanted = std::bit_ceil(std::max<uint32_t>(size, 65536));
  auto made = memory->Allocate(wanted, 65536, rex::kernel::GuestProtect::kReadWrite, rex::kernel::GuestHeap::kPhysical);
  if (!made) return 0;
  if (copy.address) (void)memory->Free(copy.address);
  copy = {static_cast<uint32_t>(*made), wanted};
  return copy.address;
}
}  // namespace

REX_EXTERN(__imp__sub_82B75AD0);
REX_HOOK_RAW(sub_82B75AD0) {
  const bool before = t_general;
  t_general = true;
  __imp__sub_82B75AD0(ctx, base);
  t_general = before;
}

REX_EXTERN(__imp__sub_8321A1C8);
REX_HOOK_RAW(sub_8321A1C8) {
  const uint32_t size = WholePages(ctx.r3.u32, ctx.r6.u32);
  const uint64_t used = g_used.load(std::memory_order_relaxed);
  if (t_general && used + size > kPhysical - kKept) {
    if (!g_told.exchange(true, std::memory_order_relaxed)) {
      REXLOG_INFO("[Memory] {} of 512 MB are in use: the game's general memory goes on in ordinary memory", used / kMegabyte);
    }
    ctx.r3.u64 = 0;
    return;
  }
  __imp__sub_8321A1C8(ctx, base);
  if (!ctx.r3.u32) return;
  std::lock_guard lock(g_mutex);
  uint32_t& block = g_blocks[ctx.r3.u32];
  g_used += uint64_t(size) - block;
  block = size;
}

// XPhysicalFree(address)
REX_EXTERN(__imp__sub_8321A250);
REX_HOOK_RAW(sub_8321A250) {
  {
    std::lock_guard lock(g_mutex);
    if (const auto block = g_blocks.find(ctx.r3.u32); block != g_blocks.end()) {
      g_used -= block->second;
      g_blocks.erase(block);
      if (g_used.load(std::memory_order_relaxed) < kPhysical - 2 * kKept) g_told = false;  // the next level says it again
    }
  }
  __imp__sub_8321A250(ctx, base);
}

REX_EXTERN(__imp__sub_8322F1F0);
REX_HOOK_RAW(sub_8322F1F0) {
  const uint32_t data = ctx.r5.u32, size = ctx.r6.u32;
  if (!data || !size || data >= kFirstPhysical) {
    __imp__sub_8322F1F0(ctx, base);
    return;
  }
  const uint32_t record = REX_LOAD_U32(ctx.r3.u32 + 8) + ctx.r4.u32 * 96;
  const uint32_t taken = (REX_LOAD_U32(record) >> 20) & 3;  // a bit for each of the two places
  if (taken == 3) {
    __imp__sub_8322F1F0(ctx, base);  // it says so itself
    return;
  }
  const uint32_t place = record + 84 + (taken & 1 ? 4 : 0);  // where the library notes the data's address
  auto* memory = REX_GUEST_MEMORY();
  const uint32_t copy = CopyFor(place, size);
  if (!memory || !copy || !memory->CopyTo(copy, std::span(reinterpret_cast<const std::byte*>(base + data), size))) {
    ctx.r3.u64 = 0xFFFFFFFF80070005ull;  // as when both places are taken: this piece is not played
    return;
  }
  ctx.r5.u64 = copy;
  __imp__sub_8322F1F0(ctx, base);
  if (!ctx.r3.s32) REX_STORE_U32(place, data);
}
