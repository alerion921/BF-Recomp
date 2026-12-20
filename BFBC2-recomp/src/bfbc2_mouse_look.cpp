// Compiled into each Game DLL. The per-version addresses in config/ point
// at the common path after stick acceleration and slowdown. The next
// instructions add f12 to yaw (+0xc) and f31 to pitch (+0x10), then apply
// the game's own wrap, stance constraints and weapon limits.
#include "bfbc2_recomp_init.h"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <numbers>

#include "bfbc2_settings_access.h"
#include "graphics/bc2_video.h"
#include <rex/hid/input_system.h>
#include <rex/kernel/title_runtime.h>
#include <rex/kernel/guest_memory.h>

// Aim updates since the last report (bfbc2_frame_timing.cpp, same module).
std::atomic<uint32_t> g_bfbc2_aim_updates{0};

void Bfbc2MouseLook(PPCRegister& yaw_step, PPCRegister& pitch_step,
                    PPCRegister& input) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || !input.u32) return;
  g_bfbc2_aim_updates.fetch_add(1, std::memory_order_relaxed);
  const auto zoom_value = memory->Load<rex::be_u32>(input.u32 + 0xb0);
  if (!zoom_value) return;
  const uint32_t zoom = *zoom_value;
  bc2::Publish("bfbc2.zoomed", zoom != 0);
  auto* controls = REX_INPUT();
  if (!controls || !controls->GetSettings().mnk_mode.Get() ||
      !bfbc2::ReadSetting<bool>("bfbc2.mnk_raw_aim", true)) return;
  const auto motion = controls->TakeMotion();
  double dx = motion.dx, dy = motion.dy;
  if (dx == 0.0 && dy == 0.0) return;

  constexpr double kRadiansPerCount = 0.07 * std::numbers::pi / 180.0;
  double scale = kRadiansPerCount * bfbc2::ReadSetting<double>("hid.mnk_sensitivity", 1.0);
  if (zoom != 0) {
    scale *= bfbc2::ReadSetting<double>("bfbc2.mnk_ads_sensitivity", 1.0);
  }
  if (!bfbc2::ReadSetting<bool>("bfbc2.mnk_invert_y", false)) dy = -dy;

  // Mouse counts are distances, independent of frame duration. Preserve
  // controller input and reduce even a multi-turn flick to one revolution.
  const double yaw = yaw_step.f64 + dx * scale;
  const double pitch = pitch_step.f64 + dy * scale;
  if (std::isfinite(yaw) && std::isfinite(pitch)) {
    yaw_step.f64 = std::fmod(yaw, 2.0 * std::numbers::pi);
    pitch_step.f64 = pitch;
  }
}
