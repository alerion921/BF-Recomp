#include "bfbc2_page_view.h"
#include <rex/cvar.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <string_view>

#include <imgui_internal.h>

#include "bfbc2_apt_codes.h"
#include "bfbc2_game_images.h"
#include "bfbc2_icons.h"
#include "bfbc2_level_movie.h"
#include "bfbc2_keybinds.h"
#include "bfbc2_menu_stage.h"
#include "bfbc2_pc_pages.h"
#include "bfbc2_start_menu.h"
#include "bfbc2_ui_bridge.h"

namespace bfbc2 {

struct SheetSource {
  UiBridge::Sheet* sheet;
};

struct PageView::Canvas : look::Ink {
  Stage s;
  float mx, my;
  int wheel = 0;
  bool browsing = false;
  std::vector<Hit>* hits;

  Canvas(const Stage& stage, float x, float y, std::vector<Hit>* out) : Ink(look::InkOf(stage)), s(stage), mx(x), my(y), hits(out) {}
  bool Over(float x, float y, float w, float h) const { return mx >= x && mx < x + w && my >= y && my < y + h; }
  void Take(float x, float y, float w, float h, uint32_t action) const { hits->push_back({x, y, w, h, action}); }
  void Fit(float x, float y, float w, const std::string& text, float size, ImU32 color, char align = 'l') const {
    look::Fit(s, x, y, w, text, size, color, align);
  }
  // One of the game's pictures, whole, in the middle of the room it has. False until it is there.
  bool Picture(const std::string& name, float x, float y, float w, float h, int alpha = 255, bool large = false) const {
    const game_images::Picture* picture = game_images::Find(name, large);
    if (!picture || w <= 0 || h <= 0) return false;
    const float scale = std::min(w / picture->width, h / picture->height), pw = picture->width * scale, ph = picture->height * scale;
    x += (w - pw) * 0.5f;
    y += (h - ph) * 0.5f;
    s.list->AddImage(picture->texture->GetTexRef(), s.At(x, y), s.At(x + pw, y + ph), ImVec2(0, 0), ImVec2(1, 1), s.Color(255, 255, 255, alpha));
    return true;
  }
  // The same as a plate of ours, from the top of its room on. Returns its height, 0 until it is there.
  float Framed(const std::string& name, float x, float y, float w, float h) const {
    const game_images::Picture* picture = game_images::Find(name, true);
    if (!picture) return 0;
    const float scale = std::min(w / picture->width, h / picture->height), pw = picture->width * scale, ph = picture->height * scale;
    x += (w - pw) * 0.5f;
    s.Box(x - 1, y - 1, pw + 2, ph + 2, s.Color(255, 255, 255, 60));
    s.list->AddImage(picture->texture->GetTexRef(), s.At(x, y), s.At(x + pw, y + ph), ImVec2(0, 0), ImVec2(1, 1), s.Color(255, 255, 255));
    s.Box(x - 1, y - 3, pw + 2, 3, orange);
    return ph;
  }
};

namespace {

float Real(const std::string& text, float fallback) {
  char* end = nullptr;
  const float v = std::strtof(text.c_str(), &end);
  return end != text.c_str() && std::isfinite(v) ? v : fallback;
}
int Int(const std::string& text) { return std::atoi(text.c_str()); }
const std::string& Field(const std::vector<std::string>& line, size_t i) {
  static const std::string kNone;
  return i < line.size() ? line[i] : kNone;
}
bool Has(const std::string& flags, char flag) { return flags.find(flag) != std::string::npos; }

// The key that a prompt's button has in the menus (kKeys in bfbc2_game_ui.cpp).
std::string KeyOf(uint32_t code) {
  switch (code) {
    case apt::kCancelDeploy:
    case apt::kA: return menukeys::Label(menukeys::Confirm);
    case apt::kB: return menukeys::Label(menukeys::Back);
    case apt::kLB: return menukeys::Label(menukeys::Previous);
    case apt::kRB: return menukeys::Label(menukeys::Next);
    case apt::kLT: return menukeys::Label(menukeys::First);
    case apt::kRT: return menukeys::Label(menukeys::Last);
    case apt::kStart:
    case apt::kMatchMenu: return menukeys::Label(menukeys::Focus);
    case apt::kOptionsPage: return Upper(keybinds::DisplayName(keybinds::FirstKey("bfbc2_key_options")));
    case apt::kX: return menukeys::Label(menukeys::Primary);
    case apt::kY: return menukeys::Label(menukeys::Secondary);
    case apt::kSelect: return menukeys::Label(menukeys::Filter);
    default: return {};
  }
}

const char* PartOf(const std::string& section) {
  if (section == "@VERTICAL_SINGLEPLAYER") return "sp";
  if (section == "@VERTICAL_MULTIPLAYER" || section == "@VERTICAL_COOP") return "mp";
  return "extras";
}

}  // namespace

void PageView::Take(Doc& doc, SheetSource source) {
  UiBridge::Sheet& sheet = *source.sheet;
  const uint32_t version = sheet.version.load(std::memory_order_acquire);
  if (version == doc.version) return;
  doc.version = version;
  doc.lines.clear();
  if (!version) return;
  std::string text;
  while (sheet.lock.test_and_set(std::memory_order_acquire)) {}
  text.assign(sheet.text, std::min<size_t>(sheet.size, sizeof(sheet.text)));
  sheet.lock.clear(std::memory_order_release);
  std::string_view rest(text);
  while (!rest.empty()) {
    const size_t end = rest.find('\n');
    std::string_view line = rest.substr(0, end);
    rest.remove_prefix(end == std::string_view::npos ? rest.size() : end + 1);
    Line fields;
    while (true) {
      const size_t tab = line.find('\t');
      fields.emplace_back(line.substr(0, tab));
      if (tab == std::string_view::npos) break;
      line.remove_prefix(tab + 1);
    }
    doc.lines.push_back(std::move(fields));
  }
}

void PageView::Update(bool covered) {
  UiBridge& bridge = GetUiBridge();
  Take(page_, {&bridge.page_sheet});
  Take(dialog_, {&bridge.dialog_sheet});
  if (!bridge.quick_board || !bridge.score_mouse || !page_up()) score_player_.clear();
  quiet_ = covered && !dialog_.lines.empty() && Field(dialog_.lines.front(), 3) == "1" && Field(dialog_.lines.front(), 2).starts_with("TCR_");
  const double now = ImGui::GetTime();
  if (const uint32_t updates = bridge.updates.load(); updates != updates_) {
    updates_ = updates;
    updated_ = now;
  }
  hits_.clear();
}

void PageView::Publish() {
  UiBridge& bridge = GetUiBridge();
  while (bridge.hits_lock.test_and_set(std::memory_order_acquire)) {}
  bridge.hit_count = int(std::min<size_t>(hits_.size(), UiBridge::kMaxHits));
  for (int i = 0; i < bridge.hit_count; ++i) {
    const Hit& h = hits_[size_t(i)];
    bridge.hits[size_t(i)] = {h.x, h.y, h.w, h.h, h.action};
  }
  bridge.hits_lock.clear(std::memory_order_release);
}

void PageView::DrawList(const Canvas& c, const List& list, float x, float w, float top, float bottom) {
  const Stage& s = c.s;
  float y = top;
  if (!list.title.empty()) {
    c.Fit(x, y, w, Upper(FieldText(list.title)), 18, list.focus ? c.orange : c.grey);
    y += 27;
  }
  if (list.top) {
    // What is chosen in this list, with its picture.
    const std::string name = Upper(FieldText(Field(*list.top, 2)));
    s.Box(x, y, w, 70, s.Color(255, 255, 255, list.focus ? 40 : 24));
    s.Box(x, y + 68, w, 2, list.focus ? c.orange : s.Color(255, 255, 255, 60));
    if (Field(*list.top, 1).empty()) {
      c.Fit(x + 10, y + 24, w - 20, name, 22, c.white, 'c');
    } else {
      c.Picture(Field(*list.top, 1), x + 6, y + 5, w - 12, 38);
      c.Fit(x + 6, y + 46, w - 12, name, 15, c.white, 'c');
    }
    y += 76;
  }
  // heading:width:align
  struct Column {
    std::string name;
    float x, w;
    char align;
    bool marked;
  };
  std::vector<Column> columns;
  float total = 0;
  bool heads = false;
  for (const std::string& field : list.columns) {
    Column column{{}, 0, 1, 'l', false};
    std::string_view rest(field);
    if (rest.starts_with('*')) column.marked = true, rest.remove_prefix(1);
    const size_t a = rest.find(':'), b = a == std::string_view::npos ? a : rest.find(':', a + 1);
    column.name = std::string(rest.substr(0, a));
    if (a != std::string_view::npos) column.w = Real(std::string(rest.substr(a + 1, b == std::string_view::npos ? b : b - a - 1)), 1);
    if (b != std::string_view::npos && b + 1 < rest.size()) column.align = rest[b + 1];
    total += column.w;
    heads = heads || !column.name.empty();
    columns.push_back(std::move(column));
  }
  if (columns.empty()) columns.push_back({{}, 0, 1, 'l', false}), total = 1;
  constexpr float kPad = 14;
  float at = x + kPad;
  for (Column& column : columns) {
    column.x = at;
    column.w = (w - 2 * kPad - 6) * column.w / total;
    at += column.w;
  }
  if (heads) {
    for (const Column& column : columns) {
      c.Fit(column.x, y, column.w - 8, Upper(FieldText(column.name)), 14, column.marked ? c.orange : c.grey, column.align);
    }
    y += 22;
  }
  const float height = list.rows.size() > 14 ? 28.f : look::kRow;
  const int room = std::max(1, int((bottom - y) / height)), count = int(list.rows.size());
  int selected = -1;
  for (int i = 0; i < count; ++i) {
    if (Has(list.rows[size_t(i)].flags, 's')) selected = i;
  }
  Scroll& scroll = scroll_[list.id];
  if (selected != scroll.selected && selected >= 0) {
    if (selected < scroll.first + 1) scroll.first = selected - 1;
    if (selected > scroll.first + room - 2) scroll.first = selected - room + 2;
  }
  scroll.selected = selected;
  if (c.wheel && c.Over(x, top, w + 7, bottom - top))
    scroll.first -= 3 * c.wheel;
  scroll.first = std::clamp(scroll.first, 0, std::max(0, count - room));
  for (int i = scroll.first; i < std::min(count, scroll.first + room); ++i, y += height) {
    const Row& row = list.rows[size_t(i)];
    const bool off = Has(row.flags, 'd'), heading = Has(row.flags, 'h'), here = Has(row.flags, 's') && !heading;
    const bool takes = !off && !heading && !Has(row.flags, 'x') && (!c.browsing || !row.player.empty());
    const bool over = takes && c.Over(x, y, w, height - 2);
    const float ty = y + (height - 2 - 18) * 0.5f - 2;
    if (heading) {
      if (!Field(row.cells, 0).empty()) c.Fit(x + kPad, ty, w * 0.7f, Upper(FieldText(row.cells[0])), 16, c.orange);
      if (row.cells.size() > 1) c.Fit(x + kPad, ty, w - 2 * kPad - 6, Upper(FieldText(row.cells[1])), 16, c.orange, 'r');
      s.Box(x, y + height - 4, w, 1, s.Color(255, 255, 255, 40));
      continue;
    }
    const bool spawn = Has(row.flags, 'p');
    look::Plate(s, x, y, w, height - 2, here && !spawn, list.focus, over);
    if (spawn && here) s.Box(x, y, 4, height - 2, c.orange);
    const ImU32 color = Has(row.flags, 'r') ? (here && list.focus ? s.Color(98, 0, 0) : s.Color(255, 98, 98))
                        : spawn ? (Has(row.flags, 'q') ? (off ? s.Color(224, 120, 120) : s.Color(150, 214, 120))
                                                       : (off ? c.grey : c.white))
                        : Has(row.flags, 'm') && !(here && list.focus)   ? c.note
                        : Has(row.flags, 'q') && !(here && list.focus) ? s.Color(150, 214, 120)
                                                                       : look::On(s, here, list.focus, off);
    if (c.browsing) {
      if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        score_player_ = row.player;
        score_add_failed_ = false;
      }
      if (!row.player.empty() && row.player == score_player_) s.Box(x, y, 4, height - 2, c.orange);
    } else if (takes) {
      c.Take(x, y, w, height - 2, MakeAction(UiAction::kRow, uint32_t(list.id), uint32_t(row.index)));
    }
    if (Has(row.flags, 'v')) {
      // A value with its arrows on the right half.
      const float vx = x + w * 0.5f, vw = w * 0.5f - 8;
      c.Fit(x + kPad, ty, w * 0.5f - kPad - 8, Upper(FieldText(Field(row.cells, 0))), 18, color);
      c.Fit(vx + 24, ty, vw - 48, Upper(FieldText(Field(row.cells, 1))), 18, color, 'c');
      if (takes) {
        const float ay = y + height * 0.5f - 1;
        const bool less = Field(row.cells, 2) == "1", more = Field(row.cells, 3) == "1";
        const auto shade = [&](bool on, bool hot) { return !on ? c.faint : hot && !(here && list.focus) ? c.orange : color; };
        look::Arrow(s, vx + 12, ay, false, shade(less, c.Over(vx, y, 26, height)));
        look::Arrow(s, vx + vw - 12, ay, true, shade(more, c.Over(vx + 26, y, vw - 26, height)));
        if (more) c.Take(vx + 26, y, vw - 26, height - 2, MakeAction(UiAction::kMore, uint32_t(list.id), uint32_t(row.index)));
        if (less) c.Take(vx, y, 26, height - 2, MakeAction(UiAction::kLess, uint32_t(list.id), uint32_t(row.index)));
      }
      continue;
    }
    for (size_t k = 0; k < columns.size() && k < row.cells.size(); ++k) {
      const std::string& cell = row.cells[k];
      if (!cell.empty() && cell[0] == '\x1d') {
        // \x1d picture \x1d name: an icon leading its words (a rank on the scoreboard).
        const size_t second = cell.find('\x1d', 1);
        const std::string picture = cell.substr(1, second == std::string::npos ? std::string::npos : second - 1);
        const std::string label = second == std::string::npos ? std::string() : FieldText(cell.substr(second + 1));
        const float cw = columns[k].w - 8;
        const float icon = std::min(22.0f, height - 8);
        const float ix = columns[k].x, iy = y + (height - 2 - icon) * 0.5f;
        const bool drew = !picture.empty() && c.Picture(picture, ix, iy, icon, icon);
        const float skip = drew ? icon + 5 : 0;
        if (!label.empty() && cw > skip) c.Fit(ix + skip, ty, cw - skip, label, 18, color, columns[k].align);
        continue;
      }
      const std::string text = FieldText(cell);
      const bool alone = columns.size() == 1;
      c.Fit(columns[k].x, ty, columns[k].w - (alone ? 0 : 8), alone ? Upper(text) : text, 18, color, columns[k].align);
    }
  }
  if (count > room) {
    const float track = room * height - 2, start = y - room * height, bar = std::max(16.0f, track * room / count);
    s.Box(x + w + 4, start, 3, track, s.Color(255, 255, 255, 30));
    s.Box(x + w + 4, start + (track - bar) * float(scroll.first) / float(count - room), 3, bar, c.orange);
  }
}

