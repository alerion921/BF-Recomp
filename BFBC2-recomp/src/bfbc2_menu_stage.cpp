#include "bfbc2_menu_stage.h"

#include <algorithm>
#include <utility>
#include <vector>

#include "bfbc2_game_text.h"

namespace bfbc2 {
namespace {

// The game's text keys in its menus, for what its texts do not have and until they are read.
constexpr std::pair<std::string_view, const char*> kNames[] = {
    {"MAINMENU_SP", "Singleplayer"},
    {"MAINMENU_MP", "Multiplayer"},
    {"MAINMENU_COOP", "Onslaught"},
    {"MAINMENU_NAM", "Vietnam"},
    {"MAINMENU_EXTRAS", "Extras"},
    {"MAINMENU_SETTINGS", "Options"},
    {"MAINMENU_QUIT", "Quit"},
    {"MENU_SP_RESUME_GAME", "Resume campaign"},
    {"MENU_SP_NEW_GAME", "New campaign"},
    {"MENU_SP_MY_CAMPAIGN", "My campaign"},
    {"MENU_SP_COLLECTIBLES", "Collectibles"},
    {"MENU_MP_PLAY_NOW", "Play now"},
    {"MENU_MP_PLAY_WITH_FRIEND", "Play with friends"},
    {"MENU_MP_WNG", "Weapons and gadgets"},
    {"MENU_MP_STATS", "My stats"},
    {"MENU_MP_LEADERBOARDS", "Leaderboards"},
    {"MENU_COOP_FIND", "Find a game"},
    {"MENU_COOP_PRIVATE", "Create a private game"},
    {"MENU_COOP_PUBLIC", "Create a public game"},
    {"MENU_COOP_LEADERBOARDS", "Leaderboards"},
    {"VERTICAL_SINGLEPLAYER", "Singleplayer"},
    {"VERTICAL_MULTIPLAYER", "Multiplayer"},
    {"VERTICAL_COOP", "Onslaught"},
    {"KIT_RECON", "Recon"},
    {"MP_FRIENDS", "Friends"},
    // Ours, for what the game's pages show with pictures.
    {"PC_ALL_KITS", "All kits"},
    {"PC_AWARDS_WON", "Awards won"},
    {"PC_BRONZE", "Bronze"},
    {"PC_CAN_JOIN", "In a game: join"},
    {"PC_DEATHS", "Deaths"},
    {"PC_DIFFERENT_PLAYERS", "Different players"},
    {"PC_ENEMY_TEAM", "Enemy team"},
    {"PC_FAVOURITES", "Favourites"},
    {"PC_FINISHED", "Finished on"},
    {"PC_FOUND", "Found in all"},
    {"PC_FOUND_IN", "Found in"},
    {"PC_GAME", "Game"},
    {"PC_GOLD", "Gold"},
    {"PC_KD", "Kills per death"},
    {"PC_KIT", "Kit"},
    {"PC_LOCKED", "Locked"},
    {"PC_LOOKING_FOR_SQUAD", "Looking for a squad..."},
    {"PC_MATCH", "Match"},
    {"PC_MISSION", "Mission"},
    {"PC_MY_STATS", "My stats"},
    {"PC_NAME", "Name"},
    {"PC_NEEDS_RANK", "Needs rank"},
    {"PC_NO", "No"},
    {"PC_NO_DOGTAGS", "No dog tags yet"},
    {"PC_NO_FRIENDS", "No friends online"},
    {"PC_NO_SQUAD", "You are not in a squad"},
    {"PC_PLAYERS_NEEDED", "Waiting for {0:~} more players"},
    {"PC_PROFICIENCY", "Proficiency"},
    {"PC_RANK", "Rank"},
    {"PC_SCORE", "Score"},
    {"PC_SCORES", "Scores"},
    {"PC_SILVER", "Silver"},
    {"PC_SKILL", "Skill"},
    {"PC_SORT_HINT", "Left and right sort by another column"},
    {"PC_SPAWN_AT", "Deploy at"},
    {"PC_SQUAD_OPTIONS", "Squad"},
    {"PC_SQUAD_SCORE", "Squad score"},
    {"PC_STATIONS", "M-COM stations"},
    {"PC_TAKEN", "Taken"},
    {"PC_TEAMS_UNEVEN", "The teams are not even"},
    {"PC_TIME", "Time"},
    {"PC_TIMES_WON", "Times won"},
    {"PC_TOTAL", "Total"},
    {"PC_TO_NEXT_RANK", "To the next rank"},
    {"PC_WEAPONS", "Weapons"},
    {"PC_WEAPON_CRATE", "Weapon crate"},
    {"PC_WORTH", "Worth"},
    {"PC_YES", "Yes"},
    {"PC_YOUR_SQUAD", "Your squad"},
    {"PC_YOUR_TEAM", "Your team"},
    {"PC_AUTOJOIN", "You join automatically in {0:~} seconds"},
    {"PC_AWARDS", "Awards"},
    {"PC_CHANGE_KIT", "Change kit"},
    {"PC_COMBAT", "Combat"},
    {"PC_JOINING", "Joining the match..."},
    {"PC_LOADING", "Loading"},
    {"PC_LOADING_MAP", "Loading the map..."},
    {"PC_MAP_READY", "The map is ready"},
    {"PC_ROUND_OVER", "End of round"},
    {"PC_ROUND_SCORE", "This round"},
    {"PC_SERVER_BROWSER", "Server browser"},
    {"MENU_LOCAL_MATCH", "Local match"},
    // The console's save messages: the game has them under other keys.
    {"TCR_LOAD_WARNING", "Loading your player data..."},
    {"TCR_SAVE_WARNING", "Saving your player data..."},
    {"TCR_PLEASE_WAIT", "Please wait..."},
    {"TCR_LOAD_FAILED", "Your player data could not be loaded."},
    {"TCR_LOAD_FAILED_PROFILEDATA", "Your player data could not be loaded."},
    {"TCR_LOAD_FAILED_GAMEDATA", "Your saved campaign could not be loaded."},
    {"TCR_CORRUPT_PROFILEDATA", "Your player data is damaged and cannot be used."},
    {"TCR_CORRUPT_GAMEDATA", "Your saved campaign is damaged and cannot be used."},
    {"BUTTON_SPAWN", "Enter battle"},
    {"SP_OBJECTIVES_HEADING", "Objectives"},
    {"MENU_TITLE_RESUME", "Resume game"},
    {"MENU_TITLE_RESTART_CHECKPOINT", "Restart from last checkpoint"},
    {"MENU_TITLE_RESTART_MISSION", "Restart entire mission"},
    {"MENU_TITLE_COLLECTABLES", "Collectables"},
    {"MENU_TITLE_OPTIONS", "Options"},
    {"MENU_TITLE_MAIN_QUIT", "Quit to main menu"},
    {"MENU_TITLE_SQUAD", "Squads"},
    {"MENU_TITLE_SCOREBOARD", "Scoreboard"},
    {"MENU_TITLE_SUICIDE", "Suicide"},
    {"MENU_TITLE_QUIT_TO_MAIN_MENU", "Quit to main menu"},
    {"MP_LOADING_GAME_MODE_SQGR", "Squad rush"},
    {"MP_LOADING_GAME_MODE_GR", "Rush"},
    {"MP_LOADING_GAME_MODE_TDM", "Squad deathmatch"},
    {"MP_LOADING_GAME_MODE_CQ", "Conquest"},
    {"MENU_EXTRAS_CREDITS", "Credits"},
    {"MENU_EXTRAS_CREDITS_VIETNAM", "Vietnam credits"},
};

}  // namespace

std::string MenuText(std::string_view key) {
  if (std::string text = game_text::Find(key); !text.empty()) return text;
  for (const auto& [name, text] : kNames) {
    if (key == name) return text;
  }
  // A key this does not know: its last words.
  for (std::string_view prefix : {"MAINMENU_", "MENU_SP_", "MENU_MP_", "MENU_COOP_", "MENU_EXTRAS_", "MENU_",
                                  "TCR_", "DIALOG_", "BUTTON_"}) {
    if (key.starts_with(prefix)) {
      key.remove_prefix(prefix.size());
      break;
    }
  }
  std::string text(key);
  std::ranges::replace(text, '_', ' ');
  return text;
}

std::string FieldText(std::string_view field) {
  // The words, then what the script put in them.
  std::vector<std::string_view> parts;
  while (true) {
    const size_t at = field.find('\x1f');
    parts.push_back(field.substr(0, at));
    if (at == std::string_view::npos) break;
    field.remove_prefix(at + 1);
  }
  const std::string_view key = parts.front();
  std::string text;
  if (key.starts_with('@')) {
    text = MenuText(key.substr(1));
  } else if (text = game_text::Find(key); text.empty()) {
    // Words, or a key without a text (TCR_LOAD_WARNING).
    const bool is_key = key.size() > 6 && key.find('_') != std::string_view::npos &&
                        std::ranges::all_of(key, [](char c) { return c == '_' || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); });
    text = is_key ? MenuText(key) : std::string(key);
  }
  std::string out;
  for (size_t i = 0; i < text.size(); ++i) {
    // {0:~}, {1:s}
    if (text[i] == '{' && i + 1 < text.size() && text[i + 1] >= '0' && text[i + 1] <= '9') {
      if (const size_t end = text.find('}', i); end != std::string::npos && end - i < 8) {
        const size_t n = size_t(text[i + 1] - '0') + 1;
        if (n < parts.size()) out += FieldText(parts[n]);
        i = end;
        continue;
      }
    }
    out += text[i] == '\x1e' ? '\n' : text[i];
  }
  return out;
}

