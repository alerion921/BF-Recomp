#include "bfbc2_keybinds.h"

#include <algorithm>
#include <cctype>
#include <tuple>
#include <utility>

#include <rex/cvar.h>
#include <rex/input_keys.h>
#include <rex/logging.h>

REXCVAR_DEFINE_STRING(bfbc2_menu_up, bfbc2::menukeys::kActions[bfbc2::menukeys::Up].keys, "BFBC2", "Menu: Move up");
REXCVAR_DEFINE_STRING(bfbc2_menu_down, bfbc2::menukeys::kActions[bfbc2::menukeys::Down].keys, "BFBC2", "Menu: Move down");
REXCVAR_DEFINE_STRING(bfbc2_menu_left, bfbc2::menukeys::kActions[bfbc2::menukeys::Left].keys, "BFBC2", "Menu: Move left / decrease");
REXCVAR_DEFINE_STRING(bfbc2_menu_right, bfbc2::menukeys::kActions[bfbc2::menukeys::Right].keys, "BFBC2", "Menu: Move right / increase");
REXCVAR_DEFINE_STRING(bfbc2_menu_confirm, bfbc2::menukeys::kActions[bfbc2::menukeys::Confirm].keys, "BFBC2", "Menu: Confirm / select");
REXCVAR_DEFINE_STRING(bfbc2_menu_back, bfbc2::menukeys::kActions[bfbc2::menukeys::Back].keys, "BFBC2", "Menu: Back / cancel");
REXCVAR_DEFINE_STRING(bfbc2_menu_primary, bfbc2::menukeys::kActions[bfbc2::menukeys::Primary].keys, "BFBC2", "Menu: Refresh / reset / primary action");
REXCVAR_DEFINE_STRING(bfbc2_menu_secondary, bfbc2::menukeys::kActions[bfbc2::menukeys::Secondary].keys, "BFBC2", "Menu: Secondary action");
REXCVAR_DEFINE_STRING(bfbc2_menu_previous, bfbc2::menukeys::kActions[bfbc2::menukeys::Previous].keys, "BFBC2", "Menu: Previous tab");
REXCVAR_DEFINE_STRING(bfbc2_menu_next, bfbc2::menukeys::kActions[bfbc2::menukeys::Next].keys, "BFBC2", "Menu: Next tab / edit");
REXCVAR_DEFINE_STRING(bfbc2_menu_first, bfbc2::menukeys::kActions[bfbc2::menukeys::First].keys, "BFBC2", "Menu: First item");
REXCVAR_DEFINE_STRING(bfbc2_menu_last, bfbc2::menukeys::kActions[bfbc2::menukeys::Last].keys, "BFBC2", "Menu: Last item");
REXCVAR_DEFINE_STRING(bfbc2_menu_filter, bfbc2::menukeys::kActions[bfbc2::menukeys::Filter].keys, "BFBC2", "Menu: Filter / friends");
REXCVAR_DEFINE_STRING(bfbc2_menu_focus, bfbc2::menukeys::kActions[bfbc2::menukeys::Focus].keys, "BFBC2", "Menu: Change focus / match menu");
REXCVAR_DEFINE_STRING(bfbc2_menu_pageup, bfbc2::menukeys::kActions[bfbc2::menukeys::PageUp].keys, "BFBC2", "Menu: Page up");
REXCVAR_DEFINE_STRING(bfbc2_menu_pagedown, bfbc2::menukeys::kActions[bfbc2::menukeys::PageDown].keys, "BFBC2", "Menu: Page down");
REXCVAR_DEFINE_STRING(bfbc2_menu_delete, bfbc2::menukeys::kActions[bfbc2::menukeys::Delete].keys, "BFBC2", "Menu: Delete / remove binding");
REXCVAR_DEFINE_STRING(bfbc2_menu_host, bfbc2::menukeys::kActions[bfbc2::menukeys::Host].keys, "BFBC2", "Menu: Host game");
REXCVAR_DEFINE_STRING(bfbc2_menu_clear, bfbc2::menukeys::kActions[bfbc2::menukeys::Clear].keys, "BFBC2", "Menu: Clear map queue");
REXCVAR_DEFINE_STRING(bfbc2_menu_yes, bfbc2::menukeys::kActions[bfbc2::menukeys::Yes].keys, "BFBC2", "Menu: Confirm quit");
REXCVAR_DEFINE_STRING(bfbc2_menu_no, bfbc2::menukeys::kActions[bfbc2::menukeys::No].keys, "BFBC2", "Menu: Cancel quit");

