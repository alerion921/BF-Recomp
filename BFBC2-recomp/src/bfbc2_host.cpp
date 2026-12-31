#include "bfbc2_host.h"
#include "bfbc2_host_ranks.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <ranges>
#include <thread>
#include <utility>

#include <rex/app/app.h>
#include <rex/cvar.h>
#include <rex/kernel/title_paths.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging.h>
#include <rex/path_settings.h>

#include "bfbc2_install.h"
#include "bfbc2_armory.h"
#include "bfbc2_map_packs.h"
#include "bfbc2_ui_bridge.h"

REXCVAR_DEFINE_BOOL(server, false, "BFBC2/Online", "Run as a dedicated server: no picture, sound or player (the host page starts it)");
REXCVAR_DEFINE_STRING(server_folder, "", "BFBC2/Online", "The dedicated server's folder with plan.txt and status.txt");
REXCVAR_DEFINE_STRING(server_for, "", "BFBC2/Online", "The number of the game's process that the dedicated server belongs to; it ends with it");

namespace bfbc2::host {
namespace {

using Clock = std::chrono::steady_clock;
constexpr wchar_t kStopName[] = L"Local\\bfbc2-recomp-server-stop";
#ifdef _WIN32
// Only the Host Game window and its child share this owner. Standalone
// servers follow their manager independently, even on the same desktop.
struct ServerOwner {
  HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(LONG),
                                      L"Local\\bfbc2-recomp-server-owner");
  LONG* pid = mapping ? static_cast<LONG*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, sizeof(LONG))) : nullptr;
  ~ServerOwner() {
    if (pid) UnmapViewOfFile(pid);
    if (mapping) CloseHandle(mapping);
  }
  DWORD Get() const { return pid ? DWORD(InterlockedCompareExchange(pid, 0, 0)) : 0; }
};
ServerOwner& Owner() {
  static ServerOwner owner;
  return owner;
}
#endif

const char* RuleText(Rule rule) { return rule == Rule::kOn ? "on" : rule == Rule::kOff ? "off" : "game"; }
Rule RuleOf(std::string_view text) { return text == "on" ? Rule::kOn : text == "off" ? Rule::kOff : Rule::kGame; }

bool GoodMap(std::string_view map) {
  return !map.empty() && map.size() <= 32 &&
         std::ranges::all_of(map, [](unsigned char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; });
}

std::string Utf8(const std::filesystem::path& path) {
  const auto text = path.u8string();
  return {text.begin(), text.end()};
}

// "BC1_HARVEST_DAY_GR" is hosted as "Levels/BC1_HARVEST_DAY_GR".
void Limit(Plan& p) {
  p.name = CleanServerName(p.name);
  p.port = std::clamp(p.port, 1024, 65535);
  p.beacon = std::clamp(p.beacon, 1024, 65535);
  p.players = std::clamp(p.players, 2, kMaxSlots);
  p.start = std::clamp(p.start, 1, p.players);
  p.tickets = std::clamp(p.tickets, 10, 1000);
  p.rate = p.rate > 30 ? 60 : std::max(p.rate, 0);
  if (p.xp != 0) p.xp = std::clamp(p.xp, 10, 1000);
  if (p.unlocks != Rule::kOn) p.unlocks = Rule::kOff;
  p.kicks = std::clamp(p.kicks, 0, 50);
  p.difficulty = std::clamp(p.difficulty, 0, 3);
  p.enemy_health = std::clamp(p.enemy_health, 25, 500);
  p.bots = std::clamp(p.bots, 0, kMaxFill);
  p.bot_skill = std::clamp(p.bot_skill, 0, 3);
  if (std::ranges::find(WeaponSets(), p.weapons, [](const WeaponSet& s) { return std::string_view(s.id); }) == WeaponSets().end()) p.weapons = "maps";
  std::erase_if(p.maps, [](const std::string& m) { return !GoodMap(m); });
  if (p.maps.size() > 32) p.maps.resize(32);
  if (std::ranges::find(Skies(), p.sky, [](const Sky& s) { return std::string_view(s.id); }) == Skies().end()) p.sky = "map";
}

}  // namespace

