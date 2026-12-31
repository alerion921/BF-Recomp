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
#include <charconv>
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
#include "bfbc2_json.h"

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
  return Clean(text, 32);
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

// "60", "60hz": the only one there is beside the game's own.
int RateOf(const std::string& text) { return std::atoi(text.c_str()) == 60 ? 60 : 0; }

// "BBC2!name|map|port|players|most|sky=dusk|hz=60|on=1", on: a master server has it with an address of the internet
bool ReadBeacon(std::string_view text, Match& m) {
  if (!text.starts_with("BBC2!")) return false;
  const auto f = Split(text.substr(5), '|');
  if (f.size() < 3) return false;
  m.name = Clean(f[0], 48);
  m.map = MapOf(f[1]);
  m.port = std::atoi(f[2].c_str());
  if (f.size() >= 5) m.players = std::atoi(f[3].c_str()), m.most = std::atoi(f[4].c_str());
  for (size_t i = 5; i < f.size(); ++i) {
    const auto& more = f[i];
    if (more.starts_with("bots=")) {
      int count = -1;
      const char* end = more.data() + more.size();
      const auto r = std::from_chars(more.data() + 5, end, count);
      if (r.ec == std::errc{} && r.ptr == end && count >= 0 && count <= host::kMaxSlots && count <= m.most)
        m.bots = count;
    }
    if (more.starts_with("sky=")) m.sky = Clean(more.substr(4), 12);
    if (more == "hardcore" || more == "hardcore=1") m.hardcore = 1;
    if (more == "hardcore=0") m.hardcore = 0;
    if (more == "ff=1" || more == "ff=0") m.friendly_fire = more.back() - '0';
    if (more == "on=1") m.online = true;
    if (more == "lg=1") m.large = true;
    if (more.starts_with("hz=")) m.rate = RateOf(more.substr(3));
    if (more.starts_with("w=")) m.weapons = Clean(more.substr(2), 10);
    if (more.starts_with("wc=")) m.weapon_contents = Clean(more.substr(3), 16);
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
    if (!m.address.empty() && sent.emplace(m.address, Seconds()).second) ask(m.address.c_str());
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
    if (!m.lan) m.online = true;
    const auto same = std::ranges::find_if(list, [&](const Match& o) {
      // This PC answers on more than one of its addresses.
      if (!o.port) return o.address == m.address;  // typed without one: whatever answers there
      if (o.port != m.port) return false;
      if (o.address == m.address) return true;
      // The same one from inside and from outside: it says itself that it is on the internet too.
      return o.name == m.name && o.map == m.map && ((o.lan && m.lan) || (o.lan != m.lan && o.online && m.online));
    });
    if (same == list.end()) {
      list.push_back(std::move(m));
      continue;
    }
    m.listed = same->listed;
    m.online = m.online || same->online;
    m.large = m.large || same->large;
    if (m.hardcore < 0) m.hardcore = same->hardcore;
    if (m.friendly_fire < 0) m.friendly_fire = same->friendly_fire;
    if (!m.rate) m.rate = same->rate;
    if (m.weapons.empty()) m.weapons = same->weapons, m.weapon_contents = same->weapon_contents;
    m.mode = same->mode;
    m.added = same->added;
    // From inside it is reached by its address there; a router often lets nobody out and in again.
    if (same->lan && (!m.lan || m.address == "127.0.0.1")) {
      m.address = same->address;
      if (!m.lan && same->ping >= 0) m.ping = same->ping;
      m.lan = true;
    }
    *same = std::move(m);
  }
  closesocket(sock);
  WSACleanup();
}

// The IPv4 address of a name; empty: there is none.
std::string AddressOf(const std::string& name) {
  WSADATA wsa{};
  if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return {};
  std::string out;
  addrinfo hints{}, *found = nullptr;
  hints.ai_family = AF_INET;
  if (getaddrinfo(name.c_str(), nullptr, &hints, &found) == 0 && found) {
    char text[32];
    if (inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(found->ai_addr)->sin_addr, text, sizeof(text))) out = text;
    freeaddrinfo(found);
  }
  WSACleanup();
  return out;
}
#else
void AskBeacons(std::vector<Match>&) {}
std::string AddressOf(const std::string& name) { return name; }
#endif
constexpr int kUsualPort = 19567;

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
std::vector<Match> MatchList::Get() const {
  std::lock_guard lock(mutex_);
  return list_;
}
Link MatchList::link() const {
  std::lock_guard lock(mutex_);
  return link_;
}

