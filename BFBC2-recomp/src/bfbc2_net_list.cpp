#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#endif

#include "bfbc2_net_list.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <utility>

#include <rex/cvar.h>
#include <rex/logging.h>

#include "bfbc2_host.h"
#include "bfbc2_online.h"

namespace bfbc2::net {
namespace {

double Seconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::vector<std::string> Split(std::string_view text, char at) {
  std::vector<std::string> out;
  while (true) {
    const size_t end = text.find(at);
    out.emplace_back(text.substr(0, end));
    if (end == std::string_view::npos) return out;
    text.remove_prefix(end + 1);
  }
}

// What others send is shown, so only what can be drawn.
std::string Clean(std::string_view text, size_t most) {
  std::string out;
  for (const char c : text) {
    if (c >= 32 && c < 127 && out.size() < most) out += c;
  }
  return out;
}

std::string MapOf(std::string text) {
  for (char& c : text) c = c == ' ' ? '_' : char(std::toupper(static_cast<unsigned char>(c)));
  return Clean(text, 31);
}

bool SameText(std::string_view a, std::string_view b) {
  return std::ranges::equal(a, b, [](unsigned char x, unsigned char y) { return std::tolower(x) == std::tolower(y); });
}

bool Private(std::string_view ip) {
  if (ip.starts_with("10.") || ip.starts_with("127.") || ip.starts_with("192.168.") || ip.starts_with("169.254.")) return true;
  if (!ip.starts_with("172.")) return false;
  const int second = std::atoi(std::string(ip.substr(4, 3)).c_str());
  return second >= 16 && second <= 31;
}

// "BBC2!name|map|port|players|most|sky=dusk"
bool ReadBeacon(std::string_view text, Match& m) {
  if (!text.starts_with("BBC2!")) return false;
  const auto f = Split(text.substr(5), '|');
  if (f.size() < 3) return false;
  m.name = Clean(f[0], 48);
  m.map = MapOf(f[1]);
  m.port = std::atoi(f[2].c_str());
  if (f.size() >= 5) m.players = std::atoi(f[3].c_str()), m.most = std::atoi(f[4].c_str());
  for (const std::string& more : f) {
    if (more.starts_with("sky=")) m.sky = Clean(more.substr(4), 12);
  }
  return m.port > 0 && m.port < 65536;
}

#ifdef _WIN32
// Asks the own network and the listed addresses; an answer takes the entry it belongs to.
void AskBeacons(std::vector<Match>& list) {
  WSADATA wsa{};
  if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return;
  SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (sock == INVALID_SOCKET) {
    WSACleanup();
    return;
  }
  const BOOL yes = TRUE;
  setsockopt(sock, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&yes), sizeof(yes));
  const int port = rex::cvar::Query<int32_t>("online_beacon_port");
  const auto ask = [&](const char* ip) {
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(u_short(port));
    if (inet_pton(AF_INET, ip, &to.sin_addr) == 1) sendto(sock, "BBC2?", 5, 0, reinterpret_cast<sockaddr*>(&to), sizeof(to));
  };
  std::map<std::string, double> sent;
  const double start = Seconds();
  ask("255.255.255.255");
  ask("127.0.0.1");
  // Every network this PC is in: the general address leaves by one of them only.
  char host[256] = {};
  addrinfo hints{}, *found = nullptr;
  hints.ai_family = AF_INET;
  if (gethostname(host, sizeof(host)) == 0 && getaddrinfo(host, nullptr, &hints, &found) == 0) {
    for (auto* a = found; a; a = a->ai_next) {
      in_addr address = reinterpret_cast<sockaddr_in*>(a->ai_addr)->sin_addr;
      address.s_addr |= htonl(0xFF);
      char text[32];
      if (inet_ntop(AF_INET, &address, text, sizeof(text))) ask(text);
    }
    freeaddrinfo(found);
  }
  for (const Match& m : list) {
    if (sent.emplace(m.address, Seconds()).second) ask(m.address.c_str());
  }
  while (Seconds() - start < 1.3) {
    fd_set readable{};
    FD_ZERO(&readable);
    FD_SET(sock, &readable);
    timeval timeout{0, 100000};
    if (select(0, &readable, nullptr, nullptr, &timeout) <= 0) continue;
    char buffer[512];
    sockaddr_in from{};
    int size = sizeof(from);
    const int got = recvfrom(sock, buffer, sizeof(buffer), 0, reinterpret_cast<sockaddr*>(&from), &size);
    Match m;
    if (got <= 0 || !ReadBeacon(std::string_view(buffer, size_t(got)), m)) continue;
    char ip[32] = {};
    inet_ntop(AF_INET, &from.sin_addr, ip, sizeof(ip));
    m.address = ip;
    const auto when = sent.find(m.address);
    m.ping = int((Seconds() - (when != sent.end() ? when->second : start)) * 1000 + 0.5);
    m.lan = Private(m.address);
    const auto same = std::ranges::find_if(list, [&](const Match& o) {
      // This PC answers on more than one of its addresses.
      return o.port == m.port && (o.address == m.address || (o.lan && m.lan && o.name == m.name && o.map == m.map));
    });
    if (same == list.end()) {
      list.push_back(std::move(m));
      continue;
    }
    m.listed = same->listed;
    m.mode = same->mode;
    if (same->address != m.address && m.address == "127.0.0.1") m.address = same->address;
    *same = std::move(m);
  }
  closesocket(sock);
  WSACleanup();
}
#else
void AskBeacons(std::vector<Match>&) {}
#endif

}  // namespace

