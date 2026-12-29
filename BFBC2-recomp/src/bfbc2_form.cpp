#include "bfbc2_form.h"

#include <algorithm>
#include <cfloat>
#include <cmath>

#include "bfbc2_ui_bridge.h"

namespace bfbc2 {
namespace {
void Sound(UiSound sound) { GetUiBridge().sound = sound; }
}  // namespace

void Form::Reset(std::string_view first) {
  first_ = first;
  here_ = first;
  fresh_ = true;
  pressedButton_.clear();
  scrolls_.clear();
  items_.clear();
  typing_ = was_typing_ = false;
  edit_ = {};
}

void Form::Begin(const Stage& stage, ImGuiIO& io, bool on, Buttons buttons) {
  s_ = stage;
  io_ = &io;
  buttons_ = buttons;
  // A new mouse press on the first frame of a launcher page belongs to that page.
  const bool mouse = on && (!fresh_ || buttons == Buttons::OnRelease);
  // The key that opened the page does nothing on it.
  on_ = on && !fresh_;
  if (on) fresh_ = false;
  mx_ = mouse ? (io.MousePos.x - stage.left) / stage.scale : -1;
  my_ = mouse ? (io.MousePos.y - stage.top) / stage.scale : -1;
  moved_ = on_ && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0);
  click_ = mouse && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
  if (!mouse || click_) pressedButton_.clear();
  wheel_ = on_ ? io.MouseWheel : 0;
  was_typing_ = typing_;
  typing_ = false;
  dx_ = dy_ = 0;
  accept_ = back_ = edge_ = false;
  if (on_) {
    const bool letters = !was_typing_;
    if (Pressed({ImGuiKey_UpArrow}, true) || (letters && Pressed({ImGuiKey_W}, true))) dy_ = -1;
    if (Pressed({ImGuiKey_DownArrow}, true) || (letters && Pressed({ImGuiKey_S}, true))) dy_ = 1;
    if (Pressed({ImGuiKey_LeftArrow}, true) || (letters && Pressed({ImGuiKey_A}, true))) dx_ = -1;
    if (Pressed({ImGuiKey_RightArrow}, true) || (letters && Pressed({ImGuiKey_D}, true))) dx_ = 1;
    accept_ = Pressed({ImGuiKey_Enter, ImGuiKey_KeypadEnter}, false) || (letters && Pressed({ImGuiKey_Space}, false));
    back_ = Pressed({ImGuiKey_Escape}, false) || (letters && Pressed({ImGuiKey_Backspace}, false)) ||
            ImGui::IsMouseClicked(ImGuiMouseButton_Right);
  }
  pointed_.clear();
  items_.clear();
}

bool Form::Add(std::string_view id, float x, float y, float w, float h, bool sideways, bool updown) {
  items_.push_back({std::string(id), x, y, w, h, sideways, updown});
  const bool over = Over(x, y, w, h);
  if (over) pointed_ = id;
  if (over && (click_ || (moved_ && !was_typing_)) && here_ != id) {
    here_ = id;
    if (!click_) Sound(kSoundMove);
  }
  return over;
}

void Form::End() {
  if (buttons_ == Buttons::OnRelease && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) pressedButton_.clear();
  if (items_.empty()) return;
  auto it = std::ranges::find(items_, here_, &Item::id);
  if (it == items_.end()) {
    // What was chosen is gone: the first one, or the one the page starts with.
    it = std::ranges::find(items_, first_, &Item::id);
    if (it == items_.end()) it = items_.begin();
    here_ = it->id;
    return;
  }
  if (on_ && ImGui::IsKeyPressed(ImGuiKey_Tab, true)) {
    const size_t at = size_t(it - items_.begin()), n = items_.size();
    here_ = items_[(at + (io_->KeyShift ? n - 1 : 1)) % n].id;
    Sound(kSoundMove);
    return;
  }
  const int dx = it->sideways ? 0 : dx_, dy = it->updown && !edge_ ? 0 : dy_;
  if (!dx && !dy) return;
  // The nearest one that way; what overlaps this one across the way comes first.
  const Item from = *it;
  const Item* best = nullptr;
  float least = FLT_MAX;
  for (const Item& to : items_) {
    if (to.id == from.id) continue;
    float way, across;
    if (dy) {
      way = dy > 0 ? to.y - (from.y + from.h) : from.y - (to.y + to.h);
      across = std::max({0.0f, to.x - (from.x + from.w), from.x - (to.x + to.w)});
    } else {
      way = dx > 0 ? to.x - (from.x + from.w) : from.x - (to.x + to.w);
      // Beside: as high as the other one, or as near to it as it goes.
      across = std::max({0.0f, to.y - (from.y + from.h), from.y - (to.y + to.h)}) * 3;
    }
    if (way < -4) continue;
    const float distance = std::max(way, 0.0f) + across * 4 + (dy ? std::abs(to.x - from.x) : std::abs(to.y - from.y)) * 0.01f;
    if (distance < least) least = distance, best = &to;
  }
  if (best) {
    here_ = best->id;
    Sound(kSoundMove);
  }
}

