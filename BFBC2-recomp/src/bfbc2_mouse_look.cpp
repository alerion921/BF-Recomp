// Compiled into each Game DLL. The per-version addresses in config/ point
// at the common path after stick acceleration and slowdown. The next
// instructions add f12 to yaw (+0xc) and f31 to pitch (+0x10), then apply
// the game's own wrap, stance constraints and weapon limits.
#include "bfbc2_recomp_init.h"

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
// How much of the plain turn a movement of the mouse makes while aiming: as in the later Battlefields ("uniform soldier
// aiming", coefficient 133 %), so that it feels the same at every zoom. It goes by the game's own fields of view (55
// degrees, 15 in a sniper's scope: 0.29), not by the setting's: a wide view made every scope slow (0.09), and the
// sensitivity that was chosen could hardly be felt in it. Without any of this a scope was far too fast.
double ZoomShare(const bfbc2::AimMotion& aim, bool zoomed) {
  constexpr double kPlain = 55.0, kCoefficient = 4.0 / 3.0, kHalf = std::numbers::pi / 360.0;
  const double view = aim.game_fov.load(std::memory_order_relaxed);
  if (!zoomed || !(view > 1.0 && view < kPlain)) return 1.0;
  const auto across = [](double degrees) { return std::atan(kCoefficient * std::tan(degrees * kHalf)); };
  return across(view) / across(kPlain);
}
}  // namespace

// Where the game works out the turn of a soldier's view: r30 what it goes by, r29 whether the console's aim assist is on.
// Bytes +0x84 to +0x86 say that somebody is near the sight, in it, and that the view may go to him. Without them it does
// not turn slower over a soldier, does not follow him and does not jump to him when the sight comes up, for a controller
// as well and whatever the profile has saved.
void Bfbc2NoAimAssist(PPCRegister& input, PPCRegister& assist) {
  assist.u64 = 0;
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || !input.u32) return;
  for (uint32_t at = 0x84; at <= 0x86; ++at) (void)memory->Store<uint8_t>(input.u32 + at, 0);
}

// The other half of it: a weapon with UseAutoAiming turned its bullet towards whoever was near its way, on the server and
// in what the player sees of it. (bullet, how it starts, the frame's time); all it does is turn the second.
#if defined(BFBC2_TU6_EFFECTS)
REX_HOOK_RAW(sub_82CC6120) {}
#elif defined(BFBC2_SET_EFFECT_TRANSFORM)
REX_HOOK_RAW(sub_82D22B80) {}
#endif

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
