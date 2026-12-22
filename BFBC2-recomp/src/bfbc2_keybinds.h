#pragma once

#include <array>
#include <string>
#include <string_view>
#include <vector>

// The keys of the keyboard pad: which action each setting is, the PC layout, and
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

// The same bindings also drive the keyboard pad in menus and the HUD prompts.
// The console exposes one switch action for both weapons and a shared Back button.
inline constexpr std::array<Action, 20> kActions = {{
    {"keybind_start", "Pause / menu", "Escape"},
    {"keybind_back", "Spot / scoreboard / binoculars", "Q,Tab,5"},
    {"keybind_b", "Use / enter vehicle / back", "E,Backspace"},
    {"keybind_lstick_up", "Move forward", "W"},
    {"keybind_lstick_down", "Move backward", "S"},
    {"keybind_lstick_left", "Strafe left", "A"},
    {"keybind_lstick_right", "Strafe right", "D"},
    {"keybind_lstick_press", "Sprint", "Shift"},
    {"keybind_rstick_press", "Crouch", "Control,C"},
    {"keybind_a", "Jump / parachute / confirm", "Space,Return"},
    {"keybind_right_trigger", "Fire / use weapon", "LMB"},
    {"keybind_left_trigger", "Aim / detonate C4", "RMB"},
    {"keybind_x", "Reload", "R"},
    {"keybind_y", "Switch weapon", "WheelUp,WheelDown,1,2"},
    {"keybind_left_shoulder", "Throw grenade", "F"},
    {"keybind_right_shoulder", "Melee", "MMB"},
    {"keybind_dpad_left", "Primary gadget / menu left", "3,Left"},
    {"keybind_dpad_right", "Secondary gadget / menu right", "4,Right"},
    {"keybind_dpad_up", "D-pad up", "Up,T"},
    {"keybind_dpad_down", "D-pad down", "Down"},
}};

// The input system's name of a key written in any common way ("enter", "Esc",
// "Mouse1", "Shift+W"), or empty when it is no key.
std::string KeyName(std::string_view written);

// Order matches Action in bfbc2_vehicle_input.cpp. Shared rows are edited once.
inline constexpr std::array<Action, 28> kVehicleActions = {{
    {"bfbc2_vkey_forward", "Accelerate", "W", kGround | kUav},
    {"bfbc2_vkey_back", "Brake / reverse", "S", kGround | kUav},
    {"bfbc2_vkey_left", "Steer left", "A", kGround | kUav},
    {"bfbc2_vkey_right", "Steer right", "D", kGround | kUav},
    {"bfbc2_vkey_fire", "Fire / horn", "LMB"},
    {"bfbc2_vkey_zoom", "Zoom", "Z"},
    {"bfbc2_vkey_alt_fire", "Alternate fire", "F", kGround | kPilot},
    {"bfbc2_vkey_countermeasure", "Countermeasure / smoke", "X"},
    {"bfbc2_vkey_handbrake", "Handbrake", "Space", kGround},
    {"bfbc2_vkey_exit", "Exit vehicle", "E"},
    {"bfbc2_vkey_next_seat", "Cycle available seats", "4,5"},
    {"bfbc2_vkey_seat_driver", "Find driver / pilot seat", "1"},
    {"bfbc2_vkey_seat_passenger", "Find passenger seat", "2"},
    {"bfbc2_vkey_seat_gunner", "Find gunner seat", "3"},
    {"bfbc2_vkey_camera", "Change camera", "C"},
    {"bfbc2_vkey_look_back", "Snap view", "V,B"},
    {"bfbc2_vkey_reload", "Reload", "R", kGround | kPilot},
    {"bfbc2_vkey_switch_weapon", "Switch weapon", "T"},
    {"bfbc2_vkey_scoreboard", "Scoreboard", "Tab"},
    {"bfbc2_vkey_spot", "Spot / give order", "Q"},
    {"bfbc2_vkey_menu", "Pause menu", "Escape"},
    {"bfbc2_vkey_secondary", "Secondary fire / specialization", "RMB"},
    {"bfbc2_vkey_climb", "Ascend", "W", kPilot},
    {"bfbc2_vkey_descend", "Descend", "S", kPilot},
    {"bfbc2_vkey_yaw_left", "Yaw left", "A", kPilot},
    {"bfbc2_vkey_yaw_right", "Yaw right", "D", kPilot},
    {"bfbc2_vkey_uav_up", "UAV ascend", "R", kUav},
    {"bfbc2_vkey_uav_down", "UAV descend", "F", kUav},
}};

// The program's own keys, everywhere. Held keys can go with them ("Shift+F1").
inline constexpr std::array<Action, 7> kProgramActions = {{
    {"bfbc2_key_options", "Options", "F1"},
    {"bfbc2_key_all_settings", "Window with every setting", "Shift+F1"},
    {"bfbc2_key_fps", "Frame rate on or off", "F2"},
    {"bfbc2_key_fps_detail", "Frame rate: how much of it", ""},
    {"bfbc2_key_matches", "Host or join a match", "F9"},
    {"bfbc2_key_profile", "Measure the performance", "F8"},
    {"bfbc2_key_report", "Report after a freeze", "Ctrl+F12"},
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

// At the start: gives actions that the player did not change the PC layout, and
// repairs settings with names that the input system would not take.
void ApplyDefaults();

}  // namespace bfbc2::keybinds
