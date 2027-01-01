#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <optional>
#include <vector>

#include "bfbc2_bot_ladders.h"

namespace bfbc2::bot_navigation {

struct CaptureGroup {
  int team = 0;
  bool contested = false;
  std::array<uint32_t, 3> players{};

  bool Contains(uint32_t player) const {
    return player && std::ranges::find(players, player) != players.end();
  }

  void Arrive(uint32_t player, int side, bool staying = true) {
    if (!team) team = side;
    if (side != team) {
      contested = true;
      return;
    }
    if (!staying) return;
    for (auto& slot : players) {
      if (slot == player) return;
      if (!slot) {
        slot = player;
        return;
      }
    }
  }
};

struct Goal {
  enum Kind { kFlag, kArm, kDisarm } kind = kFlag;
  uint32_t entity = 0;
  Vec at;
  int owner = 0;
  int interaction_team = 0;
  float hold = 0;
  CaptureGroup group{};
  int lost_by = 0;

  static Goal Flag(uint32_t entity, Vec at, int raising, bool captured, const Goal* previous = nullptr) {
    Goal flag{kFlag, entity, at, captured ? raising : 0};
    if (previous) {
      flag.lost_by = previous->owner && previous->owner != flag.owner ? previous->owner : previous->lost_by;
      if (flag.lost_by == flag.owner) flag.lost_by = 0;
    }
    return flag;
  }

  bool CaptureFor(int team) const { return kind == kFlag && owner != team; }
  bool NearFlag(Vec p) const {
    return kind == kFlag && std::hypot(at.x - p.x, at.z - p.z) < 9 && std::abs(at.y - p.y) < 6;
  }
  bool Covered(int team) const {
    return CaptureFor(team) && group.team == team && !group.contested && group.players[owner ? 2 : 1];
  }
  bool Capturing(int team, uint32_t player) const {
    return CaptureFor(team) && group.team == team && group.Contains(player) &&
           (owner || group.players[2] != player);
  }
};

inline bool CaptureAvailable(const std::vector<Goal>& goals, int team) {
  return std::ranges::any_of(goals, [team](const Goal& goal) { return goal.CaptureFor(team); });
}

// Keep the first arrivals on the point. If every remaining flag has a
// capture group, keep supporting the fight rather than dropping all goals.
inline bool MoveOn(const std::vector<Goal>& goals, const Goal& goal, int team, uint32_t player) {
  return goal.Covered(team) && !goal.Capturing(team, player) &&
         std::ranges::any_of(goals, [team](const Goal& g) { return g.CaptureFor(team) && !g.Covered(team); });
}

enum class Duty { kObjective, kHunt, kPatrol, kAmbush };

// Re-evaluate the job when a capture slot opens or a new defuser is selected,
// but keep the same support role until the current patrol finishes.
inline bool NeedsWorker(const Goal& goal, int team, uint32_t player, bool flagOrder, uint32_t defuser, int ahead) {
  if (goal.kind == Goal::kFlag)
    return flagOrder || goal.Capturing(team, player) || (goal.CaptureFor(team) && !goal.Covered(team) && ahead < 3);
  if (goal.interaction_team != team) return false;
  return goal.kind == Goal::kArm ? ahead < 2 : !defuser || defuser == player;
}

inline Duty SupportDuty(float roll, bool urgent, bool vehicle) {
  if (!urgent && roll < .45f) return Duty::kHunt;
  if (vehicle || roll < (urgent ? .65f : .8f)) return Duty::kPatrol;
  return Duty::kAmbush;
}

template <class Assigned>
const Goal* CaptureTarget(const std::vector<Goal>& goals, int team, Vec from, Assigned assigned) {
  const Goal* best = nullptr;
  float least = 0;
  for (const Goal& goal : goals) {
    if (!goal.CaptureFor(team)) continue;
    const float distance = std::hypot(from.x - goal.at.x, from.z - goal.at.z);
    const auto committed = assigned(goal);
    const float priority = goal.lost_by == team && committed < 3 ? -90.f : goal.owner ? 25.f : 0.f;
    const float cost = distance + priority + 25.f * float(committed);
    if (best && goal.Covered(team) && !best->Covered(team)) continue;
    if (!best || cost < least || (best->Covered(team) && !goal.Covered(team))) best = &goal, least = cost;
  }
  return best;
}

inline float FlagSpawnCost(float distance, float enemy_distance) {
  return distance + 4.f * std::max(0.f, 25.f - enemy_distance);
}

// Count seats already reserved as well as occupied. Leave room for infantry
// and for another driver instead of filling the first transport at spawn.
struct GroundCrew {
  int alive = 0, mounted = 0, drivers = 0;

  bool CanDrive() const { return mounted < (alive + 1) / 2 && drivers < (alive + 2) / 3; }
  bool CanRide() const { return mounted < alive / 2 && mounted - drivers < alive / 4; }
};

// Take a checked stretch of open ground without waiting for a whole-map
// search. A blocked or disconnected start still needs the normal planner.
inline std::optional<Vec> WalkStride(const NavGrid* grid, NavRayFn ray, Vec from, Vec target) {
  const float dx = target.x - from.x, dz = target.z - from.z;
  const float left = std::hypot(dx, dz);
  const float start[] = {from.x, from.y, from.z};
  for (float reach : {24.f, 12.f, 6.f, 3.f}) {
    if (left < reach + 4) continue;
    float next[3];
    if (!nav_snap(grid, from.x + dx * reach / left, from.y, from.z + dz * reach / left, next)) continue;
    if (std::hypot(next[0] - target.x, next[2] - target.z) > left - reach * .75f ||
        std::hypot(next[0] - from.x, next[2] - from.z) > reach + 2.f) continue;
    if (nav_direct_route(grid, ray, start, next)) return Vec{next[0], next[1], next[2]};
  }
  return std::nullopt;
}

// A spawn doorway can be narrower than a grid cell. Prefer forward
// progress, then edge along a wall if the shoulders cannot clear it.
template<class Clear>
std::optional<Vec> WalkOut(Vec from, Vec target, float side, Clear clear) {
  const float dx = target.x - from.x, dz = target.z - from.z;
  const float left = std::hypot(dx, dz);
  if (left <= 4) return std::nullopt;
  const float toward = std::atan2(dx, dz);
  for (float offset : {0.f, .8f, -.8f, 1.35f, -1.35f, 1.65f, -1.65f}) {
    if (offset && !side) break;
    const float angle = toward + side * offset;
    Vec next{from.x + std::sin(angle), from.y, from.z + std::cos(angle)};
    if (clear(from, next)) return next;
  }
  return std::nullopt;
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