bool Form::Button(std::string_view id, float x, float y, float w, const std::string& text, bool off, char align, float h, bool alarm) {
  const bool over = off ? false : Add(id, x, y, w, h, false, false);
  const bool here = !off && here_ == id;
  if (alarm && !off) {
    // Red: not to be pressed without a reason.
    s_.Box(x, y, w, h, here ? s_.Color(214, 58, 44) : s_.Color(214, 58, 44, 110));
    if (here || over) s_.Box(x, y, 4, h, look::InkOf(s_).white);
    look::Words(s_, x + 14, y, w - 28, h, Upper(text), look::InkOf(s_).white, align);
  } else {
    look::Plate(s_, x, y, w, h, here, true, over);
    look::Words(s_, x + 14, y, w - 28, h, Upper(text), look::On(s_, here, true, off), align);
  }
  bool activate = over && click_;
  if (buttons_ == Buttons::OnRelease) {
    if (activate) pressedButton_ = id;
    activate = over && pressedButton_ == id && ImGui::IsMouseReleased(ImGuiMouseButton_Left);
  }
  if (off || !((here && accept_) || activate)) return false;
  Sound(kSoundSelect);
  return true;
}

int Form::Value(std::string_view id, float x, float y, float w, const std::string& name, const std::string& value, bool less,
                bool more, float h, float text) {
  const bool over = Add(id, x, y, w, h, true, false), here = here_ == id;
  look::Plate(s_, x, y, w, h, here, true, over);
  const ImU32 ink = look::On(s_, here, true, false);
  const bool alone = name.empty();  // the value has the whole row
  const float vx = alone ? x : x + w * 0.5f, vw = (alone ? w : w * 0.5f) - 6;
  look::Words(s_, x + 14, y, w * 0.5f - 18, h, Upper(name), ink, 'l', text);
  look::Words(s_, vx + 24, y, vw - 48, h, Upper(value), ink, 'c', text);
  const auto arrow = [&](bool can, bool hot) {
    const look::Ink all = look::InkOf(s_);
    return !can ? all.faint : hot && !here ? all.orange : ink;
  };
  const bool on_less = Over(vx, y, 28, h);
  look::Arrow(s_, vx + 12, y + h * 0.5f, false, arrow(less, on_less));
  look::Arrow(s_, vx + vw - 12, y + h * 0.5f, true, arrow(more, Over(vx + 28, y, vw - 28, h)));
  int by = 0;
  if (over && click_) by = on_less ? -1 : 1;
  if (here && dx_) by = dx_;
  if (here && accept_) by = 1;
  if ((by < 0 && !less) || (by > 0 && !more)) by = 0;
  if (by) Sound(kSoundChange);
  return by;
}

bool Form::Text(std::string_view id, float x, float y, float w, const std::string& name, std::string& text, size_t most,
                const std::string& hint, bool (*allowed)(char), bool secret, bool* done) {
  const float h = name.empty() ? 36.f : 58.f;
  const bool over = Add(id, x, y, w, h, true, false), here = here_ == id;
  const bool types = here && on_;
  bool changed = false;
  if (types) {
    typing_ = true;
    if (done) *done = accept_;
    if (edit_.id != id) edit_ = {std::string(id), text.size(), text.size()};
    changed = TypeInto(s_, *io_, edit_, x, w, mx_, over && click_, text, most, allowed, secret);
  } else if (edit_.id == id && on_) {
    edit_ = {};
  }
  look::Field(s_, x, y, w, name, secret ? std::string(text.size(), '*') : text, types ? &edit_ : nullptr, over, hint);
  return changed;
}

