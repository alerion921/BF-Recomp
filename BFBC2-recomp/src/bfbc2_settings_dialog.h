#pragma once

#include <array>
#include <filesystem>
#include <string>

#include <rex/ui/imgui_dialog.h>

namespace bfbc2 {

class RuntimeSettingsDialog final : public rex::ui::ImGuiDialog {
 public:
  static constexpr size_t kKeybindCount = 19;

  RuntimeSettingsDialog(rex::ui::ImGuiDrawer* drawer,
                        std::filesystem::path config_path);
  ~RuntimeSettingsDialog();

  void Show();
  void Hide();
  void Toggle();
  bool visible() const { return visible_; }

 protected:
  void OnDraw(ImGuiIO& io) override;

 private:
  void ReloadKeybinds();
  bool Apply(std::string_view name, std::string_view value);
  bool DrawBool(std::string_view name, const char* label,
                const char* description = nullptr);

  std::filesystem::path config_path_;
  bool visible_ = false;
  bool just_shown_ = false;
  std::string status_;
  std::array<std::array<char, 64>, kKeybindCount> keybind_values_{};
};

}  // namespace bfbc2