// ---- Matches

MatchList::~MatchList() {
  if (thread_.joinable()) thread_.join();
}

bool MatchList::busy() const {
  std::lock_guard lock(mutex_);
  return busy_;
}
uint32_t MatchList::version() const {
  std::lock_guard lock(mutex_);
  return version_;
}
std::vector<Match> MatchList::Get(std::string& note) const {
  std::lock_guard lock(mutex_);
  note = note_;
  return list_;
}

void MatchList::Refresh() {
  {
    std::lock_guard lock(mutex_);
    if (busy_) return;
    busy_ = true;
  }
  if (thread_.joinable()) thread_.join();
  thread_ = std::thread([this] { Run(); });
}

void MatchList::Run() {
  std::vector<Match> list;
  std::string note, body;
  if (const std::string master = host::MasterUrl(); master.empty()) {
    note = "The list on the internet is switched off: only your own network is shown.";
  } else if (!HttpGet(master + "?a=list&game=bfbc2&format=lines", body, 6000, 1u << 18)) {
    note = "The list on the internet does not answer: only your own network is shown.";
  } else {
    // address, port, name, map, players, most, mode, version, locked, hardcore
    for (std::string& line : Split(body, '\n')) {
      if (!line.empty() && line.back() == '\r') line.pop_back();
      const auto f = Split(line, '\t');
      if (f.size() < 5 || f[0].size() > 45 || f[0].find_first_not_of("0123456789.") != std::string::npos) continue;
      Match m;
      m.address = f[0];
      m.port = std::atoi(f[1].c_str());
      m.name = Clean(f[2], 48);
      m.map = MapOf(f[3]);
      m.players = std::atoi(f[4].c_str());
      if (f.size() > 5) m.most = std::atoi(f[5].c_str());
      if (f.size() > 6) m.mode = Clean(f[6], 24);
      m.listed = true;
      if (m.port > 0 && m.port < 65536 && list.size() < 200) list.push_back(std::move(m));
    }
  }
  AskBeacons(list);
  std::ranges::stable_sort(list, [](const Match& a, const Match& b) {
    return a.players != b.players ? a.players > b.players : a.lan > b.lan;
  });
  std::lock_guard lock(mutex_);
  list_ = std::move(list);
  note_ = std::move(note);
  busy_ = false;
  ++version_;
}

// ---- PS Restored's servers

