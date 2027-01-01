// bfbc2_recomp - ReXGlue Recompiled Project

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <string>
#include <exception>
#include <vector>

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
#include <rex/hid/input_system.h>
#include <rex/logging.h>
#include <rex/path_settings.h>
#include <rex/settings_registry.h>
#include <rex/kernel/title_paths.h>
#include <rex/filesystem/file_system.h>
#include <rex/filesystem/mount.h>
#include <rex/ui/ui_system.h>

#include "generated/default/bfbc2_recomp_init.h"

#include "bfbc2_keybinds.h"
#include "bfbc2_frontend_settings.h"
#ifdef _WIN32
#include "bfbc2_host_diagnostics.h"
#endif
#include "bfbc2_compass.h"
#include "bfbc2_game_font.h"
#include "bfbc2_game_images.h"
#include "bfbc2_level_movie.h"
#include "bfbc2_armory.h"
#include "bfbc2_map_packs.h"
#include "bfbc2_game_text.h"
#include "bfbc2_host.h"
#include "bfbc2_install.h"
#include "bfbc2_online.h"
#include "bfbc2_package_manifest.h"
#include "bfbc2_pc_text.h"
#include "bfbc2_sharp_text.h"
#include "bfbc2_profiler.h"
#include "bfbc2_pc_ui.h"
#include "bfbc2_recomp_app.h"
#include "bfbc2_regpu_settings.h"
#include "bfbc2_shader_archives.h"
#include "bfbc2_standard_settings.h"
#ifdef BFBC2_HAS_NATIVE_X_RENDERER
#include <native_x_renderer/native_x_renderer.h>
#include "native_x_renderer_bfbc2.h"
#endif
// Before anything of the program opens a file or a window.
[[maybe_unused]] static const bool g_alone = [] {
  bfbc2::install::WaitForThatBefore();
  return true;
}();
REXCVAR_DEFINE_STRING(campaign_level, "", "BFBC2/Debug",
                      "Start this single-player level instead of SP_01, e.g. SP_02 "
                      "(also selects the matching package overlay)");
REXCVAR_DEFINE_BOOL(skip_splash, false, "BFBC2",
                    "Skip the intro and open the menu with the installed content");
REXCVAR_DEFINE_STRING(gameplay_test_settings_root, "", "BFBC2/Debug",
                      "Directory containing the isolated gameplay-test XenonGameSettings.cfg");
REXCVAR_DEFINE_BOOL(normal_frontend_settings, false, "BFBC2",
                    "Use a menu-enabled in-memory copy of XenonGameSettings.cfg");
REXCVAR_DEFINE_BOOL(bfbc2_realtime_frames, true, "BFBC2",
                    "Use elapsed time for client frames while keeping the original simulation rate");
REXCVAR_DEFINE_BOOL(bfbc2_smooth_match_camera, true, "BFBC2",
                    "Move the view between the 30 simulation ticks a second of multiplayer and Onslaught");
REXCVAR_DEFINE_BOOL(bfbc2_smooth_match_objects, true, "BFBC2",
                    "Move soldiers, bots, vehicles, weapons and effects between those ticks as well");
REXCVAR_DEFINE_BOOL(bfbc2_match_physics_time, true, "BFBC2",
                    "Give TU6 client physics the elapsed simulation time for ragdolls in high-FPS matches");
REXCVAR_DEFINE_BOOL(bfbc2_effects_tick, true, "BFBC2",
                    "Particles (smoke, fire, dust, explosions) step with the 30 simulation ticks a second, as at 30 FPS "
                    "(BF1943 Reborn's bf_effects_tick): no speed-up or flicker of effects at high frame rates");
REXCVAR_DEFINE_DOUBLE(bfbc2_fov, 0.0, "BFBC2",
                      "Degrees added to the camera's field of view (0 the game's own; aiming and scopes keep their zoom)")
    .range(0.0, 55.0);
REXCVAR_DEFINE_DOUBLE(bfbc2_vehicle_fov, 0.0, "BFBC2",
                      "Degrees added to the field of view while driving or at a vehicle's gun (0 the game's own)")
    .range(0.0, 55.0);
REXCVAR_DEFINE_DOUBLE(bfbc2_camera_shake, 1.0, "BFBC2",
                      "Camera shake strength from hits and blasts (1 the game's own, 0 none)")
    .range(0.0, 2.0);