REXCVAR_DEFINE_STRING(bfbc2_key_options, "F1", "BFBC2", "Key: the options");
REXCVAR_DEFINE_STRING(bfbc2_key_all_settings, "", "BFBC2", "Key: the window with every setting");
REXCVAR_DEFINE_STRING(bfbc2_key_fps, "F2", "BFBC2", "Key: the frame rate on the screen on or off");
REXCVAR_DEFINE_STRING(bfbc2_key_fps_detail, "", "BFBC2", "Key: the frame rate with less or more beside it");
REXCVAR_DEFINE_STRING(bfbc2_key_matches, "", "BFBC2", "Key: host or join a match");
REXCVAR_DEFINE_STRING(bfbc2_key_profile, "F8", "BFBC2", "Key: measure for 20 seconds where the time of a frame goes, into the log");
REXCVAR_DEFINE_STRING(bfbc2_key_debug, "", "BFBC2", "Key: Debug overlay");
REXCVAR_DEFINE_STRING(bfbc2_key_console, "", "BFBC2", "Key: Command console");
REXCVAR_DEFINE_STRING(bfbc2_key_runtime, "", "BFBC2", "Key: Runtime settings");
REXCVAR_DEFINE_STRING(bfbc2_key_achievements, "", "BFBC2", "Key: Achievements");
REXCVAR_DEFINE_STRING(bfbc2_key_host, "", "BFBC2", "Key: Host game");
REXCVAR_DEFINE_STRING(bfbc2_key_browser, "", "BFBC2", "Key: Server browser");
REXCVAR_DEFINE_STRING(bfbc2_key_friends, "", "BFBC2", "Key: Friends");
REXCVAR_DEFINE_STRING(bfbc2_key_my_profile, "", "BFBC2", "Key: My profile");
REXCVAR_DEFINE_STRING(bfbc2_key_files, "", "BFBC2", "Key: Game files");
REXCVAR_DEFINE_STRING(bfbc2_key_players, "", "BFBC2", "Key: Players and friends");
REXCVAR_DEFINE_STRING(bfbc2_key_mute, "", "BFBC2", "Key: Mute game audio");
REXCVAR_DEFINE_STRING(bfbc2_key_report, "", "BFBC2", "Key: write what every thread does into the log, after a freeze");
REXCVAR_DEFINE_BOOL(bfbc2_pc_layout_v2, false, "BFBC2", "PC binding migration completed");

REXCVAR_DEFINE_BOOL(bfbc2_pc_layout_v3, false, "BFBC2", "The PC version's own keys given to actions that the player left alone");

