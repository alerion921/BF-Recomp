// Compiled into Game and GameDlc. Two hooks run once per client frame: after the
// simulation, and where the game hands the world camera to its renderer.
//
// A match (multiplayer, Onslaught), and the campaign since it runs the same way
// (Bfbc2CampaignSteps, bfbc2_frame_timing.cpp), simulates 30 ticks a second and
// leaves the camera where the last tick put it.
// Between ticks this moves the rendered view only: from the previous tick's
// place to the last one's. On foot it also turns by the mouse counts that the
// next tick will add to the aim. The game's own camera, aim and network state
// stay as they are. bfbc2_smooth_objects.cpp does the same for what is seen.
//
// The last tick also placed the first-person weapon in the world, in front of
// the camera it had then. Seen from the moved view it would jump back with every
// tick, so another hook draws it through the view that it was placed for.
#include "bfbc2_recomp_init.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <numbers>

#include "bfbc2_aim_motion.h"
#include "bfbc2_settings_access.h"
#include "bfbc2_tick_frame.h"
#ifdef BFBC2_TU6_EFFECTS
#include "bfbc2_game_ui.h"
#include "bfbc2_ui_bridge.h"
#endif
#include <rex/hid/input_system.h>
#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging/log_category.h>
#include <rex/types.h>

namespace {

using Clock = std::chrono::steady_clock;

// Rows of the guest's camera transform: right, up, backward, position.
using GuestMatrix = std::array<rex::be_f32, 16>;
using bfbc2::Matrix;

// The simulation's steps a second: the timer's own rate, 60 on a player's server that runs at it.
constexpr uint32_t kTimerRate = 0x2c;

struct Axis {
  // How far the camera turned for what the mouse fed, learned from the ticks:
  // +1 or -1 by the game's conventions when the camera follows the aim.
  double fed_moved = 0, fed_fed = 0;
  int samples = 0;

  void Learn(double moved, double fed) {
    if (std::abs(fed) < 0.001) return;
    fed_moved = 0.95 * fed_moved + moved * fed;
    fed_fed = 0.95 * fed_fed + fed * fed;
    samples = std::min(samples + 1, 1000);
  }
  // 0 until the camera is known to follow the mouse.
  double Sign() const {
    if (samples < 5 || fed_fed <= 0) return 0;
    const double gain = fed_moved / fed_fed;
    if (std::abs(gain) < 0.75 || std::abs(gain) > 1.33) return 0;
    return gain > 0 ? 1.0 : -1.0;
  }
};

struct State {
  bool valid = false;
  uint32_t camera = 0, updates = 0, tick = 0;
  // The last tick's camera, and where the way to it starts.
  Matrix last{}, start{};
  Axis yaw, pitch;
  double yaw_total = 0, pitch_total = 0;
  std::array<float, 3> moved{};
  Clock::time_point last_aim{};
};

double Yaw(const Matrix& m) { return std::atan2(m[8], m[10]); }
double Pitch(const Matrix& m) { return std::asin(std::clamp(double(m[9]), -1.0, 1.0)); }
double Wrap(double angle) { return std::remainder(angle, 2.0 * std::numbers::pi); }

// How much of the running tick has passed at this frame, 0 to 1. The timer
// counts whole ticks of its clock (sub_82D31D58), so this is what it cut off.
double TickFraction(rex::kernel::GuestMemory& memory) {
  auto number = [&memory](uint32_t address) -> double {
    const auto bits = memory.Load<rex::be_u64>(address);
    if (!bits) return 0;
    const uint64_t host = *bits;
    double value;
    std::memcpy(&value, &host, sizeof(value));
    return std::isfinite(value) ? value : 0;
  };
  const uint32_t game = bfbc2::g_client_game.load(std::memory_order_relaxed);
  if (!game) return 1;
  const auto timer = memory.Load<rex::be_u32>(game + 0xbc);
  if (!timer || !static_cast<uint32_t>(*timer)) return 1;
  const uint32_t base = *timer;
  const auto tick = memory.Load<rex::be_u32>(base + 0x30);
  if (!tick) return 1;
  const auto own_rate = memory.Load<rex::be_u32>(base + kTimerRate);
  const double rate = own_rate && static_cast<uint32_t>(*own_rate) == 60 ? 60.0 : 30.0;
  const double ticks = number(base + 24) * number(base + 96) * number(base + 104) * rate;
  const double passed = ticks - double(static_cast<uint32_t>(*tick));
  if (passed >= 0 && passed < 1) return passed;
  return std::clamp(number(base + 160) * rate, 0.0, 1.0);
}

void TurnYaw(Matrix& m, double angle) {
  const float c = float(std::cos(angle)), s = float(std::sin(angle));
  for (size_t row = 0; row < 12; row += 4) {
    const float x = m[row], z = m[row + 2];
    m[row] = x * c + z * s;
    m[row + 2] = z * c - x * s;
  }
}

void TurnPitch(Matrix& m, double angle) {
  const float c = float(std::cos(angle)), s = float(std::sin(angle));
  for (size_t i = 0; i < 3; ++i) {
    const float up = m[4 + i], back = m[8 + i];
    m[8 + i] = back * c + up * s;
    m[4 + i] = up * c - back * s;
  }
}

// The latest moved views with the game's own, newest at next - 1. The renderer
// may still be drawing an earlier frame, on another thread.
struct MovedView {
  Matrix shown{}, raw{};
};
std::mutex g_moved_mutex;
std::array<MovedView, 8> g_moved;
size_t g_moved_next = 0;

bool SameTransform(const Matrix& a, const Matrix& b) {
  for (size_t i = 0; i < 16; ++i) {
    if ((i & 3) == 3) continue;
    if (!(std::abs(a[i] - b[i]) <= (i < 12 ? 1.0e-6f : 1.0e-4f))) return false;
  }
  return true;
}

// The last frames. Render jobs read them on other threads.
std::array<bfbc2::TickFrame, 8> g_frames;
std::atomic<uint32_t> g_frame{0};
std::atomic<uint32_t> g_raw_same_tick{0}, g_raw_changed_same_tick{0}, g_raw_changed_new_tick{0};
std::array<bfbc2::CameraFrame, 8> g_cameras;
std::atomic<uint32_t> g_camera{0};

void Publish(const bfbc2::CameraFrame& camera) {
  const uint32_t next = g_camera.load(std::memory_order_relaxed) + 1;
  g_cameras[next % g_cameras.size()] = camera;
  g_camera.store(next, std::memory_order_release);
}

}  // namespace