REXCVAR_DEFINE_BOOL(bfbc2_head_bob, true, "BFBC2", "The view bobs when the soldier walks and runs");
REXCVAR_DEFINE_BOOL(bfbc2_turn_tilt, true, "BFBC2", "The view tilts when the soldier turns fast");
REXCVAR_DEFINE_STRING(bfbc2_shadows, "game", "BFBC2",
                      "Game shadows on or off (game keeps Render.ShadowsEnable as configured)")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_STRING(bfbc2_nice_shadows, "game", "BFBC2",
                      "Higher-quality game shadows (game keeps Render.NiceShadowsEnable as configured)")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_DOUBLE(bfbc2_shadow_distance, 0.0, "BFBC2",
                      "WorldRender.ShadowmapViewDistance (0 keeps the game's own value)")
    .range(0.0, 400.0)
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
// Not bfbc2_object_distance any more: what was chosen there was chosen while it did nothing on converted maps.
REXCVAR_DEFINE_DOUBLE(bfbc2_object_range, 1.0, "BFBC2",
                      "How far away objects are drawn, times the map's own distances")
    .range(0.5, 2.0);
REXCVAR_DEFINE_STRING(bfbc2_reflections, "game", "BFBC2",
                      "The world in shiny surfaces: off or game")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_STRING(bfbc2_blood, "more", "BFBC2",
                      "Blood on hits: off, game (small and nearly black) or more (redder, larger, longer)")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_STRING(bfbc2_motion_blur, "game", "BFBC2",
                      "Game motion blur (game keeps Render.BlurEnable as configured)")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_STRING(bfbc2_foreground_blur, "game", "BFBC2",
                      "Game foreground blur (game keeps Render.ForegroundBlurEnable as configured)")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_STRING(bfbc2_plant_wind, "game", "BFBC2",
                      "Overgrowth wind animation (game keeps Overgrowth.WindEnable as configured)")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_DOUBLE(bfbc2_fog, 1.0, "BFBC2",
                      "Weather fog density scale (1 the game's own, 0 disables fog)")
    .range(0.0, 2.0);
REXCVAR_DEFINE_STRING(bfbc2_clouds, "game", "BFBC2",
                      "Weather cloud layers (game keeps the weather's own setting)");
REXCVAR_DEFINE_STRING(bfbc2_sky, "game", "BFBC2",
                      "Weather skydome (game keeps the weather's own setting; Off also hides clouds)");
REXCVAR_DEFINE_DOUBLE(bfbc2_sun, 1.0, "BFBC2",
                      "Weather sun intensity scale (1 the game's own, 0 disables the sun)")
    .range(0.0, 2.0);
REXCVAR_DEFINE_STRING(bfbc2_precipitation, "on", "BFBC2",
                      "Ambient rain and snow emitters (Off stops them; existing particles fade)");
REXCVAR_DEFINE_BOOL(bfbc2_hold_to_aim, true, "BFBC2", "Hold to aim with a personal weapon. Off toggles aim on each press.");
REXCVAR_DEFINE_BOOL(bfbc2_hold_to_crouch, true, "BFBC2", "Hold to crouch on foot. Off toggles crouch on each press.");
REXCVAR_DEFINE_DOUBLE(bfbc2_vehicle_mouse_sensitivity, 1.0, "BFBC2",
                      "Legacy starting sensitivity for aircraft, UAVs and vehicle cameras")
    .range(0.1, 5.0);
REXCVAR_DEFINE_DOUBLE(bfbc2_helicopter_sensitivity, 1.0, "BFBC2", "Pilot pitch and roll. Also applies to aircraft with the same flight controls.")
    .range(0.1, 5.0);
REXCVAR_DEFINE_DOUBLE(bfbc2_uav_sensitivity, 1.0, "BFBC2", "Mouse aim while operating a UAV.")
    .range(0.1, 5.0);
REXCVAR_DEFINE_DOUBLE(bfbc2_vehicle_camera_sensitivity, 1.0, "BFBC2", "Free look in vehicles without a turret.")
    .range(0.1, 5.0);
REXCVAR_DEFINE_DOUBLE(bfbc2_turret_sensitivity, 1.0, "BFBC2", "Ground and boat driver turret mouse sensitivity")
    .range(0.1, 5.0);
REXCVAR_DEFINE_DOUBLE(bfbc2_gunner_sensitivity, 1.0, "BFBC2", "Mounted gunner mouse sensitivity")
    .range(0.1, 5.0);
