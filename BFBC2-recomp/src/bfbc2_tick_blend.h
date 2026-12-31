#pragma once

// The arithmetic behind smooth matches: places that the game sets 30 times a
// second, shown at any time between two of them. Nothing here knows the game.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <span>
#include <unordered_map>
#include <vector>

namespace bfbc2 {

// Rows of a guest transform: right, up, backward, position.
using Matrix = std::array<float, 16>;

// One client frame of a match.
struct TickFrame {
  uint32_t frame = 0;  // counts client frames
  uint32_t tick = 0;   // counts the frames that simulated
  float alpha = 1;     // how much of the next tick has passed, 0 to 1
  uint32_t simulated_ticks = 0;  // actual count, independent of camera interpolation resets
  bool tick_effects = false;     // TU6 particle manager and emitter placement share a clock
  bool active = false;   // there are frames without a tick to fill in
  bool objects = false;  // the same for everything but the camera
};

inline float Length3(float x, float y, float z) { return std::sqrt(x * x + y * y + z * z); }

// World to the space of a camera or the other way, for a bone: three rows of
// four, each one coordinate of the result with its offset at the end.
inline void BoneToView(const Matrix& camera, float* bone) {
  float out[12];
  for (size_t axis = 0; axis < 3; ++axis) {
    for (size_t i = 0; i < 4; ++i) {
      float sum = 0;
      for (size_t k = 0; k < 3; ++k) {
        sum += camera[axis * 4 + k] * (bone[k * 4 + i] - (i == 3 ? camera[12 + k] : 0.0f));
      }
      out[axis * 4 + i] = sum;
    }
  }
  std::memcpy(bone, out, sizeof(out));
}
inline void BoneFromView(const Matrix& camera, float* bone) {
  float out[12];
  for (size_t k = 0; k < 3; ++k) {
    for (size_t i = 0; i < 4; ++i) {
      float sum = i == 3 ? camera[12 + k] : 0.0f;
      for (size_t axis = 0; axis < 3; ++axis) sum += camera[axis * 4 + k] * bone[axis * 4 + i];
      out[k * 4 + i] = sum;
    }
  }
  std::memcpy(bone, out, sizeof(out));
}

// The same for a transform.
inline Matrix ToView(const Matrix& camera, const Matrix& m) {
  Matrix out = m;
  for (size_t row = 0; row < 4; ++row) {
    for (size_t axis = 0; axis < 3; ++axis) {
      float sum = 0;
      for (size_t k = 0; k < 3; ++k) {
        sum += camera[axis * 4 + k] * (m[row * 4 + k] - (row == 3 ? camera[12 + k] : 0.0f));
      }
      out[row * 4 + axis] = sum;
    }
  }
  return out;
}
inline Matrix FromView(const Matrix& camera, const Matrix& m) {
  Matrix out = m;
  for (size_t row = 0; row < 4; ++row) {
    for (size_t k = 0; k < 3; ++k) {
      float sum = row == 3 ? camera[12 + k] : 0.0f;
      for (size_t axis = 0; axis < 3; ++axis) sum += camera[axis * 4 + k] * m[row * 4 + axis];
      out[row * 4 + k] = sum;
    }
  }
  return out;
}

// Square, and free of the shortening that a straight line between two turned
// transforms brings.
inline void Orthonormalize(Matrix& m) {
  auto normalize = [&m](size_t row) {
    const float length = Length3(m[row], m[row + 1], m[row + 2]);
    if (length > 1.0e-6f) {
      for (size_t i = 0; i < 3; ++i) m[row + i] /= length;
    }
  };
  normalize(8);
  const float along = m[0] * m[8] + m[1] * m[9] + m[2] * m[10];
  for (size_t i = 0; i < 3; ++i) m[i] -= along * m[8 + i];
  normalize(0);
  const std::array<float, 3> up = {m[9] * m[2] - m[10] * m[1], m[10] * m[0] - m[8] * m[2],
                                   m[8] * m[1] - m[9] * m[0]};
  // Keep the hand that the transform had.
  const float sign = up[0] * m[4] + up[1] * m[5] + up[2] * m[6] < 0 ? -1.0f : 1.0f;
  for (size_t i = 0; i < 3; ++i) m[4 + i] = sign * up[i];
}

// Where a bone (three rows of four, in the world) lies in a camera's view.
inline std::array<float, 3> ViewPlace(const Matrix& camera, const float* bone) {
  std::array<float, 3> out;
  for (size_t axis = 0; axis < 3; ++axis) {
    float sum = 0;
    for (size_t k = 0; k < 3; ++k) sum += camera[axis * 4 + k] * (bone[k * 4 + 3] - camera[12 + k]);
    out[axis] = sum;
  }
  return out;
}

// Which of a few cameras something hangs on: the one in whose view it keeps
// the stillest from frame to frame while the cameras move. Slow to change its
// mind, and only when the cameras move enough to tell them apart.
class CameraPicker {
 public:
  static constexpr size_t kCandidates = 5;
  // How far the thing moved in each candidate's view since the frame before,
  // in meters; not a number where that is not known.
  size_t Update(const std::array<float, kCandidates>& moved, float ratio = 0.5f) {
    for (size_t k = 0; k < kCandidates; ++k) {
      if (std::isfinite(moved[k])) score_[k] = 0.97f * score_[k] + moved[k];
    }
    size_t best = chosen_;
    for (size_t k = 0; k < kCandidates; ++k) {
      if (score_[k] < score_[best]) best = k;
    }
    if (best != chosen_ && score_[chosen_] > 0.01f && score_[best] < ratio * score_[chosen_]) chosen_ = best;
    return chosen_;
  }
  void Choose(size_t camera) {
    if (camera < kCandidates) chosen_ = camera;
  }
  void Reset() {
    score_.fill(0);
    chosen_ = 0;
  }
  size_t chosen() const { return chosen_; }
  float score(size_t k) const { return score_[k]; }