const std::vector<Sky>& Skies() {
  static const std::vector<Sky> skies = {
      {"map", "The map's own", 1, 1, "game", "game", "on"},
      {"clear", "Clear day", 1.25, 0.6, "off", "game", "off"},
      {"overcast", "Overcast", 0.6, 1.3, "on", "game", "on"},
      {"dusk", "Dusk", 0.35, 1.2, "on", "game", "on"},
      {"night", "Night", 0.08, 1.5, "off", "off", "on"},
  };
  return skies;
}

const std::vector<WeaponSet>& WeaponSets() {
  static const std::vector<WeaponSet> sets = {
      {"maps", "The map's own"},
      {"bc2", "Bad Company 2"},
      {"bc1", "Bad Company 1"},
      {"bf1943", "Battlefield 1943"},
      {"vietnam", "Vietnam"},
      {"bf3", "Battlefield 3"},
      {"all", "All of them"},
  };
  return sets;
}

std::string CleanServerName(std::string_view name) {
  std::string out;
  for (const char c : name) {
    if (c >= 32 && c < 127 && c != '|' && c != '"' && out.size() < 40) out += c;
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  while (!out.empty() && out.front() == ' ') out.erase(0, 1);
  return out.empty() ? std::string("BC2 Server") : out;
}

// "192.168.1.5", "lists.example.com" or a whole address of an api.php.
std::string MasterAddress(std::string typed) {
  if (typed == kNoMaster) return {};
  std::erase_if(typed, [](unsigned char c) { return c <= 32 || c >= 127 || c == '"' || c == '|'; });
  if (typed.empty()) return {};
  if (!typed.starts_with("http://") && !typed.starts_with("https://")) typed = "http://" + typed;
  const size_t from = typed.find("//") + 2, path = typed.find('/', from);
  if (path == std::string::npos) typed += "/api.php";
  else if (path + 1 == typed.size()) typed += "api.php";
  if (const size_t query = typed.find_first_of("?#"); query != std::string::npos) typed.resize(query);
  return typed;
}

// What the host page keeps (its file is read once, and written through Save).
static std::mutex g_master_mutex;
static std::string g_master;
static bool g_master_read = false;

std::string MasterUrl() {
  // The address on the host page comes first, then the setting: the launcher's or the options'.
  std::string url;
  if (ServerMode()) {
    if (ServerPlan().master == kNoMaster) return {};
    url = MasterAddress(ServerPlan().master);
  } else {
    const bool read = [] {
      std::lock_guard lock(g_master_mutex);
      return std::exchange(g_master_read, true);
    }();
    if (!read) {
      const std::string kept = Load(PlanFile()).master;
      std::lock_guard lock(g_master_mutex);
      g_master = kept;
    }
    std::lock_guard lock(g_master_mutex);
    if (g_master == kNoMaster) return {};
    if (const std::string own = MasterAddress(g_master); !own.empty()) url = own;
  }
  if (!url.empty()) return url;
  const std::string set = rex::cvar::GetFlagByName("online_master");
  if (set != "off") url = MasterAddress(set);
  return url.empty() ? MasterAddress(kUsualMaster) : url;
}

std::string MasterName(const std::string& url) {
  const size_t at = url.find("//"), from = at == std::string::npos ? 0 : at + 2;
  return url.substr(from, url.find('/', from) - from);
}

std::filesystem::path PlanFile() { return install::GetLayout().root / "host.txt"; }

static std::filesystem::path MastersFile() { return install::GetLayout().root / "masters.txt"; }

std::vector<std::string> Masters() {
  std::error_code error;
  // Until somebody changes the list. An empty file is a list that was emptied.
  if (!std::filesystem::exists(MastersFile(), error)) return {kUsualMaster};
  std::vector<std::string> out;
  std::ifstream in(MastersFile());
  for (std::string line; std::getline(in, line) && out.size() < 30;) {
    while (!line.empty() && static_cast<unsigned char>(line.back()) <= 32) line.pop_back();
    if (!line.empty() && line.size() <= 120 && std::ranges::find(out, line) == out.end()) out.push_back(std::move(line));
  }
  return out;
}

void SaveMasters(const std::vector<std::string>& masters) {
  std::ofstream out(MastersFile(), std::ios::trunc);
  for (const std::string& master : masters) out << master << '\n';
}

bool Onslaught(const Plan& p) { return !p.maps.empty() && p.maps.front().starts_with("ONS_"); }
bool SquadMatch(const Plan& p) {
  return std::ranges::any_of(p.maps, [](const std::string& map) { return SquadMap(map); });
}
int PlayersOf(const Plan& p) {
  if (Onslaught(p)) return std::min(p.players, 4);
  if (SquadMatch(p)) return std::min(p.players, kSquadSlots);
  return p.players;
}

// Replicated object numbering is fixed at boot. Our builds always boot with the
// 64-slot layout so host settings and map picks never need a restart.
bool LargeMatches() {
  static const bool large = [] {
    if (ServerMode()) return true;
#ifdef _WIN32
    wchar_t slots[8]{};
    if (GetEnvironmentVariableW(L"BFBC2_MATCH_SLOTS", slots, 8) == 2)
      return std::wstring_view(slots) == L"64";
#endif
    // Hosting and joining Remastered use one replication layout. The limit
    // admitted by Network.MaxClientCount can change on every match.
    return true;
  }();
  return large;
}

bool RestartForCapacity(bool large) {
#ifdef _WIN32
  if (!SetEnvironmentVariableW(L"BFBC2_MATCH_SLOTS", large ? L"64" : L"24")) return false;
  const bool started = install::Restart([](uint32_t next) {
    if (auto* pid = Owner().pid) InterlockedCompareExchange(pid, LONG(next), LONG(GetCurrentProcessId()));
  });
  SetEnvironmentVariableW(L"BFBC2_MATCH_SLOTS", nullptr);
  return started;
#else
  return install::Restart();
#endif
}

Plan Load(const std::filesystem::path& file) {
  Plan p;
  std::ifstream in(file);
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const size_t at = line.find('=');
    if (at == std::string::npos) continue;
    const std::string key = line.substr(0, at), value = line.substr(at + 1);
    const int number = std::atoi(value.c_str());
    if (key == "name") p.name = value;
    else if (key == "map") p.maps.push_back(value);
    else if (key == "dedicated") p.dedicated = number != 0;
    else if (key == "where") p.where = static_cast<Where>(std::clamp(number, 0, 2));
    else if (key == "port") p.port = number;
    else if (key == "beacon") p.beacon = number;
    else if (key == "players") p.players = number;
    else if (key == "start") p.start = number;
    else if (key == "tickets") p.tickets = number;
    else if (key == "rate") p.rate = number;
    else if (key == "xp") p.xp = number;
    else if (key == "sky") p.sky = value;
    else if (key == "weapons") p.weapons = value;
    else if (key == "master") p.master = value.substr(0, 120);
    else if (key == "hardcore") p.hardcore = number != 0;
    else if (key == "friendly_fire") p.friendly_fire = RuleOf(value);
    else if (key == "destruction") p.destruction = RuleOf(value);
    else if (key == "spotting") p.spotting = RuleOf(value);
    // A dedicated server receives the active session's rule in plan.txt.
    // Ignore sticky overrides left by older versions in the host menu file.
    else if (key == "unlocks" && file != PlanFile()) p.unlocks = RuleOf(value);
    else if (key == "kicks") p.kicks = number;
    else if (key == "difficulty") p.difficulty = number;
    else if (key == "enemy_health") p.enemy_health = number;
    else if (key == "bots") p.bots = number;
    else if (key == "bot_skill") p.bot_skill = number;
    else if (key == "infantry_only") p.infantry_only = number != 0;
  }
  Limit(p);
  return p;
}

