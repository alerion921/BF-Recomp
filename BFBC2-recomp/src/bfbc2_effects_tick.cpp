// Particles (smoke, fire, dust, explosions) above 30 FPS: BF1943 Reborn's bf_effects_tick (bf/src/effects.cpp), on
// Title Update 6's game_03.xex.
//
// A match simulates 30 ticks a second (the log's [FrameTiming] line: 270 to 300 client frames, 30.0 simulation ticks);
// the client's frame (sub_82C093E8) steps the particle manager every frame through sub_82CE92D8, which calls
// sub_82F73948(manager = client+0x5C, r5 = (client+0x9C)->+4, r6 = the camera, f1 = the frame's time) and stores the job
// it returns, for the client to wait for (82C09974: none when 0). Without a manager the client calls sub_831FCBE8(r5, 1)
// itself (82CE93E4), and the manager makes the same call (82F73A74, with r28 = r5). Above 30 FPS the emitters that sit
// on entities (wrecks, vehicles, fires) move only in the ticks, and what the game counts per update came several times
// a tick (Kristian, 21 Dec 2026, at 300 FPS: explosions and flames "super speedy", smoke and burning wrecks flickering).
//
// bfbc2_effects_tick: the manager steps on the frames a tick ran, with the time since its last step, as at 30 FPS (the
// console's rhythm); the frames between draw the particles where that step left them (the quads still face each
// frame's camera, and bfbc2_smooth_objects.cpp still moves the emitters between ticks). A held frame does what the
// client does without a manager and hands back no job, as that path does. A frame whose tick count was not seen
// (Bfbc2ClientStep did not run), a frame outside a match's fill-in frames, or a quarter second without a step steps as
// before.
#include "bfbc2_recomp_init.h"

#include <cstdint>
#include <cstring>

#include "bfbc2_settings_access.h"
#include "bfbc2_tick_frame.h"
#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_runtime.h>

namespace {
uint32_t g_last_tick = 0, g_last_frame = 0;
bool g_stepped_once = false;
double g_pending = 0;  // the frames' time since the manager's last step
}  // namespace

// Midasm hook at 0x82CE93D8 (bl sub_82F73948), registers ctx; true jumps to 0x82CE93DC (stw r3,0(r29)).
bool Bfbc2EffectsTick(PPCContext& ctx) {
  const bfbc2::TickFrame f = bfbc2::CurrentTickFrame();
  const bool gate = bfbc2::ReadSetting<bool>("bfbc2.bfbc2_effects_tick", true) && f.active;
  if (!gate) {
    g_stepped_once = false;
    g_pending = 0;
    return false;  // the manager steps with this frame's time, as before
  }
  g_pending += ctx.f1.f64;
  const bool new_frame = f.frame != g_last_frame;
  g_last_frame = f.frame;
  // A held frame: no tick since the last step (this frame counted by Bfbc2ClientStep), unless a hitch left a long time
  // waiting.
  if (g_stepped_once && new_frame && f.tick == g_last_tick && g_pending < 0.25) {
    auto* memory = REX_GUEST_MEMORY();
    const uint32_t sp = ctx.r1.u32 & ~3u;
    if (memory && sp) {
      auto span = memory->GetWritableSpan(sp, 4);
      if (span && span->data()) {
        // Recompiled code takes the host address of guest address 0.
        uint8_t* const base = reinterpret_cast<uint8_t*>(span->data()) - sp;
        PPCContext call = ctx;
        call.r3.u64 = ctx.r5.u64;
        call.r4.u64 = 1;
        call.lr = 0;
        sub_831FCBE8(call, base);
        ctx.r3.u64 = 0;  // no job to wait for
        return true;
      }
    }
  }
  g_last_tick = f.tick;
  g_stepped_once = true;
  ctx.f1.f64 = g_pending;
  g_pending = 0;
  return false;
}