REXCVAR_DEFINE_BOOL(bfbc2_vehicle_invert_y, false, "BFBC2", "Invert the mouse's vertical axis in vehicles");
// Register the same defaults that the DLLs and the in-game reset buttons use.
static const bool vehicle_keys_registered = [] {
  for (const auto& action : bfbc2::keybinds::kVehicleActions) {
    rex::cvar::Registered<std::string> setting{
        rex::cvar::Definition<std::string>(action.cvar, action.keys, action.label)};
  }
  for (const auto& action : bfbc2::keybinds::kActions) {
    if (!std::string_view(action.cvar).starts_with("bfbc2_")) continue;  // the others are the input system's
    rex::cvar::Registered<std::string> setting{
        rex::cvar::Definition<std::string>(action.cvar, action.keys, action.label)};
  }
  return true;
}();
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
REXCVAR_DEFINE_STRING(user_profile_given, "", "BFBC2/Online", "The name that the launcher gave, when another one was chosen in the game");
REXCVAR_DEFINE_BOOL(mnk_ads_linked, true, "BFBC2/Input", "The mouse turns as far while aiming as it does otherwise");
REXCVAR_DEFINE_DOUBLE(mnk_ads_sensitivity, 1.0, "BFBC2/Input", "Mouse sensitivity while aiming, counted as mnk_sensitivity is, when mnk_ads_linked is off")
    .range(0.0, 5.0);
REXCVAR_DEFINE_BOOL(mnk_invert_y, false, "BFBC2/Input", "Invert mouse pitch");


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
enum class IntroSkip { kOff, kDisc, kDlc };
std::atomic<IntroSkip> pending_intro_skip{IntroSkip::kOff};
constexpr char kGameplayTestSettingsDevice[] = "\\Device\\Bfbc2GameplayTestSettings";
constexpr char kGameSettingsPath[] = "\\Device\\Harddisk0\\Partition1\\XenonGameSettings.cfg";
constexpr char kTestSettingsPath[] =
    "\\Device\\Bfbc2GameplayTestSettings\\XenonGameSettings.cfg";

