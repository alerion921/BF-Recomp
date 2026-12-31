#pragma once

#include <string_view>

#include <imgui.h>

#include "bfbc2_menu_stage.h"
#include "bfbc2_ui_bridge.h"

namespace bfbc2 {

// The match's ammunition, squad and map in the look of the PC menus, where the game has its own (bfbc2_hud). Under
// everything else that the program draws. menus: one of its menus is up.
void DrawHud(ImGuiIO& io, bool menus);

// The pause menu's right-hand map: the whole match area instead of the game's own cropped camera view.
void DrawPauseOverview(const Stage& stage, std::string_view map_name, std::string_view mode_name,
                       const UiBridge::Tactical& tactical);

}  // namespace bfbc2
