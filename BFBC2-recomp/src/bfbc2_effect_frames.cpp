// Compiled into Game and GameDlc. Particle effects advance by elapsed time, with
// one exception: 27 of the game's emitters (bullet sparks, hit flashes, muzzle
// fire, shell sparks) end after a number of updates, LifetimeFrameCount in their
// data. That number was chosen for 30 updates a second. At 165 fps such an
// emitter lived a fifth of the time and gave fewer sparks.
#include "bfbc2_recomp_init.h"

#include <cstdint>

// r11: updates of the emitter so far. r10: the most it may have. f13: its age in
// seconds. Any number of updates up to r10 keeps it alive. On the console it
// ended with update r10 + 1, so that is the time it gets here.
void Bfbc2EmitterFrames(PPCRegister& updates, PPCRegister& limit, PPCRegister& age) {
  if (updates.u64 <= limit.u64) return;
  constexpr double kConsoleFrame = 1.0 / 30.0;
  // A little less, for frames that are not exactly 1/30 s at 30 fps.
  const double end = double(limit.u64 + 1) * kConsoleFrame - 0.004;
  if (age.f64 < end) updates.u64 = limit.u64;
}