bool bfbc2::Xm8PrototypeEquipped() {
#ifdef BFBC2_TU6_EFFECTS
  // Only GameDlc includes the HUD that identifies the equipped weapon.
  const auto* bridge = GameUiBridge();
  return bridge && bridge->xm8_prototype_equipped.load(std::memory_order_relaxed);
#else
  return false;
#endif
}

bool bfbc2::WeaponReloading() {
#ifdef BFBC2_TU6_EFFECTS
  const auto* bridge = GameUiBridge();
  return bridge && bridge->weapon_reloading.load(std::memory_order_relaxed);
#else
  return false;
#endif
}

bfbc2::TickFrame bfbc2::CurrentTickFrame() {
  return g_frames[g_frame.load(std::memory_order_acquire) % g_frames.size()];
}

bool bfbc2::LatestCamera(const TickFrame& frame, CameraFrame& camera) {
  const uint32_t index = g_camera.load(std::memory_order_acquire);
  if (!index) return false;
  camera = g_cameras[index % g_cameras.size()];
  return frame.frame - camera.frame <= 2;
}

bfbc2::CameraFrame bfbc2::PreviousCamera(const CameraFrame& camera) {
  for (const CameraFrame& before : g_cameras) {
    if (before.frame + 1 == camera.frame) return before;
  }
  return camera;
}

// Once per client frame, after the simulation and before anything is drawn.
// r26: 1 when the game simulates one step per frame: the campaign paused or loading, and the menu.
// r27: the ticks that a match has just simulated.
void Bfbc2ClientStep(PPCRegister& single_step, PPCRegister& ticks) {
  static double ticks_per_frame = 1;
  static bool filling = false;
  const uint32_t index = g_frame.load(std::memory_order_relaxed);
  bfbc2::TickFrame f = g_frames[index % g_frames.size()];
  const bool was_active = f.active;
  const bool match = !single_step.u32;
  const bool ticked = ticks.u32 != 0;

  ++f.frame;
  ticks_per_frame += 0.05 * ((ticked || !match ? 1.0 : 0.0) - ticks_per_frame);
  // Nothing to fill in with a tick in every frame, or almost.
  filling = match && ticks_per_frame < (filling ? 0.93 : 0.85);
  auto* memory = REX_GUEST_MEMORY();
#if defined(BFBC2_TU6_EFFECTS)
  f.simulated_ticks = match ? ticks.u32 : 0;
  f.tick_effects = filling && memory && bfbc2::ReadSetting<bool>("bfbc2.bfbc2_effects_tick", true);
#endif
  f.active = filling && memory && bfbc2::ReadSetting<bool>("bfbc2.bfbc2_smooth_match_camera", true);
  f.objects = f.active && bfbc2::ReadSetting<bool>("bfbc2.bfbc2_smooth_match_objects", true);
  if (ticked || !match) ++f.tick;
  // What was remembered before a pause is too old.
  if (f.active && !was_active) f.tick += 2;
  f.alpha = f.active ? float(TickFraction(*memory)) : 1.0f;
  g_frames[(index + 1) % g_frames.size()] = f;
  g_frame.store(index + 1, std::memory_order_release);

  static Clock::time_point start{};
  static uint32_t first = 0;
  const auto now = Clock::now();
  if (!f.active) {
    start = {};
  } else if (start == Clock::time_point{}) {
    start = now;
    first = f.frame;
    REXLOG_INFO("[SmoothView] filling in the frames between ticks, objects {}", f.objects ? "too" : "not");
  } else if (const double seconds = std::chrono::duration<double>(now - start).count(); seconds >= 10.0) {
    bfbc2::ReportObjects(seconds, f.frame - first);
    start = now;
    first = f.frame;
  }
}

