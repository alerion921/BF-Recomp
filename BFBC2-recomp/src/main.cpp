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
#include <rex/logging.h>
#include <rex/path_settings.h>
#include <rex/settings_registry.h>
#include <rex/kernel/title_paths.h>
#include <rex/filesystem/file_system.h>
#include <rex/filesystem/mount.h>

#include "generated/default/bfbc2_recomp_init.h"

#include "bfbc2_frontend_settings.h"
#ifdef _WIN32
#include "bfbc2_host_diagnostics.h"
#endif
#include "bfbc2_package_manifest.h"
#include "bfbc2_pc_text.h"
#include "bfbc2_pc_ui.h"
#include "bfbc2_recomp_app.h"
#include "bfbc2_regpu_settings.h"
#ifdef BFBC2_HAS_NATIVE_X_RENDERER
#include <native_x_renderer/native_x_renderer.h>
#include "native_x_renderer_bfbc2.h"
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
REXCVAR_DEFINE_BOOL(bfbc2_smooth_match_camera, true, "BFBC2",
                    "Move the view between the 30 simulation ticks a second of multiplayer and Onslaught");
REXCVAR_DEFINE_INT32(bfbc2_menu_fps, 30, "BFBC2",
                     "Additional main menu frame limit (0 follows gameplay)").range(0, 240);
REXCVAR_DEFINE_STRING(
    direct_campaign_settings_level, "", "BFBC2/Debug",
    "Use an in-memory XenonGameSettings.cfg that loads SP_01 through SP_04 directly");
REXCVAR_DEFINE_STRING(bfbc2_gpu_system, "rexglue", "BFBC2/Debug",
                      "Graphics system: rexglue. Legacy regpu selections use ReXGlue.");
REXCVAR_DEFINE_STRING(user_profile_xuid, "", "BFBC2/Online", "Local launcher profile ID");
REXCVAR_DEFINE_BOOL(user_live_signed_in, false, "BFBC2/Online", "Emulate a local multiplayer profile");
REXCVAR_DEFINE_BOOL(mnk_capture_mouse, true, "BFBC2/Input", "Capture mouse during gameplay");
REXCVAR_DEFINE_BOOL(show_fps_counter, false, "BFBC2/Graphics", "Show rendered and presented FPS and active graphics effects");
REXCVAR_DEFINE_STRING(user_profile_name, "", "BFBC2/Online", "Launcher player name");
REXCVAR_DEFINE_DOUBLE(mnk_ads_sensitivity, 0.65, "BFBC2/Input", "Aim-down-sights multiplier")
    .range(0.0, 5.0);
REXCVAR_DEFINE_BOOL(mnk_invert_y, false, "BFBC2/Input", "Invert mouse pitch");
REXCVAR_DEFINE_BOOL(mnk_raw_aim, true, "BFBC2/Input", "Use raw infantry mouse aim");

REXCVAR_DEFINE_BOOL(bfbc2_engine_d3d_path, true, "BFBC2/Graphics",
                    "Make the engine set shaders and constants through the XDK Direct3D calls while "
                    "NativeXRenderer is active");
REXCVAR_DEFINE_INT32(bfbc2_dx_map_warmup, 384, "BFBC2/Graphics", "Maximum additional DX12 pipelines at startup")
    .range(0, 1024);
