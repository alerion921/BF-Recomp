#pragma once

#include <atomic>

namespace bfbc2 {
struct UiBridge;
// The executable's shared bridge, or null before it is there.
UiBridge* GameUiBridge();

// Once per drawn frame, on the client's thread: the keys of the match are looked at more often than the game's 30 steps
// a second take them (bfbc2_vehicle_input.cpp).
void WatchKeys();

// A menu of the game's is up and has the keyboard and the mouse (bfbc2_game_ui.cpp): the pointer is free and the
// soldier's and vehicles' controls rest. Defined in bfbc2_frame_timing.cpp, false where the menu layer is not built.
extern std::atomic<bool> g_game_menu;

// The weapon in the soldier's hands: its place among his weapons (0 the primary one, 1 the sidearm, gadgets after them),
// some 30 times a second from the game's interface; -1: not known. Defined in bfbc2_vehicle_input.cpp.
extern std::atomic<int> g_weapon_slot;
// The key for the scoreboard was held at this time (steady_clock's count), bfbc2_vehicle_input.cpp.
extern std::atomic<int64_t> g_score_key;
// Counted each time the big map key goes down, bfbc2_vehicle_input.cpp.
extern std::atomic<uint32_t> g_bigmap_presses;

// Where the player's controls are: 0 on foot, a driver's keybinds::VehicleContext, or one of these. For the keys that
// the HUD shows. Defined in bfbc2_vehicle_input.cpp.
inline constexpr int kPlaceGunner = 8, kPlaceOwnWeapon = 16;
extern std::atomic<int> g_place;
// How many seats the vehicle he is in shows (its list has more for some); 0: not known.
extern std::atomic<int> g_seats;

// The menus read the keys themselves: the keyboard is kept off the pad (bfbc2_vehicle_input.cpp).
void SetMenuKeys(bool on);

}  // namespace bfbc2