void PageView::DrawLoadout(const Canvas& c, const std::vector<List>& lists, const Panel* about, const Line* figure, float dt) {
  const Stage& s = c.s;
  constexpr float kEnd = 990, kGap = 6, kFrom = 150, kTo = 442, kMiddle = (kFrom + kTo) * 0.5f, kBig = 104, kSmall = 44, kRowGap = 4;
  constexpr float kFirst = (kBig + kSmall) * 0.5f + kRowGap;
  // The row of what is chosen.
  s.Box(look::kLeft - 8, kMiddle - kBig * 0.5f - 8, kEnd - look::kLeft + 16, kBig + 16, s.Color(255, 255, 255, 16));
  s.Box(look::kLeft - 8, kMiddle - kBig * 0.5f - 8, kEnd - look::kLeft + 16, 1, s.Color(255, 255, 255, 50));
  s.Box(look::kLeft - 8, kMiddle + kBig * 0.5f + 7, kEnd - look::kLeft + 16, 1, s.Color(255, 255, 255, 50));
  float total = 0;
  for (const List& l : lists) total += l.weight;
  const float room = kEnd - look::kLeft - kGap * float(lists.size() - 1);
  float x = look::kLeft;
  for (const List& l : lists) {
    const float w = room * l.weight / total;
    const int count = int(l.rows.size());
    int selected = 0;
    for (int i = 0; i < count; ++i) {
      if (Has(l.rows[size_t(i)].flags, 's')) selected = i;
    }
    const auto [slide, fresh] = slides_.try_emplace(l.id, float(selected));
    float& at = slide->second;
    if (fresh || count == 1 || std::abs(at - float(selected)) > 12) at = float(selected);
    at += (float(selected) - at) * std::min(1.0f, dt * 16);
    if (std::abs(at - float(selected)) < 0.01f) at = float(selected);

    c.Fit(x + 2, 121, w - 4, Upper(FieldText(l.title)), 16, l.focus ? c.orange : c.grey);
    s.Box(x, 142, w, 2, l.focus ? c.orange : s.Color(255, 255, 255, 40));
    s.list->PushClipRect(s.At(x, kFrom), s.At(x + w, kTo), true);
    for (int i = 0; i < count; ++i) {
      const Row& row = l.rows[size_t(i)];
      const float d = float(i) - at, far = std::abs(d), near = std::max(0.0f, 1 - far);
      const float shift = far < 1 ? far * kFirst : kFirst + (far - 1) * (kSmall + kRowGap);
      const float h = kSmall + (kBig - kSmall) * near, y = kMiddle + (d < 0 ? -shift : shift) - h * 0.5f;
      if (y + h < kFrom || y > kTo) continue;
      const bool off = Has(row.flags, 'd'), here = i == selected;
      const float seen_from = std::max(y, kFrom), seen_to = std::min(y + h, kTo);
      const bool fixed = Has(row.flags, 'f');
      const bool over = !fixed && !off && c.Over(x, seen_from, w, seen_to - seen_from);
      look::Plate(s, x, y, w, h, here, l.focus, over);
      const ImU32 ink = look::On(s, here, l.focus, off);
      const std::string name = Upper(FieldText(Field(row.cells, 0)));
      const std::string& picture = Field(row.cells, 1);
      const int light = off ? 60 : 255;
      if (picture.empty()) {
        const std::string& kit = Field(row.cells, 2);
        const float in = kit.empty() ? 12.f : 32.f + 8 * near;
        if (!kit.empty()) look::KitSign(s, x + 17 + 3 * near, y + h * 0.5f, Int(kit), ink, 1.25f + 0.5f * near);
        c.Fit(x + in, y + h * 0.5f - 12 - 2 * near, w - in - 6, name, kit.empty() ? 17 + 4 * near : 15 + 2 * near, ink);
      } else if (near > 0.5f) {
        c.Picture(picture, x + 6, y + 6, w - 12, h - 32, light);
        c.Fit(x + 5, y + h - 23, w - 10, name, 15, ink, 'c');
      } else {
        c.Picture(picture, x + 4, y + 3, w - 8, h - 19, light);
        c.Fit(x + 5, y + h - 16, w - 10, name, 12.5f, ink, 'c');
      }
      if (off) {
        // Not unlocked yet.
        const float lx = x + w - 15, ly = y + 6;
        s.Box(lx, ly + 5, 10, 8, c.grey);
        s.list->AddRect(s.At(lx + 2, ly), s.At(lx + 8, ly + 8), c.grey, 3 * s.scale, 0, 1.5f * s.scale);
      } else if (!fixed && seen_to - seen_from > 12) {
        c.Take(x, seen_from, w, seen_to - seen_from, MakeAction(UiAction::kRow, uint32_t(l.id), uint32_t(row.index)));
      }
    }
    s.list->PopClipRect();
    // More of them than there is room for.
    constexpr int kRoom = 2;
    const float ax = x + w * 0.5f;
    if (selected > kRoom) s.list->AddTriangleFilled(s.At(ax, kFrom - 5), s.At(ax + 6, kFrom + 1), s.At(ax - 6, kFrom + 1), c.orange);
    if (count - 1 - selected > kRoom) s.list->AddTriangleFilled(s.At(ax, kTo + 7), s.At(ax - 6, kTo + 1), s.At(ax + 6, kTo + 1), c.orange);
    x += w + kGap;
  }
  if (about) DrawPanel(c, *about, look::kLeft - 8, kEnd - look::kLeft + 16, 456, 616, true);
  if (figure) {
    const std::string& shown = Field(*figure, 1);
    c.Picture(shown, 1006, 108, 208, 456, 255, true);
  }
  constexpr float bx = 1010, by = 576, bw = look::kRight - bx, bh = 40;
  look::Plate(s, bx, by, bw, bh, true, !c.Over(bx, by, bw, bh), true);
  look::Words(s, bx + 8, by, bw - 16, bh, Upper(MenuText("PC_LOADOUT_USE")), c.Over(bx, by, bw, bh) ? c.white : c.dark, 'c');
  c.Take(bx, by, bw, bh, MakeAction(UiAction::kPrompt, 0, apt::kA));
}

