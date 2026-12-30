#include "bfbc2_admin.h"
#include "bfbc2_host.h"
#include "bfbc2_ui_bridge.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include <ncrypt.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <utility>

namespace bfbc2::admin {
namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr wchar_t kKey[] = L"BFBC2Remastered.HostedAdmin.v1";
constexpr size_t kPublic = sizeof(BCRYPT_ECCKEY_BLOB) + 64;
constexpr char kHex[] = "0123456789abcdef";
std::string Hex(const unsigned char* data, size_t n) {
  std::string out;
  for (size_t i = 0; i < n; ++i) {
    out += kHex[data[i] >> 4];
    out += kHex[data[i] & 15];
  }
  return out;
}
bool ValidHex(std::string_view s, size_t length) {
  return s.size() == length && s.find_first_not_of(kHex) == s.npos;
}
template<size_t N> bool Decode(std::string_view s, std::array<unsigned char, N>& bytes) {
  if (!ValidHex(s, 2*N)) return false;
  for (size_t i = 0; i < N; ++i)
    bytes[i] = static_cast<unsigned char>((std::string_view(kHex).find(s[i*2]) << 4) |
                                           std::string_view(kHex).find(s[i*2+1]));
  return true;
}
using Digest = std::array<unsigned char, 32>;
bool Hash(std::string_view value, Digest& out) {
  return BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0,
      reinterpret_cast<PUCHAR>(const_cast<char*>(value.data())), ULONG(value.size()), out.data(), ULONG(out.size())) == 0;
}
std::string Id(std::string_view pub) {
  Digest digest;
  return Hash(pub, digest) ? Hex(digest.data(), digest.size()) : "";
}
struct Identity {
  NCRYPT_PROV_HANDLE provider{};
  NCRYPT_KEY_HANDLE key{};
  std::string pub;
  ~Identity() {
    if (key) NCryptFreeObject(key);
    if (provider) NCryptFreeObject(provider);
  }
  bool Load(bool create) {
    if (!pub.empty()) return true;
    if (!provider && NCryptOpenStorageProvider(&provider, MS_KEY_STORAGE_PROVIDER, 0)) return false;
    if (!key && NCryptOpenKey(provider, &key, kKey, 0, NCRYPT_SILENT_FLAG)) {
      if (!create || NCryptCreatePersistedKey(provider, &key, NCRYPT_ECDSA_P256_ALGORITHM, kKey, 0, 0)) return false;
      if (NCryptFinalizeKey(key, NCRYPT_SILENT_FLAG)) { NCryptFreeObject(key); key = 0; return false; }
    }
    unsigned char bytes[kPublic];
    DWORD size = 0;
    if (NCryptExportKey(key, 0, BCRYPT_ECCPUBLIC_BLOB, nullptr, bytes, sizeof(bytes), &size, NCRYPT_SILENT_FLAG)
        || size != sizeof(bytes)) return false;
    pub = Hex(bytes, size);
    return true;
  }
  std::string Sign(std::string_view value) const {
    Digest digest;
    unsigned char bytes[64];
    DWORD size = 0;
    if (!key || !Hash(value, digest) || NCryptSignHash(key, nullptr, digest.data(), DWORD(digest.size()),
         bytes, sizeof(bytes), &size, NCRYPT_SILENT_FLAG) || size != sizeof(bytes)) return {};
    return Hex(bytes, size);
  }
};
bool Verify(std::string_view pub, std::string_view value, std::string_view signature) {
  std::array<unsigned char, kPublic> bytes;
  std::array<unsigned char, 64> sig;
  Digest digest;
  BCRYPT_KEY_HANDLE key{};
  if (!Decode(pub, bytes) || !Decode(signature, sig) || !Hash(value, digest) ||
      BCryptImportKeyPair(BCRYPT_ECDSA_P256_ALG_HANDLE, nullptr, BCRYPT_ECCPUBLIC_BLOB, &key,
                          bytes.data(), ULONG(bytes.size()), 0)) return false;
  const bool ok = BCryptVerifySignature(key, nullptr, digest.data(), ULONG(digest.size()),
                                        sig.data(), ULONG(sig.size()), 0) == 0;
  BCryptDestroyKey(key);
  return ok;
}
bool Name(std::string_view name) {
  return !name.empty() && name.size() <= 15 && name.find_first_not_of(' ') != name.npos &&
         std::ranges::none_of(name, [](unsigned char c){ return c < 32 || c == 127 || c == '|'; });
}
bool Permitted(std::string_view action) {
  if (action == "next" || action == "restart") return true;
  const auto split = action.find(' ');
  if (split == action.npos || split + 1 == action.size()) return false;
  const auto op = action.substr(0, split), arg = action.substr(split + 1);
  if (op == "kick" || op == "keepout" || op == "team" || op == "respawn") return Name(arg);
  int i = -1;
  auto [end, error] = std::from_chars(arg.data(), arg.data() + arg.size(), i);
  if (error != std::errc{} || end != arg.data() + arg.size() || i < 0) return false;
  return (op == "map" && i < 32) || (op == "bots" && i <= host::kMaxFill) || (op == "skill" && i <= 3) ||
         (op == "tickets" && i >= 10 && i <= 1000) || (op == "lock" && i <= 1);
}
using Records = std::map<std::string, std::string>;
std::mutex file_lock;
auto File(bool saved) { return host::ServerFolder() / (saved ? "admins.txt" : "admin-requests.txt"); }
Records Read(bool saved) {
  std::error_code ec;
  if (!saved && std::filesystem::last_write_time(File(false), ec) < std::filesystem::file_time_type::clock::now() - 12s)
    return {};
  Records records;
  std::ifstream in(File(saved));
  for (std::string line; std::getline(in, line);) {
    const auto tab = line.find('\t');
    if (tab == line.npos || !Name(line.substr(0, tab)) || !ValidHex(line.substr(tab+1), 64)) continue;
    records[line.substr(0, tab)] = line.substr(tab+1);
  }
  return records;
}
bool Save(bool saved, const Records& records) {
  std::error_code ec;
  std::filesystem::create_directories(host::ServerFolder(), ec);
  if (ec) return false;
  auto tmp = File(saved);
  tmp += ".tmp";
  std::ofstream out(tmp, std::ios::trunc);
  for (const auto& [name, id] : records) out << name << '\t' << id << '\n';
  out.close();
  return out && MoveFileExW(tmp.c_str(), File(saved).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}
struct Challenge {
  std::string nonce, name;
  Clock::time_point until;
  unsigned session;
};
std::map<uint64_t, Challenge> challenges; // beacon thread only
// Who says that he is that player, each with his ID and until when that counts. Every copy of the game that has joined
// says so by itself every few seconds, so that the host only has to choose the player.
std::map<std::string, std::map<std::string, Clock::time_point>> requests;
bool Playing(const std::string& name) {
  auto& b = GetUiBridge();
  std::lock_guard guard(b.humans_lock);
  int count = 0;
  for (const auto& p : b.humans) if (name == p.data()) ++count;
  return count == 1 && b.humans_session == b.hosting.session.load() &&
         Clock::now() - b.humans_at < 5s;
}
std::string Proof(int port, const Challenge& ch, const std::string& action) {
  return "BC2Admin1|" + std::to_string(port) + "|" + ch.name + "|" + ch.nonce + "|" + action;
}
}  // namespace

