#include "bfbc2_game_hud.h"

#include <algorithm>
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

}  // namespace

void Poll(Apt& apt, UiBridge& bridge, uint32_t root, bool level) {
  static bool hidden = false;  // the game's own parts are
  const bool on = bridge.hud_on.load();
  if (!level || (!on && !hidden) || !Playing(apt, root)) {
    bridge.hud_up = false;
    if (!level) hidden = false;  // the next level's movies are new
    return;
  }
  const uint32_t shared = apt.Member(root, "mcS"), mode = apt.Member(root, "mcG");
  const uint32_t ammo = apt.Member(shared, "ammoBar"), grenades = apt.Member(shared, "grenades"), squad = apt.Member(shared, "squad");
  const uint32_t game = pages::Extern(apt);
  const bool alone = True(apt, game, "singleplayer");
  const bool conquest = !alone && apt.String(apt.Member(game, "gameModeID")) == "conquest";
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
