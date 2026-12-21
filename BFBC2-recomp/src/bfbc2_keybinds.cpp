#include "bfbc2_keybinds.h"

#include <algorithm>
#include <cctype>
#include <utility>

#include <rex/cvar.h>
#include <rex/input_keys.h>
#include <rex/logging.h>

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

void ApplyDefaults() {
  for (const Action& action : kActions) {
    if (!rex::cvar::HasNonDefaultValue(action.cvar)) {
      rex::cvar::SetFlagByName(action.cvar, action.keys);
      continue;
    }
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
