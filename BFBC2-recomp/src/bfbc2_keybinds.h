#pragma once

#include <array>
#include <string>
#include <string_view>
#include <vector>

// Gameplay bindings: which action each setting is, the PC layout, and
// the names of keys. The input system knows every key by one name and keeps the
// old keys of an action when it finds another name in its setting. So all that
// is set or shown goes through here.
namespace bfbc2::keybinds {

enum VehicleContext : unsigned { kGround = 1, kPilot = 2, kUav = 4 };
inline constexpr unsigned kAllVehicles = kGround | kPilot | kUav;

struct Action {
  const char* cvar;
  const char* label;
  const char* keys;  // the PC layout
  // Bindings in disjoint vehicle layouts can share a key.
  unsigned contexts = kAllVehicles;
};

// The HUD uses these bindings. Menu navigation has dedicated keys.
// The pad has one button for each of these groups; a keyboard has a key for each of their actions (bfbc2_fkey_*, read
// by bfbc2_vehicle_input.cpp alone). The pad's rows, keybind_back and keybind_y, get all keys of theirs (ShareKeys).
// The PC version's keys: https://strategywiki.org/wiki/Battlefield:_Bad_Company_2/Controls
inline constexpr std::array<Action, 25> kActions = {{
    {"keybind_start", "Pause / menu", "Escape"},
    {"bfbc2_fkey_spot", "Communicate / spot", "Q"},
    {"bfbc2_fkey_scoreboard", "Scoreboard", "Tab"},
    {"bfbc2_fkey_bigmap", "Big map", "M"},
    {"keybind_b", "Interact / enter vehicle", "E,Backspace"},
    {"keybind_lstick_up", "Move forward", "W"},
    {"keybind_lstick_down", "Move backward", "S"},
    {"keybind_lstick_left", "Move left", "A"},
    {"keybind_lstick_right", "Move right", "D"},
    {"keybind_lstick_press", "Sprint", "Shift"},
    {"keybind_rstick_press", "Crouch", "Control,C"},
    {"keybind_a", "Jump / parachute", "Space,Return"},
    {"keybind_right_trigger", "Fire", "LMB"},
    {"keybind_left_trigger", "Aim / detonate explosives", "RMB"},
    {"keybind_x", "Reload", "R"},
    {"bfbc2_fkey_sidearm", "Sidearm", "1"},
    {"bfbc2_fkey_primary", "Primary weapon", "2"},
    {"bfbc2_fkey_next_weapon", "Switch weapons", "WheelUp,WheelDown"},
    {"keybind_left_shoulder", "Throw grenade", "F"},
    {"keybind_right_shoulder", "Melee attack", "MMB"},
    {"keybind_dpad_left", "Primary gadget", "3,Left"},
    {"keybind_dpad_right", "Secondary gadget", "4,Right"},
    {"keybind_dpad_down", "Third gadget", "6,Down"},
    {"bfbc2_fkey_special", "Binoculars / special equipment", "5"},
    {"keybind_dpad_up", "Change camera", "Up,T"},
}};

// The input system's name of a key written in any common way ("enter", "Esc",
// "Mouse1", "Shift+W"), or empty when it is no key.
std::string KeyName(std::string_view written);

// Order matches Action in bfbc2_vehicle_input.cpp. Shared rows are edited once.
inline constexpr std::array<Action, 30> kVehicleActions = {{
    {"bfbc2_vkey_forward", "Accelerate", "W", kGround | kUav},
    {"bfbc2_vkey_back", "Brake / reverse", "S", kGround | kUav},
    {"bfbc2_vkey_left", "Turn left", "A", kGround | kUav},
    {"bfbc2_vkey_right", "Turn right", "D", kGround | kUav},
    {"bfbc2_vkey_handbrake", "Handbrake", "Space", kGround},
    {"bfbc2_vkey_climb", "Ascend", "W", kPilot},
    {"bfbc2_vkey_descend", "Descend", "S", kPilot},
    {"bfbc2_vkey_yaw_left", "Yaw left", "A", kPilot},
    {"bfbc2_vkey_yaw_right", "Yaw right", "D", kPilot},
    {"bfbc2_vkey_uav_up", "UAV ascend", "R", kUav},
    {"bfbc2_vkey_uav_down", "UAV descend", "F", kUav},
    {"bfbc2_vkey_fire", "Fire / horn", "LMB"},
    {"bfbc2_vkey_secondary", "Secondary fire / coax / gunner zoom", "RMB"},
    {"bfbc2_vkey_zoom", "Zoom", "Z"},
    {"bfbc2_vkey_alt_fire", "Alternate fire", "F", kGround | kPilot},
    {"bfbc2_vkey_countermeasure", "Countermeasure / smoke", "X"},
    {"bfbc2_vkey_reload", "Reload", "R", kGround | kPilot},
    {"bfbc2_vkey_switch_weapon", "Switch weapon", "T"},
    {"bfbc2_vkey_exit", "Exit vehicle", "E"},
    {"bfbc2_vkey_seat_1", "Seat 1 (driver / pilot)", "1"},
    {"bfbc2_vkey_seat_2", "Seat 2", "2"},
    {"bfbc2_vkey_seat_3", "Seat 3", "3"},
    {"bfbc2_vkey_seat_4", "Seat 4", "4"},
    {"bfbc2_vkey_seat_5", "Seat 5", "5"},
    {"bfbc2_vkey_next_seat", "Next free seat", ""},
    {"bfbc2_vkey_camera", "Change camera", "C"},
    {"bfbc2_vkey_look_back", "Look back", "V,B"},
    {"bfbc2_vkey_spot", "Communicate / spot", "Q"},
    {"bfbc2_vkey_scoreboard", "Scoreboard", "Tab"},
    {"bfbc2_vkey_menu", "Pause / menu", "Escape"},
}};

// The program's own keys, everywhere. Held keys can go with them ("").
inline constexpr std::array<Action, 18> kProgramActions = {{
    {"bfbc2_key_options", "Options", "F1"},
    {"bfbc2_key_all_settings", "Window with every setting", ""},
    {"bfbc2_key_fps", "Frame rate on or off", "F2"},
    {"bfbc2_key_fps_detail", "Frame rate: how much of it", ""},
    {"bfbc2_key_matches", "Host or join a match", ""},
    {"bfbc2_key_profile", "Measure the performance", "F8"},
    {"bfbc2_key_report", "Report after a freeze", ""},
    {"bfbc2_key_debug", "Debug overlay", ""},
    {"bfbc2_key_console", "Command console", ""},
    {"bfbc2_key_runtime", "Runtime settings", ""},
    {"bfbc2_key_achievements", "Achievements", ""},
    {"bfbc2_key_host", "Host game", ""},
    {"bfbc2_key_browser", "Server browser", ""},
    {"bfbc2_key_friends", "Friends", ""},
    {"bfbc2_key_my_profile", "My profile", ""},
    {"bfbc2_key_files", "Game files", ""},
    {"bfbc2_key_players", "Players and friends", ""},
    {"bfbc2_key_mute", "Mute game audio", ""},
}};
// The one of them (its setting) that this key does with these held, or null. Without one for the held keys (Shift and
// Ctrl are sprint and crouch) it is the one for the key alone.
const char* ProgramAction(const std::string& key, bool ctrl, bool shift, bool alt);

// The keys in a setting's text, by those names. What is no key is left out.
std::vector<std::string> ParseKeys(std::string_view text);
std::string JoinKeys(const std::vector<std::string>& keys);

// The keys that an action has now, and the first of them, which the prompts show.
std::vector<std::string> BoundKeys(const char* cvar);
std::string FirstKey(const char* cvar);

// A key's name for people: "Enter", "Left mouse".
std::string DisplayName(std::string_view key);

// The input system also gives the right stick (looking about) keys of its own, the arrow keys, which
// the PC layout uses for the d-pad's gadgets. A key that one of the actions above has does that action
// alone: it is taken off the look keys. At startup and after each change of keys.
void ReleaseLookKeys();

// The pad's buttons that the keyboard has several actions for get all of their keys, for what still asks by the button
// (the prompts, the menus, the keys as a pad). With ReleaseLookKeys.
void ShareKeys();

// At the start: gives actions that the player did not change the PC layout, and
// repairs settings with names that the input system would not take.
void ApplyDefaults();

}  // namespace bfbc2::keybinds

