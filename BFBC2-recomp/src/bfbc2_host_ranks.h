#pragma once

#include <cctype>
#include <string>
#include <string_view>

// The menu and multiplayer module must interpret the same saved names and XP.
namespace bfbc2::host_ranks {

inline constexpr long long kRankXp[51] = {
    0,       6500,    11000,   18500,   28000,   40000,   53000,   68000,   84000,   100000,  120000,
    138000,  158000,  179000,  200000,  224000,  247000,  272000,  297000,  323000,  350000,  377000,
    405000,  437000,  472000,  537000,  620000,  720000,  832000,  956000,  1090000, 1240000, 1400000,
    1550000, 1730000, 1900000, 2100000, 2300000, 2500000, 2700000, 2900000, 3140000, 3370000, 3600000,
    3800000, 4010000, 4300000, 4600000, 4900000, 5100000, 5400000};

inline int RankFor(long long xp_centi) {
  int rank = 0;
  for (int i = 1; i < 51; ++i) {
    if (xp_centi >= kRankXp[i] * 100) rank = i;
  }
  return rank;
}

inline std::string KeyOf(std::string_view name) {
  std::string out;
  out.reserve(name.size());
  for (unsigned char c : name) {
    if (c <= 32) {
      if (!out.empty() && out.back() != ' ') out.push_back(' ');
    } else {
      out.push_back(char(std::tolower(c)));
    }
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

}  // namespace bfbc2::host_ranks