void PageView::DrawGrid(const Canvas& c, const Line& grid, const std::vector<const Line*>& tiles,
                        const std::vector<const Line*>& groups, float x, float w, float top, float bottom) {
  const Stage& s = c.s;
  const int columns = std::clamp(Int(Field(grid, 1)), 1, 40), rows = std::clamp(Int(Field(grid, 2)), 1, 30);
  if (!groups.empty()) x += 96, w -= 96;
  bool pictures = false;
  for (const Line* tile : tiles) pictures = pictures || !Field(*tile, 5).empty();
  const float tw = std::min(w / float(columns), 190.0f), th = std::min((bottom - top) / float(rows), pictures ? 76.0f : 62.0f);
  for (const Line* group : groups) {
    const float y = top + th * Real(Field(*group, 1), 0), h = th * Real(Field(*group, 2), 1);
    s.Box(x - 96, y, 92, h - 4, s.Color(255, 255, 255, 14));
    c.Fit(x - 90, y + h * 0.5f - 11, 82, Upper(FieldText(Field(*group, 3))), 15, c.orange);
  }
  for (const Line* tile : tiles) {
    const int column = Int(Field(*tile, 1)), row = Int(Field(*tile, 2));
    const std::string& flags = Field(*tile, 3);
    const float tx = x + tw * float(column), ty = top + th * float(row), bw = tw - 4, bh = th - 4;
    const bool here = Has(flags, 's'), locked = Has(flags, 'l'), over = c.Over(tx, ty, bw, bh);
    look::Plate(s, tx, ty, bw, bh, here, true, over);
    const std::string text = Upper(FieldText(Field(*tile, 4)));
    const std::string& picture = Field(*tile, 5);
    const ImU32 ink = look::On(s, here, true, locked);
    if (!picture.empty() && tw < 90) {
      // An award: how often it was won stands in the corner.
      c.Picture(picture, tx + 3, ty + 3, bw - 6, bh - 6, locked ? 60 : 255);
      if (!text.empty()) c.Fit(tx + 3, ty + bh - 16, bw - 6, text, 14, ink, 'r');
    } else if (!picture.empty()) {
      const float line = std::min(16.0f, bh * 0.36f);
      c.Picture(picture, tx + 5, ty + 2, bw - 10, bh - line - 3, locked ? 70 : 255);
      c.Fit(tx + 5, ty + bh - line - 1, bw - 10, text, line * 0.86f, ink, 'c');
    } else {
      look::Words(s, tx + 8, ty, bw - 14, bh, text, ink, tw < 90 ? 'c' : 'l', 15);
    }
    if (!locked && !here) s.Box(tx, ty, 3, bh, s.Color(236, 140, 22, 200));
    c.Take(tx, ty, bw, bh, MakeAction(UiAction::kTile, 0, uint32_t(row * 64 + column)));
  }
}

