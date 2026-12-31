#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace bfbc2::admin {
// Only the machine running the server reads/writes grants. Public IDs are
// SHA-256 fingerprints of Windows user keys. Names alone authorize nothing.
struct Grant { std::string name, id; bool approved = false; };
Grant Lookup(const std::string& player);
bool Change(const Grant& selected);
std::string Answer(std::string_view packet, uint64_t peer, int port);

struct Status {
  bool allowed = false, coop = false;
  int bots = 0, skill = 0, tickets = 100, locked = 0, map = 0;
  std::vector<std::string> maps;
};
const Status& Remote();
void Join(const std::string& address, int beacon, int port, const std::string& name);
void Leave();
void Tick();
bool Send(const std::string& command);
std::string Notice();
}  // namespace bfbc2::admin
