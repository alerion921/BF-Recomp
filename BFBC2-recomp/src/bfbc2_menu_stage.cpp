#include "bfbc2_menu_stage.h"

#include <algorithm>
#include <utility>
#include <vector>

#include <imgui_internal.h>

#include "bfbc2_game_text.h"
#include "bfbc2_kits.h"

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
    {"PC_SEAT_FREE", "Free"},
    {"PC_KILLS_TO_WIN", "Kills to win"},
    {"PC_MOUSE", "Mouse"},
    {"VEHICLE_HINT_CHANGE_POSITION", "Change seat"},
    {"TOOLTIP_SP_01_CROUCH", "Crouch"},
    {"TOOLTIP_SP_01_LOOK", "Look around"},
    {"TOOLTIP_SP_01_SPRINT", "Sprint"},
    {"TOOLTIP_SP_01_JUMP", "Jump"},
    {"TOOLTIP_SP_01_RELOAD", "Reload"},
    {"PC_LOCKING", "Locking on"},
    {"PC_NO_CHARGE", "No charge placed"},
    {"PC_VICTORY", "Victory"},
    {"PC_DEFEAT", "Defeat"},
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
    {"PC_MATCH_MENU", "Match menu"},
    {"PC_OPTIONS", "Options"},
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
    {"PC_NEXT_MAP", "Next map"},
    {"PC_ROUND", "Round"},
    {"PC_ROUND_SCORE", "This round"},
    {"PC_SERVER_BROWSER", "Server browser"},
    {"MENU_HOST_GAME", "Host game"},
    {"MENU_HOST_ONSLAUGHT", "Host with more settings"},
    {"PC_MORE_SETTINGS", "More settings"},
    {"PC_MORE_SETTINGS_WHY", "This match runs on the online service, which only takes what is on this page. More settings hosts it on this PC: "
                             "difficulty, the enemies' health, time of day, everything unlocked and more."},
    {"MENU_FRIENDS_LIST", "Friends"},
    {"MENU_PROFILE", "My profile"},
    {"MENU_GAME_FILES", "Game files"},
    {"PC_DEPLOY", "Deploy"},
    {"PC_LOADOUT", "Loadout"},
    {"PC_LOADOUT_USE", "Use this loadout"},
    {"BUTTON_EULA_ACCEPT", "Accept"},
    {"BUTTON_EDIT", "Edit"},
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
    {"PC_CREDITS", "BFBC2 Remastered credits"},
    {"MENU_EXTRAS_CREDITS_VIETNAM", "Vietnam credits"},
};

// ---- What the entries do

