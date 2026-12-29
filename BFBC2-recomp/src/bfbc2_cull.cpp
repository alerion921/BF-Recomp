// Compiled into GameDlc (Title Update 6). The search for the visible objects in the world's trees, once a frame.
//
// The game keeps everything that is in none of a level's own trees (all of a converted map's objects) in trees of two:
// 144 bytes a node, +96 a sphere around all that is in it, +120 and +124 how many nodes further its two branches are, +138
// bit 0 a leaf, +120 then the object, +130 its kinds, +138 bit 3 left out. sub_833A7B80(node r3, list r4, kinds r5, state
// r6) looks at a node's sphere (sub_833A1748) in each view, the player's and those of the shadow maps, and goes on with
// the branches of what is not outside of all. Before that it copies every node to its stack, as the PlayStation 3's
// version had to. Karkand has 22000 objects, and the main thread waited 4 ms a frame for this and what belongs to it
// (profile of 28 December 2026, log 146).
//
// The state: +0x2000 the views, 0x180 bytes each, with six planes at +0xF0; +0x2008 how many; +0x2010 the views that the
// branch is outside of and +0x2018 those it is all inside of, both in the upper half of 64 bits; +0x2020 0; +0x2024 the
// views that see it; +0x2028 how deep the search is. Here the planes are read once, a node's sphere is tested where it
// is, and only a leaf that is seen is copied, since bfbc2_big_maps.cpp changes the copy.
//
// Objects that vanished for a single frame, trees and hills above all (Karkand and Valparaiso, 28 December 2026): how much
// of the picture an object takes up is measured on the part of it that is inside the picture, so with every turn of the
// mouse those near the limit fell below it and came back in the next frame (550 of 1500 searches of log 147 lacked one
// that the searches before and after had). An object that has been seen is now only left out when it has been too small
// for kStays frames on end, here and in the level's own trees (sub_831F8740), and stays for kHeld frames whatever the
// view says.
#include "bfbc2_recomp_init.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>

#include <smmintrin.h>

#include <rex/ppc/recompiled_code.h>

#include "bfbc2_cull.h"
#include "bfbc2_tick_frame.h"

REX_EXTERN(sub_833A0F18);  // (list, object, state): puts an object into the list if a view needs it

namespace {
constexpr uint32_t kNode = 144;
constexpr uint32_t kViews = 0x2000, kViewCount = 0x2008, kOutside = 0x2010, kInside = 0x2018, kZero = 0x2020,
                   kSeen = 0x2024;
constexpr uint32_t kViewSize = 0x180, kPlanes = 0xF0;
constexpr uint32_t kMostViews = 32;
constexpr uint32_t kFrame = 0x100, kCopy = 0x60;  // our guest stack frame and the leaf's copy in it
static_assert(kCopy + kNode <= kFrame);

constexpr uint32_t kStays = 12, kHeld = 3;
constexpr float kNeverTooSmall = -2.0f;
constexpr uint32_t kListCount = 0x3370, kLists = 0x3374, kShadowViews = 0x3318;  // of the list's owner

float Number(uint8_t* base, uint32_t address) { return std::bit_cast<float>(uint32_t(REX_LOAD_U32(address))); }

// Which objects the player has just seen: the object's address in the upper half, then the frame (24 bits) and which of
// the player's views had it. Only what is seen is written, some thousand objects, so few share a place. From any thread.
constexpr uint32_t kSeenBits = 16;
std::array<std::atomic<uint64_t>, 1u << kSeenBits> g_seen;
struct LastSeen {
  uint32_t views = 0, age = 0;  // frames ago; nothing when that is too long
};
std::atomic<uint64_t>& SeenAt(uint32_t object) { return g_seen[(object * 0x9E3779B1u) >> (32 - kSeenBits)]; }
LastSeen SeenBefore(uint32_t object, uint32_t frame) {
  const uint64_t last = SeenAt(object).load(std::memory_order_relaxed);
  const uint32_t age = (frame - (uint32_t(last) >> 8)) & 0xFFFFFF;
  if (uint32_t(last >> 32) != object || !age || age > kStays) return {};
  return {uint32_t(last) & 0xFF, age};
}
void SeenNow(uint32_t object, uint32_t frame, uint32_t views) {
  SeenAt(object).store(uint64_t(object) << 32 | uint64_t(frame & 0xFFFFFF) << 8 | (views & 0xFF), std::memory_order_relaxed);
}

struct Search {
  PPCContext& ctx;
  uint8_t* base;
  uint32_t list, state, kinds, frame;
  uint32_t views = 0;
  // Each view's planes, one coordinate of four planes together; the last two planes twice.
  struct Planes {
    __m128 x[2], y[2], z[2], w[2];
  };
  std::array<Planes, kMostViews> planes;
  uint32_t owner = 0, main_views = 0;  // the player's own, of all views
  uint32_t now = 0;                    // the frame
  bfbc2::SizeRule sizes{};