 private:
  std::array<float, kCandidates> score_{};
  size_t chosen_ = 0;
};

// What stands still, which is nearly everything: 6900 of 6920 objects a frame on Strike at Karkand (log 147). A thing
// whose transform is the same, bit for bit, for two ticks on end needs nothing more than to be found here, and does not
// go through a BlendStore, where each one took a lock, a search in a table and three comparisons.
class StillThings {
 public:
  using Raw = std::array<std::byte, 64>;  // a transform as the game keeps it
  enum class Found { kStill, kMoves, kStartsToMove };

  // kStartsToMove: it stood still up to now, and `before` is where.
  Found Look(uint32_t owner, const TickFrame& f, const std::byte* transform, Raw& before) {
    Entry& e = entries_[(owner * 0x9E3779B1u) >> (32 - kBits)];
    // Another thread with the same entry: the long way does as well.
    if (e.busy.exchange(true, std::memory_order_acquire)) return Found::kMoves;
    Found found = Found::kMoves;
    const bool known = e.owner == owner && f.tick - e.seen <= 1;
    if (known && std::memcmp(e.transform.data(), transform, e.transform.size()) == 0) {
      if (f.tick - e.since >= 2) found = Found::kStill;
    } else {
      if (known && f.tick - e.since >= 2) {
        before = e.transform;
        found = Found::kStartsToMove;
      }
      e.owner = owner;
      e.since = f.tick;
      std::memcpy(e.transform.data(), transform, e.transform.size());
    }
    e.seen = f.tick;
    e.busy.store(false, std::memory_order_release);
    return found;
  }

 private:
  static constexpr uint32_t kBits = 14;
  struct alignas(64) Entry {
    Raw transform{};
    uint32_t owner = 0, since = 0, seen = 0;  // the ticks since when it has been there, and when it was last asked for
    std::atomic<bool> busy{false};
  };
  std::vector<Entry> entries_ = std::vector<Entry>(size_t(1) << kBits);
};

// Remembers where the ticks put things, and gives the place between the last two.
class BlendStore {
 public:
  // How the values are laid out: transforms of four rows of four, or bones of
  // three rows of four. Skin is the bones of a skin, where a straight line is
  // right for every point of it. The others turn around their own origin.
  enum class Layout { kTransforms, kParts, kSkin };

