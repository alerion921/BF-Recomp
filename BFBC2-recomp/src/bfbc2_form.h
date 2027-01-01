#pragma once

// Rows, buttons, choices, lines to type into and tables on the PC menus' stage, for the keyboard and the mouse. A page
// calls them each frame; the keys go to what is chosen, and the arrows go to what lies next to it.
#include <functional>
#include <string>
#include <string_view>
#include <vector>
#include <utility>

#include "bfbc2_menu_stage.h"
#include "bfbc2_keybinds.h"

namespace bfbc2 {

namespace menukeys {
std::string BindingText(Id id);
const std::vector<std::pair<ImGuiKey, std::string>>& KeyboardKeys();
}

class Form {
 public:
  // on: it has the keys and the pointer. Each frame, then the controls, then End.
  enum class Buttons { OnPress, OnRelease };
  void Begin(const Stage& stage, ImGuiIO& io, bool on, Buttons buttons = Buttons::OnPress);
  void End();
  // A page of its own starts with this one chosen.
  void Reset(std::string_view first = {});
  void Choose(std::string_view id) { here_ = id; }

  bool Button(std::string_view id, float x, float y, float w, const std::string& text, bool off = false, char align = 'c',
              float h = look::kPlate + 2, bool alarm = false);
  // A value with its arrows: -1 or 1 when it is changed. Enter and a click on it are 1.
  int Value(std::string_view id, float x, float y, float w, const std::string& name, const std::string& value, bool less = true,
            bool more = true, float h = look::kPlate, float text = look::kText);
  // True when it was changed; done: Enter was pressed in it.
  bool Text(std::string_view id, float x, float y, float w, const std::string& name, std::string& text, size_t most,
            const std::string& hint = {}, bool (*allowed)(char) = nullptr, bool secret = false, bool* done = nullptr);
  bool Tick(std::string_view id, float x, float y, float w, const std::string& name, bool& on);
  // Rows with a scroll bar. row draws one: its number, place, width and the ink for its words. Returns the row that was
  // chosen with Enter or a second click (a click when quick), else -1.
  using RowInk = std::function<void(int row, float x, float y, float w, bool here, ImU32 ink)>;
  int Table(std::string_view id, float x, float y, float w, float h, int count, int& selected, const RowInk& row, bool quick = false,
            float height = look::kRow);
  // Keys along the bottom: the one that was pressed or clicked, else -1. Each key as in Pressed.
  struct Key {
    menukeys::Id key;
    std::string text;
    bool shown = true;
  };
  int Keys(const std::vector<Key>& keys);

  bool back() const { return back_; }
  bool typing() const { return typing_; }
  bool here(std::string_view id) const { return here_ == id; }
  // The control under the pointer, or else the chosen one: for the hint.
  const std::string& pointed() const { return pointed_.empty() ? here_ : pointed_; }
  bool Over(float x, float y, float w, float h) const { return mx_ >= x && mx_ < x + w && my_ >= y && my_ < y + h; }
  bool click() const { return click_; }
  bool on() const { return on_; }
  float wheel() const { return wheel_; }

  void ResetScroll(std::string_view id) {
    for (auto& item : scrolls_) if (item.id == id) item.first = 0, item.seen = -1;
  }

 private:
  struct Item {
    std::string id;
    float x, y, w, h;
    bool sideways, updown;  // takes these arrows itself
  };
  bool Add(std::string_view id, float x, float y, float w, float h, bool sideways, bool updown);

  Stage s_{};
  ImGuiIO* io_ = nullptr;
  std::vector<Item> items_;
  std::string here_, first_, clicked_, pointed_;
  Buttons buttons_ = Buttons::OnPress;
  std::string pressedButton_;
  double clicked_at_ = -1;
  int clicked_row_ = -1;
  struct Scroll {
    std::string id;
    int first = 0, seen = -1;
  };
  std::vector<Scroll> scrolls_;
  look::LineEdit edit_;
  float mx_ = -1, my_ = -1, wheel_ = 0;
  bool on_ = false, moved_ = false, click_ = false, accept_ = false, back_ = false, typing_ = false, was_typing_ = false;
  bool fresh_ = true, edge_ = false;
  int dx_ = 0, dy_ = 0;
};

}  // namespace bfbc2
