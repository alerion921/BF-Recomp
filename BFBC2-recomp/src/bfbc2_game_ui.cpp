// The game's own menus with the keyboard and the mouse (Title Update 6's game_03.xex).
//
// Bad Company 2's menus are Flash movies (EA's Apt) made for a controller. Their scripts hear only key events:
// dice.Joystick looks Key.getCode() up in its table (302 A, 303 B, 304 X, 305 Y, 38/40/37/39 the d-pad, ...) and calls
// the page's handler. There is no mouse code in any of them. So, as BF1943 Reborn's flash_keys.cpp and flash_mouse.cpp
// do it:
//  - keys: a key makes the event its button would, posted to the movie player by the game's own call (sub_830F1B80).
//    The keyboard is kept off the pad meanwhile. Escape goes back.
//  - mouse: what can be clicked is read from the scripts' own objects, never from measured places on the screen:
//    _root.menuCommon.actions (the prompts at the bottom of every page), dice.Menu / dice.MenuLogic (_entries,
//    _cur_sel), dice.List (_clips, _data, _scroll_ofs), the main menu (mainHolder), the kit page (slots) and
//    dice.Dialog's buttons. A clip's place on the stage is its matrix through its parents. A click moves the selection
//    there with the page's own steps, then presses A.
//  - the options pages: with the keyboard or mouse they open bfbc2_options_screen.cpp, which goes over them.
// A menu is up while menuCommon.currentMenu is set, and in a level only while the in-game menu has a page
// (_root._page_menu or _page_hud). Everything else (videos, loading, the first screen) keeps the pad's keys.
#include "bfbc2_recomp_init.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/hid/input_system.h>
#include <rex/input_keys.h>
#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging/log_category.h>
#include <rex/ppc/recompiled_code.h>

#include "bfbc2_apt.h"
#include "bfbc2_game_hud.h"
#include "bfbc2_game_pages.h"
#include "bfbc2_game_ui.h"
#include "bfbc2_progression.h"
#include "bfbc2_settings_access.h"
#include "bfbc2_ui_bridge.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace bfbc2 {
void RemoveHostedMate(const std::string& target);
void LoadingPage(bool on);  // bfbc2_server.cpp
}

REX_EXTERN(sub_82CED8F0);
REX_EXTERN(sub_82D70C40);
REX_EXTERN(sub_82D70AD8);

namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

using namespace bfbc2::apt;

bfbc2::UiBridge* Bridge() {
#ifdef _WIN32
  using GetFn = bfbc2::UiBridge* (*)();
  static bfbc2::UiBridge* const bridge = [] {
    const auto get = reinterpret_cast<GetFn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(nullptr), "Bfbc2UiBridge")));
    return get ? get() : nullptr;
  }();
  return bridge;
#else
  return nullptr;
#endif
}

void LoadArmoryLevel(const std::string& level) {
#ifdef _WIN32
  if (level.empty()) return;
  using Fn = void (*)(const char*);
  static Fn const load = [] {
    return reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(nullptr), "Bfbc2ArmoryLoadLevel")));
  }();
  if (load) load(level.c_str());
#else
  (void)level;
#endif
}