bool Save(const std::filesystem::path& file, const Plan& plan) {
  Plan p = plan;
  Limit(p);
  std::error_code error;
  if (file == PlanFile()) {
    p.unlocks = Rule::kOff;
    std::lock_guard lock(g_master_mutex);
    g_master = p.master;
    g_master_read = true;
  }
  std::filesystem::create_directories(file.parent_path(), error);
  std::ofstream out(file, std::ios::trunc);
  out << "master=" << p.master << '\n';
  out << "name=" << p.name << '\n';
  for (const std::string& map : p.maps) out << "map=" << map << '\n';
  out << "dedicated=" << int(p.dedicated) << "\nwhere=" << int(p.where) << "\nport=" << p.port << "\nbeacon=" << p.beacon
      << "\nplayers=" << p.players << "\nstart=" << p.start << "\ntickets=" << p.tickets << "\nrate=" << p.rate
      << "\nxp=" << p.xp
      << "\nsky=" << p.sky << "\nweapons=" << p.weapons << "\ndestruction=" << RuleText(p.destruction) << "\nspotting=" << RuleText(p.spotting)
      << "\nhardcore=" << int(p.hardcore) << "\nfriendly_fire=" << RuleText(p.friendly_fire)
      << "\nunlocks=" << RuleText(p.unlocks) << "\nkicks=" << p.kicks
      << "\ndifficulty=" << p.difficulty << "\nenemy_health=" << p.enemy_health
      << "\nbots=" << p.bots << "\nbot_skill=" << p.bot_skill << "\ninfantry_only=" << int(p.infantry_only) << '\n';
  return bool(out.flush());
}

