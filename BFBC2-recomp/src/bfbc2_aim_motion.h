#pragma once

#include <atomic>
#include <cstdint>

namespace bfbc2 {

// What the soldier aim hook (bfbc2_mouse_look.cpp) tells the rest of its Game
// module. The aim runs once per simulation tick, so 30 times a second in a match.
struct AimMotion {
  std::atomic<uint32_t> updates{0};
  // Mouse turns added to the game's aim so far, in radians.
  std::atomic<double> yaw_total{0}, pitch_total{0};
  // Radians per mouse count at the last update, 0 without raw mouse aim.
  std::atomic<double> yaw_scale{0}, pitch_scale{0};
  // The player drives or fires a vehicle's gun: the mouse is not the soldier's (bfbc2_vehicle_input.cpp).
  std::atomic<bool> mounted{false};
  std::atomic<bool> enclosed_sight{false};  // Modeled viewport, including passenger seats.
  // Latest on-foot input snapshot for first-person animation only.
  std::atomic<bool> weapon_action{false}, firing{false};
  // The camera's field of view in degrees as the game itself has it, without the setting's share (bfbc2_fov.cpp).
  std::atomic<double> game_fov{0};
  // How much wider the picture is than the game's own, at any distance: the tangents of the halves of the two fields of
  // view, 1 without the setting and through a scope (bfbc2_fov.cpp).
  std::atomic<double> wider{1};
};

extern AimMotion g_aim_motion;

// The game object of the client loop (bfbc2_frame_timing.cpp).
extern std::atomic<uint32_t> g_client_game;

}  // namespace bfbc2