void PageView::DrawPanel(const Canvas& c, const Panel& panel, float x, float w, float top, float bottom, bool wide) {
  const Stage& s = c.s;
  s.Box(x, top, w, bottom - top, s.Color(0, 0, 0, 90));
  s.Box(x, top, w, 2, c.orange);
  s.list->PushClipRect(s.At(x, top), s.At(x + w, bottom), true);
  constexpr float kPad = 16;
  float in = x + kPad, iw = w - 2 * kPad;
  float y = top + 14;
  if (wide) {
    // Low and long: the picture at the left, the words in the middle, the bars at the right.
    const float third = (iw - 2 * kPad) / 3;
    y += s.WriteWrapped(in, y, third, Upper(FieldText(panel.title)), 23, c.white) + 8;
    float words = top + 16, bars = top + 16;
    for (const Line* item : panel.items) {
      const std::string& kind = Field(*item, 0);
      if (kind == "image") {
        c.Picture(Field(*item, 1), in, y, third, bottom - y - 12, 255, true);
      } else if (kind == "bar") {
        const float bx = in + 2 * (third + kPad);
        c.Fit(bx, bars, third, Upper(FieldText(Field(*item, 1))), 14, c.grey);
        s.Box(bx, bars + 20, third, 7, s.Color(255, 255, 255, 40));
        s.Box(bx, bars + 20, third * std::clamp(Real(Field(*item, 2), 0), 0.f, 1.f), 7, c.orange);
        bars += 40;
      } else {
        words += s.WriteWrapped(in + third + kPad, words, third, FieldText(Field(*item, 1)), 16, c.white) + 8;
      }
    }
    s.list->PopClipRect();
    return;
  }
  if (!panel.title.empty()) y += s.WriteWrapped(in, y, iw, Upper(FieldText(panel.title)), 23, c.white) + 10;
  for (const Line* item : panel.items) {
    const std::string& kind = Field(*item, 0);
    if (kind == "image") {
      const float h = std::min(Real(Field(*item, 2), 90), std::max(0.0f, bottom - y - 8));
      if (c.Picture(Field(*item, 1), in, y, iw, h, 255, true)) y += h + 10;
      continue;
    }
    const std::string text = FieldText(Field(*item, 1));
    if (kind == "button") {
      // A choice in a text: its key, its words.
      if (item != panel.items.front() && Field(**(std::ranges::find(panel.items, item) - 1), 0) == "choice") y += 8;
      const uint32_t code = uint32_t(Int(Field(*item, 1)));
      const bool over = c.Over(in, y, iw, look::kPlate + 4), here = Field(*item, 3) == "1";
      const std::string key = KeyOf(code);
      const float cap = look::KeyWidth(s, key);
      look::Plate(s, in, y, iw, look::kPlate + 4, here, true, over);
      look::Words(s, in + 14, y, iw - cap - 40, look::kPlate + 4, Upper(FieldText(Field(*item, 2))), look::On(s, here, true, false));
      look::KeyCap(s, in + iw - cap - 10, y + 7, key);
      c.Take(in, y, iw, look::kPlate + 4, MakeAction(UiAction::kPrompt, 0, code));
      y += look::kPlate + 8;
      continue;
    }
    if (kind == "choice") {
      // One of several: a mark, its words. The key that enters takes the marked one along.
      const uint32_t code = uint32_t(Int(Field(*item, 1)));
      const bool over = c.Over(in, y, iw, look::kPlate), here = Field(*item, 3) == "1";
      s.Box(in, y, iw, look::kPlate, s.Color(255, 255, 255, over ? 40 : here ? 28 : 14));
      if (here) s.Box(in, y, 3, look::kPlate, c.orange);
      const float cy = y + look::kPlate * 0.5f;
      s.list->AddCircle(s.At(in + 19, cy), 6.5f * s.scale, here ? c.orange : c.grey, 0, 1.6f * s.scale);
      if (here) s.list->AddCircleFilled(s.At(in + 19, cy), 3.4f * s.scale, c.orange);
      look::Words(s, in + 36, y, iw - 46, look::kPlate, Upper(FieldText(Field(*item, 2))), here ? c.white : c.grey);
      c.Take(in, y, iw, look::kPlate, MakeAction(UiAction::kPrompt, 0, code));
      y += look::kPlate + 4;
      continue;
    }
    if (text.empty()) continue;
    if (kind == "head") {
      y += 6;
      y += s.WriteWrapped(in, y, iw, Upper(text), 18, c.orange) + 6;
    } else if (kind == "text") {
      y += s.WriteWrapped(in, y, iw, text, 16, c.white) + 10;
    } else if (kind == "note") {
      y += s.WriteWrapped(in, y, iw, text, 16, c.grey) + 8;
    } else if (kind == "pair") {
      const std::string value = FieldText(Field(*item, 2));
      const float room = std::min(iw * 0.55f, s.Width(value, 17) + 4);
      c.Fit(in, y, iw - room - 10, Upper(text), 15, c.grey);
      c.Fit(in + iw - room, y - 1, room, value, 17, c.white, 'r');
      s.Box(in, y + 23, iw, 1, s.Color(255, 255, 255, 26));
      y += 29;
    } else if (kind == "bar") {
      c.Fit(in, y, iw, Upper(text), 14, c.grey);
      s.Box(in, y + 20, iw, 7, s.Color(255, 255, 255, 40));
      s.Box(in, y + 20, iw * std::clamp(Real(Field(*item, 2), 0), 0.f, 1.f), 7, c.orange);
      y += 36;
    }
  }
  s.list->PopClipRect();
}

// The credits run on between the steps of the game's text.
void PageView::DrawCredits(const Canvas& c, const std::vector<const Line*>& credits, float dt) {
  if (credits.empty()) {
    credits_at_.clear();
    credits_version_ = 0;
    credits_shift_ = credits_speed_ = 0;
    return;
  }
  if (credits_version_ != page_.version) {
    credits_version_ = page_.version;
    const double now = ImGui::GetTime();
    std::map<std::string, float> at;
    float moved = 0;
    bool same = false;
    for (const Line* credit : credits) {
      const std::string key = Field(*credit, 2) + '\t' + Field(*credit, 3);
      const float y = Real(Field(*credit, 1), 0);
      if (const auto was = credits_at_.find(key); was != credits_at_.end() && !at.contains(key)) moved = was->second - y, same = true;
      at[key] = y;
    }
    credits_at_ = std::move(at);
    const float seconds = float(now - credits_step_);
    credits_step_ = now;
    if (same && moved > 0 && moved < 60 && seconds > 0.001f && seconds < 0.4f) {
      const float speed = moved / seconds;
      credits_speed_ += (speed - credits_speed_) * (credits_speed_ > 0 ? 0.08f : 1.0f);
      credits_shift_ += moved;  // stays where it is drawn, and goes on from there
    } else {
      credits_shift_ = credits_speed_ = 0;
    }
  }
  // At an even speed, held near the game's own place.
  const float middle = credits_speed_ / 60.0f;
  credits_shift_ += -credits_speed_ * dt + (middle - credits_shift_) * std::min(1.0f, dt * 2.5f);
  if (std::abs(credits_shift_) > 60) credits_shift_ = 0;
  const float right = look::kRight;
  for (const Line* credit : credits) {
    const float y = Real(Field(*credit, 1), 0) + credits_shift_;
    if (y < 112 || y > 640) continue;
    const float edge = std::clamp(std::min(y - 112, 640 - y) / 26.0f, 0.0f, 1.0f);
    const ImU32 white = c.s.Color(240, 240, 236, int(255 * edge)), grey = c.s.Color(176, 176, 172, int(255 * edge));
    const std::string left = FieldText(Field(*credit, 2)), other = FieldText(Field(*credit, 3));
    // Not on whole pixels: it glides.
    const auto write = [&](float x, const std::string& text, float size, ImU32 color) {
      c.s.list->AddText(Stage::Font(false), size * c.s.scale, c.s.At(x, y), color, text.c_str(), text.c_str() + text.size());
    };
    if (other.empty()) {
      write(look::kLeft + (right - look::kLeft - c.s.Width(left, 19)) * 0.5f, left, 19, white);
    } else {
      write(626 - c.s.Width(left, 18), left, 18, grey);
      write(656, other, 18, white);
    }
  }
}

void PageView::DrawLoading(const Canvas& c, const Line& wait, bool aside) {
  constexpr float y = 640, w = look::kMenu;
  const float x = aside ? look::kRight - w : look::kLeft;  // aside: the keys of the page are on the left
  const float part = Real(Field(wait, 1), -1);
  c.s.Box(x, y, w, 5, c.s.Color(255, 255, 255, 50));
  if (part >= 0) {
    c.s.Box(x, y, w * std::min(part, 1.0f), 5, c.orange);
  } else {
    const float t = float(std::fmod(ImGui::GetTime() * 0.7, 1.0)), from = std::max(0.0f, t * 1.3f - 0.3f), to = std::min(1.0f, t * 1.3f);
    c.s.Box(x + w * from, y, w * (to - from), 5, c.orange);
  }
  c.Fit(x, y + 10, w, Upper(FieldText(Field(wait, 2))), 17, c.white);
}

