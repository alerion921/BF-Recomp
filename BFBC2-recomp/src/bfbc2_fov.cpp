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
  const double extra = bfbc2::ReadSetting<double>(
      bfbc2::g_aim_motion.mounted.load(std::memory_order_relaxed) ? "bfbc2.bfbc2_vehicle_fov" : "bfbc2.bfbc2_fov", 0.0);
  // The offset that the game adds is its zoom (55 and about -40 for a rifle's scope), so the setting counts in full for
  // the plain view only and less the further it is zoomed in, down to nothing: a scope shows what it does on the console.
  constexpr double kPlain = 55.0, kScope = 25.0;
  if (extra > 0.0 && extra <= 55.0 && value > 1.0 && value < 120.0) {
    value = std::min(value + extra * std::clamp((value - kScope) / (kPlain - kScope), 0.0, 1.0), 130.0);
  }
  degrees.f64 = Bfbc2SmoothFov(0, value);
  bfbc2::g_aim_motion.view_fov.store(degrees.f64, std::memory_order_relaxed);
}

// f0: a scope's field of view in degrees.
void Bfbc2ZoomFov(PPCRegister& degrees) {
  if (degrees.f64 > 0.0) degrees.f64 = Bfbc2SmoothFov(1, degrees.f64);
}