Grant Lookup(const std::string& name) {
  if (!Name(name)) return {};
  std::lock_guard guard(file_lock);
  for (bool saved : {true, false}) {
    auto records = Read(saved);
    if (records.contains(name)) return {name, records.at(name), saved};
  }
  return {};
}
bool Change(const Grant& g) {
  if (!Name(g.name) || !ValidHex(g.id, 64)) return false;
  std::lock_guard guard(file_lock);
  auto saved = Read(true);
  if (g.approved) {
    if (saved[g.name] != g.id) return false;
    saved.erase(g.name);
  } else {
    if (saved.contains(g.name) || Read(false)[g.name] != g.id) return false;
    saved[g.name] = g.id;
  }
  return Save(true, saved);
}

// The client asks for a fresh nonce for each operation. Consume it once,
// only from the same UDP endpoint and in the same hosting session.
std::string Answer(std::string_view packet, uint64_t peer, int port) {
  auto& bridge = GetUiBridge();
  auto& h = bridge.hosting;
  if (!h.on.load() || h.port != port || packet.size() > 512) return {};
  const auto now = Clock::now();
  const auto prefix = "BC2A1 " + std::to_string(port) + "|";
  if (packet.starts_with(prefix)) {
    const std::string name(packet.substr(prefix.size()));
    if (!Name(name) || !Playing(name)) return {};
    std::erase_if(challenges, [&](const auto& pair) { return pair.second.until < now; });
    if (challenges.size() >= 128) return {};
    unsigned char random[16];
    if (BCryptGenRandom(nullptr, random, sizeof(random), BCRYPT_USE_SYSTEM_PREFERRED_RNG)) return {};
    auto& c = challenges[peer];
    c = {Hex(random, sizeof(random)), name, now + 4s, h.session.load()};
    return "BC2N1 " + c.nonce;
  }
  if (!packet.starts_with("BC2P1 ") || !challenges.contains(peer)) return {};
  const auto c = challenges.extract(peer).mapped();
  if (now > c.until || c.session != h.session.load() || !Playing(c.name)) return {};
  packet.remove_prefix(6);
  if (packet.size() < 273) return {};
  const auto pub = packet.substr(0, 144), sig = packet.substr(144, 128);
  const std::string action(packet.substr(272));
  if (action != "status" && action != "request" && !Permitted(action)) return {};
  if (!Verify(pub, Proof(port, c, action), sig)) return {};
  const auto id = Id(pub);
  if (id.empty()) return {};
  std::lock_guard guard(file_lock);
  const std::string response = "BC2R1 " + c.nonce + " ";
  if (Read(true)[c.name] != id) {
    if (action == "request") {
      auto& claims = requests[c.name];
      if (claims.size() < 8 || claims.contains(id)) claims[id] = now + 12s;
      for (auto& [name, rows] : requests) std::erase_if(rows, [&](const auto& row) { return row.second < now; });
      std::erase_if(requests, [](const auto& pair) { return pair.second.empty(); });
      // Two computers that both say they are the same player: neither can be given anything.
      Records pending;
      for (const auto& [name, rows] : requests)
        if (rows.size() == 1) pending[name] = rows.begin()->first;
      if (pending.contains(c.name) && Save(false, pending)) return response + "pending";
    }
    return response + "denied";
  }
  if (c.session != h.session.load() || !h.on.load()) return {};
  if (action != "status" && action != "request" && !bridge.orders.Put(action.c_str()))
    return response + "busy";
  std::ostringstream out;
  out << response << "ok " << h.bots.load() << ' ' << h.bot_skill.load() << ' ' << h.tickets.load()
      << ' ' << int(h.locked.load()) << ' ' << int(h.difficulty.load() >= 0) << ' ' << h.map;
  for (int i = 0; i < h.map_count && i < 32; ++i) out << ' ' << h.maps[i];
  return out.str();
}