namespace {

// Just enough JSON for one answer, and the way in which the site's page writes the same data for its scripts: names without
// quotes, !0 and !1 for true and false, $R[12]= before each value.
struct Json {
  enum Kind { kNull, kBool, kNumber, kText, kArray, kObject } kind = kNull;
  double number = 0;
  std::string text;
  std::vector<Json> items;
  std::vector<std::pair<std::string, Json>> fields;

  const Json& operator[](std::string_view name) const {
    static const Json none;
    for (const auto& [key, value] : fields) {
      if (key == name) return value;
    }
    return none;
  }
  int Int(int fallback = 0) const { return kind == kNumber && number > -2e9 && number < 2e9 ? int(number) : fallback; }
  bool True(bool fallback) const { return kind == kBool ? number != 0 : fallback; }
};

struct JsonReader {
  std::string_view in;
  size_t at = 0;
  bool bad = false;

  char Next() {
    while (at < in.size() && (in[at] == ' ' || in[at] == '\n' || in[at] == '\r' || in[at] == '\t')) ++at;
    return at < in.size() ? in[at] : '\0';
  }
  bool Take(char c) {
    if (Next() != c) return false;
    ++at;
    return true;
  }
  std::string Text() {
    std::string out;
    if (!Take('"')) bad = true;
    while (!bad && at < in.size() && in[at] != '"') {
      char c = in[at++];
      if (c == '\\' && at < in.size()) {
        c = in[at++];
        if (c == 'u') {
          const long code = std::strtol(std::string(in.substr(at, 4)).c_str(), nullptr, 16);
          at = std::min(in.size(), at + 4);
          c = code >= 32 && code < 127 ? char(code) : '?';
        } else if (c == 'n' || c == 't' || c == 'r' || c == 'b' || c == 'f') {
          c = ' ';
        }
      }
      out += c;
    }
    if (at >= in.size()) bad = true;
    ++at;
    return out;
  }
  Json Read(int depth = 0) {
    Json v;
    char c = Next();
    if (in.substr(at).starts_with("$R[")) {
      at = std::min(in.find(']', at), in.size() - 1) + 1;
      if (!Take('=')) return v;  // a value from before
      c = Next();
    }
    if (depth > 24 || !c) {
      bad = true;
    } else if (c == '"') {
      v.kind = Json::kText;
      v.text = Text();
    } else if (c == '[') {
      v.kind = Json::kArray;
      ++at;
      if (Take(']')) return v;
      do v.items.push_back(Read(depth + 1));
      while (!bad && Take(','));
      if (!Take(']')) bad = true;
    } else if (c == '{') {
      v.kind = Json::kObject;
      ++at;
      if (Take('}')) return v;
      do {
        std::string key;
        if (Next() == '"') {
          key = Text();
        } else {
          const size_t end = std::min(in.find_first_of(":,}", at), in.size());
          key = in.substr(at, end - at);
          at = end;
        }
        if (!Take(':')) bad = true;
        if (bad) return v;
        v.fields.emplace_back(std::move(key), Read(depth + 1));
      } while (!bad && Take(','));
      if (!Take('}')) bad = true;
    } else {
      const size_t end = std::min(in.find_first_of(",]} \n\r\t", at), in.size());
      const std::string word(in.substr(at, end - at));
      at = end;
      if (word == "true" || word == "false" || word == "!0" || word == "!1") {
        v.kind = Json::kBool;
        v.number = word == "true" || word == "!0";
      } else if (word != "null" && !word.starts_with("void")) {
        char* stop = nullptr;
        v.number = std::strtod(word.c_str(), &stop);
        v.kind = Json::kNumber;
        if (word.empty() || *stop) bad = true;
      }
    }
    return v;
  }
};

std::string ModeOf(const std::string& mode) {
  if (mode == "RUSH") return "Rush";
  if (mode == "CONQUEST") return "Conquest";
  if (mode == "SQRUSH") return "Squad Rush";
  if (mode == "SQDM") return "Squad Deathmatch";
  return Clean(mode, 24);
}

// The way to PS Restored's machine and back: how long a connection to its service takes to be made, the best of three.
int Ping() {
#ifdef _WIN32
  WSADATA wsa{};
  if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return -1;
  int best = -1;
  for (int i = 0; i < 3; ++i) {
    SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCKET) break;
    u_long on = 1;
    ioctlsocket(sock, FIONBIO, &on);
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(80);
    inet_pton(AF_INET, "31.58.58.141", &to.sin_addr);  // the plugin's own (build 3.0), where it signs in
    const double start = Seconds();
    connect(sock, reinterpret_cast<sockaddr*>(&to), sizeof(to));
    fd_set done{};
    FD_ZERO(&done);
    FD_SET(sock, &done);
    timeval wait{1, 0};
    if (select(0, nullptr, &done, nullptr, &wait) == 1) {
      const int ms = std::max(1, int((Seconds() - start) * 1000 + 0.5));
      best = best < 0 ? ms : std::min(best, ms);
    }
    closesocket(sock);
    if (best < 0) break;
  }
  WSACleanup();
  return best;
#else
  return -1;
#endif
}

}  // namespace