// The archives with the game's texts: the disc's, then the newest downloadable content's (Vietnam's entries).
std::vector<std::filesystem::path> MenuTextArchives(const std::filesystem::path& game_root,
                                                    const bfbc2::EffectivePackageView& packages) {
  constexpr const char* kOverlay = "build_overlay-00.fbrb";
  std::vector<std::filesystem::path> archives{game_root / "dist" / "xenon" / kOverlay};
  if (!packages.dlc_version) return archives;
  for (const auto& source : packages.sources) {
    for (auto folder = source.host_path.parent_path(); folder.has_relative_path(); folder = folder.parent_path()) {
      std::error_code error;
      if (!std::filesystem::is_regular_file(folder / "package.mft", error)) continue;
      if (folder != game_root && std::filesystem::is_regular_file(folder / kOverlay, error)) {
        archives.push_back(folder / kOverlay);
        return archives;
      }
      break;
    }
  }
  return archives;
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

std::vector<std::string> GameGraphicsSettingsDirectives() {
  std::vector<std::string> lines;
  const auto choice = [&lines](std::string_view value, const char* directive) {
    if (value == "on") lines.push_back(std::string(directive) + " true");
    else if (value == "off") lines.push_back(std::string(directive) + " false");
  };
  choice(REXCVAR_GET(bfbc2_shadows), "Render.ShadowsEnable");
  choice(REXCVAR_GET(bfbc2_nice_shadows), "Render.NiceShadowsEnable");
  const double shadow_distance = REXCVAR_GET(bfbc2_shadow_distance);
  if (std::isfinite(shadow_distance) && shadow_distance > 0.0) {
    char line[64];
    std::snprintf(line, sizeof(line), "WorldRender.ShadowmapViewDistance %.1f", shadow_distance);
    lines.emplace_back(line);
  }
  // What casts a shadow is looked for this far towards the sun from each part of the picture (sub_833A6460), and cut off
  // there: 150 m. The suns of the game's own weathers stand 7 to 20 degrees high, so a house of 40 m throws a shadow of
  // 170 m and more. The cut moves with the camera, and in a wall by 1/tan(sun) of it: at 13 degrees the shadows of tall
  // houses, cranes and hills ran four metres for every metre that the player went, and came and went as he turned.
  lines.emplace_back("WorldRender.ShadowmapExtrusionLength 500.0");
  // Not WorldRender.ReflectionCubemapSize: twice the size takes four times the memory, and the campaign has none left
  // (sp_01 crashed with 256 after two minutes, 23 Dec 2026).
  choice(REXCVAR_GET(bfbc2_motion_blur), "Render.BlurEnable");
  choice(REXCVAR_GET(bfbc2_foreground_blur), "Render.ForegroundBlurEnable");
  choice(REXCVAR_GET(bfbc2_plant_wind), "Overgrowth.WindEnable");
  // The game leaves out the pieces of ground that a coarse picture of the hills before them says are hidden, from
  // VisualTerrain.OccludedMinDistance on. The picture is a tick's, with few pixels: far ground and mountains that could
  // be seen were left out until the player came nearer (Atacama Desert, Arica Harbor).
  lines.emplace_back("VisualTerrain.OccludedEnable false");
  // The same picture hides houses, trees, their parts and vehicles that seem to be behind others. It is drawn for the
  // camera of a tick, but the world is seen from between two ticks: at a run or in a vehicle things that could be seen
  // were left out for a moment. Without it the renderer makes no picture and tests nothing (sub_833AC750, the setting
  // at +0x38); it costs the drawing of what is hidden, which a PC has no trouble with.
  lines.emplace_back("Occlusion.Enable false");
  // Each frame's list of the visible objects that are in none of the level's cull trees has room for 2000. The job that
  // fills it (sub_833A0F18) never looks at the length: the game stores it at +0x336C and nothing reads it. BFBC2's own
  // levels bring trees with nearly everything in them; converted maps have none, so all of their objects come here:
  // 3200 at the start of Battlefield 3's Strike at Karkand (log 141). What did not fit was written over the memory
  // behind it. GenericEntityMaxStaticEntityCount is the length for what comes out of the trees. Only with map packs: it
  // takes 32 bytes for each, 576 KB more. (bfbc2_big_maps.cpp has the other limits, and keeps to this one.)
  std::error_code no_maps;
  const auto maps = bfbc2::install::GetLayout().maps;
  if (std::filesystem::is_directory(maps, no_maps) && !std::filesystem::is_empty(maps, no_maps))
    lines.emplace_back("WorldRender.GenericEntityMaxDynamicEntityCount 20000");
  return lines;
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

// Default.xex constructs its launcher once, then resolves the next module
// in sub_82010428. Select the game stage only on that first construction.
// Keep Default's own path formatter, XexLoadImage and export dispatch intact.
REX_HOOK_RAW(sub_82010940) {
  __imp__sub_82010940(ctx, base);
  if (ctx.lr != 0x82010174) return;
  const auto skip = pending_intro_skip.exchange(IntroSkip::kOff);
  if (skip == IntroSkip::kOff) return;

  const uint32_t launcher = ctx.r3.u32;
  constexpr uint32_t kLauncherVtable = 0x82000608;
  constexpr uint32_t kStage = 28;
  constexpr uint32_t kPackageExecutable = 556;
  if (launcher != ctx.r1.u32 + 336 || REX_LOAD_U32(launcher) != kLauncherVtable ||
      REX_LOAD_U32(launcher + kStage) != 0) {
    REXLOG_WARN("[SkipIntro] Unexpected launcher state, using normal startup");
    return;
  }

  // Preserve the constructor's return registers. Splash normally chooses
  // the local user and asks Default to enumerate and mount XContent.
  PPCContext call = ctx;
  if (skip == IntroSkip::kDlc) {
    call.r4.u64 = 0;  // Local controller slot, independent of the selected save XUID.
    sub_820103A8(call, base);
    call.r3.u64 = launcher;
    sub_820115C0(call, base);  // Run the package worker synchronously before resolving the path.
    if (!REX_LOAD_U8(launcher + kPackageExecutable)) {
      // Never pair the disc executable with a DLC package view. Release
      // partial manifest state and let Splash retry the regular selection.
      call.r3.u64 = launcher;
      call.r4.u64 = 0;
      sub_82010E68(call, base);
      call.r3.u64 = launcher;
      call.r4.s64 = -1;
      sub_820103A8(call, base);
      REXLOG_WARN("[SkipIntro] No DLC executable resolved, falling back to Splash.xex");
      return;
    }
  }
  call.r3.u64 = launcher;
  call.r4.u64 = 1;
  sub_820103B0(call, base);
  REXLOG_INFO("[SkipIntro] Default.xex selected the {} game path without Splash.xex",
              skip == IntroSkip::kDlc ? "DLC" : "disc");
}

// Default.xex reads a package's package.mft: (record, path, launcher, what to take of it, 1), whether it could. 2 is the
// one package that the game runs with: its bundles count. The map packs' list comes after it, with a record of its own.
REX_HOOK_RAW(sub_82011400) {
  const PPCContext call = ctx;
  __imp__sub_82011400(ctx, base);
  const std::string& list = bfbc2::map_packs::List();
  if (call.r6.u32 != 2 || !(ctx.r3.u32 & 0xFF) || list.empty() || list.size() > 60) return;
  PPCContext own = call;
  const uint32_t place = (call.r1.u32 - 0x400) & ~15u;  // the record has 0x268 bytes
  for (uint32_t i = 0; i <= list.size(); ++i) REX_STORE_U8(place + 0x300 + i, i < list.size() ? uint8_t(list[i]) : 0);
  REX_STORE_U32(place, call.r1.u32);
  own.r1.u64 = place;
  own.r3.u64 = place + 0x60;
  own.r4.u64 = place + 0x300;
  __imp__sub_82011400(own, base);
  if (own.r3.u32 & 0xFF) REXLOG_INFO("[Maps] the game knows {} more maps", bfbc2::map_packs::Maps().size());
  else REXLOG_ERROR("[Maps] the game could not read the list of the map packs");
}

namespace {

rex::SettingLayer LayerOf(const char* name) {
  const auto* setting = rex::cvar::Find(name);
  return setting ? setting->GetLayer() : rex::SettingLayer::kDefault;
}

void Lock(const char* name, const std::string& value) {
  if (auto result = REX_SETTINGS().SetText(rex::SettingLayer::kLock, name, value); !result) {
    REXLOG_WARN("{} could not be set: {}", name, result.error().GetDescription());
  }
}

std::string Utf8(const std::filesystem::path& path) {
  const auto text = path.u8string();
  return {text.begin(), text.end()};
}

// Where the files are and who plays, once the config file and the command line are read. The launcher gives all of it;
// without the launcher the same folders are used, beside the program.
void SettleInstallation() {
  static bool done = false;
  if (done) return;
  done = true;
  namespace install = bfbc2::install;
  install::Layout layout = install::DefaultLayout();
  const bool launcher = LayerOf("app.user_root") == rex::SettingLayer::kCommandLine;
  if (LayerOf("app.user_root") > rex::SettingLayer::kTitle) layout.user = REX_PATHS().user_root.Get();
  std::error_code error;
  const std::string given_root = rex::cvar::GetFlagByName("title.game_root");
  const std::filesystem::path given(std::u8string(given_root.begin(), given_root.end()));
  if (!given.empty() && std::filesystem::is_regular_file(given / "default.xex", error)) {
    layout.files = given;
  } else {
    // Named, but not there (any more).
    Lock("title.game_root", Utf8(layout.files));
  }
  install::SetLayout(layout);
  if (bfbc2::host::ServerMode()) return;
  bfbc2::standard::Apply();
  // Seed only unset controls from the old shared slider. Keep the legacy
  // value separate so adjusting one new slider never moves the others.
  if (LayerOf("bfbc2.bfbc2_vehicle_mouse_sensitivity") > rex::SettingLayer::kTitle) {
    const auto previous = std::to_string(REXCVAR_GET(bfbc2_vehicle_mouse_sensitivity));
    for (const char* name : {"bfbc2.bfbc2_helicopter_sensitivity", "bfbc2.bfbc2_uav_sensitivity",
                             "bfbc2.bfbc2_vehicle_camera_sensitivity"}) {
      if (LayerOf(name) == rex::SettingLayer::kDefault)
        (void)REX_SETTINGS().SetText(rex::SettingLayer::kTitle, name, previous);
    }
  }
  // Older controller-only profiles also switched off mouse capture.
  // Restore that pair together, preserving intentional free-pointer settings.
  if (!rex::cvar::Query<bool>("mnk_mode")) {
    (void)REX_SETTINGS().SetText(rex::SettingLayer::kRuntime, "bfbc2.mnk_capture_mouse", "true");
  }
  Lock("hid.mnk_mode", "true");
  Lock("hid.mnk_mouse", "false");
  Lock("hid.vibration", "false");
  if (REXCVAR_GET(bfbc2_reflections) == "fine") rex::cvar::SetFlagByName("bfbc2_reflections", "game");  // there for one day

  const std::string name = REXCVAR_GET(user_profile_name);
  rex::cvar::SetFlagByName("user_profile_given", name);
  std::string given_id = REXCVAR_GET(user_profile_xuid);
  if (const std::string chosen = install::ChosenName(name); !chosen.empty() && chosen != name) {
    Lock("bfbc2.user_profile_name", chosen);
    given_id.clear();  // the id that came with the other name is that name's
  }
  // The id is locked once, here or at the end: what is locked takes no second value, and without it the game signs in
  // with the SDK's own id, which PS Restored does not know for this name.
  if (launcher) {
    Lock("bfbc2.user_profile_xuid", install::UsePlayer(REXCVAR_GET(user_profile_name), given_id));
    return;
  }
  // What the launcher starts the game with.
  if (LayerOf("gpu.xenos.async_shader_compilation") <= rex::SettingLayer::kTitle) {
    (void)REX_SETTINGS().SetText(rex::SettingLayer::kTitle, "gpu.xenos.async_shader_compilation", "false");
  }
  install::PrepareUserData();
  if (REXCVAR_GET(user_profile_name).empty()) {
    std::string player;
#ifdef _WIN32
    char account[64] = {};
    const DWORD length = GetEnvironmentVariableA("USERNAME", account, sizeof(account));
    if (length && length < sizeof(account)) player = install::CleanPlayerName(account);
#endif
    Lock("bfbc2.user_profile_name", player.empty() ? "Player" : player);
  }
  Lock("bfbc2.user_profile_xuid", install::UsePlayer(REXCVAR_GET(user_profile_name), given_id));
  if (LayerOf("bfbc2.user_live_signed_in") == rex::SettingLayer::kDefault) Lock("bfbc2.user_live_signed_in", "true");
}

}  // namespace

rex::AppSysRequirements Bfbc2RecompApp::GetRequirements() const {
  SettleInstallation();
  if (bfbc2::host::ServerMode()) {
    // The host page's server: the null graphics driver, no window (its command line has the drivers' names).
    rex::AppSysRequirements needs;
    needs.graphics_family = rex::GraphicsFamily::kXenos;
    return needs;
  }
  (void)REX_SETTINGS().SetText(rex::SettingLayer::kLock, "ui.title", "Battlefield Bad Company 2 Remastered");
#ifdef BFBC2_HAS_NATIVE_X_RENDERER
  if (native_x_renderer::ToolModeRequested()) {
    auto& settings = REX_SETTINGS();
    (void)settings.SetText(rex::SettingLayer::kLock, "gpu.driver", "null");
    (void)settings.SetText(rex::SettingLayer::kLock, "ui.driver", "none");
    (void)settings.SetText(rex::SettingLayer::kLock, "hid.drivers", "");
    (void)settings.SetText(rex::SettingLayer::kLock, "apu.driver", "none");
    return rex::AppSysRequirements{};
  }
  // NativeXRenderer is the only renderer, whatever an older settings file names. "null" is for runs without a picture.
  std::string driver = rex::cvar::GetFlagByName("gpu.driver");
  std::erase(driver, '"');
  if (driver != "null") (void)REX_SETTINGS().SetText(rex::SettingLayer::kLock, "gpu.driver", "native");
#endif
  // The SDK always registers window keyboard/mouse input. Only its
  // optional external device drivers require a nonempty driver list.
  Lock("hid.drivers", "");
  auto needs = rex::app::TitleApp::GetRequirements();
  needs.input = false;
  return needs;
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
  // The launcher's folders, for a start without it: Games\bfbc2\files and userdata beside the program's folder.
  const auto layout = bfbc2::install::DefaultLayout();
  (void)REX_PATHS();  // registers them
  if (auto set = settings.SetText(rex::SettingLayer::kTitle, "app.user_root", Utf8(layout.user)); !set) {
    REXLOG_WARN("the user data's folder could not be set: {}", set.error().GetDescription());
  }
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
#if !BFBC2_HAS_REGPU
  settings.AddAlias("bfbc2_brightness", "native_x_renderer.midtone_brightness");
#endif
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
  bfbc2::StartHangReporter();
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
  bfbc2::keybinds::ApplyDefaults();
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
  // Keep the guest's local user slot neutral, including during loading.
  if (auto* input = REX_INPUT()) input->SetKeyboardPadFeed(false);
  REX_TRY_VOID(client_phase.Set(rex::SettingLayer::kRuntime, 0));
  auto& files = title.GetFileSystem();
  const auto game_root = title.GetTitlePaths().game_root.Get();
  const auto& paths = REX_PATHS();
  const auto fail = [](std::string message) {
    return rex::Err(rex::ErrorCategory::kRuntime, std::move(message));
  };
  const std::string direct = REXCVAR_GET(direct_campaign_settings_level);
  // The menus' settings file, as the launcher asks for it; one of the tests' brings its own.
  const bool normal = REXCVAR_GET(normal_frontend_settings) ||
                      (REXCVAR_GET(gameplay_test_settings_root).empty() && direct.empty());
  const auto level = REXCVAR_GET(campaign_level);
  if (int(!REXCVAR_GET(gameplay_test_settings_root).empty()) + normal + !direct.empty() > 1)
    return fail("Only one BFBC2 settings overlay may be used");
  if (!direct.empty() && level != direct)
    return fail("campaign_level must match direct_campaign_settings_level");
  if (!RegisterGameplayTestSettings(files))
    return fail("Cannot register isolated gameplay-test settings");
  std::string error;
  if (normal) {
    std::vector<std::string> directives = bfbc2::OnlineSettingsDirectives();
    for (std::string& line : GameGraphicsSettingsDirectives()) directives.push_back(std::move(line));
    if (!bfbc2::MountNormalFrontendSettings(files, game_root, directives, error))
      return fail("Cannot use normal frontend settings: " + error);
  }
  if (!direct.empty() &&
      !bfbc2::MountDirectCampaignSettings(files, game_root, direct,
                                          GameGraphicsSettingsDirectives(), error))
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
  bfbc2::map_packs::Register(files, bfbc2::install::GetLayout().maps, paths.cache_root.Get(), game_root, package_view_);
  bfbc2::armory::Install(files, paths.cache_root.Get(), bfbc2::install::GetLayout().maps, package_view_, game_root);
  if (bfbc2::host::ServerMode()) {
    const auto& plan = bfbc2::host::ServerPlan();
    bfbc2::armory::Select(plan.weapons, plan.maps.empty() ? std::string_view{} : std::string_view(plan.maps.front()));
  }
  bfbc2::RegisterPsRestored(files, game_root, paths.user_root.Get(), package_view_);
  if (!bfbc2::pc_text::Install(files, game_root, error))
    REXLOG_WARN("PC prompt text overlay unavailable: {}", error);
  if (!bfbc2::host::ServerMode()) {
    bfbc2::sharp_text::Install(game_root);  // sharper copies of the game's glyph atlases (bfbc2_sharp_text)
    bfbc2::game_font::Install(game_root);   // the game's lettering and texts for the PC menus
    const auto text_archives = MenuTextArchives(game_root, package_view_);
    bfbc2::game_text::Install(text_archives);
    {
      // The same folders have the pictures of the menus and the levels' shaders.
      std::vector<std::filesystem::path> pictures, folders;
      for (const auto& archive : text_archives) {
        folders.push_back(archive.parent_path());
        pictures.push_back(archive.parent_path() / "async" / "ondemand_awards-00.fbrb");
      }
      auto movie_folders = folders;
      // And the packs' maps those of their own weapons.
      for (const auto& pack : bfbc2::map_packs::Installed(bfbc2::install::GetLayout().maps)) {
        pictures.insert(pictures.end(), pack.pictures.begin(), pack.pictures.end());
        for (const auto& map : pack.maps) {
          if (map.id.starts_with("BF2_") || map.id.starts_with("BF3_"))
            pictures.push_back(map.folder / "ingame-00.fbrb");
          const auto root = map.folder.parent_path().parent_path();
          if (std::find(movie_folders.begin(), movie_folders.end(), root) == movie_folders.end()) movie_folders.push_back(root);
        }
      }
      bfbc2::game_images::Install(std::move(pictures));
      // What is installed over the disc comes first: its levels are the newer ones.
      bfbc2::level_movie::Install({movie_folders.rbegin(), movie_folders.rend()});
      bfbc2::compass::Install({folders.rbegin(), folders.rend()});
      bfbc2::SetShaderArchiveRoots(std::move(folders));
    }
    bfbc2::profiler::Start();                // the sampling profiler, if bfbc2_profile asks for it
#ifdef _WIN32
    // Longer in a match or mission: a level that loads stands still by itself.
    bfbc2::StartHangWatch([] {
      return bfbc2::Beat{bfbc2::GetUiBridge().updates.load(std::memory_order_relaxed),
                         rex::cvar::Query<int32_t>("client_phase") == 1 ? 6 : 25};
    });
#endif
  }

  pending_intro_skip = IntroSkip::kOff;
  if (REXCVAR_GET(skip_splash)) {
    const auto path = title.GetGuestMemory().GetReadOnlySpan(kLauncherModulePathAddress,
                                                              sizeof(kSplashModulePath));
    if (path && !std::memcmp(path->data(), kSplashModulePath, path->size())) {
      pending_intro_skip = package_view_.dlc_version ? IntroSkip::kDlc : IntroSkip::kDisc;
    } else {
      REXLOG_WARN("[SkipIntro] Unrecognized Default.xex, using normal startup");
    }
  }

  std::function<void(bfbc2::PrivatePage)> show_private;
  if (auto* ui = FindUI()) {
    dialog_ = std::make_shared<bfbc2::RuntimeSettingsDialog>(paths.config_file.Get(), online_, *ui);
    // With the intro skipped the menu is there from the first picture on, while the game loads behind it.
    dialog_->StartMenuAt(game_root, pending_intro_skip.load() != IntroSkip::kOff);
    dialog_guard_ = ui->AddDialog(*dialog_);
    show_private = [ui, weak = std::weak_ptr(dialog_)](bfbc2::PrivatePage page) {
      ui->PostTask([weak, page] {
        if (auto dialog = weak.lock()) dialog->ShowPrivate(page);
      });
    };
  }
  online_.Start(&title, package_view_, std::move(show_private));
  return rex::Ok();
}

void Bfbc2RecompApp::OnTitleUnload(rex::kernel::TitleRuntime&) {
  pending_intro_skip = IntroSkip::kOff;
  online_.Shutdown();
  dialog_guard_ = {};
  dialog_.reset();
  package_view_ = {};
}

// ---- Before the game: its files' page, when they are not there

namespace {

class FilesPage final : public rex::ui::DialogBase {
 public:
  explicit FilesPage(bfbc2::OnlineMode& online) : pages_(online) { pages_.OnlyFiles(); }
  bool Draw(ImGuiIO& io) override {
    pages_.Draw(io, nullptr, true);
    return true;
  }
  bool WantsExclusiveInput() const override { return true; }

 private:
  bfbc2::PcPages pages_;
};

}  // namespace

bool Bfbc2RecompApp::FilesMissing() const {
#ifdef BFBC2_HAS_NATIVE_X_RENDERER
  if (native_x_renderer::ToolModeRequested()) return false;
#endif
  if (bfbc2::host::ServerMode() || rex::app::IsShutdownRequested()) return false;
  // Another version of them is the SDK's to refuse: it says which one it needs.
  const auto& files = bfbc2::install::GetLayout().files;
  std::error_code error;
  return !std::filesystem::is_regular_file(files / "default.xex", error) ||
         !std::filesystem::is_regular_file(files / "game.xex", error);
}

void Bfbc2RecompApp::ChooseFiles() {
#ifdef BFBC2_HAS_NATIVE_X_RENDERER
  auto* ui = FindUI();
  if (!ui || ui->IsHeadless()) return;
  REXLOG_INFO("The game's files are not in '{}': the page to choose them opens", Utf8(bfbc2::install::GetLayout().files));
  // With the SDK's own renderer its presenter draws the page.
  const bool native = rex::cvar::GetFlagByName("gpu.driver") == "native";
  auto window = ui->GetNativeWindow();
  if (native && (!window || !native_x_renderer::StartPreGamePresenter(window->window))) return;
  FilesPage page(online_);
  {
    // Until the page starts the program anew with the files, or it is closed.
    const auto shown = ui->AddDialog(page);
    while (RunFrame()) native_x_renderer::PresentPreGameFrame();
  }
  bfbc2::install::Cancel();
  native_x_renderer::StopPreGamePresenter();
  if (!rex::app::IsShutdownRequested()) rex::app::RequestShutdown(0);  // else the restart that was asked for
#endif
}

static int GameMain(Bfbc2RecompApp& app, const rex::CLIArgList& args) {
  if (app.Init(args)) {
    if (app.FilesMissing()) app.ChooseFiles();
    if (app.LaunchTitle()) app.Run();
  }
  return app.Shutdown();
}

REX_TITLE_APP_MAIN(Bfbc2RecompApp, GameMain)
