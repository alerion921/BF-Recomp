#pragma once

// The PC menus' own pages: the servers, hosting a match, friends, the profile, the game's files and the question before
// quitting. They open from the start menu (bfbc2_start_menu.cpp); the servers' page also over PS Restored's browser in a
// level. The game works on behind them.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <imgui.h>

#include "bfbc2_armory.h"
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
  enum class Page { kNone, kServers, kHost, kFriends, kProfile, kFiles, kQuit, kCredits, kTogether, kCompare, kMasters, kPlayers, kAdmin };

  explicit PcPages(OnlineMode& online) : online_(online) {}
  void Open(Page page);
  // The host page with Onslaught's maps, the matches that players host, or why a match did not start.
  void OpenOnslaught();
  void OpenHost();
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
  enum class FriendState { kSelf, kAdded, kAvailable };
  FriendState MatchFriend(std::string_view name) const;
  bool AddMatchFriend(std::string_view name);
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
  void DrawHistory(const Shown& c);
  void RefreshHistory();
  void DrawFriends(const Shown& c);
  // The friends to play with, where they play, and the servers to meet on.
  void DrawPlayers(const Shown& c);
  std::vector<UiBridge::PlayerCard> cards_;
  int card_row_ = 0;
  // What the host of the match can do with it, while he plays.
  void DrawAdmin(const Shown& c);
  void Tell(const std::string& order);
  bool own_background_ = false;    // he plays on the server that this program runs in the background
  bool joined_match_ = false;      // he plays on a player's server
  bool own_entered_ = false;       // and its match was there
  bool admin_from_players_ = false;
  int admin_map_ = 0;
  double cards_at_ = 0, admin_set_at_ = -100;
  struct AdminNow {
    int bots = 0, skill = 1, tickets = 100;
    bool locked = false;
  } admin_;
  void DrawTogether(const Shown& c);
  // The own record beside the friends'.
  void DrawCompare(const Shown& c);
  // The master servers that are kept: added, changed, deleted, and the one that is used.
  void DrawMasters(const Shown& c);
  void DrawFriendRow(const Shown& c, const net::Player& f, float x, float y, bool here, ImU32 ink, bool busy);
  void DrawProfile(const Shown& c);
  void DrawFiles(const Shown& c);
  // Who made this version, and whose work it stands on.
  void DrawCredits(const Shown& c);
  void DrawQuit(ImGuiIO& io, const Shown& c);
  void Note(std::string text, bool bad = false);
  // A question over the page; done gets the number of the button. The last one is the way out.
  // The master server's address with how it answers; on the host page and beside the matches.
  void MasterField(const Shown& c, float x, float y, float w);
  void ReadPlan();
  void UseMaster(const std::string& master);
  void AskMatches();
  void SaveAdded();
  void StartHosting(host::Where access, bool dedicated);
  void Question(std::string title, std::string text, std::vector<std::string> buttons, std::function<void(int)> done);
  void DrawQuestion(ImGuiIO& io, const Shown& c);
  void Back();
  bool CheckCapacity(int slots);
  void JoinMatch(const std::string& address, int port, const std::string& map, const std::string& sky, const std::string& name, int rate,
                 const std::string& weapons, const std::string& weapon_contents = {}, int hardcore = -1, int friendly_fire = -1);
  void JoinPsRestored(const std::string& server);
  std::string MapName(const std::string& id) const;
  std::string RotationName(const std::string& id) const;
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
  struct Asked {
    std::string title, text;
    std::vector<std::string> buttons;
    std::function<void(int)> done;
  } ask_;
  Form ask_form_;

  // Servers
  int tab_ = 0;               // 0 PS Restored, 1 players' matches
  bool browser_was_ = false;
  int sort_ = 3, row_ = 0, match_row_ = 0;
  bool sort_down_ = true, hide_empty_ = false;
  std::string row_name_;
  net::MatchList matches_;
  std::vector<std::string> added_;      // servers by address, Games\bfbc2\servers.txt
  bool added_read_ = false;
  std::string new_server_, master_asked_;
  std::vector<std::string> masters_;    // to choose from, Games\bfbc2\masters.txt
  net::MasterCheck master_check_;
  Page masters_from_ = Page::kHost;     // where the list of them was opened
  std::string master_text_, master_old_;  // what is typed; the one that it changes, or empty for a new one
  int master_row_ = 0;
  double masters_at_ = -100;
  net::LiveFeed feed_;       // PS Restored's servers with their players
  net::Live live_;
  uint32_t live_version_ = 0;
  double asked_ = -100;
  // What is joined: first the game's pages behind have to close.
  std::string join_server_, join_address_, join_map_, join_sky_, join_name_, join_weapons_, join_contents_;
  int join_rate_ = 0, join_hardcore_ = -1, join_friendly_fire_ = -1;
  bool rules_entered_ = false;
  double join_at_ = 0, joined_at_ = -100, browser_at_ = -100;
  std::string playing_on_;
  // A server that was chosen: not in its match yet, and whether its map began to load.
  std::string entering_;
  double entering_at_ = 0, back_at_ = -1;
  bool entering_loads_ = false, entering_asked_ = false;

  // Host
  host::Plan plan_;
  std::optional<host::Plan> pending_match_;
  std::future<std::optional<armory::Selection>> preparing_match_;
  bool plan_read_ = false;
  std::string port_text_;
  int map_row_ = 0, map_kind_ = 0, map_game_ = 0, map_size_ = 0;
  enum class HostTab { kQuick, kRules, kNetwork, kProgress, kHistory };
  HostTab host_tab_ = HostTab::kQuick;
  bool history_dedicated_ = false;
  std::vector<host::RankedPlayer> history_;
  std::string history_search_, history_error_;
  int history_row_ = 0;
  std::vector<std::string> match_maps_;  // of the plan, before Onslaught's took their place
  double onslaught_at_ = -1;             // when the game's Onslaught page was left for the host page

  // Friends
  net::Friends friends_;
  bool friends_read_ = false;
  std::string new_friend_;
  int friend_row_ = 0, met_row_ = 0;
  std::vector<std::string> met_;
  net::Friends me_;          // the own page there, kept nowhere
  uint32_t met_version_ = 0;

  // Playing together
  int together_row_ = 0, compare_row_ = 0;
  double refused_at_ = -1;   // PS Restored refused the name: since when its box is gone
  bool refused_ = false;     // in this run, with the key that is in use
  int key_look_ = 0;         // 1: the other installations are looked through; 2: what they have was shown
  size_t key_at_ = 0;        // the one that is asked about
  bool compare_on_ = false;  // two records side by side
  std::string place_;        // the server chosen to play on

  // Profile
  std::string name_, tag_;
  bool name_changed_ = false, tag_read_ = false;
  std::vector<std::string> names_;
  net::Friends taken_;       // whether PS Restored has a player with the name that is typed
  std::string taken_name_, key_name_;
  std::string import_;       // a name that is taken once its keys on this PC are looked through
  double typed_at_ = 0;

  // Files
  int part_row_ = 0;
  uint32_t files_version_ = 0;
};

}  // namespace bfbc2