Plan PlanFromSettings() {
  Plan p;
  p.name = rex::cvar::GetFlagByName("online_server_name");
  std::string map = rex::cvar::GetFlagByName("online_host_map");
  for (char& c : map) c = char(std::toupper(static_cast<unsigned char>(c)));
  p.maps = {map};
  p.port = rex::cvar::Query<int32_t>("online_port");
  p.beacon = rex::cvar::Query<int32_t>("online_beacon_port");
  p.players = rex::cvar::Query<int32_t>("online_max_players");
  // The launcher gives no address when the match is for the own network only.
  const std::string master = rex::cvar::GetFlagByName("online_master");
  p.where = master.empty() || master == "off" ? Where::kLan : Where::kInternet;
  Limit(p);
  return p;
}

std::vector<std::string> Directives(const Plan& p) {
  std::vector<std::string> out;
  if (!p.maps.empty()) out.push_back("Server.Level Levels/" + p.maps.front());
  out.push_back("Network.ServerPort " + std::to_string(p.port));
  // Only adjust admission here. Both peers set Game.MaxPlayerCount at startup
  // in OnlineSettingsDirectives so their replicated object IDs stay aligned.
  out.push_back("Network.MaxClientCount " + std::to_string(PlayersOf(p)));
  out.push_back("Server.PlayerCountNeededForMultiplayer " + std::to_string(p.start));
  if (!p.maps.empty() && p.maps.front().starts_with("ONS_")) out.push_back("Server.IsOnslaught true");
  if (p.rate) out.push_back("Server.OutgoingFrequency " + std::to_string(p.rate) + ".0");
  const auto rule = [&out](const char* name, Rule r) {
    if (r != Rule::kGame) out.push_back(std::string(name) + (r == Rule::kOn ? " true" : " false"));
  };
  rule("Server.IsHardcore", p.hardcore ? Rule::kOn : Rule::kOff);
  rule("Server.IsDestructionEnabled", p.destruction);
  rule("Server.IsSpotWhenZoomedEnabled", p.spotting);
  rule("Server.UnrestrictedUnlocks", p.unlocks);
  if (p.kicks) out.push_back("Game.TeamKillCountForKick " + std::to_string(p.kicks));
  return out;
}

void Publish(const Plan& p) {
  auto& hosting = GetUiBridge().hosting;
  hosting.on = false;
  hosting.map_count = 0;
  for (const std::string& map : p.maps) {
    if (hosting.map_count == int(std::size(hosting.maps))) break;
    uint32_t& mark = hosting.marks[hosting.map_count];
    mark = 0;
    if (const auto* pack_map = map_packs::Find(map)) {
      std::error_code error;
      const auto size = std::filesystem::file_size(pack_map->folder / "level-00.fbrb", error);
      if (!error) mark = uint32_t(size);
    }
    auto& to = hosting.maps[hosting.map_count++];
    std::snprintf(to, sizeof(to), "%s", map.c_str());
  }
  hosting.map = 0;
  hosting.wanted = -1;
  hosting.locked = false;
  hosting.round = 0;
  hosting.port = p.port;
  hosting.tickets = p.tickets;
  hosting.difficulty = Onslaught(p) ? 3 + std::clamp(p.difficulty, 0, 3) : -1;
  hosting.enemy_health = Onslaught(p) ? p.enemy_health : 100;
  hosting.players = PlayersOf(p);
  hosting.roster_bots = hosting.roster_people = hosting.engine_slots = 0;
  hosting.bots = Onslaught(p) ? 0 : p.bots;
  hosting.bot_skill = p.bot_skill;
  hosting.hardcore = p.hardcore;
  hosting.friendly_fire = int(p.friendly_fire);
  hosting.infantry_only = p.infantry_only;
  std::snprintf(hosting.folder, sizeof(hosting.folder), "%s", Utf8(install::GetLayout().root).c_str());
  const auto progress = ServerMode() ? ServerFolder() / "progression.txt" : install::GetLayout().root / "progression.txt";
  std::snprintf(hosting.progression, sizeof(hosting.progression), "%s", Utf8(progress).c_str());
  std::snprintf(hosting.weapons, sizeof(hosting.weapons), "%s", p.weapons.c_str());
  hosting.xp_percent = p.xp;
  hosting.unlock_rule = int(p.unlocks);
  GetUiBridge().host_destruction = int(p.destruction);
  GetUiBridge().host_spotting = int(p.spotting);
  hosting.only_here = p.where == Where::kThisPc;
  if (ServerMode()) GetUiBridge().tick_rate = p.rate > 30 ? p.rate : 0;
  hosting.session.fetch_add(1);
  hosting.on = true;
}

