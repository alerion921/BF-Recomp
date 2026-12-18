// Compiled into each Game DLL. The per-version addresses in config/ point
// at the common path after stick acceleration and slowdown. The next
// instructions add f12 to yaw (+0xc) and f31 to pitch (+0x10), then apply
// the game's own wrap, stance constraints and weapon limits.
#include "bfbc2_recomp_init.h"

#include <cmath>
#include <numbers>

#include <rex/cvar.h>
#ifdef BFBC2_VULKAN_PACING
#include <rex/ui/bc2_video.h>
#endif
#include <rex/input/input_system.h>
#include <rex/memory.h>
#include <rex/runtime.h>
#include <rex/system/xmemory.h>

void Bfbc2MouseLook(PPCRegister& yaw_step, PPCRegister& pitch_step,
                    PPCRegister& input) {
  auto* runtime = rex::Runtime::instance();
  if (!runtime || !runtime->memory() || !input.u32) return;
  // The soldier update copies the current zoom level to input+0xb0.
  // Use the same selector as the game, including toggle zoom and rebinds.
  const uint32_t zoom = *runtime->memory()->TranslateVirtual<rex::be<uint32_t>*>(
      input.u32 + 0xb0);
#ifdef BFBC2_VULKAN_PACING
  // A stationary mouse can still trigger a change in projection.
  rex::ui::bc2::ReportZoom(zoom != 0);
#endif
  auto* controls = dynamic_cast<rex::input::InputSystem*>(runtime->input_system());
  double dx = 0.0, dy = 0.0;
  if (!controls || !controls->TakeRawMouseDelta(dx, dy) ||
      (dx == 0.0 && dy == 0.0)) {
    return;
  }

  constexpr double kRadiansPerCount = 0.07 * std::numbers::pi / 180.0;
  double scale = kRadiansPerCount * rex::cvar::Query<double>("mnk_sensitivity");
  if (zoom != 0) {
    scale *= rex::cvar::Query<double>("mnk_ads_sensitivity");
  }
  if (!rex::cvar::Query<bool>("mnk_invert_y")) dy = -dy;

  // Mouse counts are distances, independent of frame duration. Preserve
  // controller input and reduce even a multi-turn flick to one revolution.
  const double yaw = yaw_step.f64 + dx * scale;
  const double pitch = pitch_step.f64 + dy * scale;
  if (std::isfinite(yaw) && std::isfinite(pitch)) {
    yaw_step.f64 = std::fmod(yaw, 2.0 * std::numbers::pi);
    pitch_step.f64 = pitch;
  }
}
