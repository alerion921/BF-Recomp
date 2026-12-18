// bfbc2_recomp - ReXGlue Recompiled Project

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <string>
#include <exception>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <crtdbg.h>
#endif

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/filesystem/devices/host_path_device.h>
#include <rex/filesystem/vfs.h>
#include <rex/ui/keybinds.h>

#include "generated/default/bfbc2_recomp_init.h"

#include "bfbc2_frontend_settings.h"
#ifdef _WIN32
#include "bfbc2_host_diagnostics.h"
#endif
#include "bfbc2_package_manifest.h"
#include "bfbc2_recomp_app.h"
#include "bfbc2_regpu_settings.h"
#if BFBC2_HAS_REGPU
#include "bfbc2_regpu_graphics_system.h"
#include "bfbc2_regpu_menu.h"
#include <rex/ui/window.h>
#endif

REXCVAR_DEFINE_STRING(campaign_level, "", "BFBC2/Debug",
                      "Start this single-player level instead of SP_01, e.g. SP_02 "
                      "(also selects the matching package overlay)");
REXCVAR_DEFINE_BOOL(skip_splash, false, "BFBC2/Debug",
                    "Skip Splash.xex and load Game.xex directly");
REXCVAR_DEFINE_STRING(gameplay_test_settings_root, "", "BFBC2/Debug",
                      "Directory containing the isolated gameplay-test XenonGameSettings.cfg");
REXCVAR_DEFINE_BOOL(normal_frontend_settings, false, "BFBC2",
                    "Use a menu-enabled in-memory copy of XenonGameSettings.cfg");
REXCVAR_DEFINE_BOOL(bfbc2_realtime_frames, true, "BFBC2",
                    "Use elapsed time for client frames while keeping the original simulation rate");
REXCVAR_DEFINE_INT32(bfbc2_menu_fps, 30, "BFBC2",
                     "Additional main menu frame limit (0 follows gameplay)").range(0, 240);
REXCVAR_DEFINE_STRING(
    direct_campaign_settings_level, "", "BFBC2/Debug",
    "Use an in-memory XenonGameSettings.cfg that loads SP_01 through SP_04 directly");
REXCVAR_DEFINE_STRING(bfbc2_gpu_system, "rexglue", "BFBC2/Debug",
                      "Graphics system: rexglue. Legacy regpu selections use ReXGlue.");