  // Takes the values of this frame and replaces them with the ones to show.
  // False when they are to be shown as they are.
  // With always, what also changes between ticks is not taken to be smooth
  // already: it is shown as the last two ticks had it, like the rest.
  // With before, a thing that was not remembered stood there until the last tick (StillThings).
  bool Blend(uint64_t key, const TickFrame& f, std::span<float> values, Layout layout, bool always = false,
             const float* before = nullptr, bool reset_history = false) {
    const size_t n = values.size();
    if (!n) return false;
    Shard& shard = shards_[(key ^ (key >> 7) ^ (key >> 13) ^ (key >> 32)) % shards_.size()];
    std::lock_guard lock(shard.mutex);
    if (f.tick - shard.swept > 128) {
      shard.swept = f.tick;
      std::erase_if(shard.tracks, [&f](const auto& entry) { return f.tick - entry.second.tick > 90; });
    }
    Track& t = shard.tracks[key];
    float* const previous = t.Values(0, n);
    float* const current = t.Values(1, n);
    float* const last = t.Values(2, n);
    const size_t bytes = n * sizeof(float);
    auto restart = [&] {
      std::memcpy(previous, values.data(), bytes);
      std::memcpy(current, values.data(), bytes);
      std::memcpy(last, values.data(), bytes);
      t.tick = f.tick;
      t.frame = f.frame;
      t.moved = {};
      t.inside = t.inside_place = 0;
      t.inside_frames = 0;
      t.live = t.was_live = t.shared = false;
      t.known = true;
      Note(key, 0);
      return false;
    };
    if (reset_history) return restart();
    // New, or not drawn for a whole tick.
    if (!t.known || f.tick - t.tick > 1) {
      if (!before) return restart();
      restart();
      for (float* place : {previous, current, last}) std::memcpy(place, before, bytes);
      t.tick = f.tick - 1;
      t.frame = f.frame - 1;
    }

    const bool same = std::memcmp(last, values.data(), bytes) == 0;
    if (t.frame == f.frame) {
      // One owner with several places in one frame has no history to speak of.
      if (!same) t.shared = true;
    } else {
      const float step = same ? 0.0f : Difference(last, values.data(), n);
      const auto old_place = Place(last, layout), new_place = Place(values.data(), layout);
      const float walked =
          Length3(new_place[0] - old_place[0], new_place[1] - old_place[1], new_place[2] - old_place[2]);
      const bool weapon = IsWeaponKey(key);
      if (t.tick == f.tick) {
        if (weapon && !same) weapon_frames_changed.fetch_add(1, std::memory_order_relaxed);
        t.inside += step;
        t.inside_place += walked;
        ++t.inside_frames;
      } else {
        if (weapon) {
          weapon_ticks.fetch_add(1, std::memory_order_relaxed);
          if (!same) weapon_ticks_changed.fetch_add(1, std::memory_order_relaxed);
          if (walked > 0.004f) weapon_walked.fetch_add(1, std::memory_order_relaxed);
          if (t.inside > 1.0e-6f) weapon_inside.fetch_add(1, std::memory_order_relaxed);
        }
        // What moves in the frames between ticks as well is smooth already.
        // A soldier whose limbs move in every frame but who walks in ticks is not:
        // where it stands decides as long as it goes anywhere.
        const float frames = float(std::max(t.inside_frames, 1u));
        const float inside = t.inside / frames, inside_place = t.inside_place / frames;
        const bool live = walked > 0.004f ? walked < 2.5f * inside_place
                                          : inside > 1.0e-6f && step < 3.0f * inside;
        const bool was_live_now = t.live;
        if (live == t.was_live) t.live = live;
        t.was_live = live;
        if (weapon && !was_live_now && t.live) weapon_live_on.fetch_add(1, std::memory_order_relaxed);
        t.inside = t.inside_place = 0;
        t.inside_frames = 0;
        std::memcpy(previous, current, bytes);
        std::memcpy(current, values.data(), bytes);
        t.tick = f.tick;
        const auto from = Place(previous, layout), to = Place(current, layout);
        const std::array<float, 3> moved = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
        // A jump, unless it keeps the speed it had.
        if (Far(moved, {0, 0, 0}) && Far(moved, t.moved)) std::memcpy(previous, current, bytes);
        t.moved = moved;
      }
      if (!same) std::memcpy(last, values.data(), bytes);
      t.frame = f.frame;
    }
    if (t.shared) {
      ++left_alone;
      Note(key, 1);
      return false;
    }
    if (t.live && !always) {
      ++already_smooth;
      Note(key, 2);
      return false;
    }
    if (Far(Place(values.data(), layout), Place(current, layout))) {
      ++jumped;
      Note(key, 3);
      return false;
    }
    if (std::memcmp(previous, current, bytes) == 0 && std::memcmp(current, values.data(), bytes) == 0) {
      ++unchanged;
      Note(key, 4);
      return false;
    }

    const size_t stride = layout == Layout::kTransforms ? 16 : 12;
    for (size_t at = 0; at + stride <= n; at += stride) {
      BlendOne(previous + at, current + at, values.data() + at, f.alpha, layout, t.moved);
    }
    ++blended;
    Note(key, 5);
    return true;
  }