// ---- This process is the server

bool ServerMode() { return REXCVAR_GET(server); }

std::filesystem::path ServerFolder() {
  if (ServerMode()) {
    const std::string folder = REXCVAR_GET(server_folder);
    return std::filesystem::path(std::u8string(folder.begin(), folder.end()));
  }
  return install::GetLayout().root / "server";
}

const Plan& ServerPlan() {
  static const Plan plan = Load(ServerFolder() / "plan.txt");
  return plan;
}

void WatchForStop() {
#ifdef _WIN32
  static std::atomic<bool> once{false};
  if (once.exchange(true)) return;
  const std::string parent = REXCVAR_GET(server_for);
  const bool local = parent.starts_with("game:");
  HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, local ? kStopName : nullptr);
  if (!stop) return;
  const DWORD number = DWORD(std::strtoul(parent.c_str() + (local ? 5 : 0), nullptr, 10));
  std::thread([] {
    while (true) {
      ReadOrders();
      std::this_thread::sleep_for(std::chrono::milliseconds(400));
    }
  }).detach();
  std::thread([stop, local, number] {
    // A capacity restart starts the replacement before the old game exits.
    // Keep watching the new client, while normal exit still ends the match.
    DWORD current = local ? Owner().Get() : number;
    if (!current) current = number;
    bool closed = false;
    for (;;) {
      const HANDLE game = current ? OpenProcess(SYNCHRONIZE, FALSE, current) : nullptr;
      const HANDLE both[2] = {stop, game};
      closed = (current && !game) || WaitForMultipleObjects(game ? 2 : 1, both, FALSE, INFINITE) == WAIT_OBJECT_0 + 1;
      if (game) CloseHandle(game);
      if (!closed || !local) break;
      const DWORD next = Owner().Get();
      if (!next || next == current) break;
      current = next;
    }
    SetEvent(stop);
    REXLOG_INFO("[Server] stops: {}", closed ? "the game was closed" : "the game asked for it");
    rex::app::RequestShutdown(0);
    // The game's own loops may not end.
    std::this_thread::sleep_for(std::chrono::seconds(5));
    std::error_code error;
    std::filesystem::remove(ServerFolder() / "status.txt", error);
    TerminateProcess(GetCurrentProcess(), 0);
  }).detach();
#endif
}

// ---- The server beside the game

namespace {
#ifdef _WIN32
HANDLE g_process = nullptr;  // when this run started it
#endif
Clock::time_point g_started{}, g_read{};
ServerState g_state;

bool Alive() {
#ifdef _WIN32
  if (g_process) {
    if (WaitForSingleObject(g_process, 0) == WAIT_TIMEOUT) return true;
    CloseHandle(g_process);
    g_process = nullptr;
  }
  if (HANDLE stop = OpenEventW(SYNCHRONIZE, FALSE, kStopName)) {
    CloseHandle(stop);
    return Owner().Get() == GetCurrentProcessId();
  }
#endif
  return false;
}
}  // namespace

namespace {
std::filesystem::path RankFile(bool dedicated) {
  return (dedicated ? ServerFolder() : install::GetLayout().root) / "progression.txt";
}

bool ReadRanks(bool dedicated, std::map<std::string, long long>& players, std::string& message) {
  const auto file = RankFile(dedicated);
  std::error_code ec;
  message.clear();
  if (!std::filesystem::exists(file, ec) && !ec) return true;
  std::ifstream input(file);
  if (!input) {
    message = "Cannot open progression.txt.";
    return false;
  }
  for (std::string line; std::getline(input, line);) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) continue;
    const auto tab = line.find('\t');
    const auto key = host_ranks::KeyOf(std::string_view(line).substr(0, tab));
    long long xp = 0;
    const auto end = line.data() + line.size();
    const auto parsed = std::from_chars(tab == line.npos ? end : line.data() + tab + 1, end, xp);
    if (key.empty() || parsed.ec != std::errc{} || parsed.ptr != end || xp < 0) {
      message = "Invalid player record in progression.txt. No changes made.";
      return false;
    }
    players[key] = std::max(players[key], xp);
  }
  if (input.bad()) message = "Could not read all player records.";
  return message.empty();
}
}  // namespace