void PageView::DrawPage(ImGuiIO& io, MenuBackdrop& backdrop, bool menus_up, bool frontend) {
  UiBridge& bridge = GetUiBridge();
  const double now = ImGui::GetTime();
  const bool raw = bridge.raw.load();
  // "Starting the game, please wait" says no more than the map's page: that one stands alone.
  behind_ = !frontend && !bridge.level_there.load() && !dialog_.lines.empty() && dialog_.lines.front()[0] == "dialog" &&
            Field(dialog_.lines.front(), 3) == "1";
  if (page_up() || dialog_up() || menus_up) known_ = now;
  // A level that loads: the game's screen for it does not show, nor does the moment before and after it.
  const bool loads = !frontend && !bridge.level_there.load();
  if (!loads) {
    loads_since_ = -1;
    cover_ = {};
  } else if (loads_since_ < 0) {
    loads_since_ = now;
  }
  bool covers = false;
  for (const Line& line : page_.lines) covers = covers || line[0] == "cover";
  if (loads && covers) {
    if (cover_.version != page_.version) cover_ = page_;
    cover_at_ = now;
    if (!menus_up && !raw && !dialog_up() && !bridge.screen_open.load() &&
        menukeys::Pressed(menukeys::Confirm)) {
      for (const Line& line : page_.lines) {
        if (line[0] == "button" && Int(Field(line, 1)) == int(apt::kA)) {
          bridge.enter_battle = true;
          break;
        }
      }
    }
  }
  const bool keep = loads && !page_up() && !cover_.lines.empty() && now - cover_at_ < 1.5;
  const bool server = bridge.joining.load() || bridge.online_page.load();
  const bool plain = loads && !page_up() && cover_.lines.empty() && now - loads_since_ < (server ? 180.0 : 15.0);
  if (plain) {
    static Doc kPlain;
    char level[sizeof(bridge.loading_level)];
    while (bridge.loading_lock.test_and_set(std::memory_order_acquire)) {}
    std::memcpy(level, bridge.loading_level, sizeof(level));
    bridge.loading_lock.clear(std::memory_order_release);
    level[sizeof(level) - 1] = 0;
    // The server has not answered yet: then it can be left.
    const bool asks = server && !bridge.level_known.load() && now - loads_since_ > 4;
    kPlain.lines = {{"cover", level[0] ? "/awards/images/levels/" + std::string(level) : std::string(), level},
                    {"page", "", "@PC_LOADING"}, {"half"},
                    {"wait", "-1", asks ? "Waiting for the server ... " + menukeys::Label(menukeys::Back) + " goes back" : "@PC_LOADING_MAP"}};
    if (asks && menukeys::Pressed(menukeys::Back)) bridge.give_up = true;
    cover_at_ = now;
    bridge.hidden = false;
    DrawSheet(io, backdrop, kPlain, true, false);
    return;
  }
  const Doc& doc = keep ? cover_ : page_;
  const bool page = !doc.lines.empty() && !menus_up;
  // Between two pages, too, the game's own do not show; also while the game stands still because it reads something.
  if (frontend && now - updated_ > 0.2 && gone_ >= 0 && now - gone_ < 20) known_ += ImGui::GetIO().DeltaTime;
  // A page of the game's that ours does not have yet stays covered too, as long as it can take to load.
  const bool waits = bridge.menu.load() && !bridge.page.load() && now - known_ < 20 && now - updated_ < 0.5;
  const bool way_in = (bridge.joining.load() || bridge.online_page.load()) && now - known_ < 20;
  const bool between = waits || way_in || (now - known_ < 1.5 && (now - updated_ < 0.5 || (gone_ >= 0 && now - gone_ < 20)));
  bridge.hidden = frontend && between && !page && !menus_up && !raw;
  if (page || menus_up || !frontend || !between) gone_ = -1;
  else if (gone_ < 0) gone_ = now;
  // Back was pressed and the page is still the same.
  if (const uint32_t on = bridge.back_sheet.load(); on != back_seen_) back_seen_ = on, back_at_ = now;
  if (!page || !frontend || !back_seen_ || page_.version != back_seen_ || dialog_up() || now - back_at_ > 8) back_at_ = -1;
  if (raw || (!page && !(frontend && !menus_up && between)) || io.DisplaySize.x < 64 || io.DisplaySize.y < 64) {
    fade_ = 0;
    if (!page) shown_.clear();
    return;
  }
  DrawSheet(io, backdrop, doc, page, frontend);
}