bool Form::Tick(std::string_view id, float x, float y, float w, const std::string& name, bool& on) {
  constexpr float h = look::kPlate;
  const bool over = Add(id, x, y, w, h, false, false), here = here_ == id;
  look::Plate(s_, x, y, w, h, here, true, over);
  look::Tick(s_, x + 10, y + (h - 18) * 0.5f, on, here);
  look::Words(s_, x + 40, y, w - 50, h, name, look::On(s_, here, true, false));
  if (!((here && accept_) || (over && click_))) return false;
  on = !on;
  Sound(kSoundChange);
  return true;
}

int Form::Table(std::string_view id, float x, float y, float w, float h, int count, int& selected, const RowInk& row, bool quick,
                float height) {
  if (count <= 0) return -1;
  const int room = std::max(1, int(h / height));
  Add(id, x, y, w, std::min(h, float(count) * height), false, true);
  const bool here = here_ == id;
  selected = std::clamp(selected, 0, count - 1);
  auto scroll = std::ranges::find(scrolls_, id, &Scroll::id);
  if (scroll == scrolls_.end()) scroll = scrolls_.insert(scrolls_.end(), {std::string(id)});
  if (here && dy_) {
    const int next = selected + dy_;
    if (next < 0 || next >= count) edge_ = true;  // out of the table
    else selected = next, Sound(kSoundMove);
  }
  if (here && on_) {
    int jump = 0;
    if (ImGui::IsKeyPressed(ImGuiKey_PageDown, true)) jump = room - 1;
    if (ImGui::IsKeyPressed(ImGuiKey_PageUp, true)) jump = 1 - room;
    if (jump) selected = std::clamp(selected + jump, 0, count - 1), Sound(kSoundMove);
  }
  if (scroll->seen != selected) {
    scroll->first = std::clamp(scroll->first, selected - room + 1, selected);
    scroll->seen = selected;
  }
  if (Over(x, y, w + 10, h) && wheel_ != 0) scroll->first -= int(std::round(wheel_ * 3));
  scroll->first = std::clamp(scroll->first, 0, std::max(0, count - room));
  int accepted = here && accept_ ? selected : -1;
  for (int i = scroll->first; i < std::min(count, scroll->first + room); ++i, y += height) {
    const bool over = Over(x, y, w, height - 2);
    if (over && click_) {
      const bool again = clicked_ == id && clicked_row_ == i && ImGui::GetTime() - clicked_at_ < 0.6;
      if (quick || again) accepted = i;
      clicked_ = id;
      clicked_row_ = i;
      clicked_at_ = ImGui::GetTime();
      if (selected != i) Sound(kSoundMove);
      selected = scroll->seen = i;
    }
    const bool chosen = selected == i;
    look::Plate(s_, x, y, w, height - 2, chosen, here, over);
    row(i, x, y, w, chosen && here, look::On(s_, chosen, here, false));
  }
  if (count > room) {
    const float track = float(room) * height - 2, start = y - float(room) * height;
    const float bar = std::max(16.0f, track * float(room) / float(count));
    s_.Box(x + w + 4, start, 3, track, s_.Color(255, 255, 255, 30));
    s_.Box(x + w + 4, start + (track - bar) * float(scroll->first) / float(count - room), 3, bar, look::InkOf(s_).orange);
  }
  if (accepted >= 0) Sound(kSoundSelect);
  return accepted;
}

int Form::Keys(const std::vector<Key>& keys) {
  std::vector<look::Prompt> prompts;
  std::vector<int> which;
  int pressed = -1;
  for (size_t i = 0; i < keys.size(); ++i) {
    if (!keys[i].shown) continue;
    prompts.push_back({keys[i].cap, keys[i].text});
    which.push_back(int(i));
    // Enter and Escape are the controls' and the page's; a letter is typed where one types.
    const ImGuiKey key = keys[i].key;
    const bool letter = key >= ImGuiKey_0 && key <= ImGuiKey_Z;
    if (on_ && key != ImGuiKey_None && key != ImGuiKey_Enter && key != ImGuiKey_Escape && !(letter && typing_) &&
        !((key == ImGuiKey_Delete || key == ImGuiKey_Backspace) && typing_) && ImGui::IsKeyPressed(key, false)) {
      pressed = int(i);
    }
  }
  const int over = look::Prompts(s_, look::kRight, prompts, mx_, my_);
  if (over >= 0 && click_) pressed = which[size_t(over)];
  if (pressed >= 0) Sound(kSoundSelect);
  return pressed;
}

}  // namespace bfbc2