bool ReadLive(std::string_view text, Live& to) {
  const bool page = text.starts_with("<");
  if (page) {
    const size_t at = text.find("{at:");
    if (at == std::string_view::npos) return false;
    text.remove_prefix(at);
  }
  JsonReader reader{text};
  const Json all = reader.Read();
  const Json& data = page ? all : all["json"];
  if (reader.bad || data["servers"].kind != Json::kArray) return false;
  Live live;
  const auto soldier = [](const Json& from) {
    Soldier s;
    s.name = Clean(from["name"].text, 32);
    s.platform = Clean(from["platform"].text, 8);
    s.team = from["team"].Int();
    s.squad = from["squad"].Int();
    s.score = from["score"].Int();
    s.kills = from["kills"].Int();
    s.deaths = from["deaths"].Int();
    s.rank = std::clamp(from["rank"].Int(), 0, 50);
    return s;
  };
  for (const Json& from : data["online"].items) {
    if (live.online.size() < 1000) live.online.push_back(soldier(from));
  }
  for (const Json& from : data["servers"].items) {
    if (live.servers.size() >= 200) break;
    LiveServer s;
    s.id = Clean(from["id"].text, 16);
    s.name = Clean(from["name"].text, 64);
    s.map = MapOf(from["map"].text);
    s.map_name = Clean(from["mapName"].text, 32);
    s.mode = ModeOf(from["mode"].text);
    s.hardcore = from["hardcore"].True(false);
    s.open = from["joinable"].True(true);
    s.down = from["down"].True(false);
    s.players = from["players"].Int();
    s.most = from["maxPlayers"].Int();
    s.seconds = from["roundTime"].Int(-1);
    if (const Json& rounds = from["rounds"]; rounds.items.size() == 2) {
      s.rounds = rounds.items[1].Int();
      s.round = std::min(rounds.items[0].Int() + 1, s.rounds);
    }
    for (const Json& score : from["scores"].items) {
      if (s.tickets.size() < 4) s.tickets.push_back(int(score.number + 0.5));
    }
    for (const Json& one : from["scoreboard"].items) {
      if (s.soldiers.size() >= 64) break;
      s.soldiers.push_back(soldier(one));
      if (!s.soldiers.back().rank) s.soldiers.back().rank = live.RankOf(s.soldiers.back().name);
    }
    std::ranges::stable_sort(s.soldiers, [](const Soldier& a, const Soldier& b) { return a.team != b.team ? a.team < b.team : a.score > b.score; });
    if (!s.name.empty()) live.servers.push_back(std::move(s));
  }
  live.there = true;
  live.ping = to.ping;
  to = std::move(live);
  return true;
}

