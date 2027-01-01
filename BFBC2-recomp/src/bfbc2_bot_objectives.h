#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

#include "bfbc2_bot_ladders.h"

namespace bfbc2::bot_navigation {

struct Goal {
  enum Kind { kFlag, kArm, kDisarm } kind = kFlag;
  uint32_t entity = 0;
  Vec at;
  int owner = 0;
  int interaction_team = 0;
  float hold = 0;

  static Goal Flag(uint32_t entity, Vec at, int raising, bool captured) {
    return {kFlag, entity, at, captured ? raising : 0};
  }

  bool CaptureFor(int team) const { return kind == kFlag && owner != team; }
};

inline bool CaptureAvailable(const std::vector<Goal>& goals, int team) {
  return std::ranges::any_of(goals, [team](const Goal& goal) { return goal.CaptureFor(team); });
}

// Keep the first human even if TU6 reorders the roster or promotes a new arrival.
// An existing human leader breaks a tie when we first see a populated squad.
struct SquadGroup {
  struct Member {
    uint32_t player;
    int team;
    bool person, leads, locked;
    double joined;
  };
  int team = 0, count = 0;
  uint32_t first = 0, human = 0, leader = 0;
  double oldest = 0;
  bool locked = false, continuing = false;

  void Add(Member m, const SquadGroup& previous, double now) {
    if (!count) first = m.player, team = m.team;
    ++count;
    if (m.team != team) team = -1;
    if (m.leads) leader = m.player, locked = m.locked;
    continuing |= m.joined < now;
    if (!m.person) return;
    const bool incumbent = m.joined < now && m.player == previous.human;
    if (!human || m.joined < oldest || (m.joined == oldest && (incumbent || (m.leads && human != previous.human)))) {
      human = m.player;
      oldest = m.joined;
    }
  }

  bool Elect(const SquadGroup& previous) {
    if (team <= 0) return false;
    const auto preferred = human ? human : leader ? leader : first;
    const bool handoff = continuing && previous.team == team && previous.leader != leader;
    if (preferred == leader && (!handoff || previous.locked == locked)) return false;
    if (handoff) locked = previous.locked;
    leader = preferred;
    return true;
  }
};

struct SquadOrder {
  enum Kind { kFollow, kCapture, kDefend, kStation } kind = kFollow;
  uint32_t issuer = 0, goal = 0;
  int team = 0;
  double until = 0;

  bool FlagPing() const { return kind == kCapture || kind == kDefend; }

  bool Active(const std::vector<Goal>& goals, double now) const {
    if (!goal || (kind != kCapture && now >= until)) return false;
    const auto it = std::ranges::find(goals, goal, &Goal::entity);
    if (it == goals.end()) return false;
    if (kind == kCapture) return it->CaptureFor(team);
    if (kind == kDefend) return it->kind == Goal::kFlag;
    if (kind == kStation) return it->kind != Goal::kFlag;
    return it->kind != Goal::kFlag || it->owner != team || !CaptureAvailable(goals, team);
  }
};

inline const Goal* PingTarget(const std::vector<Goal>& goals, Vec at, float yaw, float pitch, bool leader) {
  if (!leader) return nullptr;
  const Goal* target = nullptr;
  float best = .095f;
  for (const auto& goal : goals) {
    const float dx = goal.at.x - at.x, dz = goal.at.z - at.z;
    const float far = std::max(std::hypot(dx, dz), 1.f);
    const float horizontal = std::remainder(std::atan2(dx, dz) + yaw, 2 * std::numbers::pi_v<float>);
    const float height = goal.at.y - at.y;
    // A nearby flag can be marked at its base or at the icon above it.
    const float aim = goal.kind == Goal::kFlag
        ? std::clamp(pitch, std::atan2(height - 1.6f, far), std::atan2(height + 2.f, far))
        : std::atan2(height, far);
    const float error = std::hypot(horizontal, pitch - aim);
    if (error < best) best = error, target = &goal;
  }
  return target;
}

}  // namespace bfbc2::bot_navigation
