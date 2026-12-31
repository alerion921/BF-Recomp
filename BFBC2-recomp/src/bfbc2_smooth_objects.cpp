// Compiled into Game and GameDlc. A match simulates 30 ticks a second, so
// soldiers, bots, vehicles, the first-person weapon and the effects on them stay
// put for several frames and then jump. These hooks sit where the renderer has
// just copied an object's place or bones into what it will draw, and replace the
// copy with the place between the last two ticks. Nothing is written back: the
// simulation, the network, hits and the bots see what they always saw.
//
// bfbc2_smooth_view.cpp does the same for the camera, with the same fraction, so
// a vehicle and the camera inside it move together.
#include "bfbc2_recomp_init.h"

#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <mutex>
#include <span>
#include <unordered_map>
#include <vector>

#include "bfbc2_tick_frame.h"
#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging/log_category.h>
#include <rex/types.h>

// The game's function that gives an effect its place: effects, number, transform.
// CMakeLists.txt names it, because the two modules have it at different addresses.
#define BFBC2_JOIN2(a, b) a##b
#define BFBC2_JOIN(a, b) BFBC2_JOIN2(a, b)
#define BFBC2_SET_EFFECT BFBC2_JOIN(sub_, BFBC2_SET_EFFECT_TRANSFORM)

namespace {

using bfbc2::BlendStore;
using bfbc2::Matrix;
using Layout = bfbc2::BlendStore::Layout;

BlendStore g_objects, g_effects;
std::atomic<uint32_t> g_weapons{0}, g_effects_moved{0}, g_unreachable{0};
std::atomic<uint32_t> g_fp_calls{0}, g_fp_no_cam{0}, g_fp_own_view{0}, g_fp_blended{0};
std::atomic<uint32_t> g_fp_delta[6];  // camera.frame - f.frame, -2..2, other in 5
std::atomic<uint32_t> g_place_calls{0}, g_attach_calls{0}, g_attach_blended{0};
std::atomic<uint32_t> g_move_calls{0}, g_move_iter{0}, g_move_other{0}, g_move_age1{0}, g_move_old{0},
    g_move_replay{0};

// What a remembered place belongs to.
enum Kind : uint64_t {
  kObject = 1, kSkin, kSecondSkin, kWeapon, kSecondWeapon, kParts, kTracks, kBones,
  kAttachedEffect, kEffect,
};
// Passes may draw one object at several levels of detail, each with a number of
// bones of its own.
uint64_t Key(Kind kind, uint32_t owner, uint32_t count) {
  return uint64_t(owner) | uint64_t(kind) << 32 | uint64_t(count & 0xffff) << 40;
}

// The game's numbers, in place. Draw data lies in ordinary title memory.
std::byte* Writable(uint32_t address, uint32_t size) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || !address || (address & 3)) return nullptr;
  auto span = memory->GetWritableSpan(address, size);
  if (!span) {
    ++g_unreachable;
    return nullptr;
  }
  return span->data();
}

uint32_t Word(uint32_t address) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory) return 0;
  const auto value = memory->Load<rex::be_u32>(address);
  return value ? static_cast<uint32_t>(*value) : 0;
}

void Read(const std::byte* from, std::span<float> to) {
  for (size_t i = 0; i < to.size(); ++i) {
    uint32_t bits;
    std::memcpy(&bits, from + i * 4, 4);
    to[i] = std::bit_cast<float>(__builtin_bswap32(bits));
  }
}

void Write(std::byte* to, std::span<const float> from) {
  for (size_t i = 0; i < from.size(); ++i) {
    const uint32_t bits = __builtin_bswap32(std::bit_cast<uint32_t>(from[i]));
    std::memcpy(to + i * 4, &bits, 4);
  }
}

constexpr uint32_t kMostBones = 1024;

std::vector<float>& Scratch(size_t size) {
  static thread_local std::vector<float> values;
  values.resize(size);
  return values;
}

