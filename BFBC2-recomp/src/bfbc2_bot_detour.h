#pragma once

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <queue>
#include <utility>
#include <vector>

#include "bfbc2_bot_ladders.h"

namespace bfbc2::bot_navigation {

// Phoenix stores two different things in fences: even bits mark a fence
// crossing, odd bits a walkable doorway offset from the cell centre.
inline bool MarkedFence(const NavGrid& grid, int from, int to) {
  const int count = grid.w * grid.h * NAV_LAYERS;
  if (from < 0 || to < 0 || from >= count || to >= count || !grid.fences) return false;
  const int a = from / NAV_LAYERS, b = to / NAV_LAYERS;
  const int dx = b % grid.w - a % grid.w, dz = b / grid.w - a / grid.w;
  if (std::abs(dx) + std::abs(dz) != 1) return false;
  const int d = dx > 0 ? 0 : dz > 0 ? 2 : dx < 0 ? 4 : 6;
  const int back = (d + 4) % 8;
  return (grid.fences[from] & (1 << d)) && (grid.fences[to] & (1 << back)) &&
         !(grid.edges[from] & (1 << d)) && !(grid.edges[to] & (1 << back)) &&
         nav_drive_step(&grid, from, d) == to && nav_drive_step(&grid, to, back) == from;
}

enum class FenceAction { kAvoid, kMelee, kFire };

inline FenceAction FenceResponse(bool destruction, bool marked, bool stalled, bool thinPanel, bool passesBullets) {
  if (!destruction || !thinPanel || (!marked && !stalled)) return FenceAction::kAvoid;
  return marked && passesBullets ? FenceAction::kFire : FenceAction::kMelee;
}

inline bool AtStep(Vec at, Vec step) {
  return std::hypot(at.x - step.x, at.z - step.z) < .23f && std::abs(at.y - step.y) < .65f;
}

// A tick can carry a soldier past a small waypoint. Accept only the
// outgoing corridor, not a nearby point on the other side of a wall.
template<class Clear>
bool OnNextLeg(Vec at, Vec step, Vec next, Clear clear) {
  const float dx = next.x - step.x, dz = next.z - step.z, length2 = dx * dx + dz * dz;
  const float x = at.x - step.x, z = at.z - step.z, along = x * dx + z * dz;
  if (along <= 0 || (along > length2 && !AtStep(at, next)) || x * x + z * z > 1.f) return false;
  const float side = x * dz - z * dx;
  return side * side < .22f * .22f * length2 &&
         std::abs(at.y - (step.y + (next.y - step.y) * std::min(1.f, along / length2))) < .35f &&
         clear(step, at) && clear(at, next);
}

inline bool NearLeg(Vec p, Vec from, Vec to, float radius) {
  const float dx = to.x - from.x, dz = to.z - from.z, length2 = dx * dx + dz * dz;
  const float x = p.x - from.x, z = p.z - from.z;
  const float t = length2 > 0 ? std::clamp((x * dx + z * dz) / length2, 0.f, 1.f) : 0.f;
  const float sx = x - dx * t, sz = z - dz * t;
  return std::abs(p.y - (from.y + t * (to.y - from.y))) <= 1.2f && sx * sx + sz * sz < radius * radius;
}

// Unlike a waypoint timer, this survives replanning and local detours.
// Two excursions and returns distinguish pacing from a single U-turn.
struct FootTrail {
  std::vector<Vec> points;
  size_t first = 0;
  double moved = 0, until = 0;

  bool Record(Vec at, double now) {
    if (now < until) return false;
    if (until || now - moved > 6) *this = {};
    if (!points.empty()) {
      const Vec prev = points.back();
      const float distance = std::hypot(prev.x - at.x, prev.z - at.z);
      if (distance > 3 || std::abs(prev.y - at.y) > 1) points.clear();
      else if (distance < .45f) return false;
    }
    moved = now;
    if (points.size() == 48) points.erase(points.begin());
    points.push_back(at);
    bool away = false;
    int returns = 0;
    for (size_t i = points.size(); i-- > 0;) {
      const Vec p = points[i];
      if (std::abs(p.y - at.y) > 1.2f) break;
      const float d = std::hypot(p.x - at.x, p.z - at.z);
      if (d >= 1.15f) away = true;
      if (!away || d > .6f) continue;
      away = false;
      if (++returns == 2) {
        first = i;
        until = now + 12;
        return true;
      }
    }
    return false;
  }