// Shared between the PC interface and the game module. Bindings are independent of gameplay.
namespace bfbc2::menukeys {
enum Id {
  Up,
  Down,
  Left,
  Right,
  Confirm,
  Back,
  Primary,
  Secondary,
  Previous,
  Next,
  First,
  Last,
  Filter,
  Focus,
  PageUp,
  PageDown,
  Delete,
  Host,
  Clear,
  Yes,
  No,
  Count
};

inline constexpr std::array<keybinds::Action, Count> kActions = {{
    {"bfbc2_menu_up", "Move up", "Up,W"},
    {"bfbc2_menu_down", "Move down", "Down,S"},
    {"bfbc2_menu_left", "Move left / decrease", "Left,A"},
    {"bfbc2_menu_right", "Move right / increase", "Right,D"},
    {"bfbc2_menu_confirm", "Confirm / select", "Return,Space"},
    {"bfbc2_menu_back", "Back / cancel", "Escape,Backspace"},
    {"bfbc2_menu_primary", "Refresh / reset / primary action", "R"},
    // Secondary and quit confirmation can share Y because the quit dialog is modal.
    {"bfbc2_menu_secondary", "Secondary action", "Y", 1u},
    {"bfbc2_menu_previous", "Previous tab", "Q"},
    {"bfbc2_menu_next", "Next tab / edit", "E"},
    {"bfbc2_menu_first", "First item", "Home"},
    {"bfbc2_menu_last", "Last item", "End"},
    {"bfbc2_menu_filter", "Filter / friends", "F"},
    {"bfbc2_menu_focus", "Change focus / match menu", "Tab"},
    {"bfbc2_menu_pageup", "Page up", "PageUp"},
    {"bfbc2_menu_pagedown", "Page down", "PageDown"},
    {"bfbc2_menu_delete", "Delete / remove binding", "Delete"},
    {"bfbc2_menu_host", "Host game", "H"},
    {"bfbc2_menu_clear", "Clear map queue", "C"},
    {"bfbc2_menu_yes", "Confirm quit", "Y,J", 2u},
    {"bfbc2_menu_no", "Cancel quit", "N"},
}};

std::string Label(Id id);
bool Pressed(Id id, bool repeat = false, bool typing = false);
bool Held(Id id);
}  // namespace bfbc2::menukeys
