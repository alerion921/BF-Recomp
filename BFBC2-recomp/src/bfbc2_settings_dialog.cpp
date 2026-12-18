#include "bfbc2_settings_dialog.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>

#include <imgui.h>
#include <rex/cvar.h>
#include <rex/ui/presenter.h>

#include "bfbc2_live_settings.h"
#if BFBC2_HAS_REGPU
#include "bfbc2_regpu_menu.h"
#endif

namespace bfbc2 {
namespace {

struct KeybindSpec {
  const char* cvar;
  const char* label;
};

constexpr std::array<KeybindSpec, RuntimeSettingsView::kKeybindCount>
    kKeybinds = {{
        {"keybind_lstick_up", "Move forward"},
        {"keybind_lstick_down", "Move backward"},
        {"keybind_lstick_left", "Move left"},
        {"keybind_lstick_right", "Move right"},
        {"keybind_lstick_press", "Sprint (LS click)"},
        {"keybind_right_trigger", "Fire (RT)"},
        {"keybind_left_trigger", "Zoom / aim (LT)"},
        {"keybind_a", "Jump / menu confirm (A)"},
        {"keybind_b", "Use / enter vehicle / back (B)"},
        {"keybind_x", "Reload (X)"},
        {"keybind_y", "Switch weapon (Y)"},
        {"keybind_left_shoulder", "Grenade (LB)"},
        {"keybind_right_shoulder", "Melee (RB)"},
        {"keybind_rstick_press", "Crouch (RS click)"},
        {"keybind_dpad_up", "Camera / D-pad up"},
        {"keybind_dpad_down", "Gadget 2 / D-pad down"},
        {"keybind_dpad_left", "Grenade launcher / D-pad left"},
        {"keybind_dpad_right", "Gadget 1 / D-pad right"},
        {"keybind_back", "Scoreboard / spot (Back)"},
        {"keybind_start", "Pause menu (Start)"},
    }};

constexpr std::array<const char*, 7> kAnisotropyLabels = {
    "Game default", "Off", "1x", "2x", "4x", "8x", "16x"};
constexpr std::array<const char*, 8> kFrameRateLabels = {
    "30 FPS", "60 FPS", "90 FPS", "120 FPS", "144 FPS", "165 FPS", "240 FPS", "300 FPS"};
constexpr std::array<double, 8> kFrameRates = {
    30.0, 60.0, 90.0, 120.0, 144.0, 165.0, 240.0, 300.0};

int ClosestFrameRateIndex(double value) {
  int closest = 0;
  double closest_distance = std::abs(value - kFrameRates[0]);
  for (size_t i = 1; i < kFrameRates.size(); ++i) {
    const double distance = std::abs(value - kFrameRates[i]);
    if (distance < closest_distance) {
      closest = static_cast<int>(i);
      closest_distance = distance;
    }
  }
  return closest;
}

}  // namespace

RuntimeSettingsDialog::RuntimeSettingsDialog(
    rex::ui::ImGuiDrawer* drawer, std::filesystem::path config_path)
    : ImGuiDialog(drawer), view_(std::move(config_path)) {
  SetDrawActive(false);
}

void RuntimeSettingsDialog::Show() { view_.Show(); SetDrawActive(true); }
void RuntimeSettingsDialog::Hide() {
  private_mode_ = nullptr;
  view_.Hide();
  SetDrawActive(false);
}
void RuntimeSettingsDialog::Toggle() { visible() ? Hide() : Show(); }
void RuntimeSettingsDialog::OnDraw(ImGuiIO& io) {
  if (private_mode_) DrawPrivate(io);
  else view_.Draw(io, imgui_drawer());
  if (!visible()) SetDrawActive(false);
}

void RuntimeSettingsDialog::ShowPrivate(OnlineMode& online, PrivatePage page) {
  if (private_mode_ && page == PrivatePage::kPicker) {
    Hide();
    return;
  }
  view_.Hide();
  private_mode_ = &online;
  private_page_ = page;
  direct_ = false;
  const auto& levels = online.private_levels();
  if (page == PrivatePage::kTeam || page == PrivatePage::kCoop) {
    for (size_t i = 0; i < levels.size(); ++i) {
      if (levels[i].id.starts_with("ONS_") == (page == PrivatePage::kCoop)) {
        level_ = static_cast<int>(i);
        break;
      }
    }
  }
  SetDrawActive(true);
}

void RuntimeSettingsDialog::DrawPrivate(ImGuiIO& io) {
  const float unit = ImGui::GetFontSize();
  ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f),
                          ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(std::min(38.f * unit, io.DisplaySize.x), 0));
  bool open = !ImGui::IsKeyPressed(ImGuiKey_Escape, false);
  if (ImGui::Begin("Private Game##bfbc2", &open, ImGuiWindowFlags_NoCollapse |
                   ImGuiWindowFlags_AlwaysAutoResize)) {
    const auto& levels = private_mode_->private_levels();
    const bool ready = private_mode_->PrivateReady() && !levels.empty();
    ImGui::TextWrapped("Start without Xbox Live. This match stays off the LAN and master lists.");
    if (!ready) {
      ImGui::TextWrapped("Return to the main menu to start a private game.");
    } else {
      if (private_page_ == PrivatePage::kError) {
        ImGui::TextWrapped("Could not start a local match. Check the [Online] log entries.");
      }
      ImGui::Spacing();
      ImGui::SetNextItemWidth(-1.f);
      if (ImGui::BeginCombo("##private-level", levels[level_].label.c_str(),
                            ImGuiComboFlags_HeightLarge)) {
        for (int i = 0; i < static_cast<int>(levels.size()); ++i) {
          ImGui::PushID(i);
          if (ImGui::Selectable(levels[i].label.c_str(), i == level_)) level_ = i;
          if (i == level_) ImGui::SetItemDefaultFocus();
          ImGui::PopID();
        }
        ImGui::EndCombo();
      }
      ImGui::Spacing();
      const int port = private_mode_->DirectPort();
      if (port) ImGui::Checkbox("Allow direct IP connections", &direct_);
      if (port && direct_) {
        ImGui::TextWrapped("No password. Anyone who can reach UDP port %d can join.", port);
      } else {
        ImGui::TextDisabled("Only this PC can join.");
      }
      ImGui::Spacing();
      if (ImGui::Button("Start private game") &&
          private_mode_->QueuePrivate(level_, port && direct_)) open = false;
      if (private_page_ == PrivatePage::kOnlineChoice) {
        ImGui::SameLine();
        if (ImGui::Button("Continue online") && private_mode_->QueuePrivate(-1)) open = false;
      }
      ImGui::SameLine();
    }
    if (ImGui::Button("Cancel")) open = false;
  }
  ImGui::End();
  if (!open) Hide();
}