std::vector<RankedPlayer> PlayerHistory(bool dedicated, std::string& error) {
  std::map<std::string, long long> records;
  {
    std::lock_guard guard(GetUiBridge().progression_file);
    if (!ReadRanks(dedicated, records, error)) return {};
  }
  std::vector<RankedPlayer> rows;
  for (const auto& [name, xp] : records) rows.push_back({name, xp});
  std::ranges::stable_sort(rows, std::greater<>{}, &RankedPlayer::xp);
  return rows;
}

bool EditPlayer(bool dedicated, const RankedPlayer& player, RankEdit edit, std::string& message) {
  auto& bridge = GetUiBridge();
  std::lock_guard guard(bridge.progression_file);
  if (dedicated ? Alive() : bridge.hosting.on.load()) {
    message = "Stop this host before editing player records.";
    return false;
  }
  std::map<std::string, long long> records;
  if (!ReadRanks(dedicated, records, message)) return false;
  const auto it = records.find(player.name);
  if (it == records.end() || it->second != player.xp) {
    message = "This record changed. Review the refreshed list.";
    return false;
  }
  if (edit == RankEdit::kDelete) records.erase(it);
  else if (edit == RankEdit::kReset) it->second = 0;
  else it->second = std::max(player.xp, host_ranks::kRankXp[50] * 100);

  const auto file = RankFile(dedicated);
  const auto stem = "progression-" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
  const auto backup = file.parent_path() / (stem + ".bak");
  const auto temp = file.parent_path() / (stem + ".tmp");
  std::error_code ec;
  if (!std::filesystem::copy_file(file, backup, ec)) {
    message = "Backup failed. No changes made.";
    return false;
  }
  std::ofstream out(temp);
  for (const auto& [name, xp] : records) out << name << '\t' << xp << '\n';
  out.close();
  if (out) std::filesystem::rename(temp, file, ec);
  if (!out || ec) {
    std::filesystem::remove(temp, ec);
    message = "Could not save the change. Original records kept.";
    return false;
  }
  if (!dedicated) bridge.progression_reset.fetch_add(1);
  message = player.name + (edit == RankEdit::kDelete ? " removed." : edit == RankEdit::kReset ? " reset to 0 XP." : " promoted to rank 50.");
  return true;
}

bool ResetProgression(bool dedicated, std::string& message) {
  std::lock_guard guard(GetUiBridge().progression_file);
  if (dedicated ? Alive() : GetUiBridge().hosting.on.load()) {
    message = "Stop the hosted session before resetting ranks.";
    return false;
  }
  const auto file = RankFile(dedicated);
  std::error_code error;
  if (!std::filesystem::exists(file, error) && !error) {
    if (!dedicated) GetUiBridge().progression_reset.fetch_add(1);
    message = "There is no saved XP for this host.";
    return true;
  }
  const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
  const auto backup = file.parent_path() / ("progression-" + std::to_string(stamp) + ".bak");
  if (!error && std::filesystem::is_regular_file(file, error) && !std::filesystem::exists(backup, error) && !error) {
    std::filesystem::rename(file, backup, error);
    if (!error) {
      if (!dedicated) GetUiBridge().progression_reset.fetch_add(1);
      message = "Ranks reset. XP backed up in " + Utf8(backup.filename());
      return true;
    }
  }
  message = "Could not back up progression.txt. Ranks were left alone.";
  return false;
}

