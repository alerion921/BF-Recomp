#pragma once

#include <cstdint>

#include "bfbc2_apt.h"
#include "bfbc2_ui_bridge.h"

namespace bfbc2::hud {

void ExpectTeam(int team);

// On the game's thread, some 30 times a second. level: a level's movies are there.
void Poll(apt::Apt& apt, UiBridge& bridge, uint32_t root, bool level);
// The crosshair and the arrows of damage: at each visit to the scripts, so that they follow the soldier at once.
void PollSight(apt::Apt& apt, UiBridge& bridge, uint32_t root, bool level);

}  // namespace bfbc2::hud
