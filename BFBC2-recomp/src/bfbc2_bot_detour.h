#pragma once

#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>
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
  if (!AtStep(at, node.at) || node.next < 0 || node.climb >= 0) return current;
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
  std::vector<Vec> trail;
  size_t checked = 0;

  void Begin(Vec from, Vec to) {
    *this = {};
    origin = from;
    target = to;
    cells.resize(kWidth * kWidth);
    constexpr int center = kWidth * kWidth / 2;
    cells[center] = {from, center, 0};
    open.push({center, 0});
  }

  // One expansion per call so the server can share the ray budget. Only
  // mark a cell reached after checking the edge from this particular side.
  template<class Step, class Connect, class Score, class Preference>
  void Advance(Step step, Connect connect, Score score, Preference preference) {
    // Replay a proven doorway one step per budget slice. If the world
    // changed, fall back to the untouched search at the actual origin.
    if (checked < trail.size()) {
      const Vec from = checked ? trail[checked - 1] : origin;
      Vec& next = trail[checked];
      if (std::hypot(next.x - from.x, next.z - from.z) < 1.1f && step(from, next)) {
        ++checked;
        if (checked < trail.size()) return;
        if (connect(next)) {
          path.swap(trail);
          connected = true;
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
          Vec at{origin.x + (x + dx - kRadius) * kStep, here.at.y, origin.z + (z + dz - kRadius) * kStep};
          if (!step(here.at, at)) continue;
          const float cost = here.cost + (dx && dz ? 1.4142f : 1.f) * kStep * preference(at) + std::abs(at.y - here.at.y);
          cell = {at, index, cost};
          const float left = std::hypot(at.x - target.x, at.z - target.z) + std::abs(at.y - target.y);
          open.push({next, cost + 1.4f * left});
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