const LiveServer* Live::Find(std::string_view name) const {
  for (const LiveServer& s : servers) {
    if (SameText(s.name, name)) return &s;
  }
  // The console's list cuts long names.
  for (const LiveServer& s : servers) {
    if (name.size() >= 30 && s.name.size() > name.size() && SameText(std::string_view(s.name).substr(0, name.size()), name)) return &s;
  }
  return nullptr;
}

const LiveServer* Live::Where(std::string_view name, const Soldier** soldier) const {
  for (const LiveServer& s : servers) {
    for (const Soldier& one : s.soldiers) {
      if (!SameText(one.name, name)) continue;
      if (soldier) *soldier = &one;
      return &s;
    }
  }
  return nullptr;
}

int Live::RankOf(std::string_view name) const {
  for (const Soldier& s : online) {
    if (SameText(s.name, name)) return s.rank;
  }
  return 0;
}

LiveFeed::~LiveFeed() {
  if (thread_.joinable()) thread_.join();
}
uint32_t LiveFeed::version() const {
  std::lock_guard lock(mutex_);
  return version_;
}
bool LiveFeed::busy() const {
  std::lock_guard lock(mutex_);
  return busy_;
}
Live LiveFeed::Get() const {
  std::lock_guard lock(mutex_);
  return live_;
}

void LiveFeed::Refresh(double older_than) {
  {
    std::lock_guard lock(mutex_);
    if (busy_ || Seconds() - asked_ < std::max(older_than, 3.0)) return;
    busy_ = true;
    asked_ = Seconds();
  }
  if (thread_.joinable()) thread_.join();
  thread_ = std::thread([this] { Run(); });
}

void LiveFeed::Run() {
  Live live = Get();
  std::string body;
  // The data alone, as the site's page asks for it every few seconds; else the page with the data in it.
  const bool read = (HttpPost("https://psrestored.online/api/rpc/bfbc2/live", "{}", body, 6000) && ReadLive(body, live)) ||
                    (HttpGet("https://psrestored.online/bfbc2", body, 6000, 1u << 20) && ReadLive(body, live));
  if (!read) {
    static bool told = false;
    if (!std::exchange(told, true)) REXLOG_WARN("[Servers] PS Restored's site gave no list ({} bytes): the plugin's list is shown alone", body.size());
    live = {};
  }
  live.ping = Ping();
  std::lock_guard lock(mutex_);
  live_ = std::move(live);
  busy_ = false;
  ++version_;
}

// ---- Friends

std::vector<std::string> Words(std::string_view html) {
  std::vector<std::string> out;
  std::string word;
  const auto end = [&] {
    while (!word.empty() && word.back() == ' ') word.pop_back();
    if (!word.empty()) out.push_back(std::move(word));
    word.clear();
  };
  for (size_t i = 0; i < html.size();) {
    if (html[i] == '<') {
      if (html.substr(i).starts_with("<!--")) {
        // Between two pieces of the same sentence.
        const size_t to = html.find("-->", i);
        i = to == std::string_view::npos ? html.size() : to + 3;
        continue;
      }
      const bool script = html.substr(i).starts_with("<script") || html.substr(i).starts_with("<style");
      if (script) {
        const size_t to = std::min(html.find("</script", i), html.find("</style", i));
        i = to == std::string_view::npos ? html.size() : to;
      }
      const size_t to = html.find('>', i);
      i = to == std::string_view::npos ? html.size() : to + 1;
      end();
      continue;
    }
    char c = html[i++];
    if (c == '&') {
      const size_t to = html.find(';', i);
      const std::string_view name = to != std::string_view::npos && to - i < 9 ? html.substr(i, to - i) : std::string_view();
      if (!name.empty()) i = to + 1;
      c = name == "lt" ? '<' : name == "gt" ? '>' : name == "quot" ? '"' : name == "#39" || name == "#x27" || name == "apos" ? '\''
          : name.empty() || name == "amp" ? '&' : ' ';
    }
    if (c == '\n' || c == '\r' || c == '\t') c = ' ';
    if (c == ' ' && (word.empty() || word.back() == ' ')) continue;
    word += c;
  }
  end();
  return out;
}

