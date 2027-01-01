#include "bfbc2_recomp_init.h"

#include "bfbc2_game_hud.h"

#include <rex/kernel/guest_memory.h>
#include <rex/kernel/heap.h>
#include <rex/kernel/thread_state.h>
#if defined(_WIN32) && defined(_MSC_VER)
#include <excpt.h>
#endif

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <unordered_map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "bfbc2_aim_motion.h"
#include "bfbc2_game_pages.h"
#include "bfbc2_game_ui.h"
#include "bfbc2_pack_weapons.h"
#include "bfbc2_progression.h"
#include "bfbc2_settings_access.h"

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
enum class Layer { kOther, kPlaying, kHardcore, kKilled, kVictory };
Layer LayerOf(Apt& apt, uint32_t root) {
  if (True(apt, root, "quickScoreBoard") || True(apt, apt.Member(root, "mcMenu"), "_visible")) return Layer::kOther;
  const std::string state = apt.String(apt.Member(root, "layerState"));
  return state == "playing" ? Layer::kPlaying : state == "playing_hardcore" ? Layer::kHardcore
         : state == "killed" ? Layer::kKilled : state == "victory" ? Layer::kVictory : Layer::kOther;
}

std::string Text(Apt& apt, uint32_t array, int index) {
  const std::string text = apt.String(apt.At(array, index));
  return text == "undefined" || text == "null" ? std::string() : text;
}
float Fade(Apt& apt, uint32_t clip) { return float(std::clamp(apt.Number(clip, "_alpha", 100) / 100, 0.0, 1.0)); }

std::string WeaponName(Apt& apt, uint32_t game, const std::string& id) {
  static std::string last, name;
  if (id == last) return name;
  last = id;
  name.clear();
  if (id.empty() || id == "undefined") return name;
  if (const auto* pack = pack_weapons::Find(id)) return name = std::string(pack->name);
  if (pack_weapons::FindAlias(id)) return name = pack_weapons::Name(id);
  const std::string listed = pack_weapons::Listed(id);
  for (const std::string& key : {listed, id, pack_weapons::Name(id)}) {
    if (key.empty()) continue;
    const uint32_t data = apt.Member(game, "weaponData$" + key);
    for (const int field : {10, 0}) {
      name = apt.String(apt.At(data, field));
      if (name == "undefined") name.clear();
      if (!name.empty()) return name;
    }
  }
  name = pack_weapons::Name(id);
  return name;
}

// The rows of who killed whom (deatServerMessage, deathLocalMessage): p[row] is [who, the weapon's id, whom, -, who's
// side, whom's side, a hit in the head]; the row's clip has its place and fades out.
int Kills(Apt& apt, uint32_t game, uint32_t clip, const char* alone, Hud::Kill* to, int most) {
  int count = 0;
  const uint32_t rows = apt.Member(clip, "p");
  for (int i = 0; i < std::min(apt.Length(rows), most); ++i) {
    const uint32_t data = apt.At(rows, i), row = apt.Member(clip, std::to_string(i)), words = apt.Member(row, "k");
    if (!data || !apt.Defined(words)) continue;
    const float fade = Fade(apt, row) * Fade(apt, words);
    if (fade < 0.02f) continue;
    Hud::Kill& kill = to[count++];
    const std::string who = Text(apt, data, 0), whom = Text(apt, data, 2), weapon = Text(apt, data, 1), head = Text(apt, data, 6);
    kill = {};
    Copy(kill.who, sizeof(kill.who), who);
    kill.who_side = int8_t(std::clamp(int(apt.Number(apt.At(data, 4), 0)), 0, 3));
    kill.whom_side = int8_t(std::clamp(int(apt.Number(apt.At(data, 5), 0)), 0, 3));
    kill.y = float(apt.Number(row, "_y", 0));
    kill.fade = fade;
    if (who == whom) {
      Copy(kill.by, sizeof(kill.by), alone);
      continue;
    }
    Copy(kill.whom, sizeof(kill.whom), whom);
    const bool hit = !head.empty() && head != "false" && head != "0";
    static std::map<std::string, std::string> known;
    auto cached = known.find(weapon);
    if (cached == known.end()) {
      std::string key;
      if (pack_weapons::Lower(weapon).find("sherman") != std::string::npos) key = "{0:s}<M4 Sherman>";
      else if (const auto* pack = pack_weapons::Find(weapon)) key = "{0:s}<" + std::string(pack->name) + ">";
      else if (pack_weapons::FindAlias(weapon)) key = "{0:s}<" + pack_weapons::Name(weapon) + ">";
      if (key.empty()) {
        for (const std::string& id : {weapon, pack_weapons::Listed(weapon)}) {
          key = apt.String(apt.Member(game, "weaponKillMsgSID$" + id));
          if (!key.empty() && key != "undefined") break;
          key.clear();
        }
      }
      if (key.empty()) key = "{0:s}<" + pack_weapons::Name(weapon) + ">";
      cached = known.emplace(weapon, std::move(key)).first;
    }
    Copy(kill.by, sizeof(kill.by), cached->second + '\x1f' + (hit ? "|" : ""));
  }
  return count;
}

// A weapon's, gadget's or specialization's name and picture. Each question for its data makes a list of values, so
// the answers are kept.
struct Look {
  std::string name, picture;
};
const Look& LookOf(Apt& apt, uint32_t game, const std::string& id) {
  static const Look kNone;
  static std::map<std::string, Look> known;
  if (id.empty()) return kNone;
  if (const auto it = known.find(id); it != known.end()) return it->second;
  if (const auto* pack = pack_weapons::Find(id)) {
    return known.emplace(id, Look{std::string(pack->name), pack_weapons::Picture(*pack)}).first->second;
  }
  if (pack_weapons::FindAlias(id)) {
    return known.emplace(id, Look{pack_weapons::Name(id), pack_weapons::PictureFor(id)}).first->second;
  }
  Look look;
  const size_t mark = apt.Mark();
  const std::string listed = pack_weapons::Listed(id);
  for (const std::string& key : {listed, id}) {
    if (key.empty()) continue;
    for (const char* list : {"weaponData$", "unlockWeaponData$"}) {
      const uint32_t data = apt.Member(game, list + key);
      if (look.name.empty()) look.name = Text(apt, data, 10);
      if (look.name.empty()) look.name = Text(apt, data, 0);
      if (look.picture.empty()) look.picture = Text(apt, data, 3);
    }
  }
  apt.Release(mark);
  return known.emplace(id, std::move(look)).first->second;
}

// The vehicles by the names of their pictures on the game's HUD (VehicleMaps in menu/weaponicon, Vietnam's too).
std::string VehicleName(const std::string& id) {
  constexpr std::pair<std::string_view, std::string_view> kNames[] = {
      {"HUMV", "HMMWV"},          {"CAVJ", "Jeep"},           {"TRCK", "Truck"},         {"VODN", "Vodnik"},
      {"PBLB", "Patrol boat"},    {"MRKV", "Merkava"},        {"MI28", "Mi-28 Havoc"},   {"MI24", "Mi-24 Hind"},
      {"Mi24 Hind", "Mi-24 Hind"}, {"KA52", "Ka-52 Alligator"}, {"AH64", "AH-64 Apache"}, {"AH60", "UH-60 Black Hawk"},
      {"T90R", "T-90"},           {"BMD3", "BMD-3"},          {"M3A3", "M3A3 Bradley"},  {"M1A2", "M1A2 Abrams"},
      {"COBR", "Cobra"},          {"BMDA", "BMD-3 AA"},       {"QUAD", "Quad bike"},     {"PWC", "Jet ski"},
      {"BlackEagle", "Black Eagle"}, {"Cart", "Golf cart"},   {"HUEYV", "UH-1 Huey"},    {"G69V", "GAZ-69"},
      {"M151V", "M151 MUTT"},     {"M48V", "M48 Patton"},     {"T54V", "T-54"},          {"PBRV", "PBR"},
      {"TUKTUKV", "Tuk-tuk"},
  };
  for (const auto& [key, name] : kNames) {
    if (key == id) return std::string(name);
  }
  return id;
}

// The vehicle that the player sits in: extern.vMapId its picture's name, vehHealth, vehEntries its seats, [the kind, how
// far its gun is turned, whose (1 team, 2 squad, 4 not to be used, 0 free), the name].
void InVehicle(Apt& apt, uint32_t game, uint32_t root, uint32_t maps, Hud::Vehicle& to) {
  const std::string id = apt.String(apt.Member(game, "vMapId"));
  if (id.empty() || id == "none" || id == "undefined") return;
  to.shown = true;
  const Look& look = LookOf(apt, game, id);
  Copy(to.name, sizeof(to.name), VehicleName(id));
  Copy(to.picture, sizeof(to.picture), look.picture);
  to.health = std::clamp(int(apt.Number(game, "vehHealth", 0)), 0, 100);
  to.repair = True(apt, root, "vRepair");
  const uint32_t entries = apt.Member(game, "vehEntries"), icons = apt.Member(maps, "vhIcons");
  for (int i = 0; i < std::min(apt.Length(entries), int(std::size(to.seat))); ++i) {
    const uint32_t entry = apt.At(entries, i), place = apt.Member(icons, "p" + std::to_string(i));
    // The picture has as many places as the vehicle has seats. Those past them stay as the movie begins, a second
    // driver's; the list has more for some vehicles (a tank's hatches).
    const int frame = std::clamp(int(apt.Number(place, "_currentframe", i ? 3 : 1)), 1, 3);
    if (i && Text(apt, entry, 3).empty() && (frame == 1 || (apt.Defined(place) && !True(apt, place, "_visible")))) break;
    Hud::Vehicle::Seat& seat = to.seat[to.seats++];
    Copy(seat.name, sizeof(seat.name), Text(apt, entry, 3));
    const int whose = int(apt.Number(apt.At(entry, 2), 0));
    seat.side = whose == 2 ? 1 : whose == 1 ? 2 : 0;
    seat.locked = whose == 4;
    seat.kind = int8_t(frame);
  }
}

// The tip on the screen after a death. The game draws lots anew each time that extern.gameTip is read (sub_82D6B338, and
// it loads the list for it), so it is read once for each death, as its own movie does.
bool g_tip_read = false;
uint8_t g_tip_number = 0;
std::string g_tip[2];

// extern.killScreenInfo[0]: 0 the name, 1 the rank's number, 2 its name, 3 its picture, 4 the weapon, 6 and 7 the
// specializations, 8 the health, 9 the kit, 10 a nemesis, 11 it was the player's own fault; extern.gameTip: the words,
// the heading. A weapon's data has its picture at 3 and its name at 10.
void Killer(Apt& apt, uint32_t game, Hud::Killer& to) {
  const uint32_t info = apt.At(apt.Member(game, "killScreenInfo"), 0);
  if (!g_tip_read) {
    g_tip_read = true;
    if (++g_tip_number == 0) ++g_tip_number;
    const uint32_t tip = apt.Member(game, "gameTip");
    g_tip[0] = Text(apt, tip, 1);
    g_tip[1] = Text(apt, tip, 0);
  }
  to.tip_number = g_tip_number;
  const double attack = apt.Number(game, "isAttacker", -1);
  to.tip_attacker = attack == 1 ? 1 : attack == 0 ? 0 : -1;
  Copy(to.tip[0], sizeof(to.tip[0]), g_tip[0]);
  Copy(to.tip[1], sizeof(to.tip[1]), g_tip[1]);
  to.suicide = apt.Number(apt.At(info, 11), 0) != 0;
  const std::string name = Text(apt, info, 0);
  to.shown = !name.empty() && !to.suicide;
  if (!to.shown) return;
  Copy(to.name, sizeof(to.name), name);
  int rank = apt.Number(apt.At(info, 1), 0) > 0 ? int(apt.Number(apt.At(info, 1), 0)) : -1;
  std::string rank_name = Text(apt, info, 2), rank_picture = Text(apt, info, 3);
  if (rank <= 0) {
    const int hosted = progression::RankOfName(name);
    if (hosted >= 0) {
      rank = hosted;
    } else if (auto* bridge = GameUiBridge(); bridge && bridge->hosting.on.load(std::memory_order_relaxed)) {
      rank = 1;
    }
  }
  if (rank >= 0) {
    if (rank_name.empty()) rank_name = Text(apt, apt.At(apt.Member(game, "rankData"), rank), 1);
    if (rank_picture.empty() && rank > 0) {
      char path[64];
      std::snprintf(path, sizeof(path), "awards/images/ranks/r%03d", std::min(rank, 50));
      rank_picture = path;
    }
  }
  Copy(to.rank, sizeof(to.rank), rank_name);
  Copy(to.rank_picture, sizeof(to.rank_picture), rank_picture);
  to.health = float(std::clamp(apt.Number(apt.At(info, 8), 0), 0.0, 1.0));
  to.kit = Text(apt, info, 9).empty() ? int8_t(-1) : int8_t(apt.Number(apt.At(info, 9), -1));
  to.nemesis = apt.Number(apt.At(info, 10), 0) != 0;
  constexpr int kFrom[] = {4, 6, 7};
  for (int i = 0; i < 3; ++i) {
    const std::string id = Text(apt, info, kFrom[i]);
    Look look = LookOf(apt, game, id);
    if (id == "UAV_Station" || id == "uav_station") look.name = "ABBR_UAV";
    else if (id == "RoadKill" || id == "roadkill") look.name = "ABBR_ROADKILL";
    else if (look.name.empty() && !i) {
      // Vietnam's have a V at the end.
      const bool vietnam = apt.String(apt.Member(game, "mod")) == "VIETNAM" && id.size() > 1 && id.back() == 'V';
      look.name = vietnam ? id.substr(0, id.size() - 1) : id;
    }
    Copy(i ? to.special[i - 1] : to.weapon, sizeof(to.weapon), look.name);
    Copy(i ? to.special_picture[i - 1] : to.weapon_picture, sizeof(to.weapon_picture), look.picture);
  }
}

