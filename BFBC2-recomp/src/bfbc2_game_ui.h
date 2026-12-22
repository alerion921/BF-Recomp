#pragma once

#include <atomic>

namespace bfbc2 {

// A menu of the game's is up and has the keyboard and the mouse (bfbc2_game_ui.cpp): the pointer is free and the
// soldier's and vehicles' controls rest. Defined in bfbc2_frame_timing.cpp, false where the menu layer is not built.
extern std::atomic<bool> g_game_menu;

// The menus read the keys themselves: the keyboard is kept off the pad (bfbc2_vehicle_input.cpp).
void SetMenuKeys(bool on);

}  // namespace bfbc2