bool StartServer(const Plan& plan, std::string& error) {
#ifdef _WIN32
  if (HANDLE existing = OpenEventW(SYNCHRONIZE, FALSE, kStopName)) {
    CloseHandle(existing);
    error = "A game window already hosts a background server.";
    return false;
  }
  if (Alive()) {
    error = "A server of yours is still running. Stop it first.";
    return false;
  }
  if (plan.maps.empty()) {
    error = "Choose a map first.";
    return false;
  }
  const auto folder = ServerFolder(), user = folder / "userdata";
  std::error_code ec;
  std::filesystem::create_directories(user, ec);
  std::filesystem::remove(folder / "status.txt", ec);
  std::filesystem::remove(folder / "master.txt", ec);
  std::filesystem::remove(folder / "orders.txt", ec);
  if (!Save(folder / "plan.txt", plan) || !install::PrepareServerData(user)) {
    error = "The server's folder could not be written: " + Utf8(folder);
    return false;
  }
  wchar_t program[32768];
  const DWORD length = GetModuleFileNameW(nullptr, program, DWORD(std::size(program)));
  if (!length || length >= std::size(program)) return false;
  auto* runtime = REX_RUNTIME();
  const auto files = runtime ? runtime->GetTitlePaths().game_root.Get() : install::GetLayout().files;
  std::wstring command = L"\"" + std::wstring(program) + L"\"";
  const auto add = [&command](const wchar_t* name, const std::filesystem::path& value) {
    command += std::wstring(L" \"") + name + L"=" + std::filesystem::absolute(value).wstring() + L"\"";
  };
  command += L" --bfbc2.server=true --bfbc2.normal_frontend_settings=true --bfbc2.skip_splash=true --bfbc2.psrestored=false"
             L" --bfbc2.user_profile_name=Server --ui.driver=none --gpu.driver=null --apu.mute=true --hid.mnk_mode=false";
  if (!Owner().pid) {
    error = "Windows could not track the game's server process.";
    return false;
  }
  InterlockedExchange(Owner().pid, LONG(GetCurrentProcessId()));
  command += L" --bfbc2.server_for=game:" + std::to_wstring(GetCurrentProcessId());
  add(L"--bfbc2.server_folder", folder);
  add(L"--app.user_root", user);
  add(L"--title.game_root", files);
  STARTUPINFOW start{};
  start.cb = sizeof(start);
  PROCESS_INFORMATION made{};
  if (!CreateProcessW(program, command.data(), nullptr, nullptr, FALSE,
                      CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP | BELOW_NORMAL_PRIORITY_CLASS, nullptr,
                      std::filesystem::path(program).parent_path().c_str(), &start, &made)) {
    error = "Windows could not start the server (error " + std::to_string(GetLastError()) + ").";
    return false;
  }
  CloseHandle(made.hThread);
  g_process = made.hProcess;
  g_started = Clock::now();
  g_read = {};
  REXLOG_INFO("[Host] a dedicated server starts on {} (port {}), its files are in '{}'", plan.maps.front(), plan.port, Utf8(folder));
  return true;
#else
  (void)plan;
  error = "Only on Windows.";
  return false;
#endif
}

void StopServer() {
#ifdef _WIN32
  if (Owner().Get() != GetCurrentProcessId()) return;
  HANDLE stop = OpenEventW(EVENT_MODIFY_STATE, FALSE, kStopName);
  if (stop) {
    SetEvent(stop);
    CloseHandle(stop);
  } else if (g_process) {
    TerminateProcess(g_process, 0);  // still at its very start
  }
  g_read = {};
#endif
}

namespace {
std::filesystem::path OrdersFile() { return ServerFolder() / "orders.txt"; }
}  // namespace

bool Order(const std::string& line, bool background) {
  if (!background) return GetUiBridge().hosting.on.load() && GetUiBridge().orders.Put(line.c_str());
  if (ServerMode() || !Alive()) return false;
  std::ofstream out(OrdersFile(), std::ios::app);
  out << line << '\n';
  return bool(out);
}

void ReadOrders() {
  if (!ServerMode()) return;
  std::error_code error;
  const auto file = OrdersFile(), mine = ServerFolder() / "orders.now";
  if (!std::filesystem::exists(file, error)) return;
  // Taken away first, so that what is written meanwhile goes into a new one.
  std::filesystem::rename(file, mine, error);
  if (error) return;
  {
    std::ifstream in(mine);
    for (std::string line; std::getline(in, line);) {
      while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
      if (!line.empty()) (void)GetUiBridge().orders.Put(line.c_str());
    }
  }
  std::filesystem::remove(mine, error);
}

void SetListing(const std::string& text) {
  if (!ServerMode()) return;
  std::ofstream(ServerFolder() / "master.txt", std::ios::trunc) << text << '\n';
}

