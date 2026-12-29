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
// Here all of it is done: the same comparisons in the same order, the claim with the game's own compare-and-exchange
// (sub_83001A50) and the job by the game's own functions. The rest of the game's version was still 6 % of the main thread
// and 3 % of each of the others for the jobs that there were (profile of 22 December, log 015).
#include "bfbc2_recomp_init.h"

#include <cstdint>
#include <immintrin.h>

REX_EXTERN(__imp__sub_83004DD0);
REX_EXTERN(sub_83001A50);  // (entry, expected, new): 1 when it was changed
REX_EXTERN(sub_83002900);  // the job's list of those that wait for it: enter, leave
REX_EXTERN(sub_83002968);
REX_EXTERN(sub_83003058);  // the job is over
REX_EXTERN(sub_83004C30);  // runs the job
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
  const uint32_t entry = table + 8 * uint32_t(found);
  const uint64_t open = REX_LOAD_U64(entry);
  if (!(~(uint32_t(open >> 32) >> 21) & kinds)) {
    ctx.r3.u64 = 0;
    return;
  }
  constexpr uint64_t kState = 0x1FFFFFFFFFFFFFFFull;  // the top bits say what is done with it
  const uint64_t waits = open & kState, runs = waits | 0x2000000000000000ull, over = waits | 0x6000000000000000ull;
  // The game's function's own frame, for the functions it calls.
  const uint64_t link = ctx.lr, stack = ctx.r1.u64;
  ctx.r1.u64 = ctx.r1.u32 - 0xF0;
  REX_STORE_U32(ctx.r1.u32, uint32_t(stack));
  const auto change = [&](uint64_t from, uint64_t to) {
    ctx.r3.u64 = entry;
    ctx.r4.u64 = from;
    ctx.r5.u64 = to;
    sub_83001A50(ctx, base);
    return (ctx.r3.u32 & 0xFF) != 0;
  };
  const auto call = [&](PPCFunc* function, uint32_t object) {
    ctx.r3.u64 = object;
    function(ctx, base);
  };
  uint64_t ran = 0;
  if (change(waits, runs)) {
    const uint32_t job = REX_LOAD_U32(scheduler + 4) + uint32_t(found) * 0x290;
    call(sub_83004C30, job);
    if (REX_LOAD_U8(job + 0x29)) {
      const uint32_t list = job + 0x270;
      call(sub_83002900, list);
      (void)change(runs, over);
      call(sub_83003058, job);
      call(sub_83002968, list);
    } else {
      (void)change(runs, REX_LOAD_U8(REX_LOAD_U32(scheduler + 0x634)) ? over : ~0ull);
    }
    const uint32_t told = REX_LOAD_U32(REX_LOAD_U32(scheduler) + 0x20);
    ctx.r3.u64 = scheduler;
    ctx.ctr.u64 = told;
    REX_CALL_INDIRECT_FUNC(told);
    ran = 1;
  }
  ctx.r1.u64 = stack;
  ctx.lr = link;
  ctx.r3.u64 = ran;
}
