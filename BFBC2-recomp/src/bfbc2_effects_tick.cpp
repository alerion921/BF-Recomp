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
// Use the actual tick count. The camera's interpolation tick also changes when
// smoothing resumes and doesn't count multiple ticks in a catch-up frame.
#include "bfbc2_recomp_init.h"

#include <cmath>
#include <cstdint>

#include "bfbc2_settings_access.h"
#include "bfbc2_tick_frame.h"
#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging/log_category.h>

namespace {
// The match loop and the particle dispatch (sub_82CE92D8) run on the same
// client thread. Accumulate the game's own steps, including catch-up ticks.
struct TickTime {
  uint32_t ticks = 0;
  double seconds = 0;
};
thread_local TickTime match_time;
}  // namespace

// TU6 82C098A8, the match loop only. The game already uses the tick interval
// (sub_82CC9568) for f1. Its second delta is a moving average of *render*
// intervals (sub_82CCCD20). sub_82BF6BA8 forwards it only on the last tick,
// via 82CEDBE8 -> 82CCA460 -> client physics vtable +80. Leave the ordinary
// tick, campaign, zero-time pauses and the independent server clock alone.
void Bfbc2MatchPhysicsTime(PPCRegister& step, PPCRegister& elapsed,
                          PPCRegister& count, PPCRegister& index) {
  if (!index.u32) match_time = {};
  if (index.u32 != match_time.ticks || index.u32 >= count.u32 || count.u32 > 8 ||
      !(step.f64 > 0.0 && step.f64 <= 0.25)) return;
  match_time.seconds += step.f64;
  if (++match_time.ticks != count.u32) return;
  const double simulated = match_time.seconds;
  if (!(simulated <= 0.25 && elapsed.f64 > 0.0 && elapsed.f64 < simulated * 0.98)) return;
  if (!bfbc2::ReadSetting<bool>("bfbc2.bfbc2_match_physics_time", true)) return;
  static thread_local bool reported = false;
  if (!reported) {
    reported = true;
    REXLOG_INFO("[MatchPhysics] client delta {:.3f} ms -> {:.3f} ms for {} ticks",
                elapsed.f64 * 1000.0, simulated * 1000.0, count.u32);
  }
  elapsed.f64 = static_cast<float>(simulated);
}

// TU6 82CE93D8. True jumps to the store of the returned job handle.
bool Bfbc2EffectsTick(PPCContext& ctx) {
  const bfbc2::TickFrame f = bfbc2::CurrentTickFrame();
  struct ManagerClock {
    uint32_t manager = 0, frame = 0, held = 0, steps = 0;
    double pending = 0;
  };
  static thread_local ManagerClock clock;
  const uint32_t manager = ctx.r3.u32;
  if (!f.tick_effects || !manager || !std::isfinite(ctx.f1.f64) || ctx.f1.f64 < 0.0) {
    clock = {};
    return false;
  }
  if (clock.manager != manager || f.frame != clock.frame + 1) {
    clock = {manager, f.frame};
    return false;
  }
  clock.frame = f.frame;
  clock.pending += ctx.f1.f64;
  if (!f.simulated_ticks && clock.pending < 0.25) {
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
        ++clock.held;
        ctx.r3.u64 = 0;  // no job to wait for
        return true;
      }
    }
  }
  // A variable number of renders fit between ticks. Timing a step by those
  // renders makes the velocity alternate, even for constant motion. Respect
  // pauses and fall back to elapsed time on long gaps or a missing tick.
  if (clock.pending > 0 && clock.pending < 0.25 && f.simulated_ticks &&
      f.simulated_ticks == match_time.ticks && match_time.seconds < 0.25) {
    ctx.f1.f64 = static_cast<float>(match_time.seconds);
  } else {
    ctx.f1.f64 = clock.pending;
  }
  clock.pending = 0;
  if (++clock.steps == 150) {
    REXLOG_INFO("[EffectsTick] 150 manager steps, {} intermediate frames held, last step {:.3f} ms",
                clock.held, ctx.f1.f64 * 1000.0);
  }
  return false;
}
