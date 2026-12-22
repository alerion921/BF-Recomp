#pragma once

#include "bfbc2_menu_stage.h"
#include "bfbc2_ui_bridge.h"

namespace bfbc2::crosshair {

// Each frame of a match: the crosshair of what the soldier holds (sight), as the player chose it, the mark of a hit and
// where a hit on the soldier came from. hits, kills: counted by the game's side.
void Draw(const Stage& s, const UiBridge::Sight& sight, uint32_t hits, uint32_t kills);

// The options page's picture of the choices, in stage units.
void Preview(const Stage& s, float x, float y, float w, float h);

// The player's own colour for the vehicles' sights, 0x1RRGGBB; 0: the game's.
uint32_t SightColor();

}  // namespace bfbc2::crosshair