REXCVAR_DEFINE_BOOL(bfbc2_dx_dlss, false, "BFBC2/Graphics", "DX12 NVIDIA DLSS Super Resolution")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(bfbc2_dx_dlssg, false, "BFBC2/Graphics", "DX12 NVIDIA frame generation (2x)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(bfbc2_dx_adaptive_fg, false, "BFBC2/Graphics", "Prefer real frames above half the output cap")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(bfbc2_dx_quality, 3, "BFBC2/Graphics", "DX12 DLSS quality")
    .range(1, 3).lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(bfbc2_dx_sharpness, 0.3, "BFBC2/Graphics", "DX12 DLSS sharpening")
    .range(0.0, 1.0).lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(bfbc2_vk_upscaler, "off", "BFBC2/Graphics", "Vulkan temporal upscaler")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(bfbc2_vk_readback, "full", "BFBC2/Graphics", "ReXGlue Vulkan resolve readback")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_INT32(bfbc2_vk_quality, 1, "BFBC2/Graphics", "1 quality, 2 balanced, 3 performance")
    .range(1, 3).lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(bfbc2_vk_sharpness, 0.3, "BFBC2/Graphics", "Vulkan scene sharpening")
    .range(0.0, 1.0).lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(bfbc2_vk_fsr3fg, false, "BFBC2/Graphics", "Frame generation (FSR 3)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(bfbc2_vk_dlssg, false, "BFBC2/Graphics", "NVIDIA DLSS Frame Generation (2x)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {

// Shared across the host and both gameplay DLLs through the SDK registry.
// This state must never be restored from a previous session.
rex::SettingOwner timing_owner("bfbc2");
rex::Setting<bool> zoomed(&timing_owner, "zoomed", false, "ADS transition", rex::kNoSave);
rex::Setting<int32_t> active_upscaler(&timing_owner, "active_upscaler", 0, "Last presented upscaler", rex::kNoSave);
rex::Setting<int32_t> active_generator(&timing_owner, "active_generator", 0, "Last active generator", rex::kNoSave);
rex::Setting<double> presented_fps(&timing_owner, "presented_fps", 0, "Measured presentation rate", rex::kNoSave);
rex::Setting<int32_t> client_phase(&timing_owner, "client_phase", 0,
    "0 startup, 1 main menu, 2 gameplay or loading", rex::kNoSave);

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
    {"keybind_left_trigger", "RMB"},
    {"keybind_right_trigger", "LMB"},
    {"keybind_lstick_press", "Shift"},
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

bool RegisterGameplayTestSettings(rex::filesystem::IFileSystem& files) {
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

  rex::filesystem::MountEntry device;
  device.path = kGameplayTestSettingsDevice;
  device.source = directory;
  if (!files.Mount(device) || !files.Link(kGameSettingsPath, kTestSettingsPath)) {
    REXLOG_ERROR("Cannot mount gameplay-test settings '{}'", settings_path.string());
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

[[maybe_unused]] int CrtReportHook(int type, char *message, int *) {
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

rex::AppSysRequirements Bfbc2RecompApp::GetRequirements() const {
#ifdef BFBC2_HAS_NATIVE_X_RENDERER
  if (native_x_renderer::ToolModeRequested()) {
    auto& settings = REX_SETTINGS();
    (void)settings.SetText(rex::SettingLayer::kLock, "gpu.driver", "null");
    (void)settings.SetText(rex::SettingLayer::kLock, "ui.driver", "none");
    (void)settings.SetText(rex::SettingLayer::kLock, "hid.drivers", "");
    (void)settings.SetText(rex::SettingLayer::kLock, "apu.driver", "none");
    return rex::AppSysRequirements{};
  }
  if (native_x_renderer::Requested()) {
    (void)REX_SETTINGS().SetText(rex::SettingLayer::kLock, "gpu.driver", "native");
  }
#endif
  return rex::app::TitleApp::GetRequirements();
}

void Bfbc2RecompApp::OnRegisterModules(std::vector<rex::IModule*>& modules) {
  rex::app::TitleApp::OnRegisterModules(modules);
#ifdef BFBC2_HAS_NATIVE_X_RENDERER
  native_x_renderer::RegisterModules(modules);
#endif
}

rex::Result<void> Bfbc2RecompApp::OnConfigure(rex::SettingsRegistry& settings) {
  REX_TRY_VOID(rex::app::TitleApp::OnConfigure(settings));
  REX_TRY_VOID(settings.Register(timing_owner));
  // Migrate legacy launcher profiles before the SDK loads the TOML.
  settings.AddAlias("game_data_root", "title.game_root");
  settings.AddAlias("gpu_backend", "gpu.driver");
  // The SDK 0.15 title memory cap (480 MiB) is below what Battlefield's single-player levels
  // allocate while loading; unlimited matches the older runtime that ran them.
  REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "runtime.title_memory_mb", "0"));
  settings.AddAlias("vsync", "gpu.vsync");
  settings.AddAlias("anisotropic_override", "gpu.anisotropic_override");
  settings.AddAlias("audio_mute", "apu.mute");
  settings.AddAlias("draw_resolution_scale_x", "gpu.resolution_scale_x");
  settings.AddAlias("draw_resolution_scale_y", "gpu.resolution_scale_y");
  settings.AddAlias("d3d12_submit_on_primary_buffer_end", "gpu.d3d12.submit_on_primary_buffer_end");
  settings.AddAlias("vulkan_pipeline_creation_threads", "gpu.vulkan.pipeline_creation_threads");
  for (const char* key : {"monitor", "resolution", "fullscreen"})
    settings.AddAlias(key, std::string("ui.") + key);
  for (const char* key : {"present_dither", "present_letterbox", "swap_post_effect",
                          "readback_resolve", "async_shader_compilation", "native_2x_msaa",
                          "texture_cache_memory_limit_soft", "texture_cache_memory_limit_hard"})
    settings.AddAlias(key, std::string("gpu.xenos.") + key);
#ifdef BFBC2_HAS_NATIVE_X_RENDERER
  REX_TRY_VOID(native_x_renderer::RegisterSettings(settings));
  native_x_renderer::SetProfile(bfbc2::NativeXRendererProfile());
#endif
  return rex::Ok();
}

rex::Result<void> Bfbc2RecompApp::OnInit() {
#ifdef BFBC2_HAS_NATIVE_X_RENDERER
  if (native_x_renderer::ToolModeRequested()) {
    const auto game_root = GetTitleRuntime().GetTitlePaths().game_root.Get();
    const auto cache_root = REX_PATHS().cache_root.Get();
    const int code = native_x_renderer::RunToolMode(bfbc2::NativeXRendererProfile(), game_root, cache_root);
    rex::app::RequestShutdown(code);
    return rex::Ok();
  }
  REXLOG_INFO("{}", native_x_renderer::Describe());
#endif
#ifdef _WIN32
  bfbc2::SetAbortReportDirectory(log_root.Get());
#endif
  // Title defaults sit below explicit TOML, environment and CLI values.
  // NativeXRenderer owns its resolves and does not use the Xenos setting.
  auto& registry = REX_SETTINGS();
  const auto backend = registry.Find("gpu.driver");
  if (backend) {
    const auto api = (*backend)->GetText();
    if (api == "vulkan" || api == "d3d12" || api == "any") {
      const bool full = api == "vulkan" && REXCVAR_GET(bfbc2_vk_readback) != "fast";
      REX_TRY_VOID(registry.SetText(rex::SettingLayer::kTitle, "gpu.xenos.readback_resolve",
                                    full ? "full" : "fast"));
      const auto active = registry.Find("gpu.xenos.readback_resolve");
      REXLOG_INFO("BC2 {} resolve readback: {}", api,
                  active ? (*active)->GetText() : (full ? "full (pending)" : "fast (pending)"));
    }
  }
  ApplyPcKeybindDefaults();
#ifdef BFBC2_HAS_NATIVE_X_RENDERER
  bfbc2::pc_ui::Install(REX_PATHS().cache_root.Get());
#endif
  if (REXCVAR_GET(bfbc2_gpu_system) == "regpu") {
    REXLOG_WARN("Legacy ReGPU selection ignored. Using ReXGlue.");
    rex::cvar::SetFlagByName("bfbc2_gpu_system", "rexglue");
  }
  return rex::Ok();
}

rex::Result<void> Bfbc2RecompApp::OnTitleLaunch(rex::kernel::TitleRuntime& title) {
  REX_TRY_VOID(client_phase.Set(rex::SettingLayer::kRuntime, 0));
  auto& files = title.GetFileSystem();
  const auto game_root = title.GetTitlePaths().game_root.Get();
  const auto& paths = REX_PATHS();
  const auto fail = [](std::string message) {
    return rex::Err(rex::ErrorCategory::kRuntime, std::move(message));
  };
  const std::string direct = REXCVAR_GET(direct_campaign_settings_level);
  const bool normal = REXCVAR_GET(normal_frontend_settings);
  const auto level = REXCVAR_GET(campaign_level);
  if (int(!REXCVAR_GET(gameplay_test_settings_root).empty()) + normal + !direct.empty() > 1)
    return fail("Only one BFBC2 settings overlay may be used");
  if (!direct.empty() && level != direct)
    return fail("campaign_level must match direct_campaign_settings_level");
  if (!RegisterGameplayTestSettings(files))
    return fail("Cannot register isolated gameplay-test settings");
  std::string error;
  if (normal && !bfbc2::MountNormalFrontendSettings(
          files, game_root, bfbc2::OnlineSettingsDirectives(), error))
    return fail("Cannot use normal frontend settings: " + error);
  if (!direct.empty() && !bfbc2::MountDirectCampaignSettings(files, game_root, direct, error))
    return fail("Cannot use direct campaign settings: " + error);
  if (!level.empty()) {
    if (level.size() != 5) return fail("campaign_level must look like SP_02");
    std::string overlay = "levels/" + level;
    for (char& c : overlay) c = char(std::tolower(static_cast<unsigned char>(c)));
    rex::cvar::SetFlagByName("package_overlay_level", overlay);
  }

  const auto has_module = []([[maybe_unused]] std::string_view variant) {
#ifdef BFBC2_DLC_ENTRY
    return variant == "game.xex#" BFBC2_DLC_ENTRY;
#else
    return false;
#endif
  };
  if (!bfbc2::RegisterPackageManifestAliases(files, game_root, paths.user_root.Get(),
          paths.cache_root.Get(), has_module, &package_view_))
    return fail("Cannot register BFBC2 package-manifest aliases");
  if (!bfbc2::pc_text::Install(files, game_root, error))
    REXLOG_WARN("PC prompt text overlay unavailable: {}", error);

  if (REXCVAR_GET(skip_splash) && !package_view_.dlc_version) {
    auto& memory = title.GetGuestMemory();
    auto path = memory.GetWritableSpan(kLauncherModulePathAddress, sizeof(kSplashModulePath));
    if (!path || std::memcmp(path->data(), kSplashModulePath, path->size()))
      return fail("Unexpected Default.xex splash path");
    std::memset(path->data(), 0, path->size());
    std::memcpy(path->data(), kGameModulePath, sizeof(kGameModulePath));
  } else if (REXCVAR_GET(skip_splash)) {
    REXLOG_WARN("Keeping the splash path so Default.xex can select the DLC executable");
  }

  std::function<void(bfbc2::PrivatePage)> show_private;
  if (auto* ui = FindUI()) {
    dialog_ = std::make_shared<bfbc2::RuntimeSettingsDialog>(paths.config_file.Get(), online_);
    dialog_guard_ = ui->AddDialog(*dialog_);
    show_private = [ui, weak = std::weak_ptr(dialog_), this](bfbc2::PrivatePage page) {
      ui->PostTask([weak, this, page] {
        if (auto dialog = weak.lock()) dialog->ShowPrivate(online_, page);
      });
    };
  }
  online_.Start(&title, package_view_, std::move(show_private));
  return rex::Ok();
}

void Bfbc2RecompApp::OnTitleUnload(rex::kernel::TitleRuntime&) {
  online_.Shutdown();
  dialog_guard_ = {};
  dialog_.reset();
  package_view_ = {};
}

REX_TITLE_APP(Bfbc2RecompApp)
