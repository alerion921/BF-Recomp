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

struct Action {
  const char* cvar;
  const char* label;
  const char* keys;  // the PC layout
};

// The game's controller actions: A jump, B use/enter, X reload, Y switch weapon,
// LB grenade, RB melee, right-stick click crouch, Back scoreboard/spot, d-pad
// gadgets.
inline constexpr std::array<Action, 20> kActions = {{
    {"keybind_lstick_up", "Move forward", "W"},
    {"keybind_lstick_down", "Move backward", "S"},
    {"keybind_lstick_left", "Move left", "A"},
    {"keybind_lstick_right", "Move right", "D"},
    {"keybind_lstick_press", "Sprint (LS click)", "Shift"},
    {"keybind_right_trigger", "Fire (RT)", "LMB"},
    {"keybind_left_trigger", "Zoom / aim (LT)", "RMB"},
    {"keybind_a", "Jump / menu confirm (A)", "Space,Return"},
    {"keybind_b", "Use / enter vehicle / back (B)", "E,Backspace"},
    {"keybind_x", "Reload (X)", "R"},
    {"keybind_y", "Switch weapon (Y)", "1,2,WheelUp,WheelDown"},
    {"keybind_left_shoulder", "Grenade (LB)", "G"},
    {"keybind_right_shoulder", "Melee (RB)", "F,V"},
    {"keybind_rstick_press", "Crouch (RS click)", "C,Control"},
    {"keybind_dpad_up", "Camera / D-pad up", "Up,T"},
    {"keybind_dpad_down", "Gadget 2 / D-pad down", "Down,5"},
    {"keybind_dpad_left", "Grenade launcher / D-pad left", "Left,3"},
    {"keybind_dpad_right", "Gadget 1 / D-pad right", "Right,4"},
    {"keybind_back", "Scoreboard / spot (Back)", "Tab,Q"},
    {"keybind_start", "Pause menu (Start)", "Escape"},
}};

// The input system's name of a key written in any common way ("enter", "Esc",
// "Mouse1", "Shift+W"), or empty when it is no key.
std::string KeyName(std::string_view written);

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
