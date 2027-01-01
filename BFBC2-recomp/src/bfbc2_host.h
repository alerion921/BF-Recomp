#pragma once
#include "bfbc2_capacity.h"

// A match of one's own: what the host page (bfbc2_pc_pages.cpp) sets, and the dedicated server that runs beside the
// game. That server is this same program without a picture, sound and player (--bfbc2.server=true; the game's side of
// it is bfbc2_server.cpp), with a folder of its own: Games\bfbc2\server.

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace bfbc2::host {

enum class Where { kThisPc, kLan, kInternet };
enum class Rule { kGame, kOn, kOff };  // kGame: as the game has it

struct Plan {
  std::string name = "BC2 Server";
  std::vector<std::string> maps;   // level folders, MP_001; played in turn
  bool dedicated = false;          // a program of its own in the background
  Where where = Where::kLan;
  int port = 19567, beacon = 19432;
  int players = 24, start = 1;     // at most; and how many a round waits for
  int tickets = 100;               // of the map's own, in percent
  int rate = 0;                    // updates a second to each player, 0: the game's; 60: the match itself runs at 60 then
  int xp = 100;                    // earned points for rank and unlocks, in percent of the game's
  std::string sky = "map";         // kSkies
  std::string weapons = "maps";    // WeaponSets: who the kits and their weapons come from
  std::string master;              // the master server that lists it, as it was typed; empty: the usual one
  bool hardcore = false;
  Rule friendly_fire = Rule::kGame;
  Rule destruction = Rule::kGame, spotting = Rule::kGame, unlocks = Rule::kOff;
  int difficulty = 1;              // Onslaught's: casual, normal, hard, hardcore
  int enemy_health = 100;          // Onslaught's enemies', in percent of the difficulty's
  int kicks = 0;                   // team kills until a kick, 0: the game's
  int bots = 8;                    // computer players fill each side up to so many, 0: none; not in Onslaught
  int bot_skill = 1;               // easy, normal, hard, expert
  bool infantry_only = false;      // no vehicles: nobody enters one, bots stay on foot
};

// The light that a match has for everybody with this program: the game itself has no setting for the time of day.
struct Sky {
  const char *id, *name;
  double sun, fog;
  const char *clouds, *sky, *rain;
};
const std::vector<Sky>& Skies();

// The armies and weapons that a hosted map can be played with: the map's own, and the sets of the games whose maps
// can be hosted on it (bfbc2_armory.cpp).
struct WeaponSet {
  const char *id, *name;
};
const std::vector<WeaponSet>& WeaponSets();

Plan Load(const std::filesystem::path& file);
bool Save(const std::filesystem::path& file, const Plan& plan);
std::filesystem::path PlanFile();        // the host page's
Plan PlanFromSettings();                 // --online_host_map and the rest of the launcher's
std::string CleanServerName(std::string_view name);
std::string MasterUrl();                 // the list for servers of players (PS Restored takes none); empty: none is used
std::string MasterName(const std::string& url);  // its machine alone, to show
inline constexpr const char* kUsualMaster = "127.0.0.1:27787";  // for whoever typed none; empty: none
inline constexpr const char* kNoMaster = "none";                // Plan::master when none is wanted
std::string MasterAddress(std::string typed);    // the whole address of its api.php; empty: none
// The ones that are kept to choose from, Games\bfbc2\masters.txt.
std::vector<std::string> Masters();
void SaveMasters(const std::vector<std::string>& masters);
// Onslaught is for four.
int PlayersOf(const Plan& plan);
bool LargeMatches();
bool RestartForCapacity(bool large);
bool Onslaught(const Plan& plan);
bool SquadMatch(const Plan& plan);

// The settings file's lines for a plan.
std::vector<std::string> Directives(const Plan& plan);
// Tells the game module about it (UiBridge::hosting).
void Publish(const Plan& plan);

// ---- This process is the server
bool ServerMode();
std::filesystem::path ServerFolder();
const Plan& ServerPlan();
void WatchForStop();   // a thread that ends the process when the game asks for it

// ---- The server beside the game
bool StartServer(const Plan& plan, std::string& error);
void StopServer();
// Tells the server that runs the player's own match to do something (UiBridge::Orders): this process, or the one that it
// started in the background, through a file in that one's folder.
bool Order(const std::string& line, bool background);
void ReadOrders();  // there
// Saved human players for one host. Edits require that host to be stopped.
struct RankedPlayer {
  std::string name;
  long long xp = 0;  // hundredths
};
enum class RankEdit { kReset, kMax, kDelete };
std::vector<RankedPlayer> PlayerHistory(bool dedicated, std::string& error);
bool EditPlayer(bool dedicated, const RankedPlayer& player, RankEdit edit, std::string& message);
bool ResetProgression(bool dedicated, std::string& message);
struct ServerState {
  bool running = false;
  std::string state, map;
  std::string listing;             // the master server's answer: "listed" (for the internet), "listed in the network", or why not
  int players = 0, round = 0;
  int roster_people = 0, roster_bots = 0, engine_slots = 0;
  int bots = -1, bot_skill = 1, tickets = 100;  // as they are now; bots -1: it has not said
  bool locked = false;
  double seconds = 0;              // since this run of the game started it
  Plan plan;
};
// How the master server took the match that this process hosts.
void SetListing(const std::string& text);
// Read again at most twice a second.
const ServerState& Server();

// The light of a match, on while a level is there; once a frame on the UI thread.
void WantSky(std::string_view id);
void UpdateSky(bool in_level, bool in_menu);
// The same for a server's own rate (UiBridge::tick_rate): 0 or 30 is the game's.
void WantRate(int rate);
void UpdateRate(bool in_level, bool in_menu);
// Whose kits and weapons the next level load gets (armory::Select).
void WantWeapons(std::string_view id, std::string_view map = {}, std::string_view contents = {});  // contents: the host's (armory::Limit)
void UpdateWeapons(bool in_level, bool in_menu);

}  // namespace bfbc2::host
