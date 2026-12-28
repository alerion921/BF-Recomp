#pragma once

#include <array>
#include <cstdint>

// BC2: finds single frames whose picture is not like the ones around it (Kristian, 28 Dec 2026: now and then everything
// on the map loses its look for a moment, on every map). The game measures the brightness of each frame's world on the
// GPU, down to one texel that its CPU reads (IsLuminanceResolve); a frame, or up to three, whose value jumps and comes
// back is a flicker. What was drawn in it and in the ones before and after goes into the log: [nxr-flicker]. Without a
// flicker nothing is written. A few additions a draw.
namespace native_x_renderer::flicker {

struct FrameFacts {
  uint32_t draws = 0, drawn = 0, no_targets = 0, failed = 0, compiling = 0;
  uint32_t resolved = 0, guest = 0, placeholders = 0, clears = 0, resolves = 0;
  uint64_t loads = 0;  // guest textures since the start
};

// The renderer's thread, for every draw: the registers it is drawn with, its target's size, its vertex program.
void NoteDraw(const uint32_t* registers, uint32_t width, uint32_t height, uint64_t vs);
// The renderer's thread: the number under which the frame's brightness will be reported.
uint64_t CurrentFrame();
// Any thread: the brightness texel, four half floats.
void NoteBrightness(uint64_t frame, const std::array<uint16_t, 4>& texel);
// The renderer's thread, at the end of a frame.
void EndFrame(const FrameFacts& facts);

}  // namespace native_x_renderer::flicker
