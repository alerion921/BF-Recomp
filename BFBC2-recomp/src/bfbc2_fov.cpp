// Compiled into Game and GameDlc. Field of view (bfbc2.bfbc2_fov, launcher and F1: Picture > Field of view).
//
// The camera update hands the view its field of view through the view's setter (sub_82ED8E28 in Title Update
// 6's game_03.xex: it writes the view's +0x0C and +0x10 and flags the projection for recalculation). Just before,
// it adds the camera's base field of view in degrees (the camera's own, or an override's) to an offset, and turns
// the sum into radians:
//   0x82DE5C74 (TU6) / 0x82DE4CFC (Multiplayer Update 3): fadds f0, f0, f1
// This hook adds the chosen number of degrees to the base (f0). Aiming down sights and scopes set their own field
// of view through another call of the same function (0x82DE5CD0), which is left alone, so they keep their zoom; the
// first-person weapon has a projection of its own, also left alone. Only this client's view changes: the game's
// state, the server and other players are not affected. PS Restored's own field-of-view option patches the same
// instruction, which this port does not reproduce (bfbc2_psrestored_hooks.cpp).
#include "bfbc2_recomp_init.h"

#include "bfbc2_settings_access.h"

// f0: the camera's base field of view in degrees.
void Bfbc2CameraFov(PPCRegister& base) {
  const double extra = bfbc2::ReadSetting<double>("bfbc2.bfbc2_fov", 0.0);
  if (extra > 0.0 && extra <= 40.0 && base.f64 > 1.0 && base.f64 < 120.0) base.f64 += extra;
}
