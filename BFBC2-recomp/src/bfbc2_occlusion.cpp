// Compiled into GameDlc. The game's test whether a box is hidden behind others, on the coarse picture of the world that it
// draws for each tick (sub_82EEE5B8: box, the picture's width, height and address; 1 hidden, 0 to be seen).
//
// main.cpp turns that picture off (Occlusion.Enable false), because things vanished with it for a moment. One of the
// callers, the job sub_82EFFB58, goes by a mark of its own (+0x81) that can be set while there is no picture (+0x90 is
// 0), and reads from address 0 on. That ended an Onslaught match on Valparaiso after two and a half minutes, 28 Dec 2026
// (log 144).
#include "bfbc2_recomp_init.h"

#include <rex/ppc/recompiled_code.h>

REX_EXTERN(__imp__sub_82EEE5B8);
REX_HOOK_RAW(sub_82EEE5B8) {
  if (!ctx.r6.u32) {
    ctx.r3.u64 = 0;
    return;
  }
  __imp__sub_82EEE5B8(ctx, base);
}
