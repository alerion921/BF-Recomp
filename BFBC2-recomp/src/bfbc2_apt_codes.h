#pragma once

#include <cstdint>

namespace bfbc2::apt {

// Not the pad's: buttons of ours on the game's pages.
inline constexpr uint32_t kMatchMenu = 901, kOptionsPage = 902, kSwapTeam = 903, kCancelDeploy = 904, kPlayers = 905, kRemoveMate = 906, kAdmin = 907;

// The key codes that the game's menu scripts know (dice.Joystick): the pad's buttons.
enum Code : uint32_t {
  kA = 302, kB = 303, kX = 304, kY = 305, kLT = 306, kRT = 307, kLB = 308, kRB = 309, kStart = 301, kSelect = 300,
  kLeft = 37, kUp = 38, kRight = 39, kDown = 40
};

}  // namespace bfbc2::apt