void PageView::DrawSheet(ImGuiIO& io, MenuBackdrop& backdrop, const Doc& doc, bool page, bool frontend) {
  UiBridge& bridge = GetUiBridge();
  if (io.DisplaySize.x < 64 || io.DisplaySize.y < 64) return;
  game_font::Update(*io.Fonts);
  if (!BeginScreen("##bfbc2-page", io.DisplaySize, false)) {
    ImGui::End();
    return;
  }
  ImDrawList* list = ImGui::GetWindowDrawList();
  const Line *title = nullptr, *cover = nullptr, *figure = nullptr, *wait = nullptr, *next = nullptr, *tickets = nullptr, *rules = nullptr;
  bool half = false, below = false, loadout = false, social = false;
  for (const Line& line : doc.lines) {
    if (line[0] == "page") title = &line;
    if (line[0] == "cover") cover = &line;
    if (line[0] == "figure" && !Field(line, 1).empty()) figure = &line;
    if (line[0] == "wait") wait = &line;
    if (line[0] == "next") next = &line;
    if (line[0] == "rules") rules = &line;
    if (line[0] == "tickets") tickets = &line;
    social = social || line[0] == "social";
    half = half || line[0] == "half";
    below = below || line[0] == "below";
    loadout = loadout || line[0] == "loadout";
  }
  if (title && Field(*title, 2) != shown_) {
    shown_ = Field(*title, 2);
    scroll_.clear();
    slides_.clear();
    fade_ = cover ? 1.0f : 0.0f;
  }
  auto movie = level_movie::State::kNone;
  if (frontend || cover) {
    list->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(12, 12, 12, 255));
    // The level's own movie, which leaves the left side free; behind the results of a round it is only a background.
    if (cover) movie = level_movie::Draw(list, io.DisplaySize, Field(*cover, 2));
    if (movie == level_movie::State::kNone) {
      if (title) backdrop.Show(cover ? Field(*cover, 2).starts_with("sp_") ? "sp" : "mp" : PartOf(Field(*title, 1)));
      backdrop.Draw(list, io.DisplaySize, 1);
      list->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(8, 8, 8, page ? cover ? 150 : 176 : 90));
    } else if (!half) {
      list->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(8, 8, 8, 205));
    }
  }
  if (!page || !title) {
    if (gone_ >= 0 && ImGui::GetTime() - gone_ > 0.2) look::Busy(StageOf(list, io.DisplaySize, 1), FieldText("@PC_LOADING"));
    ImGui::End();
    return;
  }
  fade_ = std::min(1.0f, fade_ + io.DeltaTime * 7);
  Canvas c(StageOf(list, io.DisplaySize, fade_), bridge.pointer_x.load(), bridge.pointer_y.load(), &hits_);
  const Stage& s = c.s;
  const bool quick = bridge.quick_board.load() && !dialog_up();
  const bool browsing = quick && bridge.score_mouse.load();
  if (browsing) {
    c.browsing = true;
    c.mx = bridge.mouse_x.load();
    c.my = bridge.mouse_y.load();
    c.wheel = std::clamp(bridge.score_wheel.exchange(0), -12, 12);
  }
  if (dialog_up()) c.mx = c.my = -1;
  constexpr float kLeft = look::kLeft;
  const float right = half ? kLeft + look::kMenu : figure ? 996.f : look::kRight;
  // Without a movie the level's picture, where the movie has its map.
  if (cover && half && movie == level_movie::State::kNone) (void)c.Framed(Field(*cover, 1), 574, 150, 640, rules ? 324 : 420);
  if (half) look::HalfSheet(s, io.DisplaySize);
  else if (!frontend && !cover) list->AddRectFilled(ImVec2(0, 0), io.DisplaySize, s.Color(10, 10, 10, 214));

  // The parts.
  std::vector<const Line*> tabs, tiles, groups, prompts, notes, credits, buttons, unlocks;
  const Line* grid = nullptr;
  std::vector<List> lists;
  std::vector<Panel> panels;
  std::string hint;
  for (const Line& line : doc.lines) {
    const std::string& kind = line[0];
    if (kind == "tab") tabs.push_back(&line);
    else if (kind == "unlock") unlocks.push_back(&line);
    else if (kind == "tile") tiles.push_back(&line);
    else if (kind == "group") groups.push_back(&line);
    else if (kind == "prompt") prompts.push_back(&line);
    else if (kind == "credit") credits.push_back(&line);
    else if (kind == "grid") grid = &line;
    else if (kind == "hint") hint = FieldText(Field(line, 1));
    else if (kind == "list") {
      List made;
      made.id = Int(Field(line, 1));
      made.title = Field(line, 2);
      made.focus = Field(line, 3) == "1";
      made.weight = std::max(0.1f, Real(Field(line, 4), 1));
      if (line.size() > 5) made.columns.assign(line.begin() + 5, line.end());
      lists.push_back(std::move(made));
    } else if (kind == "top" && !lists.empty()) {
      lists.back().top = &line;
    } else if (kind == "row" && !lists.empty()) {
      Row row;
      row.index = Int(Field(line, 1));
      row.flags = Field(line, 2);
      if (line.size() > 3) row.cells.assign(line.begin() + 3, line.end());
      lists.back().rows.push_back(std::move(row));
    } else if (kind == "player" && browsing && !lists.empty() && !lists.back().rows.empty()) {
      lists.back().rows.back().player = Field(line, 1);
    } else if (kind == "panel") {
      panels.push_back({Field(line, 1), std::max(0.1f, Real(Field(line, 2), 1)), {}});
    } else if (kind == "head" || kind == "text" || kind == "pair" || kind == "bar" || kind == "note" || kind == "image" || kind == "button" || kind == "choice") {
      if (!panels.empty()) panels.back().items.push_back(&line);
      else if (kind == "button") buttons.push_back(&line);
      else notes.push_back(&line);
    }
  }

  const bool host = social && GetUiBridge().is_host.load(std::memory_order_relaxed);
  look::Title(s, FieldText(Field(*title, 1)), FieldText(Field(*title, 2)),
              browsing ? right - 470 : social && !half ? right - (host ? 444 : 254) : right);
  if (tickets) {
    const auto colors = icons::Colors();
    // Match the deployment map's 248-unit square on the 1280 x 720 stage.
    constexpr float left = 525, top = 309, width = 248;
    const bool rush = !Field(*tickets, 5).empty();
    const auto block = [&](float x, float w, int field, icons::Rgb rgb) {
      const auto tint = s.Color(rgb.r, rgb.g, rgb.b);
      const auto& count = Field(*tickets, field + 1);
      s.Box(x, top, w, 49, s.Color(10, 12, 14, 220));
      s.Box(x, top, w, 2, tint);
      const auto& label = Field(*tickets, field);
      c.Fit(x + 5, top + (count.empty() ? 16 : 4), w - 10, label, 14, tint, 'c');
      if (!count.empty()) c.Fit(x + 5, top + 19, w - 10, count, 22, c.white, 'c');
    };
    const float first = rush ? 99.f : 123.f;
    block(left, first, 1, colors.friendly);
    block(left + first + 2, width - first - 2, 3, Field(*tickets, 5) == "home" ? colors.friendly : colors.enemy);
  }
  if (social) {
    constexpr float x = look::kRight - 236;
    const bool over = c.Over(x, 65, 236, 40);
    look::Plate(s, x, 65, 236, 40, over, true, over);
    look::Words(s, x, 65, 236, 40, "PLAYERS & FRIENDS", look::On(s, over, true, false), 'c');
    c.Take(x, 65, 236, 40, MakeAction(UiAction::kPrompt, 0, apt::kPlayers));
    if (host) {
      const bool on = c.Over(x - 190, 65, 180, 40);
      look::Plate(s, x - 190, 65, 180, 40, on, true, on);
      look::Words(s, x - 190, 65, 180, 40, "SERVER ADMIN", look::On(s, on, true, false), 'c');
      c.Take(x - 190, 65, 180, 40, MakeAction(UiAction::kPrompt, 0, apt::kAdmin));
    }
  }
  float top = look::kTop;
  if (!tabs.empty()) {
    float x = kLeft;
    x += look::KeyCap(s, x, top - 2, KeyOf(apt::kLB)) + 8;
    for (size_t i = 0; i < tabs.size(); ++i) {
      const std::string text = Upper(FieldText(Field(*tabs[i], 1)));
      const bool here = Field(*tabs[i], 2) == "1";
      const float w = s.Width(text, look::kText) + 32;
      const bool over = c.Over(x, top - 6, w, 30);
      if (cover && !here) s.Box(x, top - 6, w, 30, over ? s.Color(66, 68, 69, 240) : s.Color(12, 14, 16, 220));
      else look::Plate(s, x, top - 6, w, 30, here, true, over);
      look::Words(s, x + 16, top - 6, w, 30, text, look::On(s, here, true, false));
      if (here) s.Box(x, top + 26, w, 3, c.orange);
      c.Take(x, top - 6, w, 30, MakeAction(UiAction::kTab, 0, uint32_t(i)));
      x += w + 4;
    }
    look::KeyCap(s, x + 4, top - 2, KeyOf(apt::kRB));
    top += 42;
  }
  const float bottom = 612;
  DrawCredits(c, credits, io.DeltaTime);
  if (figure && !loadout) {
    const std::string& shown = Field(*figure, 1);
    c.Picture(shown, 1006, 112, 208, 512, 255, true);
  }

  constexpr float kGap = 22, kButton = 40;
  const float buttons_from = bottom - kButton;
  if (!buttons.empty()) {
    // The page's own buttons, side by side along its end.
    const float w = (right - kLeft - 8 * float(buttons.size() - 1)) / float(buttons.size());
    float x = kLeft;
    for (const Line* button : buttons) {
      const bool here = Field(*button, 3) == "1", over = c.Over(x, buttons_from, w, kButton);
      look::Plate(s, x, buttons_from, w, kButton, here || over, true, over);
      if (Field(*button, 3) == "cancel" && !over) s.Box(x, buttons_from, w, kButton, s.Color(153, 45, 28, 255));
      c.Fit(x + 6, buttons_from + (kButton - look::kText) * 0.5f, w - 12, Upper(FieldText(Field(*button, 2))),
            look::kText, look::On(s, here || over, true, false), 'c');
      c.Take(x, buttons_from, w, kButton, MakeAction(UiAction::kPrompt, 0, uint32_t(Int(Field(*button, 1)))));
      x += w + 8;
    }
  }
  const float notes_from = buttons.empty() ? bottom : buttons_from - 10;
  // Beside the results of a round: the map that comes next.
  constexpr float kNext = 288;
  const float end_x = next ? right - kNext - kGap : right;
  if (next) {
    const float x = right - kNext;
    s.Box(x, top, kNext, bottom - top, s.Color(10, 10, 10, 224));
    s.Box(x, top, kNext, 2, c.orange);
    float y = top + 14;
    c.Fit(x + 16, y, kNext - 32, Upper(FieldText("@PC_NEXT_MAP")), 18, c.orange);
    y += 34;
    if (const float h = c.Framed(Field(*next, 1), x + 16, y, kNext - 32, 190); h > 0) y += h + 16;
    if (const std::string map = Upper(FieldText(Field(*next, 2))); !map.empty()) y += s.WriteWrapped(x + 16, y, kNext - 32, map, 25, c.white) + 4;
    c.Fit(x + 16, y, kNext - 32, FieldText(Field(*next, 3)), 17, c.grey);
    y += 34;
    const std::string team = FieldText("@" + Field(*next, 4)), task = FieldText("@" + Field(*next, 5));
    if (!team.empty() && y < bottom - 60) y += s.WriteWrapped(x + 16, y, kNext - 32, Upper(team), 17, c.orange) + 4;
    if (!task.empty() && y < bottom - 60) y += s.WriteWrapped(x + 16, y, kNext - 32, task, 16, c.white);
  }
  if (rules) {
    constexpr float x = 574, y = 486, w = 640;
    std::vector<int> visible;
    for (int i = 0; i < 8 && 2 * i + 2 < int(rules->size()); ++i) {
      if (i < 4 || Field(*rules, 2 + i * 2) != "NOT REPORTED") visible.push_back(i);
    }
    s.Box(x, y, w, 38 + 27 * float((visible.size() + 1) / 2), s.Color(11, 14, 16, 232));
    s.Box(x, y, w, 2, c.orange);
    c.Fit(x + 14, y + 9, w - 28, "SERVER SETTINGS", 17, c.orange);
    for (int at = 0; at < int(visible.size()); ++at) {
      const int i = visible[at];
      const float left = x + 10 + (at % 2) * 314, row = y + 33 + (at / 2) * 27;
      s.Box(left, row, 306, 25, s.Color(255, 255, 255, 14));
      c.Fit(left + 7, row + 4, 152, Field(*rules, 1 + i * 2), 15, c.grey);
      auto value = Field(*rules, 2 + i * 2);
      if (i == 0 && value == "NOT REPORTED") value = "NO (DEFAULT)";
      if (i == 1 && value == "NOT REPORTED") {
        const bool hardcore = Field(*rules, 2) == "YES";
        if (cover) value = level_movie::FriendlyFire(Field(*cover, 2), hardcore);
        if (value.empty() || value == "NOT REPORTED") value = hardcore ? "YES (DEFAULT)" : "NO (DEFAULT)";
      }
      const bool enabled = value == "ON" || value == "YES" || value.starts_with("YES (");
      c.Fit(left + 162, row + 4, 136, Upper(FieldText(value)), 15, enabled ? c.orange : c.white, 'r');
    }
  }
  if (!unlocks.empty()) {
    const float width = end_x - kLeft, step = (bottom - top + 5) / float(unlocks.size());
    for (size_t i = 0; i < unlocks.size(); ++i) {
      const Line& row = *unlocks[i];
      const float y = top + step * float(i), h = step - 5;
      const float total = Real(Field(row, 4), 0), goal = Real(Field(row, 5), 0), from = Real(Field(row, 6), 0);
      const bool complete = goal == 0 && from > 0;
      const float part = goal > from ? std::clamp((total - from) / (goal - from), 0.f, 1.f) : complete ? 1.f : 0.f;
      s.Box(kLeft, y, width, h, s.Color(11, 14, 16, 226));
      s.Box(kLeft, y, 3, h, c.orange);
      s.Box(kLeft + 4, y, 162, h, s.Color(255, 255, 255, 15));
      c.Fit(kLeft + 15, y + 16, 144, Upper(FieldText(Field(row, 1))), 19, c.white);
      c.Fit(kLeft + 15, y + 43, 144, Field(row, 7), 14, c.orange);
      if (!c.Picture(Field(row, 3), kLeft + 176, y + 8, 128, h - 16) && i < 4)
        look::KitSign(s, kLeft + 240, y + h / 2, int(i), c.grey, 2);
      const float x = kLeft + 318, w = end_x - x - 16;
      const std::string name = Upper(FieldText(Field(row, 2)));
      c.Fit(x, y + 9, w - 152, complete ? "TRACK COMPLETE" : !name.empty() ? "NEXT   " + name : "NEXT UNLOCK UNKNOWN", 18, c.white);
      if (goal > total) c.Fit(x + w - 148, y + 10, 148, std::to_string(int(goal - total)) + " TO GO", 16, c.orange, 'r');
      s.Box(x, y + 36, w, 6, s.Color(255, 255, 255, 48));
      if (part > 0) s.Box(x, y + 36, w * part, 6, c.orange);
      c.Fit(x, y + 50, w / 2, Field(row, 8), 14, c.grey);
      c.Fit(x + w / 2, y + 49, w / 2, Field(row, 4) + (goal > 0 ? " / " + Field(row, 5) : ""), 16, c.white, 'r');
    }
  } else if (loadout) {
    DrawLoadout(c, lists, panels.empty() ? nullptr : &panels.front(), figure, io.DeltaTime);
  } else if (half) {
    // One under the other: each as high as its rows, the last one takes the rest.
    float y = top;
    const float end = notes_from - 30.f * float(notes.size());
    for (size_t i = 0; i < lists.size(); ++i) {
      const float need = (lists[i].title.empty() ? 0.f : 27.f) + float(lists[i].rows.size()) * look::kRow + 4;
      const bool last = i + 1 == lists.size() && panels.empty();
      const float room = last ? end - y : std::min(need, (end - y) * 0.62f);
      DrawList(c, lists[i], kLeft, right - kLeft, y, y + room);
      y += std::min(need, room) + 18;
    }
    for (size_t i = 0; i < panels.size(); ++i) {
      const float room = (end - y - 14 * float(panels.size() - 1 - i)) / float(panels.size() - i);
      if (room > 40) DrawPanel(c, panels[i], kLeft, right - kLeft, y, y + room);
      y += room + 14;
    }
  } else {
    const float list_bottom = below ? 432.f : bottom - (notes.empty() ? 0.f : 30.f);
    float total = grid ? 1.5f : 0.f;
    size_t parts = grid ? 1 : 0;
    for (const List& l : lists) total += l.weight, ++parts;
    if (!below) {
      for (const Panel& p : panels) total += p.weight, ++parts;
    }
    const float gap = parts > 5 || (next && parts > 3) ? 8.f : kGap;
    const float room = end_x - kLeft - gap * float(parts > 1 ? parts - 1 : 0);
    float x = kLeft;
    if (grid) {
      const float w = room * 1.5f / total;
      DrawGrid(c, *grid, tiles, groups, x, w, top, list_bottom);
      x += w + gap;
    }
    for (const List& l : lists) {
      const float w = room * l.weight / total;
      DrawList(c, l, x, w, top, list_bottom);
      x += w + gap;
    }
    if (below) {
      if (!panels.empty()) DrawPanel(c, panels.front(), kLeft, right - kLeft, 444, bottom, true);
    } else {
      for (const Panel& p : panels) {
        const float w = room * p.weight / total;
        DrawPanel(c, p, x, w, top, list_bottom);
        x += w + gap;
      }
    }
  }
  float ny = notes_from - 24;
  for (const Line* note : notes) {
    c.Fit(kLeft, ny, right - kLeft, FieldText(Field(*note, 1)), 17, c.note);
    ny -= 24;
  }
  // What the row under the pointer is, or else the chosen one, by the game's own words when it has some.
  std::string about = Field(*title, 2);
  bool pointed = false;
  for (const List& l : lists) {
    if (!l.focus) continue;
    for (const Row& row : l.rows) {
      if (Has(row.flags, 's') && !row.cells.empty() && (!hint.empty() || !MenuHint(row.cells[0]).empty())) about = row.cells[0];
    }
  }
  for (const List& l : lists) {
    for (const Row& row : l.rows) {
      const uint32_t action = MakeAction(UiAction::kRow, uint32_t(l.id), uint32_t(row.index));
      const auto hit = std::ranges::find(hits_, action, &Hit::action);
      if (hit == hits_.end() || !c.Over(hit->x, hit->y, hit->w, hit->h) || row.cells.empty() || Has(row.flags, 's')) continue;
      if (const std::string words = MenuHint(row.cells[0]); !words.empty()) about = row.cells[0], hint = words, pointed = true;
    }
  }
  if (hint.empty() && !pointed) hint = MenuHint(about);
  if (wait) DrawLoading(c, *wait, !prompts.empty());

  // What the keys do here; each can be clicked.
  std::vector<look::Prompt> shown;
  if (quick) {
    shown.push_back({"RMB", browsing ? "RETURN TO AIM" : "FREE MOUSE"});
    if (browsing) {
      shown.push_back({"WHEEL", "SCROLL TEAM"});
      shown.push_back({"LMB", "SELECT PLAYER"});
      if (!score_player_.empty() && std::ranges::none_of(lists, [&](const List& l) {
            return std::ranges::find(l.rows, score_player_, &Row::player) != l.rows.end();
          })) score_player_.clear();
      if (!score_player_.empty()) {
        constexpr float w = 202, y = 65, h = 40;
        const float x = right - w;
        auto state = pc_.MatchFriend(score_player_);
        const bool over = state == PcPages::FriendState::kAvailable && c.Over(x, y, w, h);
        if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
          score_add_failed_ = !pc_.AddMatchFriend(score_player_);
          state = pc_.MatchFriend(score_player_);
        }
        const bool enabled = state == PcPages::FriendState::kAvailable;
        const char* label = state == PcPages::FriendState::kSelf ? "You" : enabled ? "Add as friend" : "On friends list";
        c.Fit(x - 250, y + 9, 236, score_player_, 18, c.white, 'r');
        look::Plate(s, x, y, w, h, over && enabled, true, over && enabled);
        look::Words(s, x, y, w, h, label, look::On(s, over && enabled, true, !enabled), 'c');
        about = score_player_;
        hint = score_add_failed_ ? "Could not add this player. Check your friends list." : "Friends are saved on this PC only.";
      }
    }
  }
  for (const Line* prompt : prompts) shown.push_back({KeyOf(uint32_t(Int(Field(*prompt, 1)))), Upper(FieldText(Field(*prompt, 2)))});
  std::vector<ImVec4> areas;
  look::Prompts(s, half ? look::kRight : right, shown, c.mx, c.my, &areas);
  for (size_t i = 0; !quick && i < areas.size(); ++i) {
    c.Take(areas[i].x, areas[i].y, areas[i].z, areas[i].w, MakeAction(UiAction::kPrompt, 0, uint32_t(Int(Field(*prompts[i], 1)))));
  }
  if (!cover) look::Hint(s, FieldText(about), hint);
  if (back_at_ >= 0 && ImGui::GetTime() - back_at_ > 0.3) look::Busy(s, FieldText("@PC_LOADING"));
  ImGui::End();
}