// r3: the renderer's view being filled, at sp+160. r4: the camera transform it
// is about to be given. r29: the active camera.
void Bfbc2SmoothView(PPCRegister& view, PPCRegister& transform, PPCRegister& camera) {
  static State s;
  auto* memory = REX_GUEST_MEMORY();
  const bfbc2::TickFrame f = bfbc2::CurrentTickFrame();
  if (!memory || !f.active) {
    s.valid = false;
    return;
  }
  const auto guest = memory->Load<GuestMatrix>(transform.u32);
  if (!guest) return;
  Matrix raw;
  for (size_t i = 0; i < raw.size(); ++i) {
    raw[i] = (*guest)[i];
    if ((i & 3) != 3 && !std::isfinite(raw[i])) return;
  }

  auto& aim = bfbc2::g_aim_motion;
  const uint32_t updates = aim.updates.load(std::memory_order_acquire);
  const auto now = Clock::now();
  if (!s.valid || s.camera != camera.u32) {
    // Another camera: what was learned of the mouse still holds.
    s.valid = true;
    s.camera = camera.u32;
    s.updates = updates;
    s.tick = f.tick;
    s.last = s.start = raw;
    s.yaw_total = aim.yaw_total.load(std::memory_order_relaxed);
    s.pitch_total = aim.pitch_total.load(std::memory_order_relaxed);
    s.moved = {};
    s.last_aim = {};
    Publish({f.frame, f.tick, false, raw, raw, raw});
    return;
  }

  // The soldier's aim moves with the ticks on foot only. In a vehicle, at a
  // mounted weapon or dead there is none, and the camera is all there is.
  if (updates != s.updates) {
    s.updates = updates;
    s.last_aim = now;
  }
  const bool on_foot = s.last_aim != Clock::time_point{} && now - s.last_aim < std::chrono::milliseconds(100);

  if (f.tick == s.tick) {
    if (SameTransform(raw, s.last)) g_raw_same_tick.fetch_add(1, std::memory_order_relaxed);
    else g_raw_changed_same_tick.fetch_add(1, std::memory_order_relaxed);
  } else if (!SameTransform(raw, s.last)) {
    g_raw_changed_new_tick.fetch_add(1, std::memory_order_relaxed);
  }
  static uint32_t raw_logged = 0;
  if (++raw_logged % 2000 == 0) {
    REXLOG_INFO("[SmoothView] raw per 2000 frames: same within tick {}, changed within tick {}, changed at tick {}",
                g_raw_same_tick.exchange(0), g_raw_changed_same_tick.exchange(0),
                g_raw_changed_new_tick.exchange(0));
  }
  if (f.tick != s.tick) {
    s.tick = f.tick;
    const double yaw_total = aim.yaw_total.load(std::memory_order_relaxed);
    const double pitch_total = aim.pitch_total.load(std::memory_order_relaxed);
    const double fed_yaw = yaw_total - s.yaw_total, fed_pitch = pitch_total - s.pitch_total;
    s.yaw_total = yaw_total;
    s.pitch_total = pitch_total;

    std::array<float, 3> moved;
    for (size_t i = 0; i < 3; ++i) moved[i] = raw[12 + i] - s.last[12 + i];
    const float distance = bfbc2::Length3(moved[0], moved[1], moved[2]);
    const float change = bfbc2::Length3(moved[0] - s.moved[0], moved[1] - s.moved[1], moved[2] - s.moved[2]);
    s.moved = moved;
    double trace = 0;
    for (size_t i = 0; i < 12; ++i) {
      if ((i & 3) != 3) trace += double(raw[i]) * double(s.last[i]);
    }
    // A cut or a respawn is shown at once. A jet moves as far in a tick, but it
    // did so in the tick before as well. 1.07 is a turn of 1.5 radians.
    const bool cut = (distance > 3.0f && change > 3.0f) || trace < 1.07;
    s.start = cut ? raw : s.last;
    if (!cut) {
      // Recoil is part of the game's camera turn. Feeding it into the
      // mouse calibration can switch prediction off mid-burst, especially
      // while the player pulls down to compensate.
      if (!on_foot || !aim.firing.load(std::memory_order_relaxed)) {
        s.yaw.Learn(Wrap(Yaw(raw) - Yaw(s.last)), fed_yaw);
        s.pitch.Learn(Pitch(raw) - Pitch(s.last), fed_pitch);
      }
      // The mouse's part was already shown before the tick.
      TurnPitch(s.start, s.pitch.Sign() * fed_pitch);
      TurnYaw(s.start, s.yaw.Sign() * fed_yaw);
    }
    s.last = raw;

    static int logged = 0;
    static double logged_yaw = 0;
    if (logged < 4 && s.yaw.Sign() != logged_yaw) {
      ++logged;
      logged_yaw = s.yaw.Sign();
      REXLOG_INFO("[SmoothView] the camera {} the mouse between ticks (yaw {:+.0f}, pitch {:+.0f})",
                  logged_yaw != 0 ? "follows" : "does not follow", logged_yaw, s.pitch.Sign());
    }
    static bool logged_vehicle = false;
    if (!logged_vehicle && !on_foot && !cut && distance > 0.05f) {
      logged_vehicle = true;
      REXLOG_INFO("[SmoothView] smoothing a camera that is not the soldier's own");
    }
  }

  Matrix shown;
  for (size_t i = 0; i < shown.size(); ++i) shown[i] = s.start[i] + (s.last[i] - s.start[i]) * f.alpha;
  bfbc2::Orthonormalize(shown);

  auto* input = REX_INPUT();
  if (on_foot && input) {
    const auto motion = input->PeekMotion();
    const double yaw = s.yaw.Sign() *
        std::clamp(motion.dx * aim.yaw_scale.load(std::memory_order_relaxed), -1.0, 1.0);
    double pitch = s.pitch.Sign() *
        std::clamp(motion.dy * aim.pitch_scale.load(std::memory_order_relaxed), -1.0, 1.0);
    // Not over the top.
    const double current = Pitch(shown);
    constexpr double kSteepest = 1.5;
    if (std::abs(current) < kSteepest) pitch = std::clamp(current + pitch, -kSteepest, kSteepest) - current;
    else pitch = 0;
    if (std::isfinite(yaw) && std::isfinite(pitch)) {
      TurnPitch(shown, pitch);
      TurnYaw(shown, yaw);
    }
  }

  if (on_foot && aim.firing.load(std::memory_order_relaxed)) {
    static thread_local uint32_t last_report = 0;
    if (f.tick - last_report >= 10) {
      last_report = f.tick;
      REXLOG_INFO("[SmoothView] firing tick={} fov={:.1f} pitch radians raw={:.5f} start={:.5f} shown={:.5f} alpha={:.3f}",
                  f.tick, aim.game_fov.load(std::memory_order_relaxed), Pitch(raw), Pitch(s.start), Pitch(shown), f.alpha);
    }
  }

  // sp+96 to sp+159 is free in this branch of the function: only its other
  // branch, without a camera, builds an argument there.
  const uint32_t scratch = view.u32 - 64;
  GuestMatrix out;
  for (size_t i = 0; i < out.size(); ++i) out[i] = shown[i];
  if (!memory->Store(scratch, out)) return;
  transform.u64 = scratch;
  Publish({f.frame, f.tick, on_foot, raw, shown, s.last});

  std::lock_guard lock(g_moved_mutex);
  g_moved[g_moved_next % g_moved.size()] = {shown, raw};
  ++g_moved_next;
}

