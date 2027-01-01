#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

#include "bfbc2_bot_ladders.h"

namespace bfbc2::bot_navigation {

struct Hull {
  float length, width;  // from the centre to the bumper and side
};

inline Hull Footprint(bool tank) {
  return tank ? Hull{3.8f, 1.85f} : Hull{2.6f, 1.2f};
}

inline constexpr float kDriveExit = 12.f;

inline unsigned char DriveClass(unsigned char surveyed, int score) {
  if (!surveyed) return 0;
  if (score <= -3) return 5;
  if (score >= 5) return 6;
  // Bot samples cap at three. A narrow exit may be entirely edge cells
  // (classes 3/4), even after several drivers have passed through it.
  if (score >= 3) return surveyed <= 2 ? 7 : 1;
  return surveyed;
}

// A short reverse and pull-out can cross the normal progress threshold
// in both directions without ever getting past the same obstacle.
struct DriveProgress {
  Vec anchor;
  double since = -1, retry_at = 0;
  int attempts = 0;

  bool Track(Vec at, double now) {
    const float distance = attempts ? kDriveExit : 4.f;
    if (since >= 0 && std::hypot(at.x - anchor.x, at.z - anchor.z) < distance) return false;
    const bool recovered = attempts != 0;
    anchor = at;
    since = now;
    retry_at = now + 4;
    attempts = 0;
    return recovered;
  }

  bool Due(double now, float speed, bool pending = false, bool yielding = false) const {
    // A queued or running route isn't a failed drive. Only a real traffic
    // conflict can require backing up while the planner owns the start.
    return since >= 0 && now >= retry_at && speed < 1.f && (!pending || yielding);
  }

  void Retry(Vec at, double now) {
    if (!attempts) anchor = at;
    ++attempts;
    retry_at = now + 4;
  }
};

// At a right angle the whole incoming street projects onto the start of
// the outgoing one. Don't discard the corner until we actually reach it.
inline bool ReachedBend(Vec from, Vec at, Vec bend, Vec next) {
  const float dx = at.x - bend.x, dz = at.z - bend.z;
  const float ix = bend.x - from.x, iz = bend.z - from.z;
  const float ox = next.x - bend.x, oz = next.z - bend.z;
  const float in = std::hypot(ix, iz), out = std::hypot(ox, oz);
  const bool sharp = ix * ox + iz * oz < .8f * in * out;
  const float radius = sharp ? std::clamp(in * .5f, 1.f, 2.5f) : 5.f;
  if (std::hypot(dx, dz) <= radius) return true;
  return out > 0 && dx * ix + dz * iz >= -radius * in && dx * ox + dz * oz > 0 &&
         std::abs(dx * oz - dz * ox) <= radius * out;
}

// The bumper sweep looks straight ahead, including past the next turn.
// Keep braking for a wall there, but don't mark the planned street blocked.
inline bool TurningAway(float turn, float corner, float toBend, float gap) {
  return std::abs(turn) >= .35f || (corner >= .35f && toBend <= gap + 2.5f);
}

// A clear lane alone is not a route. In particular, steering toward a
// clamped angle with the objective behind us can keep selecting straight ahead.
inline bool ApproachesGoal(float remaining, float angle, float range) {
  return 2.f * remaining * std::cos(angle) > range;
}

// A convoy must be able to react before every driver has hit the same
// obstruction. These reports expire independently of the map's road costs.
struct RoadReports {
  struct Block { Vec at; double until = 0; };
  std::array<Block, 32> blocks{};
  size_t next = 0;

  void Report(Vec hit, double now) {
    for (auto& b : blocks) {
      if (b.until > now && std::abs(hit.y - b.at.y) < 3 && std::hypot(hit.x - b.at.x, hit.z - b.at.z) < 3) {
        b.until = now + 18;
        return;
      }
    }
    blocks[next++ % blocks.size()] = {hit, now + 18};
  }

