#include "bfbc2_recomp_init.h"

#include "bfbc2_game_hud.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "bfbc2_game_pages.h"

// What the match shows on the screen, read from the game's own values for the PC look of it (bfbc2_hud_view.cpp), and
// the game's own parts taken out of sight where ours are. The movies: hudlayer_shared (mcS), hudlayer_mp_* (mcG).
namespace bfbc2::hud {
namespace {

using apt::Apt;
using Hud = UiBridge::Hud;

void Copy(char* to, size_t size, const std::string& from) {
  const size_t n = std::min(size - 1, from.size());
  std::memcpy(to, from.data(), n);
  to[n] = 0;
}

bool True(Apt& apt, uint32_t object, const char* name, bool fallback = false) {
  return apt.Number(object, name, fallback ? 1 : 0) != 0;
}

// _root.getLayerState() without the call.
bool Playing(Apt& apt, uint32_t root) {
  if (True(apt, root, "quickScoreBoard") || True(apt, apt.Member(root, "mcMenu"), "_visible")) return false;
  return apt.String(apt.Member(root, "layerState")) == "playing";
}

std::string WeaponName(Apt& apt, uint32_t game) {
  static std::string last, name;
  const std::string id = apt.String(apt.At(apt.Member(game, "wname"), 0));
  if (id == last) return name;
  last = id;
  name.clear();
  if (id.empty() || id == "undefined") return name;
  const uint32_t data = apt.Member(game, "weaponData$" + id);
  for (const int field : {10, 0}) {
    name = apt.String(apt.At(data, field));
    if (name == "undefined") name.clear();
    if (!name.empty()) break;
  }
  return name;
}

UiBridge* g_bridge = nullptr;

uint32_t Word(const uint8_t* base, uint32_t at) {
  const uint8_t* p = base + at;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
void SetWord(uint8_t* base, uint32_t at, uint32_t value) {
  for (int i = 0; i < 4; ++i) base[at + uint32_t(i)] = uint8_t(value >> (24 - 8 * i));
}

// The size of the icons on the small map and in the world. The game's list of them (menu/minimap/icons_data, a
// UIAnimatedTextureData: its Groups at +12) has each icon's Icon (+96), Width (+92) and Height (+100), whole pixels of
// 1280 x 720, read again for every icon drawn. A level loads the list anew.
void SizeIcons(uint8_t* base, uint32_t data) {
  constexpr uint32_t kIcon = 96, kWidth = 92, kHeight = 100, kMost = 256;
  struct Size {
    uint32_t group, width, height;
  };
  static uint32_t of = 0, count = 0, first = 0;  // the list the sizes are of; its first icon's width as it was left
  static float done = 1;
  static std::array<Size, kMost> own;
  const float size = g_bridge ? g_bridge->icon_size.load(std::memory_order_relaxed) : 1.f;
  if (!data) return;
  const uint32_t groups = Word(base, data + 28), n = Word(base, data + 24);
  if (!groups || !n || n > kMost) return;
  const uint32_t front = Word(base, groups);
  const bool same = data == of && n == count && front == own[0].group && Word(base, front + kWidth) == first;
  if (same && size == done) return;
  if (!same) {
    for (uint32_t i = 0; i < n; ++i) {
      const uint32_t group = Word(base, groups + 4 * i);
      own[i] = {group, group ? Word(base, group + kWidth) : 0, group ? Word(base, group + kHeight) : 0};
    }
    of = data;
    count = n;
  }
  for (uint32_t i = 0; i < n; ++i) {
    const auto& [group, width, height] = own[i];
    if (!group || !width || !height || width > 512 || height > 512) continue;
    // Not the radars' waves, whose size is a distance on the map, and not the bars of health.
    const uint32_t icon = Word(base, group + kIcon);
    if (icon == 53 || icon == 80 || (icon >= 129 && icon <= 136)) continue;
    SetWord(base, group + kWidth, uint32_t(std::lround(float(width) * size)));
    SetWord(base, group + kHeight, uint32_t(std::lround(float(height) * size)));
  }
  first = Word(base, front + kWidth);
  done = size;
}

}  // namespace

void Poll(Apt& apt, UiBridge& bridge, uint32_t root, bool level) {
  static bool hidden = false;  // the game's own parts are
  const bool on = bridge.hud_on.load();
  g_bridge = &bridge;
  // What the marks that conquest and rush share stand for (bfbc2_icons.cpp).
  if (level) {
    const uint32_t match = pages::Extern(apt);
    bridge.conquest = !True(apt, match, "singleplayer") && apt.String(apt.Member(match, "gameModeID")) == "conquest";
  }
  if (!level || (!on && !hidden) || !Playing(apt, root)) {
    bridge.hud_up = false;
    if (!level) hidden = false;  // the next level's movies are new
    return;
  }
  const uint32_t shared = apt.Member(root, "mcS"), mode = apt.Member(root, "mcG");
  const uint32_t ammo = apt.Member(shared, "ammoBar"), grenades = apt.Member(shared, "grenades"), squad = apt.Member(shared, "squad");
  const uint32_t game = pages::Extern(apt);
  const bool alone = True(apt, game, "singleplayer");
  const bool conquest = bridge.conquest;
  apt.Hide(ammo, on);
  apt.Hide(grenades, on);
  if (!alone) apt.Hide(squad, on);
  if (conquest) {
    for (const char* name : {"mapInfo1", "mapInfo1_NAM", "mapInfo1_NAM_HC", "mmFrame"}) apt.Hide(apt.Member(mode, name), on);
  }
  hidden = on;
  if (!on) {
    bridge.hud_up = false;
    return;
  }

  Hud now{};
  now.ammo = True(apt, ammo, "_visible");
  if (now.ammo) {
    now.clip = int(apt.Number(game, "sldAmmo", 0));
    now.reserve = int(apt.Number(game, "sldAmmoBP", 0));
    now.low = apt.Number(game, "ammo", 1) < 0.3;
    now.grenades = True(apt, grenades, "_visible") ? int(apt.Number(game, "ammoGrenades", 0)) : -1;
    Copy(now.weapon, sizeof(now.weapon), WeaponName(apt, game));
  }
  if (!alone && True(apt, squad, "isVis")) {
    now.looking = True(apt, game, "lookingForSquad");
    const uint32_t mates = apt.Member(game, "squad");
    for (int i = 0; !now.looking && i < std::min(apt.Length(mates), 4); ++i) {
      const uint32_t mate = apt.At(mates, i);
      const std::string name = apt.String(apt.At(mate, 0));
      if (name.empty()) continue;
      Hud::Mate& to = now.mates[now.mate_count++];
      Copy(to.name, sizeof(to.name), name);
      to.kit = int8_t(apt.Number(apt.At(mate, 1), -1));
      to.leader = apt.Number(apt.At(mate, 2), 0) != 0;
      to.vehicle = !apt.String(apt.At(mate, 6)).empty();
    }
  }
  now.map = !alone && int(apt.Number(root, "_minimap_hud", 0)) == 1;
  if (now.map && conquest) {
    now.conquest = true;
    const uint32_t faction = apt.Member(game, "hudFaction");
    const bool vietnam = apt.String(apt.Member(game, "mod")) == "VIETNAM";
    for (int side = 0; side < 2; ++side) {
      const int who = int(apt.Number(apt.At(faction, side), 0));
      std::snprintf(now.team[side], sizeof(now.team[side]), who == 2 && vietnam ? "MP_SHORT_TEAM_NAM_CQ_%d" : "MP_SHORT_TEAM_CQ_%d", who);
      now.tickets[side] = int(apt.Number(apt.At(apt.Member(game, side ? "ticketsOther" : "ticketsClient"), 0), 0));
    }
    const uint32_t flags = apt.Member(game, "flagStatus");
    for (int i = 0; i < std::min(apt.Length(flags), int(std::size(now.flag))); ++i) {
      const uint32_t flag = apt.At(flags, i);
      now.flag[i] = uint8_t(apt.Number(apt.At(flag, 0), 0));
      now.flag_blinks[i] = apt.Number(apt.At(flag, 1), 0) != 0;
      now.flags = i + 1;
    }
    const uint32_t capture = apt.Member(game, "cpData");
    now.capture = apt.Number(apt.At(capture, 0), 0) != 0;
    now.capture_own = apt.Number(apt.At(capture, 1), 0) != 0;
    now.capture_part = float(std::clamp(apt.Number(apt.At(capture, 3), 0), 0.0, 1.0));
  }
  while (bridge.hud_lock.test_and_set(std::memory_order_acquire)) {}
  bridge.hud = now;
  bridge.hud_lock.clear(std::memory_order_release);
  bridge.hud_up = true;
}

}  // namespace bfbc2::hud

// Draws the marks of a match, once a frame. Its object's first word is the game's HUD, which holds the icon list
// (menu/minimap/icons_data, loaded by sub_82D878C0) at +0x275A4, the list itself 4 bytes on.
REX_EXTERN(__imp__sub_82D98BA0);
REX_HOOK_RAW(sub_82D98BA0) {
  if (const uint32_t hud = bfbc2::hud::Word(base, ctx.r3.u32)) bfbc2::hud::SizeIcons(base, bfbc2::hud::Word(base, hud + 0x275A4 + 4));
  __imp__sub_82D98BA0(ctx, base);
}
