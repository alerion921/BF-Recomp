#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

extern "C" {
#include "../third_party/phoenix/nav.h"
}

namespace bfbc2::bot_navigation {

struct Vec {
  float x = 0, y = 0, z = 0;
};

// The front of the rungs is local +Z. The handles can stick out above the deck.
struct Ladder {
  Vec at;
  float x = 0, z = 0, top = 0;
  uint32_t entity = 0;

  Vec Point(float front, float y) const { return {at.x + front * x, y, at.z + front * z}; }
  float Front(Vec p) const { return (p.x - at.x) * x + (p.z - at.z) * z; }
  float Side(Vec p) const { return (p.x - at.x) * z - (p.z - at.z) * x; }
};

struct Crossing {
  Ladder ladder;
  Vec foot, exit;

  // Probe both floors independently. The bottom rung can be above a sloping
  // pool floor. A ladder on a nearby building may start at deck height.
  template<class Floor>
  bool Measure(Floor floor) {
    foot = ladder.Point(0.9f, ladder.at.y);
    if (!floor(foot, 1.2f, 1.5f)) return false;
    for (float back : {1.25f, 0.8f, 1.75f}) {
      exit = ladder.Point(-back, ladder.top);
      if (floor(exit, 0.55f, 2.4f) && exit.y - foot.y > 1.25f) return true;
    }
    return false;
  }

  bool UpFrom(Vec p) const {
    return std::abs(p.y - foot.y) < 1.25f && exit.y - p.y > 1.15f &&
           ladder.Front(p) > -0.35f && std::hypot(p.x - foot.x, p.z - foot.z) < 32;
  }

  // From the deck above: the bot stands at the exit side of the rungs.
  bool DownFrom(Vec p) const {
    return std::abs(p.y - exit.y) < 1.25f && p.y - foot.y > 1.15f &&
           ladder.Front(p) < 0.35f && std::hypot(p.x - exit.x, p.z - exit.z) < 32;
  }

  bool ReachableFrom(Vec p) const { return UpFrom(p) || DownFrom(p); }

  // The grid is coarser than a ladder. Phoenix can snap to a different floor
  // up to 3 m away. Move outward if the first cell is on the wrong side.
  bool Endpoint(const NavGrid* grid, Vec p, float sign, float* out, float& height) const {
    // At a corner the cell under the rungs may be outside the pool.
    for (float side : {0.f, 0.6f, -0.6f, 1.1f, -1.1f}) {
      for (float extra : {0.f, 0.55f, 1.1f}) {
        out[0] = p.x + sign * extra * ladder.x + side * ladder.z;
        out[1] = p.y;
        out[2] = p.z + sign * extra * ladder.z - side * ladder.x;
        float cell[3];
        if (nav_snap(grid, out[0], out[1], out[2], cell) &&
            std::abs(cell[1] - p.y) < 0.85f &&
            std::hypot(cell[0] - p.x, cell[2] - p.z) < 2.6f &&
            sign * ladder.Front({cell[0], cell[1], cell[2]}) > 0) {
          height = cell[1];
          return true;
        }
      }
    }
    return false;
  }

  int Connect(const NavGrid* grid) const {
    float a[3], b[3], h;
    if (!Endpoint(grid, foot, 1, a, h) || !Endpoint(grid, exit, -1, b, h)) return -1;
    return nav_add_link(grid, a, b, 4 + 2.2f * (exit.y - foot.y));
  }
};

struct Climb {
  Crossing route;
  enum Phase { kIdle, kApproach, kMount, kUp, kDown, kOff, kDone, kFailed } phase = kIdle;
  double since = 0, moved = 0;
  float best = 0, high = 0;
  bool rush = false, down = false;

  void Begin(const Crossing& crossing, double now, bool station, bool descend = false) {
    route = crossing;
    phase = kApproach;
    since = moved = now;
    best = 100;
    down = descend;
    high = down ? route.exit.y : route.foot.y;
    rush = station;
  }

  Phase Step(Vec p, double now) {
    const auto& l = route.ladder;
    const float front = l.Front(p), side = std::abs(l.Side(p));
    const Vec start = down ? route.exit : route.foot;
    const Vec end = down ? route.foot : route.exit;
    const float remaining = down ? p.y - end.y : end.y - p.y;
    const float distance = std::hypot(p.x - start.x, p.z - start.z);
    if (now - since > 18 + route.exit.y - route.foot.y ||
        (!down && p.y < route.foot.y - 1.6f) || (down && p.y > route.exit.y + 1.6f))
      return phase = kFailed;
    if (phase == kApproach) {
      if (distance + 0.18f < best) best = distance, moved = now;
      const bool at_rungs = down ? (side < 0.18f && front <= 0.15f && front > -1.95f)
                                 : (side < 0.18f && front >= 0 && front < 1.15f);
      if (at_rungs) {
        phase = kMount;
        moved = now;
        high = p.y;
      } else if (now - moved > 2.8) return phase = kFailed;
    }
    if (phase != kApproach) {
      if (remaining < 0.35f && (down ? front > 0.75f : front < -0.75f)) return phase = kDone;
      if (side > 1.25f || front > 2.2f || front < -2.f) return phase = kFailed;
      if (!down && p.y > high + 0.12f) high = p.y, moved = now;
      if (down && p.y < high - 0.12f) high = p.y, moved = now;
      if (remaining < 0.35f && phase != kOff) phase = kOff, moved = now;
      else if (phase == kMount && !down && p.y > route.foot.y + 0.45f) phase = kUp;
      else if (phase == kMount && down && p.y < route.exit.y - 0.45f) phase = kDown;
      if (now - moved > 3.5) return phase = kFailed;
      if (!down && high - p.y > 1.1f) return phase = kFailed;
      if (down && p.y - high > 1.1f) return phase = kFailed;
    }
    return phase;
  }
};

}  // namespace bfbc2::bot_navigation