const ServerState& Server() {
  const auto now = Clock::now();
  if (now - g_read < std::chrono::milliseconds(500)) return g_state;
  g_read = now;
  const bool was = g_state.running;
  g_state.running = Alive();
  if (!g_state.running) {
    g_state = {};
    return g_state;
  }
  if (!was) g_state.plan = Load(ServerFolder() / "plan.txt");
  std::ifstream in(ServerFolder() / "status.txt");
  std::string state, map, players, round;
  if (std::getline(in, state) && std::getline(in, map) && std::getline(in, players) && std::getline(in, round)) {
    g_state.state = state;
    g_state.map = map;
    g_state.players = std::atoi(players.c_str());
    g_state.round = std::atoi(round.c_str());
    int locked = 0;
    if (!(in >> g_state.bots >> g_state.bot_skill >> g_state.tickets >> locked)) g_state.bots = -1;
    g_state.locked = locked != 0;
    if (!(in >> g_state.roster_people >> g_state.roster_bots >> g_state.engine_slots))
      g_state.roster_people = g_state.roster_bots = g_state.engine_slots = 0;
  } else if (g_state.state.empty()) {
    g_state.state = "starting";
  }
  g_state.seconds = g_started == Clock::time_point{} ? 0 : std::chrono::duration<double>(now - g_started).count();
  g_state.listing.clear();
  std::ifstream master(ServerFolder() / "master.txt");
  std::getline(master, g_state.listing);
  return g_state;
}

// ---- The light

namespace {
const Sky* g_sky = nullptr;
bool g_sky_on = false;
std::array<std::pair<std::string, std::string>, 5> g_own;  // the settings and what they were
std::array<std::string, 5> g_set;
}  // namespace

void WantSky(std::string_view id) {
  g_sky = nullptr;
  for (const Sky& s : Skies()) {
    if (id == s.id && id != "map") g_sky = &s;
  }
}

void UpdateSky(bool in_level, bool in_menu) {
  if (g_sky && in_level && !g_sky_on) {
    g_sky_on = true;
    g_set = {std::to_string(g_sky->sun), std::to_string(g_sky->fog), g_sky->clouds, g_sky->sky, g_sky->rain};
    constexpr const char* kNames[] = {"bfbc2_sun", "bfbc2_fog", "bfbc2_clouds", "bfbc2_sky", "bfbc2_precipitation"};
    for (size_t i = 0; i < g_own.size(); ++i) {
      g_own[i] = {kNames[i], rex::cvar::GetFlagByName(kNames[i])};
      rex::cvar::SetFlagByName(kNames[i], g_set[i]);
      g_set[i] = rex::cvar::GetFlagByName(kNames[i]);
    }
  } else if (in_menu && g_sky_on) {
    // What the player changed meanwhile stays.
    for (size_t i = 0; i < g_own.size(); ++i) {
      if (rex::cvar::GetFlagByName(g_own[i].first) == g_set[i]) rex::cvar::SetFlagByName(g_own[i].first, g_own[i].second);
    }
    g_sky_on = false;
    g_sky = nullptr;
  }
}

// ---- The rate

namespace {
bool g_rate_on = false;  // the match that it was set for has begun
Clock::time_point g_rate_at{};
bool g_weapons_on = false;
}  // namespace

void WantRate(int rate) {
  const int now = rate > 30 ? rate : 0;
  g_rate_on = false;
  g_rate_at = Clock::now();
  if (GetUiBridge().tick_rate.exchange(now) != now) REXLOG_INFO("[Host] the next match runs at {} steps a second", now ? now : 30);
}

void UpdateRate(bool in_level, bool in_menu) {
  auto& rate = GetUiBridge().tick_rate;
  if (ServerMode() || !rate.load()) return;
  if (in_level) g_rate_on = true;
  // Back in the menu, or it never began: the game's own again, before anything else is joined.
  else if (in_menu && (g_rate_on || Clock::now() - g_rate_at > std::chrono::seconds(60))) WantRate(0);
}

void WantWeapons(std::string_view id, std::string_view map, std::string_view contents) {
  g_weapons_on = false;
  armory::Limit(contents);
  armory::Select(id, map);
}

void UpdateWeapons(bool in_level, bool in_menu) {
  if (ServerMode()) return;
  if (in_level) g_weapons_on = true;
  else if (in_menu && g_weapons_on) WantWeapons("maps");
}

}  // namespace bfbc2::host