// r3: a copy of the view that the first-person weapon is about to be drawn
// with. The game changes its field of view next and then recalculates it.
// Layout (sub_833ABEB0, sub_833AE578, sub_833B1E80): +0 what to recalculate,
// +80 camera transform, +544 world to view.
//
// With the objects smoothed, the weapon's bones are placed for the shown view
// (bfbc2_smooth_objects.cpp), so it is drawn through that one, whichever of the
// two the game copied. Without, they are where the game put them, in front of
// its own camera, and it is drawn through that.
double Bfbc2SmoothFov(int slot, double value);  // bfbc2_fov.cpp

// f1: the weapon's field of view in radians, about to be given to the view. Aiming in narrows it once a tick: it is
// blended between ticks (bfbc2_fov.cpp), or the weapon zooms in steps.
void Bfbc2WeaponView(PPCRegister& view, PPCRegister& fov) {
  if (fov.f64 > 0.0 && fov.f64 < 3.2) fov.f64 = Bfbc2SmoothFov(2, fov.f64);
  auto* memory = REX_GUEST_MEMORY();
  if (!memory) return;
  const auto guest = memory->Load<GuestMatrix>(view.u32 + 80);
  const auto flags = memory->Load<rex::be_u32>(view.u32);
  if (!guest || !flags) return;
  Matrix current, target;
  for (size_t i = 0; i < current.size(); ++i) current[i] = (*guest)[i];
  const bool to_shown = bfbc2::CurrentTickFrame().objects;
  {
    std::lock_guard lock(g_moved_mutex);
    const size_t count = std::min(g_moved_next, g_moved.size());
    bool found = false;
    for (size_t i = 1; i <= count && !found; ++i) {
      const MovedView& entry = g_moved[(g_moved_next - i) % g_moved.size()];
      const Matrix& want = to_shown ? entry.shown : entry.raw;
      const Matrix& have = to_shown ? entry.raw : entry.shown;
      if (SameTransform(want, current)) return;  // drawn through the right one already
      if (SameTransform(have, current)) {
        target = want;
        found = true;
      }
    }
    if (!found) {
      // Aiming down sights: the game builds the weapon's view from its camera plus a small offset (the sights'),
      // so it is neither view exactly. Drawn through it, the weapon (whose bones are placed for the shown view,
      // bfbc2_smooth_objects.cpp) moved by the difference of the two cameras, which changes every frame between
      // ticks: it flickered while zoomed. The offset is kept and put on the shown view of the frame whose camera
      // it is closest to (its own: the sights turn with the camera). Not near any: a view that is neither.
      float best = 0.5f;
      for (size_t i = 1; i <= count; ++i) {
        const MovedView& entry = g_moved[(g_moved_next - i) % g_moved.size()];
        const Matrix& want = to_shown ? entry.shown : entry.raw;
        const Matrix& have = to_shown ? entry.raw : entry.shown;
        const Matrix offset = bfbc2::ToView(have, current);
        const float turn = 3.0f - (offset[0] + offset[5] + offset[10]);  // 0 when the axes agree
        const float distance = bfbc2::Length3(offset[12], offset[13], offset[14]);
        if (!(turn < 0.05f && distance < 1.0f)) continue;
        const float score = turn + distance;
        if (score < best) {
          best = score;
          target = bfbc2::FromView(want, offset);
          found = true;
        }
      }
      if (!found) {
        static std::atomic<unsigned> reports{0};
        if (reports.fetch_add(1, std::memory_order_relaxed) < 8)
          REXLOG_WARN("[SmoothView] first-person weapon view matched neither the shown nor the game camera");
        return;  // a view that is neither
      }
    }
  }

  // The game recalculates only what depends on the field of view, so the world
  // to view matrix has to be right already.
  GuestMatrix transform, world_to_view;
  for (size_t i = 0; i < target.size(); ++i) transform[i] = target[i];
  for (size_t axis = 0; axis < 3; ++axis) {
    double offset = 0;
    for (size_t i = 0; i < 3; ++i) {
      world_to_view[i * 4 + axis] = target[axis * 4 + i];
      offset -= double(target[12 + i]) * double(target[axis * 4 + i]);
    }
    world_to_view[12 + axis] = float(offset);
    world_to_view[axis * 4 + 3] = 0.0f;
  }
  world_to_view[15] = 1.0f;
  const rex::be_u32 changed = static_cast<uint32_t>(*flags) | 10u;
  if (!memory->Store(view.u32 + 544, world_to_view) || !memory->Store(view.u32 + 80, transform) ||
      !memory->Store(view.u32, changed)) {
    return;
  }

  static std::atomic<int> logged{-1};
  if (logged.exchange(to_shown) != int(to_shown)) {
    REXLOG_INFO("[SmoothView] the first-person weapon is drawn through {}",
                to_shown ? "the shown view, as its bones are" : "the game's view, where it was placed");
  }
}
