// Standalone Windows test. Uses temporary files and ephemeral keys only.
#include "../src/bfbc2_admin.cpp"
#include <cassert>
#include <iostream>

namespace bfbc2 {
UiBridge& GetUiBridge() { static UiBridge b; return b; }
std::filesystem::path host::ServerFolder() {
  static const auto folder = std::filesystem::temp_directory_path() /
                             ("bfbc2-admin-test-" + std::to_string(GetCurrentProcessId()));
  return folder;
}
}  // namespace bfbc2

int main() {
  using namespace bfbc2;
  using namespace bfbc2::admin;
  assert(Permitted("bots 32"));
  assert(!Permitted("bots 33"));
  assert(std::filesystem::create_directory(host::ServerFolder()));
  auto& b = GetUiBridge();
  b.hosting.port = 19567;
  b.hosting.on = true;
  b.hosting.map_count = 1;
  strcpy_s(b.hosting.maps[0], "MP_001");
  strcpy_s(b.humans[0].data(), 16, "Example");
  b.humans_at = Clock::now();
  auto ephemeral = [](Identity& id) {
    assert(!NCryptOpenStorageProvider(&id.provider, MS_KEY_STORAGE_PROVIDER, 0));
    assert(!NCryptCreatePersistedKey(id.provider, &id.key, NCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0, 0));
    assert(!NCryptFinalizeKey(id.key, 0));
    assert(id.Load(false));
  };
  Identity other;
  ephemeral(identity);
  ephemeral(other);
  auto start = [] {
    auto reply = Answer("BC2A1 19567|Example", 100, 19567);
    assert(reply.starts_with("BC2N1 "));
    return Challenge{reply.substr(6), "Example"};
  };
  auto sign = [](Identity& id, const Challenge& ch, std::string action) {
    return "BC2P1 " + id.pub + id.Sign(Proof(19567, ch, action)) + action;
  };
  assert(Answer("BC2A1 19567|Bot", 100, 19567).empty());
  assert(Answer(sign(identity, start(), "request"), 100, 19567).ends_with("pending"));
  auto grant = Lookup("Example");
  assert(!grant.approved && grant.id == Id(identity.pub));
  assert(Change(grant));
  grant = Lookup("Example");
  assert(grant.approved);
  assert(Answer(sign(other, start(), "next"), 100, 19567).ends_with("denied"));
  assert(Answer(sign(identity, start(), "host Example"), 100, 19567).empty());
  auto forged = sign(identity, start(), "lock 0");
  forged.back() = '1';
  assert(Answer(forged, 100, 19567).empty());
  assert(!b.orders.waiting);
  const auto cmd = sign(identity, start(), "next");
  assert(Answer(cmd, 101, 19567).empty());
  assert(Answer(cmd, 100, 19567).ends_with("MP_001"));
  assert(Answer(cmd, 100, 19567).empty());
  assert(b.orders.count == 1 && std::string(b.orders.line[0]) == "next");
  const auto outstanding = sign(identity, start(), "next");
  assert(Change(grant));
  assert(Answer(outstanding, 100, 19567).ends_with("denied"));
  assert(b.orders.count == 1);
  // Replay the actual client state machine against a local UDP beacon.
  WSADATA data{};
  assert(WSAStartup(MAKEWORD(2,2), &data) == 0);
  SOCKET server = socket(AF_INET, SOCK_DGRAM, 0);
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  assert(bind(server, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
  int bytes = sizeof(address);
  assert(getsockname(server, reinterpret_cast<sockaddr*>(&address), &bytes) == 0);
  DWORD timeout = 500;
  setsockopt(server, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char*>(&timeout), sizeof(timeout));
  auto exchange = [&] {
    client.next = {};
    for (int i = 0; i < 2; ++i) {
      Tick();
      char msg[512];
      sockaddr_in peer{};
      int size = sizeof(peer);
      int n = recvfrom(server, msg, sizeof(msg), 0, reinterpret_cast<sockaddr*>(&peer), &size);
      assert(n > 0);
      auto reply = Answer(std::string_view(msg, n), peer.sin_port, 19567);
      assert(!reply.empty());
      assert(sendto(server, reply.data(), int(reply.size()), 0, reinterpret_cast<sockaddr*>(&peer), size) > 0);
      Sleep(2);
    }
    Tick();
  };
  Join("127.0.0.1", ntohs(address.sin_port), 19567, "Example");
  exchange();
  assert(!Remote().allowed);
  assert(Change(Lookup("Example")));
  exchange();
  assert(Remote().allowed && Remote().maps[0] == "MP_001");
  Leave();
  Join("127.0.0.1", ntohs(address.sin_port), 19567, "Example");
  exchange();
  assert(Remote().allowed);
  assert(Send("bots 4"));
  exchange();
  assert(b.orders.count == 2);
  assert(Change(Lookup("Example")));
  exchange();
  assert(!Remote().allowed);
  Leave();
  closesocket(server);
  WSACleanup();
  std::filesystem::remove(File(false));
  std::filesystem::remove(File(true));
  std::filesystem::remove(host::ServerFolder());
  UiBridge::Reward r;
  b.rewards.Push(UiBridge::Reward::Dogtags, "Opponent");
  b.rewards.Push(UiBridge::Reward::Promotion, "Rank 8");
  b.rewards.Push(UiBridge::Reward::Promotion, "Rank 8");
  b.rewards.Push(UiBridge::Reward::Unlock, "Weapon");
  assert(b.rewards.Pop(r) && r.kind == UiBridge::Reward::Dogtags);
  assert(b.rewards.Pop(r) && r.kind == UiBridge::Reward::Promotion);
  assert(b.rewards.Pop(r) && r.kind == UiBridge::Reward::Unlock);
  assert(!b.rewards.Pop(r));
  std::cout << "Admin and HUD event checks passed\n";
}
