#pragma once

#include <algorithm>
#include <cmath>
#include <iterator>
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
  if (!destruction || !thinPanel || (!marked && !stalled && !passesBullets)) return FenceAction::kAvoid;
  return marked || passesBullets ? FenceAction::kFire : FenceAction::kMelee;
}

inline bool SamePanel(Vec face, Vec hit) {
  return std::hypot(face.x - hit.x, face.z - hit.z) < .16f && std::abs(face.y - hit.y) < .18f;
}

struct VaultAttempt {
  static constexpr float kWalkDrop = 4.f;  // Phoenix MAX_DROP
  static constexpr float kMaxDrop = 6.5f;
  Vec obstacle;
  double until = 0;
  float heading = 0;
  double follow_until = 0;

  bool FailedHere(Vec hit, double now) const {
    return now < until && std::hypot(hit.x - obstacle.x, hit.z - obstacle.z) < 1.25f &&
           std::abs(hit.y - obstacle.y) < .8f;
  }

  bool Following(double now, float fall) const {
    return now < follow_until || (follow_until > 0 && now < follow_until + .9 && fall < -1);
  }

  // A low wall can border a lower street even when the flag is uphill.
  // Check beyond the coping as well as immediately behind it.
  template<class Floor>
  static std::optional<float> LandingDrop(float height, float distance, bool wall, bool stranded, Floor floor) {
    const float limit = stranded ? kMaxDrop : kWalkDrop;
    const auto near_floor = floor(distance + .85f);
    if (!near_floor || *near_floor > height + .9f || height - *near_floor > limit) return std::nullopt;
    if (!wall && height - *near_floor < .35f) return std::nullopt;
    const auto beyond = floor(distance + 2.4f);
    if (!beyond || *beyond > std::min(height, *near_floor) + .9f || height - *beyond > limit) return std::nullopt;
    return height - std::min(*near_floor, *beyond);
  }
};

// A parachute needs room both to accelerate and to open. Never treat a
// missing floor or a short, damaging fall as a way off the roof.
struct RoofExit {
  static constexpr float kMinDrop = 18.f;
  enum Move { kNone, kApproach, kJump };
  double probe_at = 0, until = 0;
  float heading = 0;
  unsigned direction = 0;
  unsigned probes = 0, landings = 0, clearances = 0, jumps = 0;
  bool jumped = false, chute_requested = false;

  template<class Landing, class Clear, class Lip, class Step>
  static Move Probe(Vec at, Vec goal, float angle, Landing landing, Clear clear, Lip lip, Step step) {
    if (at.y - goal.y < kMinDrop) return kNone;
    const auto ahead = [&](float d) {
      return Vec{at.x + d * std::sin(angle), at.y, at.z + d * std::cos(angle)};
    };
    const auto usable = [&](Vec p) {
      const auto floor = landing(p);
      return floor && at.y - *floor >= kMinDrop && std::abs(*floor - goal.y) < at.y - goal.y;
    };
    const bool close = usable(ahead(5.f));
    if (!close && !usable(ahead(8.f))) return kNone;
    if (!clear(at, ahead(close ? 5.f : 8.f))) return kNone;
    // A parapet or sloped eave can fill the near sample. Jump over it;
    // the landing is out past the facade, not directly under the lip.
    if (lip(at, ahead(1.55f)) || (close && usable(ahead(2.25f)))) return kJump;
    // The lip is still ahead. Walk only on checked roof, then probe again
    // from the actual takeoff point, not from the predicted one.
    Vec mid = ahead(.75f), end = ahead(1.5f);
    return step(at, mid) && step(mid, end) ? kApproach : kNone;
  }
};

// Independent of waypoint, detour and order changes. A jump in place or
// shuffling against a corner isn't progress, but a change of floor is.
struct StalledTravel {
  static constexpr double kRespawnAfter = 30;
  Vec anchor;
  double since = -1;
  double probe_at = 0, sidestep_at = 0;
  unsigned direction = 0;

  bool Moved(Vec at) const {
    return std::hypot(at.x - anchor.x, at.z - anchor.z) >= 2.5f || std::abs(at.y - anchor.y) >= 1.75f;
  }

