// Compiled into GameDlc (Title Update 6). The search for the next job, which the game's threads do over and over.
//
// sub_83004DD0(scheduler r3, kinds r4) looks through the scheduler's table for the job that is due first: +8 the
// entries' states (u64 each), +16 how many; an entry counts with the kinds that this thread does not take set in its
// top bits, so those come last, and the lowest is taken. Then it is checked again, claimed and run; 1 when one was run.
// The compiler that made the game left this function unoptimised (every step goes through the stack and a call for each
// entry), and it is asked far more often than there is a job: while the main thread waits for the frame's jobs
// (sub_82D1E8B8 polls it) it was 42 % of that thread's time in a match, and the threads that do the jobs go through it
// between any two of them. (Profile of 22 December, log 263.)
//
// Here the search alone is done first, with the same comparisons in the same order. Without a job that this thread takes
// the answer is the game's 0, at once; with one the game's own function claims and runs it.
#include "bfbc2_recomp_init.h"

#include <cstdint>
#include <immintrin.h>

REX_EXTERN(__imp__sub_83004DD0);
REX_HOOK_RAW(sub_83004DD0) {
  const uint32_t scheduler = ctx.r3.u32, kinds = ctx.r4.u32 & 0xFF;
  const int32_t count = int32_t(REX_LOAD_U32(scheduler + 16));
  const uint32_t table = REX_LOAD_U32(scheduler + 8);
  const uint64_t others = uint64_t((~kinds & 0xFF) << 21) << 32;  // sub_83001B18
  uint64_t least = ~0ull;
  int32_t found = -1;
  for (int32_t i = 0; i < count; ++i) {
    const uint64_t state = REX_LOAD_U64(table + 8 * uint32_t(i)) | others;
    if (state < least) least = state, found = i;
  }
  // sub_83001B30: the entry as it is now, and whether it is of a kind that this thread takes and free.
  if (found < 0 || !(~(uint32_t(REX_LOAD_U64(table + 8 * uint32_t(found)) >> 32) >> 21) & kinds)) {
    _mm_pause();  // the caller asks again at once: the core's other thread may be the one with the job
    ctx.r3.u64 = 0;
    return;
  }
  __imp__sub_83004DD0(ctx, base);
}
