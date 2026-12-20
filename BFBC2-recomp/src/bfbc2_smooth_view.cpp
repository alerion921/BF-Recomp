// Compiled into Game and GameDlc. The hook runs once per rendered frame, where
// the game hands the world camera to its renderer.
//
// The campaign simulates once per frame, but a match (multiplayer, Onslaught)
// simulates 30 ticks a second and leaves the camera where the last tick put it.
// Between ticks this moves the rendered view only: from the previous tick's
// place to the last one's, and turned by the mouse counts that the next tick
// will add to the aim. The game's own camera, aim and network state stay as
// they are.
//
// The last tick also placed the first-person weapon in the world, in front of
// the camera it had then. Seen from the moved view it would jump back with every
// tick, so a second hook draws it through the view that it was placed for.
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
#include <rex/hid/input_system.h>
#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging/log_category.h>
#include <rex/types.h>

namespace {

using Clock = std::chrono::steady_clock;

// Rows of the guest's camera transform: right, up, backward, position.
using GuestMatrix = std::array<rex::be_f32, 16>;
using Matrix = std::array<float, 16>;

constexpr double kTicksPerSecond = 30.0;

struct Axis {
  // How far the camera turned for what the mouse fed, learned from the ticks:
  // +1 or -1 by the game's conventions when the camera follows the aim.
  double fed_moved = 0, fed_fed = 0;
  int samples = 0;
  double residual = 0;  // the last tick's turn that did not come from the mouse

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
  uint32_t camera = 0, updates = 0;
  Matrix raw{};
  Axis yaw, pitch;
  double yaw_total = 0, pitch_total = 0;
  std::array<double, 3> moved{};
  bool ticked = false, per_frame = false;
  Clock::time_point last_tick{};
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
  const double ticks = number(base + 24) * number(base + 96) * number(base + 104) * kTicksPerSecond;
  const double passed = ticks - double(static_cast<uint32_t>(*tick));
  if (passed >= 0 && passed < 1) return passed;
  return std::clamp(number(base + 160) * kTicksPerSecond, 0.0, 1.0);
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

}  // namespace

// r3: the renderer's view being filled, at sp+160. r4: the camera transform it
// is about to be given. r29: the active camera.
void Bfbc2SmoothView(PPCRegister& view, PPCRegister& transform, PPCRegister& camera) {
  static State s;
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || !bfbc2::ReadSetting<bool>("bfbc2.bfbc2_smooth_match_camera", true)) {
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
    s.raw = raw;
    s.yaw_total = aim.yaw_total.load(std::memory_order_relaxed);
    s.pitch_total = aim.pitch_total.load(std::memory_order_relaxed);
    s.yaw.residual = s.pitch.residual = 0;
    s.moved = {};
    s.ticked = false;
    s.last_tick = {};
    return;
  }

  const bool tick = updates != s.updates;
  if (tick) {
    // A tick in every frame (the campaign, or a low frame rate): nothing to fill in.
    s.per_frame = s.ticked;
    const double yaw_total = aim.yaw_total.load(std::memory_order_relaxed);
    const double pitch_total = aim.pitch_total.load(std::memory_order_relaxed);
    const double fed_yaw = yaw_total - s.yaw_total, fed_pitch = pitch_total - s.pitch_total;
    const double yaw = Wrap(Yaw(raw) - Yaw(s.raw)), pitch = Pitch(raw) - Pitch(s.raw);
    double distance = 0;
    for (size_t i = 0; i < 3; ++i) {
      s.moved[i] = double(raw[12 + i]) - double(s.raw[12 + i]);
      distance += s.moved[i] * s.moved[i];
    }
    // A cut or a respawn is shown at once.
    if (s.per_frame || distance > 9.0 || std::abs(yaw) > 1.5 || std::abs(pitch) > 1.5) {
      s.moved = {};
      s.yaw.residual = s.pitch.residual = 0;
    } else {
      s.yaw.Learn(yaw, fed_yaw);
      s.pitch.Learn(pitch, fed_pitch);
      // The mouse's part was already shown before the tick.
      s.yaw.residual = yaw - s.yaw.Sign() * fed_yaw;
      s.pitch.residual = pitch - s.pitch.Sign() * fed_pitch;
    }
    s.updates = updates;
    s.yaw_total = yaw_total;
    s.pitch_total = pitch_total;
    s.last_tick = now;

    static int logged = 0;
    static double logged_yaw = 0;
    if (logged < 4 && s.yaw.Sign() != logged_yaw) {
      ++logged;
      logged_yaw = s.yaw.Sign();
      REXLOG_INFO("[SmoothView] the camera {} the mouse between ticks (yaw {:+.0f}, pitch {:+.0f})",
                  logged_yaw != 0 ? "follows" : "does not follow", logged_yaw, s.pitch.Sign());
    }
  }
  s.raw = raw;
  s.ticked = tick;