bool ReadPlayer(std::string_view html, Player& to) {
  const std::vector<std::string> words = Words(html);
  const auto name = std::ranges::find_if(words, [&](const std::string& w) { return SameText(w, to.name); });
  if (name == words.end()) return false;
  to.known = true;
  to.online = false;
  to.name = *name;  // as its owner writes it
  to.record.clear();
  to.weapons.clear();
  constexpr std::string_view kRecord[] = {"Score", "K/D", "Kills", "Deaths", "Wins", "Losses", "Rounds", "Time played",
                                          "Accuracy", "Dog tags taken", "Dog tags lost"};
  bool weapons = false;
  for (size_t i = 0; i < words.size(); ++i) {
    const std::string& w = words[i];
    const std::string next = i + 1 < words.size() ? words[i + 1] : std::string();
    if (w.starts_with("Playing on ") && !to.online) {
      // "Playing on <server>, <map>"
      const std::string where = w.substr(11);
      const size_t comma = where.rfind(", ");
      to.server = Clean(where.substr(0, comma), 64);
      to.map = comma == std::string::npos ? std::string() : Clean(where.substr(comma + 2), 32);
      to.online = !to.server.empty();
    } else if (w == "Rank" && i && !next.empty() && std::isdigit(static_cast<unsigned char>(next[0])) && to.record.empty()) {
      to.rank = std::clamp(std::atoi(next.c_str()), 0, 50);
      to.rank_name = Clean(words[i - 1], 40);
      for (size_t k = i + 2; k < std::min(words.size(), i + 5); ++k) {
        if (words[k].starts_with("#")) to.place = Clean(words[k], 12);
      }
    } else if (w == "points to" && i && !next.empty()) {
      to.to_next = Clean(words[i - 1], 16) + " points to " + Clean(next, 40);
    } else if (w == "Top weapons") {
      weapons = true;
    } else if (weapons && next.ends_with(" kills") && to.weapons.size() < 8) {
      to.weapons.emplace_back(Clean(w, 32), Clean(next, 24));
    } else if (!weapons && to.record.size() < std::size(kRecord) && std::ranges::find(kRecord, std::string_view(w)) != std::end(kRecord) &&
               !next.empty() && std::isdigit(static_cast<unsigned char>(next[0])) &&
               std::ranges::find(to.record, w, &std::pair<std::string, std::string>::first) == to.record.end()) {
      to.record.emplace_back(w, Clean(next, 24));
    }
  }
  // The bar to the next rank is the first width on the page.
  if (const size_t at = html.find("style=\"width:"); !to.to_next.empty() && at != std::string_view::npos) {
    to.part = std::clamp(std::strtof(std::string(html.substr(at + 13, 12)).c_str(), nullptr) / 100.0f, 0.0f, 1.0f);
  }
  return true;
}

Friends::~Friends() {
  {
    std::lock_guard lock(mutex_);
    stop_ = true;
  }
  if (thread_.joinable()) thread_.join();
}

void Friends::Load(const std::filesystem::path& file) {
  std::lock_guard lock(mutex_);
  file_ = file;
  list_.clear();
  std::ifstream in(file);
  std::string line;
  while (std::getline(in, line) && list_.size() < 200) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const auto f = Split(line, '\t');
    Player made;
    made.name = Clean(f[0], 32);
    if (made.name.empty()) continue;
    if (f.size() > 1) made.platform = Clean(f[1], 12);
    if (f.size() > 2) made.server = Clean(f[2], 64);
    if (f.size() > 3) made.rank = std::clamp(std::atoi(f[3].c_str()), 0, 50);
    list_.push_back(std::move(made));
  }
  ++version_;
}

void Friends::Save() {
  if (file_.empty()) return;
  std::error_code error;
  std::filesystem::create_directories(file_.parent_path(), error);
  std::ofstream out(file_, std::ios::trunc);
  for (const Player& f : list_) out << f.name << '\t' << f.platform << '\t' << f.server << '\t' << f.rank << '\n';
}

