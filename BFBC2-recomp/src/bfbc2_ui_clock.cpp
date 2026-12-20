// Compiled into Game and GameDlc. The HUD, the menus and the text screens are
// Flash movies. The game advances them by a fixed 33 ms on every interface
// update and updates once per rendered frame, which is right at 30 fps only: at
// 165 fps the movies ran five times too fast. These hooks give the movies the
// time that really passed, whatever the frame rate.
#include "bfbc2_recomp_init.h"

#include <algorithm>
#include <chrono>

#include <rex/logging/log_category.h>

namespace {
using Clock = std::chrono::steady_clock;
}  // namespace

// r4: milliseconds for the movie player. It keeps what is left of a movie frame
// itself, so short steps are fine.
void Bfbc2MovieTime(PPCRegister& milliseconds) {
  static Clock::time_point last{};
  static double left = 0;
  const auto now = Clock::now();
  const bool first = last == Clock::time_point{};
  const double passed = first ? double(milliseconds.u32)
                              : std::chrono::duration<double, std::milli>(now - last).count();
  last = now;
  if (first) REXLOG_INFO("[UiClock] interface movies follow real time instead of {} ms a frame", milliseconds.u32);
  // Loading can hold the interface for seconds. Do not replay that at once.
  left += std::clamp(passed, 0.0, 100.0);
  const auto whole = uint32_t(left);
  left -= whole;
  milliseconds.u64 = whole;
}

// GameDlc only. r11: interface updates since the Onslaught clock was last sent
// to its movie, which runs the clock on from there. The game sends it every
// tenth update, meaning three times a second.
void Bfbc2LevelTimerSync(PPCRegister& updates) {
  static Clock::time_point last{};
  if (updates.s32 < 10) return;
  const auto now = Clock::now();
  if (last != Clock::time_point{} && now - last < std::chrono::milliseconds(330)) {
    updates.s64 = 0;
    return;
  }
  last = now;
}