  // Only while the player aims a soldier: no update means a vehicle, a menu or a death view.
  if (s.per_frame || now - s.last_tick > std::chrono::milliseconds(100)) return;

  const double remaining = 1.0 - TickFraction(*memory);
  double yaw = -s.yaw.residual * remaining, pitch = -s.pitch.residual * remaining;
  if (auto* input = REX_INPUT()) {
    const auto motion = input->PeekMotion();
    yaw += s.yaw.Sign() * std::clamp(motion.dx * aim.yaw_scale.load(std::memory_order_relaxed), -1.0, 1.0);
    pitch += s.pitch.Sign() * std::clamp(motion.dy * aim.pitch_scale.load(std::memory_order_relaxed), -1.0, 1.0);
  }
  if (!std::isfinite(yaw) || !std::isfinite(pitch)) return;
  // Not over the top.
  const double current = Pitch(raw);
  constexpr double kSteepest = 1.5;
  if (std::abs(current) < kSteepest) pitch = std::clamp(current + pitch, -kSteepest, kSteepest) - current;
  else pitch = 0;

  Matrix shown = raw;
  TurnPitch(shown, pitch);
  TurnYaw(shown, yaw);
  for (size_t i = 0; i < 3; ++i) shown[12 + i] = float(raw[12 + i] - s.moved[i] * remaining);

  // sp+96 to sp+159 is free in this branch of the function: only its other
  // branch, without a camera, builds an argument there.
  const uint32_t scratch = view.u32 - 64;
  GuestMatrix out;
  for (size_t i = 0; i < out.size(); ++i) out[i] = shown[i];
  if (!memory->Store(scratch, out)) return;
  transform.u64 = scratch;

  std::lock_guard lock(g_moved_mutex);
  g_moved[g_moved_next % g_moved.size()] = {shown, raw};
  ++g_moved_next;
}

// r3: a copy of the view that the first-person weapon is about to be drawn
// with. The game changes its field of view next and then recalculates it.
// Layout (sub_833ABEB0, sub_833AE578, sub_833B1E80): +0 what to recalculate,
// +80 camera transform, +544 world to view.
void Bfbc2WeaponView(PPCRegister& view) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory) return;
  const auto guest = memory->Load<GuestMatrix>(view.u32 + 80);
  const auto flags = memory->Load<rex::be_u32>(view.u32);
  if (!guest || !flags) return;
  Matrix current, raw;
  for (size_t i = 0; i < current.size(); ++i) current[i] = (*guest)[i];
  {
    std::lock_guard lock(g_moved_mutex);
    const size_t count = std::min(g_moved_next, g_moved.size());
    size_t i = 1;
    while (i <= count && !SameTransform(g_moved[(g_moved_next - i) % g_moved.size()].shown, current)) ++i;
    if (i > count) return;  // a view that was not moved
    raw = g_moved[(g_moved_next - i) % g_moved.size()].raw;
  }

  // The game recalculates only what depends on the field of view, so the world
  // to view matrix has to be right already.
  GuestMatrix transform, world_to_view;
  for (size_t i = 0; i < raw.size(); ++i) transform[i] = raw[i];
  for (size_t axis = 0; axis < 3; ++axis) {
    double offset = 0;
    for (size_t i = 0; i < 3; ++i) {
      world_to_view[i * 4 + axis] = raw[axis * 4 + i];
      offset -= double(raw[12 + i]) * double(raw[axis * 4 + i]);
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

  static std::atomic<bool> logged{false};
  if (!logged.exchange(true)) REXLOG_INFO("[SmoothView] the first-person weapon keeps its place in the moved view");
}
