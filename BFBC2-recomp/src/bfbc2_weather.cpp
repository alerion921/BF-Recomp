// Compiled into Game and GameDlc. BC2 weather controls (bfbc2.bfbc2_fog,
// bfbc2.bfbc2_clouds, bfbc2.bfbc2_sky, bfbc2.bfbc2_sun, bfbc2.bfbc2_precipitation;
// launcher and F1: Effects > Weather).
//
// The weather renderer update fills its render params from the active
// WeatherState: DynamicFogData.Density (Fog+0x80) goes to params+0xf0 at
// 0x833c1260 (TU6), and weather draw reads WeatherState.ApplyFog at
// 0x833c25e0. Bfbc2WeatherFogDensity scales the density and
// Bfbc2WeatherFogApply clears the fog pass when it is zero.
//
// Weather draw also gates clouds on WeatherSystem+0x2e (0x833c1918) and
// dispatch gates every weather draw entry on WeatherSystem+0x2d (0x833c2ef0).
// The clouds setting overrides the first and the sky setting the second.
// Overrides only change the byte the game tests; the game state is untouched.
//
// DynamicSunData lives at WeatherState+0x60: Color +0x20, Direction +0x30,
// Theta +0x40, Gain +0x44, Phi +0x48, Size +0x4c. The weather renderer update
// splats Gain into v10 at 0x833c121c and multiplies Color by it; weather draw
// merges Color and Gain into the sun constant v1, then the sun gain is lane 0
// of ReXGlue's reversed-lane vector at 0x833c234c. Bfbc2WeatherSunUpdate and
// Bfbc2WeatherSunDraw scale those loaded gain values; the game state is untouched.
#include "bfbc2_recomp_init.h"

#include <algorithm>
#include <cmath>
#include <string>

#include "bfbc2_settings_access.h"

namespace {
double FogScale() {
  const double scale = bfbc2::ReadSetting<double>("bfbc2.bfbc2_fog", 1.0);
  return std::isfinite(scale) ? std::clamp(scale, 0.0, 2.0) : 1.0;
}

double SunScale() {
  const double scale = bfbc2::ReadSetting<double>("bfbc2.bfbc2_sun", 1.0);
  return std::isfinite(scale) ? std::clamp(scale, 0.0, 2.0) : 1.0;
}

void ApplyWeatherChoice(PPCRegister& enabled, const char* name) {
  const std::string value = bfbc2::ReadSetting<std::string>(name, std::string("game"));
  if (value == "off") enabled.u64 = 0;
  else if (value == "on") enabled.u64 = 1;
}
}  // namespace

// f9: DynamicFogData.Density just loaded, before it is stored at params+0xf0.
void Bfbc2WeatherFogDensity(PPCRegister& density) {
  const double scale = FogScale();
  if (scale == 1.0 || !std::isfinite(density.f64)) return;
  density.f64 *= scale;
}

// r11: WeatherState.ApplyFog just loaded. Zero density also skips the fog pass.
void Bfbc2WeatherFogApply(PPCRegister& apply) {
  if (FogScale() <= 0.0) apply.u64 = 0;
}

// r17: WeatherSystem+0x2e just loaded, before the volumetric cloud path.
void Bfbc2WeatherClouds(PPCRegister& enabled) {
  ApplyWeatherChoice(enabled, "bfbc2.bfbc2_clouds");
}

// r9: WeatherSystem+0x2d just loaded, before a weather draw entry.
void Bfbc2WeatherSky(PPCRegister& enabled) {
  ApplyWeatherChoice(enabled, "bfbc2.bfbc2_sky");
}

// v10: DynamicSunData.Gain splatted across all lanes, before Color * Gain.
void Bfbc2WeatherSunUpdate(PPCVRegister& gain) {
  const double scale = SunScale();
  if (scale == 1.0) return;
  const float factor = static_cast<float>(scale);
  for (float& lane : gain.f32) lane *= factor;
}

// v1: final weather draw sun vector [r, g, b, gain] in guest order; ReXGlue
// keeps the last guest word (gain) in lane 0. Scale it before the upload.
void Bfbc2WeatherSunDraw(PPCVRegister& sun) {
  const double scale = SunScale();
  if (scale == 1.0) return;
  sun.f32[0] *= static_cast<float>(scale);
}