void BlendTransform(uint32_t owner, uint32_t address) {
  const auto f = bfbc2::CurrentTickFrame();
  if (!f.objects || !owner) return;
  auto* data = Writable(address, 64);
  if (!data) return;
  static bfbc2::StillThings still;
  bfbc2::StillThings::Raw stood;
  const auto found = still.Look(owner, f, data, stood);
  if (found == bfbc2::StillThings::Found::kStill) return;
  Matrix values, before;
  Read(data, values);
  const bool starts = found == bfbc2::StillThings::Found::kStartsToMove;
  if (starts) Read(stood.data(), before);
  if (g_objects.Blend(Key(kObject, owner, 0), f, values, Layout::kTransforms, false, starts ? before.data() : nullptr))
    Write(data, values);
}

// Bones as the shaders take them: three rows of four, in the world.
void BlendBones(Kind kind, uint32_t owner, uint32_t address, uint32_t count, Layout layout) {
  const auto f = bfbc2::CurrentTickFrame();
  if (!f.objects || !owner || !count || count > kMostBones) return;
  auto* data = Writable(address, count * 48);
  if (!data) return;
  auto& values = Scratch(size_t(count) * 12);
  Read(data, values);
  if (g_objects.Blend(Key(kind, owner, count), f, values, layout)) Write(data, values);
}

// The first-person weapon and arms hang on the camera. Their own motion (sway,
// recoil, reloading) is what is left when the camera's is taken away.
//
// Which camera, though: the game turns its own camera between ticks while the
// mouse moves, and places the weapon in front of the camera of this frame, of
// the frame before or of the tick, depending on where in the frame it reads it.
// Taken off the wrong one, the weapon swims with every turn and snaps back with
// every tick. The right one is the one in whose view the weapon keeps the
// stillest; the picker finds it while the camera moves, once for all weapons.
constexpr size_t kWeaponCameras = bfbc2::CameraPicker::kCandidates;
constexpr const char* kWeaponCameraNames[kWeaponCameras] = {
    "the game's camera of this frame", "the game's camera of the frame before", "the game's camera at the tick",
    "the shown view of this frame", "the shown view of the frame before"};

struct WeaponTrack {
  uint32_t frame = 0;
  std::array<std::vector<float>, kWeaponCameras> places;  // bone places in each view, last frame
  std::vector<float> local;  // unblended pose, before camera placement
  std::vector<float> written;                             // what was written in that frame
};
std::mutex g_weapon_mutex;
std::unordered_map<uint64_t, WeaponTrack> g_weapon_tracks;
bfbc2::CameraPicker g_weapon_picker;
std::array<std::atomic<uint32_t>, kWeaponCameras> g_weapon_camera{};

