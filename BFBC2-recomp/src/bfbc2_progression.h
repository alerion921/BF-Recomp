#pragma once

// Hosted matches earn ranks and unlocks from the points of the round. Only compiled into Title Update 6's multiplayer
// module and only active while UiBridge::hosting.on: PS Restored, the campaign and the map tool know nothing of it.

#include <cstdint>
#include <string>
#include <string_view>

struct PPCContext;

namespace bfbc2::progression {

// A specialization of ours for the matches of players: ten more bullets in each magazine, beside the game's own one with
// more magazines, and in its place.
inline constexpr const char* kMagazineUpgrade = "sp_magsupp";

// Once a simulation step of the match (sub_82C33A18).
void Frame(uint32_t players, float dt, PPCContext* ctx, uint8_t* base, uint32_t stack);
// A round is over (sub_82C4C3D8): keep what was earned.
void RoundEnd();
struct CombatStats { int kills = -1, deaths = -1, assists = 0; };
CombatStats CombatOf(std::string_view name, bool finished);
long long EarnedXp(std::string_view name);
long long RequiredXp(std::string_view id);
int RequiredRank(std::string_view id);
// A player's rank by its name, -1 when not known or when no hosted match is running.
int RankOfName(std::string_view name);

}  // namespace bfbc2::progression
