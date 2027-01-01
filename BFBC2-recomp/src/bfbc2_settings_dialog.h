#pragma once

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include <rex/ui/ui_system.h>
#include <string_view>
#ifdef _WIN32
#include "bfbc2_discord.h"
#endif
#include "bfbc2_fps_view.h"
#include "bfbc2_online.h"
#include "bfbc2_options_screen.h"
#include "bfbc2_page_view.h"
#include "bfbc2_pc_pages.h"
#include "bfbc2_start_menu.h"

namespace bfbc2 {

// The key that is down (or was just pressed), by the input system's name, and the mouse buttons ImGui does not report.
std::string PressedKeyName(bool down);
const char* ExtraMouseButton();

class RuntimeSettingsView {
 public:
  explicit RuntimeSettingsView(std::filesystem::path config_path);
  void Show();
  void Hide();
  bool visible() const { return visible_; }
  // Waiting for a key to bind. Every key belongs to that then.
  bool capturing() const { return capture_action_ >= 0; }
  void Draw(ImGuiIO& io, bool embedded);

  // Writing the settings, for the options screen as well (bfbc2_options_screen.cpp).
  void SetKeys(size_t action, const std::vector<std::string>& keys);
  void SetContextKeys(size_t action, const std::vector<std::string>& keys, bool menu);
  void ResetKeys(bool vehicle);
  void SaveRestart(std::string_view name, std::string_view value);
  void SaveNativeRestart(std::string_view name, std::string_view value);
  bool Apply(std::string_view name, std::string_view value);
  const std::string& status() const { return status_; }
  void SetStatus(std::string status) { status_ = std::move(status); }
  void ClearStatus() { status_.clear(); }

 private:
  void DrawKeybinds(unsigned vehicle_context = 0, bool menu = false);
  static constexpr int kMenuCapture = 2000;
  void DrawCapture(ImGuiIO& io);
  static constexpr int kVehicleCapture = 1000;  // capture_action_ from here: a vehicle action
  void ReGpuGraphics();
  bool DrawBool(std::string_view name, const char* label,
                const char* description = nullptr);

  std::filesystem::path config_path_;
  bool visible_ = false;
  bool just_shown_ = false;
  std::string status_;
  int capture_action_ = -1;  // into keybinds::kActions
  size_t capture_slot_ = 0;  // which of its keys, or one more
  bool capture_ready_ = false, capture_done_ = false;
};

class RuntimeSettingsDialog final : public rex::ui::DialogBase {
 public:
  RuntimeSettingsDialog(std::filesystem::path config_path, OnlineMode& online, rex::ui::IUISystem& ui);
  // The PC main menu; from_start: from the first picture on, while the game loads.
  void StartMenuAt(const std::filesystem::path& game_root, bool from_start) { start_.Start(game_root, from_start); }
  void Toggle();
  void Show();
  void Hide();
  // What the game's own menus or F9 ask for without PS Restored: hosting, or the players' matches.
  void ShowPrivate(PrivatePage page);
  bool visible() const { return MenusOpen() || closing_; }
  bool Draw(ImGuiIO& io) override;
  bool WantsExclusiveInput() const override { return visible(); }
  bool NeedsContinuousPaint() const override { return true; }
 private:
  // A question of the game's is answered on its side, also over these menus.
  bool MenusOpen() const {
    return view_.visible() || pages_.form_up() ||
           ((screen_.visible() || pc_.up() || start_.visible() || pause_.visible()) && !pages_.dialog_up());
  }
  bool PageOpen() const { return view_.visible() || screen_.visible() || pc_.up(); }
  void DrawStart(ImGuiIO& io);
  void ProgramKey(const char* action);  // of keybinds::kProgramActions
  void DrawFrameRate(ImGuiIO& io);
  FpsView::Facts FrameFacts(bool all);
  void DrawScreen(ImGuiIO& io);
  void CloseScreen();
  rex::ui::IUISystem& ui_;
  OnlineMode& online_;
  RuntimeSettingsView view_;
  OptionsScreen screen_{view_};
  StartMenu start_;
  PauseMenu pause_;
  PcPages pc_{online_};
  PageView pages_{pc_};
  FpsView fps_;
#ifdef _WIN32
  discord::Presence presence_;
#endif
  double report_key_at_ = -10;
  // A menu has closed and the key that did it is still down: the game does not get it.
  void HoldClosingKey();
  bool was_open_ = false, closing_ = false;
  double closing_since_ = 0;
  bool page_done_ = false;   // the game's options page that is up was left on the screen
  double leaving_until_ = 0;  // the screen stays drawn until the game's page is gone
};

}  // namespace bfbc2