// The weapon is drawn through the shown view (Bfbc2WeaponView), in the place
// between the last two ticks that it had in front of its own camera. Its own
// motion is taken from the ticks even where it also changes between them: a
// part of it (the sway when turning) changes with the ticks only.
bool BlendWeapon(Kind kind, uint32_t owner, uint32_t address, uint32_t count, const bfbc2::CameraFrame& now,
                 const bfbc2::CameraFrame& before) {
  const auto f = bfbc2::CurrentTickFrame();
  if (!count || count > kMostBones) return false;
  auto* data = Writable(address, count * 48);
  if (!data) return false;
  auto& values = Scratch(size_t(count) * 12);
  Read(data, values);
  const size_t bytes = values.size() * sizeof(float);
  // Bones that the game hides are nothing, and have to stay that.
  auto hidden = [&values](size_t bone) {
    for (size_t i = 0; i < 12; ++i) {
      if (values[bone * 12 + i] != 0.0f) return false;
    }
    return true;
  };

  const uint64_t key = Key(kind, owner, count);
  std::lock_guard lock(g_weapon_mutex);
  if (g_weapon_tracks.size() > 32) {
    std::erase_if(g_weapon_tracks, [&f](const auto& entry) { return f.frame - entry.second.frame > 600; });
  }
  WeaponTrack& w = g_weapon_tracks[key];
  // A render pass can reuse our output without a new animation update.
  // Never treat that already transformed palette as new world-space input.
  const bool repeated = w.written.size() == values.size() &&
                        std::memcmp(w.written.data(), values.data(), bytes) == 0;
  if (repeated && w.frame == f.frame) return false;
  const bool continuous = w.frame + 1 == f.frame && w.local.size() == values.size();
  const std::array<const Matrix*, kWeaponCameras> cameras = {&now.raw, &before.raw, &now.tick_raw, &now.shown,
                                                             &before.shown};
  if (!repeated && w.frame != f.frame) {
    const bool next = w.frame + 1 == f.frame;
    std::array<float, kWeaponCameras> moved;
    moved.fill(std::numeric_limits<float>::quiet_NaN());
    for (size_t k = 0; k < kWeaponCameras; ++k) {
      std::vector<float> places(size_t(count) * 3, std::numeric_limits<float>::quiet_NaN());
      for (size_t bone = 0; bone < count; ++bone) {
        if (hidden(bone)) continue;
        const auto p = bfbc2::ViewPlace(*cameras[k], &values[bone * 12]);
        std::copy(p.begin(), p.end(), places.begin() + bone * 3);
      }
      std::vector<float>& last = w.places[k];
      if (next && last.size() == places.size()) {
        float sum = 0;
        size_t n = 0;
        for (size_t bone = 0; bone < count; ++bone) {
          const float* a = &last[bone * 3];
          const float* b = &places[bone * 3];
          if (std::isnan(a[0]) || std::isnan(b[0])) continue;
          sum += bfbc2::Length3(b[0] - a[0], b[1] - a[1], b[2] - a[2]);
          ++n;
        }
        if (n) moved[k] = sum / float(n);
      }
      last.swap(places);
    }
    // Once per frame for all weapons: the first one of the frame decides.
    static uint32_t picked = 0;
    if (next && picked != f.frame) {
      picked = f.frame;
      const size_t was = g_weapon_picker.chosen();
      const size_t chosen = g_weapon_picker.Update(moved);
      if (chosen != was) {
        REXLOG_INFO("[SmoothObjects] the first-person weapon hangs on {} (scores {:.3f} {:.3f} {:.3f} {:.3f} {:.3f})",
                    kWeaponCameraNames[chosen], g_weapon_picker.score(0), g_weapon_picker.score(1),
                    g_weapon_picker.score(2), g_weapon_picker.score(3), g_weapon_picker.score(4));
      }
    }
  }
  w.frame = f.frame;

  const size_t chosen = g_weapon_picker.chosen();
  ++g_weapon_camera[chosen];
  if (repeated && continuous) {
    values = w.local;
  } else {
    size_t visible = 0, near = 0;
    for (size_t bone = 0; bone < count; ++bone) {
      if (hidden(bone)) continue;
      ++visible;
      float* v = &values[bone * 12];
      bfbc2::BoneToView(*cameras[chosen], v);
      if (bfbc2::Length3(v[3], v[7], v[11]) < 3.f) ++near;
    }
    const bool finite = std::all_of(values.begin(), values.end(), [](float v) { return std::isfinite(v); });
    // Preserve intentional hidden meshes. A complete first-person rig many
    // metres away from the eye is a stale pose, e.g. after a camera cut.
    if (!finite || (visible && !near)) {
      static unsigned reports = 0;
      if (reports++ < 12)
        REXLOG_WARN("[SmoothObjects] invalid first-person pose owner={} bones={} finite={} previous={}",
                    owner, count, finite, continuous);
      if (!continuous) {
        w.local.clear();
        w.written.clear();
        return false;
      }
      for (size_t i = 0; i < count; ++i) {
        if (!hidden(i)) std::copy_n(w.local.data() + i * 12, 12, values.data() + i * 12);
      }
    } else {
      w.local = values;
    }
  }
  const bool blended = g_objects.Blend(key, f, values, Layout::kSkin, /*always=*/true);
  if (!std::all_of(values.begin(), values.end(), [](float v) { return std::isfinite(v); }))
    values = w.local;
  for (size_t bone = 0; bone < count; ++bone) {
    if (!hidden(bone)) bfbc2::BoneFromView(now.shown, &values[bone * 12]);
  }
  Write(data, values);
  w.written.assign(values.begin(), values.end());
  if (blended) ++g_weapons;
  return blended;
}

// ---- Effects ----

// An effect that the simulation placed, such as a muzzle flash or a vehicle's
// dust. The game does not move it again before the next tick.
struct PlacedEffect {
  uint32_t effects = 0, tick = 0;
  Matrix raw{};
};
// An effect close to the player's camera, which may be on the weapon.
struct NearEffect {
  Matrix in_view{};
  std::array<float, 3> world{}, camera{};
  uint32_t tick = 0;
  bool on_weapon = true;
};

