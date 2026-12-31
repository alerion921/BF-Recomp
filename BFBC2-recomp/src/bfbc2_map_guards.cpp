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
//
// What that part is made of, for the hole, the dust and the sound of a bullet. sub_832ACA08(body, part) finds the
// part's shape (+112, one or a list of as many as +100 says), reads the number of its material out of it (+8, or +32 of
// a piece of a mesh, whose pieces are 64 bytes each at +80, with +84 how many) and looks that up in the table at +120.
// sub_832ABC88(body, part) does it for fixed bodies. Neither checks anything. A bullet on Strike at Karkand came to the
// number 0xFFFFFF (log 160, 28 December 2026). All who ask compare the answer with the materials they know and take the
// usual one when it is none of them, so a part without a material answers with a number that no material has.
//
// The looks of a mesh. The game draws a mesh in one of its looks: +80 the looks, 20 bytes each, +78 how many; each has
// a list with something for every piece of the mesh (+4 its begin). What is drawn
// says which mesh (+12) and which look (+9). None of the functions that draw one checks that the mesh has that look,
// or that the look is there: with all weapons in one match, a mesh was drawn in a look that it does not have, and the
// game read address 0 (sub_82EDE040, log 162, 28 December 2026). Such a mesh is now drawn in its first look; one that
// has none stays out of the picture. The log names it.
//
// What an explosion reaches. The server lists the parts of buildings and objects around one before it does its damage
// (sub_82E1DDC8(explosion, object); the list at +11084, with +11104 how many) and has room for 64 of them: every part
// after those is spared. A house of Strike at Karkand has up to 315 around it, so what was on its roof and in its rooms
// stayed in the air when it fell. The list goes on being the game's; what finds no room in it waits here until the
// explosion's next step (sub_82E22538), when it gets its turn as soon as the list has done its work (sub_82E1E4C8 with
// a radius, which also empties it). Only for explosions that go through walls (+199 of what the level says of one,
// DisableStaticEntityOcclusion), as those of falling houses do: all others count as they did in the game.
#include "bfbc2_recomp_init.h"
#include "bfbc2_tick_frame.h"

