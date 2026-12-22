#pragma once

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
  int rate = 0;                    // updates a second to each player, 0: the game's
  std::string sky = "map";         // kSkies
  Rule destruction = Rule::kGame, spotting = Rule::kGame, unlocks = Rule::kGame;
  int kicks = 0;                   // team kills until a kick, 0: the game's
};

// The light that a match has for everybody with this program: the game itself has no setting for the time of day.
struct Sky {
  const char *id, *name;
  double sun, fog;
  const char *clouds, *sky, *rain;
};
const std::vector<Sky>& Skies();

Plan Load(const std::filesystem::path& file);
bool Save(const std::filesystem::path& file, const Plan& plan);
std::filesystem::path PlanFile();        // the host page's
Plan PlanFromSettings();                 // --online_host_map and the rest of the launcher's
std::string CleanServerName(std::string_view name);
std::string MasterUrl();                 // the list on the internet that own servers are on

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
struct ServerState {
  bool running = false;
  std::string state, map;
  int players = 0, round = 0;
  Plan plan;
};
// Read again at most twice a second.
const ServerState& Server();

// The light of a match, on while a level is there; once a frame on the UI thread.
void WantSky(std::string_view id);
void UpdateSky(bool in_level, bool in_menu);

}  // namespace bfbc2::host
