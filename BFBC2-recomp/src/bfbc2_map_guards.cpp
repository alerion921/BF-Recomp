// Compiled into GameDlc (Title Update 6). What BFBC2 takes for granted of its own levels and what a converted map can
// lack: each of these ended a match.
//
// The area a sound lives in. An area is a ring of points (Entity.AreaGeometryEntityData): +124 the next, +128 the one
// before, +120 its height. sub_82CCFBD8(position, point) tells whether the position is inside. 1943's Coral Sea has two
// sound areas of a single point, which has no neighbours: the search followed the missing one to address 0x60 as soon
// as somebody spawned (log 154, 28 December 2026). Nobody is inside a point.
//
// A piece of a mesh without a program. sub_82F0E780(list, geometry, ...) puts one draw into the list; the geometry of a
// piece whose programs the level's shader database lacks was never made: 0 (sub_82EE8F40 only makes those with one).
// The map converter now brings them all; a piece it might miss stays out of the picture instead of ending the game.
// The flags of Strike at Karkand did (log 157, 28 December 2026).
//
// The part of an object that somebody touches. A body lists what each of its parts belongs to, the body itself where it
// is nothing in particular (sub_832A7550): bodies that can move at +108, with +100 how many (a single one lies there
// itself), fixed ones at +76, 8 bytes each, with +72 how many; bit 30 of +16: always the first. The two functions that
// look one up check neither the number nor what they find. On Strike at Karkand a soldier touched one that was not
// there anymore (log 156, 28 December 2026). Such a part now counts as nothing in particular.
#include "bfbc2_recomp_init.h"

#include <atomic>
#include <cstdint>

#include <rex/logging/log_category.h>
#include <rex/ppc/recompiled_code.h>

REX_EXTERN(__imp__sub_82CCFBD8);
REX_HOOK_RAW(sub_82CCFBD8) {
  if (!REX_LOAD_U32(ctx.r4.u32 + 124) || !REX_LOAD_U32(ctx.r4.u32 + 128)) {
    ctx.r3.u64 = 0;
    return;
  }
  __imp__sub_82CCFBD8(ctx, base);
}

REX_EXTERN(__imp__sub_82F0E780);
REX_HOOK_RAW(sub_82F0E780) {
  if (!ctx.r4.u32) {
    static std::atomic<bool> told{false};
    if (!told.exchange(true, std::memory_order_relaxed)) {
      REXLOG_WARN("[Maps] the level has no shader program for a mesh it shows: that piece is not drawn");
    }
    return;
  }
  __imp__sub_82F0E780(ctx, base);
}

namespace {
constexpr uint32_t kAlwaysFirst = 0x40000000;
// Where the game's tables of functions lie (.rdata of game_03.xex): every object begins with the address of one.
constexpr uint32_t kTables = 0x82A00600, kTablesEnd = 0x82AFD164;

bool IsObject(uint8_t* base, uint32_t object) {
  if (object < 0x10000 || object & 3) return false;
  const uint32_t table = REX_LOAD_U32(object);
  return table >= kTables && table < kTablesEnd && !(table & 3);
}

void Part(PPCContext& ctx, uint8_t* base, uint32_t body, uint32_t part, uint32_t parts, PPCFunc* find) {
  const uint32_t index = REX_LOAD_U32(body + 16) & kAlwaysFirst ? 0 : part;
  uint32_t found = 0;
  if (index < parts) {
    find(ctx, base);
    found = ctx.r3.u32;
    if (!found || IsObject(base, found)) return;
  }
  ctx.r3.u64 = body;
  static std::atomic<uint32_t> told{0};
  if (told.fetch_add(1, std::memory_order_relaxed) < 5) {
    REXLOG_WARN("[Maps] part {} of {} of a body leads to {:08X}, which is no object: taken for the body itself", index,
                parts, found);
  }
}
}  // namespace

REX_EXTERN(__imp__sub_832A8BD8);
REX_HOOK_RAW(sub_832A8BD8) {
  const uint32_t body = ctx.r3.u32, parts = REX_LOAD_U32(body + 100);
  Part(ctx, base, body, parts == 1 ? 0 : ctx.r4.u32, parts, __imp__sub_832A8BD8);
}

REX_EXTERN(__imp__sub_832A71D8);
REX_HOOK_RAW(sub_832A71D8) {
  const uint32_t body = ctx.r3.u32;
  Part(ctx, base, body, ctx.r4.u32, REX_LOAD_U32(body + 72), __imp__sub_832A71D8);
}
