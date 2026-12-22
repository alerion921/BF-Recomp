#include "bfbc2_host.h"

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
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <thread>
#include <utility>

#include <rex/app/app.h>
#include <rex/cvar.h>
#include <rex/kernel/title_paths.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging.h>
#include <rex/path_settings.h>

#include "bfbc2_install.h"
#include "bfbc2_ui_bridge.h"

REXCVAR_DEFINE_BOOL(server, false, "BFBC2/Online", "Run as a dedicated server: no picture, sound or player (the host page starts it)");
REXCVAR_DEFINE_STRING(server_folder, "", "BFBC2/Online", "The dedicated server's folder with plan.txt and status.txt");

namespace bfbc2::host {
namespace {

using Clock = std::chrono::steady_clock;
constexpr wchar_t kStopName[] = L"Local\\bfbc2-recomp-server-stop";
constexpr const char* kDefaultMaster = "https://masterserver.dankelsoft.dk/api.php";

const char* RuleText(Rule rule) { return rule == Rule::kOn ? "on" : rule == Rule::kOff ? "off" : "game"; }
Rule RuleOf(std::string_view text) { return text == "on" ? Rule::kOn : text == "off" ? Rule::kOff : Rule::kGame; }

bool GoodMap(std::string_view map) {
  return !map.empty() && map.size() < 24 &&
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
  p.players = std::clamp(p.players, 2, 24);
  p.start = std::clamp(p.start, 1, p.players);
  p.tickets = std::clamp(p.tickets, 10, 1000);
  p.rate = std::clamp(p.rate, 0, 60);
  p.kicks = std::clamp(p.kicks, 0, 50);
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

std::string CleanServerName(std::string_view name) {
  std::string out;
  for (const char c : name) {
    if (c >= 32 && c < 127 && c != '|' && c != '"' && out.size() < 40) out += c;
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  while (!out.empty() && out.front() == ' ') out.erase(0, 1);
  return out.empty() ? std::string("BC2 Server") : out;
}

std::string MasterUrl() {
  std::string url = rex::cvar::GetFlagByName("online_master");
  std::erase_if(url, [](unsigned char c) { return c <= 32 || c == '"'; });
  if (url == "off") return {};
  return url.empty() ? kDefaultMaster : url;
}

std::filesystem::path PlanFile() { return install::GetLayout().root / "host.txt"; }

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
    else if (key == "sky") p.sky = value;
    else if (key == "destruction") p.destruction = RuleOf(value);
    else if (key == "spotting") p.spotting = RuleOf(value);
    else if (key == "unlocks") p.unlocks = RuleOf(value);
    else if (key == "kicks") p.kicks = number;
  }
  Limit(p);
  return p;
}

bool Save(const std::filesystem::path& file, const Plan& plan) {
  Plan p = plan;
  Limit(p);
  std::error_code error;
  std::filesystem::create_directories(file.parent_path(), error);
  std::ofstream out(file, std::ios::trunc);
  out << "name=" << p.name << '\n';
  for (const std::string& map : p.maps) out << "map=" << map << '\n';
  out << "dedicated=" << int(p.dedicated) << "\nwhere=" << int(p.where) << "\nport=" << p.port << "\nbeacon=" << p.beacon
      << "\nplayers=" << p.players << "\nstart=" << p.start << "\ntickets=" << p.tickets << "\nrate=" << p.rate
      << "\nsky=" << p.sky << "\ndestruction=" << RuleText(p.destruction) << "\nspotting=" << RuleText(p.spotting)
      << "\nunlocks=" << RuleText(p.unlocks) << "\nkicks=" << p.kicks << '\n';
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
  p.where = rex::cvar::GetFlagByName("online_master").empty() ? Where::kLan : Where::kInternet;
  Limit(p);
  return p;
}

std::vector<std::string> Directives(const Plan& p) {
  std::vector<std::string> out;
  if (!p.maps.empty()) out.push_back("Server.Level Levels/" + p.maps.front());
  out.push_back("Network.ServerPort " + std::to_string(p.port));
  out.push_back("Network.MaxClientCount " + std::to_string(p.players));
  out.push_back("Game.MaxPlayerCount " + std::to_string(p.players));
  out.push_back("Server.PlayerCountNeededForMultiplayer " + std::to_string(p.start));
  if (!p.maps.empty() && p.maps.front().starts_with("ONS_")) out.push_back("Server.IsOnslaught true");
  if (p.rate) out.push_back("Server.OutgoingFrequency " + std::to_string(p.rate) + ".0");
  const auto rule = [&out](const char* name, Rule r) {
    if (r != Rule::kGame) out.push_back(std::string(name) + (r == Rule::kOn ? " true" : " false"));
  };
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
    char(&to)[24] = hosting.maps[hosting.map_count++];
    std::snprintf(to, sizeof(to), "%s", map.c_str());
  }
  hosting.map = 0;
  hosting.round = 0;
  hosting.port = p.port;
  hosting.tickets = p.tickets;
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
  HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, kStopName);
  if (!stop) return;
  std::thread([stop] {
    WaitForSingleObject(stop, INFINITE);
    REXLOG_INFO("[Server] stops: the game asked for it");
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
    return true;
  }
#endif
  return false;
}
}  // namespace

bool StartServer(const Plan& plan, std::string& error) {
#ifdef _WIN32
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
  } else if (g_state.state.empty()) {
    g_state.state = "starting";
  }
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

}  // namespace bfbc2::host