struct HintText {
  const char *key, *text;
};
constexpr HintText kHints[] = {
    // The start menu's headings
    {"MAINMENU_SP", "The campaign: go on, start over, choose a mission or look at what you have found."},
    {"MAINMENU_MP", "Play against others: the servers, quick play, a match of your own, your friends and your soldier."},
    {"MAINMENU_COOP", "Onslaught: up to four players together against the computer's soldiers."},
    {"MAINMENU_NAM", "The Vietnam expansion: its own maps, weapons and vehicles."},
    {"MAINMENU_EXTRAS", "The credits and other extras of the game."},
    {"MAINMENU_SETTINGS", "Graphics, sound, mouse and keyboard, vehicles and everything the launcher can set."},
    {"MAINMENU_QUIT", "Close the game. You are asked first."},
    {"MENU_PROFILE", "Your name, rank and record. The player name is changed here."},
    {"MENU_GAME_FILES", "What is installed and what is missing. The game's ISO, DLC and updates are installed from here."},
    // Campaign
    {"MENU_SP_RESUME_GAME", "Go on with the campaign from your last checkpoint."},
    {"MENU_SP_NEW_GAME", "Start the campaign from the first mission. You choose how hard it is."},
    {"MENU_SP_MY_CAMPAIGN", "Play any mission that you have reached, with what you have found in it."},
    {"MENU_MY_CAMPAIGN", "Play any mission that you have reached, with what you have found in it."},
    {"MENU_SP_COLLECTIBLES", "The weapons and M-COM stations that you have found, mission by mission."},
    {"VERTICAL_COLLECTABLES", "The weapons and M-COM stations that you have found, mission by mission."},
    // Multiplayer
    {"PC_SERVER_BROWSER", "All the servers of PS Restored with map, mode, players and ping, and the matches that players host."},
    {"MENU_MP_PLAY_NOW", "Choose a mode, and the game finds a server with room for you."},
    {"MENU_PLAY_NOW", "Choose a mode, and the game finds a server with room for you."},
    {"MENU_HOST_ONSLAUGHT", "Onslaught on this PC with your own difficulty, enemies' health, time of day and rules. Alone, for your network or for the internet."},
    {"MENU_HOST_GAME", "Host a match of your own: maps, players, rules and time of day. Alone, for your network or for the internet."},
    {"MENU_FRIENDS_LIST", "Who of your friends plays, and where. Join them, or add players that you met."},
    {"MENU_MP_PLAY_WITH_FRIEND", "The game's own lobby, to get a squad together before a match."},
    {"MENU_PLAY_WITH_FRIENDS", "The game's own lobby, to get a squad together before a match."},
    {"MENU_PRIVATE_TEAM_MATCH", "A private match between two teams that you set up."},
    {"MENU_MP_WNG", "Every weapon, gadget and kit: what you have, and how many points the next one takes."},
    {"MENU_WEAPONS_AND_GADGETS", "Every weapon, gadget and kit: what you have, and how many points the next one takes."},
    {"MENU_MP_STATS", "Your record: score, kills, weapons, vehicles, awards and dog tags."},
    {"MENU_YOUR_STATS", "Your record: score, kills, time played and what you use most."},
    {"MENU_VEHICLE_STATS", "How you do with each vehicle."},
    {"MENU_AWARDS", "The pins, insignias and stars that you have won, and what the others take."},
    {"MENU_DOGTAGS", "The dog tags that you took from others with the knife."},
    {"MENU_MP_LEADERBOARDS", "Where you stand among all the players."},
    {"MENU_LEADERBOARDS", "Where you stand among all the players."},
    // Onslaught
    {"MENU_COOP_FIND", "Join other players in an Onslaught match."},
    {"MENU_COOP_PRIVATE", "Onslaught with only those that you invite."},
    {"MENU_COOP_PUBLIC", "Open an Onslaught match that everybody can join."},
    {"MENU_COOP_LEADERBOARDS", "The best times of all the squads in Onslaught."},
    // Extras
    {"MENU_EXTRAS_CREDITS", "Who made Battlefield: Bad Company 2."},
    {"PC_CREDITS", "Who made this version, and the projects it was built on. With links to their pages."},
    {"MENU_EXTRAS_CREDITS_VIETNAM", "Who made the Vietnam expansion."},
    // Files
    // In a match or a mission
    {"MENU_TITLE_RESUME", "Back to the game."},
    {"MENU_TITLE_RESTART_CHECKPOINT", "Play on from the last checkpoint. What you did since then is lost."},
    {"MENU_TITLE_RESTART_MISSION", "Play this mission from its start."},
    {"MENU_TITLE_COLLECTABLES", "The weapons and M-COM stations of this mission that you have found."},
    {"MENU_TITLE_OPTIONS", "Graphics, sound, mouse and keyboard. Most changes show at once."},
    {"MENU_TITLE_MAIN_QUIT", "Leave the mission. The campaign goes on from the last checkpoint."},
    {"MENU_TITLE_SQUAD", "See the squads, change yours or start a new one."},
    {"MENU_TITLE_SCOREBOARD", "Both teams with their score, kills and deaths."},
    {"MENU_TITLE_SUICIDE", "Your soldier dies, and you deploy again somewhere else."},
    {"MENU_TITLE_QUIT_TO_MAIN_MENU", "Leave this server and go back to the main menu."},
    // Our own pages
    {"servers/tab0", "The servers of PS Restored, with who plays on them now."},
    {"servers/tab1", "Servers that PS Restored does not list: in your network, on a master server, and the ones that you add."},
    {"servers/new_server", "The address of somebody's server. It stays on your list."},
    {"servers/master", "Which list of players' servers is asked. The arrows go through the ones that you keep."},
    {"servers/masters", "Add, change or delete master servers."},
    {"servers/servers", "Enter or a double click joins the server. At the right: the round, the teams and its players."},
    {"servers/matches", "Enter or a double click joins the match. LAN: in your own network. Online: for everybody on the internet."},
    {"host/hosttab0", "Choose who can join, set up teams and pick your map rotation."},
    {"host/hosttab1", "Adjust gameplay, network settings and master server listing."},
    {"host/hosttab2", "Choose how players unlock gear and earn XP on this host."},
    {"host/hosttab3", "Find a saved player and manage their rank on this PC."},
    {"host/gear_summary", "Open Progression to change gear access and XP rate."},
    {"host/history_host", "Switch between saved player lists without changing your next match."},
    {"host/xp", "100% awards normal XP. Pause to play without gaining ranks."},
    {"host/bots", "Bots fill open slots on each team until it reaches this many players."},
    {"host/weapons", "Choose the kits and weapons available for this rotation."},
    {"host/name", "The name that others see in the list."},
    {"host/port", "The UDP port of your server. For players from the internet it has to be open in your router."},
    {"host/where_runs", "In this game: you play in it, and it ends with you. In the background: a program of its own without a picture. It goes on when you leave the match, and stops when you close the game."},
    {"host/where", "Only you on this PC, or everybody who can reach it. For a game of your own and for a server in the background."},
    {"host/master", "Optional: the list that others can find your server on; the arrows go through the ones that you keep. You are asked when it starts. The game's port and UDP 19432 have to be open in your router."},
    {"host/masters", "Add, change or delete master servers."},
    {"masters/masters", "Enter uses this master server for your matches and for Players' matches."},
    {"masters/address", "The IP address or domain name, with :port behind it when it has one."},
    {"masters/none", "Your matches are on no list, and Players' matches shows your network and the servers that you added."},
    {"host/players", "How many can play at the same time."},
    {"host/first", "The round starts when this many players are there."},
    {"host/tickets", "Of the map's own number of tickets. More is a longer round."},
    {"host/rate", "How often each player hears from the server. 60: the match itself runs at 60 steps a second instead of 30. Everybody who joins needs this version of the game."},
    {"host/sky", "The light and weather for everybody who joins with this program. Others see the map's own."},
    {"host/destruction", "Whether buildings and cover can be destroyed."},
    {"host/unlocks", "Choose ranked unlocks or give everyone all gear for one session."},
    {"host/spotting", "Whether enemies can be spotted while aiming through a scope."},
    {"host/kicks", "Whoever kills this many of the own team has to leave."},
    {"host/maps", "Enter puts a map on the list or takes it off. They are played in the order in which you chose them."},
    {"host/kind", "Show only the maps of one mode."},
    {"host/start", "Start with these maps and settings. Temporary gear access ends when the host stops."},
    {"host/start_dedicated", "Host for Remastered players without restarting or changing your saved host type. Restart in Remastered mode to join it yourself."},
    {"host/join_own", "Play on the server that runs on this PC."},
    {"host/stop", "Ends the server. Whoever plays on it is disconnected."},
    {"friends/friends", "Enter goes to the server where this friend plays."},
    {"friends/new", "Type a name as it is on PS Restored, then Enter."},
    {"friends/add", "Puts the name on your list."},
    {"friends/met", "Enter puts this player on your list."},
    {"friends/join", "Goes to the server where this friend plays, or was seen last."},
    {"friends/together", "Who plays now and where, and the servers to meet on."},
    {"together/friends", "Enter goes to the server where this friend plays."},
    {"together/place", "PS Restored's servers. Enter joins the chosen one."},
    {"together/join", "Goes to the server where this friend plays now."},
    {"compare/compare", "You and the players of your friends' list. Enter puts the chosen one's record beside yours."},
    {"profile/name", "The name that others see. Up to 15 letters, numbers, spaces, - and _."},
    {"profile/save", "Keeps the name. It is used from the next start on."},
    {"profile/restart", "Closes the game and starts it again."},
    {"profile/stats", "The game's own pages with your score, awards and dog tags."},
    {"profile/unlocks", "Every weapon, gadget and kit, and what the next one takes."},
    {"profile/friends", "Who of your friends plays, and where."},
    {"profile/tag", "Up to three letters or numbers that stand before your name in a match."},
    {"profile/set_tag", "Gives the game this clan tag. An empty one takes it away."},
    {"profile/key", "For a name that you have played with elsewhere: the file userdata\\plugins\\454108A8\\console.key of that installation."},
    {"profile/name0", "Play with this name again, or delete it."},
    {"profile/name1", "Play with this name again, or delete it."},
    {"profile/name2", "Play with this name again, or delete it."},
    {"profile/name3", "Play with this name again, or delete it."},
    {"credits/own", "Opens our page on GitHub in your browser."},
    {"credits/base", "Opens the project's page on GitHub in your browser."},
    {"credits/reborn", "Opens the project's page on GitHub in your browser."},
    {"SERVER ADMIN", "Maps, players and bots of your own server. Only you, the host, see this."},
    {"players/admin", "Maps, players and bots of your own server. Only you, the host, see this."},
    {"admin/roster", "Choose a player. Enter kicks the chosen one."},
    {"admin/kick", "The player has to leave the match, and can join again."},
    {"admin/ban", "The player has to leave, and cannot come back until your server ends."},
    {"admin/team", "Puts the player on the other side when there is room. The soldier dies, as when one changes sides."},
    {"admin/respawn", "For somebody who is stuck: the soldier dies and spawns again."},
    {"admin/next", "Ends the round and loads the next map of your list."},
    {"admin/restart", "Ends the round and loads the same map again."},
    {"admin/map", "A map of your list."},
    {"admin/play", "Ends the round and loads the chosen map. The list goes on from there."},
    {"admin/bots", "Bots fill each side up to this many players. It counts at once."},
    {"admin/skill", "How well the bots fight. It counts at once."},
    {"admin/tickets", "Of the map's own number of tickets, from the next round on."},
    {"admin/lock", "Kept out: whoever plays now can stay and come back, and nobody else gets in."},
    {"files/parts", "What each file is for, and where it is, stands at the right."},
    {"files/iso", "Choose your disc image of the game. It is unpacked here, and your ISO stays as it is."},
    {"files/dlc", "Choose one or more files: packages, archives or the title update."},
    {"files/folder", "Everything in the folder that the game can use is found and installed."},
    {"files/cancel", "Stops the installation. What is finished stays."},
    {"files/restart", "What was installed is used after a restart."},
    {"files/starter", "Builds updates and the plugin into the game. Red: there is nothing to add."},
};

}  // namespace

