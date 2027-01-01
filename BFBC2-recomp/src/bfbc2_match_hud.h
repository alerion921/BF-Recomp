#pragma once

#include <array>
#include <chrono>
#include <string_view>

namespace bfbc2::hud {

// A hint can arrive as an ID, an @-prefixed field with arguments, or its displayed words.
inline std::string_view HintSubject(std::string_view field) {
  field = field.substr(0, field.find('\x1f'));
  while (!field.empty() && field.front() == ' ') field.remove_prefix(1);
  while (!field.empty() && field.back() == ' ') field.remove_suffix(1);
  if (field.starts_with('@')) field.remove_prefix(1);
  return field;
}

// Match the action before falling back to the pad input. The same stick picture
// can mean looking around or clicking to crouch.
template<class Lookup>
const char* CampaignHint(std::string_view field, bool drives, bool gunner, Lookup lookup) {
  struct Action {
    std::string_view name;
    const char* foot;
    const char* driver = nullptr;
    const char* gun = nullptr;
  };
  static constexpr Action actions[] = {
      {"TOOLTIP_SP_01_CROUCH", "keybind_rstick_press"},
      {"TOOLTIP_SP_01_LOOK", "@PC_MOUSE"},
      {"TOOLTIP_SP_01_SPRINT", "keybind_lstick_press"},
      {"TOOLTIP_SP_01_JUMP", "keybind_a"},
      {"TOOLTIP_SP_01_RELOAD", "keybind_x", "bfbc2_vkey_reload", "bfbc2_vkey_reload"},
      {"TOOLTIP_SP_01_FIREWEAPON", "keybind_right_trigger", "bfbc2_vkey_fire", "bfbc2_vkey_fire"},
      {"TOOLTIP_SP_01_ZOOMWEAPON", "keybind_left_trigger", "bfbc2_vkey_zoom", "bfbc2_vkey_secondary"},
      {"TOOLTIP_SP_01_THROWGRENADE", "keybind_left_shoulder"},
      {"TOOLTIP_SP_01_PLACETNT", "keybind_right_trigger"},
      {"TOOLTIP_SP_01_DETONATETNT", "keybind_left_trigger"},
      {"TOOLTIP_SP_01_USEKNIFE", "keybind_right_shoulder"},
      {"TOOLTIP_SP003B_KNIFE", "keybind_right_shoulder"},
      {"TOOLTIP_SP_01_EXITVEHICLE", "bfbc2_vkey_exit"},
      {"TOOLTIP_SP_02_TANK_BINOCS", "bfbc2_fkey_special", "bfbc2_vkey_scoreboard"},
      {"TOOLTIP_SP_02_SWITCH_PRIMARY", "bfbc2_fkey_primary"},
  };
  const auto subject = HintSubject(field);
  if (subject.empty()) return nullptr;
  const bool literal = subject.find('_') == subject.npos;
  for (const auto& action : actions) {
    if (subject != action.name && !(literal && subject == lookup(action.name))) continue;
    if (drives && action.driver) return action.driver;
    if (gunner && action.gun) return action.gun;
    return action.foot;
  }
  return nullptr;
}

// The movie can restart adhint on subsequent spawns. Only follow its first
// forward playback during the opening of the first playable life.
struct RoleIntro {
  using Clock = std::chrono::steady_clock;
  static constexpr int kEnd = 224;
  Clock::time_point until{};
  int last = 0;

  void Interrupt() {
    if (until != Clock::time_point{}) last = kEnd;
  }

  bool Show(Clock::time_point now, bool rush, int frame) {
    if (until == Clock::time_point{}) until = now + std::chrono::seconds(8);
    if (now >= until || last == kEnd) return false;
    if (!rush || frame <= 1 || frame >= kEnd || frame < last) {
      if (last) Interrupt();
      return false;
    }
    last = frame;
    return true;
  }
};

inline std::string_view ScorePlayerName(std::string_view name) {
  while (name.starts_with(' ')) name.remove_prefix(1);
  if (name.starts_with('[')) {
    const auto tag = name.find(']');
    if (tag != name.npos) name.remove_prefix(tag + 1);
    while (name.starts_with(' ')) name.remove_prefix(1);
  }
  while (name.ends_with(' ')) name.remove_suffix(1);
  return name;
}

struct ScoreLives {
  struct Player {
    char name[17]{};
    int team = 0;
    bool local = false, dead = false;
  };
  std::array<Player, 64> players{};
  int own_team = 0;

  // Team scores identify the local row explicitly; squad deathmatch
  // only supplies a name and the team encoded in the squad number.
  const Player* Find(std::string_view name, int team, bool local = false) const {
    if (!own_team || team < 1 || team > 4) return nullptr;
    name = ScorePlayerName(name);
    const Player* match = nullptr;
    for (const auto& p : players) {
      if (p.team != team) continue;
      if (local) {
        if (p.local) return &p;
        continue;
      }
      if (name.empty() || name != p.name) continue;
      if (match) return nullptr;
      match = &p;
    }
    return match;
  }

  bool Dead(std::string_view name, int team, bool local = false) const {
    const auto* match = Find(name, team, local);
    return match && match->dead;
  }
};

}  // namespace bfbc2::hud