void PageView::DrawForm(ImGuiIO& io, const Canvas& c) {
  UiBridge& bridge = GetUiBridge();
  const Stage& s = c.s;
  const Line& head = dialog_.lines.front();
  const Line* text = nullptr;
  std::vector<const Line*> fields, checks, buttons;
  for (const Line& line : dialog_.lines) {
    if (line[0] == "text") text = &line;
    if (line[0] == "field") fields.push_back(&line);
    if (line[0] == "check") checks.push_back(&line);
    if (line[0] == "button") buttons.push_back(&line);
  }
  const auto send = [&](int field, const std::string& value) {
    while (bridge.typed_lock.test_and_set(std::memory_order_acquire)) {}
    bridge.typed.field = field;
    std::snprintf(bridge.typed.text, sizeof(bridge.typed.text), "%s", value.c_str());
    bridge.typed_lock.clear(std::memory_order_release);
    bridge.typed_version.fetch_add(1, std::memory_order_release);
  };
  const std::string name = Field(head, 1) + std::to_string(fields.size());
  if (name != form_name_) {
    form_name_ = name;
    form_scroll_ = 0;
    form_text_.clear();
    for (const Line* line : fields) form_text_.push_back(Field(*line, 3));
    form_.Reset(fields.empty() ? "button0" : "field0");
  }
  form_text_.resize(fields.size());
  form_.Begin(s, io, true);
  const bool licence = fields.empty();
  const float w = licence ? 860.f : 620.f, h = licence ? 560.f : 170 + float(fields.size()) * 70 + float(checks.size()) * 38 + (text ? 60 : 0);
  const float x = 640 - w * 0.5f, y0 = 360 - h * 0.5f, in = x + 28, iw = w - 56;
  s.list->AddRectFilled(ImVec2(0, 0), io.DisplaySize, s.Color(0, 0, 0, 170));
  s.Box(x, y0, w, h, IM_COL32(14, 14, 14, 255));
  s.Box(x, y0, w, 3, c.orange);
  std::string title = Upper(FieldText(Field(head, 1)));
  if (title.empty()) title = licence ? "LICENCE" : "ACCOUNT";
  c.Fit(in, y0 + 20, iw, title, 28, c.orange);
  float y = y0 + 64;
  if (licence) {
    // The long text, with the wheel, the arrows and the pages' keys.
    const float room = h - 64 - 74;
    const std::string words = text ? FieldText(Field(*text, 1)) : std::string();
    if (menukeys::Pressed(menukeys::Up, true)) form_scroll_ -= 40;
    if (menukeys::Pressed(menukeys::Down, true)) form_scroll_ += 40;
    if (menukeys::Pressed(menukeys::PageUp, true)) form_scroll_ -= room - 40;
    if (menukeys::Pressed(menukeys::PageDown, true)) form_scroll_ += room - 40;
    if (menukeys::Pressed(menukeys::First, false)) form_scroll_ = 0;
    if (menukeys::Pressed(menukeys::Last, false)) form_scroll_ = form_height_;
    form_scroll_ = std::clamp(form_scroll_ - form_.wheel() * 80, 0.0f, std::max(0.0f, form_height_ - room));
    s.Box(in - 10, y - 6, iw + 20, room + 6, s.Color(255, 255, 255, 12));
    s.list->PushClipRect(s.At(in, y), s.At(in + iw, y + room), true);
    form_height_ = s.WriteWrapped(in, y - form_scroll_, iw - 14, words.empty() ? "The game has not read its licence yet." : words, 16, c.white) + 12;
    s.list->PopClipRect();
    if (form_height_ > room) {
      const float bar = std::max(24.0f, room * room / form_height_);
      s.Box(in + iw + 2, y, 3, room, s.Color(255, 255, 255, 30));
      s.Box(in + iw + 2, y + (room - bar) * form_scroll_ / (form_height_ - room), 3, bar, c.orange);
    }
  } else if (text) {
    y += s.WriteWrapped(in, y, iw, FieldText(Field(*text, 1)), 17, c.white) + 14;
  }
  bool next = false;
  for (size_t i = 0; i < fields.size(); ++i) {
    const Line& line = *fields[i];
    const std::string id = "field" + std::to_string(i);
    bool done = false;
    if (next) form_.Choose(id), next = false;
    if (form_.Text(id, in, y, iw, FieldText(Field(line, 2)), form_text_[i], 100, {}, nullptr, Field(line, 4) == "1", &done)) {
      send(Int(Field(line, 1)), form_text_[i]);
    }
    if (done) next = true;  // Enter goes on
    y += 70;
  }
  if (next) form_.Choose("button0");
  for (size_t i = 0; i < checks.size(); ++i) {
    bool on = Field(*checks[i], 3) == "1";
    if (form_.Tick("check" + std::to_string(i), in, y, iw, FieldText(Field(*checks[i], 2)), on)) send(Int(Field(*checks[i], 1)), on ? "1" : "0");
    y += 38;
  }
  const float bw = std::min(260.0f, (iw - 10 * float(buttons.size())) / float(std::max<size_t>(1, buttons.size())));
  int press = 0;
  for (size_t i = 0; i < buttons.size(); ++i) {
    const int code = Int(Field(*buttons[i], 1));
    if (form_.Button("button" + std::to_string(i), in + float(i) * (bw + 10), y0 + h - 60, bw, FieldText(Field(*buttons[i], 2)), false, 'c', 38)) press = code;
    if (code == int(apt::kB) && form_.back()) press = code;
  }
  if (press) bridge.form_press = press;
  form_.End();
}

