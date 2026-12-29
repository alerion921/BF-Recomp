#pragma once

#include <cstdint>
#include <string>

#include "bfbc2_icon_atlas.h"

namespace bfbc2::icons {

// The player's colours (bfbc2_color_*), as the settings are now.
Palette Colors();

// A setting's colour, RRGGBB with or without a #.
Rgb ColorOf(const std::string& text, Rgb fallback);

// Each frame: draws the game's icon atlases again when a colour, `on` or `conquest` changed (on a worker). on: the new
// icons; off: the game's own.
// sights: the vehicles' sights in a colour of the player's own (0x1RRGGBB), or 0. Their atlas is drawn the same way.
void Update(bool on, bool conquest, uint32_t sights = 0);

}  // namespace bfbc2::icons