namespace bfbc2::keybinds {
namespace {

std::string_view Trim(std::string_view s) {
  auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
  while (!s.empty() && space(s.front())) s.remove_prefix(1);
  while (!s.empty() && space(s.back())) s.remove_suffix(1);
  return s;
}

// Lower case without spaces, dashes and underscores, unless that is all there is.
std::string Plain(std::string_view s) {
  std::string out;
  for (const char c : s) {
    if (s.size() > 1 && (c == ' ' || c == '_' || c == '-')) continue;
    out += char(std::tolower(static_cast<unsigned char>(c)));
  }
  return out;
}

constexpr std::pair<std::string_view, std::string_view> kOtherNames[] = {
    {"enter", "Return"},        {"ret", "Return"},
    {"esc", "Escape"},          {"spacebar", "Space"},
    {"back", "Backspace"},      {"bksp", "Backspace"},
    {"del", "Delete"},          {"ins", "Insert"},
    {"pgup", "PageUp"},         {"prior", "PageUp"},
    {"pgdn", "PageDown"},       {"pgdown", "PageDown"},
    {"next", "PageDown"},       {"caps", "CapsLock"},
    {"ctrl", "Control"},        {"lctrl", "Control"},
    {"rctrl", "Control"},       {"leftctrl", "Control"},
    {"rightctrl", "Control"},   {"lcontrol", "Control"},
    {"rcontrol", "Control"},    {"leftcontrol", "Control"},
    {"rightcontrol", "Control"}, {"lshift", "Shift"},
    {"rshift", "Shift"},        {"leftshift", "Shift"},
    {"rightshift", "Shift"},    {"menu", "Alt"},
    {"lalt", "Alt"},            {"ralt", "Alt"},
    {"leftalt", "Alt"},         {"rightalt", "Alt"},
    {"arrowup", "Up"},          {"uparrow", "Up"},
    {"arrowdown", "Down"},      {"downarrow", "Down"},
    {"arrowleft", "Left"},      {"leftarrow", "Left"},
    {"arrowright", "Right"},    {"rightarrow", "Right"},
    {"mouse1", "LMB"},          {"leftmouse", "LMB"},
    {"leftclick", "LMB"},       {"mouse2", "RMB"},
    {"rightmouse", "RMB"},      {"rightclick", "RMB"},
    {"mouse3", "MMB"},          {"middlemouse", "MMB"},
    {"middleclick", "MMB"},     {"mousewheelup", "WheelUp"},
    {"scrollup", "WheelUp"},    {"mousewheeldown", "WheelDown"},
    {"scrolldown", "WheelDown"}, {"tilde", "Backtick"},
    {"grave", "Backtick"},      {"`", "Backtick"},
    {"-", "Minus"},             {"=", "Plus"},
    {"+", "Plus"},              {".", "Period"},
    {";", "Semicolon"},         {"/", "Slash"},
    {"\\", "Backslash"},        {"[", "LBracket"},
    {"]", "RBracket"},          {"'", "Quote"},
};

std::string SingleKey(std::string_view written) {
  if (rex::ParseVirtualKey(written) != rex::VirtualKey::kNone) return std::string(written);
  const std::string plain = Plain(written);
  if (plain.empty()) return {};
  for (const auto& [other, name] : kOtherNames) {
    if (plain == other) return std::string(name);
  }
  for (uint16_t code = 1; code < 256; ++code) {
    std::string name = rex::VirtualKeyToString(static_cast<rex::VirtualKey>(code));
    if (!name.empty() && Plain(name) == plain) return name;
  }
  return {};
}

}  // namespace

std::string KeyName(std::string_view written) {
  written = Trim(written);
  const size_t plus = written.rfind('+');
  if (plus == std::string_view::npos || written.size() == 1) return SingleKey(written);
  // Held keys in front, as the input system writes them: "Ctrl+Shift+F3".
  const std::string key = SingleKey(Trim(written.substr(plus + 1)));
  if (key.empty()) return {};
  std::string out;
  std::string_view held = written.substr(0, plus);
  while (!held.empty()) {
    const size_t next = held.find('+');
    const std::string name = SingleKey(Trim(held.substr(0, next)));
    if (name == "Control") out += "Ctrl+";
    else if (name == "Shift" || name == "Alt") out += name + "+";
    else return {};
    if (next == std::string_view::npos) break;
    held.remove_prefix(next + 1);
  }
  return out + key;
}

std::vector<std::string> ParseKeys(std::string_view text) {
  std::vector<std::string> keys;
  while (true) {
    const size_t comma = text.find(',');
    std::string key = KeyName(text.substr(0, comma));
    if (!key.empty() && std::ranges::find(keys, key) == keys.end()) keys.push_back(std::move(key));
    if (comma == std::string_view::npos) return keys;
    text.remove_prefix(comma + 1);
  }
}

std::string JoinKeys(const std::vector<std::string>& keys) {
  std::string text;
  for (const std::string& key : keys) {
    if (!text.empty()) text += ',';
    text += key;
  }
  return text;
}

const char* ProgramAction(const std::string& key, bool ctrl, bool shift, bool alt) {
  if (key.empty()) return nullptr;
  const char* alone = nullptr;
  for (const Action& action : kProgramActions) {
    for (const std::string& bound : BoundKeys(action.cvar)) {
      const size_t plus = bound.size() > 1 ? bound.rfind('+') : std::string::npos;
      const std::string held = plus == std::string::npos ? std::string() : bound.substr(0, plus + 1);
      if ((held.empty() ? bound : bound.substr(plus + 1)) != key) continue;
      if (held.empty()) alone = action.cvar;
      if ((held.find("Ctrl+") != std::string::npos) == ctrl && (held.find("Shift+") != std::string::npos) == shift &&
          (held.find("Alt+") != std::string::npos) == alt) {
        return action.cvar;
      }
    }
  }
  return alone;
}

std::vector<std::string> BoundKeys(const char* cvar) { return ParseKeys(rex::cvar::GetFlagByName(cvar)); }

std::string FirstKey(const char* cvar) {
  const auto keys = BoundKeys(cvar);
  return keys.empty() ? std::string() : keys.front();
}

std::string DisplayName(std::string_view key) {
  constexpr std::pair<std::string_view, std::string_view> kNames[] = {
      {"Return", "Enter"},      {"LMB", "Left mouse"},      {"RMB", "Right mouse"},
      {"MMB", "Middle mouse"},  {"Mouse4", "Mouse 4"},      {"Mouse5", "Mouse 5"},
      {"WheelUp", "Wheel up"},  {"WheelDown", "Wheel down"}, {"Control", "Ctrl"},
      {"PageUp", "Page up"},    {"PageDown", "Page down"},  {"CapsLock", "Caps lock"},
      {"Up", "Arrow up"},       {"Down", "Arrow down"},     {"Left", "Arrow left"},
      {"Right", "Arrow right"},
  };
  for (const auto& [name, shown] : kNames) {
    if (key == name) return std::string(shown);
  }
  return std::string(key);
}

static void MigratePcLayout() {
  // The old PC preset was saved as ordinary bindings. Move only intact
  // groups, so a partial remap or an intentionally empty row survives.
  auto matches = [](const char* row, const char* legacy) {
    const auto* setting = rex::cvar::Find(row);
    return setting && setting->GetLayer() == rex::SettingLayer::kFile && BoundKeys(row) == ParseKeys(legacy);
  };
  auto restore = [](const char* row) {
    for (const Action& a : kActions) {
      if (std::string_view(row) == a.cvar) rex::cvar::SetFlagByName(row, a.keys);
    }
  };
  auto taken = [](std::string_view key, std::string_view except) {
    for (const auto& a : kActions) {
      const auto* setting = rex::cvar::Find(a.cvar);
      if (a.cvar == except || !setting || setting->GetLayer() < rex::SettingLayer::kFile) continue;
      const auto keys = BoundKeys(a.cvar);
      if (std::ranges::find(keys, key) != keys.end()) return true;
    }
    return false;
  };
  if (matches("keybind_left_shoulder", "G") && matches("keybind_right_shoulder", "F,V") &&
      !taken("MMB", "keybind_right_shoulder") && !taken("F", "keybind_right_shoulder")) {
    restore("keybind_left_shoulder");
    restore("keybind_right_shoulder");
  }
  if (matches("keybind_dpad_down", "Down,5") && !taken("5", "keybind_dpad_down")) restore("keybind_dpad_down");
  for (const auto& [row, legacy] : {std::pair{"keybind_a", "Return,Space"},
                                   std::pair{"keybind_rstick_press", "C,Control"},
                                   std::pair{"keybind_dpad_left", "Left,3"},
                                   std::pair{"keybind_dpad_right", "Right,4"}}) {
    if (matches(row, legacy)) restore(row);
  }
  // Older profiles may have saved zoom on RMB explicitly. Transfer that
  // untouched default to the contextual secondary action, keeping custom zoom.
  const auto* secondary = rex::cvar::Find("bfbc2_vkey_secondary");
  if (matches("bfbc2_vkey_zoom", "RMB") && secondary && secondary->GetLayer() < rex::SettingLayer::kFile) {
    bool taken_zoom = false;
    for (const auto& a : kVehicleActions) {
      const auto* setting = rex::cvar::Find(a.cvar);
      if (!setting || setting->GetLayer() < rex::SettingLayer::kFile) continue;
      const auto keys = BoundKeys(a.cvar);
      if (std::ranges::find(keys, "Z") != keys.end()) taken_zoom = true;
    }
    if (!taken_zoom) rex::cvar::SetFlagByName("bfbc2_vkey_zoom", "Z");
  }
  // A later manual remap to the old preset must survive the next launch.
  rex::cvar::SetFlagByName("bfbc2_pc_layout_v2", "true");
}

// Rows as an earlier version of this program had written them get the PC version's keys, once. A row that the player
// changed stays, and so does a key that he gave to something else.
static void MigrateGadgetKeys() {
  const auto saved = [](const char* row) {
    const auto* setting = rex::cvar::Find(row);
    return setting && setting->GetLayer() >= rex::SettingLayer::kFile;
  };
  const auto taken = [&](std::string_view key) {
    return std::ranges::any_of(kActions, [&](const Action& a) {
      const auto keys = saved(a.cvar) ? BoundKeys(a.cvar) : std::vector<std::string>();
      return std::ranges::find(keys, key) != keys.end();
    });
  };
  // The gadgets without a key of their own.
  for (const auto& [row, left, key] : {std::tuple{"keybind_dpad_left", "Left", "3"}, std::tuple{"keybind_dpad_right", "Right", "4"},
                                       std::tuple{"keybind_dpad_down", "Down", "6"}}) {
    if (saved(row) && BoundKeys(row) == ParseKeys(left) && !taken(key)) rex::cvar::SetFlagByName(row, std::string(key) + "," + left);
  }
  // 1 was the primary weapon's and 2 the sidearm's.
  if (saved("bfbc2_fkey_primary") && saved("bfbc2_fkey_sidearm") && BoundKeys("bfbc2_fkey_primary") == ParseKeys("1") &&
      BoundKeys("bfbc2_fkey_sidearm") == ParseKeys("2")) {
    rex::cvar::SetFlagByName("bfbc2_fkey_primary", "2");
    rex::cvar::SetFlagByName("bfbc2_fkey_sidearm", "1");
  }
  rex::cvar::SetFlagByName("bfbc2_pc_layout_v3", "true");
}

constexpr const char* kBackKeys[] = {"bfbc2_fkey_spot", "bfbc2_fkey_scoreboard", "bfbc2_fkey_special"};
constexpr const char* kSwitchKeys[] = {"bfbc2_fkey_next_weapon", "bfbc2_fkey_primary", "bfbc2_fkey_sidearm"};

// Keys that the player gave the pad's shared buttons before each action had its own.
static void SplitSharedKeys() {
  const auto own = [](const auto& rows) {
    return std::ranges::any_of(rows, [](const char* row) {
      const auto* setting = rex::cvar::Find(row);
      return setting && setting->GetLayer() >= rex::SettingLayer::kFile;
    });
  };
  const auto given = [](const char* row, const char* standard) {
    const auto* setting = rex::cvar::Find(row);
    auto keys = setting && setting->GetLayer() >= rex::SettingLayer::kFile ? BoundKeys(row) : std::vector<std::string>();
    auto sorted = keys, usual = ParseKeys(standard);
    std::ranges::sort(sorted);
    std::ranges::sort(usual);
    return sorted == usual ? std::vector<std::string>() : keys;
  };
  if (auto keys = given("keybind_back", "Q,Tab,5"); !keys.empty() && !own(kBackKeys)) {
    if (std::erase(keys, "Tab")) rex::cvar::SetFlagByName("bfbc2_fkey_scoreboard", "Tab");
    if (!keys.empty()) {
      const auto spot = std::ranges::find(keys, "Q");
      const size_t at = spot == keys.end() ? 0 : size_t(spot - keys.begin());
      rex::cvar::SetFlagByName("bfbc2_fkey_spot", keys[at]);
      keys.erase(keys.begin() + std::ptrdiff_t(at));
      if (!keys.empty()) rex::cvar::SetFlagByName("bfbc2_fkey_special", JoinKeys(keys));
    }
  }
  if (auto keys = given("keybind_y", "WheelUp,WheelDown,1,2"); !keys.empty() && !own(kSwitchKeys)) {
    if (std::erase(keys, "1")) rex::cvar::SetFlagByName("bfbc2_fkey_sidearm", "1");
    if (std::erase(keys, "2")) rex::cvar::SetFlagByName("bfbc2_fkey_primary", "2");
    if (!keys.empty()) rex::cvar::SetFlagByName("bfbc2_fkey_next_weapon", JoinKeys(keys));
  }
}

void ShareKeys() {
  const auto share = [](const char* row, const auto& actions) {
    if (!rex::cvar::Find(row)) return;
    std::vector<std::string> keys;
    for (const char* action : actions) {
      for (std::string& key : BoundKeys(action)) {
        if (std::ranges::find(keys, key) == keys.end()) keys.push_back(std::move(key));
      }
    }
    if (const std::string text = JoinKeys(keys); text != rex::cvar::GetFlagByName(row)) rex::cvar::SetFlagByName(row, text);
  };
  share("keybind_back", kBackKeys);
  share("keybind_y", kSwitchKeys);
}

void ApplyDefaults() {
  if (!rex::cvar::Query<bool>("bfbc2_pc_layout_v2")) MigratePcLayout();
  SplitSharedKeys();
  if (!rex::cvar::Query<bool>("bfbc2_pc_layout_v3")) MigrateGadgetKeys();
  auto apply_defaults = [](const auto& actions) {
    for (const auto& action : actions) {
      const auto* setting = rex::cvar::Find(action.cvar);
      if (!setting || setting->GetLayer() >= rex::SettingLayer::kFile) continue;
      auto standard = ParseKeys(action.keys);
      // Never shadow an explicit binding. Separate flight and ground
      // actions can still use the same key.
      for (const auto& other : actions) {
        if (&other == &action || !(other.contexts & action.contexts)) continue;
        const auto* bound = rex::cvar::Find(other.cvar);
        if (!bound || bound->GetLayer() < rex::SettingLayer::kFile) continue;
        for (const auto& key : BoundKeys(other.cvar)) std::erase(standard, key);
      }
      const auto value = JoinKeys(standard);
      if (value != setting->GetText()) rex::cvar::SetFlagByName(action.cvar, value);
    }
  };
  apply_defaults(kActions);
  apply_defaults(kVehicleActions);
  for (const auto& action : kActions) {
    const std::string text = rex::cvar::GetFlagByName(action.cvar);
    std::string keys = JoinKeys(ParseKeys(text));
    // Without a key on purpose, or the same but for spaces.
    std::string tight = text;
    std::erase(tight, ' ');
    if (Trim(text).empty() || tight == keys) continue;
    if (keys.empty()) keys = action.keys;
    REXLOG_INFO("[Keybinds] {} was '{}', which the input system does not take. Now '{}'", action.cvar, text, keys);
    rex::cvar::SetFlagByName(action.cvar, keys);
  }
  ReleaseLookKeys();
}

void ReleaseLookKeys() {
  ShareKeys();
  constexpr const char* kLook[] = {"keybind_rstick_up", "keybind_rstick_down", "keybind_rstick_left",
                                   "keybind_rstick_right"};
  std::vector<std::string> taken;
  for (const Action& action : kActions) {
    for (std::string& key : BoundKeys(action.cvar)) taken.push_back(std::move(key));
  }
  for (const char* look : kLook) {
    auto keys = BoundKeys(look);
    const size_t before = keys.size();
    std::erase_if(keys, [&taken](const std::string& key) { return std::ranges::find(taken, key) != taken.end(); });
    if (keys.size() != before) rex::cvar::SetFlagByName(look, JoinKeys(keys));
  }
}

}  // namespace bfbc2::keybinds
