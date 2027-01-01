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
  template<class Step, class Connect, class Score>
  void Advance(Step step, Connect connect, Score score) {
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
          const float cost = here.cost + (dx && dz ? 1.4142f : 1.f) * kStep + std::abs(at.y - here.at.y);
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
