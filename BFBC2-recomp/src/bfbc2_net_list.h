#pragma once

// What the server and friends pages show from the network, asked for on threads of their own: the matches that players
// host (the master server's list and what answers on the own network), and where friends play on PS Restored
// (psrestored.online has a page for each of its players).

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace bfbc2::net {

struct Match {
  std::string address, name, map, mode, sky, weapons;
  std::string weapon_contents;                      // armory::Contents of the host
  int port = 0, players = -1, most = 0, ping = -1;  // -1: not known
  int rate = 0;                                     // its own steps a second, 0: the game's
  bool lan = false, online = false;                 // in the own network; and for everybody on the internet
  bool listed = false;                              // on the master server's list
  bool large = false;                               // boots the 64-slot layout
  std::string added;                                // as the player typed it: "1.2.3.4", "play.example.com:19567"
  int hardcore = -1, friendly_fire = -1;  // -1 when omitted by the host
  int bots = -1;  // Older hosts only report human connections.
  std::string Population() const {
    if (players < 0 || most <= 0) return "?";
    return std::to_string(players) + "/" + std::to_string(most) +
           (bots >= 0 ? " (" + std::to_string(bots) + ")" : "");
  }
};

// How the master server answered.
enum class Link { kNone, kAsking, kGood, kSilent, kOther };  // kNone: no address; kOther: it does not know this game

// Asks each of some master servers whether it is there.
class MasterCheck {
 public:
  ~MasterCheck();
  void Ask(std::vector<std::string> addresses);
  bool busy() const;
  Link Of(const std::string& address) const;

 private:
  mutable std::mutex mutex_;
  std::thread thread_;
  bool busy_ = false, stop_ = false;
  std::vector<std::pair<std::string, Link>> known_;
};

class MatchList {
 public:
  ~MatchList();
  // added: servers of the player's own list, asked too.
  void Refresh(std::vector<std::string> added);
  bool busy() const;
  Link link() const;
  // Counted at each change.
  uint32_t version() const;
  std::vector<Match> Get() const;

 private:
  void Run(const std::vector<std::string>& added);
  mutable std::mutex mutex_;
  std::thread thread_;
  bool busy_ = false;
  uint32_t version_ = 0;
  std::vector<Match> list_;
  Link link_ = Link::kNone;
};

// ---- PS Restored, from its site: every server with who plays on it (the data that its own page asks for)

struct Soldier {
  std::string name, platform;
  int team = 0, squad = 0, score = 0, kills = 0, deaths = 0, rank = 0;  // rank 0: not known
};
struct LiveServer {
  std::string id, name, map, map_name, mode;  // map: its level folder, as MP_006CQ; mode: "Conquest"
  int hardcore = -1, friendly_fire = -1;
  bool open = true, down = false;
  int players = 0, most = 0, seconds = -1, round = 0, rounds = 0;  // seconds: played of this round
  std::vector<int> tickets;                   // of team 1, team 2 ...
  std::vector<Soldier> soldiers;
};
struct Live {
  std::vector<LiveServer> servers;
  std::vector<Soldier> online;                // with the rank; where is in the servers' lists
  int ping = -1;                              // to PS Restored's machine, ms
  bool there = false;
  const LiveServer* Find(std::string_view name) const;
  // Where a player is, or null; soldier: as the server has him.
  const LiveServer* Where(std::string_view name, const Soldier** soldier = nullptr) const;
  int RankOf(std::string_view name) const;
};
bool ReadLive(std::string_view json, Live& to);

class LiveFeed {
 public:
  ~LiveFeed();
  // Asks when the last answer is older than this many seconds.
  void Refresh(double older_than);
  uint32_t version() const;
  bool busy() const;
  Live Get() const;

 private:
  void Run();
  mutable std::mutex mutex_;
  std::thread thread_;
  bool busy_ = false;
  uint32_t version_ = 0;
  double asked_ = -1000;
  Live live_;
};

// A player's own page there.
struct Player {
  std::string name;
  std::string platform;        // of its page: "psn", "rpcn" or "xbl"; empty: not found yet
  std::string server, map;     // where he plays, or was seen last
  std::string rank_name, place, to_next;  // "#10"; "3,448 points to General"
  float part = 0;              // of the way to the next rank
  int rank = 0;
  std::vector<std::pair<std::string, std::string>> record;   // "Kills", "11,946"
  std::vector<std::pair<std::string, std::string>> weapons;  // "PKM", "876 kills"
  bool online = false, known = false;  // known: his page was asked for in this run
};

// Games\bfbc2\friends.txt: a name, its platform, the last server and the rank a line. Without a file: only for this run.
class Friends {
 public:
  ~Friends();
  void Load(const std::filesystem::path& file);
  bool Add(std::string_view name);
  void Remove(const std::string& name);
  bool Has(std::string_view name) const;
  // Reads the pages of the ones that are not known yet; again: of all of them.
  void Refresh(bool again);
  // Who plays where now.
  void Take(const Live& live);
  bool busy() const;
  uint32_t version() const;
  std::vector<Player> Get() const;
  // Seen on the scoreboard of the server that is played on.
  void Seen(std::string_view name, const std::string& server);

 private:
  void Run(bool again);
  void Save();  // the lock is held
  mutable std::mutex mutex_;
  std::thread thread_;
  std::filesystem::path file_;
  std::vector<Player> list_;
  bool busy_ = false, stop_ = false;
  uint32_t version_ = 0;
  double asked_ = -1000;
};

// A player's page: its words between the tags, and what it says of him.
std::vector<std::string> Words(std::string_view html);
bool ReadPlayer(std::string_view html, Player& to);

}  // namespace bfbc2::net