namespace {
Link AskMaster(const std::string& master, std::string& body) {
  const bool read = HttpGet(master + "?a=list&game=bfbc2&format=lines", body, 6000, 1u << 18);
  return read && !body.starts_with('<') ? Link::kGood : body.empty() ? Link::kSilent : Link::kOther;
}
}  // namespace

MasterCheck::~MasterCheck() {
  {
    std::lock_guard lock(mutex_);
    stop_ = true;
  }
  if (thread_.joinable()) thread_.join();
}

bool MasterCheck::busy() const {
  std::lock_guard lock(mutex_);
  return busy_;
}

Link MasterCheck::Of(const std::string& address) const {
  std::lock_guard lock(mutex_);
  const auto at = std::ranges::find(known_, address, &std::pair<std::string, Link>::first);
  return at == known_.end() ? Link::kAsking : at->second;
}

void MasterCheck::Ask(std::vector<std::string> addresses) {
  {
    std::lock_guard lock(mutex_);
    if (busy_) return;
    busy_ = true;
  }
  if (thread_.joinable()) thread_.join();
  thread_ = std::thread([this, addresses = std::move(addresses)] {
    for (const std::string& address : addresses) {
      {
        std::lock_guard lock(mutex_);
        if (stop_) break;
      }
      std::string body;
      const std::string master = host::MasterAddress(address);
      const Link link = master.empty() ? Link::kNone : AskMaster(master, body);
      std::lock_guard lock(mutex_);
      std::erase_if(known_, [&](const auto& k) { return k.first == address; });
      known_.emplace_back(address, link);
    }
    std::lock_guard lock(mutex_);
    busy_ = false;
  });
}

void MatchList::Refresh(std::vector<std::string> added) {
  {
    std::lock_guard lock(mutex_);
    if (busy_) return;
    busy_ = true;
  }
  if (thread_.joinable()) thread_.join();
  thread_ = std::thread([this, added = std::move(added)] { Run(added); });
}

void MatchList::Run(const std::vector<std::string>& added) {
  std::vector<Match> list;
  std::string body;
  Link link = Link::kNone;
  if (const std::string master = host::MasterUrl(); !master.empty()) {
    {
      std::lock_guard lock(mutex_);
      if (link_ == Link::kNone) link_ = Link::kAsking;
    }
    link = AskMaster(master, body);
  }
  if (link == Link::kGood) {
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
      if (f.size() > 7 && f[7].starts_with("pc-")) m.rate = RateOf(f[7].substr(3));
      if (f.size() > 9 && (f[9] == "1" || f[9] == "0")) m.hardcore = f[9][0] - '0';
      m.listed = true;
      m.lan = Private(m.address);
      m.online = !m.lan;
      if (m.port > 0 && m.port < 65536 && list.size() < 200) list.push_back(std::move(m));
    }
  }
  for (const std::string& typed : added) {
    const size_t colon = typed.rfind(':');
    Match m;
    m.added = m.name = typed;
    m.address = AddressOf(typed.substr(0, colon));
    if (colon != std::string::npos) m.port = std::atoi(typed.c_str() + colon + 1);
    const auto same = std::ranges::find_if(list, [&](const Match& o) { return !m.address.empty() && o.address == m.address && (!m.port || o.port == m.port); });
    if (same != list.end()) same->added = typed;
    else list.push_back(std::move(m));
  }
  AskBeacons(list);
  for (Match& m : list) {
    if (!m.port) m.port = kUsualPort;
  }
  std::ranges::stable_sort(list, [](const Match& a, const Match& b) {
    return a.players != b.players ? a.players > b.players : a.lan > b.lan;
  });
  std::lock_guard lock(mutex_);
  list_ = std::move(list);
  link_ = link;
  busy_ = false;
  ++version_;
}

// ---- PS Restored's servers

namespace {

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
    const auto flag = [](const Json& v) {
      if (v.kind == Json::kBool || v.kind == Json::kNumber) return int(v.number != 0);
      if (v.text == "1" || v.text == "true") return 1;
      if (v.text == "0" || v.text == "false") return 0;
      return -1;
    };
    s.hardcore = flag(from["hardcore"]);
    s.friendly_fire = flag(from["friendlyFire"]);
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
