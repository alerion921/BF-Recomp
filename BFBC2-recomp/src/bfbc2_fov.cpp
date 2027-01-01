// Compiled into Game and GameDlc. Field of view (bfbc2.bfbc2_fov, launcher and F1: Picture > Field of view), and
// the fields of view between ticks.
//
// The camera update hands the view its field of view through the view's setter (sub_82ED8E28 in Title Update
// 6's game_03.xex: it writes the view's +0x0C and +0x10 and flags the projection for recalculation). Just before,
// it adds the camera's base field of view in degrees (the camera's own, or an override's) to an offset, and turns
// the sum into radians:
//   0x82DE5C74 (TU6) / 0x82DE4CFC (Multiplayer Update 3): fadds f0, f0, f1
// Bfbc2CameraFov, after it, adds the chosen number of degrees, less of them when the view is zoomed in. A scope's absolute field of view goes through
// another call of the same function (0x82DE5CD0, the degrees in f0 at 0x82DE5CCC / 0x82DE4D54), which keeps its
// zoom; the first-person weapon has a projection of its own (bfbc2_smooth_view.cpp). Only this client's view
// changes: the game's state, the server and other players are not affected. PS Restored's own field-of-view option
// patches the same instruction, which this port does not reproduce (bfbc2_psrestored_hooks.cpp).
//
// At a vehicle's wheel or gun it is a setting of its own (bfbc2_vehicle_fov, the game's own view to begin with): the
// inside of a tank is a model whose sight fills the screen at the game's field of view only. With 30 degrees more it was
// a small picture in the middle, black around it and the world beside that.
//
// Aiming in narrows these once a simulation tick (30 a second): at a higher frame rate the view and the weapon
// zoomed in steps, the weapon seemingly shaking in the aim-in animation. So each of them is given, as the camera's
// place is (bfbc2_smooth_view.cpp), the value between the last two ticks' by how much of the tick has passed.
#include "bfbc2_recomp_init.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>

#include "bfbc2_aim_motion.h"
#include "bfbc2_settings_access.h"
#include "bfbc2_tick_frame.h"

namespace {
struct FovTrack {
  uint32_t tick = 0, frame = 0;
  double before = 0, now = 0;
  bool known = false;
};
std::array<FovTrack, 3> g_tracks;  // the camera's, a scope's, the first-person weapon's

double HalfTangent(double degrees) { return std::tan(degrees * 3.14159265358979 / 360.0); }
}  // namespace

// The field of view of `slot` for this frame: the last two ticks' values blended by the frame's place between them.
// Any unit; a value that jumps (a camera change) is taken as it is.
double Bfbc2SmoothFov(int slot, double value) {
  FovTrack& t = g_tracks[size_t(slot) % g_tracks.size()];
  const auto f = bfbc2::CurrentTickFrame();
  if (!f.active || !t.known || f.frame - t.frame > 4) {
    t = {f.tick, f.frame, value, value, true};
    return value;
  }
  if (f.tick != t.tick) {
    t.before = t.now;
    t.tick = f.tick;
  }
  t.now = value;
  t.frame = f.frame;
  // Much more than an aim-in's change in one tick: a cut, not a zoom.
  const double change = t.now - t.before;
  if (change > 0.5 * t.now || change < -0.5 * t.now) {
    t.before = t.now;
    return value;
  }
  return t.before + change * double(f.alpha);
}

// f0: the camera's field of view in degrees, its base and offset added.
void Bfbc2CameraFov(PPCRegister& degrees) {
  double value = degrees.f64;
  bfbc2::g_aim_motion.game_fov.store(value, std::memory_order_relaxed);
  // Widening a modeled viewport exposes the world outside its frame.
  // Use the live camera value (including optical zoom) for those seats.
  const bool enclosed = bfbc2::g_aim_motion.enclosed_sight.load(std::memory_order_relaxed);
  const double extra = enclosed ? 0.0 : bfbc2::ReadSetting<double>(
      bfbc2::g_aim_motion.mounted.load(std::memory_order_relaxed) ? "bfbc2.bfbc2_vehicle_fov" : "bfbc2.bfbc2_fov", 0.0);
  // The offset that the game adds is its zoom (55 and about -40 for a rifle's scope), so the setting counts in full for
  // the plain view only and less the further it is zoomed in, down to nothing: a scope shows what it does on the console.
  constexpr double kPlain = 55.0, kScope = 25.0;
  if (extra > 0.0 && extra <= 55.0 && value > 1.0 && value < 120.0) {
    value = std::min(value + extra * std::clamp((value - kScope) / (kPlain - kScope), 0.0, 1.0), 130.0);
  }
  const double own = degrees.f64;
  bfbc2::g_aim_motion.wider.store(own > 1.0 && own < 170.0 ? HalfTangent(value) / HalfTangent(own) : 1.0,
                                  std::memory_order_relaxed);
  degrees.f64 = Bfbc2SmoothFov(0, value);
}