// One of the game's own clips at another size around a place of the stage that stays; x, y: where the clip belongs.
void Resize(Apt& apt, uint32_t clip, float size, float x, float y, float still_x, float still_y) {
  if (!apt.Defined(clip) || std::abs(apt.Number(clip, "_xscale", 100 * size) - 100 * size) < 1) return;
  apt.Set(clip, "_xscale", apt.Int(int(std::lround(100 * size))));
  apt.Set(clip, "_yscale", apt.Int(int(std::lround(100 * size))));
  apt.Set(clip, "_x", apt.Int(int(std::lround(still_x + (x - still_x) * size))));
  apt.Set(clip, "_y", apt.Int(int(std::lround(still_y + (y - still_y) * size))));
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

float Real(const uint8_t* base, uint32_t at) { return std::bit_cast<float>(Word(base, at)); }
void SetReal(uint8_t* base, uint32_t at, float value) { SetWord(base, at, std::bit_cast<uint32_t>(value)); }

// The marks in the world are a list of 240 bytes each, made and drawn by sub_82D98BA0: +0 the list of icons, +80 the
// name (16 bit letters; +104: it is the name of a text instead), +92 the distance, +188 the bar's part, +212 the place
// on the screen where +220 is set, +228 the bar belongs to a name. A name of more than two letters that is no text of
// the game's is a player's.
bool IsPlayerTag(const uint8_t* base, uint32_t mark) {
  return !base[mark + 104] && Word(base, mark + 84) - Word(base, mark + 80) > 4;
}
// What a mark's words and bar are scaled with, and how far they stay from the icon: a small name beside a large icon
// must not run into it.
struct TagSize {
  float words = 1, apart = 1;
};
TagSize SizeOf(const uint8_t* base, uint32_t mark) {
  if (!g_bridge) return {};
  const float icon = g_bridge->icon_size.load(std::memory_order_relaxed);
  if (!IsPlayerTag(base, mark)) return {icon, icon};
  const float name = g_bridge->name_size.load(std::memory_order_relaxed);
  return {name, std::max(name, icon)};
}

// The game's writer of words has the matrix from pixels to the screen at +48, by rows: +48 the scale across, +68 down,
// +96 and +100 the move. Each text takes a copy of it, so it is changed for one text and put back. frame: the icon that
// the words stand in (left, top, right, bottom). It has its own size already, so it keeps it.
struct ScaledWords {
  uint8_t* const base;
  const uint32_t writer, frame;
  const std::array<uint32_t, 4> kept;
  std::array<uint32_t, 4> kept_frame{};
  ScaledWords(uint8_t* base, uint32_t writer, float size, float x, float y, float move, uint32_t frame)
      : base(base), writer(writer), frame(frame),
        kept{Word(base, writer + 48), Word(base, writer + 68), Word(base, writer + 96), Word(base, writer + 100)} {
    for (uint32_t i = 0; frame && i < 4; ++i) {
      kept_frame[i] = Word(base, frame + 4 * i);
      const float middle = i & 1 ? y : x;
      SetReal(base, frame + 4 * i, middle + (Real(base, frame + 4 * i) - middle) / size);
    }
    const float across = Real(base, writer + 48), down = Real(base, writer + 68);
    SetReal(base, writer + 48, across * size);
    SetReal(base, writer + 68, down * size);
    SetReal(base, writer + 96, Real(base, writer + 96) + across * (x * (1 - size) + move));
    SetReal(base, writer + 100, Real(base, writer + 100) + down * y * (1 - size));
  }
  ~ScaledWords() {
    SetWord(base, writer + 48, kept[0]);
    SetWord(base, writer + 68, kept[1]);
    SetWord(base, writer + 96, kept[2]);
    SetWord(base, writer + 100, kept[3]);
    for (uint32_t i = 0; frame && i < 4; ++i) SetWord(base, frame + 4 * i, kept_frame[i]);
  }
};

// The words of the marks (a flag's letter, a name, a distance) and of the icons on the map, around the icon's place.
// frame: the stack of the one who writes; its +116 and +124 say how the words stand in the icon (0 both: from r7 on).
std::optional<ScaledWords> ScaleWords(uint8_t* base, const PPCContext& ctx) {
  if (!g_bridge) return std::nullopt;
  const uint32_t frame = ctx.r1.u32, at = ctx.r7.u32, from = uint32_t(ctx.lr);
  const auto inside = [&] { return Word(base, frame + 0x74) || Word(base, frame + 0x7C); };
  const auto icon = [&] { return inside() ? Word(base, frame + 0x84) : 0; };
  if (from == 0x82E9A020 || from == 0x82E9A168) {
    const float size = g_bridge->icon_size.load(std::memory_order_relaxed);
    if (size == 1) return std::nullopt;
    return std::optional<ScaledWords>(std::in_place, base, ctx.r3.u32, size, Real(base, at), Real(base, at + 4), 0.f, icon());
  }
  if (from != 0x82D99EE0 && from != 0x82D99FD8 && from != 0x82D9A278 && from != 0x82D9A390) return std::nullopt;
  const TagSize size = SizeOf(base, ctx.r25.u32);
  if (size.words == 1 && size.apart == 1) return std::nullopt;
  const float x = Real(base, frame + 0x90), y = Real(base, frame + 0x94);
  const float move = inside() ? 0.f : (Real(base, at) - x) * (size.apart - size.words);
  return std::optional<ScaledWords>(std::in_place, base, ctx.r3.u32, size.words, x, y, move, icon());
}

// Where the mark whose bar is drawn next is on the screen.
std::array<float, 2> g_bar_place{};
// What the row of icons that is drawn now is scaled with.
float g_row_apart = 1;

// The crosshairs of the hud_crosshair movie by their ids (extern.chId). Each is an object in its list crossHairs with the
// frame of the movie that has its clip (frameId) and whether the movie's dot is shown with it (useDot). For ours frameId
// is 'none', the frame without a clip, as the knife's: the game's scripts go on, and nothing of the old look is made.
using Sight = UiBridge::Sight;
enum : uint8_t {
  kDot = 1,        // the game's dot goes with it
  kHidesAimed = 2, // fades out as the soldier takes aim
  kDotFades = 4,   // the dot does
  kOnlyAimed = 8,
  kReloads = 16,   // is not there while the weapon is loaded
  kFades = 32,     // its lines fade with the aim, unless it is one for all zooms
  kRedDot = 64,    // aimed: the dot of its sight instead
  kOwnClip = 128,  // the game's clip stays, only its dot is ours
};
struct Crosshair {
  const char* id;
  const char* frame;  // the game's, where it is not the id
  int8_t kind;
  uint8_t flags;
};
constexpr Crosshair kCrosshairs[] = {
    {"rifle", nullptr, Sight::kCross, kHidesAimed | kReloads | kFades},
    {"smg", "rifle", Sight::kCross, kReloads | kFades},
    {"shotgun", nullptr, Sight::kRing, kFades},
    {"redpoint", nullptr, Sight::kCross, kFades | kRedDot},
    {"cross", nullptr, Sight::kSmall, kHidesAimed},
    {"turret", nullptr, Sight::kSmall, kHidesAimed},
    {"motionsens", nullptr, Sight::kSmall, 0},
    {"launcher", nullptr, Sight::kLadder, 0},
    {"launcher_v", nullptr, Sight::kLadder, kHidesAimed},
    {"3ptank", nullptr, Sight::kBrackets, 0},
    {"rocket", nullptr, Sight::kRocket, kDot | kOnlyAimed},
    {"pwrtool", nullptr, Sight::kTool, kDot},
    {"medkit", nullptr, Sight::kMedkit, 0},
    {"heal", nullptr, Sight::kMedkit, 0},  // the older medic's tool
    {"mortar", nullptr, Sight::kMortar, kDot},
    {"cruise", nullptr, Sight::kCruise, 0},
    {"dot", nullptr, Sight::kNone, kDot | kDotFades},
    {"rifleOld", nullptr, Sight::kNone, kDot},
    {"grenade", nullptr, Sight::kNone, kDot},
    {"HMG KORD", nullptr, Sight::kNone, kDot},
    {"laserbomb", nullptr, Sight::kBomb, kDot},
    {"tow", nullptr, Sight::kNone, kDot | kOwnClip},
    {"VADS", nullptr, Sight::kNone, kDot | kOwnClip},
};
constexpr int kCrosshairCount = int(std::size(kCrosshairs));
// The vehicles' sights whose colours the movie sets: of the lines and of their glow, -1: not set.
struct SightColors {
  const char* id;
  int32_t lines, glow;
};
constexpr SightColors kSightColors[] = {
    {"BMD3_cannon", 0xFFFFFF, 0xFF5500},   {"M3A3_cannon", 0xFFFFFF, 0x00FF00},       {"T90_cannon", 0xFFFFFF, 0xFF5500},
    {"StalkerT2_cannon", 0xFFFFFF, 0xFFAA00}, {"BlackEagle_cannon", 0xFFFFFF, 0xFFAA00}, {"M1A2_cannon", 0xFFFFFF, 0x00FF00},
    {"ah64_pilot", 0x00FF00, -1},          {"mi28_pilot", 0xFF5500, -1},              {"extra_pilot", 3009792, -1},
    {"mi24_pilot", 0xFF5500, -1},          {"ka52_pilot", 0xFFAA00, -1},              {"uav_pilot", 0xFFFFFF, -1},
    {"us_gunner", 0xFFFFFF, 0xFFFFFF},     {"ru_gunner", 0xFFFFFF, 0xFFFFFF},
};

struct Taken {
  uint32_t object = 0;
  bool all_zooms = false, hardcore = false;  // its showInAllZoomes, showInHardcore
};
std::array<Taken, kCrosshairCount> g_taken;

// Gives the movie our frames, or its own ones back. A level loads the movie anew: its list has our mark when it is done.
void TakeCrosshairs(Apt& apt, uint32_t movie, bool on, uint32_t color) {
  const uint32_t list = apt.Member(movie, "crossHairs");
  if (!apt.Defined(list)) return;
  const int32_t want = on ? int32_t(1 + color) : 0;
  if (int32_t(apt.Number(list, "pcLook", 0)) == want) return;
  const uint32_t none = apt.Make("none"), yes = apt.Int(1), no = apt.Int(0);
  if (!none || !yes || !no) return;
  for (int i = 0; i < kCrosshairCount; ++i) {
    const Crosshair& c = kCrosshairs[i];
    const size_t mark = apt.Mark();
    const uint32_t object = apt.Member(list, c.id);
    g_taken[size_t(i)] = {};
    if (apt.Defined(object)) {
      g_taken[size_t(i)] = {object, True(apt, object, "showInAllZoomes"), True(apt, object, "showInHardcore")};
      if (c.flags & kDot) apt.Set(object, "useDot", on ? no : yes);
      if (!(c.flags & kOwnClip)) apt.Set(object, "frameId", on ? none : apt.Make(c.frame ? c.frame : c.id));
    }
    apt.Release(mark);
  }
  for (const SightColors& sight : kSightColors) {
    const size_t mark = apt.Mark();
    const uint32_t properties = apt.Member(apt.Member(list, sight.id), "properties");
    if (apt.Defined(properties)) {
      const bool own = on && color;
      apt.Set(properties, "color", apt.Int(own ? int32_t(color & 0xFFFFFF) : sight.lines));
      if (sight.glow >= 0) apt.Set(properties, "glowColor", apt.Int(own ? int32_t(color & 0xFFFFFF) : sight.glow));
    }
    apt.Release(mark);
  }
  apt.Set(list, "pcLook", apt.Int(want));
  // Its marks for a hit and for a friend stay in the movie all the time.
  apt.Hide(apt.Member(movie, "hit"), on);
  apt.Hide(apt.Member(movie, "friendly"), on);
  apt.InvokeOn(movie, "changeWeapon", {});
}

// The dice.CrossHair class' own rules for what is up now.
void ReadSight(Apt& apt, uint32_t game, uint32_t movie, Sight& to) {
  const uint32_t now = apt.Member(movie, "cch");
  int which = -1;
  for (int i = 0; i < kCrosshairCount && which < 0; ++i) {
    if (now && g_taken[size_t(i)].object == now) which = i;
  }
  to.up = true;
  to.aim = int8_t(std::clamp(int(apt.Number(game, "aimTarget", 0)), 0, 3));
  const Crosshair none{"", nullptr, Sight::kNone, 0};
  const Crosshair& c = which < 0 ? none : kCrosshairs[which];
  const bool tool = c.kind == Sight::kTool || c.kind == Sight::kMedkit || std::string_view(c.id) == "motionsens";
  to.friendly = (to.aim == 1 || to.aim == 3) && !tool && now;
  if (which < 0) {
    // The knife and empty hands have none.
    if (to.friendly) {
      const std::string id = apt.String(apt.Member(game, "chId"));
      to.friendly = id != "none" && id != "medkit" && id != "heal" && id != "pwrtool" && id != "motionsens";
    }
    return;
  }
  const Taken& own = g_taken[size_t(which)];
  const bool hardcore = True(apt, game, "hardcore"), always = own.all_zooms && (!hardcore || own.hardcore);
  const float zoom = float(std::clamp(apt.Number(game, "chZA", 100), 0.0, 100.0)) / 100;  // 1 from the hip, 0 aimed
  bool shown = !hardcore || own.hardcore;
  float alpha = 1;
  if (c.flags & kOnlyAimed) {
    shown = zoom <= 0 || always;
  } else if (c.flags & kHidesAimed) {
    shown = shown && (zoom > 0 || always);
    alpha = zoom;
  }
  if ((c.flags & kFades) && !always) alpha = std::min(alpha, zoom);
  if ((c.flags & kRedDot) && zoom <= 0) {
    to.red_dot = shown;
    shown = false;
  }
  if (shown && (c.flags & kReloads) && apt.Number(game, "reloading", 0) > 0) shown = false;
  if (to.aim == 3 && !tool) shown = false;
  to.kind = c.kind;
  to.alpha = shown ? alpha : 0;
  to.dot = (c.flags & kDot) != 0;
  to.dot_alpha = c.flags & kDotFades ? zoom : 1;
  if (c.kind == Sight::kCross || c.kind == Sight::kRing) to.spread = float(std::clamp(apt.Number(game, "chScale", 50) * 0.3, 0.0, 400.0));
  if (c.kind == Sight::kTool || c.kind == Sight::kMedkit) {
    // pwrH: 180 degrees when nothing is left of it, 0 when it is whole.
    static float last = -1;
    static int8_t change = 0;
    to.arc = float(std::clamp(1 - apt.Number(game, "pwrH", 180) / 180, 0.0, 1.0));
    to.arc_alpha = float(std::clamp(apt.Number(game, "pwrA", 0) / 100, 0.0, 1.0));
    if (to.arc_alpha <= 0) change = 0;
    else if (last >= 0 && std::abs(to.arc - last) > 0.002f) change = to.arc > last ? 1 : -1;
    last = to.arc_alpha > 0 ? to.arc : -1;
    to.arc_change = change;
  }
  if (c.kind == Sight::kMortar) to.load = float(std::clamp(apt.Number(game, "mortW", 0), -1.0, 1.0));
}

// extern.dmg, vdmg: for each hit that is still shown its direction, how large (percent) and how far its clip has run (it
// fades from its 46th frame to the 61st).
void ReadBlows(Apt& apt, uint32_t list, bool vehicle, Sight& to) {
  for (int i = 0; i + 2 < apt.Length(list) && to.blow_count < int(std::size(to.blow)); i += 3) {
    const float frame = float(apt.Number(apt.At(list, i + 2), 61));
    if (frame >= 61) continue;
    to.blow[to.blow_count++] = {float(apt.Number(apt.At(list, i), 0)), float(std::clamp(apt.Number(apt.At(list, i + 1), 100) / 100, 0.2, 3.0)),
                                frame < 46 ? 1.f : (61 - frame) / 15, vehicle};
  }
}

// A clip out of sight for as long as it is there; its scripts, which set its _alpha, go on.
void Unseen(Apt& apt, uint32_t clip, bool unseen) {
  if (!apt.Defined(clip) || True(apt, clip, "_visible", true) == !unseen) return;
  apt.Set(clip, "_visible", apt.Int(unseen ? 0 : 1));
}

std::string Plain(const std::string& text) { return text == "undefined" || text == "null" ? std::string() : text; }

// Only announce a switch after the match reports the requested team.
using TeamClock = std::chrono::steady_clock;
int pending_team = 0;
TeamClock::time_point team_deadline{}, notice_until{};
std::string team_notice;

// What stays on the screen whatever the match does.
void PollExtra(Apt& apt, UiBridge& bridge, uint32_t root, uint32_t game, bool level, bool on) {
  using Extra = UiBridge::Extra;
  static bool unseen = false;
  const auto time = TeamClock::now();
  if (!level || !on) {
    pending_team = 0;
    notice_until = {};
  }
  if (pending_team && time >= team_deadline) pending_team = 0;
  if (pending_team && apt.Number(apt.At(apt.Member(game, "myTeam"), 0), 0) == pending_team) {
    team_notice = "TEAM SWITCHED   /   TEAM " + std::to_string(pending_team);
    if (bridge.rush.load())
      team_notice = True(apt, game, "isAttacker") ? "TEAM SWITCHED   /   ATTACKING" : "TEAM SWITCHED   /   DEFENDING";
    notice_until = time + std::chrono::seconds(3);
    pending_team = 0;
  }
  if (!on && !unseen) {
    bridge.extra_up = false;
    return;
  }
  unseen = on;
  Extra now{};
  bool any = false;
  // The game saves, or a picture was taken: the clip runs in to its 7th frame, waits there, and out to the 28th.
  const auto note = [&](const char* name, const char* text) {
    const uint32_t clip = apt.Member(root, name);
    if (!apt.Defined(clip)) return;
    Unseen(apt, clip, on);
    const int frame = int(apt.Number(clip, "_currentframe", 1));
    if (frame < 2 || frame > 27 || now.note[0] || apt.Number(clip, "_alpha", 100) < 1) return;
    Copy(now.note, sizeof(now.note), text);
    now.note_fade = frame <= 7 ? float(frame - 1) / 6 : float(28 - frame) / 21;
    now.turning = std::string_view(text) == "SAVING_MSG";
    any = true;
  };
  if (time < notice_until) {
    Copy(now.note, sizeof(now.note), team_notice);
    now.note_fade = std::min(1.f, std::chrono::duration<float>(notice_until - time).count() * 3);
    any = true;
  }
  note("saveMessage", "SAVING_MSG");
  if (level) {
    note("saveScreenShotMessage", "SAVING_SCREENSHOT_MSG");
    if (const uint32_t plate = apt.Member(root, "pauseplate"); apt.Defined(plate)) {
      Unseen(apt, plate, on);
      const int frame = int(apt.Number(plate, "_currentframe", 22));
      if (frame > 1 && frame < 22) now.paused = frame <= 11 ? float(frame - 1) / 10 : float(22 - frame) / 11;
      any = any || now.paused > 0;
    }
    const uint32_t shared = apt.Member(root, "mcS"), mode = apt.Member(root, "mcG");
    if (const uint32_t words = apt.Member(shared, "subtitle"); apt.Defined(words)) {
      apt.Hide(words, on);
      const int frame = int(apt.Number(words, "_currentframe", 7));
      if (frame >= 2 && frame < 7) {
        Copy(now.subtitle[0], sizeof(now.subtitle[0]), Plain(apt.String(apt.Member(words, "setTxt1"))));
        Copy(now.subtitle[1], sizeof(now.subtitle[1]), Plain(apt.String(apt.Member(words, "setTxt2"))));
        now.subtitle_fade = frame < 4 ? 1.f : float(7 - frame) / 4;
        any = any || now.subtitle[0][0] || now.subtitle[1][0];
      }
    }
    // The names while the campaign's first mission begins: two columns of ten, the first name in the row that is highest.
    if (const uint32_t names = apt.Member(mode, "credits"); apt.Defined(names)) {
      static char kept[2][10][48]{};
      apt.Hide(names, on);
      const int out = int(apt.Number(names, "_currentframe", 1));
      const float all = out < 3 ? 1.f : std::clamp(1 - float(out - 3) / 17, 0.f, 1.f);
      for (int side = 0; side < 2; ++side) {
        const uint32_t column = apt.Member(names, side ? "rightCredits" : "leftCredits");
        const int frame = int(apt.Number(column, "_currentframe", 1));
        if (!apt.Defined(column) || frame < 2 || frame > 100) {
          kept[side][0][0] = 0;
          continue;
        }
        now.credits_fade[side] = all * std::min(1.f, float(frame - 1) / 9) * std::min(1.f, float(101 - frame) / 24);
        if (frame < 8) {
          const size_t mark = apt.Mark();
          // The list's own rows: names of texts (SP01_CREDITS_...). Its text boxes get them later than they are looked at
          // here, and have the words they were drawn with ("the text") until then.
          const uint32_t rows = apt.Member(apt.Member(apt.Member(column, "fields"), "crlist"), "_data");
          for (int i = 0; i < 10; ++i) Copy(kept[side][i], sizeof(kept[side][i]), Plain(apt.String(apt.At(rows, i))));
          apt.Release(mark);
        }
        std::memcpy(now.credits[side], kept[side], sizeof(kept[side]));
        any = any || now.credits_fade[side] > 0.01f;
      }
    }
    // A mission's bar or number: [name, 0 a bar or 1 a number, now, least, most].
    if (const uint32_t values = apt.Member(game, "hudCounter"); apt.Length(values) >= 5) {
      const uint32_t clip = apt.ChildWith(shared, "hudBar");
      if (apt.Defined(clip)) {
        apt.Hide(clip, on);
        const int frame = int(apt.Number(clip, "_currentframe", 1));
        const double least = apt.Number(apt.At(values, 3), 0), most = apt.Number(apt.At(values, 4), 1);
        if (frame > 1 && frame < 30 && most != least) {
          now.meter = float(std::clamp((apt.Number(apt.At(values, 2), 0) - least) / (most - least), 0.0, 1.0));
          now.meter_number = apt.Number(apt.At(values, 1), 0) == 1;
          now.meter_fade = frame < 16 ? float(frame - 1) / 14 : float(30 - frame) / 14;
          any = true;
        }
      }
    }
    // The gadgets, shown for a while when one is chosen: extern.kitaw has [its id, its place, percent] of each.
    if (const uint32_t clip = apt.Member(shared, "inv"); apt.Defined(clip)) {
      apt.Hide(clip, on);
      const int frame = int(apt.Number(clip, "_currentframe", 1));
      if (frame > 1 && frame < 79) {
        const uint32_t list = apt.Member(game, "kitaw");
        for (int i = 0; i + 2 < apt.Length(list) && now.gadgets < int(std::size(now.gadget)); i += 3) {
          const std::string id = Text(apt, list, i);
          if (id.empty()) continue;
          const Look& look = LookOf(apt, game, id);
          auto& gadget = now.gadget[now.gadgets++];
          Copy(gadget.name, sizeof(gadget.name), look.name.empty() ? id : look.name);
          Copy(gadget.picture, sizeof(gadget.picture), look.picture);
          gadget.slot = int(apt.Number(apt.At(list, i + 1), 0));
          gadget.part = std::clamp(int(apt.Number(apt.At(list, i + 2), 100)), 0, 100);
        }
        now.gadgets_fade = frame < 8 ? float(frame - 1) / 7 : frame > 71 ? float(79 - frame) / 8 : 1.f;
        any = any || now.gadgets;
      }
    }
  }
  if (!on) {
    bridge.extra_up = false;
    return;
  }
  if (!any) {
    bridge.extra_up = false;
    return;
  }
  while (bridge.hud_lock.test_and_set(std::memory_order_acquire)) {}
  bridge.extra = now;
  bridge.hud_lock.clear(std::memory_order_release);
  bridge.extra_up = true;
}

}  // namespace