// Effects are placed and updated on the client thread. The lock is for safety.
std::mutex g_placed_mutex;
std::unordered_map<uint32_t, PlacedEffect> g_placed;
std::unordered_map<uint64_t, NearEffect> g_near;
thread_local bool t_own_call = false;

std::array<float, 3> PlaceOf(const Matrix& m) { return {m[12], m[13], m[14]}; }
float Distance(const std::array<float, 3>& a, const std::array<float, 3>& b) {
  return bfbc2::Length3(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
}

// On foot, what hangs on the weapon has to turn with the shown view as well.
bool BlendNear(uint64_t key, const bfbc2::TickFrame& f, Matrix& m) {
  bfbc2::CameraFrame camera;
  if (!bfbc2::LatestCamera(f, camera) || !camera.on_foot) return false;
  // The camera that the weapon hangs on (BlendWeapon).
  {
    const bfbc2::CameraFrame before = bfbc2::PreviousCamera(camera);
    const std::array<const Matrix*, kWeaponCameras> cameras = {&camera.raw, &before.raw, &camera.tick_raw,
                                                               &camera.shown, &before.shown};
    std::lock_guard lock(g_weapon_mutex);
    camera.raw = *cameras[g_weapon_picker.chosen()];
  }
  constexpr float kReach = 1.5f;
  if (!(Distance(PlaceOf(m), PlaceOf(camera.raw)) < kReach)) return false;
  auto [entry, added] = g_near.try_emplace(key);
  NearEffect& e = entry->second;
  // This frame's camera comes after the effects. In the first frame of a tick
  // the effect has moved already and the known camera has not.
  if (camera.tick == f.tick) {
    const Matrix in_view = bfbc2::ToView(camera.raw, m);
    if (e.tick != camera.tick) {
      if (!added) {
        const float camera_moved = Distance(PlaceOf(camera.raw), e.camera);
        const float world = Distance(PlaceOf(m), e.world);
        const float view = Distance(PlaceOf(in_view), PlaceOf(e.in_view));
        if (world > 0.005f) e.on_weapon = view < 0.5f * world;
        else if (camera_moved > 0.02f || view > 0.02f) e.on_weapon = false;
      }
      e.world = PlaceOf(m);
      e.camera = PlaceOf(camera.raw);
      e.tick = camera.tick;
    }
    e.in_view = in_view;
  } else if (added) {
    e.in_view = bfbc2::ToView(camera.raw, m);
    e.world = PlaceOf(m);
    e.camera = PlaceOf(camera.raw);
    e.tick = camera.tick;
  }
  if (!e.on_weapon) return false;
  m = bfbc2::FromView(camera.shown, e.in_view);
  return true;
}

bool BlendEffect(uint64_t key, const bfbc2::TickFrame& f, Matrix& m) {
  Matrix world = m;
  const bool blended = g_effects.Blend(key, f, world, Layout::kTransforms);
  if (BlendNear(key, f, m)) return true;
  if (blended) m = world;
  return blended;
}

}  // namespace

