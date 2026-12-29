#pragma once

// What the PC menus (bfbc2_start_menu.cpp, bfbc2_page_view.cpp) draw with: the stage, the game's lettering and texts.
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

#include <imgui.h>

#include "bfbc2_game_font.h"

namespace bfbc2 {

// The words for a text key of the game's: its own text, or ours for a key that has none.
std::string MenuText(std::string_view key);
// A field of a page's sheet (bfbc2_game_pages.h): a key, or words; \x1f starts what goes into it.
std::string FieldText(std::string_view field);
std::string Upper(std::string text);
// What an entry of a menu does, in a sentence or two: by its text key, or by the names of our own pages' controls
// ("host/port"). Empty when there is nothing to say.
std::string MenuHint(std::string_view key);

// Drawing in stage units, 1280 x 720 as the game's movies.
struct Stage {
  ImDrawList* list;
  float left, top, scale, fade;

  ImVec2 At(float x, float y) const { return ImVec2(left + x * scale, top + y * scale); }
  ImU32 Color(int r, int g, int b, int a = 255) const { return IM_COL32(r, g, b, int(float(a) * fade)); }
  void Box(float x, float y, float w, float h, ImU32 color) const { list->AddRectFilled(At(x, y), At(x + w, y + h), color); }
  static ImFont* Font(bool title) {
    ImFont* font = title ? game_font::Title() : game_font::Text();
    return font ? font : ImGui::GetFont();
  }
  float Width(const std::string& text, float size, bool title = false) const {
    return Font(title)->CalcTextSizeA(size * scale, FLT_MAX, 0, text.c_str(), text.c_str() + text.size()).x / scale;
  }
  void Write(float x, float y, const std::string& text, float size, ImU32 color, bool title = false) const {
    const ImVec2 at = At(x, y);
    list->AddText(Font(title), size * scale, ImVec2(std::round(at.x), std::round(at.y)), color, text.c_str(),
                  text.c_str() + text.size());
  }
  // Several lines; returns their height.
  float WriteWrapped(float x, float y, float width, const std::string& text, float size, ImU32 color) const {
    ImFont* font = Font(false);
    const char *from = text.c_str(), *to = from + text.size();
    const ImVec2 at = At(x, y);
    list->AddText(font, size * scale, ImVec2(std::round(at.x), std::round(at.y)), color, from, to, width * scale);
    return font->CalcTextSizeA(size * scale, FLT_MAX, width * scale, from, to).y / scale;
  }
};

inline Stage StageOf(ImDrawList* list, const ImVec2& size, float fade) {
  const float scale = std::min(size.x / 1280.0f, size.y / 720.0f);
  return {list, (size.x - 1280.0f * scale) * 0.5f, (size.y - 720.0f * scale) * 0.5f, scale, fade};
}

// The one look of all the PC menus: the start menu, the in-game menu, the options, the game's pages and its questions
// take their title, rows, tabs and prompts from here.
namespace look {

// From the left edge; a menu's width; a row with its gap; the size of a row's words.
inline constexpr float kLeft = 66, kRight = 1214, kMenu = 420, kRow = 34, kPlate = 32, kText = 18, kTop = 130, kPromptY = 648;

// The place in a line that is typed: the caret and the other end of what is selected, in bytes, and the first one shown.
struct LineEdit {
  std::string id;
  size_t at = 0, mark = 0, first = 0;
  bool drag = false;
  double moved = 0;  // the caret does not blink right after a step
};

struct Ink {
  ImU32 orange, white, grey, dark, faint, red, note;
};
Ink InkOf(const Stage& s);
// The bar, the section over the title, the title.
void Title(const Stage& s, const std::string& section, const std::string& title, float right, bool alarm = false);
// A row's or a button's plate, and the colour of the words on it. here: chosen; focus: its list has the keys.
void Plate(const Stage& s, float x, float y, float w, float h, bool here, bool focus, bool over);
ImU32 On(const Stage& s, bool here, bool focus, bool off);
// One line in the room it has: smaller first, then cut. align: 'r' to the right end, 'c' in the middle.
void Fit(const Stage& s, float x, float y, float w, std::string text, float size, ImU32 color, char align = 'l');
// Words on a plate, in its middle of the height.
void Words(const Stage& s, float x, float y, float w, float h, const std::string& text, ImU32 color, char align = 'l', float size = kText);
// A key as a light cap; returns its width.
float KeyCap(const Stage& s, float x, float y, const std::string& key, bool lit = false);
float KeyWidth(const Stage& s, const std::string& key);
void Arrow(const Stage& s, float x, float y, bool right, ImU32 color);
// A kit's sign around its middle, 12 units high at size 1: 0 assault, 1 demolition/engineer, 2 recon, 3 specialist,
// 4 support/medic, below 0 a cross for dead.
void KitSign(const Stage& s, float x, float y, int kit, ImU32 color, float size = 1);
// A line to type into, with its name above it. hint: shown while it is empty. edit: where in it one is, while it has the
// keys.
void Field(const Stage& s, float x, float y, float w, const std::string& name, const std::string& text, const LineEdit* edit,
           bool over, const std::string& hint = {});
// A box in the middle of the screen while something loads.
void Busy(const Stage& s, const std::string& text);
// A bar that fills, or runs when part is below 0.
void Progress(const Stage& s, float x, float y, float w, float part);
// A tick box's square.
void Tick(const Stage& s, float x, float y, bool on, bool here);
// What the keys do, along the bottom. Each has its place in areas, for the pointer; returns the one it is over, or -1.
struct Prompt {
  std::string key, text;
};
int Prompts(const Stage& s, float right, const std::vector<Prompt>& prompts, float mx, float my, std::vector<ImVec4>* areas = nullptr);
// The boxes at the right side of the main menu, all of one width.
inline constexpr float kSide = 480;
// The box at the bottom right with what the chosen entry does. After the prompts: it keeps clear of them.
void Hint(const Stage& s, const std::string& title, const std::string& text);
// The dark sheet over the left half in a level: the rest and the game's map stay in sight.
void HalfSheet(const Stage& s, const ImVec2& size);

}  // namespace look

// A line as in every PC program: the caret with a click, the arrows, Home and End; selecting with the mouse, Shift, a
// double click and Ctrl+A; Ctrl+C, X and V. x and w: the line's box, mx: the pointer; press: it was clicked in this
// frame. most: its longest, in bytes. allowed: which characters, all of them without it. secret: shown as stars and not
// copied. True when it changed.
bool TypeInto(const Stage& s, ImGuiIO& io, look::LineEdit& edit, float x, float w, float mx, bool press, std::string& text,
              size_t most, bool (*allowed)(char) = nullptr, bool secret = false);

// A window over the whole screen that the menus draw on; End() follows in any case. mouse: it takes the mouse for
// itself. Without it the mouse goes on to the game's side: the game's pages and questions are clicked there
// (bfbc2_game_ui.cpp), and a window of ours under the pointer would keep every move, click and turn of the wheel.
bool BeginScreen(const char* name, const ImVec2& size, bool mouse = true);
bool Pressed(std::initializer_list<ImGuiKey> keys, bool repeat);

}  // namespace bfbc2