void PageView::DrawDialog(ImGuiIO& io) {
  if (!dialog_up() || io.DisplaySize.x < 64 || io.DisplaySize.y < 64) {
    dialog_fade_ = 0;
    form_name_.clear();
    if (quiet_) hits_.clear();
    Publish();
    return;
  }
  hits_.clear();  // nothing under it can be clicked
  UiBridge& bridge = GetUiBridge();
  game_font::Update(*io.Fonts);
  dialog_fade_ = std::min(1.0f, dialog_fade_ + io.DeltaTime * 10);
  const Line& head = dialog_.lines.front();
  if (head[0] == "form") {
    // A window of its own, over the others.
    if (BeginScreen("##bfbc2-form", io.DisplaySize)) {
      ImGui::SetWindowFocus();
      const Canvas c(StageOf(ImGui::GetForegroundDrawList(), io.DisplaySize, dialog_fade_), -1, -1, &hits_);
      DrawForm(io, c);
    }
    ImGui::End();
    Publish();
    return;
  }
  ImDrawList* list = ImGui::GetForegroundDrawList();
  const Canvas c(StageOf(list, io.DisplaySize, dialog_fade_), bridge.pointer_x.load(), bridge.pointer_y.load(), &hits_);
  const Stage& s = c.s;
  const std::string title = Upper(FieldText(Field(head, 1)));
  std::string text = FieldText(Field(head, 2));
  if (Field(head, 2).find("DIALOG_LOGIN_FAILED") != std::string::npos || Field(head, 2).find("CREATE_ACCOUNT") != std::string::npos ||
      Field(head, 2).find("DIALOG_CONNECTION_LOST_AUTH") != std::string::npos) {
    bridge.login_refused = true;
    text += "\n\nPS Restored did not let " + rex::cvar::GetFlagByName("user_profile_name") +
            " in. A name there belongs to the console key that it was first used with. If the name is new, someone may have it already: take "
            "another one, go back to an earlier one, or choose this name's console.key from your other installation. Cancel takes you there.";
  }
  const bool busy = Field(head, 3) == "1";
  std::string picture;
  float buttons = 0;
  int count = 0;
  for (const Line& line : dialog_.lines) {
    if (line[0] == "image") picture = Field(line, 1);
    if (line[0] != "button") continue;
    buttons += std::max(150.0f, s.Width(Upper(FieldText(Field(line, 2))), look::kText) + 44) + 10;
    ++count;
  }
  // As large as what it says; a word that the game loads or saves is a small box.
  ImFont* font = Stage::Font(false);
  const auto size_of = [&](const std::string& words, float size, float wrap) {
    const ImVec2 v = font->CalcTextSizeA(size * s.scale, FLT_MAX, wrap * s.scale, words.c_str(), words.c_str() + words.size());
    return ImVec2(v.x / s.scale, v.y / s.scale);
  };
  const float size = busy && !count ? 18.f : 19.f;
  const float widest = text.size() > 420 ? 760.f : 560.f;
  const ImVec2 words = text.empty() ? ImVec2(0, 0) : size_of(text, size, widest);
  const float title_w = title.empty() ? 0 : s.Width(title, 26);
  const float inner = std::clamp(std::max({words.x + 4, title_w, buttons - 10, picture.empty() ? 0.f : 340.f, count ? 340.f : 220.f}), 220.0f, widest + 60);
  const bool shown = !picture.empty() && game_images::Find(picture, true);
  const float text_height = text.empty() ? 0 : size_of(text, size, inner).y;
  const float pad = count ? 28.f : 22.f;
  const float height = pad * 2 + (title.empty() ? 0 : 42) + (shown ? 164 : 0) + text_height + (busy ? 26 : 0) + (count ? look::kPlate + 26 : 0);
  const float w = inner + 2 * pad, x0 = 640 - w * 0.5f, y0 = 360 - height * 0.5f, kX = x0 + pad, kW = inner;
  list->AddRectFilled(ImVec2(0, 0), io.DisplaySize, s.Color(0, 0, 0, count ? 130 : 70));
  s.Box(x0, y0, w, height, IM_COL32(16, 16, 16, 255));
  s.Box(x0, y0, w, 3, c.orange);
  float y = y0 + pad;
  if (!title.empty()) {
    c.Fit(kX, y - 2, kW, title, 26, c.orange);
    y += 42;
  }
  if (shown) {
    c.Picture(picture, kX, y, kW, 150, 255, true);
    y += 164;
  }
  if (!text.empty()) y += s.WriteWrapped(kX, y, kW + 4, text, size, c.white);
  if (busy) {
    // Something the game waits for.
    look::Progress(s, kX, y + 14, kW, -1);
    y += 26;
  }
  y += 24;
  // The arrows go through the buttons (bfbc2_game_ui.cpp); the pointer chooses the one it moves onto.
  const bool moved = c.mx != dialog_mx_ || c.my != dialog_my_;
  dialog_mx_ = c.mx;
  dialog_my_ = c.my;
  float x = kX;
  int index = 0;
  for (const Line& line : dialog_.lines) {
    if (line[0] != "button") continue;
    const uint32_t code = uint32_t(Int(Field(line, 1)));
    const std::string name = Upper(FieldText(Field(line, 2)));
    const float w = std::max(150.0f, s.Width(name, look::kText) + 44), h = look::kPlate + 2;
    const bool over = c.Over(x, y, w, h);
    if (over && moved) bridge.dialog_focus = index;
    const bool here = bridge.dialog_focus.load() == index;
    look::Plate(s, x, y, w, h, here, true, over);
    look::Words(s, x + 14, y, w - 28, h, name, look::On(s, here, true, false), 'c');
    c.Take(x, y, w, h, MakeAction(UiAction::kPrompt, 0, code));
    x += w + 10;
    ++index;
  }
  Publish();
}

}  // namespace bfbc2