  const Vec* Ahead(Vec from, Vec to, float width, double now) const {
    const float dx = to.x - from.x, dz = to.z - from.z;
    const float length = std::hypot(dx, dz);
    if (length < 1) return nullptr;
    float nearest = std::min(45.f, length);
    const Vec* result = nullptr;
    for (const auto& b : blocks) {
      if (b.until <= now) continue;
      const float x = b.at.x - from.x, z = b.at.z - from.z;
      const float along = (x * dx + z * dz) / length;
      if (along < 1 || along > nearest || std::abs(x * dz - z * dx) > (width + 1) * length ||
          std::abs(b.at.y - (from.y + (to.y - from.y) * along / length)) > 3) continue;
      result = &b.at;
      nearest = along;
    }
    return result;
  }
};

// Check shallow bends first while there is still braking room. Close to a
// blockage a sharper turn or backing out may be the only option.
template<class Clear>
float BypassTurn(float side, float gap, Clear clear) {
  for (float angle : {.4f, .68f, .96f, 1.25f}) {
    if (gap < 5 && angle < .9f) continue;
    for (float sign : {side, -side})
      if (clear(angle * sign)) return angle * sign;
  }
  return 0;
}

template<class Clear>
float TankExit(float toward, float side, Clear clear) {
  if (std::abs(toward) > 1.f && clear(toward)) return toward;
  for (float angle : {1.2f, 1.65f, 2.3f, 3.1f}) {
    for (float sign : {side, -side})
      if (clear(sign * angle)) return sign * angle;
  }
  return 0;
}

// After repeated turns in one patch, look for a longer lane toward the
// objective, including straight ahead and shallow bends. A zero heading is valid.
template<class Clear>
std::optional<float> TankRunHeading(float heading, float toward, float side, std::optional<float> failed, Clear clear) {
  const auto usable = [&](float course) {
    return (!failed || std::cos(course - *failed) < .85f) && clear(course);
  };
  if (usable(toward)) return toward;
  for (float offset : {.35f, .7f, 1.05f, 1.4f, 1.75f, 2.1f, 2.45f, 2.8f, 3.14f}) {
    for (float sign : {side, -side}) {
      const float course = toward + sign * offset;
      if (usable(course)) return course;
    }
  }
  if (usable(heading)) return heading;
  return std::nullopt;
}

// Project the centre onto the other hull. During a pivot even a vehicle
// beside or behind the driver can be hit by a swinging corner.
inline bool InPivotSweep(Hull self, Hull other, float along, float side) {
  const float x = std::max(0.f, std::abs(along) - other.length);
  const float z = std::max(0.f, std::abs(side) - other.width);
  return std::hypot(x, z) < std::hypot(self.length, self.width) + .35f;
}

inline float BrakingSpeed(float distance, float endSpeed = 0) {
  return std::sqrt(endSpeed * endSpeed + 10.f * std::max(0.f, distance));
}

inline float CruiseSpeed(bool tracks, bool local, float turn, float corner, float toBend, float remaining) {
  const float cruise = local ? (tracks ? 8.f : 10.f) : (tracks ? 15.f : 22.f);
  const float steering = std::clamp((std::abs(turn) - .12f) / 1.25f, 0.f, 1.f);
  float speed = cruise - (cruise - 2.5f) * steering;
  if (corner > .35f) {
    const float bend = std::max(3.f, (tracks ? 6.f : 8.f) / corner);
    speed = std::min(speed, BrakingSpeed(toBend - 5.f, bend));
  }
  return std::min(speed, BrakingSpeed(remaining, 2.f));
}

struct Traffic {
  float limit = 100;
  float gap = 0;
  bool oncoming = false, crossing = false;
};

// Coordinates and velocities in the driver's frame, reversed when backing
// up. Project the other hull onto both axes, including a truck broadside.
inline Traffic TrafficAhead(Hull self, Hull other, float speed, float ahead, float side,
                            float forward, float lateral, float alignment, bool reversing = false) {
  alignment = std::clamp(alignment, -1.f, 1.f);
  const float across = std::sqrt(1.f - alignment * alignment);
  const float length = self.length + other.length * std::abs(alignment) + other.width * across + 1.2f;
  const float width = self.width + other.width * std::abs(alignment) + other.length * across + .55f;
  if (ahead <= 0 || ahead > length + 6 + speed * .6f + speed * speed / 10.f + std::max(0.f, -forward) * 2)
    return {};

  // A crossing vehicle only matters if the two occupancy intervals overlap.
  const float closing = std::max(3.f, speed) - forward;
  const float gap = ahead - length;
  const bool crossing = std::abs(lateral) > 1.f;
  if (crossing) {
    if (closing <= 0 && gap > 0) return {};
    const float enter = std::max(0.f, gap / std::max(.1f, closing));
    const float leave = (ahead + length) / std::max(.1f, closing);
    const float closest = std::clamp(-side / lateral, enter, leave);
    if (std::abs(side + lateral * closest) > width) return {};
  } else if (std::abs(side) > width) {
    return {};
  }
  const float lead = std::max(0.f, forward);
  // Keep a faster convoy leader visible to the driver: the wall sweep
  // must not treat its moving hull as a stationary obstacle.
  if (!crossing && closing <= 0 && gap > 0) return {BrakingSpeed(gap, lead), gap, false, false};
  // Leave steering room before reaching a stopped queue. Keep the real
  // bumper gap for the pass check and don't take this space away in reverse.
  const float room = crossing || reversing ? 0.f : std::max(0.f, 2.5f - std::abs(forward));
  const float following = std::max(0.f, (gap - room) * .85f + lead * .35f);
  // Oncoming traffic needs room to stop too.
  const float closingDistance = forward < 0 ? forward * forward / 10.f - forward * .35f : 0.f;
  const float safe = BrakingSpeed(gap - room - speed * .35f - closingDistance, lead);
  return {std::min(safe, following), gap, alignment < -.65f, crossing};
}

}  // namespace bfbc2::bot_navigation
