#pragma once

#include <array>
#include <filesystem>
#include <string>

#include <rex/ui/imgui_dialog.h>
#include "bfbc2_online.h"

namespace bfbc2 {

class RuntimeSettingsView {
 public:
  static constexpr size_t kKeybindCount = 20;
  explicit RuntimeSettingsView(std::filesystem::path config_path);
  void Show();
  void Hide();
  bool visible() const { return visible_; }
  void Draw(ImGuiIO& io, rex::ui::ImGuiDrawer* drawer);

 private:
  void ReloadKeybinds();
  void ReGpuGraphics();
  void SaveRestart(std::string_view name, std::string_view value);
  bool Apply(std::string_view name, std::string_view value);
  bool DrawBool(std::string_view name, const char* label,
                const char* description = nullptr);

  std::filesystem::path config_path_;
  bool visible_ = false;
  bool just_shown_ = false;
  std::string status_;
  std::array<std::array<char, 64>, kKeybindCount> keybind_values_{};
};

class RuntimeSettingsDialog final : public rex::ui::ImGuiDialog {
 public:
  RuntimeSettingsDialog(rex::ui::ImGuiDrawer* drawer, std::filesystem::path config_path);
  void Toggle();
  void Show();
  void Hide();
  void ShowPrivate(OnlineMode& online, PrivatePage page);
  bool visible() const { return private_mode_ || view_.visible(); }
 protected:
  void OnDraw(ImGuiIO& io) override;
 private:
  void DrawPrivate(ImGuiIO& io);
  OnlineMode* private_mode_ = nullptr;
  PrivatePage private_page_ = PrivatePage::kPicker;
  int level_ = 0;
  bool direct_ = false;
  RuntimeSettingsView view_;
};

}  // namespace bfbc2