RuntimeSettingsView::RuntimeSettingsView(std::filesystem::path config_path)
    : config_path_(std::move(config_path)) {}

void RuntimeSettingsView::Show() {
  visible_ = true;
  just_shown_ = true;
  status_.clear();
  ReloadKeybinds();
}

void RuntimeSettingsView::Hide() {
  visible_ = false;
}

void RuntimeSettingsView::ReloadKeybinds() {
  for (size_t i = 0; i < kKeybinds.size(); ++i) {
    const std::string value =
        rex::cvar::GetFlagByName(kKeybinds[i].cvar);
    std::snprintf(keybind_values_[i].data(), keybind_values_[i].size(), "%s",
                  value.c_str());
  }
}

bool RuntimeSettingsView::Apply(std::string_view name,
                                  std::string_view value) {
  std::string error;
  if (!SetLiveSetting(config_path_, name, value, error)) {
    status_ = std::move(error);
    return false;
  }
  status_ = "Saved " + std::string(name) + ".";
#if BFBC2_HAS_REGPU
  if (name == "vsync" || name == "show_fps_counter" || name == "anisotropic_override" ||
      name == "d3d12_present_frame_limiter" || name == "d3d12_present_frame_limiter_fps")
    RefreshReGpuSettings();
#endif
  return true;
}

