#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace bfbc2::host_kits {

// Copy names only. The menu and the hosted simulation run on different
// threads, and none of the game's asset pointers survive a level change.
struct Kit {
  std::string soldier;
  std::array<std::string, 9> weapons;
};

Kit Selected(uint32_t session, int round, int team, int raw);

}  // namespace bfbc2::host_kits
