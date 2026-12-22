#pragma once

// The PC menus' own pages: the servers, hosting a match, friends, the profile, the game's files and the question before
// quitting. They open from the start menu (bfbc2_start_menu.cpp); the servers' page also over PS Restored's browser in a
// level. The game works on behind them.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include <imgui.h>

#include "bfbc2_form.h"
#include "bfbc2_host.h"
#include "bfbc2_install.h"
#include "bfbc2_net_list.h"
#include "bfbc2_ui_bridge.h"

namespace bfbc2 {

class MenuBackdrop;
class OnlineMode;

class PcPages {
 public:
  enum class Page { kNone, kServers, kHost, kFriends, kProfile, kFiles, kQuit, kCredits };

  explicit PcPages(OnlineMode& online) : online_(online) {}
  void Open(Page page);
  // The host page with Onslaught's maps, the matches that players host, or why a match did not start.
  void OpenOnslaught();
  void OpenMatches();
  void HostFailed();
  void Close();
  bool up() const { return page_ != Page::kNone; }
  // The question over the start menu; the other pages take the whole screen.
  bool question() const { return page_ == Page::kQuit; }

  // Once a frame, before the menus are drawn. in_menu: the game's main menu is up and nothing is over it.
  void Update(bool in_menu, bool dialog);
  // interactive: no question of the game's is over it.
  void Draw(ImGuiIO& io, MenuBackdrop* backdrop, bool interactive);
  // An entry of the game's main menu that a page wants chosen: part of its id ("psr-browse"), once.
  std::string TakeEntry();
  // Whether the game's main menu has an entry with this in its id.
  std::function<bool(const char*)> has_entry;
  // The files that are needed online and are not there; -1: the disc's own are not.
  static int FilesMissing();
  // The program before the game: only its files' page is there, and it cannot be left.
  void OnlyFiles();

 private:
  struct Shown;  // the stage and its inks
  void DrawServers(const Shown& c);
  void DrawPsRestored(const Shown& c, float top);
  void DrawMatches(const Shown& c, float top);
  // One of PS Restored's servers with its round, its teams and who plays there.
  void DrawLivePanel(const Shown& c, float x, float top, float w, const net::LiveServer& server);
  // A player's record in a column; returns its end.
  float DrawRecord(const Shown& c, float x, float y, float w, const net::Player& player, int lines, int weapons);
  void DrawServerPanel(const Shown& c, float top, const std::string& name, const std::string& map, const std::string& picture,
                       const std::string& mode, int players, int most, const std::vector<std::string>& lines);
  void DrawHost(const Shown& c);
  void DrawFriends(const Shown& c);
  void DrawProfile(const Shown& c);
  void DrawFiles(const Shown& c);
  // Who made this version, and whose work it stands on.
  void DrawCredits(const Shown& c);
  void DrawQuit(ImGuiIO& io, const Shown& c);
  void Note(std::string text, bool bad = false);
  void Back();
  void JoinMatch(const std::string& address, int port, const std::string& map, const std::string& sky, const std::string& name);
  void JoinPsRestored(const std::string& server);
  std::string MapName(const std::string& id) const;
  std::string LevelOf(const std::string& map, const std::string& mode) const;
  std::vector<UiBridge::Server> PsServers();

  OnlineMode& online_;
  Page page_ = Page::kNone;
  Form form_;
  float fade_ = 0;
  bool only_files_ = false;
  double leaving_ = 0;  // since when: the game's browser behind closes first
  std::string entry_;
  std::string note_;
  bool note_bad_ = false;
  double note_at_ = -100;

  // Servers
  int tab_ = 0;               // 0 PS Restored, 1 players' matches
  bool browser_was_ = false;
  int sort_ = 3, row_ = 0, match_row_ = 0;
  bool sort_down_ = true, hide_empty_ = false;
  std::string row_name_;
  net::MatchList matches_;
  net::LiveFeed feed_;       // PS Restored's servers with their players
  net::Live live_;
  uint32_t live_version_ = 0;
  double asked_ = -100;
  // What is joined: first the game's pages behind have to close.
  std::string join_server_, join_address_, join_map_, join_sky_, join_name_;
  double join_at_ = 0, joined_at_ = -100, browser_at_ = -100;
  std::string playing_on_;
  // A server that was chosen: not in its match yet, and whether its map began to load.
  std::string entering_;
  double entering_at_ = 0, back_at_ = -1;
  bool entering_loads_ = false, entering_asked_ = false;

  // Host
  host::Plan plan_;
  bool plan_read_ = false;
  std::string port_text_;
  int map_row_ = 0, map_kind_ = 0;

  // Friends
  net::Friends friends_;
  bool friends_read_ = false;
  std::string new_friend_;
  int friend_row_ = 0, met_row_ = 0;
  std::vector<std::string> met_;
  net::Friends me_;          // the own page there, kept nowhere
  uint32_t met_version_ = 0;

  // Profile
  std::string name_;
  bool name_changed_ = false;

  // Files
  int part_row_ = 0;
  uint32_t files_version_ = 0;
};

}  // namespace bfbc2
