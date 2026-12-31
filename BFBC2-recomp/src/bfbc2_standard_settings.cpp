#include "bfbc2_standard_settings.h"

#include <rex/cvar.h>
#include <rex/logging.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace bfbc2::standard {
namespace {

struct Entry {
  const char* name;
  const char* text;
};
constexpr Entry kEntries[] = {
    // The picture.
    {"native_x_renderer.enabled", "true"},
    {"native_x_renderer.antialiasing", "smaa"},
    {"native_x_renderer.scaling", "nis"},
    {"native_x_renderer.sharpness", "1"},
    {"native_x_renderer.resolution_scale", "2"},
    {"native_x_renderer.scene_scale", "0"},
    // How long a frame waits for the programs of things that were never shown before; what is not ready by then shows
    // up a moment later. Waiting for each (-1) stood still for as long as all of them took, one after the other: 4.4
    // seconds when the next part of a Rush map came into view (Ascension, log 157, 28 December 2026).
    // Some first-use compiles take 9 ms. Allow a second 8 ms slice,
    // still shared by all draws in the frame.
    {"native_x_renderer.scene_pipeline_wait_ms", "16"},
    {"native_x_renderer.skip_steady_passes", "false"},
    {"native_x_renderer.shadow_scale", "0.5"},
    {"native_x_renderer.shadow_lift", "0"},
    {"native_x_renderer.film_grain", "0"},
    {"native_x_renderer.look", "stock"},
    {"native_x_renderer.frame_generation", "false"},
    {"native_x_renderer.window_present_mode", "immediate"},
    {"native_x_renderer.ao", "off"},
    {"native_x_renderer.ao_radius", "12.4"},
    {"native_x_renderer.ao_strength", "1.16"},
    {"native_x_renderer.ao_resolution", "half"},
    {"gpu.vsync", "false"},
    {"gpu.frame_limit", "300"},
    {"gpu.anisotropic_override", "-1"},
    // The ears: sound eight times as loud as the loudest there is can only be broken, and is not played.
    {"apu.peak_limit", "8"},
    // The game.
    {"bfbc2.bfbc2_fov", "30"},
    {"bfbc2.bfbc2_turn_tilt", "false"},
    {"bfbc2.bfbc2_motion_blur", "off"},
    {"bfbc2.bfbc2_foreground_blur", "off"},
    {"bfbc2.bfbc2_icon_size", "0.6"},
    {"bfbc2.bfbc2_menu_fps", "0"},
    {"bfbc2.bfbc2_name_size", "0.65"},
    {"bfbc2.show_fps_counter", "true"},
    {"bfbc2.skip_splash", "true"},
    {"ui.fullscreen", "true"},
    {"hid.mnk_mode", "true"},
};

// The display's own size, not the one that Windows' scaling gives.
const char* DisplayLines() {
#ifdef _WIN32
  DEVMODEW mode{};
  mode.dmSize = sizeof(mode);
  if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode)) {
    const DWORD lines = mode.dmPelsHeight;
    return lines >= 2160 ? "4k" : lines >= 1440 ? "1440p" : lines >= 1080 ? "1080p" : "720p";
  }
#endif
  return "1080p";
}

// The options name some settings without their scope ("bfbc2_fov", "mnk_mode").
bool Same(std::string_view entry, std::string_view name) {
  return entry == name || (name.find('.') == name.npos && entry.substr(entry.rfind('.') + 1) == name);
}

}  // namespace

void Apply() {
  auto& settings = REX_SETTINGS();
  const auto set = [&](const char* name, const char* text) {
    const auto* setting = rex::cvar::Find(name);
    if (setting && setting->GetLayer() > rex::SettingLayer::kTitle) return;  // the player's own
    if (auto result = settings.SetText(rex::SettingLayer::kTitle, name, text); !result) {
      REXLOG_WARN("standard setting '{}' not set: {}", name, result.error().GetDescription());
    }
  };
  for (const Entry& entry : kEntries) set(entry.name, entry.text);
  set("ui.resolution", DisplayLines());
}

std::string TextOf(std::string_view name) {
  for (const Entry& entry : kEntries) {
    if (Same(entry.name, name)) return entry.text;
  }
  if (name == "ui.resolution") return DisplayLines();
  const auto* setting = rex::cvar::Find(name);
  return setting ? setting->GetDefaultText() : std::string();
}

}  // namespace bfbc2::standard