void bfbc2::ReportObjects(double seconds, uint32_t frames) {
  if (!frames) return;
  auto per_frame = [frames](std::atomic<uint32_t>& count) { return double(count.exchange(0)) / frames; };
  const double blended = per_frame(g_objects.blended), smooth = per_frame(g_objects.already_smooth),
               alone = per_frame(g_objects.left_alone), weapons = per_frame(g_weapons),
               effects = per_frame(g_effects_moved);
  const double jumped = per_frame(g_objects.jumped), unchanged = per_frame(g_objects.unchanged);
  const double e_blended = per_frame(g_effects.blended), e_smooth = per_frame(g_effects.already_smooth),
               e_alone = per_frame(g_effects.left_alone), e_jumped = per_frame(g_effects.jumped),
               e_unchanged = per_frame(g_effects.unchanged);
  g_objects.blended = g_objects.already_smooth = g_objects.left_alone = g_objects.jumped =
      g_objects.unchanged = 0;
  g_effects.blended = g_effects.already_smooth = g_effects.left_alone = 0;
  g_effects.jumped = g_effects.unchanged = 0;
  const double w_restart = per_frame(g_objects.weapon_outcomes[0]);
  const double w_shared = per_frame(g_objects.weapon_outcomes[1]);
  const double w_live = per_frame(g_objects.weapon_outcomes[2]);
  const double w_far = per_frame(g_objects.weapon_outcomes[3]);
  const double w_unchanged = per_frame(g_objects.weapon_outcomes[4]);
  const double w_blended = per_frame(g_objects.weapon_outcomes[5]);
  const double w_frame_changed = per_frame(g_objects.weapon_frames_changed);
  const double w_ticks = per_frame(g_objects.weapon_ticks);
  const double w_ticks_changed = per_frame(g_objects.weapon_ticks_changed);
  const double w_walked = per_frame(g_objects.weapon_walked);
  const double w_inside = per_frame(g_objects.weapon_inside);
  const double w_live_on = per_frame(g_objects.weapon_live_on);
  REXLOG_INFO("[SmoothObjects] {:.0f} s, per frame: {:.1f} moved between ticks ({:.1f} of the weapon), "
              "{:.1f} already smooth, {:.1f} left alone, {:.1f} jumped, {:.1f} unchanged, {:.1f} effects, {} unreachable",
              seconds, blended, weapons, smooth, alone, jumped, unchanged, effects, g_unreachable.exchange(0));
  REXLOG_INFO("[SmoothObjects] weapon outcomes per frame: restart {:.1f}, shared {:.1f}, live {:.1f}, far {:.1f}, "
              "unchanged {:.1f}, blended {:.1f}; ticks {:.1f} (changed {:.1f}, walked {:.1f}, inside {:.1f}, "
              "live_on {:.1f}), frames_changed {:.1f}",
              w_restart, w_shared, w_live, w_far, w_unchanged, w_blended, w_ticks, w_ticks_changed, w_walked,
              w_inside, w_live_on, w_frame_changed);
  REXLOG_INFO("[SmoothObjects] weapon placed per frame off the game's camera now / before / at tick, "
              "the shown view now / before: {:.2f} / {:.2f} / {:.2f} / {:.2f} / {:.2f}",
              per_frame(g_weapon_camera[0]), per_frame(g_weapon_camera[1]), per_frame(g_weapon_camera[2]),
              per_frame(g_weapon_camera[3]), per_frame(g_weapon_camera[4]));
  REXLOG_INFO("[SmoothObjects] effect outcomes per frame: blended {:.1f}, already smooth {:.1f}, left alone {:.1f}, "
              "jumped {:.1f}, unchanged {:.1f}",
              e_blended, e_smooth, e_alone, e_jumped, e_unchanged);
  REXLOG_INFO("[SmoothObjects] calls per frame: fp={} (no cam {}, owned view {}, blended {}; delta -2:{} -1:{} 0:{} +1:{} +2:{} other:{}), "
              "place={} attached={} (moved {}), move={} (iter {}, other container {}, age1 {}, old {}, replayed {})",
              per_frame(g_fp_calls), per_frame(g_fp_no_cam), per_frame(g_fp_own_view), per_frame(g_fp_blended),
              per_frame(g_fp_delta[0]), per_frame(g_fp_delta[1]), per_frame(g_fp_delta[2]),
              per_frame(g_fp_delta[3]), per_frame(g_fp_delta[4]), per_frame(g_fp_delta[5]),
              per_frame(g_place_calls), per_frame(g_attach_calls), per_frame(g_attach_blended),
              per_frame(g_move_calls), per_frame(g_move_iter), per_frame(g_move_other),
              per_frame(g_move_age1), per_frame(g_move_old), per_frame(g_move_replay));
}

// r3: the object. r4: 64 past the world transform in its draw data.
void Bfbc2SmoothObject(PPCRegister& object, PPCRegister& after_transform) {
  BlendTransform(object.u32, after_transform.u32 - 64);
}

// The same, with the draw data itself.
void Bfbc2SmoothItem(PPCRegister& object, PPCRegister& item) { BlendTransform(object.u32, item.u32); }

