#pragma once

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

namespace bfbc2::game_tips {

struct ModeKeys {
  std::string_view title, description;
};

inline ModeKeys Keys(std::string_view mode) {
  if (mode == "conquest") return {"MP_LOADING_GAME_MODE_CQ", "MP_GAMEMODE_DESCRIPTION_CONQUEST"};
  if (mode == "goldrush") return {"MP_LOADING_GAME_MODE_GR", "MP_GAMEMODE_DESCRIPTION_GOLDRUSH"};
  if (mode == "squadrush") return {"MP_LOADING_GAME_MODE_SQGR", "MP_GAMEMODE_DESCRIPTION_SQUADRUSH"};
  if (mode == "tdm") return {"MP_LOADING_GAME_MODE_TDM", "MP_GAMEMODE_DESCRIPTION_TDM"};
  if (mode == "onslaught") return {"MAINMENU_COOP", "MP_GAMEMODE_DESCRIPTION_ONSLAUGHT"};
  return {};
}

inline std::string_view Objective(std::string_view mode, int attacker) {
  if (mode == "conquest") return "MP_LOADING_OBJECTIVE_CQ";
  if (mode == "tdm") return "MP_LOADING_OBJECTIVE_TDM";
  if (mode == "onslaught") return "MP_LOADING_OBJECTIVE_COOP";
  if (mode == "goldrush" || mode == "squadrush") {
    if (attacker == 1) return "MP_LOADING_OBJECTIVE_GR_1";
    if (attacker == 0) return "MP_LOADING_OBJECTIVE_GR_2";
  }
  return {};
}

// FieldText turns missing keys into labels, e.g. MP_GAMETIP_01 becomes
// "MP GAMETIP 01". Check the displayed words, not just the original key.
inline std::string Label(std::string_view text) {
  std::string id;
  for (char c : text) {
    if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) id += c;
    if (id.size() == 24) break;
  }
  return id;
}

inline bool Placeholder(std::string_view text) {
  const auto id = Label(text);
  return id.empty() || id == "UNDEFINED" || id == "NULL" || id == "GAMETIP" ||
         id.starts_with("MPGAMETIP") || id.starts_with("GENERICMPGAMETIP") || id.starts_with("IDMPGAMETIP") ||
         id.starts_with("MPLOADINGOBJECTIVE") || id.starts_with("MPGAMEMODEDESCRIPTION") || id == "MPLOADINGJOINSQUADTIP";
}

inline bool MatchesLabel(std::string_view mode, std::string_view label) {
  if (label == "CONQUEST" || label == "CQ") return mode == "conquest";
  if (label == "RUSH" || label == "GOLDRUSH" || label == "GR") return mode == "goldrush";
  if (label == "SQUADRUSH" || label == "SQGR") return mode == "squadrush";
  if (label == "SQUADDEATHMATCH" || label == "TDM") return mode == "tdm";
  if (label == "ONSLAUGHT") return mode == "onslaught";
  return true;
}

// Check explicit labels and keys, not incidental words in general advice.
inline bool Matches(std::string_view mode, int attacker, std::string_view heading, std::string_view field) {
  if (!MatchesLabel(mode, Label(heading))) return false;
  if (field.starts_with('@')) field.remove_prefix(1);
  field = field.substr(0, field.find('\x1f'));
  if (field.starts_with("MP_LOADING_OBJECTIVE_")) return field == Objective(mode, attacker);
  if (field.starts_with("MP_GAMEMODE_DESCRIPTION_")) return field == Keys(mode).description;
  constexpr std::string_view prefix = "MP_GAMETIP_";
  if (!field.starts_with(prefix)) return true;
  field.remove_prefix(prefix.size());
  return MatchesLabel(mode, field.substr(0, field.find('_')));
}

struct Tip {
  std::string_view heading;
  std::string words;
};

// Only use keys present in the installed game. Never substitute a
// different mode's objective when a map lacks its own tip list.
template<class Lookup>
Tip Fallback(std::string_view mode, int attacker, unsigned index, Lookup lookup) {
  const auto keys = Keys(mode);
  std::array<Tip, 3> tips;
  std::size_t count = 0;
  const auto add = [&](std::string_view heading, std::string_view key) {
    if (key.empty()) return;
    auto words = lookup(key);
    if (Placeholder(words) || words.find("{0") != std::string::npos) return;
    for (std::size_t i = 0; i < count; ++i)
      if (tips[i].words == words) return;
    tips[count++] = {heading, std::move(words)};
  };
  add(keys.title, Objective(mode, attacker));
  add(keys.title, keys.description);
  if (mode == "conquest" || mode == "goldrush")
    add("MENU_TITLE_SQUAD", "MP_LOADING_JOIN_SQUAD_TIP");
  if (count) return std::move(tips[index % count]);
  return {"PC_YOUR_SQUAD", "Check your squadmates' positions before choosing where to deploy."};
}

}  // namespace bfbc2::game_tips