bool RuntimeSettingsView::DrawBool(std::string_view name, const char* label,
                                     const char* description) {
  if (!IsLiveSetting(name)) {
    return false;
  }
  bool value = rex::cvar::Query<bool>(name);
  if (ImGui::Checkbox(label, &value)) {
    Apply(name, value ? "true" : "false");
  }
  if (description && ImGui::IsItemHovered()) {
    ImGui::SetTooltip("%s", description);
  }
  return true;
}

void RuntimeSettingsView::SaveRestart(std::string_view name, std::string_view value) {
  const auto* entry = rex::cvar::GetFlagInfo(name);
  if (!entry || entry->lifecycle != rex::cvar::Lifecycle::kRequiresRestart) return;
  const auto old = entry->getter();
  if (!rex::cvar::SetFlagByName(name, value)) {
    status_ = "Could not set " + std::string(name);
  } else if (!rex::cvar::SaveConfigValues(config_path_, {name})) {
    rex::cvar::SetFlagByName(name, old);
    status_ = "Could not save " + std::string(name);
  } else {
    status_ = "Saved. Restart BC2 to apply graphics changes.";
  }
}

#if BFBC2_HAS_REGPU
void RuntimeSettingsView::ReGpuGraphics() {
  ImGui::TextColored(ImVec4(1, .72f, .24f, 1), "ReGPU  /  Direct3D 12");
  ImGui::TextDisabled("These settings take effect after restarting BC2.");
  auto combo = [&](const char* key, const char* label, const char* items, int max) {
    int value = std::clamp(rex::cvar::Query<int32_t>(key), 0, max);
    if (ImGui::Combo(label, &value, items)) SaveRestart(key, std::to_string(value));
  };
  auto option = [&](const char* key, const char* label) {
    bool value = rex::cvar::Query<bool>(key);
    if (ImGui::Checkbox(label, &value)) SaveRestart(key, value ? "true" : "false");
  };
  auto slider = [&](const char* key, const char* label, float low, float high) {
    float value = float(rex::cvar::Query<double>(key));
    if (ImGui::SliderFloat(label, &value, low, high, "%.2f", ImGuiSliderFlags_AlwaysClamp))
      SaveRestart(key, std::to_string(value));
  };
#if BFBC2_GRAPHICS_PACK
  constexpr const char* scalers[] = {"off", "fsr1", "fsr3", "dlss"};
  auto scaler = rex::cvar::Query<std::string>("bfbc2_upscaler");
  int selected = scaler == "dlss" ? 3 : scaler == "fsr3" ? 2 : scaler == "fsr1" ? 1 : 0;
  if (ImGui::Combo("Scene upscaler", &selected, "Off\0FSR 1\0FSR 3\0DLSS\0"))
    SaveRestart("bfbc2_upscaler", scalers[selected]);
  combo("bfbc2_upscale_quality", "Quality", "Native AA (DLAA, no FPS gain)\0Quality\0Balanced\0Performance\0Ultra performance\0", 4);
  if (selected != 3) slider("bfbc2_upscale_sharpness", "FSR sharpness", 0.f, 1.f);
  option("bfbc2_frame_generation", "Frame generation (FSR 3, works with DLSS)");
#if BFBC2_HAS_DXR
  combo("bfbc2_ray_effects", "DXR", "Off\0Contact shadows\0Ambient occlusion\0Both\0", 3);
  ImGui::TextDisabled("DXR uses visible surfaces and a camera-relative light.");
#else
  ImGui::TextDisabled("DXR unavailable in this build.");
#endif
  ImGui::TextWrapped("Frame generation and DXR use DLSS or FSR 3. With Off or FSR 1 selected, "
                     "enabling either effect selects FSR 3 Native AA and disables MSAA.");
#endif
  if (rex::cvar::Query<std::string>("bfbc2_upscaler") == "off" &&
      !rex::cvar::Query<bool>("bfbc2_frame_generation") &&
      !rex::cvar::Query<int32_t>("bfbc2_ray_effects")) {
    const auto samples = rex::cvar::Query<int32_t>("bfbc2_msaa");
    int index = samples == 8 ? 3 : samples == 4 ? 2 : samples == 2 ? 1 : 0;
    if (ImGui::Combo("Multisampling", &index, "Off\0" "2x\0" "4x\0" "8x\0"))
      SaveRestart("bfbc2_msaa", std::to_string(1 << index));
  }
  ImGui::Separator();
  combo("bfbc2_look", "Look", "Stock\0Enhanced\0Vivid\0Toon\0Noir\0WW2\0", 5);
  option("bfbc2_enhance", "Enhanced contrast");
  slider("bfbc2_brightness", "Brightness", .5f, 1.5f);
  slider("bfbc2_saturation", "Saturation", 0.f, 2.f);
  ImGui::Separator();
  combo("bfbc2_shader_scope", "Prepare shaders", "Automatic\0Selected map\0All multiplayer\0All installed maps\0", 3);
  ImGui::TextWrapped("Automatic restores recorded pipelines in the background and warms them "
                     "during map loads. The other choices scan whole archives before startup.");
  option("bfbc2_async_shaders", "Compile shaders in the background");
  ImGui::TextWrapped("Objects appear once their shaders are ready instead of freezing "
                     "loading screens and gameplay.");
  option("bfbc2_optimize_shaders", "Optimize shader bytecode");
  ImGui::TextWrapped("Can take much longer to prepare on the first launch. "
                     "Optimized shaders remain cached. Show FPS reports GPU and shader wait times.");
}
#endif