  // The entry that the game's function made for the object, or 0.
  uint32_t Put(uint32_t node, uint32_t inside, uint32_t seen, bool never_too_small) {
    std::memcpy(REX_RAW_ADDR(frame + kCopy), REX_RAW_ADDR(node), kNode);
    if (never_too_small) REX_STORE_U32(frame + kCopy + 112, std::bit_cast<uint32_t>(kNeverTooSmall));
    REX_STORE_U64(state + kInside, uint64_t(inside) << 32);
    REX_STORE_U32(state + kZero, 0);
    REX_STORE_U32(state + kSeen, seen);
    const uint32_t count = REX_LOAD_U32(owner + kListCount);
    ctx.r3.u64 = list;
    ctx.r4.u64 = frame + kCopy;
    ctx.r5.u64 = state;
    sub_833A0F18(ctx, base);
    return uint32_t(REX_LOAD_U32(owner + kListCount)) == count ? 0 : REX_LOAD_U32(owner + kLists) + 32 * count;
  }

  void Leaf(uint32_t node, uint32_t object, uint32_t inside, uint32_t seen, const float* middle, float radius) {
    const LastSeen last = main_views ? SeenBefore(object, now) : LastSeen{};
    const uint32_t had = last.views & main_views;
    const bool stays = had != 0;
    if (!stays) {
      // Most of what a wide view reaches is far too small, and the game's function takes long to find out.
      float corner = 0;
      for (uint32_t axis = 0; axis < 3; ++axis) {
        const float side = Number(base, node + 16 + 4 * axis) - Number(base, node + 4 * axis);
        corner += side * side;
      }
      if (sizes.TooSmall(middle, std::max(radius, 0.51f * std::sqrt(corner)), Number(base, node + 112),
                         (seen & ~main_views) != 0)) {
        return;
      }
    }
    const uint32_t entry = Put(node, inside, seen, false);
    const uint32_t in = entry ? uint32_t(REX_LOAD_U16(entry + 4)) : 0;
    if (in & main_views) {
      SeenNow(object, now, in & main_views);
    } else if (stays) {
      if (entry) REX_STORE_U32(owner + kListCount, uint32_t(REX_LOAD_U32(owner + kListCount)) - 1);
      const uint32_t held = last.age <= kHeld ? had : 0;
      Put(node, inside | held, seen | held, true);
    }
  }

  void Node(uint32_t node, uint32_t outside, uint32_t inside) {
    const uint32_t flags = REX_LOAD_U8(node + 138);
    const uint32_t first = REX_LOAD_U32(node + 120);
    const bool leaf = flags & 1;
    if (leaf && ((flags & 8) || !first || !(REX_LOAD_U16(node + 130) & kinds))) return;
    const __m128i swap = _mm_set_epi8(12, 13, 14, 15, 8, 9, 10, 11, 4, 5, 6, 7, 0, 1, 2, 3);
    const __m128 sphere = _mm_castsi128_ps(
        _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(REX_RAW_ADDR(node + 96))), swap));
    const __m128 x = _mm_shuffle_ps(sphere, sphere, 0x00), y = _mm_shuffle_ps(sphere, sphere, 0x55),
                 z = _mm_shuffle_ps(sphere, sphere, 0xAA), radius = _mm_shuffle_ps(sphere, sphere, 0xFF);
    const __m128 behind = _mm_xor_ps(radius, _mm_set1_ps(-0.0f));
    uint32_t seen = 0;
    for (uint32_t i = 0; i < views; ++i) {
      const uint32_t view = 1u << i;
      if (outside & view) continue;
      if (inside & view) {
        seen |= view;
        continue;
      }
      const Planes& p = planes[i];
      const auto distance = [&](int k) {
        return _mm_add_ps(_mm_add_ps(_mm_mul_ps(p.x[k], x), _mm_mul_ps(p.y[k], y)),
                          _mm_add_ps(_mm_mul_ps(p.z[k], z), p.w[k]));
      };
      const __m128 d0 = distance(0), d1 = distance(1);
      if (_mm_movemask_ps(_mm_or_ps(_mm_cmpgt_ps(d0, radius), _mm_cmpgt_ps(d1, radius)))) {
        outside |= view;
        continue;
      }
      seen |= view;
      if (!_mm_movemask_ps(_mm_or_ps(_mm_cmpge_ps(d0, behind), _mm_cmpge_ps(d1, behind)))) inside |= view;
    }
    if (!seen) return;
    if (leaf) {
      alignas(16) float middle[4];
      _mm_store_ps(middle, sphere);
      return Leaf(node, first, inside, seen, middle, middle[3]);
    }
    if (first) Node(node + first * kNode, outside, inside);
    if (const uint32_t second = REX_LOAD_U32(node + 124)) Node(node + second * kNode, outside, inside);
  }
};
}  // namespace

