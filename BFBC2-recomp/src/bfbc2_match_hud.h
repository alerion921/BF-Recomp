#pragma once

#include <array>
#include <chrono>
#include <string_view>

namespace bfbc2::hud {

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
  bool Dead(std::string_view name, int team, bool local = false) const {
    if (!own_team || team < 1 || team > 4) return false;
    if (name.starts_with('[')) {
      const auto tag = name.find(']');
      if (tag != name.npos) name.remove_prefix(tag + 1);
    }
    while (name.starts_with(' ')) name.remove_prefix(1);
    const Player* match = nullptr;
    for (const auto& p : players) {
      if (p.team != team) continue;
      if (local) {
        if (p.local) return p.dead;
        continue;
      }
      if (name.empty() || name != p.name) continue;
      if (match) return false;
      match = &p;
    }
    return match && match->dead;
  }
};

}  // namespace bfbc2::hud