// r31: draw data of a soldier, a weapon or another animated model. r28: the object.
// Layout (sub_82CB43A0): +128 and +132 the same bones twice, for different
// passes, +136 their number, +176 a second skin, +180 and +184 its bones and
// their number, +196 field of view or -1, +204 first person.
void Bfbc2SmoothSkinned(PPCRegister& item, PPCRegister& object) {
  const auto f = bfbc2::CurrentTickFrame();
  if (!f.objects || !object.u32) return;
  auto* data = Writable(item.u32, 208);
  if (!data) return;
  auto word = [data](size_t offset) {
    uint32_t bits;
    std::memcpy(&bits, data + offset, 4);
    return __builtin_bswap32(bits);
  };
  const uint32_t bones = word(128), copy = word(132), count = word(136);
  const uint32_t second = word(176) ? word(180) : 0, second_count = second ? word(184) : 0;
  bfbc2::CameraFrame camera;
  if (static_cast<uint8_t>(data[204])) {
    ++g_fp_calls;
    if (!bfbc2::LatestCamera(f, camera)) {
      ++g_fp_no_cam;
      return;
    }
    const int32_t delta = int32_t(f.frame - camera.frame);
    ++g_fp_delta[delta >= -2 && delta <= 2 ? delta + 2 : 5];
    if (camera.frame != f.frame) return;
    if (std::bit_cast<float>(word(196)) != -1.0f) ++g_fp_own_view;
    const bfbc2::CameraFrame before = bfbc2::PreviousCamera(camera);
    if (BlendWeapon(kWeapon, object.u32, bones, count, camera, before)) ++g_fp_blended;
    if (BlendWeapon(kSecondWeapon, object.u32, second, second_count, camera, before)) ++g_fp_blended;
  } else {
    BlendBones(kSkin, object.u32, bones, count, Layout::kSkin);
    BlendBones(kSecondSkin, object.u32, second, second_count, Layout::kSkin);
  }
  if (copy && copy != bones && count && count <= kMostBones) {
    auto* from = Writable(bones, count * 48);
    auto* to = Writable(copy, count * 48);
    if (from && to) std::memcpy(to, from, size_t(count) * 48);
  }
}

// The parts of a vehicle or another assembled object. r29: their bones, r30:
// how many, r28: the object. Objects without parts of their own also come by
// here. Then r5 and r7 do not hold the steps that the loop before this uses.
void Bfbc2SmoothParts(PPCRegister& bones, PPCRegister& count, PPCRegister& object, PPCRegister& r5,
                      PPCRegister& r7) {
  if (r5.u32 != 48 || r7.u32 != 32) return;
  BlendBones(kParts, object.u32, bones.u32, count.u32 & 0xff, Layout::kParts);
}

// r30: draw data of a tank's track, +208 its links, +212 how many. r31: the track.
void Bfbc2SmoothTracks(PPCRegister& item, PPCRegister& object) {
  if (!bfbc2::CurrentTickFrame().objects) return;
  BlendBones(kTracks, object.u32, Word(item.u32 + 208), Word(item.u32 + 212), Layout::kParts);
}

// Draw data of a vehicle's bending part, +192 its bones, +196 how many. r21:
// the entry that points at the part.
void Bfbc2SmoothPartBones(PPCRegister& item, PPCRegister& entry) {
  if (!bfbc2::CurrentTickFrame().objects) return;
  BlendBones(kBones, Word(entry.u32), Word(item.u32 + 192), Word(item.u32 + 196), Layout::kSkin);
}

// Draw data of other animated objects, by where they keep their bones.
void Bfbc2SmoothBones160(PPCRegister& item, PPCRegister& entry) {
  if (!bfbc2::CurrentTickFrame().objects) return;
  BlendBones(kBones, Word(entry.u32), Word(item.u32 + 160), Word(item.u32 + 164), Layout::kSkin);
}
void Bfbc2SmoothBones208(PPCRegister& item, PPCRegister& object) {
  if (!bfbc2::CurrentTickFrame().objects) return;
  BlendBones(kBones, object.u32, Word(item.u32 + 208), Word(item.u32 + 212), Layout::kSkin);
}
void Bfbc2SmoothBones152(PPCRegister& item, PPCRegister& object) {
  if (!bfbc2::CurrentTickFrame().objects) return;
  BlendBones(kBones, object.u32, Word(item.u32 + 152), Word(item.u32 + 156), Layout::kSkin);
}