std::string MenuHint(std::string_view key) {
  if (key.starts_with('@')) key.remove_prefix(1);
  for (const auto& [name, text] : kHints) {
    if (key == name) return text;
  }
  return {};
}

std::string MenuText(std::string_view key) {
  if (std::string text = game_text::Find(key); !text.empty()) return text;
  for (const auto& [name, text] : kNames) {
    if (key == name) return text;
  }
  if (std::string text = kits::DescribeKey(key); !text.empty()) return text;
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
    // What a class carries is a list, and some of its items are keys (ABBR_Defib).
    for (size_t at = text.find("ABBR_"); at != std::string::npos; at = text.find("ABBR_", at + 1)) {
      const size_t end = std::min(text.find(',', at), text.size());
      if (const std::string words = game_text::Find(std::string_view(text).substr(at, end - at)); !words.empty()) {
        text.replace(at, end - at, words);
      }
    }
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
  s.Box(x, y, w, h, s.Color(255, 255, 255, over ? 40 : 18));
  if (over) s.Box(x, y, w, h, s.Color(236, 140, 22, 84));
  if (here || over) s.Box(x, y, 4, h, InkOf(s).orange);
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

void KitSign(const Stage& s, float x, float y, int kit, ImU32 color, float size) {
  ImDrawList* list = s.list;
  const auto at = [&](float dx, float dy) { return s.At(x + dx * size, y + dy * size); };
  const auto box = [&](float dx, float dy, float w, float h) { s.Box(x + dx * size, y + dy * size, w * size, h * size, color); };
  const float unit = s.scale * size, line = 1.6f * unit;
  if (kit < 0) {
    list->AddLine(at(-3.5f, -3.5f), at(3.5f, 3.5f), color, line);
    list->AddLine(at(-3.5f, 3.5f), at(3.5f, -3.5f), color, line);
  } else if (kit == 4) {  // medic: a cross
    box(-1.6f, -5, 3.2f, 10);
    box(-5, -1.6f, 3.4f, 3.2f);
    box(1.6f, -1.6f, 3.4f, 3.2f);
  } else if (kit == 2) {  // recon: a sight
    list->AddCircle(at(0, 0), 3.8f * unit, color, 0, line);
    list->AddLine(at(-6, 0), at(-2, 0), color, line);
    list->AddLine(at(2, 0), at(6, 0), color, line);
    list->AddLine(at(0, -6), at(0, -2), color, line);
    list->AddLine(at(0, 2), at(0, 6), color, line);
  } else if (kit == 1) {  // engineer: a spanner
    list->AddLine(at(-4, 4), at(2, -2), color, 2.4f * unit);
    list->PathArcTo(at(2.6f, -2.6f), 3 * unit, -0.1f, 4.8f);
    list->PathStroke(color, 0, 2 * unit);
  } else if (kit == 3) {  // specialist: a lightning bolt
    list->AddTriangleFilled(at(2.6f, -6.2f), at(-2.8f, 0.4f), at(0.6f, 0.4f), color);
    list->AddTriangleFilled(at(-2.6f, 6.2f), at(2.8f, -0.4f), at(-0.6f, -0.4f), color);
  } else {  // assault: a bolt
    const ImVec2 upper[] = {at(2, -6.4f), at(0.3f, -1), at(0.6f, 1), at(-3.6f, 1)}, lower[] = {at(-2, 6.4f), at(-0.3f, 1), at(-0.6f, -1), at(3.6f, -1)};
    list->AddTriangleFilled(upper[0], upper[1], upper[3], color);
    list->AddTriangleFilled(upper[1], upper[2], upper[3], color);
    list->AddTriangleFilled(lower[0], lower[1], lower[3], color);
    list->AddTriangleFilled(lower[1], lower[2], lower[3], color);
  }
}

void Arrow(const Stage& s, float x, float y, bool right, ImU32 color) {
  const float d = right ? 5.0f : -5.0f;
  s.list->AddTriangleFilled(s.At(x + d, y), s.At(x - d, y - 6), s.At(x - d, y + 6), color);
}

void Field(const Stage& s, float x, float y, float w, const std::string& name, const std::string& text, const LineEdit* edit,
           bool over, const std::string& hint) {
  const Ink ink = InkOf(s);
  if (!name.empty()) Fit(s, x, y, w, Upper(name), 15, edit ? ink.orange : ink.grey);
  y += name.empty() ? 0 : 22;
  s.Box(x, y, w, 36, s.Color(0, 0, 0, 150));
  s.Box(x, y, w, 36, s.Color(255, 255, 255, over ? 34 : 14));
  s.Box(x, y + 34, w, 2, edit || over ? ink.orange : s.Color(255, 255, 255, 70));
  if (text.empty() && !edit) {
    Words(s, x + 12, y, w - 24, 34, hint, ink.faint);
    return;
  }
  const size_t first = edit ? std::min(edit->first, text.size()) : 0;
  std::string shown = text.substr(first);
  while (!shown.empty() && s.Width(shown, kText) > w - 26) shown.pop_back();
  const auto place = [&](size_t at) {
    return x + 12 + s.Width(shown.substr(0, std::min(at > first ? at - first : 0, shown.size())), kText);
  };
  const bool some = edit && edit->at != edit->mark;
  if (some) {
    const float from = place(std::min(edit->at, edit->mark)), to = place(std::max(edit->at, edit->mark));
    s.Box(from, y + 5, to - from, 25, ink.orange);
  }
  s.Write(x + 12, y + 7, shown, kText, ink.white);
  if (some) {
    // The selected letters are dark, as on every chosen plate.
    const size_t from = std::max(std::min(edit->at, edit->mark), first) - first, to = std::max(edit->at, edit->mark) - first;
    if (from < shown.size()) s.Write(place(first + from), y + 7, shown.substr(from, to - from), kText, ink.dark);
  }
  if (edit && !some && std::fmod(ImGui::GetTime() - edit->moved, 1.0) < 0.55) s.Box(place(edit->at) + 0.5f, y + 7, 2, 20, ink.white);
}

void Busy(const Stage& s, const std::string& text) {
  const Ink ink = InkOf(s);
  const std::string words = Upper(text);
  const float w = std::clamp(s.Width(words, 20) + 60, 320.0f, 700.0f), h = 92, x = 640 - w * 0.5f, y = 360 - h * 0.5f;
  s.Box(x, y, w, h, s.Color(10, 10, 10, 236));
  s.Box(x, y, w, 3, ink.orange);
  Fit(s, x + 24, y + 22, w - 48, words, 20, ink.white, 'c');
  Progress(s, x + 24, y + 62, w - 48, -1);
}

void Progress(const Stage& s, float x, float y, float w, float part) {
  s.Box(x, y, w, 7, s.Color(255, 255, 255, 50));
  float from = 0, to = std::clamp(part, 0.0f, 1.0f);
  if (part < 0) {
    const float t = float(std::fmod(ImGui::GetTime() * 0.7, 1.0));
    from = std::max(0.0f, t * 1.3f - 0.3f);
    to = std::min(1.0f, t * 1.3f);
  }
  s.Box(x + w * from, y, w * (to - from), 7, InkOf(s).orange);
}

void Tick(const Stage& s, float x, float y, bool on, bool here) {
  const Ink ink = InkOf(s);
  s.Box(x, y, 18, 18, here ? ink.dark : s.Color(255, 255, 255, 60));
  s.Box(x + 2, y + 2, 14, 14, s.Color(20, 20, 20));
  if (on) s.Box(x + 4, y + 4, 10, 10, ink.orange);
}

// Where the prompts of this frame end.
static float g_prompts_end = kLeft;

void Hint(const Stage& s, const std::string& title, const std::string& text) {
  const float start = std::max(kRight - kSide, std::exchange(g_prompts_end, kLeft) + 10), w = kRight - start;
  if (text.empty() || w < 220) return;
  const Ink ink = InkOf(s);
  constexpr float y = kPromptY - 8, h = 70, pad = 14;
  s.Box(start, y, w, h, s.Color(10, 10, 10, 224));
  s.Box(start, y, 4, h, ink.orange);
  Fit(s, start + pad + 4, y + 7, w - 2 * pad, Upper(title), 14, ink.orange);
  // Two lines; smaller when it is more.
  ImFont* font = Stage::Font(false);
  float size = 15.5f;
  while (size > 11 && font->CalcTextSizeA(size * s.scale, FLT_MAX, (w - 2 * pad) * s.scale, text.c_str()).y / s.scale > h - (title.empty() ? 16 : 29)) size -= 1.5f;
  s.WriteWrapped(start + pad + 4, y + (title.empty() ? 14 : 26), w - 2 * pad, text, size, ink.white);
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
    g_prompts_end = area.x + area.z;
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

bool TypeInto(const Stage& s, ImGuiIO& io, look::LineEdit& edit, float x, float w, float mx, bool press, std::string& text,
              size_t most, bool (*allowed)(char), bool secret) {
  // The window gives characters only while somebody asks for them.
  ImGui::GetCurrentContext()->PlatformImeData.WantTextInput = true;
  const float room = w - 26;
  const auto width = [&](size_t from, size_t to) {
    return s.Width(secret ? std::string(to - from, '*') : text.substr(from, to - from), look::kText);
  };
  size_t &at = edit.at, &mark = edit.mark;
  at = std::min(at, text.size());
  mark = std::min(mark, text.size());
  edit.first = std::min(edit.first, text.size());
  const size_t was = at;
  bool changed = false;

  // The pointer.
  const auto under = [&] {
    size_t to = edit.first;
    while (to < text.size() && x + 12 + (width(edit.first, to) + width(edit.first, to + 1)) * 0.5f < mx) ++to;
    return to;
  };
  if (press) {
    at = under();
    if (!io.KeyShift) mark = at;
    edit.drag = true;
    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) mark = 0, at = text.size(), edit.drag = false;
  } else if (edit.drag) {
    if (!io.MouseDown[0]) {
      edit.drag = false;
    } else if (io.MouseDelta.x != 0 || io.MouseDelta.y != 0) {
      at = under();
      if (mx < x + 6 && at > 0) --at;
    }
  }

  const bool control = io.KeyCtrl && !io.KeyAlt;  // AltGr is both
  const auto cut = [&] {
    if (at == mark) return false;
    const size_t from = std::min(at, mark);
    text.erase(from, std::max(at, mark) - from);
    at = mark = from;
    return changed = true;
  };
  const auto add = [&](unsigned c) {
    if (c < 32 || c > 126 || (allowed && !allowed(char(c)))) return;
    (void)cut();
    if (text.size() >= most) return;
    text.insert(at, 1, char(c));
    mark = ++at;
    changed = true;
  };
  const auto word = [&](bool right) {
    size_t to = at;
    if (right) {
      while (to < text.size() && text[to] != ' ') ++to;
      while (to < text.size() && text[to] == ' ') ++to;
    } else {
      while (to > 0 && text[to - 1] == ' ') --to;
      while (to > 0 && text[to - 1] != ' ') --to;
    }
    return to;
  };
  const auto go = [&](size_t to) {
    at = to;
    if (!io.KeyShift) mark = at;
    edit.moved = ImGui::GetTime();
  };
  if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, true)) go(at != mark && !io.KeyShift ? std::min(at, mark) : control ? word(false) : at ? at - 1 : 0);
  if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, true)) go(at != mark && !io.KeyShift ? std::max(at, mark) : control ? word(true) : std::min(at + 1, text.size()));
  if (ImGui::IsKeyPressed(ImGuiKey_Home, false)) go(0);
  if (ImGui::IsKeyPressed(ImGuiKey_End, false)) go(text.size());
  if (control) {
    if (ImGui::IsKeyPressed(ImGuiKey_A, false)) mark = 0, at = text.size();
    const bool takes = ImGui::IsKeyPressed(ImGuiKey_X, false);
    if ((takes || ImGui::IsKeyPressed(ImGuiKey_C, false)) && at != mark && !secret) {
      ImGui::SetClipboardText(text.substr(std::min(at, mark), std::max(at, mark) - std::min(at, mark)).c_str());
      if (takes) (void)cut();
    }
    if (ImGui::IsKeyPressed(ImGuiKey_V, false)) {
      if (const char* paste = ImGui::GetClipboardText()) for (; *paste; ++paste) add(static_cast<unsigned char>(*paste));
    }
  } else {
    for (int i = 0; i < io.InputQueueCharacters.Size; ++i) add(unsigned(io.InputQueueCharacters[i]));
  }
  if (ImGui::IsKeyPressed(ImGuiKey_Backspace, true) && !cut() && at > 0) {
    const size_t from = control ? word(false) : at - 1;
    text.erase(from, at - from);
    at = mark = from;
    changed = true;
  }
  if (ImGui::IsKeyPressed(ImGuiKey_Delete, true) && !cut() && at < text.size()) {
    text.erase(at, (control ? word(true) : at + 1) - at);
    mark = at;
    changed = true;
  }
  if (at != was || changed) edit.moved = ImGui::GetTime();

  // The caret stays in sight, and no room is left empty at the end.
  if (at < edit.first) edit.first = at;
  while (edit.first < at && width(edit.first, at) > room) ++edit.first;
  while (edit.first > 0 && width(edit.first - 1, text.size()) <= room) --edit.first;
  return changed;
}

// A window over the whole screen that the menus draw on.
bool BeginScreen(const char* name, const ImVec2& size, bool mouse) {
  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(size);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
  const bool open = ImGui::Begin(name, nullptr,
                                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                     ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoNav |
                                     ImGuiWindowFlags_NoBringToFrontOnFocus |
                                     (mouse ? 0 : ImGuiWindowFlags_NoMouseInputs));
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
