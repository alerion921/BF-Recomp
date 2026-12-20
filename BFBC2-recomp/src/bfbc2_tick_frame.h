#pragma once

#include <cstdint>

#include "bfbc2_tick_blend.h"

namespace bfbc2 {

// The frame that the client is in (bfbc2_smooth_view.cpp). Any thread may ask.
TickFrame CurrentTickFrame();

// What the last committed world camera was, and what was shown for it.
struct CameraFrame {
  uint32_t frame = 0, tick = 0;
  bool on_foot = false;  // the player aims a soldier
  Matrix raw{}, shown{};
};
// False when there was none in the last few frames of the match.
bool LatestCamera(const TickFrame& frame, CameraFrame& camera);

// Writes a line about the objects of the last seconds (bfbc2_smooth_objects.cpp).
void ReportObjects(double seconds, uint32_t frames);

}  // namespace bfbc2
