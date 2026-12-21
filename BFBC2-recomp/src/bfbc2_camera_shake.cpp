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
#include "bfbc2_recomp_init.h"

#include <algorithm>
#include <cmath>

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
