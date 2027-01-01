#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include <imgui.h>

#include "bfbc2_form.h"

namespace bfbc2 {

class MenuBackdrop;
class PcPages;

// The game's menu pages and questions in the look of the PC menus. The game's page works on behind: it hears the keys,
// and what is clicked here is handed to it (UiBridge::hits). What the pages hold comes as text (bfbc2_game_pages.h).
class PageView {
 public:
  explicit PageView(PcPages& pc) : pc_(pc) {}
  bool page_up() const { return !page_.lines.empty(); }
  // A form of the game's is up, with text to type.
  bool form_up() const { return dialog_up() && dialog_.lines.front().front() == "form"; }
  // It wants an answer, unlike one that only says what is waited for.
  bool dialog_asks() const {
    for (const auto& line : dialog_.lines) {
      if (line[0] == "button") return dialog_up();
    }
    return false;
  }
  bool dialog_up() const { return !dialog_.lines.empty() && !quiet_ && !behind_; }
  // Once a frame, before the menus are drawn: takes over what the game's thread wrote. covered: the start menu is over
  // the game's screen; then the game's word that it loads or saves needs no box of its own.
  void Update(bool covered);
  // The page. menus_up: the start menu covers the picture. frontend: no level is there.
  void DrawPage(ImGuiIO& io, MenuBackdrop& backdrop, bool menus_up, bool frontend);
  // The question, over everything else.
  void DrawDialog(ImGuiIO& io);

 private:
  using Line = std::vector<std::string>;
  struct Doc {
    uint32_t version = 0;
    std::vector<Line> lines;
  };
  struct Row {
    int index = 0;
    std::string flags;
    std::vector<std::string> cells;
    std::string player;
  };
  struct List {
    int id = 0;
    std::string title;
    bool focus = false;
    float weight = 1;
    std::vector<std::string> columns;
    const Line* top = nullptr;
    std::vector<Row> rows;
  };
  struct Panel {
    std::string title;
    float weight = 1;
    std::vector<const Line*> items;
  };
  struct Scroll {
    int first = 0, selected = -1;
  };
  struct Canvas;

  static void Take(Doc& doc, struct SheetSource source);
  void DrawList(const Canvas& c, const List& list, float x, float w, float top, float bottom);
  void DrawGrid(const Canvas& c, const Line& grid, const std::vector<const Line*>& tiles, const std::vector<const Line*>& groups,
                float x, float w, float top, float bottom);
  void DrawPanel(const Canvas& c, const Panel& panel, float x, float w, float top, float bottom, bool wide = false);
  // The kit page, as the game lays it out: a column for the kit and for each weapon or gadget, what is chosen in the
  // middle row, and the soldier beside them.
  void DrawLoadout(const Canvas& c, const std::vector<List>& lists, const Panel* about, const Line* figure, float dt);
  // Battlefield 1943 kits have no soldier art in the installed bundles: draw a 1943 card for them.
  void DrawSheet(ImGuiIO& io, MenuBackdrop& backdrop, const Doc& doc, bool page, bool frontend);
  void DrawCredits(const Canvas& c, const std::vector<const Line*>& credits, float dt);
  void DrawLoading(const Canvas& c, const Line& wait, bool aside = false);
  // A form with text to type, or the licence with its long one: it has the keyboard itself.
  void DrawForm(ImGuiIO& io, const Canvas& c);
  void Publish();

  PcPages& pc_;
  std::string score_player_;
  bool score_add_failed_ = false;
  Doc page_, dialog_;
  bool quiet_ = false;
  bool behind_ = false;  // a box that only says to wait, while the map's own loading page is up
  // The screen while a level loads: its sheet, kept for the moment in which one movie goes and the next comes.
  Doc cover_;
  double cover_at_ = -100, loads_since_ = -1;
  // The credits between two steps of the game's text (30 a second).
  uint32_t credits_version_ = 0;
  std::map<std::string, float> credits_at_;
  float credits_shift_ = 0, credits_speed_ = 0;
  double credits_step_ = 0;
  std::map<int, Scroll> scroll_;
  std::map<int, float> slides_;  // which row each of the kit page's columns has in the middle: on its way to the chosen one
  std::string shown_;  // the page's title: a new page starts at its top
  double known_ = -100, updated_ = -100;
  // While one page goes and the next comes: since when, for the box that says that something loads.
  double gone_ = -1, back_at_ = -1;
  uint32_t back_seen_ = 0;
  uint32_t updates_ = 0;
  float fade_ = 0, dialog_fade_ = 0, dialog_mx_ = -1, dialog_my_ = -1;
  Form form_;
  std::vector<std::string> form_text_;  // as it is typed, by the form's fields
  std::string form_name_;
  float form_scroll_ = 0, form_height_ = 0;
  struct Hit {
    float x, y, w, h;
    uint32_t action;
  };
  std::vector<Hit> hits_;
};

}  // namespace bfbc2