// These cameras look through a modeled screen. The HUD reports the
// vehicle for passengers too, even when the soldier still owns the input.
bool EnclosedSight(Apt& apt, uint32_t game) {
  const std::string vehicle = apt.String(apt.Member(game, "vMapId"));
  const std::string sight = apt.String(apt.Member(game, "chId"));
  if (sight == "3ptank") return false;
  if (sight.ends_with("_cannon") || sight.ends_with("_gunner") || sight == "uav_pilot") return true;
  // Secondary seats can use a generic reticle or hide it completely.
  constexpr std::string_view armor[] = {
      "M1A2", "T90R", "M3A3", "BMD3", "BMDA", "MRKV", "BlackEagle",
      "M48V", "T54V", "Sherman", "Chi-Ha", "StalkerT2"};
  for (auto id : armor) if (vehicle == id) return true;
  return false;
}

void PollSight(Apt& apt, UiBridge& bridge, uint32_t root, bool level) {
  g_aim_motion.enclosed_sight.store(level && EnclosedSight(apt, pages::Extern(apt)), std::memory_order_relaxed);
  static bool taken = false;
  const bool on = bridge.hud_on.load();
  Sight now{};
  if (level && (on || taken)) {
    const uint32_t movie = apt.Member(root, "crosshair");
    if (apt.Defined(movie)) TakeCrosshairs(apt, movie, on, bridge.sight_color.load());
    taken = on;
    if (on && apt.Defined(apt.Member(movie, "cch"))) {
      const uint32_t game = pages::Extern(apt);
      if (True(apt, movie, "_visible")) ReadSight(apt, game, movie, now);
      if (const uint32_t shared = apt.Member(root, "mcS"); apt.Defined(apt.Member(shared, "damage"))) {
        ReadBlows(apt, apt.Member(game, "dmg"), false, now);
        ReadBlows(apt, apt.Member(game, "vdmg"), true, now);
      }
    }
  } else if (!level) {
    taken = false;
  }
  while (bridge.hud_lock.test_and_set(std::memory_order_acquire)) {}
  bridge.sight = now;
  bridge.hud_lock.clear(std::memory_order_release);
}

// The words around Vietnam's map have washed out colours (hudlayer_shared: hudTextColorNAM), taken as each of them is made.
void BrightVietnam(Apt& apt, uint32_t root, bool on) {
  constexpr struct {
    const char *name, *own, *bright;
  } kColors[] = {{"WHITE", "0xCBCDC6", "0xF6F6F0"}, {"GREEN", "0x809A5D", "0x96D678"}, {"RED", "0xA7643B", "0xEC543A"}, {"BLUE", "0x6C949E", "0x60BEFF"}};
  const uint32_t colors = apt.Member(root, "hudTextColorNAM");
  if (!apt.Defined(colors) || apt.String(apt.Member(colors, "BLUE")) == (on ? kColors[3].bright : kColors[3].own)) return;
  for (const auto& color : kColors) apt.Set(colors, color.name, apt.Make(on ? color.bright : color.own));
}

void ExpectTeam(int team) {
  pending_team = team;
  team_deadline = TeamClock::now() + std::chrono::seconds(6);
  notice_until = {};
}

