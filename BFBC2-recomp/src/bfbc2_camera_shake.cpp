// Compiled into Game and GameDlc. Camera shake strength from hits and blasts
// (bfbc2.bfbc2_camera_shake, launcher and F1: Effects > Camera).
//
// A shake is three curves, yaw, roll and pitch, at shaker+0x50/+0x54/+0x58, each
// holding its value now at curve+8. Once a frame sub_82DD6818 (Title Update 6;
// sub_82DD5A30 in Multiplayer Update 3, sub_82E2ED60 in the base game) turns
// those values into the camera rotation matrix. After all three are loaded into
// f28, f29 and f0, and before any of them is used, Bfbc2CameraShake scales them.
// The curves keep running as the game made them, so nothing lingers after a
// shake ends.
//
// Two more things move the view, each with a setting of its own (Title Update 6).
// Walking and running (bfbc2.bfbc2_head_bob): the game has a switch of its own for that,
// CameraBobbing in the player's profile, on unless it says otherwise, and no menu
// shows it (asked for at 82DB7EC8, 82E63F44 and 82E6C294). And the tilt of a
// soldier who turns fast (bfbc2.bfbc2_turn_tilt): sub_82C6D850 gives it the speed (f1) and the direction
// (f2), and it goes back to level by itself when there is none.
#include "bfbc2_recomp_init.h"

#include <algorithm>
#include <atomic>
#include <rex/logging/log_category.h>
#include <cmath>

#include <rex/ppc/recompiled_code.h>

#include "bfbc2_settings_access.h"

namespace {
double ShakeScale() {
  const double scale = bfbc2::ReadSetting<double>("bfbc2.bfbc2_camera_shake", 1.0);
  return std::isfinite(scale) ? std::clamp(scale, 0.0, 2.0) : 1.0;
}

double Scaled(double value, double scale) {
  if (!std::isfinite(value)) return value;
  return value * scale;
}
}  // namespace

// f28, f29, f0: the yaw, roll and pitch curve values, just loaded from curve+8.
void Bfbc2CameraShake(PPCRegister& yaw, PPCRegister& roll, PPCRegister& pitch) {
  const double scale = ShakeScale();
  if (scale == 1.0) return;
  yaw.f64 = Scaled(yaw.f64, scale);
  roll.f64 = Scaled(roll.f64, scale);
  pitch.f64 = Scaled(pitch.f64, scale);
}

#ifdef BFBC2_TU6_EFFECTS
// TU6 uses the same profile flag for several unrelated camera transforms.
// After the active weapon lookup, the call through vtable +104 supplies
// its transform, including the recoil springs. Skipping that call leaves
// the gun rotating against a stationary world. Keep the game's own null
// check, transform composition and spring recovery, even after trigger-up.
bool Bfbc2KeepWeaponRecoil(PPCRegister& bob) {
  if (bob.u32) return false;
  static std::atomic_flag reported = ATOMIC_FLAG_INIT;
  if (!reported.test_and_set(std::memory_order_relaxed))
    REXLOG_INFO("[SmoothView] weapon camera transform enabled independently of head bob");
  return true;
}

// (the profile's options, a name, what it is without an entry)
REX_EXTERN(__imp__sub_82DE10D0);
REX_HOOK_RAW(sub_82DE10D0) {
  constexpr uint32_t kCameraBobbing = 0x82A17DC8;  // the name itself
  if (ctx.r4.u32 == kCameraBobbing && !bfbc2::ReadSetting<bool>("bfbc2.bfbc2_head_bob", true)) {
    ctx.r3.u64 = 0;
    return;
  }
  __imp__sub_82DE10D0(ctx, base);
}

REX_EXTERN(__imp__sub_82DDA6A8);
REX_HOOK_RAW(sub_82DDA6A8) {
  if (!bfbc2::ReadSetting<bool>("bfbc2.bfbc2_turn_tilt", true)) ctx.f1.f64 = ctx.f2.f64 = 0.0;
  __imp__sub_82DDA6A8(ctx, base);
}
#endif