void RuntimeSettingsView::Draw(ImGuiIO& io, rex::ui::ImGuiDrawer* drawer) {
  if (!visible_) {
    return;
  }

  if (just_shown_) {
    just_shown_ = false;
  } else if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
    Hide();
    return;
  }

  const float scale = std::max(1.0f, ImGui::GetFontSize() / 16.0f);
  const ImVec2 window_size(760.0f * scale, 620.0f * scale);
  ImGui::SetNextWindowSize(window_size, ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowPos(
      ImVec2((io.DisplaySize.x - window_size.x) * 0.5f,
             (io.DisplaySize.y - window_size.y) * 0.5f),
      ImGuiCond_FirstUseEver);
  if (!drawer) {
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
  }
  ImGui::SetNextWindowBgAlpha(0.96f);

  bool open = true;
  if (!ImGui::Begin("BFBC2 Settings##runtime", &open,
                    ImGuiWindowFlags_NoCollapse | (drawer ? 0 : ImGuiWindowFlags_NoMove |
                        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings))) {
    ImGui::End();
    if (!open) {
      Hide();
    }
    return;
  }

  ImGui::TextDisabled("Use BF Recomp Launcher for renderer and resolution changes.");
  ImGui::Separator();

  if (ImGui::BeginTabBar("##settings-tabs")) {
    if (ImGui::BeginTabItem("Video")) {
      DrawBool("vsync", "Vertical sync",
               "Synchronize presentation to the display refresh rate.");
      DrawBool("show_fps_counter", "Show FPS counter");

      if (IsLiveSetting("anisotropic_override")) {
        int anisotropy =
            std::clamp(rex::cvar::Query<int32_t>("anisotropic_override"), -1,
                       5);
        int index = anisotropy + 1;
        if (ImGui::Combo("Texture filtering", &index,
                         kAnisotropyLabels.data(),
                         static_cast<int>(kAnisotropyLabels.size()))) {
          Apply("anisotropic_override", std::to_string(index - 1));
        }
      }

      DrawBool("bfbc2_realtime_frames", "Unlock gameplay FPS",
               "Use elapsed time for client frames. Turn off to restore console timing.");
      if (IsLiveSetting("d3d12_present_frame_limiter") &&
          IsLiveSetting("d3d12_present_frame_limiter_fps")) {
        bool limiter =
            rex::cvar::Query<bool>("d3d12_present_frame_limiter");
        if (ImGui::Checkbox("Limit gameplay FPS", &limiter)) {
          Apply("d3d12_present_frame_limiter",
                limiter ? "true" : "false");
        }
        int frame_rate = ClosestFrameRateIndex(
            rex::cvar::Query<double>("d3d12_present_frame_limiter_fps"));
        ImGui::BeginDisabled(!limiter);
        if (ImGui::Combo("Gameplay limit", &frame_rate, kFrameRateLabels.data(),
                         static_cast<int>(kFrameRateLabels.size()))) {
          Apply("d3d12_present_frame_limiter_fps",
                std::to_string(kFrameRates[frame_rate]));
        }
        ImGui::EndDisabled();
      }
      if (rex::cvar::Query<bool>("bfbc2_realtime_frames") &&
          IsLiveSetting("bfbc2_menu_fps")) {
        const int32_t fps = rex::cvar::Query<int32_t>("bfbc2_menu_fps");
        constexpr std::array<int32_t, 3> rates = {30, 60, 0};
        constexpr std::array<const char*, 3> labels = {
            "30 FPS", "60 FPS", "Follow gameplay"};
        const std::string current = fps ? std::to_string(fps) + " FPS" : "Follow gameplay";
        if (ImGui::BeginCombo("Main menu limit", current.c_str())) {
          for (size_t i = 0; i < rates.size(); ++i) {
            if (ImGui::Selectable(labels[i], fps == rates[i])) {
              Apply("bfbc2_menu_fps", std::to_string(rates[i]));
            }
          }
          ImGui::EndCombo();
        }
        ImGui::TextDisabled("The lower of the gameplay and main menu limits applies in menus.");
        ImGui::TextDisabled("The cap includes generated frames. At 2x, rendered FPS targets half the cap.");
      }
      ImGui::EndTabItem();
    }

#if BFBC2_HAS_REGPU
    if (!drawer && ImGui::BeginTabItem("Graphics")) {
      ReGpuGraphics();
      ImGui::EndTabItem();
    }
#endif
    if (drawer && ImGui::BeginTabItem("Graphics")) {
      auto* presenter = drawer->presenter();
      if (presenter) {
        using Paint = rex::ui::Presenter::GuestOutputPaintConfig;
        auto paint = presenter->GetGuestOutputPaintConfigFromUIThread();
        bool changed = false;
#if defined(REX_HAS_FIDELITYFX_SDK)
        constexpr const char* labels[] = {"Bilinear", "CAS", "FSR 1"};
        constexpr const char* values[] = {"bilinear", "cas", "fsr"};
        constexpr Paint::Effect effects[] = {
            Paint::Effect::kBilinear, Paint::Effect::kCas, Paint::Effect::kFsr};
        int filter = paint.GetEffect() == Paint::Effect::kCas ? 1 :
                     paint.GetEffect() == Paint::Effect::kFsr ? 2 : 0;
        if (ImGui::Combo("Output filter", &filter, labels, 3) &&
            Apply("present_effect", values[filter])) {
          paint.SetEffect(effects[filter]);
          changed = true;
        }
        if (paint.GetEffect() == Paint::Effect::kCas) {
          float sharp = paint.GetCasAdditionalSharpness();
          if (ImGui::SliderFloat("CAS sharpness", &sharp, 0.f, 1.f, "%.2f",
                                 ImGuiSliderFlags_AlwaysClamp) &&
              Apply("present_cas_additional_sharpness", std::to_string(sharp))) {
            paint.SetCasAdditionalSharpness(sharp);
            changed = true;
          }
        } else if (paint.GetEffect() == Paint::Effect::kFsr) {
          float stops = paint.GetFsrSharpnessReduction();
          if (ImGui::SliderFloat("FSR softness", &stops, 0.f, 2.f, "%.2f",
                                 ImGuiSliderFlags_AlwaysClamp) &&
              Apply("present_fsr_sharpness_reduction", std::to_string(stops))) {
            paint.SetFsrSharpnessReduction(stops);
            changed = true;
          }
          ImGui::TextDisabled("For 720p to 1440p, choose 1x render scale in the launcher.");
        }
#endif
        bool dither = paint.GetDither();
        if (ImGui::Checkbox("Output dithering", &dither) &&
            Apply("present_dither", dither ? "true" : "false")) {
          paint.SetDither(dither);
          changed = true;
        }
        if (changed) presenter->SetGuestOutputPaintConfigFromUIThread(paint);
      }
      ImGui::Separator();
      if (rex::cvar::Query<std::string>("gpu_backend") == "vulkan") {
        ImGui::TextUnformatted("Vulkan upscaling (live)");
        constexpr const char* modes[] = {"off", "dlss", "dlaa", "fsr3", "fsr3_native"};
        const auto currentMode = rex::cvar::Query<std::string>("bfbc2_vk_upscaler");
        int mode = 0;
        for (int i = 1; i < 5; ++i) if (currentMode == modes[i]) mode = i;
        if (ImGui::Combo("Upscaling", &mode, "Off\0DLSS\0DLAA\0FSR 3\0FSR 3 Native AA\0"))
          Apply("bfbc2_vk_upscaler", modes[mode]);
        if (mode) {
          if (mode == 1 || mode == 3) {
            int quality = rex::cvar::Query<int32_t>("bfbc2_vk_quality") - 1;
            if (ImGui::Combo("Upscale quality", &quality, "Quality\0Balanced\0Performance\0"))
              Apply("bfbc2_vk_quality", std::to_string(quality + 1));
          } else {
            ImGui::TextDisabled("Native AA needs 2x render scale for 1440p or 3x for 4K.");
          }
          int sharp = int(std::round(20.0 * rex::cvar::Query<double>("bfbc2_vk_sharpness")));
          if (ImGui::SliderInt("Scene sharpness", &sharp, 0, 20, "%d / 20"))
            Apply("bfbc2_vk_sharpness", std::to_string(sharp / 20.0));
          int fg = rex::cvar::Query<bool>("bfbc2_vk_fsr3fg") ? 2 :
                   rex::cvar::Query<bool>("bfbc2_vk_dlssg") ? 1 : 0;
          if (ImGui::Combo("Frame generation", &fg, "Off\0NVIDIA DLSS 2x\0FSR 3 2x\0")) {
            const auto oldNvidia = rex::cvar::Query<bool>("bfbc2_vk_dlssg");
            const auto oldAmd = rex::cvar::Query<bool>("bfbc2_vk_fsr3fg");
            if (rex::cvar::SetFlagByName("bfbc2_vk_dlssg", fg == 1 ? "true" : "false") &&
                rex::cvar::SetFlagByName("bfbc2_vk_fsr3fg", fg == 2 ? "true" : "false") &&
                rex::cvar::SaveConfigValues(config_path_, {"bfbc2_vk_dlssg", "bfbc2_vk_fsr3fg"})) {
              status_ = "Frame generation saved. Check F2 for active effects.";
            } else {
              rex::cvar::SetFlagByName("bfbc2_vk_dlssg", oldNvidia ? "true" : "false");
              rex::cvar::SetFlagByName("bfbc2_vk_fsr3fg", oldAmd ? "true" : "false");
              status_ = "Could not save frame generation.";
            }
          }
          ImGui::TextDisabled("F2 shows active effects and FPS. Switching modes may briefly pause rendering.");
          ImGui::TextDisabled("Motion is estimated from camera rotation.");
        }
        ImGui::Separator();
        ImGui::TextUnformatted("Vulkan performance");
        ImGui::TextDisabled("Draws wait for their shaders. New shaders can cause brief pauses.");
        const auto threads = rex::cvar::Query<int32_t>("vulkan_pipeline_creation_threads");
        const auto current = threads < 0 ? std::string("Auto") : std::to_string(threads);
        if (ImGui::BeginCombo("Cache loading workers (restart)", current.c_str())) {
          for (int n : {-1, 2, 4, 8}) {
            const auto label = n < 0 ? std::string("Auto") : std::to_string(n);
            if (ImGui::Selectable(label.c_str(), threads == n))
              SaveRestart("vulkan_pipeline_creation_threads", std::to_string(n));
          }
          ImGui::EndCombo();
        }
      } else {
        ImGui::TextUnformatted("Direct3D 12 upscaling (live)");
        DrawBool("bfbc2_dx_dlss", "NVIDIA DLSS Super Resolution",
                 "Uses the completed DX12 frame. Requires an RTX GPU and scene depth.");
        const bool dlss = rex::cvar::Query<bool>("bfbc2_dx_dlss");
        ImGui::BeginDisabled(!dlss);
        int quality = rex::cvar::Query<int32_t>("bfbc2_dx_quality") - 1;
        if (ImGui::Combo("DLSS quality", &quality, "Quality\0Balanced\0Performance\0"))
          Apply("bfbc2_dx_quality", std::to_string(quality + 1));
        int sharp = int(std::round(20.0 * rex::cvar::Query<double>("bfbc2_dx_sharpness")));
        if (ImGui::SliderInt("DLSS sharpness", &sharp, 0, 20, "%d / 20"))
          Apply("bfbc2_dx_sharpness", std::to_string(sharp / 20.0));
        DrawBool("bfbc2_dx_dlssg", "NVIDIA DLSS Frame Generation (2x)",
                 "Includes generated frames in the FPS cap. Disable for a rendered FPS benchmark.");
        if (rex::cvar::Query<bool>("bfbc2_dx_dlssg"))
          DrawBool("bfbc2_dx_adaptive_fg", "Adaptive frame generation",
                   "With a cap, use 2x only when sustained rendered FPS falls below half the cap.");
        ImGui::EndDisabled();
        ImGui::TextDisabled("Gameplay only. F2 shows active effects. Camera motion is estimated.");
        ImGui::Separator();
        ImGui::TextUnformatted("Direct3D 12 performance");
        DrawBool("bfbc2_wait_previous_resolve", "Reduce GPU waits",
                 "Wait for the previous GPU copy when available in fast readback mode.");
        DrawBool("d3d12_submit_on_primary_buffer_end", "Submit each command buffer",
                 "Turn off to batch GPU work. This can increase latency.");
        DrawBool("d3d12_gpu_timestamp_buckets", "Detailed GPU timings",
                 "Enable the FPS counter to see GPU draw and resolve timings. Profiling adds overhead.");
      }
      DrawBool("presenter_present_cadence_log", "Log frame pacing",
               "Log timing variation and DX12 frame limits, fence waits, readbacks and presentation time.");
      ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Controls")) {
      bool mnk_enabled = rex::cvar::Query<bool>("mnk_mode");
      if (IsLiveSetting("mnk_mode") &&
          ImGui::Checkbox("Enable mouse and keyboard", &mnk_enabled)) {
        if (Apply("mnk_mode", mnk_enabled ? "true" : "false") &&
            !mnk_enabled && IsLiveSetting("mnk_capture_mouse")) {
          Apply("mnk_capture_mouse", "false");
        }
      }

      ImGui::BeginDisabled(!mnk_enabled);
      DrawBool("mnk_capture_mouse", "Capture mouse while playing");
      DrawBool("mnk_raw_aim", "1:1 infantry mouse aim",
               "Turn a fixed angle per count on foot. Enable capture for raw input.");
      if (IsLiveSetting("mnk_sensitivity")) {
        float sensitivity = static_cast<float>(
            rex::cvar::Query<double>("mnk_sensitivity"));
        if (ImGui::SliderFloat("Mouse sensitivity", &sensitivity, 0.1f, 5.0f,
                               "%.2f",
                               ImGuiSliderFlags_AlwaysClamp)) {
          Apply("mnk_sensitivity", std::to_string(sensitivity));
        }
      }
      const bool direct = IsLiveSetting("mnk_raw_aim") &&
                          rex::cvar::Query<bool>("mnk_raw_aim");
      if (direct && IsLiveSetting("mnk_ads_sensitivity")) {
        float ads = static_cast<float>(rex::cvar::Query<double>("mnk_ads_sensitivity"));
        if (ImGui::SliderFloat("1:1 ADS sensitivity", &ads, 0.05f, 2.0f,
                               "%.2fx", ImGuiSliderFlags_AlwaysClamp)) {
          Apply("mnk_ads_sensitivity", std::to_string(ads));
        }
        if (ImGui::IsItemHovered()) {
          ImGui::SetTooltip("1.00x keeps the hip-fire turn distance while zoomed.");
        }
        ImGui::TextDisabled("Deadzone and curve apply only to stick emulation.");
      }
      if (IsLiveSetting("mnk_aim_deadzone")) {
        float deadzone = static_cast<float>(
            rex::cvar::Query<double>("mnk_aim_deadzone"));
        if (ImGui::SliderFloat("Aim deadzone compensation", &deadzone, 0.0f,
                               0.6f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
          Apply("mnk_aim_deadzone", std::to_string(deadzone));
        }
        if (ImGui::IsItemHovered()) {
          ImGui::SetTooltip(
              "Skips the game's stick deadzone so small mouse movements "
              "turn the camera. Raise it if slow movements are ignored.");
        }
      }
      if (IsLiveSetting("mnk_aim_curve")) {
        float curve =
            static_cast<float>(rex::cvar::Query<double>("mnk_aim_curve"));
        if (ImGui::SliderFloat("Aim response curve", &curve, 0.25f, 4.0f,
                               "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
          Apply("mnk_aim_curve", std::to_string(curve));
        }
        if (ImGui::IsItemHovered()) {
          ImGui::SetTooltip(
              "Cancels the game's stick acceleration curve. Raise it if "
              "slow aiming feels too fast.");
        }
      }
      DrawBool("mnk_invert_y", "Invert mouse Y");
      ImGui::EndDisabled();

      DrawBool("hid_rumble_enabled", "Controller vibration");

      if (ImGui::CollapsingHeader("Mouse and keyboard bindings")) {
        ImGui::TextDisabled(
            "Use names such as W, Space, Control, LMB, Mouse4, WheelUp, "
            "WheelDown, or comma-separated alternatives.");
        if (ImGui::BeginTable(
                "##keybind-table", 2,
                ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg |
                    ImGuiTableFlags_SizingStretchProp)) {
          ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthStretch,
                                  0.58f);
          ImGui::TableSetupColumn("Binding",
                                  ImGuiTableColumnFlags_WidthStretch, 0.42f);
          for (size_t i = 0; i < kKeybinds.size(); ++i) {
            if (!IsLiveSetting(kKeybinds[i].cvar)) {
              continue;
            }
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(kKeybinds[i].label);
            ImGui::TableSetColumnIndex(1);
            ImGui::SetNextItemWidth(-1.0f);
            const bool submitted = ImGui::InputText(
                "##binding", keybind_values_[i].data(),
                keybind_values_[i].size(),
                ImGuiInputTextFlags_EnterReturnsTrue);
            if (submitted || ImGui::IsItemDeactivatedAfterEdit()) {
              if (!Apply(kKeybinds[i].cvar, keybind_values_[i].data())) {
                const std::string current =
                    rex::cvar::GetFlagByName(kKeybinds[i].cvar);
                std::snprintf(keybind_values_[i].data(),
                              keybind_values_[i].size(), "%s",
                              current.c_str());
              }
            }
            ImGui::PopID();
          }
          ImGui::EndTable();
        }
      }
      ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Audio")) {
      DrawBool("audio_mute", "Mute audio");
      ImGui::TextDisabled(
          "Audio device and buffer changes require a restart and are available "
          "in the launcher.");
      ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("About")) {
      ImGui::TextWrapped(
          "Press F1 or Escape to close this menu. Gameplay input is suppressed while "
          "the menu owns keyboard or mouse input, but the game simulation is "
          "not paused.");
      ImGui::Spacing();
      if (ImGui::Button("Close settings")) {
        Hide();
      }
      ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
  }

  ImGui::Separator();
  if (!status_.empty()) {
    ImGui::TextWrapped("%s", status_.c_str());
  } else {
    ImGui::TextDisabled("Changes apply immediately and are saved automatically.");
  }

  ImGui::End();
  if (!open) {
    Hide();
  }
}

}  // namespace bfbc2