  // Check the whole leg, not just its endpoint: a long shortcut can
  // cross the doorway even when its destination is well outside.
  bool Crosses(Vec from, Vec to, float radius = 1.25f) const {
    if (!until) return false;
    for (size_t i = first; i < points.size(); ++i)
      if (NearLeg(points[i], from, to, radius)) return true;
    return false;
  }

  bool Reenters(Vec from, Vec to) const {
    return !Crosses(from, from) && Crosses(from, to);
  }

  // Try retracing the way in, without replaying the laps. Detour::Advance
  // still checks each step and the connection at the far end.
  std::vector<Vec> WayOut() const {
    std::vector<Vec> path;
    if (!until) return path;
    for (size_t i = first + 1; i-- > 0;) {
      path.push_back(points[i]);
      if (!Crosses(points[i], points[i], 3.f)) return path;
    }
    return {};
  }
};

// Don't teach a turn just because somebody crossed a grid boundary. Wait
// for another sample beyond it, and reject immediate reversals.
inline bool PassedThrough(Vec before, Vec at, Vec after) {
  const float dx = at.x - before.x, dz = at.z - before.z;
  return std::hypot(after.x - before.x, after.z - before.z) > std::hypot(dx, dz) + .3f &&
         dx * (after.x - at.x) + dz * (after.z - at.z) >= 0;
}

inline int RouteScore(int prior, int amount) {
  if (amount == 1) return prior >= 3 ? prior : prior + 1;
  if (amount > 0) return std::min(8, std::max(0, prior) + amount);
  return std::max(-8, prior + amount);
}

struct ApproachNode {
  Vec at;
  int x = 0, z = 0, next = -1;
  float cost = 0;
  bool jump = false;
  int climb = -1;
};

// Keep the destination through a turn. Picking the nearest sample each tick
// can switch between opposite sides of the same doorway.
template<class Clear>
int FollowApproach(const std::vector<ApproachNode>& nodes, int current, Vec at, Clear clear) {
  const auto& node = nodes[size_t(current)];
  if (node.next < 0 || node.climb >= 0) return current;
  if (!AtStep(at, node.at))
    return !node.jump && OnNextLeg(at, node.at, nodes[size_t(node.next)].at, clear) ? node.next : current;
  if (node.jump) return node.next;
  int to = node.next;
  for (int step = 0; step < 4; ++step) {
    const auto& last = nodes[size_t(to)];
    if (last.next < 0 || last.jump || last.climb >= 0) break;
    const Vec end = nodes[size_t(last.next)].at;
    const float dx = end.x - at.x, dz = end.z - at.z, length = std::hypot(dx, dz);
    bool straight = length > .1f;
    for (int k = node.next; straight && k != last.next; k = nodes[size_t(k)].next) {
      const Vec p = nodes[size_t(k)].at;
      const float along = dx * (p.x - at.x) + dz * (p.z - at.z);
      straight = along > 0 && along < length * length &&
                 std::abs(dx * (p.z - at.z) - dz * (p.x - at.x)) < .22f * length;
    }
    if (!straight) break;
    to = last.next;
  }
  return to != node.next && clear(at, nodes[size_t(to)].at) ? to : node.next;
}

// Bridge the gap between the soldier's actual position and the next leg of
// the walking map. A doorway may be narrower than one cell of that map.
struct Detour {
  static constexpr float kStep = .5f;
  static constexpr int kRadius = 24, kWidth = 2 * kRadius + 1;
  struct Cell {
    Vec at;
    int parent = -1;
    float cost = 0;
  };
  struct Visit {
    int index;
    float estimate;
    bool operator<(const Visit& other) const { return estimate > other.estimate; }
  };
  Vec origin, target;
  std::vector<Cell> cells;
  std::priority_queue<Visit> open;
  int expanded = 0, best = -1;
  float bestScore = -std::numeric_limits<float>::infinity();
  bool connected = false;
  std::vector<Vec> path;
  std::optional<Vec> continuation;
  std::optional<Vec> last_position;
  std::vector<Vec> trail;
  std::vector<Vec> passed;
  size_t checked = 0;
  float spacing = kStep;

  void Begin(Vec from, Vec to, bool fine = false, std::vector<Vec> previous = {}) {
    *this = {};
    origin = from;
    target = to;
    passed = std::move(previous);
    spacing = fine ? kStep * .5f : kStep;
    cells.resize(kWidth * kWidth);
    constexpr int center = kWidth * kWidth / 2;
    cells[center] = {from, center, 0};
    open.push({center, 0});
  }

