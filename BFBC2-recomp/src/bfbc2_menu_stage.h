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
// What the keys do, along the bottom. Each has its place in areas, for the pointer; returns the one it is over, or -1.
struct Prompt {
  std::string key, text;
};
int Prompts(const Stage& s, float right, const std::vector<Prompt>& prompts, float mx, float my, std::vector<ImVec4>* areas = nullptr);
// The dark sheet over the left half in a level: the rest and the game's map stay in sight.
void HalfSheet(const Stage& s, const ImVec2& size);

}  // namespace look

// A window over the whole screen that the menus draw on; End() follows in any case.
bool BeginScreen(const char* name, const ImVec2& size);
bool Pressed(std::initializer_list<ImGuiKey> keys, bool repeat);

}  // namespace bfbc2
