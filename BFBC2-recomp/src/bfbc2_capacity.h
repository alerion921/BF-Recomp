#pragma once

#include <algorithm>
#include <array>
#include <string_view>

namespace bfbc2::host {
inline constexpr int kStandardSlots = 24;
inline constexpr int kMaxSlots = 64;
inline constexpr int kMaxFill = kMaxSlots / 2;
inline constexpr int kSquadSlots = 16;  // four squads of four

inline bool SquadMap(std::string_view map) {
  auto ends = [&](std::string_view suffix) {
    return map.size() >= suffix.size() && map.compare(map.size() - suffix.size(), suffix.size(), suffix) == 0;
  };
  return ends("_SDM") || ends("SDM") || ends("_SQR") || ends("_SR") || ends("SQR") || ends("SR");
}

// Index zero is the unassigned team. Unassigned people still occupy slots.
inline std::array<int, 5> BotTargets(int teams, int slots, int fill, int persons,
                                    const std::array<int, 5>& people, const std::array<int, 5>& places) {
  std::array<int, 5> want{};
  if (teams != 2 && teams != 4) return want;
  int free = std::clamp(slots, 0, kMaxSlots) - persons;
  while (free-- > 0) {
    int best = 0;
    for (int i = 1; i <= teams; ++i) {
      const int count = people[i] + want[i];
      if (count >= std::min({places[i], fill, kMaxFill})) continue;
      if (!best || count < people[best] + want[best]) best = i;
    }
    if (!best) break;
    ++want[best];
  }
  return want;
}
}  // namespace bfbc2::host
