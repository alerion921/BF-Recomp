// Compiled into PS Restored's plugin module (bfbc2_recomp_PsRestored, CMakeLists.txt). Hooks for
// the instructions in the plugin that the runtime does not implement
// (config/plugins/psrestored.toml): each runs in place of its instruction.
#include "bfbc2_recomp_init.h"

// isync and icbi, after the plugin patched the game's code. Recompiled code does not run what is
// in guest memory, so there is no instruction cache to sync.
void Bfbc2PsrCacheSync(PPCRegister& r3) {
  (void)r3;
}

// mfspr r3, 268 (the time base), read as the generated code reads mftb.
void Bfbc2PsrTimeBase(PPCRegister& r3) {
  r3.u64 = REX_QUERY_TIMEBASE();
}