// f0: a scope's field of view in degrees.
void Bfbc2ZoomFov(PPCRegister& degrees) {
  bfbc2::g_aim_motion.wider.store(1.0, std::memory_order_relaxed);
  if (degrees.f64 > 0.0) degrees.f64 = Bfbc2SmoothFov(1, degrees.f64);
}

#ifdef BFBC2_TU6_EFFECTS
// The first-person weapon has a field of view of its own, its fire is part of the world's picture. For the fire to come
// out of the barrel, the game puts it further from the middle by the tangents of the two, but it only knows its own
// field of view: with a wider one all of it moved to the middle, away from the barrel. A muzzle flash is over before one
// looks, the flamethrower's flame stood beside the weapon.
//
// (the weapon, f1: its field of view). +248 the picture's in degrees and +252 the weapon's, +256 what a place in front
// of the weapon is multiplied by across the view (sub_82DD2888, which leaves it out when the two are the same).
REX_EXTERN(__imp__sub_82DEDC28);
REX_HOOK_RAW(sub_82DEDC28) {
  const uint32_t weapon = ctx.r3.u32;
  __imp__sub_82DEDC28(ctx, base);
  const double wider = bfbc2::g_aim_motion.wider.load(std::memory_order_relaxed);
  const auto number = [&](uint32_t at) { return double(std::bit_cast<float>(uint32_t(REX_LOAD_U32(weapon + at)))); };
  const auto store = [&](uint32_t at, double v) {
    REX_STORE_U32(weapon + at, std::bit_cast<uint32_t>(static_cast<float>(v)));
  };
  const double picture = number(248), own = number(252);
  if (!(picture > 1.0 && picture < 170.0 && own > 1.0 && own < 170.0)) return;
  const double game = HalfTangent(picture) / HalfTangent(own);
  if (std::abs(wider - 1.0) < 1e-3) {
    store(256, game);
    return;
  }
  store(256, game * wider);
  // Any other number than the weapon's: the game takes the right one again at the next call.
  if (picture == own) store(248, picture + 0.01);
}

// A bullet starts at the eye and is shown from the barrel on, coming closer to its real way as it flies: the tracers,
// and the flamethrower's fire, which is one after the other of them. The place that it is shown from is the weapon's in
// the world, so it has to move out like the flash above.
// (the bullet, _, where it really starts, where it is shown from: two transforms, ...)
REX_EXTERN(__imp__sub_82D00248);
REX_HOOK_RAW(sub_82D00248) {
  const double wider = bfbc2::g_aim_motion.wider.load(std::memory_order_relaxed);
  const uint32_t start = ctx.r5.u32 + 48, seen = ctx.r6.u32 + 48;
  bfbc2::CameraFrame camera;
  if (std::abs(wider - 1.0) < 1e-3 || bfbc2::g_aim_motion.mounted.load(std::memory_order_relaxed) ||
      !bfbc2::LatestCamera(bfbc2::CurrentTickFrame(), camera) || !camera.on_foot) {
    __imp__sub_82D00248(ctx, base);
    return;
  }
  float eye[3], from[3], out[3];
  uint32_t before[3];
  for (uint32_t i = 0; i < 3; ++i) {
    before[i] = REX_LOAD_U32(seen + 4 * i);
    eye[i] = std::bit_cast<float>(uint32_t(REX_LOAD_U32(start + 4 * i)));
    from[i] = std::bit_cast<float>(before[i]) - eye[i];
    out[i] = from[i];
  }
  const auto& m = camera.raw;
  // Only the player's own: the others' do not start at this camera, nor beside it.
  const bool own = bfbc2::Length3(eye[0] - m[12], eye[1] - m[13], eye[2] - m[14]) < 0.45f &&
                   bfbc2::Length3(from[0], from[1], from[2]) < 2.5f;
  if (own) {
    for (size_t axis = 0; axis < 2; ++axis) {
      const float across = from[0] * m[axis * 4] + from[1] * m[axis * 4 + 1] + from[2] * m[axis * 4 + 2];
      for (size_t i = 0; i < 3; ++i) out[i] += float(wider - 1.0) * across * m[axis * 4 + i];
    }
    for (uint32_t i = 0; i < 3; ++i) REX_STORE_U32(seen + 4 * i, std::bit_cast<uint32_t>(eye[i] + out[i]));
  }
  __imp__sub_82D00248(ctx, base);
  // The caller's own, which it may use for the next one.
  if (own) for (uint32_t i = 0; i < 3; ++i) REX_STORE_U32(seen + 4 * i, before[i]);
}
#endif
