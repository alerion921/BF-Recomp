// Compiled into GameDlc (Title Update 6). Room for maps with more objects than BFBC2's own.
//
// What the renderer makes of a visible object for one frame (its place, its parts' places, what it is drawn with) comes
// out of one block of memory: 0xA0 to 0x110 bytes for each object, and 0x60 more for each part of one that can break.
// The block is 3 MB at 0x83A0A400, among the game's own variables. sub_833A7458 makes the pool of it: +0 the block, +4
// its length, +8 the alignment (u16), +0xA set when the block must be freed (u16), +0xC how much is used. None of the
// seven places that take from it (sub_833B29C8, sub_833B40F0, sub_833B4468 twice, sub_833B53A8, sub_833B78C8,
// sub_833BC300) looks at the length, and WorldRender.MemoryBufferSize, which should set it, is read by nobody.
//
// BFBC2's largest level has 8400 objects, Battlefield 3's have up to 12100. What does not fit is written over the game's
// own variables behind the block. The pool gets a longer one here, from the memory that the program keeps apart from the
// title's 512 MB.
//
// The world's tables of objects by number (below) are what crashed Strike at Karkand half a second after it was loaded,
// 28 Dec 2026.
#include "bfbc2_recomp_init.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdint>

#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging/log_category.h>
#include <rex/ppc/recompiled_code.h>

#include "bfbc2_settings_access.h"

namespace {
constexpr uint32_t kGameBlock = 0x83A0A400;
constexpr uint32_t kBlockSize = 16u << 20;
constexpr uint32_t kPool = 0x78;  // of the renderer

// One for the whole run: the game makes the pool again with every renderer, always of the same block.
uint32_t LongerBlock() {
  static const uint32_t address = [] {
    auto* memory = REX_GUEST_MEMORY();
    if (!memory) return 0u;
    auto made = memory->Allocate(kBlockSize, 4096, rex::kernel::GuestProtect::kReadWrite, rex::kernel::GuestHeap::kSystem);
    if (!made) REXLOG_ERROR("[BigMaps] no memory for the renderer's objects: maps with many of them will crash");
    return made ? static_cast<uint32_t>(*made) : 0u;
  }();
  return address;
}

// What is drawn in a frame takes about 280 bytes a draw from a second pool. This one is checked, but the game goes on
// with address 0 when it is empty. 3.2 MB are enough for 12000 draws; Karkand had 8900 without breakable walls.
constexpr uint32_t kDrawMemory = 0x88, kDrawMemorySize = 5u << 20;  // ShaderSystem.FrameMemoryBufferSize

// Each frame's list of visible objects that are in no cull tree (all of a converted map's): of the list's owner +0x336C
// its length, +0x3370 how many are in it, +0x3374 where it is; 32 bytes each. The game never compares the first two.
constexpr uint32_t kListLength = 0x336C, kListCount = 0x3370;
// Before that, an object is left out that takes up less of the picture than its mesh says: +0x70 of the caller's own copy
// of the object, 0.02 for 2 % of the picture's width or height, 0 for WorldRender.MinScreenArea, -1 for never. Soldiers,
// tanks, helicopters and weapons have -1, so what the player chooses for the rest hides none of them.
constexpr uint32_t kSmallest = 0x70;

// The setting, looked up now and then: some ten thousand objects a frame ask for it, from several threads.
float ObjectDistance() {
  thread_local uint32_t asked = 0;
  thread_local float distance = 1.0f;
  if (asked++ % 4096 == 0)
    distance = std::clamp(float(bfbc2::ReadSetting<double>("bfbc2.bfbc2_object_distance", 1.0)), 0.5f, 3.0f);
  return distance;
}

// A world's objects by number: +4 a table of chains, +8 how many chains, +0xC how many objects, +0x10 how many objects a
// chain may have before the table is made longer: 10000 (sub_831FB1E0, sub_831FB280). The first one is made while the
// world is empty and has 2 chains, with memory for 3 numbers. With the 20001st object the game makes it 5 chains long
// (sub_831F4498) and takes the same memory again, so it writes over what lies behind it. Karkand has 22401 with its
// breakable walls (log 141). Every later table has as many chains as there
// are objects. So the first is never made longer here, and gets 4096 chains: with two, every search while the level is
// loaded goes through thousands of objects.
constexpr double kObjectsInChain = 100000.0;
constexpr uint32_t kFirstChains = 4096;
}  // namespace

REX_EXTERN(__imp__sub_833A0F18);
REX_HOOK_RAW(sub_833A0F18) {
  const uint32_t owner = REX_LOAD_U32(ctx.r3.u32);
  const uint32_t length = REX_LOAD_U32(owner + kListLength), count = REX_LOAD_U32(owner + kListCount);
  if (count >= length) {
    static std::atomic<bool> told{false};
    if (!told.exchange(true)) REXLOG_WARN("[BigMaps] more than {} visible objects: the rest is not drawn", length);
    return;
  }
  const uint32_t object = ctx.r4.u32;
  const float smallest = std::bit_cast<float>(uint32_t(REX_LOAD_U32(object + kSmallest)));
  if (smallest > 0.0f) REX_STORE_U32(object + kSmallest, std::bit_cast<uint32_t>(smallest / ObjectDistance()));
  __imp__sub_833A0F18(ctx, base);
}

REX_EXTERN(__imp__sub_831FB1E0);  // (table, for how many objects)
REX_HOOK_RAW(sub_831FB1E0) {
  if (ctx.r4.u32 <= 1) ctx.r4.u64 = kFirstChains;
  __imp__sub_831FB1E0(ctx, base);
}

REX_EXTERN(__imp__sub_831F6C78);  // (table, how many objects a chain may have)
REX_HOOK_RAW(sub_831F6C78) {
  ctx.f1.f64 = std::max(ctx.f1.f64, kObjectsInChain);
  __imp__sub_831F6C78(ctx, base);
}

REX_EXTERN(__imp__sub_831F6CF0);
REX_HOOK_RAW(sub_831F6CF0) {
  ctx.f1.f64 = std::max(ctx.f1.f64, kObjectsInChain);
  __imp__sub_831F6CF0(ctx, base);
}

REX_EXTERN(__imp__sub_833A7458);
REX_HOOK_RAW(sub_833A7458) {
  const uint32_t renderer = ctx.r3.u32;
  __imp__sub_833A7458(ctx, base);
  const uint32_t pool = renderer ? uint32_t(REX_LOAD_U32(renderer + kPool)) : 0;
  if (!pool || uint32_t(REX_LOAD_U32(pool)) != kGameBlock) return;
  const uint32_t block = LongerBlock();
  if (!block) return;
  REX_STORE_U32(pool, block);
  REX_STORE_U32(pool + 4, kBlockSize);
  REXLOG_INFO("[BigMaps] the renderer's objects get {} MB at {:#x}", kBlockSize >> 20, block);
}

// The defaults of the shader system's settings, before a settings file changes them.
REX_EXTERN(__imp__sub_8355BFC0);
REX_HOOK_RAW(sub_8355BFC0) {
  const uint32_t settings = ctx.r3.u32;
  __imp__sub_8355BFC0(ctx, base);
  if (!settings) return;
  const uint32_t size = REX_LOAD_U32(settings + kDrawMemory);
  REX_STORE_U32(settings + kDrawMemory, std::max(size, kDrawMemorySize));
}