REX_EXTERN(__imp__sub_833A7B80);
REX_HOOK_RAW(sub_833A7B80) {
  const uint32_t node = ctx.r3.u32, list = ctx.r4.u32, state = ctx.r6.u32;
  const uint32_t views = REX_LOAD_U32(state + kViewCount);
  if (views > kMostViews) return __imp__sub_833A7B80(ctx, base);
  Search search{.ctx = ctx, .base = base, .list = list, .state = state,
                .kinds = REX_LOAD_U32(REX_LOAD_U32(ctx.r5.u32)), .frame = ctx.r1.u32 - kFrame, .views = views};
  const uint32_t table = REX_LOAD_U32(state + kViews);
  for (uint32_t i = 0; i < views; ++i) {
    alignas(16) float planes[4][8];
    for (uint32_t p = 0; p < 8; ++p) {
      const uint32_t plane = table + i * kViewSize + kPlanes + 16 * (p < 6 ? p : p - 2);
      for (uint32_t c = 0; c < 4; ++c) planes[c][p] = Number(base, plane + 4 * c);
    }
    for (int half = 0; half < 2; ++half) {
      search.planes[i].x[half] = _mm_load_ps(&planes[0][4 * half]);
      search.planes[i].y[half] = _mm_load_ps(&planes[1][4 * half]);
      search.planes[i].z[half] = _mm_load_ps(&planes[2][4 * half]);
      search.planes[i].w[half] = _mm_load_ps(&planes[3][4 * half]);
    }
  }
  search.owner = REX_LOAD_U32(list);
  const uint32_t all = views < 32 ? (1u << views) - 1 : ~0u, others = REX_LOAD_U32(search.owner + kShadowViews);
  search.main_views = all & ~others;
  search.now = bfbc2::CurrentTickFrame().frame;
  search.sizes = bfbc2::MakeSizeRule(base, search.owner);
  // A stack frame for the game's function that is called for each leaf, as its own caller had one.
  const uint64_t link = ctx.lr, stack = ctx.r1.u64;
  ctx.r1.u64 = search.frame;
  REX_STORE_U32(ctx.r1.u32, uint32_t(stack));
  search.Node(node, uint32_t(uint64_t(REX_LOAD_U64(state + kOutside)) >> 32),
              uint32_t(uint64_t(REX_LOAD_U64(state + kInside)) >> 32));
  REX_STORE_U64(state + kInside, 0);
  REX_STORE_U32(state + kSeen, 0);
  ctx.r1.u64 = stack;
  ctx.lr = link;
  ctx.r3.u64 = 0;
}

// --- The level's own trees --------------------------------------------------------------------------------------------
// sub_831F7690(job, views, number, list, and four parts of a table in v67 to v71) tests one object of a level that never
// moves: 12 bytes at the job's +0x250 for each, +4 how small it may become, which times the job's +0xF788 is what counts.
// The job's +0x25C are the views that are not the player's. sub_831F6E98(list, entry) puts it into the list, +4 of the
// entry the views that have it.
namespace {
constexpr uint32_t kObjects = 0x250, kObjectSize = 12, kNotThePlayers = 0x25C, kScale = 0xF788;
struct Still {
  bool looking = false;     // sub_831F7690 is at work for one that was seen a moment ago
  bool shown = false;
  uint32_t others = 0;
};
thread_local Still t_still;
}  // namespace

REX_EXTERN(__imp__sub_831F6E98);
REX_HOOK_RAW(sub_831F6E98) {
  const uint32_t views = REX_LOAD_U16(ctx.r4.u32 + 4);
  if (views & ~t_still.others) {
    t_still.shown = true;
  } else if (t_still.looking) {
    return;  // only its shadow: asked again below
  }
  __imp__sub_831F6E98(ctx, base);
}

REX_EXTERN(__imp__sub_831F7690);
REX_HOOK_RAW(sub_831F7690) {
  const uint32_t job = ctx.r3.u32, views = ctx.r4.u32, number = ctx.r5.u32, list = ctx.r6.u32;
  const uint32_t others = REX_LOAD_U32(job + kNotThePlayers);
  if (!(views & ~others & 0xFFFF)) {
    t_still = {.others = others};
    return __imp__sub_831F7690(ctx, base);
  }
  const uint32_t frame = bfbc2::CurrentTickFrame().frame;
  const uint32_t place = REX_LOAD_U32(job + kObjects) + number * kObjectSize;
  const bool stays = SeenBefore(place, frame).age != 0;
  t_still = {.looking = stays, .others = others};
  __imp__sub_831F7690(ctx, base);
  if (t_still.shown) {
    SeenNow(place, frame, 1);
  } else if (stays) {
    t_still = {.others = others};
    const uint32_t scale = REX_LOAD_U32(job + kScale);
    REX_STORE_U32(job + kScale, 0);
    ctx.r3.u64 = job;
    ctx.r4.u64 = views;
    ctx.r5.u64 = number;
    ctx.r6.u64 = list;
    __imp__sub_831F7690(ctx, base);
    REX_STORE_U32(job + kScale, scale);
  }
  t_still = {};
}