// Separate keys keep old ReGPU profiles from silently enabling effects.
REXCVAR_DEFINE_BOOL(bfbc2_dx_dlss, false, "BFBC2/Graphics", "DX12 NVIDIA DLSS Super Resolution")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(bfbc2_dx_dlssg, false, "BFBC2/Graphics", "DX12 NVIDIA frame generation (2x)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(bfbc2_dx_adaptive_fg, false, "BFBC2/Graphics", "Prefer real frames above half the output cap")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(bfbc2_dx_map_warmup, 384, "BFBC2/Graphics", "Maximum additional DX12 map pipelines at startup")
    .range(0, 1024).lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_INT32(bfbc2_dx_quality, 3, "BFBC2/Graphics", "DX12 DLSS quality")
    .range(1, 3).lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(bfbc2_dx_sharpness, 0.3, "BFBC2/Graphics", "DX12 DLSS sharpening")
    .range(0.0, 1.0).lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(bfbc2_vk_upscaler, "off", "BFBC2/Graphics", "Vulkan temporal upscaler")
    .allowed({"off", "dlss", "dlaa", "fsr3", "fsr3_native"})
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(bfbc2_vk_quality, 1, "BFBC2/Graphics", "1 quality, 2 balanced, 3 performance")
    .range(1, 3).lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(bfbc2_vk_sharpness, 0.3, "BFBC2/Graphics", "Vulkan scene sharpening")
    .range(0.0, 1.0).lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(bfbc2_vk_fsr3fg, false, "BFBC2/Graphics", "Frame generation (FSR 3)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(bfbc2_vk_dlssg, false, "BFBC2/Graphics", "NVIDIA DLSS Frame Generation (2x)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {

#if BFBC2_HAS_REGPU
constexpr bool kReGpuCompiled = true;
#else
constexpr bool kReGpuCompiled = false;
#endif

constexpr uint32_t kLauncherModulePathAddress = 0x82000670;
constexpr char kSplashModulePath[] = "GAME:\\splash";
constexpr char kGameModulePath[] = "GAME:\\game";
constexpr char kGameplayTestSettingsDevice[] = "\\Device\\Bfbc2GameplayTestSettings";
constexpr char kGameSettingsPath[] = "\\Device\\Harddisk0\\Partition1\\XenonGameSettings.cfg";
constexpr char kTestSettingsPath[] =
    "\\Device\\Bfbc2GameplayTestSettings\\XenonGameSettings.cfg";

static_assert(sizeof(kGameModulePath) <= sizeof(kSplashModulePath));

// Bad Company 2's PC layout over the SDK's generic keyboard pad. A bind the
// player has changed keeps their value. The game's controller actions:
// A jump, B use/enter, X reload, Y switch weapon, LB grenade, RB melee,
// right-stick click crouch, Back scoreboard/spot, d-pad gadgets.
struct PcKeybind {
  const char* cvar;
  const char* keys;
};
constexpr PcKeybind kPcKeybinds[] = {
    {"keybind_a", "Space, Return"},
    {"keybind_b", "E, Backspace"},
    {"keybind_x", "R"},
    {"keybind_y", "1, 2, WheelUp, WheelDown"},
    {"keybind_left_shoulder", "G"},
    {"keybind_right_shoulder", "F, V"},
    {"keybind_rstick_press", "C, Control"},
    {"keybind_dpad_up", "Up, T"},
    {"keybind_dpad_left", "Left, 3"},
    {"keybind_dpad_right", "Right, 4"},
    {"keybind_dpad_down", "Down, 5"},
    {"keybind_back", "Tab, Q"},
    {"keybind_start", "Escape"},
};

void ApplyPcKeybindDefaults() {
  for (const PcKeybind& bind : kPcKeybinds) {
    if (!rex::cvar::HasNonDefaultValue(bind.cvar)) {
      rex::cvar::SetFlagByName(bind.cvar, bind.keys);
    }
  }
}

bool RegisterGameplayTestSettings(rex::Runtime& runtime) {
  const std::string settings_root = REXCVAR_GET(gameplay_test_settings_root);
  if (settings_root.empty()) {
    return true;
  }

  const std::filesystem::path directory(settings_root);
  const auto settings_path = directory / "XenonGameSettings.cfg";
  std::error_code error;
  if (!std::filesystem::is_regular_file(settings_path, error)) {
    REXLOG_ERROR("Cannot use gameplay-test settings '{}': {}", settings_path.string(),
                 error ? error.message() : "not a regular file");
    return false;
  }

  auto* file_system = runtime.file_system();
  if (!file_system) {
    REXLOG_ERROR("Cannot mount gameplay-test settings without a VFS");
    return false;
  }
  auto device = std::make_unique<rex::filesystem::HostPathDevice>(
      kGameplayTestSettingsDevice, directory, true);
  if (!device->Initialize() || !file_system->RegisterDevice(std::move(device)) ||
      !file_system->RegisterSymbolicLink(kGameSettingsPath, kTestSettingsPath)) {
    REXLOG_ERROR("Cannot mount gameplay-test settings '{}'", settings_path.string());
    return false;
  }

  auto* entry = file_system->ResolvePath("game:\\XenonGameSettings.cfg");
  if (!entry || entry->device()->mount_path() != kGameplayTestSettingsDevice) {
    REXLOG_ERROR("Gameplay-test settings alias does not resolve to '{}'", settings_path.string());
    return false;
  }
  REXLOG_INFO("Using isolated gameplay-test settings '{}'", settings_path.string());
  return true;
}

#ifdef _WIN32
using bfbc2::WriteAbortReport;

void AbortSignalHandler(int) {
  WriteAbortReport("SIGABRT", nullptr);
  _exit(3);
}

int CrtReportHook(int type, char *message, int *) {
  if (type == _CRT_ASSERT || type == _CRT_ERROR) {
    WriteAbortReport(type == _CRT_ASSERT ? "CRT assert" : "CRT error", message);
  }
  return FALSE;
}

struct AbortDiagnostics {
  AbortDiagnostics() {
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    std::signal(SIGABRT, AbortSignalHandler);
    std::set_terminate([] {
      WriteAbortReport("std::terminate", nullptr);
      std::abort();
    });
    _CrtSetReportHook(CrtReportHook);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
  }
} g_abort_diagnostics;
#endif

} // namespace

void Bfbc2RecompApp::OnPostInitLogging() {
  // Older launcher profiles enabled placeholder draws. Apply the BC2 policy
  // before graphics setup, including when a legacy config explicitly opted in.
  if (rex::cvar::Query<bool>("async_shader_compilation")) {
    rex::cvar::SetFlagByName("async_shader_compilation", "false");
    REXLOG_WARN("BC2 disabled async shader compilation to wait for complete draws");
  }
#ifdef _WIN32
  // Keep abort reports beside the runtime log: the --log_file folder, or
  // ReXGlue's default logs folder beside the executable.
  const std::string log_file = rex::cvar::Query<std::string>("log_file");
  std::error_code error;
  const std::filesystem::path report_dir =
      log_file.empty()
          ? rex::filesystem::GetAppRootFolder() / "logs"
          : std::filesystem::absolute(std::filesystem::path(log_file), error).parent_path();
  if (!error && !report_dir.empty()) {
    bfbc2::SetAbortReportDirectory(report_dir);
  }
#endif
}

void Bfbc2RecompApp::OnPreSetup(rex::RuntimeConfig &config) {
  const std::string gpu_system = REXCVAR_GET(bfbc2_gpu_system);
  const std::string gpu_backend = rex::cvar::Query<std::string>("gpu_backend");
  if (gpu_backend == "vulkan" || gpu_backend == "d3d12" || gpu_backend == "auto") {
    // Keep presentation on the UI thread with or without F1/F2. Otherwise
    // the interpolation delay stalls the next frame on the command processor.
    rex::cvar::SetFlagByName("host_present_from_non_ui_thread", "false");
  }
  if (gpu_backend == "vulkan" && REXCVAR_GET(bfbc2_vk_upscaler) == "off") {
    if (REXCVAR_GET(bfbc2_vk_dlssg) || REXCVAR_GET(bfbc2_vk_fsr3fg))
      REXLOG_INFO("BC2 frame generation inactive because temporal upscaling is off");
  } else if (gpu_backend == "d3d12" && REXCVAR_GET(bfbc2_dx_dlssg) && !REXCVAR_GET(bfbc2_dx_dlss)) {
    REXLOG_INFO("BC2 DX12 frame generation inactive because DLSS is off");
  }
  const std::string native_render_mode =
      rex::cvar::Query<std::string>("bfbc2_native_render_mode");
  std::string error;
  const auto system = bfbc2::ResolveGpuSystem(
      {gpu_system, gpu_backend, native_render_mode, kReGpuCompiled}, error);
  if (!system) {
    REX_FATAL("{}", error);
    return;
  }
  gpu_system_ = *system;
  if (gpu_system == "regpu" && gpu_system_ == bfbc2::GpuSystem::kReXGlue) {
    REXLOG_WARN("Legacy bfbc2_gpu_system=regpu selected. Using ReXGlue instead.");
    rex::cvar::SetFlagByName("bfbc2_gpu_system", "rexglue");
  }
  if (gpu_system_ != bfbc2::GpuSystem::kReGpu) {
    return;
  }
#if BFBC2_HAS_REGPU
  config.graphics = std::make_unique<bfbc2::ReGpuGraphicsSystem>();
  REXLOG_INFO("bfbc2_gpu_system=regpu: ReGPU {} replaces the ReXGlue graphics system",
              bfbc2::ReGpuRevision());
#else
  (void)config;
#endif
}

void Bfbc2RecompApp::OnPostLoadXexImage() {
  ApplyPcKeybindDefaults();

  const std::string settings_root = REXCVAR_GET(gameplay_test_settings_root);
  const bool normal_frontend = REXCVAR_GET(normal_frontend_settings);
  const std::string direct_campaign =
      REXCVAR_GET(direct_campaign_settings_level);
  const unsigned settings_modes = static_cast<unsigned>(!settings_root.empty()) +
                                  static_cast<unsigned>(normal_frontend) +
                                  static_cast<unsigned>(!direct_campaign.empty());
  if (settings_modes > 1) {
    REX_FATAL("Gameplay-test, normal-frontend, and direct-campaign settings "
              "overlays are mutually exclusive");
    return;
  }

  if (!RegisterGameplayTestSettings(*runtime())) {
    REX_FATAL("Cannot register isolated gameplay-test settings");
    return;
  }

  if (normal_frontend) {
    auto* file_system = runtime()->file_system();
    std::string error;
    if (!file_system ||
        !bfbc2::MountNormalFrontendSettings(*file_system, runtime()->game_data_root(),
                                            bfbc2::OnlineSettingsDirectives(), error)) {
      REX_FATAL("Cannot use normal frontend settings: {}",
                file_system ? error : "VFS is unavailable");
      return;
    }
    REXLOG_INFO("Using a menu-enabled in-memory copy of XenonGameSettings.cfg");
  } else if (!direct_campaign.empty()) {
    auto* file_system = runtime()->file_system();
    std::string error;
    if (!file_system ||
        !bfbc2::MountDirectCampaignSettings(
            *file_system, runtime()->game_data_root(), direct_campaign, error)) {
      REX_FATAL("Cannot use direct-campaign settings: {}",
                file_system ? error : "VFS is unavailable");
      return;
    }
    REXLOG_INFO("Using an in-memory XenonGameSettings.cfg for '{}'",
                direct_campaign);
  }

  const std::string campaign_level = REXCVAR_GET(campaign_level);
  if (!direct_campaign.empty() && campaign_level != direct_campaign) {
    REX_FATAL("--campaign_level must match --direct_campaign_settings_level "
              "(got '{}' and '{}')",
              campaign_level, direct_campaign);
    return;
  }
  if (!campaign_level.empty()) {
    if (campaign_level.size() != 5) {
      REX_FATAL("--campaign_level must look like SP_02 (got '{}')", campaign_level);
      return;
    }
    std::string overlay = "levels/" + campaign_level;
    for (char &c : overlay) {
      c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    rex::cvar::SetFlagByName("package_overlay_level", overlay);
  }

  if (!bfbc2::RegisterPackageManifestAliases(*runtime(), &package_view_)) {
    REX_FATAL("Cannot register BFBC2 package-manifest aliases");
    return;
  }
#if BFBC2_HAS_REGPU
  if (gpu_system_ == bfbc2::GpuSystem::kReGpu) {
    bfbc2::ConfigureReGpuStaticShaderScan(
        package_view_, runtime()->game_data_root(),
        rex::cvar::Query<std::string>("package_overlay_level"));
  }
#endif

  if (!measurement_digest_.Start(
          *runtime(), gpu_system_ == bfbc2::GpuSystem::kReXGlue)) {
    REX_FATAL("Cannot initialize BFBC2 measurement digests");
    return;
  }

  if (gpu_system_ == bfbc2::GpuSystem::kReGpu) {
    REXLOG_INFO("ReGPU selected: the BFBC2 native renderer, draw observers, and texture "
                "overrides are not registered; they hook ReXGlue's command processor and "
                "texture cache, which do not run under ReGPU");
  } else if (!native_renderer_.Start(*runtime(), package_view_)) {
    REX_FATAL("Cannot initialize the BFBC2 native renderer");
    return;
  }

  if (!REXCVAR_GET(skip_splash)) {
    return;
  }
  if (package_view_.dlc_version != 0) {
    REXLOG_WARN("--skip_splash ignored: Default.xex runs the downloadable content package's "
                "game.xex, which the splash path rewrite would replace with the disc's");
    return;
  }

  char *module_path =
      runtime()->memory()->TranslateVirtual<char *>(kLauncherModulePathAddress);
  if (std::memcmp(module_path, kSplashModulePath, sizeof(kSplashModulePath)) !=
      0) {
    REX_FATAL("Cannot apply --skip_splash: launcher path at 0x{:08X} does not "
              "match '{}'",
              kLauncherModulePathAddress, kSplashModulePath);
    return;
  }

  std::memset(module_path, 0, sizeof(kSplashModulePath));
  std::memcpy(module_path, kGameModulePath, sizeof(kGameModulePath));
  REXLOG_INFO("--skip_splash enabled: Default.xex will load Game.xex directly");
}

void Bfbc2RecompApp::OnPostLaunchModule(rex::system::XThread *thread) {
  if (!native_renderer_.OnPostLaunchModule()) {
    REX_FATAL("Cannot install BFBC2 native frame capture hooks");
    return;
  }
  std::function<void(bfbc2::PrivatePage)> show_private;
  if (runtime_settings_dialog_) {
    show_private = [this](bfbc2::PrivatePage page) {
      app_context().CallInUIThreadDeferred([this, page] {
        if (runtime_settings_dialog_) runtime_settings_dialog_->ShowPrivate(online_, page);
      });
    };
  }
  online_.Start(runtime(), package_view_, std::move(show_private));
  if (package_view_.dlc_version != 0) {
    // The gameplay-test tooling hooks fixed addresses in the disc's Game.xex.
    REXLOG_INFO("Gameplay-test tooling is disabled while downloadable content version {} "
                "is active",
                package_view_.dlc_version);
    return;
  }
  gameplay_test_.Start(runtime(), thread);
}

void Bfbc2RecompApp::OnPreLaunchModule() {
#if BFBC2_HAS_REGPU
  if (gpu_system_ == bfbc2::GpuSystem::kReGpu && window()) {
    bfbc2::InstallReGpuMenu(window()->GetNativeWindowHandle(),
        rex::filesystem::GetAppRootFolder() / "bfbc2_recomp.toml");
  }
#endif
}

void Bfbc2RecompApp::OnCreateDialogs(rex::ui::ImGuiDrawer *drawer) {
  if (drawer) {
    const auto config_path =
        rex::filesystem::GetAppRootFolder() / "bfbc2_recomp.toml";
    runtime_settings_dialog_ =
        std::make_unique<bfbc2::RuntimeSettingsDialog>(drawer, config_path);
    rex::ui::RegisterBind(
        "bind_bfbc2_runtime_settings", "F1",
        "Toggle the BFBC2 runtime settings menu", [this] {
          if (runtime_settings_dialog_) {
            runtime_settings_dialog_->Toggle();
          }
        });
  }
  if (bfbc2::SurveyDialog::Enabled() && drawer) {
    survey_dialog_ = std::make_unique<bfbc2::SurveyDialog>(drawer, native_renderer_);
  }
  rex::ui::RegisterBind("bind_bfbc2_online", "F9",
                        "Open Private Game or start the launcher's host/join request",
                        [this] { online_.Trigger(); });
}

void Bfbc2RecompApp::OnShutdown() {
#if BFBC2_HAS_REGPU
  bfbc2::RemoveReGpuMenu();
  // Before the window goes away: stop and join ReGPU while its guest runtime,
  // D3D12 device, and swap chain are still valid.
  if (auto *regpu = runtime() ? dynamic_cast<bfbc2::ReGpuGraphicsSystem *>(
                                    runtime()->graphics_system())
                              : nullptr) {
    regpu->BeginShutdown();
  }
#endif
  measurement_digest_.Shutdown();
  rex::ui::UnregisterBind("bind_bfbc2_runtime_settings");
  rex::ui::UnregisterBind("bind_bfbc2_online");
  online_.Shutdown();
  runtime_settings_dialog_.reset();
  survey_dialog_.reset();
  native_renderer_.Shutdown();
  gameplay_test_.Shutdown();
}

REX_DEFINE_APP(bfbc2_recomp, Bfbc2RecompApp::Create)
