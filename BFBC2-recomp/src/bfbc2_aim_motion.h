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
  // The camera's field of view in degrees as it is shown now (bfbc2_fov.cpp), and the last one without aiming.
  std::atomic<double> view_fov{0}, plain_fov{0};
};

extern AimMotion g_aim_motion;

// The game object of the client loop (bfbc2_frame_timing.cpp).
extern std::atomic<uint32_t> g_client_game;

}  // namespace bfbc2