  bool Stranded(double now) const { return since >= 0 && now - since >= 5; }

  // Spread the live probes across ticks, even when replanning repeatedly
  // changes the next waypoint or leaves us with no movement input.
  std::optional<float> NextProbe(Vec at, double now) {
    // Leave time to walk the last sidestep before the respawn deadline.
    if (since < 0 || now < probe_at || now - since >= kRespawnAfter - 1 || Moved(at)) return std::nullopt;
    probe_at = now + .3;
    constexpr float offsets[] = {0.f, .55f, -.55f, 1.f, -1.f, 1.5f, -1.5f, 2.25f, -2.25f, 3.14f};
    return offsets[direction++ % std::size(offsets)];
  }

  bool Due(Vec at, double now, bool trying) {
    if (!trying) {
      since = -1;
      return false;
    }
    if (since < 0 || Moved(at)) {
      anchor = at;
      since = now;
      probe_at = now + 1.5;
      sidestep_at = now + 7;
      direction = 0;
    }
    return now - since > kRespawnAfter;
  }

  static bool SameSpawn(Vec at, Vec spawn) {
    return std::abs(at.y - spawn.y) < 4 && std::hypot(at.x - spawn.x, at.z - spawn.z) < 20;
  }
};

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

// A measured route can still snag a shoulder. Remember the first stride
// that failed, not the distant waypoint, and allow retreat or a side step.
inline bool RepeatsBlockedStep(Vec at, Vec blocked, Vec from, Vec to) {
  const float dx = blocked.x - at.x, dz = blocked.z - at.z;
  if ((to.x - from.x) * dx + (to.z - from.z) * dz <= 0) return false;
  const float length = std::hypot(dx, dz);
  if (length < .1f) return false;
  const Vec stride{at.x + .45f * dx / length, at.y, at.z + .45f * dz / length};
  return NearLeg(stride, from, to, .22f);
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

struct WallFace {
  static constexpr float kStride = .7f;
  Vec hit, normal;  // horizontal unit normal facing the soldier

  float Beyond(Vec p) const {
    return (hit.x - p.x) * normal.x + (hit.z - p.z) * normal.z;
  }

  bool Across(Vec p) const { return Beyond(p) > .35f; }

  // A different spawn or objective can use the same opening. Join on the
  // near side only; the detour will probe the connector and every old step.
  std::vector<Vec> Join(Vec from, const WallFace& other, const std::vector<Vec>& path) const {
    if (normal.x * other.normal.x + normal.z * other.normal.z < .95f ||
        std::abs(Beyond(other.hit)) > .8f || std::abs(hit.y - other.hit.y) > 1.f) return {};
    size_t first = path.size();
    float best = 12.f;
    for (size_t i = 0; i < path.size(); ++i) {
      const Vec p = path[i];
      if (Beyond(p) > 0 || std::abs(p.y - from.y) > 1.f) continue;
      const float distance = std::hypot(from.x - p.x, from.z - p.z);
      if (distance < best) best = distance, first = i;
    }
    if (first == path.size()) return {};
    std::vector<Vec> trail;
    const int steps = int(std::ceil(best / kStride));
    for (int i = 1; i < steps; ++i) {
      const float t = float(i) / steps;
      trail.push_back({from.x + (path[first].x - from.x) * t, from.y, from.z + (path[first].z - from.z) * t});
    }
    trail.insert(trail.end(), path.begin() + first, path.end());
    return trail;
  }
};

// A terrace can have a low parapet but no Phoenix edge down to the street.
// Moving along that wall resets the stall timer without getting across it.
struct Parapet {
  enum Phase { kIdle, kBack, kTurn, kRun, kJump } phase = kIdle;
  WallFace face;
  double probe_at = 0, since = 0;

  static std::optional<float> Street(const NavGrid& grid, Vec at, float heading) {
    const float x = at.x + 3.f * std::sin(heading), z = at.z + 3.f * std::cos(heading);
    float floors[NAV_LAYERS];
    if (!nav_floors_at(&grid, x, at.y, z, floors, NAV_LAYERS)) return std::nullopt;
    const float drop = at.y - floors[0];
    if (drop < 1.1f || drop > VaultAttempt::kMaxDrop || nav_is_water(&grid, x, floors[0], z)) return std::nullopt;
    return floors[0];
  }

  float Heading() const { return std::atan2(-face.normal.x, -face.normal.z); }

  // Square up to the wall, even if the ray came in at a shallow angle.
  bool Aim(Vec at, Vec goal, Vec hit, Vec n) {
    const float length = std::hypot(n.x, n.z);
    if (length < .5f || std::abs(n.y) > .4f) return false;
    const float sign = (at.x - hit.x) * n.x + (at.z - hit.z) * n.z < 0 ? -1.f : 1.f;
    face = {hit, {sign * n.x / length, 0, sign * n.z / length}};
    const float distance = -face.Beyond(at);
    if (distance <= 0 || distance > 1.65f || face.Beyond(goal) < 4) return false;
    face.hit.x = at.x - distance * face.normal.x;
    face.hit.z = at.z - distance * face.normal.z;
    return true;
  }

  // Measure from the wall, not the soldier: backing up must not move the
  // landing samples onto the coping or the sloping face below it.
  template<class Floor>
  bool CanLand(float height, float street, Floor floor) const {
    for (float d : {2.2f, 3.8f}) {
      const auto y = floor(Vec{face.hit.x - d * face.normal.x, height, face.hit.z - d * face.normal.z});
      if (!y || std::abs(*y - street) > .85f || height - *y < 1.1f || height - *y > VaultAttempt::kMaxDrop)
        return false;
    }
    return true;
  }

  void Begin(double now, bool back) {
    phase = back ? kBack : kTurn;
    since = now;
  }

  Phase Step(Vec at, double now, bool aligned) {
    const float distance = -face.Beyond(at);
    const float side = (at.x - face.hit.x) * face.normal.z - (at.z - face.hit.z) * face.normal.x;
    if (distance <= 0 || distance > 2.3f || std::abs(side) > .65f || now - since > .9)
      return phase = kIdle;
    if (phase == kBack && (distance >= 1.5f || now - since >= .45)) Begin(now, false);
    if (phase == kTurn && aligned) {
      phase = kRun;
      since = now;
    }
    if (phase == kRun && aligned && now - since >= .08 && distance <= 1.15f) phase = kJump;
    return phase;
  }
};

// Trace both sides in simulation before committing the soldier. A small
// flood centred on the hit can neither see a distant opening nor tell
// which way leads out of a recess. One probe advances per budget slice.
struct WallSearch {
  WallFace face;
  struct Probe {
    std::vector<Vec> path;
    Vec firstTurn;
    int direction = 0, firstDirection = -1;
    bool done = false;
  } sides[2];
  int turns = 0;

  bool Finished() const { return turns >= 2 * 144 || (sides[0].done && sides[1].done); }

  template<class Step, class Connect>
  void Advance(Vec origin, Step step, Connect connect, std::vector<Vec>& result) {
    const int side = turns++ % 2;
    auto& probe = sides[side];
    const int hand = side ? 1 : -1;
    if (probe.done) return;
    const Vec from = probe.path.empty() ? origin : probe.path.back();
    const Vec n = face.normal;
    const Vec dirs[] = {{-n.x, 0, -n.z}, {n.z, 0, -n.x}, n, {-n.z, 0, n.x}};
    for (int i = 0; i < 4; ++i) {
      const int d = (probe.direction + hand * i + 4) % 4;
      Vec to{from.x + WallFace::kStride * dirs[d].x, from.y, from.z + WallFace::kStride * dirs[d].z};
      if (!step(from, to)) continue;
      // Walk up to the face, then try turning back toward it first.
      // At an inside corner this can mean walking away from the goal.
      if (d == probe.firstDirection && AtStep(from, probe.firstTurn)) {
        probe.done = true;  // completed a circuit without finding a way through
        return;
      }
      if (probe.firstDirection < 0 && d != 0) {
        probe.firstTurn = from;
        probe.firstDirection = d;
      }
      probe.direction = probe.firstDirection < 0 ? 0 : (d - hand + 4) % 4;
      const auto same = [&](Vec p) {
        return std::abs(p.x - to.x) < .1f && std::abs(p.z - to.z) < .1f && std::abs(p.y - to.y) < .35f;
      };
      if (same(origin)) {
        probe.path.clear();
      } else if (const auto back = std::find_if(probe.path.begin(), probe.path.end(), same); back != probe.path.end()) {
        probe.path.erase(back + 1, probe.path.end());
      } else {
        probe.path.push_back(to);
      }
      if (face.Across(to) && connect(to)) result = std::move(probe.path);
      return;
    }
    probe.done = true;
  }
};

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
  int expanded = 0, best = -1, progress = -1;
  float bestScore = -std::numeric_limits<float>::infinity();
  float progressScore = -std::numeric_limits<float>::infinity();
  bool connected = false;
  std::vector<Vec> path;
  std::optional<Vec> continuation;
  std::optional<Vec> last_position;
  std::optional<WallSearch> wall;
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

  // Keep the original barrier when the flood retries at a finer spacing
  // or moves its window. An open stretch on this side isn't an exit.
  void Restart(Vec at, bool fine) {
    auto barrier = std::move(wall);
    Begin(at, target, fine, std::move(passed));
    wall = std::move(barrier);
  }

  // A wall can extend beyond the local grid. Advance the search window
  // from actual footsteps, keeping the original destination and side.
  bool Extend(Vec at) {
    if (connected || path.empty() || passed.size() >= 4 ||
        std::hypot(at.x - origin.x, at.z - origin.z) < 1.75f) return false;
    passed.push_back(origin);
    Restart(at, false);
    return true;
  }

  bool DoublesBack(Vec from, Vec to) const {
    for (Vec p : passed)
      if (NearLeg(p, from, to, 1.25f)) return true;
    return false;
  }

  void FinishSearch() {
    for (int i = best; i >= 0 && cells[i].parent != i; i = cells[i].parent) path.push_back(cells[i].at);
    std::reverse(path.begin(), path.end());
    open = {};
    cells.clear();
  }

  // Under load, walk a measured stretch instead of waiting for every
  // probe. It's not a connection: Extend must search again from the end.
  bool TakeProgress(const FootTrail* loop = nullptr) {
    if (open.empty() || passed.size() >= 4 || checked < trail.size()) return false;
    const auto useful = [&](Vec p) {
      return std::hypot(p.x - origin.x, p.z - origin.z) >= 3.f && (!loop || !loop->Crosses(p, p, 1.5f));
    };
    if (wall && !wall->Finished()) {
      WallSearch::Probe* choice = nullptr;
      float least = std::numeric_limits<float>::infinity();
      for (auto& side : wall->sides) {
        if (side.done || side.path.empty() || !useful(side.path.back())) continue;
        const Vec p = side.path.back();
        const float left = std::hypot(p.x - target.x, p.z - target.z);
        if (left < least) choice = &side, least = left;
      }
      if (!choice) return false;
      path = std::move(choice->path);
      const auto face = wall->face;
      wall.emplace().face = face;
      open = {};
      cells.clear();
    } else {
      if (progress < 0 || !useful(cells[progress].at)) return false;
      best = progress;
      FinishSearch();
    }
    return true;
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
        connected = (!wall || wall->face.Across(next)) && connect(next);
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
      checked = 0;
    }
    if (wall && !wall->Finished()) {
      wall->Advance(origin, [&](Vec from, Vec& to) {
        return !DoublesBack(from, to) && step(from, to);
      }, connect, path);
      if (!path.empty()) {
        connected = true;
        open = {};
        cells.clear();
      }
      return;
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
      // A better-scoring nearby cell must not hide a usable longer stride.
      if (value > progressScore && std::hypot(here.at.x - origin.x, here.at.z - origin.z) >= 3.f)
        progressScore = value, progress = index;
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
    FinishSearch();
  }
};

}  // namespace bfbc2::bot_navigation