  // A wall can extend beyond the local grid. Advance the search window
  // from actual footsteps, keeping the original destination and side.
  bool Extend(Vec at) {
    if (connected || path.empty() || passed.size() >= 4 ||
        std::hypot(at.x - origin.x, at.z - origin.z) < 1.75f) return false;
    passed.push_back(origin);
    Begin(at, target, false, std::move(passed));
    return true;
  }

  bool DoublesBack(Vec from, Vec to) const {
    for (Vec p : passed)
      if (NearLeg(p, from, to, 1.25f)) return true;
    return false;
  }

  // The detour can emerge beyond the old turn. Look for a checked
  // connection farther along the same route, but never bypass a ladder.
  template<class Clear>
  static std::optional<size_t> Rejoin(const std::vector<Vec>& way, size_t resume, int ladder_exit, Clear clear) {
    size_t end = std::min(way.size(), resume + 3);
    if (ladder_exit >= 0) end = std::min(end, size_t(ladder_exit));
    while (end > resume) {
      --end;
      if (clear(way[end])) return end;
    }
    return std::nullopt;
  }

  // The checked stretch beyond a doorway is part of this detour. Only
  // hand control back to the map or objective survey after walking it.
  template<class Clear>
  const Vec* Next(Vec at, size_t& on, Clear clear) {
    // At a final step there's no outgoing leg to check. A short, clear
    // stride across that step also counts, even if both samples missed it.
    const auto before = std::exchange(last_position, at);
    const bool stride = before && std::hypot(at.x - before->x, at.z - before->z) <= 1.f &&
                        std::abs(at.y - before->y) < .65f;
    const auto reached = [&](Vec step) {
      return AtStep(at, step) || (stride && OnNextLeg(step, *before, at, clear));
    };
    while (on < path.size()) {
      const Vec* next = on + 1 < path.size() ? &path[on + 1] : continuation ? &*continuation : nullptr;
      if (!reached(path[on]) && !(next && OnNextLeg(at, path[on], *next, clear))) return &path[on];
      ++on;
    }
    return continuation && !reached(*continuation) ? &*continuation : nullptr;
  }

  // One expansion per call so the server can share the ray budget. Only
  // mark a cell reached after checking the edge from this particular side.
  template<class Step, class Connect, class Score, class Preference>
  void Advance(Step step, Connect connect, Score score, Preference preference, bool escaping = false) {
    // Replay a proven doorway one step per budget slice. If the world
    // changed, fall back to the untouched search at the actual origin.
    if (checked < trail.size()) {
      const Vec from = checked ? trail[checked - 1] : origin;
      Vec& next = trail[checked];
      if (std::hypot(next.x - from.x, next.z - from.z) < 1.1f && step(from, next)) {
        ++checked;
        if (checked < trail.size()) return;
        connected = connect(next);
        // A checked retreat ends outside the loop. Replan from there
        // even without a through route, but don't teach it as one.
        if (connected || escaping) {
          path.swap(trail);
          open = {};
          cells.clear();
          return;
        }
      }
      trail.clear();
    }
    const int index = open.top().index;
    open.pop();
    const Cell& here = cells[index];
    if (here.parent != index && connect(here.at)) {
      connected = true;
      best = index;
    } else {
      const float value = score(here.at) - .25f * here.cost;
      if (value > bestScore) bestScore = value, best = index;
      const int x = index % kWidth, z = index / kWidth;
      for (int dz = -1; dz <= 1; ++dz) {
        for (int dx = -1; dx <= 1; ++dx) {
          if (x + dx < 0 || x + dx >= kWidth || z + dz < 0 || z + dz >= kWidth) continue;
          const int next = index + dx + dz * kWidth;
          Cell& cell = cells[next];
          if (cell.parent >= 0) continue;
          Vec at{origin.x + (x + dx - kRadius) * spacing, here.at.y, origin.z + (z + dz - kRadius) * spacing};
          if (DoublesBack(here.at, at) || !step(here.at, at)) continue;
          const float cost = here.cost + (dx && dz ? 1.4142f : 1.f) * spacing * preference(at) + std::abs(at.y - here.at.y);
          cell = {at, index, cost};
          const float left = std::hypot(at.x - target.x, at.z - target.z) + std::abs(at.y - target.y);
          open.push({next, escaping ? cost : cost + 1.4f * left});
        }
      }
      if (++expanded < 480 && !open.empty()) return;
    }
    for (int i = best; i >= 0 && cells[i].parent != i; i = cells[i].parent) path.push_back(cells[i].at);
    std::reverse(path.begin(), path.end());
    open = {};
    cells.clear();
  }
};

}  // namespace bfbc2::bot_navigation
