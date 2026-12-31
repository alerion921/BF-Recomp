#include "../src/bfbc2_capacity.h"
#include <cassert>
#include <numeric>

int main() {
  using namespace bfbc2::host;
  using Counts = std::array<int, 5>;
  const Counts large{0, 32, 32}, standard{0, 12, 12}, squads{0, 16, 16, 16, 16};
  assert(BotTargets(2, 64, 32, 0, {}, large) == large);
  assert(BotTargets(4, 64, 32, 0, {}, squads) == squads);
  assert(BotTargets(2, 64, 32, 1, {0,1,0}, large) == Counts({0,31,32}));
  assert(BotTargets(2, 64, 32, 64, large, large) == Counts{});
  assert(BotTargets(2, 64, 0, 0, {}, large) == Counts{});
  assert(BotTargets(2, 64, 32, 0, {}, standard) == standard);
  assert(BotTargets(2, 24, 10, 1, {0,0,1}, standard) == Counts({0,10,9}));
  assert(BotTargets(2, 64, 32, 1, {}, large) == Counts({0,32,31}));
  for (int slots = 2; slots <= 64; ++slots) {
    for (int humans = 0; humans <= slots; ++humans) {
      for (int teams : {2,4}) {
        Counts people{};
        for (int i = 0; i < humans; ++i) ++people[1 + i % teams];
        auto want = BotTargets(teams, slots, 32, humans, people, teams == 2 ? large : squads);
        assert(humans + std::accumulate(want.begin(), want.end(), 0) == slots);
        for (int t = 1; t <= teams; ++t) {
          const int size = people[t] + want[t];
          assert(size >= slots / teams && size <= (slots + teams - 1) / teams);
        }
      }
    }
  }
}