namespace {
Identity identity;
struct Connection {
  SOCKET socket = INVALID_SOCKET;
  int port{};
  Status status;
  Challenge challenge;
  Clock::time_point next{}, deadline{}, expires{};
  std::string action, note;
  std::deque<std::string> commands;
  bool Write(const std::string& msg) {
    return send(socket, msg.data(), int(msg.size()), 0) == int(msg.size());
  }
  void Finish() {
    action.clear();
    challenge.nonce.clear();
    next = Clock::now() + 4s;
  }
  bool Command() const { return !action.empty() && action != "request" && action != "status"; }
  void Receive(const std::string& packet) {
    if (action.empty()) return;
    if (challenge.nonce.empty() && packet.starts_with("BC2N1 ") && ValidHex(packet.substr(6), 32)) {
      challenge.nonce = packet.substr(6);
      const auto sig = identity.Sign(Proof(port, challenge, action));
      if (sig.empty() || !Write("BC2P1 " + identity.pub + sig + action)) {
        note = "Could not send the signed admin request.";
        Finish();
      }
      return;
    }
    const auto prefix = "BC2R1 " + challenge.nonce + " ";
    if (challenge.nonce.empty() || !packet.starts_with(prefix)) return;
    std::istringstream in(packet.substr(prefix.size()));
    std::string result;
    in >> result;
    if (result == "ok") {
      Status updated;
      if (!(in >> updated.bots >> updated.skill >> updated.tickets >> updated.locked >> updated.coop >> updated.map)) return;
      for (std::string map; in >> map;) {
        if (map.size() > 23 || updated.maps.size() >= 32) return;
        updated.maps.push_back(map);
      }
      if (updated.map < 0 || updated.map >= int(updated.maps.size())) return;
      if (!status.allowed) note = "Server admin access granted.";
      updated.allowed = true;
      status = std::move(updated);
      expires = Clock::now() + 12s;
    } else if (result == "busy") {
      note = "Server busy. Try the command again.";
    } else {
      if (status.allowed) note = "Server admin access ended.";
      status = {};
      commands.clear();
    }
    Finish();
  }
};
Connection client;
}  // namespace