// Every frame, for each effect that is attached to an object. r5: the place it
// is about to be given, a copy. r30: the attachment.
void Bfbc2AttachedEffect(PPCRegister& transform, PPCRegister& attachment) {
  t_own_call = true;  // for the call that follows
  ++g_attach_calls;
  const auto f = bfbc2::CurrentTickFrame();
  if (!f.objects || f.tick_effects) return;
  auto* data = Writable(transform.u32, 64);
  if (!data) return;
  Matrix m;
  Read(data, m);
  if (!BlendEffect(Key(kAttachedEffect, attachment.u32, 0), f, m)) return;
  Write(data, m);
  ++g_effects_moved;
  ++g_attach_blended;
}

// An effect is given its place. r30: the effects, r4: its number, r5: the transform.
void Bfbc2PlaceEffect(PPCRegister& effects, PPCRegister& number, PPCRegister& transform) {
  if (t_own_call) {
    t_own_call = false;
    return;
  }
  ++g_place_calls;
  const auto f = bfbc2::CurrentTickFrame();
  if (!f.objects || f.tick_effects || !number.u32) return;
  auto* data = Writable(transform.u32, 64);
  if (!data) return;
  std::lock_guard lock(g_placed_mutex);
  PlacedEffect& e = g_placed[number.u32];
  e.effects = effects.u32;
  Read(data, e.raw);
  // The simulation runs before its frame is counted.
  e.tick = f.tick + 1;
}

// Once per frame, before the effects move on. r31: the world. Gives the effects
// that the last tick placed their place between the ticks.
void Bfbc2MoveEffects(PPCRegister& world, PPCContext& ctx) {
  ++g_move_calls;
  const auto f = bfbc2::CurrentTickFrame();
  std::lock_guard lock(g_placed_mutex);
  // Don't feed interpolated transforms back to a held manager. On the next
  // simulation tick the game supplies the new authoritative placements.
  if (!f.objects || f.tick_effects) {
    g_placed.clear();
    g_near.clear();
    return;
  }
  static uint32_t swept = 0;
  if (f.tick != swept) {
    swept = f.tick;
    std::erase_if(g_near, [&f](const auto& entry) { return f.tick - entry.second.tick > 4; });
  }
  if (g_placed.empty()) return;

  // Recompiled code takes the host address of guest address 0.
  auto* top = Writable(ctx.r1.u32 & ~3u, 4);
  if (!top) return;
  uint8_t* const base = reinterpret_cast<uint8_t*>(top) - (ctx.r1.u32 & ~3u);
  const uint32_t effects = Word(Word(world.u32 + 88) + 64);

  // Below the caller's frame: a frame with the transform in its middle.
  const uint32_t stack = (ctx.r1.u32 - 1024) & ~15u;
  const uint32_t place = stack + 512;
  for (auto entry = g_placed.begin(); entry != g_placed.end();) {
    ++g_move_iter;
    const uint32_t number = entry->first;
    const PlacedEffect& e = entry->second;
    // Placed by this tick, or by the one before and not again.
    const int32_t age = int32_t(f.tick - e.tick);
    if (e.effects != effects || age > 1 || age < -1) {
      if (e.effects != effects) ++g_move_other;
      else ++g_move_old;
      entry = g_placed.erase(entry);
      continue;
    }
    if (age == 1) ++g_move_age1;
    Matrix m = e.raw;
    const bool moved = age <= 0 && BlendEffect(Key(kEffect, number, 0), f, m);
    if (moved || age == 1) {
      auto* data = Writable(stack, 1024);
      if (!data) return;
      const uint32_t back = __builtin_bswap32(ctx.r1.u32);
      std::memcpy(data, &back, 4);
      Write(data + 512, m);
      PPCContext call = ctx;
      call.r1.u64 = stack;
      call.r3.u64 = effects;
      call.r4.u64 = number;
      call.r5.u64 = place;
      call.lr = 0;
      t_own_call = true;
      BFBC2_SET_EFFECT(call, base);
      t_own_call = false;
      if (moved) ++g_effects_moved;
      ++g_move_replay;
    }
    if (age == 1) entry = g_placed.erase(entry);
    else ++entry;
  }
}