bool Friends::Add(std::string_view name) {
  std::string clean = Clean(name, 32);
  while (!clean.empty() && clean.back() == ' ') clean.pop_back();
  std::lock_guard lock(mutex_);
  if (clean.empty() || list_.size() >= 200 || std::ranges::any_of(list_, [&](const Player& f) { return SameText(f.name, clean); })) {
    return false;
  }
  Player made;
  made.name = std::move(clean);
  list_.push_back(std::move(made));
  asked_ = -1000;
  ++version_;
  Save();
  return true;
}

void Friends::Remove(const std::string& name) {
  std::lock_guard lock(mutex_);
  std::erase_if(list_, [&](const Player& f) { return f.name == name; });
  ++version_;
  Save();
}

bool Friends::Has(std::string_view name) const {
  std::lock_guard lock(mutex_);
  return std::ranges::any_of(list_, [&](const Player& f) { return SameText(f.name, name); });
}
bool Friends::busy() const {
  std::lock_guard lock(mutex_);
  return busy_;
}
uint32_t Friends::version() const {
  std::lock_guard lock(mutex_);
  return version_;
}
std::vector<Player> Friends::Get() const {
  std::lock_guard lock(mutex_);
  return list_;
}

void Friends::Seen(std::string_view name, const std::string& server) {
  std::lock_guard lock(mutex_);
  for (Player& f : list_) {
    if (!SameText(f.name, name) || server.empty() || f.server == server) continue;
    f.server = server;
    ++version_;
    Save();
  }
}

void Friends::Take(const Live& live) {
  if (!live.there) return;
  std::lock_guard lock(mutex_);
  bool changed = false;
  for (Player& f : list_) {
    const Soldier* soldier = nullptr;
    const LiveServer* server = live.Where(f.name, &soldier);
    if (f.online != (server != nullptr)) f.online = !f.online, changed = true;
    if (!server) continue;
    if (f.server != server->name || f.map != server->map_name) f.server = server->name, f.map = server->map_name, changed = true;
    if (f.platform.empty() && !soldier->platform.empty()) f.platform = soldier->platform, f.known = false;
    if (soldier->rank && soldier->rank != f.rank) f.rank = soldier->rank, changed = true;
  }
  if (!changed) return;
  ++version_;
  Save();
}

void Friends::Refresh(bool again) {
  {
    std::lock_guard lock(mutex_);
    if (busy_ || list_.empty() || Seconds() - asked_ < 5) return;
    if (!again && std::ranges::all_of(list_, [](const Player& f) { return f.known; })) return;
    busy_ = true;
    asked_ = Seconds();
  }
  if (thread_.joinable()) thread_.join();
  thread_ = std::thread([this, again] { Run(again); });
}

void Friends::Run(bool again) {
  for (const Player& f : Get()) {
    if (f.known && !again) continue;
    std::string page;  // of the site: spaces as %20
    for (const char c : f.name) {
      if (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.') page += c;
      else if (c == ' ') page += "%20";
    }
    Player read = f;
    bool found = false;
    std::vector<std::string> platforms = {"psn", "xbl", "rpcn"};
    if (!f.platform.empty()) platforms = {f.platform};
    for (const std::string& platform : platforms) {
      {
        std::lock_guard lock(mutex_);
        if (stop_) return;
      }
      std::string body;
      if (page.empty() || !HttpGet("https://psrestored.online/bfbc2/players/" + platform + "/" + page, body, 6000, 1u << 19)) continue;
      if (!ReadPlayer(body, read)) continue;
      read.platform = platform;
      found = true;
      break;
    }
    std::lock_guard lock(mutex_);
    for (Player& to : list_) {
      if (!SameText(to.name, f.name)) continue;
      if (found) to = read;
      else to.known = true;
      ++version_;
    }
  }
  std::lock_guard lock(mutex_);
  busy_ = false;
  Save();
  ++version_;
}

}  // namespace bfbc2::net