std::string Upper(std::string text) {
  for (char& c : text) {
    if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
  }
  return text;
}

namespace look {

Ink InkOf(const Stage& s) {
  return {s.Color(236, 140, 22), s.Color(240, 240, 236), s.Color(176, 176, 172), s.Color(34, 26, 20),
          s.Color(120, 120, 116), s.Color(214, 62, 40),  s.Color(255, 178, 60)};
}

void Title(const Stage& s, const std::string& section, const std::string& title, float right, bool alarm) {
  const Ink ink = InkOf(s);
  s.Box(kLeft, 46, 8, 60, alarm ? ink.red : ink.orange);
  Fit(s, kLeft + 22, 42, right - kLeft - 22, Upper(section), 19, ink.orange);
  const std::string name = Upper(title);
  float size = 44;
  while (size > 20 && s.Width(name, size, true) > right - kLeft - 30) size -= 2;
  s.Write(kLeft + 22, 64 + (44 - size) * 0.5f, name, size, ink.white, true);
}

void Plate(const Stage& s, float x, float y, float w, float h, bool here, bool focus, bool over) {
  if (here && focus) {
    s.Box(x, y, w, h, InkOf(s).orange);
    return;
  }
  s.Box(x, y, w, h, s.Color(255, 255, 255, over ? 46 : 18));
  if (here) s.Box(x, y, 4, h, InkOf(s).orange);
}

ImU32 On(const Stage& s, bool here, bool focus, bool off) {
  const Ink ink = InkOf(s);
  return here && focus ? ink.dark : off ? ink.faint : ink.white;
}

void Fit(const Stage& s, float x, float y, float w, std::string text, float size, ImU32 color, char align) {
  if (text.empty() || w <= 4) return;
  std::ranges::replace(text, '\n', ' ');
  float width = s.Width(text, size);
  const float least = size * 0.72f, full = size;
  while (width > w && size > least) {
    size -= 0.5f;
    width = s.Width(text, size);
  }
  y += (full - size) * 0.45f;
  if (width > w) {
    s.list->PushClipRect(s.At(x, y - 6), s.At(x + w, y + full + 8), true);
    s.Write(x, y, text, size, color);
    s.list->PopClipRect();
    return;
  }
  s.Write(align == 'r' ? x + w - width : align == 'c' ? x + (w - width) * 0.5f : x, y, text, size, color);
}

void Words(const Stage& s, float x, float y, float w, float h, const std::string& text, ImU32 color, char align, float size) {
  Fit(s, x, y + (h - size) * 0.5f - 1.5f, w, text, size, color, align);
}

float KeyWidth(const Stage& s, const std::string& key) { return key.empty() ? 0.f : std::max(24.0f, s.Width(key, 14) + 14); }

float KeyCap(const Stage& s, float x, float y, const std::string& key, bool lit) {
  const float w = KeyWidth(s, key);
  if (w <= 0) return 0;
  s.list->AddRectFilled(s.At(x, y), s.At(x + w, y + 22), lit ? InkOf(s).note : s.Color(226, 226, 222), 3 * s.scale);
  s.Write(x + (w - s.Width(key, 14)) * 0.5f, y + 2, key, 14, InkOf(s).dark);
  return w;
}

void Arrow(const Stage& s, float x, float y, bool right, ImU32 color) {
  const float d = right ? 5.0f : -5.0f;
  s.list->AddTriangleFilled(s.At(x + d, y), s.At(x - d, y - 6), s.At(x - d, y + 6), color);
}

int Prompts(const Stage& s, float right, const std::vector<Prompt>& prompts, float mx, float my, std::vector<ImVec4>* areas) {
  const Ink ink = InkOf(s);
  int over = -1;
  float x = kLeft;
  for (size_t i = 0; i < prompts.size(); ++i) {
    const Prompt& p = prompts[i];
    const float cap = KeyWidth(s, p.key), gap = cap > 0 ? 8.f : 0.f, w = cap + gap + s.Width(p.text, 17);
    if (x + w > right + 20) break;
    const ImVec4 area(x - 7, kPromptY - 3, w + 14, 30);
    const bool here = mx >= area.x && mx < area.x + area.z && my >= area.y && my < area.y + area.w;
    if (here) over = int(i);
    Plate(s, area.x, area.y, area.z, area.w, false, false, here);
    KeyCap(s, x, kPromptY + 1, p.key, here);
    s.Write(x + cap + gap, kPromptY + 2, p.text, 17, here ? ink.note : ink.white);
    if (areas) areas->push_back(area);
    x += w + 22;
  }
  return over;
}

void HalfSheet(const Stage& s, const ImVec2& size) {
  // The game's own small map starts at 524.
  const float edge = s.At(496, 0).x, end = s.At(520, 0).x;
  s.list->AddRectFilled(ImVec2(0, 0), ImVec2(edge, size.y), s.Color(10, 10, 10, 226));
  s.list->AddRectFilledMultiColor(ImVec2(edge, 0), ImVec2(end, size.y), s.Color(10, 10, 10, 226), s.Color(10, 10, 10, 0),
                                  s.Color(10, 10, 10, 0), s.Color(10, 10, 10, 226));
}

}  // namespace look

// A window over the whole screen that the menus draw on.
bool BeginScreen(const char* name, const ImVec2& size) {
  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(size);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
  const bool open = ImGui::Begin(name, nullptr,
                                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                     ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoNav |
                                     ImGuiWindowFlags_NoBringToFrontOnFocus);
  ImGui::PopStyleVar(2);
  return open;
}

bool Pressed(std::initializer_list<ImGuiKey> keys, bool repeat) {
  for (ImGuiKey key : keys) {
    if (ImGui::IsKeyPressed(key, repeat)) return true;
  }
  return false;
}

}  // namespace bfbc2