  // Since they were last read, for the log.
  std::atomic<uint32_t> blended{0}, already_smooth{0}, left_alone{0}, jumped{0}, unchanged{0};
  std::atomic<uint32_t> weapon_outcomes[6]{};
  std::atomic<uint32_t> weapon_frames_changed{0}, weapon_ticks{0}, weapon_ticks_changed{0},
      weapon_walked{0}, weapon_inside{0}, weapon_live_on{0};

 private:
  struct Track {
    std::vector<float> values;  // previous tick, current tick, last frame
    std::array<float, 3> moved{};
    uint32_t tick = 0, frame = 0, inside_frames = 0;
    float inside = 0, inside_place = 0;  // movement in the frames since the tick
    bool known = false, live = false, was_live = false, shared = false;

    float* Values(size_t which, size_t n) {
      if (values.size() != n * 3) {
        values.assign(n * 3, 0.0f);
        known = false;
      }
      return values.data() + which * n;
    }
  };
  struct Shard {
    std::mutex mutex;
    std::unordered_map<uint64_t, Track> tracks;
    uint32_t swept = 0;
  };

  static constexpr float kJump = 3.0f;  // meters in one tick

  static bool IsWeaponKey(uint64_t key) {
    const uint32_t kind = uint32_t(key >> 32) & 0xffu;
    return kind == 4 || kind == 5;
  }
  void Note(uint64_t key, int outcome) {
    if (IsWeaponKey(key)) weapon_outcomes[outcome].fetch_add(1, std::memory_order_relaxed);
  }

  static bool Far(const std::array<float, 3>& a, const std::array<float, 3>& b) {
    return !(Length3(a[0] - b[0], a[1] - b[1], a[2] - b[2]) <= kJump);
  }
  static std::array<float, 3> Place(const float* v, Layout layout) {
    if (layout == Layout::kTransforms) return {v[12], v[13], v[14]};
    return {v[3], v[7], v[11]};
  }
  static float Difference(const float* a, const float* b, size_t n) {
    float sum = 0;
    for (size_t i = 0; i < n; ++i) sum += std::abs(a[i] - b[i]);
    return sum / float(n);
  }

  static void BlendOne(const float* from, const float* to, float* out, float alpha, Layout layout,
                       const std::array<float, 3>& moved) {
    const size_t stride = layout == Layout::kTransforms ? 16 : 12;
    // Component c of an axis.
    auto at = [layout](size_t axis, size_t c) {
      return layout == Layout::kTransforms ? axis * 4 + c : c * 4 + axis;
    };
    std::array<float, 3> from_length, to_length;
    for (size_t axis = 0; axis < 3; ++axis) {
      from_length[axis] = Length3(from[at(axis, 0)], from[at(axis, 1)], from[at(axis, 2)]);
      to_length[axis] = Length3(to[at(axis, 0)], to[at(axis, 1)], to[at(axis, 2)]);
    }
    const auto a = Place(from, layout), b = Place(to, layout);
    // The game hides a part by making it nothing. It appears and disappears at
    // once, and so does a part that jumps while the rest stays.
    const bool hidden = from_length[0] + from_length[1] + from_length[2] < 1.0e-5f ||
                        to_length[0] + to_length[1] + to_length[2] < 1.0e-5f;
    if (hidden || (Far(a, b) && Far({b[0] - a[0], b[1] - a[1], b[2] - a[2]}, moved))) {
      std::memcpy(out, to, stride * sizeof(float));
      return;
    }
    for (size_t i = 0; i < stride; ++i) out[i] = from[i] + (to[i] - from[i]) * alpha;
    if (layout == Layout::kSkin) return;
    // A wheel or a rotor turns far in one tick: keep its size.
    for (size_t axis = 0; axis < 3; ++axis) {
      const float length = Length3(out[at(axis, 0)], out[at(axis, 1)], out[at(axis, 2)]);
      const float target = from_length[axis] + (to_length[axis] - from_length[axis]) * alpha;
      if (length >= 0.985f * target) continue;
      if (length < 0.2f * target) {
        // Half a turn: there is no way between.
        for (size_t x = 0; x < 3; ++x) {
          for (size_t c = 0; c < 3; ++c) out[at(x, c)] = to[at(x, c)];
        }
        return;
      }
      for (size_t c = 0; c < 3; ++c) out[at(axis, c)] *= target / length;
    }
  }

  std::array<Shard, 64> shards_;
};

}  // namespace bfbc2