#include <atomic>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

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
    static std::atomic<unsigned> told{0};
    if (told.fetch_add(1, std::memory_order_relaxed) < 8) {
      REXLOG_WARN("[Maps] the level has no shader program for a mesh it shows: that piece is not drawn ({:08X})",
                  ctx.r4.u32);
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

namespace {
constexpr uint32_t kMesh = 15, kNoMaterial = 0xFFFFFFFF, kMostMaterials = 0x10000;

void Without(PPCContext& ctx, uint32_t body, uint32_t part, uint32_t parts, uint32_t found) {
  static std::atomic<uint32_t> told{0};
  if (told.fetch_add(1, std::memory_order_relaxed) < 5) {
    REXLOG_WARN("[Maps] part {:X} of {} of the body {:08X} has no material ({:X}): the usual one is taken", part, parts, body, found);
  }
  ctx.r3.u64 = kNoMaterial;
}
}  // namespace

REX_EXTERN(sub_832A6CB0);
REX_EXTERN(__imp__sub_832ACA08);
REX_HOOK_RAW(sub_832ACA08) {
  const uint32_t body = ctx.r3.u32, parts = REX_LOAD_U32(body + 100), shapes = REX_LOAD_U32(body + 112);
  const uint32_t part = REX_LOAD_U32(body + 16) & kAlwaysFirst ? 0 : ctx.r4.u32;
  if (!shapes || (parts != 1 && part >= parts)) return Without(ctx, body, part, parts, 0);
  const uint32_t shape = parts == 1 ? shapes : uint32_t(REX_LOAD_U32(shapes + 4 * part));
  if (!shape) return Without(ctx, body, part, parts, 0);
  uint32_t material = 0;
  if (REX_LOAD_U32(shape + 12) == kMesh) {
    // The piece of the mesh where its part-th material begins; behind the last one when it has fewer.
    const uint32_t end = REX_LOAD_U32(shape + 80) + 64 * REX_LOAD_U32(shape + 84);
    PPCContext asked = ctx;
    asked.r3.u64 = shape;
    asked.r4.u64 = part;
    sub_832A6CB0(asked, base);
    if (asked.r3.u32 >= end) return Without(ctx, body, part, parts, 0);
    material = REX_LOAD_U32(asked.r3.u32 + 32);
  } else {
    material = REX_LOAD_U32(shape + 8);
  }
  if (REX_LOAD_U32(body + 120) && material >= kMostMaterials) return Without(ctx, body, part, parts, material);
  __imp__sub_832ACA08(ctx, base);
}

REX_EXTERN(__imp__sub_832ABC88);
REX_HOOK_RAW(sub_832ABC88) {
  const uint32_t body = ctx.r3.u32, parts = REX_LOAD_U32(body + 72), list = REX_LOAD_U32(body + 76);
  const uint32_t part = REX_LOAD_U32(body + 16) & kAlwaysFirst ? 0 : ctx.r4.u32;
  if (!list || part >= parts || !REX_LOAD_U32(list + 8 * part + 4)) return Without(ctx, body, part, parts, 0);
  __imp__sub_832ABC88(ctx, base);
}

namespace {
bool HasLook(uint8_t* base, uint32_t mesh, uint32_t look) {
  const uint32_t looks = REX_LOAD_U32(mesh + 80);
  return looks && look < REX_LOAD_U8(mesh + 78) && REX_LOAD_U32(looks + 20 * look + 4);
}

// The look to draw the mesh in: the one that is asked for where it is there, else the first; -1 without any.
int Look(uint8_t* base, uint32_t mesh, uint32_t look) {
  if (mesh && HasLook(base, mesh, look)) return int(look);
  const int instead = mesh && look && HasLook(base, mesh, 0) ? 0 : -1;
  static std::atomic<uint32_t> told{0};
  const uint32_t count = told.fetch_add(1, std::memory_order_relaxed) + 1;
  if (count <= 8 || !(count & (count - 1))) {
    std::string name;
    if (const uint32_t text = mesh ? uint32_t(REX_LOAD_U32(mesh + 48)) : 0) {
      for (uint32_t i = 0; i < 120; ++i) {
        const char c = char(REX_LOAD_U8(text + i));
        if (c < ' ' || c > '~') break;
        name += c;
      }
    }
    REXLOG_WARN("[Maps] the mesh '{}' has no look {} (it has {}): {} (number {})", name, look,
                mesh ? uint32_t(REX_LOAD_U8(mesh + 78)) : 0, instead ? "not drawn" : "drawn in its first", count);
  }
  return instead;
}

void Draw(PPCContext& ctx, uint8_t* base, PPCFunc* draw) {
  const uint32_t what = ctx.r3.u32, look = REX_LOAD_U8(what + 9);
  const int good = Look(base, REX_LOAD_U32(what + 12), look);
  if (good < 0) return;
  if (uint32_t(good) != look) REX_STORE_U8(what + 9, uint8_t(good));
  draw(ctx, base);
}
}  // namespace

REX_EXTERN(__imp__sub_82EDE040);
REX_HOOK_RAW(sub_82EDE040) {
  // TU6 skinned draw loops. Only here is r31 the model packet whose
  // +204 byte identifies a first-person draw. Sample each loop once
  // per second to distinguish a prepared pose from a submitted mesh.
  const auto caller = uint32_t(ctx.lr);
  if ((caller == 0x82C40C44 || caller == 0x82C40CA0 || caller == 0x82C40D44 || caller == 0x82C40D94) &&
      REX_LOAD_U8(ctx.r31.u32 + 204) && bfbc2::Xm8PrototypeEquipped()) {
    static thread_local uint32_t last[4]{};
    const unsigned index = (caller >= 0x82C40D44 ? 2u : 0u) +
                           (caller == 0x82C40CA0 || caller == 0x82C40D94 ? 1u : 0u);
    const auto tick = bfbc2::CurrentTickFrame().tick;
    if (tick - last[index] >= 30) {
      last[index] = tick;
      REXLOG_INFO("[SmoothObjects] XM8 P submission loop={} mesh={:08X} look={} palette={:08X} pass={}",
                  index, uint32_t(REX_LOAD_U32(ctx.r3.u32 + 12)), uint32_t(REX_LOAD_U8(ctx.r3.u32 + 9)),
                  uint32_t(REX_LOAD_U32(ctx.r3.u32 + 16)), uint32_t(REX_LOAD_U32(ctx.r28.u32)));
    }
  }
  Draw(ctx, base, __imp__sub_82EDE040);
}

REX_EXTERN(__imp__sub_82EDDE78);
REX_HOOK_RAW(sub_82EDDE78) { Draw(ctx, base, __imp__sub_82EDDE78); }

REX_EXTERN(__imp__sub_82EE1328);
REX_HOOK_RAW(sub_82EE1328) { Draw(ctx, base, __imp__sub_82EE1328); }

REX_EXTERN(__imp__sub_82EDE338);
REX_HOOK_RAW(sub_82EDE338) {
  const int good = Look(base, ctx.r4.u32, ctx.r7.u32);
  if (good < 0) return;
  ctx.r7.u64 = uint32_t(good);
  __imp__sub_82EDE338(ctx, base);
}

namespace {
constexpr uint32_t kListed = 11104, kExplosionData = 60, kThroughWalls = 199;
constexpr uint32_t kEnough = 34;         // of 64: a whole house has room after them
constexpr uint32_t kExplosionPart = 48;  // the part of an explosion that takes the steps
struct Spared {
  uint32_t object, table;  // with the address of its functions: is it still what it was
};
std::unordered_map<uint32_t, std::vector<Spared>> g_spared;  // by explosion. Only the server's thread

bool ThroughWalls(uint8_t* base, uint32_t explosion) {
  const uint32_t data = REX_LOAD_U32(explosion + kExplosionData);
  return data && REX_LOAD_U8(data + kThroughWalls);
}
}  // namespace

REX_EXTERN(__imp__sub_82E23518);
REX_HOOK_RAW(sub_82E23518) {  // an explosion begins
  if (!g_spared.empty()) g_spared.erase(ctx.r3.u32);
  __imp__sub_82E23518(ctx, base);
}

REX_EXTERN(__imp__sub_82E1DDC8);
REX_HOOK_RAW(sub_82E1DDC8) {
  const uint32_t explosion = ctx.r3.u32, object = ctx.r4.u32;
  if (REX_LOAD_U32(explosion + kListed) >= kEnough && ThroughWalls(base, explosion)) {
    if (object) g_spared[explosion].push_back({object, REX_LOAD_U32(object)});
    return;
  }
  __imp__sub_82E1DDC8(ctx, base);
}

REX_EXTERN(__imp__sub_82E1E4C8);
REX_EXTERN(__imp__sub_82E22538);
REX_HOOK_RAW(sub_82E22538) {
  const uint32_t explosion = ctx.r3.u32 - kExplosionPart;
  if (!g_spared.empty()) {
    if (const auto found = g_spared.find(explosion); found != g_spared.end()) {
      // What breaks now can explode as well and add to the list of lists.
      const std::vector<Spared> spared = std::move(found->second);
      g_spared.erase(found);
      const PPCContext before = ctx;
      const auto work = [&] {
        ctx.r3.u64 = explosion;
        ctx.f1.f64 = 1000.0;
        __imp__sub_82E1E4C8(ctx, base);
      };
      work();
      for (const Spared& one : spared) {
        if (REX_LOAD_U32(one.object) != one.table) continue;
        if (REX_LOAD_U32(explosion + kListed) >= kEnough) work();
        ctx.r3.u64 = explosion;
        ctx.r4.u64 = one.object;
        __imp__sub_82E1DDC8(ctx, base);
      }
      work();
      ctx = before;
    }
  }
  __imp__sub_82E22538(ctx, base);
}
