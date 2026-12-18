#include "bfbc2_settings_dialog.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>

#include <imgui.h>
#include <rex/cvar.h>

#include "bfbc2_live_settings.h"

namespace bfbc2 {
namespace {

struct KeybindSpec {
  const char* cvar;
  const char* label;
};

constexpr std::array<KeybindSpec, RuntimeSettingsDialog::kKeybindCount>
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
constexpr std::array<const char*, 7> kFrameRateLabels = {
    "30 FPS", "60 FPS", "90 FPS", "120 FPS", "144 FPS", "165 FPS", "240 FPS"};
constexpr std::array<double, 7> kFrameRates = {
    30.0, 60.0, 90.0, 120.0, 144.0, 165.0, 240.0};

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
    : ImGuiDialog(drawer), config_path_(std::move(config_path)) {
  ReloadKeybinds();
  SetDrawActive(false);
}

RuntimeSettingsDialog::~RuntimeSettingsDialog() = default;

void RuntimeSettingsDialog::Show() {
  visible_ = true;
  just_shown_ = true;
  status_.clear();
  ReloadKeybinds();
  SetDrawActive(true);
}

void RuntimeSettingsDialog::Hide() {
  visible_ = false;
  SetDrawActive(false);
}

void RuntimeSettingsDialog::Toggle() {
  if (visible_) {
    Hide();
  } else {
    Show();
  }
}

void RuntimeSettingsDialog::ReloadKeybinds() {
  for (size_t i = 0; i < kKeybinds.size(); ++i) {
    const std::string value =
        rex::cvar::GetFlagByName(kKeybinds[i].cvar);
    std::snprintf(keybind_values_[i].data(), keybind_values_[i].size(), "%s",
                  value.c_str());
  }
}

bool RuntimeSettingsDialog::Apply(std::string_view name,
                                  std::string_view value) {
  std::string error;
  if (!SetLiveSetting(config_path_, name, value, error)) {
    status_ = std::move(error);
    return false;
  }
  status_ = "Saved " + std::string(name) + ".";
  return true;
}

bool RuntimeSettingsDialog::DrawBool(std::string_view name, const char* label,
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

void RuntimeSettingsDialog::OnDraw(ImGuiIO& io) {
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
  ImGui::SetNextWindowBgAlpha(0.96f);

  bool open = true;
  if (!ImGui::Begin("BFBC2 Settings##runtime", &open,
                    ImGuiWindowFlags_NoCollapse)) {
    ImGui::End();
    if (!open) {
      Hide();
    }
    return;
  }

  ImGui::TextUnformatted(
      "Only settings verified safe for live changes are shown here.");
  ImGui::TextDisabled(
      "Use bfbc2_launcher.exe for renderer, resolution, fullscreen, device, "
      "and audio-buffer changes.");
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
      }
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