const Status& Remote() { return client.status; }
std::string Notice() { return std::exchange(client.note, {}); }

void Leave() {
  if (client.socket == INVALID_SOCKET) return;
  closesocket(client.socket);
  WSACleanup();
  client = {};
}
void Join(const std::string& address, int beacon, int port, const std::string& name) {
  Leave();
  if (!Name(name.substr(0,15)) || beacon <= 0 || beacon > 65535) return;
  WSADATA data;
  if (WSAStartup(MAKEWORD(2,2), &data)) return;
  addrinfo hints{}, *addresses = nullptr;
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_DGRAM;
  if (getaddrinfo(address.c_str(), std::to_string(beacon).c_str(), &hints, &addresses)) { WSACleanup(); return; }
  auto sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  u_long yes = 1;
  bool connected = sock != INVALID_SOCKET && ioctlsocket(sock, FIONBIO, &yes) == 0 &&
                   connect(sock, addresses->ai_addr, int(addresses->ai_addrlen)) == 0;
  freeaddrinfo(addresses);
  if (!connected) { if (sock != INVALID_SOCKET) closesocket(sock); WSACleanup(); return; }
  client.socket = sock;
  client.port = port;
  client.challenge.name = name.substr(0,15);
  identity.Load(true);  // without one he plays as everybody else does
}
bool Send(const std::string& command) {
  if (!client.status.allowed || !Permitted(command) || client.commands.size() >= 12) return false;
  client.commands.push_back(command);
  return true;
}
void Tick() {
  auto& c = client;
  if (c.socket == INVALID_SOCKET || identity.pub.empty()) return;
  const auto now = Clock::now();
  if (c.status.allowed && now >= c.expires) {
    c.status = {};
    c.commands.clear();
    c.note = "Admin connection lost. Reconnecting...";
  }
  if (!c.action.empty()) {
    char buffer[1200];
    for (int i = 0; i < 4; ++i) {
      const int n = recv(c.socket, buffer, sizeof(buffer), 0);
      if (n <= 0) break;
      c.Receive(std::string(buffer, n));
    }
    if (!c.action.empty() && now >= c.deadline) {
      if (c.Command()) c.note = "No response from server. Check before repeating the command.";
      c.Finish();
    }
  }
  if (!c.action.empty() || (c.commands.empty() && now < c.next)) return;
  if (!c.commands.empty()) { c.action = std::move(c.commands.front()); c.commands.pop_front(); }
  else c.action = c.status.allowed ? "status" : "request";
  c.deadline = now + 3s;
  c.Write("BC2A1 " + std::to_string(c.port) + "|" + c.challenge.name);
}
}  // namespace bfbc2::admin