void Poll(Apt& apt, UiBridge& bridge, uint32_t root, bool level, bool between_rounds) {
  static bool hidden = false;  // the game's own parts are
  const bool on = bridge.hud_on.load();
  g_bridge = &bridge;
  // What the marks that conquest and rush share stand for (bfbc2_icons.cpp).
  const uint32_t game = level ? pages::Extern(apt) : 0;
  std::string mode_id;
  if (level) {
    bridge.campaign = True(apt, game, "singleplayer");
    mode_id = apt.String(apt.Member(game, "gameModeID"));
    if (mode_id == "undefined" || mode_id == "null") mode_id.clear();
    bridge.conquest = !bridge.campaign && mode_id == "conquest";
    bridge.rush = !bridge.campaign && (mode_id == "goldrush" || mode_id == "squadrush");
  }
  PollExtra(apt, bridge, root, game, level, on);
  Layer layer = level && (on || hidden) ? LayerOf(apt, root) : Layer::kOther;
  const bool hardcore = layer == Layer::kHardcore, victory = layer == Layer::kVictory;
  if (hardcore) layer = Layer::kPlaying;
  static RoleIntro intro;
  if (between_rounds || victory) intro = {};
  else if (layer != Layer::kPlaying) intro.Interrupt();
  static std::array<std::string, 2> clips;
  static int last_rank = -1;
  static TeamClock::time_point rank_check{};
  static bool had_level = false;
  static bool end_pending = false;
  static TeamClock::time_point end_since{};
  if (!level && had_level) {
    bridge.xm8_prototype_equipped = false;
    bridge.rewards.Clear();
    clips = {};
    bridge.earned_items.Clear();
    last_rank = -1;
  }
  if (!level) {
    end_pending = false;
    g_tip_read = false;
    g_tip_number = 0;
    while (bridge.tactical_lock.test_and_set(std::memory_order_acquire)) {}
    bridge.tactical = {};
    bridge.tactical_lock.clear(std::memory_order_release);
  }
  had_level = level;
  if (layer == Layer::kOther) {
    end_pending = false;
    bridge.hud_up = false;
    if (!level) hidden = false;  // the next level's movies are new
    return;
  }
  const uint32_t shared = apt.Member(root, "mcS"), mode = apt.Member(root, "mcG");
  const uint32_t ammo = apt.Member(shared, "ammoBar"), grenades = apt.Member(shared, "grenades"), squad = apt.Member(shared, "squad");
  const bool alone = bridge.campaign;
  const bool conquest = bridge.conquest;
  for (const uint32_t clip : {ammo, grenades, apt.Member(shared, "damage"), apt.Member(shared, "vehDamage")}) apt.Hide(clip, on);
  const uint32_t feed = apt.Member(shared, "deatServerMessage"), own = apt.Member(shared, "deathLocalMessage");
  const uint32_t score = apt.Member(shared, "scoreEvent");
  if (!alone) {
    for (const uint32_t clip : {squad, feed, own, score}) apt.Hide(clip, on);
  }
  // The rest that the match says keeps the game's look, at our size.
  const float size = on ? bridge.prompt_size.load() : 1.f;
  Resize(apt, apt.Member(shared, "interactives"), size, 640, 304.3f, 640, 424);
  const uint32_t hint = apt.Member(shared, "hint"), notice = apt.Member(shared, "playerTextMessage");
  const uint32_t counter = apt.Member(shared, "timeCounter"), last_man = apt.Member(shared, "lastManStanding");
  const uint32_t revived = apt.Member(shared, "revived"), lock = apt.Member(shared, "lockAlert");
  const uint32_t award = apt.Member(shared, "awardMessage"), found = apt.Member(shared, "pickupMessage");
  const uint32_t maps = apt.Member(shared, "vhMaps"), health = apt.Member(shared, "vHealth");
  const uint32_t timer = apt.Member(shared, "onslaught_timer"), order = apt.Member(mode, "adhint");
  for (const uint32_t clip : {hint, notice, counter, last_man, revived, lock, award, found, maps, health, timer, order}) apt.Hide(clip, on);
  const uint32_t squads = apt.Member(mode, "fBars");
  // Vietnam's round map stays the game's own. What it writes on it is there twice, once for the hardcore servers, and
  // the game never takes one of them away: ours stands over the map instead (bfbc2_hud_view.cpp).
  const bool vietnam = apt.String(apt.Member(game, "mod")) == "VIETNAM", map_on = on && !vietnam;
  if (vietnam) BrightVietnam(apt, root, on);
  if (apt.Defined(squads) && !vietnam) {
    for (const uint32_t clip : {squads, apt.Member(mode, "mapInfo1")}) apt.Hide(clip, on);
  }
  const uint32_t updated = apt.Member(mode, "messageUpdate"), finished = apt.Member(mode, "messageFinished");
  const uint32_t missions = apt.Member(mode, "missionUpdate"), death = apt.Member(mode, "spDeath");
  if (alone) {
    for (const uint32_t clip : {updated, finished, missions, death, apt.Member(mode, "mapInfo1")}) apt.Hide(clip, on);
  }
  // Converted maps can have a gameModeID without a mapInfo row. During
  // play (not loading), the second mapInfo field is also a mode ID.
  const uint32_t map_info = apt.At(apt.Member(game, "mapInfo"), 0);
  if (layer == Layer::kKilled && mode_id.empty() && apt.Defined(map_info)) mode_id = Text(apt, map_info, 1);
  const bool killed = layer == Layer::kKilled && !alone && mode_id != "onslaught";
  if (killed) apt.Hide(apt.ChildWith(shared, "killedGametipHeader"), on);  // the clip with all of that screen has no name
  // Onslaught has conquest's map frame, under its round's time.
  if (conquest || mode_id == "onslaught") {
    for (const char* name : {"mapInfo1", "mapInfo1_NAM", "mapInfo1_NAM_HC"}) apt.Hide(apt.Member(mode, name), on);
    apt.Hide(apt.Member(mode, "mmFrame"), map_on);
  }
  const uint32_t objective = alone || conquest ? 0 : apt.Member(apt.Member(mode, "mapInfo1"), "reinf");
  const bool rush = apt.Defined(objective);
  if (rush) {
    for (const char* name : {"mapInfo1", "mapInfo1_NAM", "mapInfo1_HC_NAM"}) apt.Hide(apt.Member(mode, name), on);
    apt.Hide(apt.Member(mode, "mmFrame"), map_on);
  }
  // What the use key does here: the words and the bar are ours, a picture beside them (a weapon, a kit) stays.
  const uint32_t use = apt.Member(shared, "interactives"), types = apt.Member(use, "types");
  const uint32_t words = apt.Member(types, "ctxt"), work = apt.Member(types, "sdk_bar");
  const uint32_t tips = apt.Member(types, "ctxtip");  // what a weapon says: overheated, reloading, a lock
  const int tip = apt.Defined(tips) ? int(apt.Number(tips, "_currentframe", 1)) : 0;
  if (apt.Defined(use)) apt.Hide(use, on);
  hidden = on;
  if (!on) {
    bridge.hud_up = false;
    return;
  }

  // Resolve one earned ID per poll on the movie thread, never from the
  // server's score callback or while holding the cross-module queue lock.
  UiBridge::Reward item;
  if (bridge.earned_items.Pop(item)) {
    const auto& look = LookOf(apt, game, item.title);
    auto title = look.name.empty() ? std::string(item.title) : look.name;
    std::replace(title.begin(), title.end(), '_', ' ');
    const auto image = look.picture.empty() ? pages::UnlockIcon(item.title) : look.picture;
    bridge.rewards.Push(item.kind, title.c_str(), image.c_str());
  }
  // Clients can receive a replicated promotion without an award movie.
  // Establish a baseline first so joining a server never counts as a level-up.
  if (!alone && !bridge.hosting.on.load() && TeamClock::now() >= rank_check) {
    rank_check = TeamClock::now() + std::chrono::seconds(1);
    const auto mark = apt.Mark();
    const auto rows = apt.Member(game, "friendlyTeamScores");
    for (int i = 0; i < std::min(apt.Length(rows), 64); ++i) {
      const auto row = apt.At(rows, i);
      if (apt.Number(apt.At(row, 7), 0) != 1) continue;
      const int rank = int(apt.Number(apt.At(row, 3), -1));
      if (rank < 0 || rank > 50) break;
      if (last_rank >= 0 && rank > last_rank) {
        char icon[64];
        std::snprintf(icon, sizeof(icon), "awards/images/ranks/r%03d", rank);
        bridge.rewards.Push(UiBridge::Reward::Promotion, ("Rank " + std::to_string(rank)).c_str(), icon);
      }
      last_rank = std::max(last_rank, rank);
      break;
    }
    apt.Release(mark);
  }

  Hud now{};
  Copy(now.mode_id, sizeof(now.mode_id), mode_id);
  if (apt.Defined(map_info)) Copy(now.map_name, sizeof(now.map_name), Text(apt, map_info, 0));
  now.killed = layer == Layer::kKilled;
  now.hardcore = hardcore;
  now.item_kit = -1;
  now.hint[0].input = now.hint[1].input = -1;
  now.place = int8_t(g_place.load(std::memory_order_relaxed));
  if (victory) {
    const uint32_t text = apt.Member(shared, "outcomeText"), more = apt.Member(shared, "onsMessage");
    // Read the game's actual result before hiding its movie. The victory
    // layer is used for both results, and a previous win can persist briefly.
    const auto caption = apt.Defined(text) ? apt.Caption(text) : std::string{};
    if (apt.Defined(more) && True(apt, more, "_visible")) Copy(now.outcome_text, sizeof(now.outcome_text), apt.Caption(more));
    apt.Hide(text, on);
    apt.Hide(more, on);
    if (!end_pending) {
      end_pending = true;
      end_since = TeamClock::now();
    }
    if (TeamClock::now() - end_since >= std::chrono::milliseconds(450)) {
      std::string result = caption;
      for (char& ch : result) if (ch >= 'a' && ch <= 'z') ch -= 'a' - 'A';
      const auto win = apt.Number(game, "eorWasWinning", -1);
      // Captions may be localization keys (possibly followed by arguments).
      if (const auto sep = result.find('\x1f'); sep != std::string::npos) result.resize(sep);
      const auto has = [&](std::string_view token) { return result.find(token) != std::string::npos; };
      if (has("DEFEAT") || has("LOST") || has("LOSE") || has("LOSS")) now.outcome = 2;
      else if (has("VICTORY") || has("WON") || has("_WIN")) now.outcome = 1;
      else if (win == 0 || win == 1) now.outcome = win == 1 ? 1 : 2;
    }
  } else {
    end_pending = false;
  }
  if (!now.killed && !victory) {
    InVehicle(apt, game, root, maps, now.vehicle);
    g_seats.store(now.vehicle.seats, std::memory_order_relaxed);
    // [[the text, the pad's input], ...]
    const uint32_t data = apt.Member(root, "hintData");
    if (apt.Number(hint, "numVis", 0) > 0 && apt.Number(hint, "_currentframe", 1) > 1) {
      now.hint_fade = 1;
      for (int i = 0; i < std::min(apt.Length(data), 2); ++i) {
        const uint32_t line = apt.At(data, i);
        Copy(now.hint[i].text, sizeof(now.hint[i].text), Text(apt, line, 0));
        const int input = int(apt.Number(apt.At(line, 1), 47));
        now.hint[i].input = input >= 0 && input < 46 ? int8_t(input) : int8_t(-1);
      }
    }
    now.lock = apt.Defined(lock) ? float(std::clamp(apt.Number(game, "locka", 0), 0.0, 1.0)) : 0;
    if (now.lock < 0.05f) now.lock = 0;
  }
  if (!victory) {
    if (apt.Number(notice, "_currentframe", 1) > 2 && apt.Number(notice, "_currentframe", 1) < 601) {
      const uint32_t line = apt.Member(notice, "mcBlinkingMessage");
      Copy(now.notice, sizeof(now.notice), apt.String(apt.Member(root, "curPlayerTextMsg")));
      now.notice_fade = apt.Defined(line) && now.notice[0] ? Fade(apt, line) : 0;
    }
    if (apt.Defined(counter) && True(apt, counter, "_visible")) {
      Copy(now.counter, sizeof(now.counter), apt.String(apt.Member(root, "tc_msg")));
      Copy(now.counter_left, sizeof(now.counter_left), apt.String(apt.Member(root, "tc_time")));
      if (std::string_view(now.counter) == "undefined") now.counter[0] = 0;
    }
    now.last_man = apt.Defined(last_man) && True(apt, last_man, "_visible");
    if (const int frame = int(apt.Number(revived, "_currentframe", 1)); frame > 1 && frame < 113) {
      Copy(now.revived, sizeof(now.revived), "MP_REVIVED_MESSAGE\x1f" + apt.String(apt.Member(revived, "_rn")));
      now.revived_fade = std::min(1.f, float(113 - frame) / 60);
    }
    // An award or something found: its name comes with it, its picture's name is what the game loaded.
    for (const uint32_t clip : {award, found}) {
      auto& previous = clips[clip == award ? 0 : 1];
      if (!apt.Defined(clip) || !True(apt, clip, "_visible")) {
        previous.clear();
        continue;
      }
      const uint32_t picture = clip == award ? apt.Member(clip, "preload")
                                             : apt.Path(clip, {"awardPos", "awardRot", "awardScale", "awardImage"});
      const auto name = apt.Caption(apt.Member(clip, "awardName"));
      if (name.empty() || name == "undefined" || previous == name) continue;
      const auto image = apt.String(apt.Member(picture, "_id"));
      const auto rank = apt.Caption(apt.Member(clip, "awardRank"));
      const bool promotion = image.find("/ranks/") != std::string::npos;
      const bool equipment = image.find("/items/") != std::string::npos ||
                             image.find("/weapons/") != std::string::npos ||
                             image.find("/specializations/") != std::string::npos;
      const auto kind = promotion ? UiBridge::Reward::Promotion :
                        clip == found || equipment ?
                        UiBridge::Reward::Unlock : UiBridge::Reward::Award;
      bridge.rewards.Push(kind, name.c_str(), image.c_str(), rank.c_str());
      previous = name;
    }
    if (!between_rounds && !now.killed && !alone) {
      const int frame = int(apt.Number(order, "_currentframe", 1));
      if (intro.Show(TeamClock::now(), bridge.rush.load(), frame)) {
        const double attack = apt.Number(game, "isAttacker", -1);
        now.order = attack == 1 ? 1 : attack == 0 ? 2 : 0;
        now.order_fade = std::clamp(std::min(float(frame), float(RoleIntro::kEnd - frame)) / 30, 0.f, 1.f);
      }
    }
  }
  if (apt.Defined(timer) && !alone && mode_id == "onslaught") {
    const uint32_t field = apt.Path(timer, {"timer", "timer", "field"});
    Copy(now.timer, sizeof(now.timer), apt.Caption(field));
    Copy(now.best, sizeof(now.best), apt.Caption(apt.Member(timer, "best")));
  }
  if (alone && !victory) {
    // refresh() keeps the words in the clip; it goes from 'delay' (2) through 'hide' (5) to 'disabled' (22).
    for (const uint32_t clip : {missions, updated, finished}) {
      const int frame = int(apt.Number(clip, "_currentframe", 22));
      if (!apt.Defined(clip) || frame < 2 || frame > 21) continue;
      Copy(now.mission, sizeof(now.mission), apt.String(apt.Member(clip, "_txt")));
      now.mission_done = clip == finished;
      now.mission_fade = frame < 5 ? 1.f : std::clamp(1 - float(frame - 5) / 16, 0.f, 1.f);
      const uint32_t list = clip == finished ? 0 : apt.Member(game, "secondaryObjectives");
      int count = 0;
      for (int i = 0; i < apt.Length(list) && count < int(std::size(now.mission_more)); ++i) {
        const uint32_t line = apt.At(list, i);
        if (apt.Number(apt.At(line, 2), 0) != 0) continue;
        Copy(now.mission_more[count++], sizeof(now.mission_more[0]), Text(apt, line, 0));
      }
      if (std::string_view(now.mission) == "undefined") now.mission[0] = 0;
    }
    const int frame = int(apt.Number(death, "_currentframe", 117));
    now.mission_death = apt.Defined(death) && frame >= 2 && frame < 117;
  }
  if (killed) Killer(apt, game, now.killer);
  else g_tip_read = false;
  // Match the hosted scoreboard. Only fill display fields in this HUD snapshot.
  const auto profile = !alone && bridge.hosting.on.load(std::memory_order_relaxed)
                           ? ReadSetting<std::string>("bfbc2.user_profile_name", "") : std::string{};
  const auto blank = [](std::string_view name) { return name.find_first_not_of(" \t") == std::string_view::npos; };
  if (!alone) {
    now.feed_count = Kills(apt, game, feed, "HUD_SERVER_KILLMESSAGE_SUICIDE", now.feed, int(std::size(now.feed)));
    now.own_count = Kills(apt, game, own, "HUD_LOCAL_KILLMESSAGE_SUICIDE", now.own, int(std::size(now.own)));
    if (!blank(profile)) {
      for (int i = 0; i < now.own_count; ++i) {
        auto& local = now.own[i];
        if (!local.whom[0]) continue;
        if (blank(local.who)) Copy(local.who, sizeof(local.who), profile);
        else if (profile != local.who) continue;
        // An absent attacker alone can also be an environmental death.
        for (int j = 0; j < now.feed_count; ++j) {
          auto& row = now.feed[j];
          if (blank(row.who) && !std::strcmp(row.whom, local.whom) && !std::strcmp(row.by, local.by))
            Copy(row.who, sizeof(row.who), profile);
        }
      }
    }
    // The points: the first of those that wait is on the screen while its clip is there.
    if (const uint32_t words = apt.Member(score, "sc0"); apt.Defined(words)) {
      const uint32_t first = apt.At(apt.Member(score, "scoring"), 0);
      if (const std::string text = Text(apt, first, 0); !text.empty()) {
        Copy(now.score, sizeof(now.score), text + '\x1f' + Text(apt, first, 1));
        now.score_fade = Fade(apt, words);
      }
    }
    const uint32_t sum = apt.Member(score, "summer");
    if (apt.Defined(apt.Member(sum, "t")) && apt.Number(sum, "count", 0) > 1) now.total = int(apt.Number(sum, "sum", 0));
  }
  // wname is available even while the ammo bar fades or is hidden.
  const std::string weapon_id = apt.String(apt.At(apt.Member(game, "wname"), 0));
  const auto weapon_name = WeaponName(apt, game, weapon_id);
  const auto xm8_prototype = [](std::string_view name) {
    // Match the rifle only, leaving the Compact and LMG on the normal path.
    char key[20]{};
    size_t n = 0;
    for (char c : name) {
      if (c == ' ' || c == '_' || c == '-') continue;
      if (n == sizeof(key)) return false;
      key[n++] = c >= 'A' && c <= 'Z' ? char(c + 'a' - 'A') : c;
    }
    const std::string_view id(key, n);
    return id == "xm8" || id == "xm8p" || id == "xm8prototype" ||
           id == "usrglxm8" || id == "usrifxm8";
  };
  bridge.weapon_reloading.store(apt.Number(game, "reloading", 0) > 0, std::memory_order_relaxed);
  bridge.xm8_prototype_equipped.store(!now.killed && !victory &&
      (xm8_prototype(weapon_id) || xm8_prototype(weapon_name)), std::memory_order_relaxed);
  now.ammo = !now.killed && !victory && True(apt, ammo, "_visible");
  if (now.ammo) {
    now.clip = int(apt.Number(game, "sldAmmo", 0));
    now.reserve = int(apt.Number(game, "sldAmmoBP", 0));
    now.low = apt.Number(game, "ammo", 1) < 0.3;
    now.grenades = True(apt, grenades, "_visible") ? int(apt.Number(game, "ammoGrenades", 0)) : -1;
    Copy(now.weapon, sizeof(now.weapon), weapon_name);
  }
  if (!alone && True(apt, squad, "isVis")) {
    now.looking = True(apt, game, "lookingForSquad");
    const uint32_t mates = apt.Member(game, "squad");
    bool listed = false;
    uint32_t unnamed = 0;
    for (int i = 0; !now.looking && i < std::min(apt.Length(mates), 4); ++i) {
      const uint32_t mate = apt.At(mates, i);
      const std::string name = Text(apt, mate, 0);
      if (blank(name)) {
        if (!unnamed) unnamed = mate;
        continue;
      }
      listed = listed || name == profile;
      Hud::Mate& to = now.mates[now.mate_count++];
      Copy(to.name, sizeof(to.name), name);
      to.kit = int8_t(apt.Number(apt.At(mate, 1), -1));
      to.leader = apt.Number(apt.At(mate, 2), 0) != 0;
      to.vehicle = !apt.String(apt.At(mate, 6)).empty();
    }
    if (!now.looking && !now.killed && !victory && !listed && !blank(profile) &&
        apt.Length(mates) > 0 && now.mate_count < int(std::size(now.mates))) {
      auto& self = now.mates[now.mate_count++];
      Copy(self.name, sizeof(self.name), profile);
      self.local = true;
      self.kit = unnamed ? int8_t(apt.Number(apt.At(unnamed, 1), -1)) : -1;
      self.leader = unnamed && apt.Number(apt.At(unnamed, 2), 0) != 0;
    }
  }
  const bool uses = !now.killed && !victory && apt.Defined(types) && True(apt, use, "_visible", true) && True(apt, types, "_visible", true);
  if (uses && tip >= 8) {
    // The last one: the trigger is in the hand and no charge lies anywhere (HUD_CTX_NO_C4, which has no text).
    Copy(now.prompt, sizeof(now.prompt), tip < 16 ? "HUD_CTX_OVERHEAT" : tip < 24 ? "HUD_CTX_COOLDOWN" : tip < 31 ? "HUD_CTX_RELOADING"
                                         : tip < 39 ? "HUD_CTX_MISSILE_LOCK" : tip < 46 ? "HUD_CTX_RELOAD" : "@PC_NO_CHARGE");
    now.prompt_plain = tip < 39 || tip >= 46;
    now.prompt_fade = 1;
  } else if (uses && apt.Defined(words)) {
    const std::string key = apt.String(apt.Member(types, "iText"));
    if (!key.empty() && key != "undefined") Copy(now.prompt, sizeof(now.prompt), key);
    // The clip's part for this: the kits from 8 (assault, demolition, recon, specialist, support), the
    // weapons that lie there from 13, a vehicle at 18 and 20.
    const int part = int(apt.Number(types, "_currentframe", 1));
    constexpr int8_t kKits[] = {0, 1, 2, 3, 4};
    if (part >= 8 && part <= 12) now.item_kit = kKits[part - 8];
    if (part >= 13 && part <= 15) {
      const uint32_t things = apt.Member(game, "weaponPickups");
      for (int i = 0; i < std::min({apt.Length(things), part == 13 ? 1 : 2, 2}); ++i) {
        const std::string id = Text(apt, things, i);
        const Look& look = LookOf(apt, game, id);
        Copy(now.item[i].name, sizeof(now.item[i].name), look.name.empty() ? id : look.name);
        Copy(now.item[i].picture, sizeof(now.item[i].picture), look.picture);
      }
    }
    if (part == 20) {
      const std::string id = apt.String(apt.Member(game, "curIntParam"));
      if (!id.empty() && id != "undefined") Copy(now.item[0].name, sizeof(now.item[0].name), VehicleName(id));
    }
    now.prompt_fade = float(std::clamp(apt.Number(types, "_alpha", 100) / 100, 0.0, 1.0));
    now.work = apt.Defined(work) && True(apt, work, "_visible", true);
    if (now.work) now.work_part = float(std::clamp((apt.Number(work, "_currentframe", 1) - 1) / 99, 0.0, 1.0));
  }
  const int view = int(apt.Number(root, "_minimap_hud", 0));
  now.map = !now.killed && !victory && !hardcore && (view == 1 || (alone && view == 4));  // small, or a mission's
  const auto teams = [&] {
    const uint32_t faction = apt.Member(game, "hudFaction");
    for (int side = 0; side < 2; ++side) {
      const int who = int(apt.Number(apt.At(faction, side), 0));
      std::snprintf(now.team[side], sizeof(now.team[side]), who == 2 && vietnam ? "MP_SHORT_TEAM_NAM_CQ_%d" : "MP_SHORT_TEAM_CQ_%d", who);
    }
  };
  now.own_map = vietnam;
  const bool head = now.map || (hardcore && !alone);
  if (head && rush) {
    now.rush = true;
    now.attacking = True(apt, game, "isAttacker");
    teams();
    // The attackers' count is only in the game's own text.
    const uint32_t side = apt.Member(objective, now.attacking ? "home_attacker" : "away_attacker");
    now.tickets[now.attacking ? 0 : 1] = std::atoi(apt.Caption(apt.Member(apt.Member(side, "txt"), "txt")).c_str());
    // The crates of this part of the map, from the first to before the second number.
    const uint32_t state = apt.Member(game, "mpObjInfo"), part = apt.Member(game, "activeCrates");
    const int first = int(apt.Number(apt.At(part, 0), 0)), end = std::min(int(apt.Number(apt.At(part, 1), 0)), first + 2);
    now.crate[0] = now.crate[1] = -1;
    for (int i = std::max(first, 0); i < end; ++i) {
      const int is = int(apt.Number(apt.At(state, i), 3));
      now.crate[i - first] = int8_t(is >= 0 && is <= 2 ? is : -1);
    }
  }
  if ((now.map || hardcore) && !alone && !vietnam && apt.Defined(squads)) {
    now.deathmatch = true;
    now.kills_to_win = int(apt.Number(game, "tdmMaxKillCount", 0));
    now.own_squad = int(apt.Number(apt.At(apt.Member(game, "myTeam"), 0), 1)) - 1;
    const uint32_t kills = apt.Member(game, "tdmScore");
    for (int i = 0; i < 4; ++i) now.kills[i] = int(apt.Number(apt.At(kills, i), 0));
  }
  if (head && conquest) {
    now.conquest = true;
    teams();
    for (int side = 0; side < 2; ++side) {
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

// The hit marker and the kill marker, from the game's own events for its movies and not from the movies: those run at 30
// frames a second, and the rows of who killed whom wait for each other (24 frames each), so a second kill was late.
// sub_82EA5290(menus, name) sends an event without values; "uCHit" is a shot of the soldier's that hit an enemy.
//
// Who killed whom comes as a message of its own, behind the server's other ones: with a real server that is a good while
// after the enemy fell. The hit and the enemy's fall come with the state of the world, in the same update. So an enemy
// who falls in the moment that a hit of ours is told is ours, and the message about it later is not shown again.
//
// Both wait in the buffer that smooths the others' movement, though, and a bullet that only the server saw hit gave no
// mark until its message. The update itself is read before that: a soldier's health, and behind it the number of the
// player who hurt him last (the server's soldier keeps it at +0x178, sub_82CBB7E0, and sends it in sub_82CB1488). So the
// mark of a kill comes when the update does (sub_82E8C458), for the own kills only; the rest is for what it leaves out.
//
// "uCHit" itself is late by the way to the server and back, too: the server tells the soldier when and whom he hit last,
// and the HUD looks at that. But the own bullets fly on this side as well, and the game knows here at once what each one
// runs into (sub_82CF1388): an enemy soldier is a hit then, and he is the one whose fall is ours.
namespace bfbc2::hud {
struct KillWatch {
  using Clock = std::chrono::steady_clock;
  static constexpr auto kTogether = std::chrono::milliseconds(120);
  struct Player {
    uint32_t object = 0, soldier = 0;
    bool alive = false;
    uint64_t account = 0;
  };
  std::array<Player, 64> players{};
  ScoreLives lives;
  Clock::time_point sampled{};
  Clock::time_point polled{}, looked{}, hit{}, fell{}, told{};
  int early = 0;  // shown before their message
  // The soldiers that own bullets ran into, and when.
  struct Struck {
    uint32_t soldier = 0;
    Clock::time_point at{};
  };
  std::array<Struck, 8> struck{};
  Clock::time_point seen{};  // the last of them
  std::mutex mutex;          // bullets fly in another step of the game than the one that draws the HUD
  // The AI's soldiers are not players: all soldiers that are there, and whether each was alive at the last look.
  struct Soldier {
    bool alive = false, enemy = false;  // enemy: as long as he lived, a fallen one may have no side
    uint32_t look = 0;
  };
  std::unordered_map<uint32_t, Soldier> soldiers;
  uint32_t look = 0;
  bool WasAlive(uint32_t soldier) {
    std::lock_guard lock(mutex);
    const auto it = soldiers.find(soldier);
    return it != soldiers.end() && it->second.alive;
  }

  // told: the mark is shown by the game's own word (the campaign, where that comes at once).
  void Strike(uint32_t soldier, bool told_by_game = false) {
    std::lock_guard lock(mutex);
    const auto now = Clock::now();
    // Dead by the server's word already, he only did not fall yet.
    if (const auto it = updates.find(soldier); it != updates.end() && it->second.fallen && now - it->second.fell < std::chrono::seconds(5)) return;
    if (!told_by_game) seen = now;
    Struck* to = &struck[0];
    for (Struck& s : struck) {
      if (s.soldier == soldier) {
        to = &s;
        break;
      }
      if (s.at < to->at) to = &s;
    }
    *to = {soldier, now};
    if (g_bridge && !told_by_game) g_bridge->sight_hits.fetch_add(1);
  }
  bool TakeStruck(uint32_t soldier, Clock::time_point now) {
    std::lock_guard lock(mutex);
    for (Struck& s : struck) {
      if (!soldier || s.soldier != soldier) continue;
      const bool ours = now - s.at < std::chrono::milliseconds(700);
      s = {};
      return ours;
    }
    return false;
  }
  // The server's word on hits that were shown already.
  bool Known() {
    std::lock_guard lock(mutex);
    return Clock::now() - std::max(seen, shown) < std::chrono::milliseconds(500);
  }

  // What the server's updates said of each soldier (sub_82E8C458 below).
  struct Update {
    float health = 0;
    bool known = false, fallen = false;
    Clock::time_point fell{}, at{};
  };
  std::unordered_map<uint32_t, Update> updates;
  Clock::time_point shown{};  // the last hit that was marked by an update
  void Arrive(uint32_t soldier, float health, bool mine) {
    const auto now = Clock::now();
    bool kill = false, hit = false;
    {
      std::lock_guard lock(mutex);
      Update& last = updates[soldier];
      if (health <= 0) {
        // Told again, or another soldier at the same place of the memory.
        if (!last.fallen || now - last.fell > std::chrono::seconds(5)) {
          kill = mine;
          last.fell = now;
        }
        last.fallen = true;
        for (Struck& s : struck) {
          if (s.soldier == soldier) s = {};
        }
      } else {
        hit = mine && (!last.known || health < last.health);
        last.fallen = false;
      }
      last.health = health;
      last.known = true;
      last.at = now;
      if (updates.size() > 256) std::erase_if(updates, [&](const auto& u) { return now - u.second.at > std::chrono::seconds(60); });
    }
    if (kill) {
      Kill(now, "the server's update");
    } else if (hit && !Known()) {
      {
        std::lock_guard lock(mutex);
        shown = now;
      }
      if (g_bridge) g_bridge->sight_hits.fetch_add(1);
    }
  }
  // An update told of this fall, and whose it was: seeing him fall says nothing new.
  bool Settled(uint32_t soldier, Clock::time_point now) {
    std::lock_guard lock(mutex);
    const auto it = updates.find(soldier);
    return it != updates.end() && it->second.fallen && now - it->second.fell < std::chrono::seconds(5);
  }

  // How long the mark of a kill took, the first ones of a run: from the last own bullet that hit somebody.
  void Report(const char* how) {
    static std::atomic<int> lines{0};
    if (seen == Clock::time_point{} || lines.fetch_add(1) >= 24) return;
    REXLOG_INFO("[HitMarker] a kill, by {}, {} ms after the bullet hit", how, std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - seen).count());
  }

  void Kill(Clock::time_point now, const char* how = "the enemy's fall") {
    {
      std::lock_guard lock(mutex);
      Report(how);
      hit = fell = {};
      told = shown = now;  // the server's word on the shot that killed is no new hit
      ++early;
    }
    if (g_bridge) g_bridge->sight_kills.fetch_add(1);
  }
  void Hit() {
    const auto now = Clock::now();
    hit = now;
    if (now - fell < kTogether) Kill(now);
  }
  void Message() {
    {
      std::lock_guard lock(mutex);
      if (early > 0 && Clock::now() - told < std::chrono::seconds(3)) {
        --early;
        Report("the server's message (shown already)");
        return;
      }
      early = 0;
      Report("the server's message");
    }
    if (g_bridge) g_bridge->sight_kills.fetch_add(1);
  }
};
KillWatch g_kills;

ScoreLives CurrentLives() {
  ScoreLives lives;
  {
    std::lock_guard lock(g_kills.mutex);
    if (KillWatch::Clock::now() - g_kills.sampled > std::chrono::milliseconds(500)) return {};
    lives = g_kills.lives;
  }
  // The local profile can be substituted only while TU6 formats a name.
  for (auto& row : lives.players) {
    if (row.local && std::string_view(row.name).find_first_not_of(" \t") == std::string_view::npos)
      Copy(row.name, 16, ReadSetting<std::string>("bfbc2.user_profile_name", ""));
  }
  return lives;
}
}  // namespace bfbc2::hud

// The object that knows the players: at +0x2C their list, which has their number at +4, the own one at +0xB4 and all of
// them by number at +0xB8. A player has his side at +0x30 (the soldier has a function for it, the player does not) and
// gives his soldier, or none, by the function at 0x34; a soldier has his health's at +0x2C, function 8.
REX_EXTERN(sub_82CED8F0);

// The HUD iterates the packed active roster (sub_82CE6A78). Numbered
// slots can have holes after disconnects and bot replacements.
static std::pair<uint32_t, uint32_t> ActiveRoster(const uint8_t* base, uint32_t players) {
  using bfbc2::hud::Word;
  if (!players) return {};
  const uint32_t first = Word(base, players + 0x94), last = Word(base, players + 0x98);
  if (!first || last < first || last - first > 64 * 4 || ((last - first) & 3)) return {};
  return {first, (last - first) / 4};
}

// World lists include non-vehicles. Their +12 field can be flags rather
// than a Data pointer. Copy speculative names before parsing them, including
// the two guest pointers, so a page disappearing mid-sample drops one icon.
static bool CopyTacticalBytes(void* dst, const uint8_t* src, size_t size) {
#if defined(_WIN32) && defined(_MSC_VER)
  __try {
    std::memcpy(dst, src, size);
  } __except (GetExceptionCode() == 0xC0000005u ? 1 : 0) {
    return false;
  }
#else
  std::memcpy(dst, src, size);
#endif
  return true;
}

static void WatchTactical(PPCContext& from, uint8_t* base) {
  using bfbc2::hud::Real;
  using bfbc2::hud::Word;
  // Client HUD classes from sub_82D93660 (flags) and sub_82D93D90
  // (objective markers). Server capture entities live in a different world.
  constexpr uint32_t kFlagClass = 0x83D15B48, kMarkerClass = 0x83D18C50;
  auto* bridge = bfbc2::hud::g_bridge;
  if (!bridge) return;
  const auto now = std::chrono::steady_clock::now();
  static auto looked = now - std::chrono::milliseconds(50);
  if (now - looked < std::chrono::milliseconds(33)) return;
  looked = now;
  bfbc2::UiBridge::Tactical tac{};
  tac.sampled = now;
  uint32_t own = 0, lists = 0;
  static int reported = -1;
  const auto report = [&](int state) {
    if (state == reported) return;
    reported = state;
    REXLOG_INFO("[Tactical] state={} player={} flags={} own=0x{:X} lists=0x{:X}",
                state, tac.player ? 1 : 0, tac.flags, own, lists);
  };
  const auto clear = [&] {
    report(0);
    while (bridge->tactical_lock.test_and_set(std::memory_order_acquire)) {}
    bridge->tactical = {};
    bridge->tactical_lock.clear(std::memory_order_release);
  };
  PPCContext ctx = from;
  ctx.r1.u64 = (from.r1.u32 - 512) & ~15u;
  sub_82CED8F0(ctx, base);
  const uint32_t client = ctx.r3.u32, players = client ? Word(base, client + 0x2C) : 0;
  own = players ? Word(base, players + 0xB4) : 0;
  const uint32_t world = client ? Word(base, client + 4) : 0, entities = world ? Word(base, world + 4) : 0;
  lists = entities ? Word(base, entities + 0x30A4) : 0;
  if (!own) return clear();
  const auto call = [&](uint32_t object, uint32_t slot) -> uint32_t {
    ctx.r3.u64 = object;
    const uint32_t functions = Word(base, object), function = functions ? Word(base, functions + slot) : 0;
    if (!function) return 0;
    ctx.ctr.u64 = function;
    REX_CALL_INDIRECT_FUNC(function);
    return ctx.r3.u32;
  };
  auto* thread = rex::kernel::ThreadState::Get();
  auto* memory = thread ? thread->GetAddressSpace() : nullptr;
  const auto readable = [&](uint32_t at, uint32_t n) {
    // GetReadOnlySpan checks protection only. Reserved pages can still
    // advertise read access even though no storage has been committed.
    if (!memory || at < 0x10000 || !n || n - 1 > UINT32_MAX - at) return false;
    auto* heap = memory->LookupHeap(at);
    const uint64_t end = uint64_t(at) + n;
    if (!heap || end > uint64_t(heap->GetHeapBase()) + heap->GetHeapSize()) return false;
    const uint64_t step = heap->GetPageSize();
    for (uint64_t page = at & ~(step - 1); page < end; page += step) {
      uint32_t protect = 0, state = 0;
      if (!heap->QueryProtect(uint32_t(page), &protect, &state) ||
          !(state & rex::kernel::kMemoryAllocationCommit) || !(protect & rex::kernel::kMemoryProtectRead))
        return false;
    }
    return true;
  };
  const auto byte_at = [&](uint32_t address) { return readable(address, 1) ? base[address] : uint8_t(0); };
  const auto half_at = [&](uint32_t address) {
    return readable(address & ~3u, 4) ? Word(base, address & ~3u) >> ((address & 2) ? 0 : 16) & 0xFFFF : 0;
  };
  const auto matrix = [&](uint32_t entity) -> uint32_t {
    if (!readable(entity + 0x26, 6)) return 0;
    const uint32_t at = Word(base, entity + 0x28);
    if (!at) return 0;
    if (!(half_at(entity + 0x26) & 0x100)) return readable(at, 0x3C) ? at : 0;
    if (!readable(at + 0xE, 1)) return 0;
    const uint32_t posed = at + uint32_t(byte_at(at + 0xE)) * 0x50 + 0x10;
    return readable(posed, 0x3C) ? posed : 0;
  };
  const auto place = [&](uint32_t entity, float& x, float& z) -> bool {
    const uint32_t at = matrix(entity);
    if (!at) return false;
    x = Real(base, at + 0x30), z = Real(base, at + 0x38);
    return std::isfinite(x + z) && std::abs(x) < 20000 && std::abs(z) < 20000;
  };
  const auto heading_of = [&](uint32_t entity) {
    const uint32_t at = matrix(entity);
    if (!at) return 0.f;
    const float h = std::atan2(Real(base, at + 0x20), Real(base, at + 0x28));
    return std::isfinite(h) ? h : 0.f;
  };
  const auto vehicle_name = [&](uint32_t data, char (&name)[96]) -> std::string_view {
    uint8_t header[8];
    if ((data & 3) || !readable(data, 0x14) ||
        !CopyTacticalBytes(header, base + data + 0xC, sizeof(header))) return {};
    const uint32_t begin = Word(header, 0), end = Word(header, 4);
    if (end <= begin || end - begin > sizeof(name) || !readable(begin, end - begin) ||
        !CopyTacticalBytes(name, base + begin, end - begin)) return {};
    return {name, end - begin};
  };
  const auto ride_kind = [&](std::string_view name) -> uint8_t {
    const auto id = name.substr(name.find_last_of("/\\") + 1);
    std::string lower(id);
    for (char& c : lower) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    if (lower.find("corsair") != std::string::npos || lower.find("zero") != std::string::npos) return 5;
    if (lower.find("uav") != std::string::npos) return 6;
    constexpr std::pair<std::string_view, uint8_t> kKinds[] = {
        {"willys", 2}, {"kurogane", 2}, {"cobra", 2}, {"stalker", 2}, {"humv", 2}, {"cavj", 2}, {"vodn", 2},
        {"cobr", 2}, {"quad", 2}, {"trck", 2}, {"g69v", 2}, {"m151v", 2}, {"tuktuk", 2},
        {"sherman", 1}, {"chi-ha", 1}, {"m1a2", 1}, {"t90", 1}, {"m3a3", 1}, {"bmd", 1}, {"m48", 1}, {"t54", 1},
        {"pblb", 3}, {"pbr", 3}, {"jets", 3}, {"pwc", 3}, {"mrk", 3}, {"lcvp", 3},
        {"ah60", 4}, {"ah64", 4}, {"mi24", 4}, {"mi28", 4}, {"huey", 4}, {"heli", 4},
        {"hmg", 7}, {"bofors", 7}, {"x312", 7}, {"kord", 7}, {"x307", 7}, {"qlz", 7}, {"zu23", 7}, {"vads", 7},
        {"tow", 7}, {"korn", 7},
    };
    for (const auto& [key, kind] : kKinds) if (lower.find(key) != std::string::npos) return kind;
    return 0;
  };
  tac.team = int(Word(base, own + 0x30));
  const uint32_t own_squad = Word(base, own + 0x34);
  tac.player_kind = 0;
  tac.player_side = 4;
  if (const uint32_t me = call(own, 0x34); me) {
    if (int(call(me + 0x3C, 4)) != tac.team) return clear();
    if (place(me, tac.x, tac.z)) {
      tac.player = true;
      tac.heading = heading_of(me);
    }
  }
  const auto [roster, count] = ActiveRoster(base, players);
  for (uint32_t i = 0; tac.team >= 1 && tac.team <= 4 && i < count; ++i) {
    const uint32_t player = Word(base, roster + i * 4);
    if (!player || player == own) continue;
    const int team = int(Word(base, player + 0x30));
    if (team < 1 || team > 4) continue;
    const uint32_t soldier = call(player, 0x34);
    if (!soldier || int(call(soldier + 0x3C, 4)) != team) continue;
    // TU6 HUD sub_82D92800, 82D92B04: only spotting state 2 admits an
    // opposing infantry marker. Never use the crosshair target exception.
    // Rebuild every snapshot, with no last-known position or enemy bounds.
    const bool friendly = team == tac.team;
    if (!friendly && (!tac.player || base[from.r3.u32 + 144] || Word(base, soldier + 0x44) != 2)) continue;
    ctx.f1.f64 = 0;
    (void)call(soldier + 0x2C, 8);
    if (!(ctx.f1.f64 > 0)) continue;
    auto& n = friendly ? tac.ally_count : tac.spotted_count;
    auto& dot = friendly ? tac.allies[n] : tac.spotted[n];
    if (place(soldier, dot.x, dot.z)) {
      dot.heading = heading_of(soldier);
      dot.kind = 0;
      const uint32_t squad = Word(base, player + 0x34);
      dot.side = !friendly ? 3 : (own_squad < 24 && squad == own_squad ? 1 : 2);
      ++n;
    }
  }
  while (bridge->hud_lock.test_and_set(std::memory_order_acquire)) {}
  tac.rush = bridge->rush.load(std::memory_order_relaxed) || bridge->hud.rush;
  const bool attacking = bridge->hud.attacking;
  bridge->hud_lock.clear(std::memory_order_release);
  if (lists && (bridge->conquest.load(std::memory_order_relaxed) || tac.rush)) {
    const uint32_t type = half_at((tac.rush ? kMarkerClass : kFlagClass) + 0x1C);
    if (type >= half_at(entities + 104) && type <= half_at(entities + 106)) {
      const uint32_t list = lists + 16 * type;
      const bool valid = readable(list, 8);
      const uint32_t begin = valid ? Word(base, list) : 0, end = valid ? Word(base, list + 4) : 0;
      if (end > begin && !((begin | end) & 3) && end - begin <= 4 * 512 && readable(begin, end - begin)) {
        for (uint32_t at = begin; at < end && tac.flags < 16; at += 4) {
          const uint32_t entity = Word(base, at);
          if ((entity & 3) || !readable(entity, 108)) continue;
          // The client flag's weak link (+100, sub_82CF9930) resolves
          // to the visible HUD marker. Use its actual position and label.
          uint32_t marker = entity;
          if (!tac.rush) {
            const auto link = Word(base, entity + 100);
            const auto ref = readable(link, 4) ? Word(base, link) : 0;
            if (ref <= 4) continue;
            marker = ref - 4;
          }
          if (!readable(marker, 185) || (!tac.rush && !byte_at(marker + 184))) continue;
          const auto data = Word(base, marker + 12);
          if (!readable(data, 176)) continue;
          if (tac.rush) {
            const int side = int(Word(base, marker + 176));
            if ((side && side != tac.team) || Word(base, data + 132) != 0 || Real(base, data + 164) > 0) continue;
          }
          auto& flag = tac.flag[tac.flags];
          if (!place(marker, flag.x, flag.z)) continue;
          flag.owner = tac.rush ? (attacking ? -1 : tac.team) : int(Word(base, entity + 104));
          const auto start = Word(base, data + 168);
          const auto letter = byte_at(start);
          if (Word(base, data + 172) == start + 1 && letter >= 'A' && letter <= 'Z')
            flag.letter = char(letter);
          ++tac.flags;
        }
      }
    }
  }
  // Vehicles of the match, empty ones too: the same names the game's files give them.
  // The world lists hold every client entity, not only vehicles. Many of those
  // have no live Data at +12, so the name at Data+0xC must be read only when
  // that memory is mapped. The first HUD marks after spawn walk this list.
  if (lists && entities) {
    const uint32_t type_min = half_at(entities + 104), type_max = half_at(entities + 106);
    if (type_max >= type_min && type_max - type_min < 512) {
      for (uint32_t type = type_min; type <= type_max && tac.ride_count < 64; ++type) {
        const uint32_t list = lists + 16 * type;
        if (!readable(list, 8)) continue;
        const uint32_t begin = Word(base, list), end = Word(base, list + 4);
        if (!begin || end <= begin || ((begin | end) & 3) || end - begin > 4 * 512 || !readable(begin, end - begin)) continue;
        for (uint32_t at = begin; at < end && tac.ride_count < 64; at += 4) {
          const uint32_t entity = Word(base, at);
          if (!entity || (entity & 3) || !readable(entity, 0x98)) continue;
          const uint32_t data = Word(base, entity + 12);
          char name[96];
          const auto path = vehicle_name(data, name);
          if (path.empty()) continue;
          const uint8_t kind = ride_kind(path);
          if (!kind) continue;
          auto& ride = tac.rides[tac.ride_count];
          if (!place(entity, ride.x, ride.z)) continue;
          ride.heading = heading_of(entity);
          ride.kind = kind;
          ride.side = 0;
          const uint32_t seats = Word(base, entity + 0x90), last_seat = Word(base, entity + 0x94);
          if (seats && last_seat > seats && !((seats | last_seat) & 3) && last_seat - seats <= 4 * 8 && readable(seats, last_seat - seats)) {
            for (uint32_t seat = seats; seat < last_seat; seat += 4) {
              const uint32_t slot = Word(base, seat);
              if (!slot || !readable(slot + 0xE8, 4)) continue;
              const uint32_t who = Word(base, slot + 0xE8);
              if (!who || !readable(who + 0x30, 8)) continue;
              const int team = int(Word(base, who + 0x30));
              const uint32_t squad = Word(base, who + 0x34);
              ride.side = team != tac.team ? 3 : (own_squad < 24 && squad == own_squad ? 1 : 2);
              break;
            }
          }
          if (!ride.side) {
            const auto near = [&](float x, float z) { return std::hypot(x - ride.x, z - ride.z) < 4.f; };
            if (tac.player && near(tac.x, tac.z)) ride.side = 2;
            for (int i = 0; !ride.side && i < tac.ally_count; ++i)
              if (near(tac.allies[i].x, tac.allies[i].z)) ride.side = 2;
            for (int i = 0; !ride.side && i < tac.spotted_count; ++i)
              if (near(tac.spotted[i].x, tac.spotted[i].z)) ride.side = 3;
          }
          ++tac.ride_count;
        }
      }
    }
  }
  const auto boarded = [&](float x, float z, uint8_t& kind, uint8_t& side) {
    for (int i = 0; i < tac.ride_count; ++i) {
      const auto& ride = tac.rides[i];
      if (std::hypot(x - ride.x, z - ride.z) >= 4.f) continue;
      kind = ride.kind;
      if (ride.side) side = ride.side;
      return true;
    }
    return false;
  };
  if (tac.player) boarded(tac.x, tac.z, tac.player_kind, tac.player_side);
  const auto hide_riders = [&](bfbc2::UiBridge::Tactical::Dot* dots, int& count) {
    int kept = 0;
    for (int i = 0; i < count; ++i) {
      uint8_t kind = 0, side = dots[i].side;
      if (boarded(dots[i].x, dots[i].z, kind, side)) continue;
      dots[kept++] = dots[i];
    }
    count = kept;
  };
  hide_riders(tac.allies, tac.ally_count);
  hide_riders(tac.spotted, tac.spotted_count);
  // Keep the overview still. Flags and bombs stay put; soldiers walking about
  // must not recenter or rescale the picture.
  bool any = tac.flags > 0;
  if (any) {
    tac.min_x = tac.max_x = tac.flag[0].x;
    tac.min_z = tac.max_z = tac.flag[0].z;
    for (int i = 1; i < tac.flags; ++i) {
      const auto& flag = tac.flag[i];
      tac.min_x = std::min(tac.min_x, flag.x), tac.max_x = std::max(tac.max_x, flag.x);
      tac.min_z = std::min(tac.min_z, flag.z), tac.max_z = std::max(tac.max_z, flag.z);
    }
  } else if (tac.player) {
    tac.min_x = tac.max_x = tac.x, tac.min_z = tac.max_z = tac.z, any = true;
  } else if (tac.ally_count || tac.ride_count) {
    const auto& first = tac.ally_count ? tac.allies[0] : tac.rides[0];
    tac.min_x = tac.max_x = first.x, tac.min_z = tac.max_z = first.z, any = true;
  }
  if (!any) return clear();
  const float span = std::max({tac.max_x - tac.min_x, tac.max_z - tac.min_z});
  const float margin = std::max(span * 0.12f, 70.f);
  tac.min_x -= margin, tac.max_x += margin, tac.min_z -= margin, tac.max_z += margin;
  tac.valid = true;
  report(1 + (tac.player ? 2 : 0) + (tac.flags ? 4 : 0));
  while (bridge->tactical_lock.test_and_set(std::memory_order_acquire)) {}
  bridge->tactical = tac;
  bridge->tactical_lock.clear(std::memory_order_release);
}

static void WatchKills(PPCContext& from, uint8_t* base) {
  using bfbc2::hud::Word;
  auto& watch = bfbc2::hud::g_kills;
  const auto now = std::chrono::steady_clock::now();
  if (now - watch.polled < std::chrono::milliseconds(8)) return;
  watch.polled = now;
  PPCContext ctx = from;
  ctx.r1.u64 = (from.r1.u32 - 512) & ~15u;
  sub_82CED8F0(ctx, base);
  const uint32_t list = ctx.r3.u32 ? Word(base, ctx.r3.u32 + 0x2C) : 0;
  const uint32_t own = list ? Word(base, list + 0xB4) : 0;
  const auto [roster, count] = ActiveRoster(base, list);
  if (!own || !count) {
    watch.players = {};
    std::lock_guard lock(watch.mutex);
    watch.lives = {};
    return;
  }
  const auto call = [&](uint32_t object, uint32_t slot) {
    ctx.r3.u64 = object;
    const uint32_t functions = Word(base, object), function = functions ? Word(base, functions + slot) : 0;
    if (!function) return false;
    ctx.ctr.u64 = function;
    REX_CALL_INDIRECT_FUNC(function);
    return true;
  };
  bfbc2::hud::ScoreLives lives;
  lives.own_team = int(Word(base, own + 0x30));
  // By who he is, not by his place: one who leaves moves all after him, and the AI's leave when they fall.
  const auto before = watch.players;
  for (uint32_t i = 0; i < uint32_t(watch.players.size()); ++i) {
    auto& player = watch.players[i];
    const uint32_t object = i < count ? Word(base, roster + 4 * i) : 0;
    if (object != player.object) {
      const auto was = std::ranges::find(before, object, &bfbc2::hud::KillWatch::Player::object);
      player = object && was != before.end() ? *was : bfbc2::hud::KillWatch::Player{object, 0, false};
    }
    if (!object) continue;
    const uint64_t account = uint64_t(Word(base, object + 24)) << 32 | Word(base, object + 28);
    if (player.account != account) player = {object, 0, false, account};
    auto& row = lives.players[i];
    row.team = int(Word(base, object + 0x30));
    row.local = object == own;
    // TU6 formats scoreboard names from these 16 bytes plus the clan tag.
    std::memcpy(row.name, base + object + 0x20, 16);
    if (!call(object, 0x34)) continue;
    const uint32_t soldier = ctx.r3.u32;
    bool alive = false;
    if (soldier) {
      ctx.f1.f64 = 0;
      if (!call(soldier + 0x2C, 8) || !std::isfinite(ctx.f1.f64)) continue;
      alive = ctx.f1.f64 > 0;
    }
    if (!row.local && player.alive && !alive && row.team != lives.own_team && !watch.Settled(player.soldier, now)) {
      watch.fell = now;
      if (watch.TakeStruck(player.soldier, now) || now - watch.hit < watch.kTogether) watch.Kill(now);
    }
    player.alive = alive;
    // A detached body stays dead until the next live soldier. A player
    // who has never deployed has no body either, but hasn't died.
    if (soldier) player.soldier = soldier;
    row.dead = !alive && player.soldier != 0;
  }
  std::lock_guard lock(watch.mutex);
  watch.lives = lives;
  watch.sampled = now;
}

// The same for soldiers without a player, the AI's in the campaign and in Onslaught: the client's list of its soldiers. sub_82CED8F0's object has the world at +4, that one the
// lists of its entities at +4 -> +0x30A4: begin and end, 16 bytes for each class by its number (+0x1C), as sub_831F1820 and
// sub_831EF250 walk them.
static void WatchSoldiers(PPCContext& from, uint8_t* base) {
  using bfbc2::hud::Word;
  constexpr uint32_t kSoldierClass = 0x83D18780;
  auto& watch = bfbc2::hud::g_kills;
  const auto now = std::chrono::steady_clock::now();
  if (now - watch.looked < std::chrono::milliseconds(8)) return;
  watch.looked = now;
  PPCContext ctx = from;
  ctx.r1.u64 = (from.r1.u32 - 512) & ~15u;
  sub_82CED8F0(ctx, base);
  const uint32_t client = ctx.r3.u32, players = client ? Word(base, client + 0x2C) : 0, own = players ? Word(base, players + 0xB4) : 0;
  const uint32_t world = client ? Word(base, client + 4) : 0, entities = world ? Word(base, world + 4) : 0;
  const uint32_t lists = entities ? Word(base, entities + 0x30A4) : 0;
  if (!own || !lists) return;
  const auto call = [&](uint32_t object, uint32_t slot) -> uint32_t {
    ctx.r3.u64 = object;
    const uint32_t functions = Word(base, object), function = functions ? Word(base, functions + slot) : 0;
    if (!function) return 0;
    ctx.ctr.u64 = function;
    REX_CALL_INDIRECT_FUNC(function);
    return ctx.r3.u32;
  };
  const uint32_t me = call(own, 0x34);
  if (!me) return;
  const uint32_t side = call(me + 0x3C, 4);
  const uint32_t list = lists + 16 * (Word(base, kSoldierClass + 0x1C) >> 16);
  const uint32_t begin = Word(base, list), end = Word(base, list + 4);
  if (!begin || end < begin || end - begin > 4 * 512) return;
  ++watch.look;
  for (uint32_t at = begin; at < end; at += 4) {
    const uint32_t soldier = Word(base, at);
    if (!soldier || soldier == me) continue;
    ctx.f1.f64 = 0;
    (void)call(soldier + 0x2C, 8);
    const bool alive = ctx.f1.f64 > 0, enemy = alive && call(soldier + 0x3C, 4) != side;
    bool fell = false;
    {
      std::lock_guard lock(watch.mutex);
      auto& known = watch.soldiers[soldier];
      fell = known.alive && known.enemy && !alive;
      known = {alive, enemy, watch.look};
    }
    if (!fell || watch.Settled(soldier, now)) continue;
    watch.fell = now;
    if (watch.TakeStruck(soldier, now) || now - watch.hit < watch.kTogether) watch.Kill(now);
  }
  std::lock_guard lock(watch.mutex);
  std::erase_if(watch.soldiers, [&](const auto& entry) { return entry.second.look != watch.look; });
}

// These calls are only for predicting hit markers. A contact can outlive
// its target. Never treat a recycled object's contents as a virtual table.
static uint32_t MarkerMethod(uint32_t object, uint32_t slot) {
  auto* mem = REX_GUEST_MEMORY();
  if (!mem || object < 0x10000 || object > 0xfffffffc || (object & 3)) return 0;
  const auto table = mem->Load<rex::be_u32>(object);
  if (!table) return 0;
  const uint32_t p = *table;
  if (p < REX_IMAGE_BASE || p > REX_IMAGE_BASE + REX_IMAGE_SIZE - slot - 4 || (p & 3)) return 0;
  const auto target = mem->Load<rex::be_u32>(p + slot);
  const uint32_t fn = target ? uint32_t(*target) : 0;
  return fn >= REX_CODE_BASE && fn < REX_CODE_BASE + REX_CODE_SIZE && !(fn & 3) ? fn : 0;
}

// What a bullet of this side runs into: r3 the bullet (ClientBulletEntity), r4 the contact, with the body at +0x20 and the
// body's owner at +0x0C. An entity gives its class by the function at 8; the soldier's is 83D18780. The bullet's player as
// sub_82CEBAD8 finds him: a link at +0x12C to who fired (4 bytes on), function 0 of that, function 4 of what it gives. A
// player's soldier: function 0x34. A soldier's side: function 4 of what is at +0x3C; his health: function 8 of +0x2C.
static uint32_t StruckEnemy(PPCContext& from, uint8_t* base) {
  using bfbc2::hud::Word;
  constexpr uint32_t kSoldierClass = 0x83D18780;
  const uint32_t bullet = from.r3.u32, body = from.r4.u32 ? Word(base, from.r4.u32 + 0x20) : 0;
  const uint32_t entity = body ? Word(base, body + 0x0C) : 0, link = bullet ? Word(base, bullet + 0x12C) : 0;
  const uint32_t shooter = link ? Word(base, link) : 0;
  if (!entity || shooter < 0x10000) return 0;
  PPCContext ctx = from;
  ctx.r1.u64 = (from.r1.u32 - 512) & ~15u;
  const auto call = [&](uint32_t object, uint32_t slot) -> uint32_t {
    ctx.r3.u64 = object;
    const auto function = MarkerMethod(object, slot);
    if (!function) return 0;
    ctx.ctr.u64 = function;
    REX_CALL_INDIRECT_FUNC(function);
    return ctx.r3.u32;
  };
  if (call(entity, 8) != kSoldierClass) return 0;
  ctx.r3.u64 = 0;
  sub_82CED8F0(ctx, base);
  const uint32_t list = ctx.r3.u32 ? Word(base, ctx.r3.u32 + 0x2C) : 0, own = list ? Word(base, list + 0xB4) : 0;
  const uint32_t owner = call(shooter - 4, 0);
  if (!own || !owner || call(owner, 4) != own) return 0;
  const uint32_t me = call(own, 0x34);
  if (!me || me == entity || call(me + 0x3C, 4) == call(entity + 0x3C, 4)) return 0;
  // The campaign's server is this program and moves first: the soldier can have fallen in this very step.
  if (bfbc2::hud::g_bridge && bfbc2::hud::g_bridge->campaign.load(std::memory_order_relaxed)) return bfbc2::hud::g_kills.WasAlive(entity) ? entity : 0;
  ctx.f1.f64 = 0;
  (void)call(entity + 0x2C, 8);
  return ctx.f1.f64 > 0 ? entity : 0;
}

REX_EXTERN(__imp__sub_82CF1388);
REX_HOOK_RAW(sub_82CF1388) {
  if (bfbc2::hud::g_bridge) {
    if (const uint32_t soldier = StruckEnemy(ctx, base)) bfbc2::hud::g_kills.Strike(soldier, bfbc2::hud::g_bridge->campaign.load(std::memory_order_relaxed));
  }
  __imp__sub_82CF1388(ctx, base);
}

// A soldier's update from the server goes into his buffer: r3 that one, the soldier's at +0x1C8; r5 the update. Its
// health is at +0x20 as it is, the number of who hurt him last at +0x28 (-1: nobody), both there when +0x164 has the bit.
// The number is the place in the list of the players (sub_82CE6A80).
REX_EXTERN(__imp__sub_82E8C458);
REX_HOOK_RAW(sub_82E8C458) {
  using bfbc2::hud::Word;
  if (bfbc2::hud::g_bridge && !bfbc2::hud::g_bridge->campaign.load(std::memory_order_relaxed) && ctx.r5.u32 &&
      (Word(base, ctx.r5.u32 + 0x164) & 0x02000000)) {
    const uint32_t soldier = ctx.r3.u32 - 0x1C8, from = Word(base, ctx.r5.u32 + 0x28);
    const float health = std::bit_cast<float>(Word(base, ctx.r5.u32 + 0x20));
    PPCContext call = ctx;
    call.r1.u64 = (ctx.r1.u32 - 512) & ~15u;
    sub_82CED8F0(call, base);
    const uint32_t list = call.r3.u32 ? Word(base, call.r3.u32 + 0x2C) : 0;
    const uint32_t own = list ? Word(base, list + 0xB4) : 0, all = list ? Word(base, list + 0xB8) : 0;
    if (own && all && health == health) {
      bool mine = from < Word(base, list + 4) && Word(base, all + 4 * from) == own;
      if (mine) {
        // Not oneself, and nobody of the own side.
        const auto ask = [&](uint32_t object, uint32_t slot) -> uint32_t {
          const auto function = MarkerMethod(object, slot);
          if (!function) return 0;
          call.r3.u64 = object;
          call.ctr.u64 = function;
          PPCContext& ctx = call;
          REX_CALL_INDIRECT_FUNC(function);
          return ctx.r3.u32;
        };
        const auto side = ask(soldier + 0x3C, 4);
        mine = side && side != Word(base, own + 0x30) && ask(own, 0x34) != soldier;
      }
      bfbc2::hud::g_kills.Arrive(soldier, health, mine);
    }
  }
  __imp__sub_82E8C458(ctx, base);
}

REX_EXTERN(__imp__sub_82EA5290);
REX_HOOK_RAW(sub_82EA5290) {
  constexpr uint32_t kHitEvent = 0x82A1542C;  // the name itself, which only that caller has
  if (ctx.r4.u32 == kHitEvent && bfbc2::hud::g_bridge) {
    if (!bfbc2::hud::g_kills.Known()) bfbc2::hud::g_bridge->sight_hits.fetch_add(1);
    bfbc2::hud::g_kills.Hit();
  }
  __imp__sub_82EA5290(ctx, base);
}

// sub_82EA6C40 sends who killed whom: r5 to the player's own rows, r10 whose side the dead one was on (3 the enemy's).
REX_EXTERN(__imp__sub_82EA6C40);
REX_HOOK_RAW(sub_82EA6C40) {
  if ((ctx.r5.u32 & 0xFF) && ctx.r10.u32 == 3) {
    bfbc2::hud::g_kills.Message();
    // The event packs r6 (killer), r8 (weapon before '#') and r7 (victim)
    // into indices 0, 1 and 2. Copy the strings while the event owns them.
    auto* bridge = bfbc2::hud::g_bridge;
    if (bridge && bridge->hud_on.load() && !bridge->campaign.load()) {
      const auto read = [](uint32_t at) -> std::string {
        auto* mem = REX_GUEST_MEMORY();
        if (!mem || at < 0x10000 || at > 0xfffffff8) return {};
        const auto begin = mem->Load<rex::be_u32>(at), end = mem->Load<rex::be_u32>(at + 4);
        if (!begin || !end) return {};
        const uint32_t p = *begin, n = uint32_t(*end) - p;
        if (p < 0x10000 || !n || n > 192 || p + n < p) return {};
        const auto bytes = mem->GetReadOnlySpan(p, n);
        return bytes ? std::string(reinterpret_cast<const char*>(bytes->data()), n) : std::string{};
      };
      auto id = bfbc2::pack_weapons::Lower(read(ctx.r8.u32));
      id = id.substr(0, id.find('#'));
      if (id == "knv-1" || id == "knv" || id == "kni" || id.find("knife") != id.npos ||
          bfbc2::pack_weapons::Lower(bfbc2::pack_weapons::Listed(id)) == "knv-1")
        bridge->rewards.Push(bfbc2::UiBridge::Reward::Dogtags, read(ctx.r7.u32).c_str());
    }
  }
  __imp__sub_82EA6C40(ctx, base);
}

// Draws the marks of a match, once a frame. Its object's first word is the game's HUD, which holds the icon list
// (menu/minimap/icons_data, loaded by sub_82D878C0) at +0x275A4, the list itself 4 bytes on.
REX_EXTERN(__imp__sub_82D98BA0);
REX_HOOK_RAW(sub_82D98BA0) {
  if (bfbc2::hud::g_bridge) {
    // Whichever sees an enemy fall first takes the hit with it, so a kill is marked once.
    WatchSoldiers(ctx, base);
    // The full entity survey is only consumed by the two overview screens.
    auto& ui = *bfbc2::hud::g_bridge;
    if (ui.big_map.load(std::memory_order_relaxed) || ui.pause.load(std::memory_order_relaxed))
      WatchTactical(ctx, base);
    if (!bfbc2::hud::g_bridge->campaign.load()) WatchKills(ctx, base);
  }
  if (const uint32_t hud = bfbc2::hud::Word(base, ctx.r3.u32)) bfbc2::hud::SizeIcons(base, bfbc2::hud::Word(base, hud + 0x275A4 + 4));
  __imp__sub_82D98BA0(ctx, base);
}

// The writer of words, once for texts and once for the names of texts.
REX_EXTERN(__imp__sub_82D7D420);
REX_HOOK_RAW(sub_82D7D420) {
  const auto scaled = bfbc2::hud::ScaleWords(base, ctx);
  __imp__sub_82D7D420(ctx, base);
}
REX_EXTERN(__imp__sub_82D7D510);
REX_HOOK_RAW(sub_82D7D510) {
  const auto scaled = bfbc2::hud::ScaleWords(base, ctx);
  __imp__sub_82D7D510(ctx, base);
}

// How far an icon of a mark, its words and its bar are from the mark's place (UIHudConfig). r5: the icon's. sub_82D98BA0
// asks at 82D98F20 for each icon of the mark r24.
REX_EXTERN(__imp__sub_82D63DC8);
REX_HOOK_RAW(sub_82D63DC8) {
  const uint32_t from = uint32_t(ctx.lr), mark = ctx.r24.u32, apart = ctx.r5.u32;
  __imp__sub_82D63DC8(ctx, base);
  if (from != 0x82D98F24) return;
  const float size = bfbc2::hud::g_row_apart = bfbc2::hud::SizeOf(base, mark).apart;
  for (const uint32_t at : {apart, apart + 4}) bfbc2::hud::SetReal(base, at, bfbc2::hud::Real(base, at) * size);
}
// The icons of a mark stand 20 pixels apart. f7: the icon's number in the row, just before it is drawn.
void Bfbc2MarkIconRow(PPCRegister& f7) { f7.f64 = double(float(f7.f64 * bfbc2::hud::g_row_apart)); }

// A place in the world on the screen (r7). The one for a mark's bar (r30) is kept for the bar.
REX_EXTERN(__imp__sub_82D5CE40);
REX_HOOK_RAW(sub_82D5CE40) {
  const uint32_t from = uint32_t(ctx.lr), place = ctx.r7.u32, mark = ctx.r30.u32;
  __imp__sub_82D5CE40(ctx, base);
  if (from != 0x82D9A4B0 && from != 0x82D9A64C) return;
  const uint32_t at = base[mark + 220] ? mark + 212 : place;
  bfbc2::hud::g_bar_place = {bfbc2::hud::Real(base, at), bfbc2::hud::Real(base, at + 4)};
}

// Draws a picture; r6: its middle, width and height. At 82D9A5EC the back of the bar of the mark r30, at 82D9A7E0 its
// filled part.
REX_EXTERN(__imp__sub_82D5DA50);
REX_HOOK_RAW(sub_82D5DA50) {
  const uint32_t from = uint32_t(ctx.lr);
  if (from == 0x82D9A5F0 || from == 0x82D9A7E4) {
    using namespace bfbc2::hud;
    const uint32_t at = ctx.r6.u32;
    const TagSize size = SizeOf(base, ctx.r30.u32);
    const auto [px, py] = g_bar_place;
    const float x = Real(base, at), y = Real(base, at + 4), w = Real(base, at + 8), h = Real(base, at + 12);
    // By its left end, so that both parts begin together.
    const float left = px + (x - w * 0.5f - px) * size.apart;
    SetReal(base, at, left + w * size.words * 0.5f);
    SetReal(base, at + 4, py + (y - py) * size.words);
    SetReal(base, at + 8, w * size.words);
    SetReal(base, at + 12, h * size.words);
  }
  __imp__sub_82D5DA50(ctx, base);
}
