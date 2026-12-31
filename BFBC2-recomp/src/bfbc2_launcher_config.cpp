#include "bfbc2_launcher_config.h"

#include <array>
#include <fstream>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <toml++/toml.hpp>

namespace bfbc2 {
namespace {

template <typename T>
bool ReadValue(const toml::table& config, std::string_view name, T& value,
               std::string& error) {
  const toml::node* node = config.get(name);
  if (!node) {
    return true;
  }
  auto parsed = node->value<T>();
  if (!parsed) {
    error = "Setting '" + std::string(name) + "' has the wrong TOML type.";
    return false;
  }
  value = std::move(*parsed);
  return true;
}

template <typename T, size_t Size>
bool Contains(const std::array<T, Size>& values, const T& value) {
  for (const T& candidate : values) {
    if (candidate == value) {
      return true;
    }
  }
  return false;
}

bool WriteConfigFile(const std::filesystem::path& config_path,
                     const toml::table& config, std::string& error) {
  std::error_code filesystem_error;
  if (const auto parent = config_path.parent_path(); !parent.empty()) {
    std::filesystem::create_directories(parent, filesystem_error);
    if (filesystem_error) {
      error = "Could not create the config directory: " +
              filesystem_error.message();
      return false;
    }
  }

  std::filesystem::path temporary_path = config_path;
  temporary_path += ".tmp";
  {
    std::ofstream file(temporary_path, std::ios::trunc);
    if (!file) {
      error = "Could not open the temporary config file for writing.";
      return false;
    }
    file << "# BFBC2 Recomp configuration\n";
    file << config;
    file.flush();
    if (!file) {
      error = "Could not finish writing the temporary config file.";
      std::filesystem::remove(temporary_path, filesystem_error);
      return false;
    }
  }

#ifdef _WIN32
  if (!MoveFileExW(temporary_path.c_str(), config_path.c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    error = "Could not replace the config file (Windows error " +
            std::to_string(GetLastError()) + ").";
    std::filesystem::remove(temporary_path, filesystem_error);
    return false;
  }
#else
  std::filesystem::rename(temporary_path, config_path, filesystem_error);
  if (filesystem_error) {
    error = "Could not replace the config file: " + filesystem_error.message();
    std::filesystem::remove(temporary_path, filesystem_error);
    return false;
  }
#endif
  return true;
}

}  // namespace

LauncherSettings DefaultLauncherSettings(
    const std::filesystem::path& executable_directory) {
  LauncherSettings settings;

  const std::array candidates = {
      executable_directory / "game",
      executable_directory / ".." / ".." / ".." / "game",
  };
  for (const auto& candidate : candidates) {
    std::error_code error;
    if (std::filesystem::is_regular_file(candidate / "Default.xex", error)) {
      settings.game_data_root =
          std::filesystem::weakly_canonical(candidate, error);
      if (error) {
        settings.game_data_root = candidate.lexically_normal();
      }
      break;
    }
  }
  if (settings.game_data_root.empty()) {
    settings.game_data_root = candidates.front();
  }
  return settings;
}

std::wstring BuildGameLaunchCommandLine(
    const std::filesystem::path& game_executable,
    const LauncherLaunchOptions& options) {
  const auto wide = [](std::string_view value) {
    return std::wstring(value.begin(), value.end());
  };
  std::wstring command_line = L"\"" + game_executable.wstring() + L"\"";
  switch (options.mode) {
    case LauncherMode::kNormal:
      command_line += L" --normal_frontend_settings=true";
      break;
    case LauncherMode::kSkipSplash:
      command_line +=
          L" --normal_frontend_settings=true --skip_splash=true";
      break;
    case LauncherMode::kDirectMap:
      command_line += L" --direct_campaign_settings_level=" +
                      wide(options.campaign_level) +
                      L" --skip_splash=true --auto_start_campaign=true"
                      L" --campaign_level=" +
                      wide(options.campaign_level);
      if (options.skip_supported_intro) {
        command_line += L" --auto_skip_mission_intro=true";
      }
      break;
  }
  command_line +=
      L" --log_file=bfbc2_recomp.log --log_flush_interval=1";
  if (options.force_windowed) {
    command_line += L" --no-fullscreen";
  }
  if (options.native_render_mode != "off") {
    command_line += L" --bfbc2_native_render_mode=" +
                    wide(options.native_render_mode) +
                    L" --no-native_render_suppress_emulated_draws";
  }
  return command_line;
}

bool ValidateLauncherLaunchOptions(const LauncherLaunchOptions& options,
                                   std::string& error) {
  error.clear();
  constexpr std::array<std::string_view, 4> kCampaignLevels = {
      "SP_01", "SP_02", "SP_03", "SP_04"};
  constexpr std::array<std::string_view, 4> kNativeRenderModes = {
      "off", "diagnostic", "overlay", "static"};
  if (options.mode == LauncherMode::kDirectMap &&
      !Contains(kCampaignLevels, std::string_view(options.campaign_level))) {
    error = "Direct-map level must be SP_01, SP_02, SP_03, or SP_04.";
    return false;
  }
  if (options.mode != LauncherMode::kDirectMap &&
      options.skip_supported_intro) {
    error = "Mission intro control requires Direct map launch mode.";
    return false;
  }
  if (!Contains(kNativeRenderModes,
                std::string_view(options.native_render_mode))) {
    error = "Unknown native renderer mode: " + options.native_render_mode;
    return false;
  }
  return true;
}

bool LoadLauncherSettings(const std::filesystem::path& config_path,
                          const LauncherSettings& defaults,
                          LauncherSettings& settings, std::string& error) {
  settings = defaults;
  error.clear();

  std::error_code filesystem_error;
  if (!std::filesystem::exists(config_path, filesystem_error)) {
    if (filesystem_error) {
      error = "Could not inspect the config file: " +
              filesystem_error.message();
      return false;
    }
    return true;
  }

  toml::table config;
  try {
    config = toml::parse_file(config_path.string());
  } catch (const toml::parse_error& parse_error) {
    error = "Could not parse " + config_path.string() + ": " +
            std::string(parse_error.description());
    return false;
  }

  std::string game_data_root = settings.game_data_root.string();
  int64_t resolution_scale = settings.resolution_scale;
  int64_t anisotropic_override = settings.anisotropic_override;
  int64_t monitor = settings.monitor;
  int64_t audio_device_sample_frames = settings.audio_device_sample_frames;
  if (!ReadValue(config, "game_data_root", game_data_root, error) ||
      !ReadValue(config, "gpu_backend", settings.gpu_backend, error) ||
      !ReadValue(config, "resolution", settings.resolution, error) ||
      !ReadValue(config, "resolution_scale", resolution_scale, error) ||
      !ReadValue(config, "anisotropic_override", anisotropic_override, error) ||
      !ReadValue(config, "swap_post_effect", settings.swap_post_effect, error) ||
      !ReadValue(config, "native_2x_msaa", settings.native_2x_msaa, error) ||
      !ReadValue(config, "texture_overrides", settings.texture_overrides,
                 error) ||
      !ReadValue(config, "show_fps_counter", settings.show_fps_counter,
                 error) ||
      !ReadValue(config, "fullscreen", settings.fullscreen, error) ||
      !ReadValue(config, "monitor", monitor, error) ||
      !ReadValue(config, "vsync", settings.vsync, error) ||
      !ReadValue(config, "input_backend", settings.input_backend, error) ||
      !ReadValue(config, "audio_device_sample_frames",
                 audio_device_sample_frames, error) ||
      !ReadValue(config, "mnk_mode", settings.mnk_mode, error) ||
      !ReadValue(config, "mnk_capture_mouse", settings.mnk_capture_mouse,
                 error)) {
    return false;
  }

  if (!settings.mnk_mode) settings.mnk_capture_mouse = true;
  settings.mnk_mode = true;
  settings.game_data_root = game_data_root;
  settings.resolution_scale = static_cast<int>(resolution_scale);
  settings.anisotropic_override = static_cast<int>(anisotropic_override);
  settings.monitor = static_cast<int>(monitor);
  settings.audio_device_sample_frames =
      static_cast<int>(audio_device_sample_frames);
  return ValidateLauncherSettings(settings, false, error);
}

bool ValidateLauncherSettings(const LauncherSettings& settings,
                              bool require_game_data, std::string& error) {
  error.clear();
  constexpr std::array<std::string_view, 4> kBackends = {
      "auto", "d3d12", "vulkan", "native"};
  constexpr std::array<std::string_view, 4> kResolutions = {
      "720p", "1080p", "1440p", "4k"};
  constexpr std::array<std::string_view, 3> kSwapPostEffects = {
      "none", "fxaa", "fxaa_extreme"};
  constexpr std::array<std::string_view, 2> kInputBackends = {"xinput", "sdl"};
  constexpr std::array<int, 4> kAudioBuffers = {0, 512, 1024, 2048};

  if (settings.game_data_root.empty()) {
    error = "Select the folder containing the extracted BFBC2 game files.";
    return false;
  }
  if (require_game_data) {
    std::error_code filesystem_error;
    if (!std::filesystem::is_regular_file(
            settings.game_data_root / "Default.xex", filesystem_error)) {
      error = "The selected game folder does not contain Default.xex.";
      return false;
    }
  }
  if (!Contains(kBackends, std::string_view(settings.gpu_backend))) {
    error = "Unknown graphics backend: " + settings.gpu_backend;
    return false;
  }
  if (!Contains(kResolutions, std::string_view(settings.resolution))) {
    error = "Unknown base resolution: " + settings.resolution;
    return false;
  }
  if (settings.resolution_scale < 1 || settings.resolution_scale > 3) {
    error = "Internal resolution scale must be between 1x and 3x.";
    return false;
  }
  if (settings.anisotropic_override < -1 ||
      settings.anisotropic_override > 5) {
    error = "Texture filtering override must be Default, Off, or 1x through 16x.";
    return false;
  }
  if (!Contains(kSwapPostEffects,
                std::string_view(settings.swap_post_effect))) {
    error = "Unknown post-process antialiasing mode: " +
            settings.swap_post_effect;
    return false;
  }
  if (settings.monitor < 0 || settings.monitor > 4) {
    error = "Monitor must be Auto or Monitor 1 through 4.";
    return false;
  }
  if (!Contains(kInputBackends, std::string_view(settings.input_backend))) {
    error = "Unknown controller backend: " + settings.input_backend;
    return false;
  }
  if (!Contains(kAudioBuffers, settings.audio_device_sample_frames)) {
    error = "Unsupported audio buffer size.";
    return false;
  }
  if (!settings.mnk_mode) {
    error = "Keyboard and mouse input must be enabled.";
    return false;
  }
  return true;
}

bool SaveLauncherSettings(const std::filesystem::path& config_path,
                          const LauncherSettings& settings, std::string& error) {
  if (!ValidateLauncherSettings(settings, true, error)) {
    return false;
  }

  toml::table config;
  std::error_code filesystem_error;
  if (std::filesystem::exists(config_path, filesystem_error)) {
    try {
      config = toml::parse_file(config_path.string());
    } catch (const toml::parse_error& parse_error) {
      error = "Could not parse the existing config; it was not overwritten: " +
              std::string(parse_error.description());
      return false;
    }
  } else if (filesystem_error) {
    error = "Could not inspect the existing config: " +
            filesystem_error.message();
    return false;
  }

  config.insert_or_assign("game_data_root", settings.game_data_root.string());
  config.insert_or_assign("gpu_backend", settings.gpu_backend);
  config.insert_or_assign("native_x_renderer",
                          settings.gpu_backend != "d3d12");
  config.insert_or_assign("resolution", settings.resolution);
  config.insert_or_assign("resolution_scale", settings.resolution_scale);
  config.insert_or_assign("draw_resolution_scale_x",
                          settings.resolution_scale);
  config.insert_or_assign("draw_resolution_scale_y",
                          settings.resolution_scale);
  config.insert_or_assign("anisotropic_override",
                          settings.anisotropic_override);
  config.insert_or_assign("swap_post_effect", settings.swap_post_effect);
  config.insert_or_assign("native_2x_msaa", settings.native_2x_msaa);
  config.insert_or_assign("texture_overrides", settings.texture_overrides);
  config.insert_or_assign("show_fps_counter", settings.show_fps_counter);
  config.insert_or_assign("fullscreen", settings.fullscreen);
  config.insert_or_assign("monitor", settings.monitor);
  config.insert_or_assign("vsync", settings.vsync);
  config.insert_or_assign("input_backend", settings.input_backend);
  config.insert_or_assign("audio_device_sample_frames",
                          settings.audio_device_sample_frames);
  config.insert_or_assign("mnk_mode", settings.mnk_mode);
  config.insert_or_assign("mnk_capture_mouse", settings.mnk_capture_mouse);

  return WriteConfigFile(config_path, config, error);
}

}  // namespace bfbc2
