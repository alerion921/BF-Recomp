#pragma once

#include <imgui.h>

namespace bfbc2 {

// The match's ammunition, squad and map in the look of the PC menus, where the game has its own (bfbc2_hud). Under
// everything else that the program draws. menus: one of its menus is up.
void DrawHud(ImGuiIO& io, bool menus);

}  // namespace bfbc2
