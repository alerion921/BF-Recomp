#pragma once

#include "bfbc2_icon_atlas.h"

namespace bfbc2::icons {

// The player's colours (bfbc2_color_*), as the settings are now.
Palette Colors();

// Each frame: draws the game's icon atlases again when a colour, `on` or `conquest` changed (on a worker). on: the new
// icons; off: the game's own.
void Update(bool on, bool conquest);

}  // namespace bfbc2::icons
