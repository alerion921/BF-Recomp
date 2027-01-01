#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include <imgui.h>

namespace bfbc2 {

class RuntimeSettingsView;
class MenuBackdrop;
struct Stage;

// The game's options pages on a PC: its own options and the recomp's together, in the look of the game's menus, for the
// keyboard and the mouse. It goes over the game's options page (bfbc2_game_ui.cpp says when that is up) and opens with
// F1 anywhere else. The settings are written by RuntimeSettingsView's functions.
class OptionsScreen {
 public:
  explicit OptionsScreen(RuntimeSettingsView& store) : store_(store) {}

  // page: the game's options page (1 controls, 2 gameplay, 3 sound, 4 graphics), 0 where it was left.
  void Open(int page, bool over_game_page);
  void Close();
  bool visible() const { return visible_; }
  bool over_game_page() const { return over_game_page_; }
  // Waits for a key to bind: every key belongs to that.
  bool capturing() const { return visible_ && capture_ >= 0; }
  // interactive: false while the game's page behind it leaves. backdrop: the game's menu picture to stand on, or null.
  void Draw(ImGuiIO& io, bool interactive, MenuBackdrop* backdrop);

 private:
  enum class Kind { kHeader, kToggle, kChoice, kSlider, kColor, kKeys, kFixed, kAction };
  enum class Save { kLive, kRestart, kNative, kGame };
  struct Row {
    Kind kind = Kind::kHeader;
    std::string label, hint;
    std::string key;                     // the setting, or a name of an action's
    Save save = Save::kLive;
    std::vector<std::string> values;     // of a choice
    std::vector<std::string> names;      // of a kFixed row: what it shows as keys
    double low = 0, high = 1, step = 0.05;
    const char* format = "%.2f";
    const char* low_name = nullptr;      // shown for the lowest value
    double shown_from = 0;               // added to what is shown: the setting counts from there
    size_t option = 0;                   // the game's option (UiBridge)
    int action = -1;                     // a key binding (keybinds::kActions)
    bool vehicle = false;                // of keybinds::kVehicleActions
    bool menu = false;
    bool program = false;                // of keybinds::kProgramActions
  };

  void Build();
  void BuildControls();
  void BuildGameplay();
  void BuildSound();
  void BuildVideo();
  void BuildUi();
  void BuildGraphics();
  void BuildEffects();
  void BuildCrosshair();
  // Where the rows begin and how many are seen.
  float RowsY() const;
  int RowsShown() const;
  void Header(const char* label);
  void Toggle(const char* key, const char* label, const char* hint, Save save = Save::kLive);
  void Choice(const char* key, const char* label, const char* hint, Save save, std::vector<std::string> values,
              std::vector<std::string> names);
  void Slider(const char* key, const char* label, const char* hint, Save save, double low, double high, double step,
              const char* format, const char* low_name = nullptr);
  void Colour(const char* key, const char* label, const char* hint);
  void GameToggle(size_t option, const char* label, const char* hint);
  void GameSlider(size_t option, const char* label, const char* hint);
  void GameChoice(size_t option, const char* label, const char* hint, std::vector<std::string> names);
  void Fixed(const char* label, const char* hint, std::vector<std::string> keys);
  void Action(const char* name, const char* label, const char* hint);

  std::string Value(const Row& row) const;
  double Number(const Row& row) const;
  int Chosen(const Row& row) const;
  void Set(const Row& row, const std::string& value);
  void Step(const Row& row, int direction);
  void Accept(const Row& row);
  void ResetPage();
  void SetKeys(const Row& row, std::vector<std::string> keys);
  void Bind(const Row& row, size_t slot);
  void Unbind(const Row& row, size_t slot);
  void Move(int direction);
  void Tab(int tab);
  void Input(ImGuiIO& io);
  void Capture(ImGuiIO& io);
  void DrawRow(const Row& row, float y, bool selected, ImGuiIO& io, bool interactive);
  void DrawCapture();

  ImVec2 At(float x, float y) const { return ImVec2(left_ + x * scale_, top_ + y * scale_); }
  struct Stage OnStage() const;
  ImU32 Color(int r, int g, int b, int a = 255) const;
  void Box(float x, float y, float w, float h, ImU32 color);
  float Write(float x, float y, const std::string& text, float size, ImU32 color, bool title = false);
  float Width(const std::string& text, float size, bool title = false) const;
  float KeyCap(float x, float y, const std::string& text, bool lit);
  bool Over(float x, float y, float w, float h) const;

  RuntimeSettingsView& store_;
  std::vector<Row> rows_;
  bool visible_ = false, over_game_page_ = false, fresh_ = false, stale_ = false;
  int tab_ = 0, selected_ = 0;
  float scroll_ = 0, scroll_shown_ = 0, fade_ = 0;
  int drag_ = -1;            // a slider that the mouse holds
  int capture_ = -1;         // a row whose key is asked for
  size_t slot_ = 0;
  bool capture_ready_ = false, capture_done_ = false;
  unsigned options_read_ = 0;
  double sure_until_ = 0;    // the controls' page is reset when it is asked for again before then
  bool restart_ = false;     // something was changed that waits for one
  // The stage (1280 x 720) on the screen, and the pointer on it.
  float left_ = 0, top_ = 0, scale_ = 1, mouse_x_ = -1, mouse_y_ = -1;
  ImDrawList* list_ = nullptr;
};

}  // namespace bfbc2