struct Rect {
  float x = 0, y = 0, w = 0, h = 0;
  bool Has(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

// Something on the page that a click means.
struct Target {
  enum Kind { kPrompt, kRow, kHeading } kind = kRow;
  Rect rect;
  uint32_t code = 0;  // a prompt's button
  int column = 0, index = 0;
};

// The page as its scripts have it now.
struct Page {
  enum Kind { kNone, kDialog, kMenu, kList, kSlots, kMain } kind = kNone;
  std::vector<Target> targets;
  int column = 0, columns = 1;     // the kit page's column or the main menu's heading
  std::vector<int> selected;       // the selected row of each column
  std::vector<std::vector<bool>> disabled;  // rows the steps skip
  bool accept = false, start = false;       // the page shows a prompt for A, for Start
};

bool Visible(Apt& apt, uint32_t clip) {
  return apt.Number(clip, "_visible", 1) != 0 && apt.Number(clip, "_alpha", 100) > 1;
}

// A prompt: its button's picture and its text.
void AddPrompt(Apt& apt, Page& page, uint32_t button, uint32_t text, uint32_t code) {
  float bx, by, tx, ty;
  if (!apt.Origin(button, bx, by)) return;
  float right = bx + 120, top = by - 16;
  if (apt.Origin(text, tx, ty) && tx >= bx && tx < bx + 200) {
    right = tx + float(std::clamp(apt.Number(text, "_width", 90), 20.0, 420.0));
    top = std::min(top, ty - 2);
  }
  page.targets.push_back({Target::kPrompt, {bx - 18, top, right - bx + 26, 32}, code, 0, 0});
}

bool ReadDialog(Apt& apt, Page& page) {
  uint32_t dice = apt.Variable("dice");
  if (!apt.Defined(dice)) dice = apt.Member(apt.Variable("_global"), "dice");
  const uint32_t stack = apt.Path(dice, {"Dialog", "dialogClip", "_dlg_screen"});
  const int count = apt.Length(stack);
  if (count < 1) return false;
  const uint32_t dialog = apt.Path(apt.At(stack, count - 1), {"dlg"});
  if (!dialog || apt.Number(dialog, "hasInputButtons", 0) == 0) return false;
  page.kind = Page::kDialog;
  page.accept = true;
  if (const uint32_t buttons = apt.Path(dialog, {"instanceClip", "but"})) {
    constexpr struct { const char *button, *text; uint32_t code; } kButtons[] = {
        {"aButton", "aText", kA}, {"bButton", "bText", kB}, {"yButton", "yText", kY}, {"xButton", "xText", kX}};
    for (const auto& b : kButtons) {
      const uint32_t clip = apt.Member(buttons, b.button);
      if (apt.Defined(clip) && Visible(apt, clip)) AddPrompt(apt, page, clip, apt.Member(buttons, b.text), b.code);
    }
  }
  return true;
}

void ReadPrompts(Apt& apt, Page& page, uint32_t common) {
  const uint32_t actions = apt.Member(common, "actions");
  constexpr uint32_t kCodes[13] = {0, kA, kB, kX, kY, kStart, kSelect, kRT, kLT, 0, 0, kLB, kRB};
  for (int i = 1; i < 13; ++i) {
    const uint32_t action = apt.At(actions, i);
    if (!kCodes[i] || !action || apt.Number(action, "isShown", 0) == 0 || apt.Number(action, "isEnabled", 0) == 0) continue;
    if (i == 1) page.accept = true;
    if (i == 5) page.start = true;
    AddPrompt(apt, page, apt.Member(action, "buttonClip"), apt.Member(action, "textClip"), kCodes[i]);
  }
}

// dice.Menu and dice.MenuLogic.
bool ReadMenu(Apt& apt, Page& page, uint32_t menu) {
  const uint32_t entries = apt.Member(menu, "_entries");
  const int count = apt.Length(entries);
  if (count < 1) return false;
  // MenuLogic's display (river.rome.NormalMenu) puts a row's text 8 under the row's top, 36 a row; dice.Menu's rows
  // are as far apart as the page has them.
  const bool normal = apt.Defined(apt.Member(menu, "_disp"));
  page.kind = Page::kMenu;
  page.selected = {int(apt.Number(menu, "_cur_sel", 0))};
  page.disabled.assign(1, std::vector<bool>(size_t(count), false));
  std::vector<Target> rows;
  for (int i = 0; i < count; ++i) {
    const uint32_t entry = apt.At(entries, i);
    const uint32_t clip = apt.Member(entry, "clip");
    page.disabled[0][size_t(i)] = apt.Number(entry, "disabled", 0) != 0;
    float x, y;
    if (page.disabled[0][size_t(i)] || !clip || !Visible(apt, clip) || !apt.Origin(clip, x, y)) continue;
    const float width = float(std::clamp(apt.Number(clip, "_width", 380), 260.0, 560.0));
    rows.push_back({Target::kRow, {x - 12, normal ? y - 8 : y, width + 24, 36}, 0, 0, i});
  }
  if (!normal) {
    float gap = 36;
    for (size_t i = 1; i < rows.size(); ++i) {
      const float d = rows[i].rect.y - rows[i - 1].rect.y;
      if (d > 8) gap = std::min(gap, d);
    }
    for (Target& row : rows) row.rect.h = gap;
  }
  page.targets.insert(page.targets.end(), rows.begin(), rows.end());
  return true;
}

// dice.List: a window of rows over its data.
bool ReadList(Apt& apt, Page& page, uint32_t list) {
  const uint32_t clips = apt.Member(list, "_clips");
  const int rows = apt.Length(clips), count = apt.Length(apt.Member(list, "_data"));
  if (rows < 1 || count < 1 || apt.Number(list, "_has_focus", 1) == 0) return false;
  const int scrolled = int(std::floor(apt.Number(list, "_scroll_ofs", 0)));
  const float height = float(std::clamp(apt.Number(list, "_row_spacing", 24), 10.0, 120.0));
  page.kind = Page::kList;
  page.selected = {int(apt.Number(list, "_cur_sel", 0))};
  page.disabled.assign(1, {});
  for (int i = 0; i < rows && scrolled + i < count; ++i) {
    const uint32_t clip = apt.At(clips, i);
    float x, y;
    if (!clip || !Visible(apt, clip) || !apt.Origin(clip, x, y)) continue;
    const float width = float(std::clamp(apt.Number(clip, "_width", 300), 160.0, 760.0));
    page.targets.push_back({Target::kRow, {x, y, width, height}, 0, 0, scrolled + i});
  }
  return true;
}

// The kit page: a column of kits and one for each weapon or gadget (dice.KitMenu).
bool ReadSlots(Apt& apt, Page& page, uint32_t owner) {
  const uint32_t slots = apt.Member(owner, "slots");
  const int columns = apt.Length(slots);
  if (columns < 2) return false;
  page.kind = Page::kSlots;
  page.column = int(apt.Number(owner, "curSlot", 0));
  page.columns = columns;
  page.disabled.assign(size_t(columns), {});
  for (int c = 0; c < columns; ++c) {
    const uint32_t slot = apt.At(slots, c), entries = apt.Member(slot, "_entries");
    const int count = std::min(apt.Length(entries), apt.Length(apt.Member(slot, "_data")));
    page.selected.push_back(int(apt.Number(slot, "_cur_sel", 0)));
    for (int i = 0; i < count; ++i) {
      const uint32_t entry = apt.At(entries, i), clip = apt.Member(entry, "clip");
      float x, y;
      if (!clip || !Visible(apt, clip) || !apt.Origin(clip, x, y)) continue;
      float height = float(apt.Number(entry, "_yh", 40));
      if (i == page.selected.back()) height += float(apt.Number(entry, "_yhexp", 0));
      page.targets.push_back(
          {Target::kRow, {x, y, c == 0 ? 185.f : 144.f, std::clamp(height, 16.f, 160.f)}, 0, c, i});
    }
  }
  return true;
}

// The page that has the d-pad's main menu: the menu gives itself to the navigation movie as its page.
uint32_t MainOf(Apt& apt, uint32_t owner) {
  if (!apt.Defined(owner)) return 0;
  for (const char* name : {"page", "mainmenu"}) {
    const uint32_t menu = apt.Member(owner, name);
    if (apt.Defined(menu) && apt.Length(apt.Member(menu, "mmTexts")) > 1) return menu;
  }
  return 0;
}

// The main menu: headings in a row that turns, the chosen heading's items under it.
bool ReadMain(Apt& apt, Page& page, uint32_t menu) {
  const uint32_t holders = apt.Member(menu, "mainHolder");
  const int count = apt.Defined(holders) ? apt.Length(apt.Member(menu, "mmTexts")) : 0;
  if (count < 2) return false;
  const uint32_t main = bfbc2::pages::MainMenuType(apt);
  if (!main) return false;
  page.kind = Page::kMain;
  page.column = int(apt.Number(main, "currMenu", 0));
  page.columns = count;
  const uint32_t current = apt.Member(main, "currSub");
  page.disabled.assign(size_t(count), {});
  for (int i = 0; i < count; ++i) {
    page.selected.push_back(int(apt.Number(apt.At(current, i), 1)) - 1);
    const uint32_t holder = apt.Item(holders, i), clip = apt.Member(holder, "ref");
    float x, y;
    if (!holder || !clip || !Visible(apt, clip) || !apt.Origin(clip, x, y)) continue;
    const float width = float(std::clamp(apt.Number(holder, "refWidth", 180), 40.0, 700.0));
    page.targets.push_back({Target::kHeading, {x, y - 2, width - 12, 34}, 0, i, 0});
    if (i != page.column) continue;
    const int items = int(apt.Number(holder, "numSub", 0));
    const uint32_t below = apt.Member(holder, "subBottom");
    for (int j = 0; j < items; ++j) {
      const uint32_t item = apt.Member(below, "sm" + std::to_string(j));
      float ix, iy;
      // Items above the chosen one have gone behind the headings.
      if (!apt.Defined(item) || !apt.Origin(item, ix, iy) || iy < y + 30) continue;
      page.targets.push_back({Target::kRow, {ix, iy, 300, 30}, 0, i, j});
    }
  }
  return true;
}

void ReadPage(Apt& apt, Page& page, uint32_t common) {
  if (ReadDialog(apt, page) || !apt.Defined(common)) return;
  ReadPrompts(apt, page, common);
  const uint32_t owner = apt.Member(common, "dpadVObj");
  if (!apt.Defined(owner)) return;
  if (ReadMain(apt, page, MainOf(apt, owner)) || ReadSlots(apt, page, owner) || ReadMenu(apt, page, owner) ||
      ReadList(apt, page, owner)) {
    return;
  }
  // The page hands its steps on to a menu or list of its own; these are all the names the movies use.
  for (const char* name : {"menu_main", "menu_game", "menu_sp", "spmenu", "gamemenu", "squadMenu", "gameMenu",
                           "extraMenu", "cmenu", "devmenu", "detailmenu"}) {
    const uint32_t menu = apt.Member(owner, name);
    if (apt.Defined(menu) && ReadMenu(apt, page, menu)) return;
  }
  for (const char* name : {"splist", "friendlist", "flist", "levelList", "gameList", "teamList", "squadList", "clanList",
                           "playerList", "solist", "activeList"}) {
    const uint32_t list = apt.Member(owner, name);
    if (apt.Defined(list) && ReadList(apt, page, list)) return;
  }
}

struct KeyBind {
  uint32_t code;
  std::array<rex::VirtualKey, 5> keys;
  const char* row;  // the keybind_* row whose key the game's prompt shows
  bool repeats;
};
constexpr rex::VirtualKey kNoKey = static_cast<rex::VirtualKey>(0);
constexpr KeyBind kKeys[] = {
    {kUp, {rex::VirtualKey::kUp, rex::VirtualKey::kW, kNoKey}, nullptr, true},
    {kDown, {rex::VirtualKey::kDown, rex::VirtualKey::kS, kNoKey}, nullptr, true},
    {kLeft, {rex::VirtualKey::kLeft, rex::VirtualKey::kA, kNoKey}, nullptr, true},
    {kRight, {rex::VirtualKey::kRight, rex::VirtualKey::kD, kNoKey}, nullptr, true},
    {kA, {rex::VirtualKey::kReturn, rex::VirtualKey::kSpace, kNoKey}, "hid.keybind_a", false},
    {kB, {rex::VirtualKey::kEscape, rex::VirtualKey::kBack, kNoKey}, "hid.keybind_b", false},
    {kX, {kNoKey}, "hid.keybind_x", false},
    {kY, {kNoKey}, "hid.keybind_y", false},
    {kLB, {rex::VirtualKey::kPrior, rex::VirtualKey::kQ, kNoKey}, "hid.keybind_left_shoulder", false},
    {kRB, {rex::VirtualKey::kNext, rex::VirtualKey::kE, kNoKey}, "hid.keybind_right_shoulder", false},
    {kLT, {rex::VirtualKey::kHome, kNoKey}, "hid.keybind_left_trigger", false},
    {kRT, {rex::VirtualKey::kEnd, kNoKey}, "hid.keybind_right_trigger", false},
    {kSelect, {kNoKey}, "hid.keybind_back", false},
    {kStart, {rex::VirtualKey::kTab, kNoKey}, "hid.keybind_start", false},
};
constexpr size_t kKeyCount = std::size(kKeys);

// The row's keys without the mouse and the keys that every menu has for itself.
const std::vector<rex::VirtualKey>& RowKeys(size_t bind) {
  static std::array<std::string, kKeyCount> texts;
  static std::array<std::vector<rex::VirtualKey>, kKeyCount> keys;
  const char* row = kKeys[bind].row;
  if (!row) return keys[bind];
  std::string text = bfbc2::ReadSetting<std::string>(row, std::string());
  if (text == texts[bind]) return keys[bind];
  texts[bind] = text;
  keys[bind].clear();
  std::string_view rest = texts[bind];
  while (!rest.empty()) {
    const size_t comma = rest.find(',');
    std::string_view name = rest.substr(0, comma);
    rest.remove_prefix(comma == std::string_view::npos ? rest.size() : comma + 1);
    while (!name.empty() && name.front() == ' ') name.remove_prefix(1);
    while (!name.empty() && name.back() == ' ') name.remove_suffix(1);
    const auto source = name.empty() ? std::nullopt : [&]() -> std::optional<rex::InputSource> {
      auto parsed = rex::ParseInputSource(name);
      if (!parsed) return std::nullopt;
      return *parsed;
    }();
    if (!source || source->type != rex::InputSourceType::kKey || source->code <= 0x06) continue;  // 1 to 6: the mouse
    const auto key = static_cast<rex::VirtualKey>(source->code);
    bool taken = false;
    for (const KeyBind& other : kKeys) taken = taken || std::ranges::find(other.keys, key) != other.keys.end();
    if (!taken) keys[bind].push_back(key);
  }
  return keys[bind];
}

struct State {
  bool active = false, seed = true;
  Clock::time_point hud_at{};
  Clock::time_point polled{}, closed{}, looked{}, opened{};
  std::array<bool, kKeyCount> held{};
  std::array<Clock::time_point, kKeyCount> repeat{};
  bool left = false, right = false;
  float x = -1, y = -1;
  float raw_x = -1, raw_y = -1;  // the input system's last word on the pointer
  bool moved = false;            // it moved since the game's menu has it
  // A row or heading that was clicked: the selection is stepped there.
  bool going = false, enter = false;
  int pressed = 0;
  Target goal;
  Clock::time_point goal_since{}, step_at{};
  // The last key or click a menu took: only then do the options pages open the options screen.
  Clock::time_point used{};
  int page = 0;
  bool screen_was_open = false;
  int frames_to_leave = 0;
  int leave_again = 0;  // times that Back is still pressed on an options page that did not hear it
  Clock::time_point leave_at{}, mod_at{};
  // The in-game menu's page is hidden, since when, and without entries that are known: then it is shown after all.
  bool covered = false, given_up = false;
  Clock::time_point unknown_since{};  // a page that ours does not have
  Clock::time_point cover_since{}, told{};
  Clock::time_point known_at{};  // a page of ours was there in a level
  Clock::time_point entered{};   // the level's movie came
  Clock::time_point waits{};     // since when a server is waited for
  bool score = false;            // the scoreboard is up for its key
  bool score_hidden = false;     // the game's own of it is not drawn
  Clock::time_point score_at{};  // the key went down or up
  uint32_t bigmap_seen = 0;      // the big map key's presses that were taken
  Clock::time_point lost{};      // the main menu stands there without its keys, since when
  // What was clicked on a page of ours: its list and row are stepped to, then code is pressed (0: only chosen).
  struct {
    bool on = false;
    int list = 0, row = 0;
    uint32_t code = 0;
    Clock::time_point since{}, step{}, there{};
    int from = -1;  // the row that was chosen when the steps were sent: they are waited for
  } click;
  int tab = -1;  // the tab to go to
  Clock::time_point tab_since{}, tab_step{};
  Clock::time_point built{};  // the page's sheet
  std::string page_text, dialog_text, players, remove_mate;
  uint32_t typed = 0;  // what was taken of the form's text
  std::string level_page;  // as the last poll found them (pages::Place)
  bool browser = false;
  uint32_t version = 0;
  int squad = 1;               // the answer about a squad while a level loads, until the match is entered
  bool squad_sent = false;
  Clock::time_point loadout_since{}, loadout_hidden_until{};
  bool loadout_hidden = false, loadout_applied = false, deploy_dismissed = false;
  bool loadout_pending = false;   // the loadout row asked for the kit page
  bool loadout_from_pause = false;  // it is up, and Escape goes back to the in-game menu
} g;

// What can have closed a menu.
bool AnyHeld(rex::hid::IInputSystem& in) {
  for (size_t i = 0; i < kKeyCount; ++i) {
    if (kKeys[i].code != kA && kKeys[i].code != kB && kKeys[i].code != kStart) continue;
    for (rex::VirtualKey key : kKeys[i].keys) {
      if (key != kNoKey && in.IsKeyDown(key)) return true;
    }
    for (rex::VirtualKey key : RowKeys(i)) {
      if (in.IsKeyDown(key)) return true;
    }
  }
  return in.IsButtonDown(rex::MouseButton::kLeft) || in.IsButtonDown(rex::MouseButton::kRight);
}

void Hover(bfbc2::UiBridge& bridge, const Rect* rect) {
  if (rect) {
    bridge.hover_x = rect->x;
    bridge.hover_y = rect->y;
    bridge.hover_w = rect->w;
    bridge.hover_h = rect->h;
  }
  bridge.hover = rect != nullptr;
}

const Target* Under(const Page& page, float x, float y) {
  for (const Target& target : page.targets) {
    if (target.rect.Has(x, y)) return &target;
  }
  return nullptr;
}

using bfbc2::pages::Extern;

// The options as the game has them: extern.settingsAudio and its kin, arrays of [name, value].
void ReadOptions(Apt& apt, bfbc2::UiBridge& bridge) {
  const uint32_t settings = Extern(apt);
  constexpr std::pair<const char*, const char*> kLists[] = {{"GstAudio", "settingsAudio"},
                                                            {"GstRender", "settingsRender"},
                                                            {"GstGameplay", "settingsGameplay"},
                                                            {"GstInput", "settingsInput"}};
  for (const auto& [category, list_name] : kLists) {
    const uint32_t list = apt.Member(settings, list_name);
    for (int i = 0; i < apt.Length(list); ++i) {
      const uint32_t pair = apt.At(list, i);
      const std::string name = apt.String(apt.At(pair, 0));
      for (size_t o = 0; o < bfbc2::kGameOptionCount; ++o) {
        const bfbc2::GameOption& option = bfbc2::kGameOptions[o];
        if (name != option.name || std::string_view(category) != option.category) continue;
        bridge.options[o].value = apt.Number(apt.At(pair, 1), 0);
        bridge.options[o].known = true;
      }
    }
  }
  bridge.options_read.fetch_add(1);
}

// Changes made on the options screen, as the game's own pages send them.
void WriteOptions(Apt& apt, uint32_t ui, bfbc2::UiBridge& bridge) {
  std::vector<std::string_view> applied;
  for (size_t o = 0; o < bfbc2::kGameOptionCount; ++o) {
    auto& option = bridge.options[o];
    if (!option.changed.exchange(false)) continue;
    const bfbc2::GameOption& id = bfbc2::kGameOptions[o];
    char value[32];
    const double v = o == bfbc2::kOptAimAssist ? 0.0 : option.value.load();
    if (v == std::floor(v)) std::snprintf(value, sizeof(value), "%d", int(v));
    else std::snprintf(value, sizeof(value), "%.4f", v);
    apt.Invoke(ui, "_root.fscommandProxy", {"setSetting", std::string(id.category) + "," + id.name + "," + value});
    if (std::ranges::find(applied, std::string_view(id.category)) == applied.end()) applied.push_back(id.category);
  }
  for (std::string_view category : applied) apt.Invoke(ui, "_root.fscommandProxy", {"applySettings", category});
}

void PlaySound(Apt& apt, uint32_t ui, int sound) {
  const char* file = sound == bfbc2::kSoundMove     ? "BC2_Menu_Nav_Up_Down_01.wav"
                     : sound == bfbc2::kSoundChange ? "BC2_Menu_Change_Value_01.wav"
                     : sound == bfbc2::kSoundSelect ? "BC2_Menu_Select_01.wav"
                     : sound == bfbc2::kSoundBack   ? "BC2_Menu_Back_01.wav"
                     : sound == bfbc2::kSoundTab    ? "BC2_Menu_Tab_Switch_01.wav"
                                                    : nullptr;
  if (file) apt.Invoke(ui, "dice.UISound.playByName", {file});
}

// The options page that currentMenu names: ['VERTICAL_OPTIONS', 'MENU_SOUND'].
int OptionsPage(Apt& apt, uint32_t menu) {
  if (apt.TypeOf(menu) != kTypeArray || apt.Length(menu) < 2 || apt.String(apt.At(menu, 0)) != "VERTICAL_OPTIONS") return 0;
  const std::string name = apt.String(apt.At(menu, 1));
  return name == "MENU_CONTROLS" ? 1 : name == "MENU_GAMEPLAY" ? 2 : name == "MENU_SOUND" ? 3
         : name == "MENU_GRAPHICS" ? 4 : 0;
}

// Steps from the selected row to the wanted one; rows that are switched off are skipped by the page itself.
int RowSteps(const Page& page, int column, int want) {
  if (column < 0 || column >= int(page.selected.size())) return 0;
  const int from = page.selected[size_t(column)];
  const std::vector<bool>* off = column < int(page.disabled.size()) ? &page.disabled[size_t(column)] : nullptr;
  int steps = 0;
  for (int i = from; i != want;) {
    i += want > from ? 1 : -1;
    if (i < 0 || i > 1000) break;
    if (!off || i >= int(off->size()) || !(*off)[size_t(i)]) ++steps;
  }
  return want > from ? steps : -steps;
}

// One look at how far the selection is, and the next steps toward what was clicked.
void Go(Apt& apt, uint32_t ui, const Page& page, Clock::time_point now) {
  const milliseconds patience(page.kind == Page::kMain ? 9000 : 3000);
  const bool wrong = page.kind == Page::kNone || page.kind == Page::kDialog || now - g.goal_since > patience;
  if (wrong) {
    g.going = false;
    return;
  }
  if (now < g.step_at) return;
  if (g.goal.column != page.column && page.columns > 1) {
    int distance = g.goal.column - page.column;
    if (page.kind == Page::kMain) {  // the headings go round
      distance = ((distance % page.columns) + page.columns) % page.columns;
      if (distance > page.columns / 2) distance -= page.columns;
    }
    apt.Press(ui, distance > 0 ? kRight : kLeft);
    g.step_at = now + milliseconds(page.kind == Page::kMain ? 140 : 80);
    return;
  }
  if (g.goal.kind == Target::kHeading) {
    g.going = false;
    return;
  }
  const int steps = RowSteps(page, page.columns > 1 ? g.goal.column : 0, g.goal.index);
  if (steps) {
    for (int i = 0; i < std::min(std::abs(steps), 6); ++i) apt.Press(ui, steps > 0 ? kDown : kUp);
    g.step_at = now + milliseconds(100);
    return;
  }
  // PS Restored's server browser opens in the main menu itself: another A would join its first server.
  if (g.enter && g.pressed && bfbc2::pages::BrowserUp(apt, false)) {
    g.going = false;
    return;
  }
  if (g.enter) apt.Press(ui, kA);
  if (g.enter && page.kind == Page::kMain && ++g.pressed < 6) {
    // The main menu does not hear A while a background still changes (Vietnam's): again until the page leaves.
    g.step_at = now + milliseconds(700);
    return;
  }
  g.going = false;
}

void Click(Apt& apt, uint32_t ui, const Page& page, float x, float y, Clock::time_point now) {
  const Target* target = Under(page, x, y);
  if (!target) {
    // A page whose rows are not known: the click confirms, as on the pad.
    const bool rows = std::ranges::any_of(page.targets, [](const Target& t) { return t.kind != Target::kPrompt; });
    if (!rows && page.kind == Page::kNone && page.accept) apt.Press(ui, kA);
    return;
  }
  if (target->kind == Target::kPrompt) {
    apt.Press(ui, target->code);
    return;
  }
  // A menu's row is chosen and entered with one click. In a list, and on the kit page, the first click shows a row
  // and a click on the shown one takes it.
  const bool shown = target->column == page.column || page.columns == 1;
  const size_t column = size_t(page.columns > 1 ? target->column : 0);
  const bool selected = shown && column < page.selected.size() && page.selected[column] == target->index;
  g.goal = *target;
  g.going = true;
  g.enter = target->kind == Target::kRow && (page.kind == Page::kMenu || page.kind == Page::kMain || selected);
  g.pressed = 0;
  g.goal_since = now;
  g.step_at = now;
}

void CopyText(char* to, size_t size, const std::string& from) {
  const size_t n = std::min(size - 1, from.size());
  std::memcpy(to, from.data(), n);
  to[n] = 0;
}

// The main menu's headings (mmTexts) and the entries under each (smTexts), as river.rome.MainMenu made them.
bool ReadEntries(Apt& apt, bfbc2::UiBridge& bridge, uint32_t menu) {
  const uint32_t headings = apt.Member(menu, "mmTexts"), lists = apt.Member(menu, "smTexts");
  int count = 0;
  for (int column = 0; column < apt.Length(headings); ++column) {
    const std::string heading = apt.String(apt.Member(apt.At(headings, column), "name"));
    const uint32_t list = apt.At(lists, column);
    for (int row = 0; row < apt.Length(list) && count < bfbc2::UiBridge::kMainEntries; ++row) {
      const uint32_t item = apt.At(list, row);
      auto& entry = bridge.entries[size_t(count++)];
      CopyText(entry.heading, sizeof(entry.heading), heading);
      CopyText(entry.name, sizeof(entry.name), apt.String(apt.Member(item, "name")));
      CopyText(entry.id, sizeof(entry.id), apt.String(apt.Member(item, "id")));
      entry.column = uint8_t(column);
      entry.row = uint8_t(row);
    }
  }
  bridge.entry_count = count;
  return count > 0;
}

// The in-game menu's page (igm_sp.swf, igm_mp.swf: 'start') with its entries, by the order in which its script has them.
struct PauseEntry {
  const char *text, *hint;
  bfbc2::UiBridge::PauseRow::Action action;
};
using Row = bfbc2::UiBridge::PauseRow;
constexpr PauseEntry kCampaignRows[] = {{"MENU_TITLE_RESUME", "", Row::kResume},
                                        {"MENU_TITLE_RESTART_CHECKPOINT", "HINT_RESTART_MISSION", Row::kGame},
                                        {"MENU_TITLE_RESTART_MISSION", "HINT_RESTART_ENTIRE_LEVEL", Row::kGame},
                                        {"MENU_TITLE_COLLECTABLES", "HINT_COLLECTABLES", Row::kGame},
                                        {"MENU_TITLE_OPTIONS", "HINT_OPTIONS", Row::kOptions},
                                        {"MENU_TITLE_MAIN_QUIT", "HINT_QUIT_GAME", Row::kGame}};
constexpr PauseEntry kMultiplayerRows[] = {{"MENU_TITLE_RESUME", "", Row::kResume},
                                           {"MENU_TITLE_SQUAD", "HINT_SQUAD", Row::kGame},
                                           {"MENU_TITLE_SCOREBOARD", "HINT_SCOREBOARD", Row::kGame},
                                           {"MENU_TITLE_OPTIONS", "HINT_OPTIONS", Row::kOptions},
                                           {"MENU_TITLE_SUICIDE", "", Row::kGame},
                                           {"MENU_TITLE_QUIT_TO_MAIN_MENU", "HINT_QUIT_GAME", Row::kGame}};

constexpr int kPauseBrowser = 100;

bool ReadPause(Apt& apt, uint32_t common, bfbc2::UiBridge::Pause& pause) {
  const uint32_t owner = apt.Member(common, "dpadVObj");
  if (!apt.Defined(owner)) return false;
  const PauseEntry* rows = kCampaignRows;
  uint32_t entries = apt.Path(owner, {"spmenu", "_entries"});
  pause.campaign = apt.Defined(entries);
  if (!pause.campaign) {
    entries = apt.Path(owner, {"menu_main", "_entries"});
    rows = kMultiplayerRows;
  }
  if (apt.Length(entries) != int(std::size(kCampaignRows))) return false;
  const auto add = [&pause](const char* text, const char* hint, uint8_t action, int choose, bool disabled) {
    Row& row = pause.rows[pause.count++];
    CopyText(row.text, sizeof(row.text), text);
    CopyText(row.hint, sizeof(row.hint), hint);
    row.action = action;
    row.choose = uint8_t(choose);
    row.disabled = disabled;
  };
  // The plugin's server browser is on a button of the page.
  const uint32_t button = apt.At(apt.Member(common, "actions"), 4);
  const bool browser = !pause.campaign && apt.Number(button, "isShown", 0) != 0 &&
                       apt.Caption(apt.Member(button, "textClip")).find("SERVER BROWSER") != std::string::npos;
  pause.count = 0;
  for (int i = 0; i < int(std::size(kCampaignRows)); ++i) {
    if (i == 3 && browser) add("PC_SERVER_BROWSER", "", Row::kBrowser, kPauseBrowser, false);
    add(rows[i].text, rows[i].hint, rows[i].action, i + 1, apt.Number(apt.At(entries, i), "disabled", 0) != 0);
  }
  const uint32_t game = Extern(apt);
  const uint32_t map = apt.At(apt.Member(game, "mapInfo"), 0);
  CopyText(pause.map, sizeof(pause.map), apt.String(apt.At(map, 0)));
  pause.stations = pause.stations_all = pause.weapons = pause.weapons_all = -1;
  if (!pause.campaign) {
    const std::string mode = apt.String(apt.At(map, 1));
    CopyText(pause.mode, sizeof(pause.mode), mode == "squadrush"   ? "MP_LOADING_GAME_MODE_SQGR"
                                             : mode == "goldrush"  ? "MP_LOADING_GAME_MODE_GR"
                                             : mode == "tdm"       ? "MP_LOADING_GAME_MODE_TDM"
                                             : mode == "conquest"  ? "MP_LOADING_GAME_MODE_CQ"
                                             : mode == "onslaught" ? "MAINMENU_COOP"
                                                                   : "MAINMENU_MP");
    std::string team, objective;
    bfbc2::pages::TeamKeys(apt, false, team, objective);
    CopyText(pause.title, sizeof(pause.title), team);
    CopyText(pause.text, sizeof(pause.text), objective);
    return true;
  }
  CopyText(pause.mode, sizeof(pause.mode), "MAINMENU_SP");
  pause.failed = apt.Number(game, "hudState", 0) == 15;
  if (pause.failed) {
    const uint32_t why = apt.Member(game, "hudStateVar");
    CopyText(pause.title, sizeof(pause.title), apt.String(apt.At(why, 0)));
    CopyText(pause.text, sizeof(pause.text), apt.String(apt.At(why, 1)));
  } else {
    // [title, id, done, text]; the first that is not done, as the page shows it.
    const uint32_t objectives = apt.Member(game, "activeObjectives");
    for (int i = 0; i < apt.Length(objectives); ++i) {
      const uint32_t objective = apt.At(objectives, i);
      if (apt.Number(apt.At(objective, 2), 0) != 0) continue;
      CopyText(pause.title, sizeof(pause.title), apt.String(apt.At(objective, 0)));
      CopyText(pause.text, sizeof(pause.text), apt.String(apt.At(objective, 3)));
      break;
    }
    const uint32_t side = apt.Member(game, "secondaryObjectives");
    for (int i = 0; i < apt.Length(side) && pause.sides < 4; ++i) {
      const uint32_t objective = apt.At(side, i);
      if (apt.Number(apt.At(objective, 2), 0) != 0) continue;
      CopyText(pause.side[pause.sides++], sizeof(pause.side[0]), apt.String(apt.At(objective, 0)));
    }
  }
  const uint32_t found = apt.Member(game, "mapCompletion");
  if (apt.Length(found) >= 14) {
    pause.stations = int(apt.Number(apt.At(found, 7), -1));
    pause.stations_all = int(apt.Number(apt.At(found, 8), -1));
    pause.weapons = int(apt.Number(apt.At(found, 12), -1));
    pause.weapons_all = int(apt.Number(apt.At(found, 13), -1));
  }
  return true;
}

// The page is hidden with the game's own means: _root.setMenuFade is what fades it in and out, and the fader
// (_root.menuFader) is put at its end at once, as the game does itself between two pages.
uint32_t Bool(Apt& apt, uint32_t fader, uint32_t level, bool wanted) {
  for (const uint32_t value : {apt.Member(level, "_visible"), apt.Member(fader, "fadingIn"), apt.Member(fader, "fadingOut"),
                               apt.Member(fader, "onlyHudMenu"), apt.Member(fader, "nextFadeShow")}) {
    if (apt.Defined(value) && apt.TypeOf(value) == kTypeBool && (apt.Number(value, -1) != 0) == wanted) return value;
  }
  return 0;
}

void Cover(Apt& apt, uint32_t root) {
  const uint32_t fader = apt.Member(root, "menuFader"), level = apt.Member(root, "mcMenu");
  if (apt.Number(fader, "fadingIn", 0) != 0) {
    apt.InvokeOn(fader, "setFade", {Bool(apt, fader, level, true), apt.Member(fader, "onlyHudMenu")});
  }
  apt.InvokeOn(root, "setMenuFade", {apt.Member(root, "MINIMAP_OFF")});  // the scripts' 0
}

void Uncover(Apt& apt, uint32_t root) {
  const uint32_t fader = apt.Member(root, "menuFader"), level = apt.Member(root, "mcMenu");
  if (apt.Number(fader, "fadingOut", 0) != 0) {
    if (const uint32_t no = Bool(apt, fader, level, false)) {
      const uint32_t only_hud = apt.Member(fader, "onlyHudMenu");
      apt.InvokeOn(fader, "setFade", {no, only_hud});
      apt.InvokeOn(root, "setMenuVisChange", {no, only_hud});
    }
  }
  apt.InvokeOn(fader, "uMenuFade", {});
}

void Activate(bool on) {
  if (g.active == on) return;
  g.active = on;
  g.seed = true;
  g.going = false;
  static int logged = 0;
  if (logged++ < 8) REXLOG_INFO("[GameUI] the game's menu {} the keyboard and mouse", on ? "has" : "gives back");
}

// In a level the game's own pages are hidden while ours are there; the in-game menu ('start') is told to its PC one.
void PausePoll(Apt& apt, bfbc2::UiBridge& bridge, uint32_t root, uint32_t common, bool start, bool up, bool any,
               Clock::time_point now) {
  if (!start) g.given_up = false;
  if ((start && !g.given_up) || (any && (!g.page_text.empty() || g.browser))) g.known_at = now;
  // Between two pages it stays hidden for a moment.
  const bool cover = any && now - g.known_at < milliseconds(1200) && !(start && g.given_up);
  if (cover) {
    if (!g.covered) g.cover_since = now;
    Cover(apt, root);
  } else if (g.covered) {
    Uncover(apt, root);
  }
  g.covered = cover;
  if (!cover || !start || !up) {
    bridge.pause = false;
    if (!start || !up) g.cover_since = now;  // its entries leave before the next page comes
    return;
  }
  if (bridge.pause.load() && now - g.told < milliseconds(250)) return;
  bfbc2::UiBridge::Pause pause{};
  if (!ReadPause(apt, common, pause)) {
    bridge.pause = false;
    if (now - g.cover_since > milliseconds(1200)) {
      g.given_up = true;
      REXLOG_WARN("[GameUI] the in-game menu's entries are not the known ones: the game's own menu is shown");
    }
    return;
  }
  g.told = g.cover_since = now;
  while (bridge.pause_lock.test_and_set(std::memory_order_acquire)) {}
  bridge.pause_info = pause;
  bridge.pause_lock.clear(std::memory_order_release);
  bridge.pause = true;
}

void Publish(bfbc2::UiBridge::Sheet& sheet, std::string& last, std::string text) {
  if (text == last) return;
  last = std::move(text);
  if (last.empty()) {
    sheet.version = 0;
    return;
  }
  while (sheet.lock.test_and_set(std::memory_order_acquire)) {}
  size_t size = last.size();
  if (size > sizeof(sheet.text)) {  // whole lines
    size = last.rfind('\n', sizeof(sheet.text) - 1);
    size = size == std::string::npos ? 0 : size + 1;
  }
  std::memcpy(sheet.text, last.data(), size);
  sheet.size = uint32_t(size);
  sheet.lock.clear(std::memory_order_release);
  sheet.version.store(++g.version, std::memory_order_release);
}

// The buttons of the question that is up, by their codes.
std::vector<uint32_t> DialogCodes() {
  std::vector<uint32_t> codes;
  constexpr std::string_view kLine = "\nbutton\t";
  for (size_t at = g.dialog_text.find(kLine); at != std::string::npos; at = g.dialog_text.find(kLine, at + 1)) {
    codes.push_back(uint32_t(std::atoi(g.dialog_text.c_str() + at + kLine.size())));
  }
  return codes;
}

// The question on top, as its script has it.
uint32_t TopDialog(Apt& apt) {
  uint32_t dice = apt.Variable("dice");
  if (!apt.Defined(dice)) dice = apt.Member(apt.Variable("_global"), "dice");
  const uint32_t stack = apt.Path(dice, {"Dialog", "dialogClip", "_dlg_screen"});
  return apt.Path(apt.At(stack, apt.Length(stack) - 1), {"dlg"});
}

// A button of the question. In a level its own functions are called: a key first goes through the listeners of every
// movie there, and one of a closed question or of a level that ends takes it from this one.
void Answer(Apt& apt, uint32_t ui, uint32_t code) {
  const uint32_t dialog = TopDialog(apt);
  if (dialog && bfbc2::ReadSetting<int32_t>("bfbc2.client_phase", 0) == 2) {
    if (const char* name = code == kA ? "buttondown" : code == kB ? "buttonright" : nullptr) {
      apt.InvokeOn(dialog, name, {});
      return;
    }
  }
  apt.Press(ui, code);
}

// A key on a question: the arrows go through its buttons, Enter takes the chosen one, Escape the one for Back.
void DialogKey(Apt& apt, uint32_t ui, bfbc2::UiBridge& bridge, uint32_t code) {
  const std::vector<uint32_t> codes = DialogCodes();
  if (codes.empty()) return;
  const int last = int(codes.size()) - 1, focus = std::clamp(bridge.dialog_focus.load(), 0, last);
  if (code == kLeft || code == kUp || code == kRight || code == kDown) {
    const int next = std::clamp(focus + (code == kRight || code == kDown ? 1 : -1), 0, last);
    if (next == focus) return;
    bridge.dialog_focus = next;
    PlaySound(apt, ui, bfbc2::kSoundMove);
  } else if (code == kA) {
    Answer(apt, ui, codes[size_t(focus)]);
  } else if (code == kB && !last) {
    Answer(apt, ui, codes.front());
  } else if (std::ranges::find(codes, code) != codes.end()) {
    Answer(apt, ui, code);
  }
}

// A form with text to type is filled in by the program's own page (bfbc2_page_view.cpp), which has the keyboard then.
bool FormUp() { return g.dialog_text.starts_with("form"); }

void StepForm(Apt& apt, uint32_t ui, bfbc2::UiBridge& bridge) {
  if (const uint32_t version = bridge.typed_version.load(std::memory_order_acquire); version != g.typed) {
    while (bridge.typed_lock.test_and_set(std::memory_order_acquire)) {}
    const bfbc2::UiBridge::Typed typed = bridge.typed;
    bridge.typed_lock.clear(std::memory_order_release);
    g.typed = version;
    uint32_t dice = apt.Variable("dice");
    if (!apt.Defined(dice)) dice = apt.Member(apt.Variable("_global"), "dice");
    const uint32_t stack = apt.Path(dice, {"Dialog", "dialogClip", "_dlg_screen"});
    const uint32_t dialog = apt.Path(apt.At(stack, apt.Length(stack) - 1), {"dlg"});
    if (dialog && typed.field < 2) {
      // As the system's keyboard gives its text back.
      apt.InvokeOn(dialog, "userInputResponse", {apt.Make(typed.field ? "password" : "email"), apt.Make(typed.text)});
    } else if (dialog) {
      // A tick: to its row, then left (no) or right (yes).
      for (int i = 0; i < 4; ++i) {
        const int at = int(apt.Number(dialog, "currentMenuPos", typed.field));
        if (at == typed.field) break;
        apt.InvokeOn(dialog, at < typed.field ? "dpaddown" : "dpadup", {});
      }
      apt.InvokeOn(dialog, typed.text[0] == '1' ? "dpadright" : "dpadleft", {});
    }
    g.polled = {};
  }
  if (const int press = bridge.form_press.exchange(0)) apt.Press(ui, uint32_t(press));
}

// A page that is not one of ours, once for each: the game's own is shown.
void NotKnown(Apt& apt, const bfbc2::pages::Place& place, bool up, Clock::time_point now) {
  if (!g.page_text.empty() || !up) g.unknown_since = now;
  if (now - g.unknown_since < milliseconds(1500)) return;
  static std::vector<std::string> told;
  std::string name = place.level_page + "/";
  if (apt.TypeOf(place.menu) == kTypeArray) name += apt.String(apt.At(place.menu, 0)) + "," + apt.String(apt.At(place.menu, 1));
  else name += apt.String(place.menu);
  if (told.size() > 30 || std::ranges::find(told, name) != told.end()) return;
  told.push_back(name);
  // What it has, to tell it by.
  const uint32_t owner = apt.Member(place.common, "dpadVObj");
  for (const char* part : {"page", "mainmenu", "mmTexts", "levelList", "menu_sp", "menu_main", "menu_game", "spmenu", "gamemenu",
                           "gameMenu", "cmenu", "extraMenu", "devmenu", "detailmenu", "splist", "friendlist", "gridData", "slots",
                           "gameList", "_entries", "_data"}) {
    if (apt.Defined(owner) && apt.Defined(apt.Member(owner, part))) name += std::string(" ") + part;
  }
  REXLOG_WARN("[GameUI] the page '{}' is not one of the PC ones: the game's own is shown", name);
}

// ---- PS Restored's servers, from its plugin's own list (build 3.0: this build has its code, so the places are fixed).
// The plugin asks the servers' service for them and keeps up to 100; its own page shows four at a time.
constexpr uint32_t kPsr = 0x93015144;
constexpr uint32_t kPsrSignedIn = kPsr + 4, kPsrTold = kPsr + 0x0C, kPsrAll = kPsr + 0x10, kPsrGot = kPsr + 0x14,
                   kPsrCount = kPsr + 0x18, kPsrFirst = kPsr + 0x1C, kPsrWait = kPsr + 0x20, kPsrAsk = kPsr + 0x28,
                   kPsrChanged = kPsr + 0x2C, kPsrState = kPsr + 0x30, kPsrList = kPsr + 0x44, kPsrSize = 0x58;

void ReadServers(Apt& apt, bfbc2::UiBridge& bridge) {
  const auto text = [&](uint32_t at, char* to, size_t room) {
    size_t n = 0;
    for (; n + 1 < room; ++n) {
      const uint32_t word = apt.Word((at + uint32_t(n)) & ~3u);
      const char c = char(word >> (24 - 8 * ((at + uint32_t(n)) & 3)));
      if (!c) break;
      to[n] = c;
    }
    to[n] = 0;
  };
  static std::array<bfbc2::UiBridge::Server, bfbc2::UiBridge::kMaxServers> now;
  const int count = std::min<int>(int(apt.Word(kPsrCount)), bfbc2::UiBridge::kMaxServers);
  for (int i = 0; i < count; ++i) {
    const uint32_t at = kPsrList + uint32_t(i) * kPsrSize;
    auto& s = now[size_t(i)];
    s = {};
    text(at + 0x08, s.name, 34);
    text(at + 0x2A, s.map, 20);
    text(at + 0x3E, s.mode, 18);
    s.players = uint16_t(apt.Word(at + 0x50));
    s.most = uint16_t(apt.Word(at + 0x54));
    s.id = apt.Word(at);
  }
  const uint32_t state = apt.Word(kPsrState);
  bridge.server_state = apt.Word(kPsrSignedIn) == 0 ? -1 : int(std::min(state, 2u));
  while (bridge.servers_lock.test_and_set(std::memory_order_acquire)) {}
  const bool same = bridge.server_count == count && !std::memcmp(bridge.servers.data(), now.data(), size_t(count) * sizeof(now[0]));
  if (!same) {
    std::copy_n(now.begin(), count, bridge.servers.begin());
    bridge.server_count = count;
  }
  bridge.servers_lock.clear(std::memory_order_release);
  if (!same) bridge.servers_version.fetch_add(1);
}

// Closes the plugin's browser with its own script's way out. Back does not do it: in the main menu no page listens to
// that button, and in a level it closes the whole menu.
bool CloseBrowser(Apt& apt, uint32_t common, bool in_level) {
  if (!bfbc2::pages::BrowserUp(apt, in_level)) return false;
  if (in_level) {
    apt.InvokeOn(apt.Member(apt.At(apt.Member(common, "actions"), 4), "callbackObj"), "psrToggle", {});
  } else {
    apt.InvokeOn(MainOf(apt, apt.Member(common, "dpadVObj")), "onKeypress", {apt.Make("buttonright")});
  }
  if (!bfbc2::pages::BrowserUp(apt, in_level)) return true;
  REXLOG_WARN("[GameUI] the server browser did not close");
  return false;
}

// What the plugin's own "refresh" row does.
void AskServers(Apt& apt) {
  for (uint32_t at : {kPsrTold, kPsrWait, kPsrFirst, kPsrGot, kPsrCount, kPsrState}) apt.Put(at, 0);
  apt.Put(kPsrAll, 0xFFFFFFFF);
  apt.Put(kPsrAsk, 1);
  apt.Put(kPsrChanged, 1);
}

// Toward the row that was clicked, then its button.
void StepClick(Apt& apt, uint32_t ui, const bfbc2::pages::Place& place, Clock::time_point now) {
  if (now - g.click.since > milliseconds(3000)) g.click.on = false;
  if (!g.click.on || now < g.click.step) return;
  bfbc2::pages::Nav nav;
  if (bfbc2::pages::Build(apt, place, nav).empty() || g.click.list >= int(nav.lists.size())) {
    g.click.on = false;
    return;
  }
  const bfbc2::pages::NavList& list = nav.lists[size_t(g.click.list)];
  g.built = {};
  if (nav.focus != g.click.list) {
    if (list.state && nav.page) apt.InvokeOn(nav.page, "goToState", {apt.Make(list.state)});
    else apt.Press(ui, g.click.list > nav.focus ? kRight : kLeft);
    g.click.step = now + milliseconds(110);
    return;
  }
  // The steps of the last look are still on their way.
  if (list.selected != g.click.row && list.selected == g.click.from && now - g.click.there < milliseconds(140)) return;
  int steps = 0;
  if (list.selected != g.click.row && list.menu) {
    // A menu goes to any of its rows at once.
    apt.InvokeOn(list.menu, "selectItem", {apt.Int(g.click.row)});
    PlaySound(apt, ui, bfbc2::kSoundMove);
    if (g.click.code) apt.Press(ui, g.click.code);
    g.click.on = false;
    return;
  }
  if (list.selected != g.click.row) g.click.there = {};
  for (int i = list.selected; i != g.click.row;) {
    i += g.click.row > list.selected ? 1 : -1;
    if (i < 0 || i >= 1000) break;
    if (i >= int(list.off.size()) || !list.off[size_t(i)]) ++steps;
  }
  if (steps) {
    // All of them together, and a look at once whether they have arrived.
    for (int i = 0; i < std::min(steps, 12); ++i) apt.Press(ui, g.click.row > list.selected ? kDown : kUp);
    g.click.from = list.selected;
    g.click.there = now;
    g.click.step = now + milliseconds(12);
    return;
  }
  if (g.click.from >= 0) {
    // There by the steps: from now on it settles.
    g.click.from = -1;
    g.click.there = now;
  }
  if (nav.settle && g.click.code) {
    if (g.click.there == Clock::time_point{}) g.click.there = now;
    if (now - g.click.there < milliseconds(nav.settle)) return;
  }
  if (g.click.code) apt.Press(ui, g.click.code);
  g.click.on = false;
}

void StepTab(Apt& apt, uint32_t ui, const bfbc2::pages::Place& place, Clock::time_point now) {
  if (now - g.tab_since > milliseconds(6000)) g.tab = -1;
  if (g.tab < 0 || now < g.tab_step) return;
  bfbc2::pages::Nav nav;
  (void)bfbc2::pages::Build(apt, place, nav);
  if (!nav.tabs) return;  // the next page is not there yet
  g.built = {};
  if (nav.tab == g.tab || g.tab >= nav.tabs) {
    g.tab = -1;
    return;
  }
  if (nav.tab_owner && nav.tab_name) {
    // Straight there: the page goes to the tab after the one whose number this is (tabs.nextPage, _root.curNav).
    apt.Set(nav.tab_owner, nav.tab_name, apt.Int((g.tab + nav.tabs - 1) % nav.tabs));
    apt.Press(ui, kRB);
    g.tab_step = now + milliseconds(900);
    return;
  }
  apt.Press(ui, g.tab > nav.tab ? kRB : kLB);
  g.tab_step = now + milliseconds(260);
}

// The page of a multiplayer level that loads (loading_mp). Its keys answer the question about a squad, and that enters
// the match as soon as the map is there. Here the answer is only chosen, Enter takes it along: true when the key is done.
bool LoadingKey(Apt& apt, uint32_t ui, bfbc2::UiBridge& bridge, uint32_t root, uint32_t code) {
  // The leaderboards: the game knows no friends, the list of ours does. Escape leaves a comparison, not the page.
  if (code == kStart && g.page_text.starts_with("page\t@VERTICAL_MULTIPLAYER\t@MENU_MP_LEADERBOARDS")) {
    PlaySound(apt, ui, bfbc2::kSoundSelect);
    bridge.compare_asked = true;
    return true;
  }
  // The page that makes an Onslaught match: ours has more to choose. This one is left first, the host page needs the menu.
  if (code == kStart && (g.page_text.starts_with("page\t@VERTICAL_COOP\t@MENU_COOP_PRIVATE") ||
                         g.page_text.starts_with("page\t@VERTICAL_COOP\t@MENU_COOP_PUBLIC"))) {
    PlaySound(apt, ui, bfbc2::kSoundSelect);
    bridge.onslaught_asked = true;
    bridge.back_sheet = bridge.page_sheet.version.load();
    apt.Press(ui, kB);
    return true;
  }
  if (code == kB && g.page_text.starts_with("page\t") && g.page_text.find("\t+/-:0.8:r") != std::string::npos) {
    apt.Press(ui, kA);
    return true;
  }
  if (g.level_page != "loading" || !apt.Defined(apt.Member(root, "jsquestion"))) return false;
  const bool asks = apt.Number(apt.Member(root, "showSquadQuestion"), 0) != 0 && !apt.Defined(apt.Member(root, "squadDecision"));
  if (code == kA) {
    if (apt.Number(apt.Member(root, "gameIsReady"), 0) == 0 || g.squad_sent) return true;
    g.squad_sent = true;
    PlaySound(apt, ui, bfbc2::kSoundSelect);
    apt.Press(ui, asks && !g.squad ? kB : kA);
    return true;
  }
  if (code == kB) return true;
  if (!asks || (code != kUp && code != kDown)) return false;
  // Between two rounds the other pages have lists to go through.
  if (g.page_text.find("\nchoice\t") == std::string::npos) return false;
  if (const int now = code == kUp ? 1 : 0; now != g.squad) {
    g.squad = now;
    PlaySound(apt, ui, bfbc2::kSoundMove);
  }
  return true;
}

// The stock deployment script ignores another Select while queued. Its
// own abort callback clears the timer, focus and pending spawn together.
bool CancelDeployment(Apt& apt, uint32_t common) {
  const auto owner = apt.Member(common, "dpadVObj");
  if (!apt.Defined(apt.Member(owner, "splist"))) return false;
  const auto wait = apt.Member(owner, "waitSpawn");
  if (!apt.Number(owner, "tryingToSpawn", 0) && !apt.Number(owner, "spawnOn100", 0) &&
      !(apt.Defined(wait) && Visible(apt, wait))) return false;
  apt.InvokeOn(owner, "abortAttempt", {});
  return true;
}

// Take a single snapshot for the PC player cards. Never retain Flash objects
// across frames or send guest pointers to the menu thread.
void ShowPlayers(Apt& apt, bfbc2::UiBridge& bridge, uint32_t common) {
  if (bridge.players_asked.load()) return;
  const auto mark = apt.Mark();
  const auto game = Extern(apt), owner = apt.Member(common, "dpadVObj");
  bridge.card_count = bridge.card_focus = 0;
  const bool tdm = apt.String(apt.Member(game, "gameModeID")) == "tdm";
  for (int side = 0; side < (tdm ? 1 : 2); ++side) {
    const auto scores = apt.Member(game, tdm ? "eorSquadPlayers" : side ? "enemyTeamScores" : "friendlyTeamScores");
    const auto list = apt.Member(owner, side ? "enemies_scoreBoardList" : "friends_scoreBoardList");
    const int selected = apt.Number(list, "_has_focus", 0) ? int(apt.Number(list, "_cur_sel", -1)) : -1;
    const int count = apt.Length(scores);
    for (int i = 0; i < count && bridge.card_count < int(bridge.cards.size()); ++i) {
      const auto row_mark = apt.Mark();
      const auto row = apt.At(scores, i);
      const auto name = apt.String(apt.At(row, 0));
      if (name.empty()) {
        apt.Release(row_mark);
        continue;
      }
      if (i == selected) bridge.card_focus = bridge.card_count;
      auto& card = bridge.cards[bridge.card_count++];
      CopyText(card.name, sizeof(card.name), name);
      const auto value = [&](int col) { return int(apt.Number(apt.At(row, col), -1)); };
      card.local = !tdm && value(7) == 1;
      card.squad = !tdm && value(6) == 1;
      card.enemy = side != 0;
      card.rank = bfbc2::progression::RankOfName(name);
      if (card.rank < 0) card.rank = value(tdm ? 4 : 3);
      card.score = value(tdm ? 1 : 2);
      const auto stats = bfbc2::progression::CombatOf(name, false);
      card.kills = tdm ? stats.kills : value(9);
      card.deaths = tdm ? stats.deaths : value(10);
      card.assists = stats.assists;
      apt.Release(row_mark);
    }
  }
  apt.Release(mark);
  bridge.players_asked = true;
}

bool SocialKey(Apt& apt, uint32_t common, uint32_t code) {
  if (code == kA) {
    const auto owner = apt.Member(common, "dpadVObj");
    const auto menu = apt.Member(owner, "squadMenu");
    if (apt.Defined(menu) && !apt.Number(owner, "navSquad", 0)) {
      const int at = int(apt.Number(menu, "_cur_sel", -1));
      if (at >= 0 && apt.String(apt.Member(apt.At(apt.Member(menu, "_entries"), at), "id")) == "invite") return true;
    }
  }
  constexpr uint32_t buttons[] = {0, kA, kB, kX, kY, kStart, kSelect, kRT, kLT, 0, 0, kLB, kRB};
  for (int i = 1; i < 13; ++i) {
    if (buttons[i] != code) continue;
    const auto action = apt.At(apt.Member(common, "actions"), i);
    if (!apt.Number(action, "isShown", 0) || !apt.Number(action, "isEnabled", 0)) return false;
    const auto label = apt.Caption(apt.Member(action, "textClip"));
    return label.find("GAMERCARD") != std::string::npos || label.find("GAMER_CARD") != std::string::npos;
  }
  return false;
}

// Store the selection directly. Sending the normal accept event also queues
// newspawn, which opens after exitPageMenu has already returned to play.
bool FinishPauseKit(Apt& apt, bfbc2::UiBridge& bridge, uint32_t root, uint32_t code) {
  if (!g.loadout_from_pause || (code != kA && code != kB && code != kStart)) return false;
  const auto movie = apt.Member(root, "mcMenu");
  const auto owner = apt.Path(root, {"menuCommon", "dpadVObj"});
  g.loadout_pending = g.loadout_from_pause = false;
  g.going = g.click.on = false;
  g.loadout_hidden = true;
  g.loadout_applied = code == kA;
  g.deploy_dismissed = false;
  g.loadout_hidden_until = Clock::now() + milliseconds(450);
  apt.Hide(movie, true);
  if (code == kA && apt.Length(apt.Member(owner, "slots")) > 2) {
    apt.InvokeOn(owner, "storeSelectionForKit", {});
  }
  if (code == kA) apt.InvokeOn(movie, "exitPageMenu", {});
  else apt.InvokeOn(movie, "gotoPageMenu", {apt.Make("start")});
  apt.Hide(movie, true);
  Publish(bridge.page_sheet, g.page_text, {});
  g.built = {};
  return true;
}

// A click on a page or question of ours.
void ClickPage(Apt& apt, uint32_t ui, bfbc2::UiBridge& bridge, const bfbc2::pages::Place& place, float x, float y,
               Clock::time_point now) {
  using bfbc2::UiAction;
  uint32_t action = 0;
  while (bridge.hits_lock.test_and_set(std::memory_order_acquire)) {}
  for (int i = bridge.hit_count - 1; i >= 0 && !action; --i) {
    const auto& hit = bridge.hits[size_t(i)];
    if (x >= hit.x && x < hit.x + hit.w && y >= hit.y && y < hit.y + hit.h) action = hit.action;
  }
  bridge.hits_lock.clear(std::memory_order_release);
  const auto kind = static_cast<UiAction>(action >> 28);
  const int a = int(action >> 16 & 0xFFF), b = int(action & 0xFFFF);
  g.built = {};
  switch (kind) {
    case UiAction::kPrompt:
      if (bridge.dialog_sheet.version.load()) Answer(apt, ui, uint32_t(b));
      else if (FinishPauseKit(apt, bridge, place.root, uint32_t(b))) return;
      else if (place.in_level && (b == kPlayers || (b <= kRB && SocialKey(apt, place.common, b)))) ShowPlayers(apt, bridge, place.common);
      else if (b == kAdmin && place.in_level) {
        if (bridge.is_host.load()) {
          bridge.admin_asked = true;
          ShowPlayers(apt, bridge, place.common);
        }
      } else if (b == kRemoveMate && place.in_level) {
        bfbc2::pages::Nav nav;
        if (!bfbc2::pages::Build(apt, place, nav).empty() && !nav.remove_mate.empty() && nav.remove_mate == g.remove_mate)
          bfbc2::RemoveHostedMate(nav.remove_mate);
      } else if (b == kCancelDeploy) CancelDeployment(apt, place.common);
      else if (b == kSwapTeam) {
        const auto owner = apt.Member(place.common, "dpadVObj");
        if (!apt.Defined(apt.Member(owner, "splist"))) return;
        const auto game = Extern(apt);
        const int team = int(apt.Number(apt.At(apt.Member(game, "myTeam"), 0), 0));
        const auto mode = apt.String(apt.Member(game, "gameModeID"));
        if ((team == 1 || team == 2) && (mode == "goldrush" || mode == "squadrush" || mode == "conquest")) {
          bfbc2::hud::ExpectTeam(3 - team);
          apt.Invoke(ui, "_root.fscommandProxy", {"selectTeam", team == 1 ? "2" : "1"});
        }
      } else if (b == int(bfbc2::apt::kMatchMenu)) apt.InvokeOn(apt.Member(place.root, "mcMenu"), "gotoPageMenu", {apt.Make("start")});
      else if (b == int(bfbc2::apt::kOptionsPage)) bridge.options_asked = true;
      else if (!LoadingKey(apt, ui, bridge, place.root, uint32_t(b))) {
        if (b == int(kB) && !place.in_level) bridge.back_sheet = bridge.page_sheet.version.load();
        apt.Press(ui, uint32_t(b));
      }
      break;
    case UiAction::kTab:
      g.tab = b;
      g.tab_since = g.tab_step = now;
      break;
    case UiAction::kRow:
    case UiAction::kLess:
    case UiAction::kMore: {
      bfbc2::pages::Nav nav;
      if (bfbc2::pages::Build(apt, place, nav).empty() || a >= int(nav.lists.size())) return;
      const auto& list = nav.lists[size_t(a)];
      if (place.in_level && a == 0 && b == nav.players_row) {
        ShowPlayers(apt, bridge, place.common);
        return;
      }
      if (b < int(list.off.size()) && list.off[size_t(b)]) return;
      const bool chosen = nav.focus == a && list.selected == b;
      if (place.in_level && chosen && kind == UiAction::kRow && SocialKey(apt, place.common, kA)) {
        ShowPlayers(apt, bridge, place.common);
        return;
      }
      if (nav.slots && kind == UiAction::kRow) {
        // The kit page: what its own steps do (prevSlot, nextWpn), for any distance at once. The chosen one stays
        // chosen: the loadout is taken with its own button.
        if (chosen) return;
        const uint32_t slot = apt.At(apt.Member(nav.slots, "slots"), a);
        if (!apt.Defined(slot)) return;
        if (nav.focus != a) {
          apt.Set(nav.slots, "curSlot", apt.Int(a));
          apt.InvokeOn(nav.slots, "onSlotChanged", {});
        }
        if (list.selected != b) {
          if (a == 0) apt.InvokeOn(nav.slots, "storeSelectionForKit", {});
          apt.InvokeOn(slot, "selectItem", {apt.Int(b)});
          if (a == 0) {
            apt.InvokeOn(nav.slots, "onKitChange", {});
          } else {
            apt.InvokeOn(nav.slots, "storeSelectionForKit", {});
            apt.InvokeOn(nav.slots, "onSlotChanged", {});
          }
        }
        apt.InvokeOn(nav.slots, "showArrows", {});
        PlaySound(apt, ui, bfbc2::kSoundMove);
        g.click.on = false;
        return;
      }
      g.click = {true, a, b, kind == UiAction::kLess ? uint32_t(kLeft) : kind == UiAction::kMore ? uint32_t(kRight)
                             : list.enters || chosen ? uint32_t(kA) : 0u, now, now, {}, -1};
      break;
    }
    case UiAction::kTile: {
      bfbc2::pages::Nav nav;
      if (bfbc2::pages::Build(apt, place, nav).empty() || !nav.grid) return;
      const int column = b % 64, row = b / 64;
      if (int(apt.Number(nav.grid, "curX", -1)) == column && int(apt.Number(nav.grid, "curY", -1)) == row) {
        apt.Press(ui, kA);
        return;
      }
      // The place as the grid's own numbers: the tile's, or its data's (the collectables).
      const uint32_t cell = apt.At(apt.At(apt.Member(nav.grid, "gridData"), row), column);
      const uint32_t clip = apt.At(cell, 0), data = apt.At(cell, 1);
      uint32_t gx = apt.Member(clip, "myX"), gy = apt.Member(clip, "myY");
      if (!apt.Defined(gx)) gx = apt.At(data, 3), gy = apt.At(data, 4);
      if (int(apt.Number(gx, -1)) == column && int(apt.Number(gy, -1)) == row) {
        apt.InvokeOn(nav.grid, "moveCursor", {gx, gy});
        PlaySound(apt, ui, bfbc2::kSoundMove);
      }
      break;
    }
    default: break;
  }
}

// Gives the game a clan tag, as its own page does with what was typed (sub_82D733E0): two messages, one for the
// servers and one for the profile. False while the game is not signed in for online games: it takes none then.
bool SendClanTag(PPCContext& ctx, uint8_t* base, const std::string& tag) {
  const auto word = [base](uint32_t at) {
    const uint8_t* p = base + at;
    return at ? uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | uint32_t(p[3]) : 0;
  };
  const auto call = [&](PPCFunc& function, uint32_t a, uint32_t b, uint32_t c) {
    PPCContext own = ctx;
    own.r3.u64 = a;
    own.r4.u64 = b;
    own.r5.u64 = c;
    own.f1.f64 = 0;
    function(own, base);
    return own.r3.u32;
  };
  const uint32_t online = call(sub_82CED8F0, 0, 0, 0);
  if (!online || !word(online + 0x54)) return false;
  const uint32_t queue = word(online + 0x18), table = word(queue), slot = word(table ? table + 0x24 : 0);
  PPCFunc* post = slot >= 0x82000000 && slot < 0x84000000 ? rex::ppc::ResolveFunction(slot) : nullptr;
  static uint32_t place = 0;
  if (!place) {
    if (auto* memory = REX_GUEST_MEMORY()) {
      if (auto made = memory->Allocate(4096, 4096, rex::kernel::GuestProtect::kReadWrite, rex::kernel::GuestHeap::kSystem)) place = *made;
    }
  }
  if (!post || !place || tag.size() > 8) return false;
  // The game's strings: begin, end, end of the room; the letters behind them.
  const auto text = [&](uint32_t at, std::string_view letters) {
    const uint32_t begin = at + 16, words[] = {begin, begin + uint32_t(letters.size()), begin + uint32_t(letters.size()) + 1};
    for (uint32_t i = 0; i < 3; ++i) {
      for (uint32_t k = 0; k < 4; ++k) base[at + 4 * i + k] = uint8_t(words[i] >> (24 - 8 * k));
    }
    std::memcpy(base + begin, letters.data(), letters.size());
    base[begin + letters.size()] = 0;
    return at;
  };
  constexpr uint32_t kProfileMessage = 0x25;
  const uint32_t value = text(place, tag), name = text(place + 64, "ClanTag");
  if (const uint32_t message = call(sub_82D70C40, value, 0, 0)) call(*post, queue, kProfileMessage, message);
  if (const uint32_t message = call(sub_82D70AD8, name, value, 0)) call(*post, queue, kProfileMessage, message);
  REXLOG_INFO("[GameUI] the clan tag was given to the game ({} letters)", tag.size());
  return true;
}

void Frame(PPCContext& ctx, uint8_t* base, uint32_t ui) {
  bfbc2::UiBridge* bridge = Bridge();
  auto* in = REX_INPUT();
  if (!bridge || !in) return;
  const auto now = Clock::now();
  bridge->updates.fetch_add(1, std::memory_order_relaxed);
  const bool screen = bridge->screen_open.load();

  // In a level the in-game menu is seen soon enough to be hidden before it has faded in.
  const bool in_level = bfbc2::ReadSetting<int32_t>("bfbc2.client_phase", 0) == 2;
  // While it loads and just after, too: its first page must not be drawn once before it is seen.
  bool poll = g.covered || (in_level && (!bridge->level_there.load() || now - g.entered < milliseconds(8000))) ||
              now - g.polled >= milliseconds(in_level ? 12 : 50);
  const bool work = bridge->form_press.load() || bridge->typed_version.load() != g.typed || bridge->browse_join.load() || bridge->browse_back.load() || bridge->browse_refresh.load() || g.browser || bridge->pause_back.load() || bridge->pause_choose.load() || bridge->loadout_asked.load() || bridge->sound.load() || bridge->leave.load() || g.frames_to_leave || screen != g.screen_was_open ||
                    std::ranges::any_of(bridge->options, [](const auto& o) { return o.changed.load(); });
  if (!poll && !work && !g.active) return;

  Apt apt(ctx, base, ui);
  if (!apt.root()) return;

  if (work) {
    if (const int sound = bridge->sound.exchange(0)) PlaySound(apt, ui, sound);
    if (screen && !g.screen_was_open) ReadOptions(apt, *bridge);
    WriteOptions(apt, ui, *bridge);
    if (!screen && g.screen_was_open) {
      // Saved here, so that the game's page has nothing to ask about on its way out.
      if (apt.Number(apt.Member(Extern(apt), "canSave"), 0) != 0) {
        apt.Invoke(ui, "_root.fscommandProxy", {"saveSettings", " "});
      }
    }
    if (screen != g.screen_was_open) g.seed = true;
    g.screen_was_open = screen;
    if (bridge->leave.exchange(false) && g.page) {
      g.frames_to_leave = 6;
    } else if (g.frames_to_leave && --g.frames_to_leave == 0) {
      apt.Press(ui, kB);
      g.leave_again = 5;
      g.leave_at = now;
    }
  }

  const uint32_t root = apt.Variable("_root");
  const uint32_t common = apt.Member(root, "menuCommon");
  if (!in_level) g.loadout_applied = g.loadout_hidden = g.loadout_pending = g.loadout_from_pause = false;
  if (bridge->loadout_asked.exchange(false) && in_level) {
    const uint32_t movie = apt.Member(root, "mcMenu");
    if (apt.Defined(movie)) {
      apt.InvokeOn(movie, "gotoPageMenu", {apt.Make("spawn")});
      g.loadout_applied = false;
      g.loadout_pending = g.loadout_hidden = true;
      g.loadout_since = now;
      apt.Hide(movie, true);
      g.built = {};
      poll = true;
      REXLOG_INFO("[GameUI] the loadout page was asked for while alive");
    }
  }
  bfbc2::pages::Place place{root, common, 0, in_level, {}};
  place.pause_loadout = g.loadout_from_pause;
  place.tab_goal = g.tab;
  if (bridge->browse_back.exchange(false)) {
    // Also while it still opens: A is not pressed again then.
    if (g.going || !g.browser) bridge->choice_dropped = true;
    g.going = g.click.on = false;
    if (CloseBrowser(apt, common, in_level)) poll = true;  // the menu behind it is told in the same step
  }
  if (poll) {
    g.polled = now;
    const uint32_t menu = apt.Member(common, "currentMenu");
    const int type = apt.Defined(menu) ? apt.TypeOf(menu) : -1;
    bool up = type == kTypeString || type == kTypeArray;
    bool start = false, movie_open = false;
    place.menu = menu;
    place.in_level = in_level;
    const bool level_there = apt.Defined(apt.Member(root, "mcMenu"));
    const bool loading = in_level && !level_there &&
                         (apt.Defined(apt.Member(root, "jsquestion")) || apt.Defined(apt.Member(root, "levelInfo")));
    if (in_level && level_there && !bridge->level_there.load()) g.entered = now;
    bridge->level_there = in_level && level_there;
    if (!in_level || !level_there) {
      bridge->big_map = false;
      g.bigmap_seen = bfbc2::g_bigmap_presses.load(std::memory_order_relaxed);
    }
    if (bridge->request_players.exchange(false) && in_level && level_there && !bridge->campaign.load())
      ShowPlayers(apt, *bridge, common);
    // A server that does not let the player in often says nothing at all: the game then waits in front of its own menu,
    // which hears no key. After a while, or with Escape, it is left the way that the in-game menu's Quit does it.
    const bool waits = in_level && !level_there && !loading;
    bridge->level_known = in_level && !waits;
    if (!waits) {
      g.waits = now;
      bridge->give_up = false;
    } else {
      const bool joins = bridge->joining.load();
      if (bridge->give_up.exchange(false) || ((joins || bridge->online_page.load()) && now - g.waits > std::chrono::seconds(joins ? 20 : 45))) {
        g.waits = now - std::chrono::seconds(joins ? 10 : 35);  // once more after ten seconds
        REXLOG_WARN("[GameUI] the server did not answer: back to the menu");
        apt.Invoke(ui, "_root.fscommandProxy", {"doExitLevel", " "});
      }
    }
    if (!in_level && bridge->main_menu.load() && bridge->loading_level[0]) {
      while (bridge->loading_lock.test_and_set(std::memory_order_acquire)) {}
      bridge->loading_level[0] = 0;
      bridge->loading_lock.clear(std::memory_order_release);
    }
    if (level_there) {
      // In a level the page's own word: menuCommon may keep its last menu after a spawn. The movie's functions keep it
      // in _root.
      const uint32_t menu_page = apt.Member(root, "_page_menu"), hud_page = apt.Member(root, "_page_hud");
      const bool menu_up = apt.Defined(menu_page) && apt.TypeOf(menu_page) == kTypeString;
      movie_open = menu_up;
      const bool hud_up = apt.Defined(hud_page) && apt.TypeOf(hud_page) == kTypeString;
      place.level_page = menu_up || hud_up ? apt.String(menu_up ? menu_page : hud_page) : std::string();
      // The movie can still advertise the old deployment page after it
      // has released input. Never publish that page for a living player
      // closing the pause editor. A death always owns its real deploy UI.
      if (g.loadout_applied) {
        const auto state = apt.String(apt.Member(root, "layerState"));
        if (state == "killed" || state == "victory" || now > g.loadout_hidden_until + milliseconds(1000) ||
            (menu_up && place.level_page != "spawn" && place.level_page != "newspawn")) {
          g.loadout_applied = false;
        } else if (place.level_page == "newspawn" || place.level_page == "spawn") {
          if (menu_up && place.level_page == "newspawn" && !g.deploy_dismissed) {
            g.deploy_dismissed = true;
            apt.InvokeOn(apt.Member(root, "mcMenu"), "exitPageMenu", {});
          }
          place.level_page.clear();
          up = false;
          movie_open = false;
        }
      }
      // The big map key opens and closes the full map while the match is played.
      const uint32_t big_presses = bfbc2::g_bigmap_presses.load(std::memory_order_relaxed);
      const uint32_t game = Extern(apt);
      const bool over = apt.Number(apt.Member(game, "hudState"), -1) ==
                        apt.Number(apt.Member(root, "HUD_STATE_VICTORY_SCREEN"), -2);
      if (big_presses != g.bigmap_seen) {
        g.bigmap_seen = big_presses;
        if (!menu_up && !over && !start && place.level_page != "lightboard" && !g.active &&
            apt.Number(apt.Member(game, "singleplayer"), 0) == 0)
          bridge->big_map = !bridge->big_map.load(std::memory_order_relaxed);
      }
      if (menu_up || over || start || g.active || place.level_page == "lightboard") bridge->big_map = false;
      // The scoreboard's key: the pad's button for it reaches the game's movies only while they have the keyboard.
      const bool score = Clock::now().time_since_epoch().count() - bfbc2::g_score_key.load(std::memory_order_relaxed) <
                         std::chrono::duration_cast<Clock::duration>(milliseconds(150)).count();
      if (score != g.score) {
        const uint32_t movie = apt.Member(root, "mcMenu"), game = Extern(apt);
        const bool over = apt.Number(apt.Member(game, "hudState"), -1) == apt.Number(apt.Member(root, "HUD_STATE_VICTORY_SCREEN"), -2);
        if (score && !menu_up && !over && apt.Number(apt.Member(game, "singleplayer"), 0) == 0) {
          // The game's own scoreboard is not seen: it would stand there until ours is read from it.
          apt.Hide(movie, true);
          g.score_hidden = true;
          apt.InvokeOn(movie, "gotoPageMenu", {apt.Make("lightboard")});
        } else if (!score && place.level_page == "lightboard") {
          apt.InvokeOn(movie, "exitPageMenu", {});
        }
        g.score = score;
        g.score_at = now;
        g.built = {};
      }
      if (g.score_hidden) {
        // Until its page is gone again, with the frames that it takes to fade out.
        const bool gone = !score && place.level_page != "lightboard" && now - g.score_at > milliseconds(250);
        apt.Hide(apt.Member(root, "mcMenu"), !gone);
        g.score_hidden = !gone;
      }
      // The scores while their key is held: the soldier keeps the keys.
      up = up && (menu_up || hud_up) && place.level_page != "lightboard";
      start = in_level && place.level_page == "start";
      if (start && bfbc2::pages::BrowserUp(apt, true)) {
        start = false;
        place.browser = true;
      }
    } else if (loading) {
      place.level_page = "loading";
      if (g.level_page != "loading") g.squad = 1, g.squad_sent = false;
      place.squad = g.squad;
      // The match is about to be entered by itself: with the answer that is chosen.
      const double left = apt.Number(apt.Member(Extern(apt), "autoJoinTimer"), 0);
      if (g.level_page == "loading" && !g.squad_sent && left > 0 && left <= 1 && apt.Number(apt.Member(root, "showSquadQuestion"), 0) != 0) {
        LoadingKey(apt, ui, *bridge, root, kA);
      }
    }
    // Any dialog, also one without buttons ("please wait").
    uint32_t dice = apt.Variable("dice");
    if (!apt.Defined(dice)) dice = apt.Member(apt.Variable("_global"), "dice");
    const bool dialog = apt.Length(apt.Path(dice, {"Dialog", "dialogClip", "_dlg_screen"})) > 0;
    const uint32_t owner = apt.Member(common, "dpadVObj");
    const bool main_name = type == kTypeString && apt.String(menu).empty();
    const uint32_t main = up && main_name ? MainOf(apt, owner) : 0;
    if (main && !in_level) place.browser = bfbc2::pages::BrowserUp(apt, false);
    if (!in_level) {
      const std::string page = apt.String(apt.Member(root, "currentPage"));
      bridge->online_page = page.starts_with("mp-") || page.starts_with("coop-");
    }
    // A connection that failed can leave the main menu there without its keys: nothing in it hears anything and ours
    // does not find it. It is given them again, as its own script does when it opens.
    if (main || in_level || level_there || dialog || !g.page_text.empty() || g.page) {
      g.lost = now;
    } else if (now - g.lost > milliseconds(1200)) {
      g.lost = now;
      const uint32_t stage = apt.Member(root, "menuMC");
      if (apt.Defined(stage) && MainOf(apt, stage)) {
        apt.InvokeOn(stage, "defaultAllMapping", {});
        static int told = 0;
        if (told++ < 20) REXLOG_WARN("[GameUI] the main menu was there without its keys; it has them again");
      }
    }
    const bool main_up = main != 0 && !place.browser;
    if (!main_up) bridge->main_menu = 0;
    else if (!bridge->main_menu.load() && ReadEntries(apt, *bridge, main)) bridge->main_menu = 1;
    if (main_up) {
      uint32_t tag = 0;
      const std::string text = apt.String(apt.Member(Extern(apt), "clanTag"));
      for (size_t i = 0; i < text.size() && i < 4; ++i) tag |= uint32_t(uint8_t(text[i])) << (8 * i);
      bridge->clan_now = tag;
      if (const uint32_t want = bridge->clan_want.load(); want != bfbc2::UiBridge::kNoTag) {
        std::string letters;
        for (uint32_t left = want; left; left >>= 8) letters += char(left & 0xFF);
        if (SendClanTag(ctx, base, letters)) bridge->clan_want = bfbc2::UiBridge::kNoTag;
      }
    }
    // The music and the skin go with the heading that is chosen in ours. The same again does nothing.
    if (const int mod = bridge->menu_mod.load(); main_up && mod && now - g.mod_at > milliseconds(400) &&
        (apt.String(apt.Member(Extern(apt), "mod")) == "VIETNAM") != (mod == 2)) {
      g.mod_at = now;
      apt.Invoke(ui, "_root.fscommandProxy", {"changeMod", mod == 2 ? "VIETNAM" : "BC2"});
    }
    if (place.level_page != g.level_page) {
      // A page that has just come up has nothing to read yet: the game's own stays hidden until ours is there.
      g.known_at = g.unknown_since = now;
    }
    g.level_page = place.level_page;
    const bool kit_page = place.level_page == "spawn";
    if (g.loadout_pending && kit_page) {
      g.loadout_pending = false;
      g.loadout_from_pause = true;
    }
    if (g.loadout_pending && now - g.loadout_since > milliseconds(1500)) g.loadout_pending = false;
    if (g.loadout_from_pause && !kit_page) {
      g.loadout_from_pause = false;
      g.loadout_hidden_until = now + milliseconds(450);
    }
    place.pause_loadout = g.loadout_from_pause;
    if (place.pause_loadout) up = true;
    g.browser = place.browser;
    bridge->browser_up = place.browser;
    if (place.browser) ReadServers(apt, *bridge);
    // The question on top and the page under it, for the PC ones.
    bool raw = false;
    std::string question = dialog ? bfbc2::pages::Dialog(apt, raw) : std::string();
    // While a level loads its page stands alone, without "Starting the game, please wait" over it.
    if (in_level && !level_there && question.starts_with("dialog") && question.find("\nbutton\t") == std::string::npos) question.clear();
    // It has no friends to compare with: it is told that this is fine, and the page of ours opens.
    static bool compared = false;
    if (question.find("DIALOG_NO_FRIENDS_RANKED") != std::string::npos) {
      question.clear();
      if (!std::exchange(compared, true)) {
        bridge->compare_asked = true;
        Answer(apt, ui, kA);
      }
    } else if (!dialog) {
      compared = false;
    }
    if (question != g.dialog_text) {
      Publish(bridge->dialog_sheet, g.dialog_text, std::move(question));
      const std::vector<uint32_t> codes = DialogCodes();
      const auto accept = std::ranges::find(codes, uint32_t(kA));
      bridge->dialog_focus = accept == codes.end() ? 0 : int(accept - codes.begin());
    }
    bridge->raw = raw;
    // Ours is there for it: the game's own box and its dark plate are not drawn, from the first one on.
    if (!raw) apt.Hide(apt.Path(dice, {"Dialog", "dialogClip"}), true);
    const int options_page = up ? OptionsPage(apt, menu) : 0;
    if (now - g.built >= milliseconds(100)) {
      g.built = now;
      std::string text;
      if (place.browser) {
        // The program's own page is there (bfbc2_server_page.cpp).
      } else if (in_level ? !place.level_page.empty() && !start && !options_page : up && !main_up && !options_page) {
        bfbc2::pages::Nav nav;
        text = bfbc2::pages::Build(apt, place, nav);
        g.remove_mate = nav.remove_mate;
        if (!nav.players.empty() && nav.players != g.players) {
          g.players = nav.players;
          while (bridge->match_lock.test_and_set(std::memory_order_acquire)) {}
          CopyText(bridge->match_players, sizeof(bridge->match_players), g.players);
          bridge->match_lock.clear(std::memory_order_release);
          bridge->match_version.fetch_add(1);
        }
        if (nav.every_frame) g.built = now - milliseconds(84);  // its text moves 30 times a second
        if (text.empty() && !raw) NotKnown(apt, place, up, now);
      }
      Publish(bridge->page_sheet, g.page_text, std::move(text));
    }
    bfbc2::hud::PollSight(apt, *bridge, root, in_level && level_there);
    if (now - g.hud_at >= milliseconds(33)) {
      g.hud_at = now;
      bfbc2::hud::Poll(apt, *bridge, root, in_level && level_there);
      bfbc2::g_weapon_slot = in_level && level_there && !g.active ? int(apt.Number(Extern(apt), "sw", -1)) : -1;
    }
    PausePoll(apt, *bridge, root, common, start, up, in_level && level_there && !place.level_page.empty(), now);
    // The fade handler may restore alpha during close. Keep the legacy
    // clip hidden until a subsequent menu owns it, even over a live HUD.
    if (g.loadout_hidden && level_there &&
        (movie_open || now < g.loadout_hidden_until || g.loadout_pending)) {
      g.loadout_hidden = g.loadout_pending || g.loadout_from_pause ||
                         !movie_open || now < g.loadout_hidden_until;
      apt.Hide(apt.Member(root, "mcMenu"), g.loadout_hidden || g.score_hidden);
    }
    if (!up) {
      Page asked;
      up = ReadDialog(apt, asked);
    }
    const int options = up ? OptionsPage(apt, menu) : 0;
    if (options != g.page) {
      g.page = options;
      bridge->page = options;
    }
    if (!g.page) {
      g.leave_again = 0;
    } else if (g.leave_again && !dialog && now - g.leave_at > milliseconds(400)) {
      --g.leave_again;
      g.leave_at = now;
      apt.Press(ui, kB);
    }
    if (up) {
      g.closed = now;
      Activate(true);
    } else if (g.active && (now - g.closed > milliseconds(1500) || !AnyHeld(*in))) {
      // A key that closed the menu is let go before the soldier hears the keyboard again.
      Activate(false);
    }
    bridge->menu = g.active;
    bridge->quick_board = in_level && g.score && g.level_page == "lightboard" && !g.active &&
                          !dialog && !screen && !raw && !bridge->covered.load();
    if (!bridge->quick_board) {
      bridge->score_mouse = false;
      bridge->score_wheel = 0;
    }
    bfbc2::g_game_menu.store(g.active, std::memory_order_release);
    bfbc2::SetMenuKeys(g.active);
    if (!g.active) Hover(*bridge, nullptr);
  }
  if (const int chosen = bridge->choose.exchange(0); chosen) {
    g.goal = {Target::kRow, {}, 0, (chosen >> 8) - 1, chosen & 0xFF};
    g.going = g.enter = true;
    g.pressed = 0;
    g.goal_since = now;
    g.step_at = now;
    g.used = now;
  }
  if (g.browser) {
    if (bridge->browse_refresh.exchange(false)) AskServers(apt);
    if (const int join = bridge->browse_join.exchange(0); join > 0 && join <= int(apt.Word(kPsrCount))) {
      // Its page from this server on: the server is the first of the four, under the row that leads back.
      apt.Put(kPsrFirst, uint32_t(join - 1));
      g.click = {true, 0, 1, uint32_t(kA), now, now, {}, -1};
    }
    if (g.click.on) {
      place.menu = apt.Member(common, "currentMenu");
      place.level_page = g.level_page;
      place.browser = true;
      place.in_level = in_level;
      StepClick(apt, ui, place, now);
    }
  } else {
    bridge->browse_join = 0;
    bridge->browse_refresh = false;
  }
  if (FormUp()) StepForm(apt, ui, *bridge);
  else bridge->form_press = 0, g.typed = bridge->typed_version.load();
  const int row = bridge->pause_choose.exchange(0);
  if ((bridge->pause_back.exchange(false) || row == 1) && g.covered) {
    // Back to the game: the page's own way out, and the page is gone in the same step.
    const uint32_t owner = apt.Member(common, "dpadVObj");
    if (apt.Defined(owner)) {
      apt.InvokeOn(owner, apt.Defined(apt.Member(owner, "spmenu")) ? "buttonright" : "closeMenu", {});
      if (!apt.Defined(apt.Member(root, "_page_menu"))) {
        Uncover(apt, root);
        g.covered = false;
        bridge->pause = false;
      }
    }
  } else if (row == kPauseBrowser && g.covered) {
    apt.Press(ui, kY);
  } else if (row > 1 && g.covered) {
    // As the page does it for the A button, without the way through the keys (see Answer).
    const uint32_t owner = apt.Member(common, "dpadVObj");
    // The campaign's page has a clip named menu_main as well, without entries: its menu is spmenu (as ReadPause has it).
    uint32_t menu = apt.Member(owner, "spmenu");
    if (apt.Length(apt.Member(menu, "_entries")) < 1) menu = apt.Member(owner, "menu_main");
    if (row <= apt.Length(apt.Member(menu, "_entries"))) {
      apt.InvokeOn(menu, "selectItem", {apt.Int(row - 1)});
      apt.InvokeOn(common, "buttondown", {});
      REXLOG_INFO("[GameUI] the in-game menu's row {} was chosen", row - 1);
    }
  }
  const bool covered = bridge->covered.load();
  // Ours are drawn over the game's page: then a click means what is drawn.
  const bool ours = bridge->page_sheet.version.load() || bridge->dialog_sheet.version.load();
  const bool hidden = bridge->hidden.load() && !ours;
  const auto leaves = [&] {
    if (!in_level && !bridge->dialog_sheet.version.load()) bridge->back_sheet = bridge->page_sheet.version.load();
  };
  if (!g.active || screen || covered) {
    if (!g.browser) g.click.on = false;  // the join of a server goes on
    g.tab = -1;
    bridge->pointer_x = bridge->pointer_y = -1;
    g.moved = false;
    if (screen || covered) {
      Hover(*bridge, nullptr);
      g.seed = true;
      (void)in->TakeWheel();
    }
    // What the PC menu chose is still carried out.
    if (covered && !screen && g.going && now >= g.step_at) {
      Page page;
      ReadPage(apt, page, common);
      Go(apt, ui, page, now);
    }
    return;
  }

  // The pointer on the stage: 16:9 in the middle of the window.
  const rex::PointerState pointer = in->GetPointer();
  bool over = false;
  if (pointer.has_position && (pointer.x != g.raw_x || pointer.y != g.raw_y)) {
    g.raw_x = pointer.x;
    g.raw_y = pointer.y;
    g.moved = true;
  }
  // Until it moves here it is where the program's own menus saw it last: the page may have opened under it.
  const float mouse_x = bridge->mouse_x.load(), mouse_y = bridge->mouse_y.load();
  const bool from_menus = !g.moved && mouse_x >= 0 && mouse_y >= 0;
  if (from_menus || (pointer.has_position && pointer.window_width > 16 && pointer.window_height > 16)) {
    const float s = std::max(0.01f, std::min(pointer.window_width / 1280.0f, pointer.window_height / 720.0f));
    const float x = from_menus ? mouse_x : (pointer.x - (pointer.window_width - 1280.0f * s) * 0.5f) / s;
    const float y = from_menus ? mouse_y : (pointer.y - (pointer.window_height - 720.0f * s) * 0.5f) / s;
    over = x >= 0 && y >= 0 && x < 1280 && y < 720;
    g.x = x;
    g.y = y;
    bridge->pointer_x = x;
    bridge->pointer_y = y;
  }

  const bool left = in->IsButtonDown(rex::MouseButton::kLeft), right = in->IsButtonDown(rex::MouseButton::kRight);
  const int wheel = std::clamp(int(in->TakeWheel()), -5, 5);
  std::array<bool, kKeyCount> held{};
  for (size_t i = 0; i < kKeyCount; ++i) {
    for (rex::VirtualKey key : kKeys[i].keys) held[i] = held[i] || (key != kNoKey && in->IsKeyDown(key));
    for (rex::VirtualKey key : RowKeys(i)) held[i] = held[i] || in->IsKeyDown(key);
  }
  if (g.seed) {
    // What is down when the menu opens belongs to what opened it.
    g.seed = false;
    g.held = held;
    g.left = left;
    g.right = right;
    g.repeat.fill(now + std::chrono::hours(1));
    return;
  }

  const bool clicked = left && !g.left && over, back = right && !g.right && over;
  const bool look = clicked || g.going || now - g.looked >= milliseconds(60);
  Page page;
  if (ours || hidden) {
    Hover(*bridge, nullptr);
  } else if (look) {
    g.looked = now;
    ReadPage(apt, page, common);
    const Target* target = over ? Under(page, g.x, g.y) : nullptr;
    Hover(*bridge, target ? &target->rect : nullptr);
  }

  for (size_t i = 0; i < kKeyCount; ++i) {
    bool press = held[i] && !g.held[i];
    if (press) g.repeat[i] = now + milliseconds(420);
    else if (held[i] && kKeys[i].repeats && now >= g.repeat[i]) {
      press = true;
      g.repeat[i] = now + milliseconds(110);
    }
    if (!press || FormUp()) continue;
    g.used = now;
    g.going = g.click.on = false;
    g.built = {};
    uint32_t code = kKeys[i].code;
    if (bridge->dialog_sheet.version.load()) {
      DialogKey(apt, ui, *bridge, code);
      continue;
    }
    if (FinishPauseKit(apt, *bridge, root, code)) {
      g.held = held;
      return;
    }
    if (LoadingKey(apt, ui, *bridge, root, code)) continue;
    if (hidden && code != kB) continue;
    if (ours && in_level && SocialKey(apt, common, code)) {
      ShowPlayers(apt, *bridge, common);
      continue;
    }
    if (code == kA) {
      if (ours && in_level && g.level_page == "newspawn" && CancelDeployment(apt, common)) continue;
      // A page that only shows Start takes it for Enter.
      Page prompts;
      if (!look || ours) ReadPage(apt, prompts, common);
      const Page& seen = look && !ours ? page : prompts;
      if (seen.start && !seen.accept) code = kStart;
    }
    if (code == kB) leaves();
    if (code == kStart && in_level && (g.level_page == "spawn" || g.level_page == "newspawn")) {
      g.loadout_pending = g.loadout_from_pause = false;
      apt.InvokeOn(apt.Member(root, "mcMenu"), "gotoPageMenu", {apt.Make("start")});
      continue;
    }
    apt.Press(ui, code);
  }
  g.held = held;
  if (wheel && !FormUp() && !hidden && !bridge->dialog_sheet.version.load()) {
    g.used = now;
    g.going = false;
    g.click.on = false;
    g.built = {};
    for (int i = 0; i < std::abs(wheel); ++i) apt.Press(ui, wheel > 0 ? kUp : kDown);
  }
  if (back && !FormUp()) {
    g.used = now;
    g.going = g.click.on = false;
    g.built = {};
    if (bridge->dialog_sheet.version.load()) DialogKey(apt, ui, *bridge, kB);
    else if (FinishPauseKit(apt, *bridge, root, kB)) return;
    else if (!LoadingKey(apt, ui, *bridge, root, kB)) leaves(), apt.Press(ui, kB);
  }
  if (clicked && !FormUp() && !hidden) {
    g.used = now;
    place.menu = apt.Member(common, "currentMenu");
    place.level_page = g.level_page;
    place.browser = g.browser;
    if (ours) ClickPage(apt, ui, *bridge, place, g.x, g.y, now);
    else Click(apt, ui, page, g.x, g.y, now);
  }
  if (g.click.on || g.tab >= 0) {
    place.menu = apt.Member(common, "currentMenu");
    place.level_page = g.level_page;
    place.browser = g.browser;
    if (bridge->dialog_sheet.version.load()) {
      g.click.on = false;
      g.tab = -1;
    }
    StepClick(apt, ui, place, now);
    StepTab(apt, ui, place, now);
  }
  if (g.going && look) Go(apt, ui, page, now);
  g.left = left;
  g.right = right;
}

}  // namespace

// Whether a clan tag can be used: only letters and digits. The game also asks the console's word list
// (XStringVerify) and reads its answer without looking whether there is one: there is none here, and it crashed.
REX_HOOK_RAW(sub_82D68328) {
  const auto word = [base](uint32_t at) {
    const uint8_t* p = base + at;
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | uint32_t(p[3]);
  };
  const uint32_t from = ctx.r4.u32 ? word(ctx.r4.u32) : 0, to = ctx.r4.u32 ? word(ctx.r4.u32 + 4) : 0;
  bool good = to >= from && to - from < 64;
  for (uint32_t at = from; good && at != to; ++at) good = std::isalnum(static_cast<unsigned char>(base[at])) != 0;
  ctx.r3.u64 = good ? 1 : 0;
}

// The UI's update, once a frame on the game's thread: in the main menu, while a level loads and in a level.
REX_EXTERN(__imp__sub_82E98258);
REX_HOOK_RAW(sub_82E98258) {
  const uint32_t ui = ctx.r3.u32;
  __imp__sub_82E98258(ctx, base);
  const uint8_t* at = base + kUi;
  if (ui && ui == (uint32_t(at[0]) << 24 | uint32_t(at[1]) << 16 | uint32_t(at[2]) << 8 | at[3])) Frame(ctx, base, ui);
}

// Starts the page of a level that loads. Its object has the level's description at +140, and that one the level's path
// at +172 to +176.
REX_EXTERN(__imp__sub_82D85470);
REX_HOOK_RAW(sub_82D85470) {
  const auto word = [base](uint32_t at) {
    const uint8_t* p = base + at;
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | uint32_t(p[3]);
  };
  if (const uint32_t level = ctx.r3.u32 ? word(ctx.r3.u32 + 140) : 0) {
    const uint32_t from = word(level + 172), to = word(level + 176);
    if (from && to > from && to - from < 64) {
      bfbc2::pages::SetLoadingLevel({reinterpret_cast<const char*>(base + from), size_t(to - from)});
      if (bfbc2::UiBridge* bridge = Bridge()) {
        const std::string level = bfbc2::pages::LoadingLevel();
        LoadArmoryLevel(level);
        while (bridge->loading_lock.test_and_set(std::memory_order_acquire)) {}
        CopyText(bridge->loading_level, sizeof(bridge->loading_level), level);
        bridge->loading_lock.clear(std::memory_order_release);
      }
    }
  }
  bfbc2::LoadingPage(true);
  __imp__sub_82D85470(ctx, base);
  bfbc2::LoadingPage(false);
}
