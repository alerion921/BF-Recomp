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
#include <cmath>
#include <cstdint>

#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging/log_category.h>
#include <rex/ppc/recompiled_code.h>

#include "bfbc2_cull.h"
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
// Before that, an object is left out that takes up less of the picture than it says: +0x70 of the caller's own copy of
// the object, 0.02 for 2 % of the picture's width or height, -1 for WorldRender.MinScreenArea (the owner's +0x3330; the
// game's Game.cfg says 0.015). Everything of a converted map had -1 (log 147): the converted meshes named the game's own
// settings, whatever their DBX said. Any other number below 0 leaves out nothing (bfbc2_cull.cpp).
constexpr uint32_t kSmallest = 0x70;

// The setting, looked up now and then: some ten thousand objects a frame ask for it, from several threads.
float ObjectDistance() {
  thread_local uint32_t asked = 0;
  thread_local float distance = 1.0f;
  if (asked++ % 4096 == 0)
    distance = std::clamp(float(bfbc2::ReadSetting<double>("bfbc2.bfbc2_object_range", 1.0)), 0.5f, 2.0f);
  return distance;
}

// The objects of a level that never move are in trees of their own, looked through by another job (sub_831F8740, of its
// job +0xF784 the size for objects that name none, 0.015, and +0xF788 what the level's weather makes of the others'). The
// sizes were chosen for 720 lines and 55 degrees of view. In a wider view and a sharper picture one sees things come and
// go, also while standing still, since a thing is larger at the edge of the picture than in the middle. So these are
// drawn twice as far away.
constexpr uint32_t kSmallestStill = 0xF784, kSmallestScale = 0xF788, kSmallestOther = 0x3330;
constexpr float kFurther = 2.0f;
constexpr float kUnnamed = -1.0f;

// That size only counts for the player's own view: the game draws an object into the shadow maps however small it is, and
// with it all of a converted map's small things far away. On Karkand 3850 of 9200 draws read no texture (log 145). So
// an object casts no shadow (the owner's +0x3318: all views but the player's) when its largest side is less than this
// part of its distance, 1 m at 25 m. The distance is along the view, so what stands beside the player always casts one.
constexpr float kSmallestShadow = 0.04f;
constexpr uint32_t kOtherViews = 0x3318, kViewProjection = 0x3100, kPlace = 0x20, kLists = 0x3374;

float Number(uint8_t* base, uint32_t address) { return std::bit_cast<float>(uint32_t(REX_LOAD_U32(address))); }

bool ShadowTooSmall(uint8_t* base, uint32_t owner, uint32_t object) {
  float side = 0, place[3] = {};
  for (uint32_t axis = 0; axis < 3; ++axis) {
    const float low = Number(base, object + 4 * axis), high = Number(base, object + 16 + 4 * axis);
    float scale = 0;
    for (uint32_t i = 0; i < 3; ++i) {
      const float along = Number(base, object + kPlace + 16 * axis + 4 * i);
      scale += along * along;
      place[i] += (low + high) * 0.5f * along;
    }
    side = std::max(side, (high - low) * std::sqrt(scale));
  }
  float away = Number(base, owner + kViewProjection + 60);
  for (uint32_t i = 0; i < 3; ++i)
    away += (place[i] + Number(base, object + kPlace + 48 + 4 * i)) * Number(base, owner + kViewProjection + 16 * i + 12);
  return side < kSmallestShadow / ObjectDistance() * std::abs(away);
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

bfbc2::SizeRule bfbc2::MakeSizeRule(uint8_t* base, uint32_t owner) {
  SizeRule rule;
  float rows[4][4];
  for (uint32_t i = 0; i < 16; ++i) rows[i / 4][i % 4] = Number(base, owner + kViewProjection + 4 * i);
  for (uint32_t i = 0; i < 4; ++i) rule.depth[i] = rows[i][3];
  const auto column = [&rows](uint32_t c) { return std::hypot(rows[0][c], rows[1][c], rows[2][c]); };
  rule.along = column(3);
  rule.widest = std::max(column(0), column(1)) + rule.along;
  rule.other = Number(base, owner + kSmallestOther);
  rule.distance = ObjectDistance();
  return rule;
}

// Two points of the thing that are in the picture are less than 2 * radius * widest / (the nearest one's distance)
// apart, of the 2 that the picture is wide and high.
bool bfbc2::SizeRule::TooSmall(const float* middle, float radius, float smallest, bool casts) const {
  const float size = smallest == kUnnamed ? other : smallest;
  if (!(size > 0.0f)) return false;
  const float away = middle[0] * depth[0] + middle[1] * depth[1] + middle[2] * depth[2] + depth[3];
  const float nearest = std::abs(away) - radius * along;
  if (!(nearest > 0.0f)) return false;
  if (radius * widest >= size / distance * nearest) return false;
  return !casts || 2.0f * radius < kSmallestShadow / distance * nearest;
}

// How small a model may become: MinScreenArea of its mesh's settings. The game takes for granted that there are any. A
// converted mesh names settings of the Map Converter's own, and when those were not found the game would read address 0.
REX_EXTERN(__imp__sub_82CEB528);
REX_HOOK_RAW(sub_82CEB528) {
  const uint32_t used = REX_LOAD_U32(ctx.r3.u32 + 0xF4), mesh = used ? uint32_t(REX_LOAD_U32(used)) : 0;
  if (!mesh || !uint32_t(REX_LOAD_U32(mesh + 0x58))) {
    ctx.f1.f64 = kUnnamed;
    return;
  }
  __imp__sub_82CEB528(ctx, base);
}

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
  const float size = smallest == kUnnamed ? Number(base, owner + kSmallestOther) : smallest;
  if (size > 0.0f) REX_STORE_U32(object + kSmallest, std::bit_cast<uint32_t>(size / ObjectDistance()));
  __imp__sub_833A0F18(ctx, base);
  // What it put in the list: +4 the views that draw the object.
  if (smallest == 0.0f || uint32_t(REX_LOAD_U32(owner + kListCount)) != count + 1) return;
  const uint32_t entry = REX_LOAD_U32(owner + kLists) + 32 * count;
  const uint32_t views = REX_LOAD_U16(entry + 4), others = REX_LOAD_U32(owner + kOtherViews);
  if (!(views & others) || !ShadowTooSmall(base, owner, object)) return;
  if (views & ~others) REX_STORE_U16(entry + 4, uint16_t(views & ~others));
  else REX_STORE_U32(owner + kListCount, count);
}

REX_EXTERN(__imp__sub_831F8740);  // (the job)
REX_HOOK_RAW(sub_831F8740) {
  const uint32_t places[] = {ctx.r3.u32 + kSmallestStill, ctx.r3.u32 + kSmallestScale};
  const uint32_t before[] = {REX_LOAD_U32(places[0]), REX_LOAD_U32(places[1])};
  for (int i = 0; i < 2; ++i)
    REX_STORE_U32(places[i], std::bit_cast<uint32_t>(std::bit_cast<float>(before[i]) / (kFurther * ObjectDistance())));
  __imp__sub_831F8740(ctx, base);
  for (int i = 0; i < 2; ++i) REX_STORE_U32(places[i], before[i]);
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
