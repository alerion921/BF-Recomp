#pragma once

#include <filesystem>
#include <string>

namespace bfbc2 {

struct LauncherSettings {
  std::filesystem::path game_data_root;
  std::string gpu_backend = "vulkan";
  std::string resolution = "720p";
  int resolution_scale = 2;
  int anisotropic_override = -1;
  std::string swap_post_effect = "none";
  bool native_2x_msaa = true;
  bool texture_overrides = true;
  bool show_fps_counter = false;
  bool fullscreen = true;
  int monitor = 0;
  bool vsync = false;
  std::string input_backend = "xinput";
  int audio_device_sample_frames = 0;
  bool mnk_mode = true;
  bool mnk_capture_mouse = true;
};

enum class LauncherMode {
  kNormal,
  kSkipSplash,
  kDirectMap,
};

struct LauncherLaunchOptions {
  LauncherMode mode = LauncherMode::kNormal;
  std::string campaign_level = "SP_01";
  bool skip_supported_intro = false;
  bool force_windowed = false;
  std::string native_render_mode = "off";
};

LauncherSettings DefaultLauncherSettings(
    const std::filesystem::path& executable_directory);

std::wstring BuildGameLaunchCommandLine(
    const std::filesystem::path& game_executable,
    const LauncherLaunchOptions& options = {});

bool ValidateLauncherLaunchOptions(const LauncherLaunchOptions& options,
                                   std::string& error);

bool LoadLauncherSettings(const std::filesystem::path& config_path,
                          const LauncherSettings& defaults,
                          LauncherSettings& settings, std::string& error);

bool ValidateLauncherSettings(const LauncherSettings& settings,
                              bool require_game_data, std::string& error);

bool SaveLauncherSettings(const std::filesystem::path& config_path,
                          const LauncherSettings& settings, std::string& error);

}  // namespace bfbc2
