// Compiled into each Game DLL. The per-version addresses in config/ point
// at the common path after stick acceleration and slowdown. The next
// instructions add f12 to yaw (+0xc) and f31 to pitch (+0x10), then apply
// the game's own wrap, stance constraints and weapon limits.
#include "bfbc2_recomp_init.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include "bfbc2_aim_motion.h"
#include "bfbc2_settings_access.h"
#include "graphics/bc2_video.h"
#include <rex/hid/input_system.h>
#include <rex/kernel/title_runtime.h>
#include <rex/kernel/guest_memory.h>

bfbc2::AimMotion bfbc2::g_aim_motion;

namespace {
// How much smaller the picture's piece of the world is than without aiming. A turn times this moves the picture as far
// on the screen as the same movement of the mouse does without a scope; the plain turn is far too fast in one.
double ZoomShare(bfbc2::AimMotion& aim, bool zoomed) {
  const double view = aim.view_fov.load(std::memory_order_relaxed);
  const bool good = view > 1.0 && view < 170.0;
  if (!zoomed) {
    if (good) aim.plain_fov.store(view, std::memory_order_relaxed);
    return 1.0;
  }
  const double plain = aim.plain_fov.load(std::memory_order_relaxed);
  if (!good || plain <= 1.0) return 1.0;
  constexpr double kHalf = std::numbers::pi / 360.0;
  return std::clamp(std::tan(view * kHalf) / std::tan(plain * kHalf), 0.02, 1.0);
}
}  // namespace

void Bfbc2MouseLook(PPCRegister& yaw_step, PPCRegister& pitch_step,
                    PPCRegister& input) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || !input.u32) return;
  auto& aim = bfbc2::g_aim_motion;
  // Counted when this update is done, whichever way it returns.
  struct Count {
    bfbc2::AimMotion& aim;
    ~Count() { aim.updates.fetch_add(1, std::memory_order_release); }
  } count{aim};
  aim.yaw_scale.store(0, std::memory_order_relaxed);
  aim.pitch_scale.store(0, std::memory_order_relaxed);
  const auto zoom_value = memory->Load<rex::be_u32>(input.u32 + 0xb0);
  if (!zoom_value) return;
  const uint32_t zoom = *zoom_value;
  bc2::Publish("bfbc2.zoomed", zoom != 0);
  auto* controls = REX_INPUT();
  // At a vehicle's gun or wheel the mouse is that one's (bfbc2_vehicle_input.cpp).
  if (aim.mounted.load(std::memory_order_relaxed)) return;
  if (!controls || !controls->GetSettings().mnk_mode.Get() ||
      !bfbc2::ReadSetting<bool>("bfbc2.mnk_raw_aim", true)) return;
  const auto motion = controls->TakeMotion();

  constexpr double kRadiansPerCount = 0.07 * std::numbers::pi / 180.0;
  // While aiming: the same, or a sensitivity of its own on the same scale. Both go by the zoom.
  const double scale = kRadiansPerCount * ZoomShare(aim, zoom != 0) * (zoom != 0 && !bfbc2::ReadSetting<bool>("bfbc2.mnk_ads_linked", true)
                                               ? bfbc2::ReadSetting<double>("bfbc2.mnk_ads_sensitivity", 1.0)
                                               : bfbc2::ReadSetting<double>("hid.mnk_sensitivity", 1.0));
  const double pitch_scale = bfbc2::ReadSetting<bool>("bfbc2.mnk_invert_y", false) ? scale : -scale;
  // For the view between ticks (bfbc2_smooth_view.cpp).
  aim.yaw_scale.store(scale, std::memory_order_relaxed);
  aim.pitch_scale.store(pitch_scale, std::memory_order_relaxed);
  if (motion.dx == 0.0 && motion.dy == 0.0) return;

  // Mouse counts are distances, independent of frame duration. Preserve
  // controller input and reduce even a multi-turn flick to one revolution.
  const double yaw = yaw_step.f64 + motion.dx * scale;
  const double pitch = pitch_step.f64 + motion.dy * pitch_scale;
  if (std::isfinite(yaw) && std::isfinite(pitch)) {
    yaw_step.f64 = std::fmod(yaw, 2.0 * std::numbers::pi);
    pitch_step.f64 = pitch;
    aim.yaw_total.store(aim.yaw_total.load(std::memory_order_relaxed) + motion.dx * scale, std::memory_order_relaxed);
    aim.pitch_total.store(aim.pitch_total.load(std::memory_order_relaxed) + motion.dy * pitch_scale,
                          std::memory_order_relaxed);
  }
}
