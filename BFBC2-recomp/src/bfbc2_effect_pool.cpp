// Compiled into GameDlc (Title Update 6). A particle whose body the level did not register must not crash the game.
//
// Debris that bounces off the ground (planks, bricks, sheets, a rocket launcher's legs) has a Havok body. Every level
// lists the bodies of its particles in its EmitterSystem document (HavokMeshes: the body, how many at once), and the
// emitter manager makes that many of each when the level starts: +0x108 to +0x10C of it 8 bytes for each, sorted, +0
// the body's asset, +4 its slots: +0 how many (behind a pointer), +4 the slots, 16 bytes each, +0 the body made, +12
// (u16) how often the slot was used. sub_82F5E508(manager, emitter, ...) looks the emitter's asset up (emitter +4 its
// template, +156 of it the asset) and takes a slot; what it gives back, 0 for no body, goes into the particle, which is
// drawn either way. The pieces of a wreck (a mesh with parts by name) use the list's entry for no asset instead, and
// their body is made then and there.
//
// The search does not check whether the asset was found: for one that the level does not list it reads the entry behind
// the last, memory that belongs to nobody. EA's levels list all that they use, but weapons, vehicles and breakable
// things from other levels bring emitters that the level they are played on does not know. That ended two Rush matches
// on Strike at Karkand, 28 December 2026 (logs 150 and 151). Such a particle now flies without a body.
//
// The body of a wreck's piece can be 0 when the world has no room for another. The slot counts as used all the same,
// and the next search asks the body in it where it is: address 0. Such a slot counts as never used here.
#include "bfbc2_recomp_init.h"

#include <atomic>
#include <cstdint>

#include <rex/logging/log_category.h>
#include <rex/ppc/recompiled_code.h>

REX_EXTERN(sub_835882A8);  // (out, template): the mesh of an emitter

namespace {
constexpr uint32_t kBodies = 0x108, kBodiesEnd = 0x10C;

bool Listed(uint8_t* base, uint32_t manager, uint32_t body) {
  const uint32_t end = REX_LOAD_U32(manager + kBodiesEnd);
  for (uint32_t entry = REX_LOAD_U32(manager + kBodies); entry < end; entry += 8) {
    if (uint32_t(REX_LOAD_U32(entry)) == body) return true;
  }
  return false;
}

// Whether the emitter throws the parts of a mesh, asked the way sub_82F5E508 does. Leaves the registers as they are.
bool ThrowsParts(PPCContext& ctx, uint8_t* base, uint32_t emitter) {
  const PPCContext before = ctx;
  const uint32_t stack = ctx.r1.u32;
  ctx.r1.u64 = stack - 0x100;
  REX_STORE_U32(ctx.r1.u32, stack);
  ctx.r3.u64 = ctx.r1.u32 + 0x50;
  ctx.r4.u64 = emitter;
  sub_835882A8(ctx, base);
  const uint32_t mesh = REX_LOAD_U32(ctx.r3.u32);
  const uint32_t parts = REX_LOAD_U32(REX_LOAD_U32(mesh));
  ctx.r3.u64 = mesh;
  ctx.ctr.u64 = parts;
  REX_CALL_INDIRECT_FUNC(parts);
  const bool any = ctx.r3.u32 != 0;
  ctx = before;
  return any;
}
}  // namespace

REX_EXTERN(__imp__sub_82F5E508);
REX_HOOK_RAW(sub_82F5E508) {
  const uint32_t manager = ctx.r3.u32, emitter = REX_LOAD_U32(ctx.r4.u32 + 4), body = REX_LOAD_U32(emitter + 156);
  if (!Listed(base, manager, body) && (!Listed(base, manager, 0) || !ThrowsParts(ctx, base, emitter))) {
    ctx.r3.u64 = 0;
    static std::atomic<uint32_t> told{0};
    if (told.fetch_add(1, std::memory_order_relaxed) < 5) {
      REXLOG_INFO("[Effects] a particle's body {:08X} is not in the level's EmitterSystem list: it flies without one",
                  body);
    }
    return;
  }
  __imp__sub_82F5E508(ctx, base);
  const uint32_t made = ctx.r3.u32;
  if (!(made >> 16)) return;
  const uint32_t slots = REX_LOAD_U32(REX_LOAD_U32(REX_LOAD_U32(manager + kBodies) + 8 * (made >> 16) - 4) + 4);
  const uint32_t slot = slots + 16 * (made & 0xFFFF);
  if (REX_LOAD_U32(slot)) return;
  REX_STORE_U16(slot + 12, 0);
  ctx.r3.u64 = 0;
  static std::atomic<uint32_t> told{0};
  if (told.fetch_add(1, std::memory_order_relaxed) < 5) REXLOG_INFO("[Effects] no room for a wreck piece's body");
}
