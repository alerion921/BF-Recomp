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

#include <bit>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <unordered_set>

#include "bfbc2_settings_access.h"
#include "bfbc2_tick_frame.h"
#include "bfbc2_game_ui.h"
#include "bfbc2_ui_bridge.h"
#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging/log_category.h>
#include <rex/ppc/recompiled_code.h>

namespace {
// The match loop and the particle dispatch (sub_82CE92D8) run on the same
// client thread. Accumulate the game's own steps, including catch-up ticks.
struct TickTime {
  uint32_t ticks = 0;
  double seconds = 0;
};
thread_local TickTime match_time;

void ApplyPhysicsTime(PPCRegister& elapsed, const TickTime& time, bool campaign_server) {
  if (!(time.seconds > 0.0 && time.seconds <= 0.25 && elapsed.f64 > 0.0 && elapsed.f64 < time.seconds * 0.98)) return;
  if (!bfbc2::ReadSetting<bool>("bfbc2.bfbc2_match_physics_time", true)) return;
  static thread_local bool client_reported = false, server_reported = false;
  bool& reported = campaign_server ? server_reported : client_reported;
  if (!reported) {
    reported = true;
    REXLOG_INFO("[MatchPhysics] {} delta {:.3f} ms -> {:.3f} ms for {} ticks",
                campaign_server ? "campaign server" : "client", elapsed.f64 * 1000.0, time.seconds * 1000.0, time.ticks);
  }
  elapsed.f64 = static_cast<float>(time.seconds);
}
}  // namespace

// TU6 82C098A8, the fixed-step client loop. The game already uses the tick interval
// (sub_82CC9568) for f1. Its second delta is a moving average of *render*
// intervals (sub_82CCCD20). sub_82BF6BA8 forwards it only on the last tick,
// via 82CEDBE8 -> 82CCA460 -> client physics vtable +80.
void Bfbc2MatchPhysicsTime(PPCRegister& step, PPCRegister& elapsed,
                          PPCRegister& count, PPCRegister& index) {
  if (!index.u32) match_time = {};
  if (index.u32 != match_time.ticks || index.u32 >= count.u32 || count.u32 > 8 ||
      !(step.f64 > 0.0 && step.f64 <= 0.25)) return;
  match_time.seconds += step.f64;
  if (++match_time.ticks != count.u32) return;
  ApplyPhysicsTime(elapsed, match_time, false);
}

// TU6 82D7050C. Only Bfbc2StepPath sends a single-player server through this
// loop. It reuses the same step (f28) for every tick; only the last forwards
// f2 through 82D6A628 -> 82C11418 -> 82CCA460. Keep the client's particle
// accumulator separate, even when both loops run on the same thread.
void Bfbc2CampaignServerPhysicsTime(PPCContext& ctx) {
  const uint32_t count = ctx.r6.u32;
  if (!count || count > 3 || ctx.r7.u32 != count - 1) return;
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || !ctx.r3.u32) return;
  const auto single = memory->Load<uint8_t>(ctx.r3.u32 + 0x1E);
  if (!single || !*single) return;
  ApplyPhysicsTime(ctx.f2, {count, ctx.f1.f64 * count}, true);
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

namespace {

bool HostedMatch() {
  const auto* bridge = bfbc2::GameUiBridge();
  return bridge && bridge->hosting.on.load(std::memory_order_relaxed);
}

uint32_t AudioWord(uint32_t address) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || address < 0x10000) return 0;
  const auto value = memory->Load<rex::be_u32>(address);
  return value ? static_cast<uint32_t>(*value) : 0;
}

bool AudioStore(uint32_t address, uint32_t value) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || address < 0x10000) return false;
  auto span = memory->GetWritableSpan(address, 4);
  if (!span || !span->data()) return false;
  const uint8_t bytes[4] = {uint8_t(value >> 24), uint8_t(value >> 16), uint8_t(value >> 8), uint8_t(value)};
  std::memcpy(span->data(), bytes, 4);
  return true;
}

// Some converted map packs reference sound templates whose wave resources are missing. The game's lookup then
// returns no template and leaves descriptor+52 null; playback reads through that pointer. Keep a readable placeholder
// there and skip the playback path instead of dereferencing null.
uint32_t DummyAudioTemplate() {
  static uint32_t address = [] {
    auto* memory = REX_GUEST_MEMORY();
    if (!memory) return 0u;
    auto made = memory->Allocate(128, 16, rex::kernel::GuestProtect::kReadWrite, rex::kernel::GuestHeap::kSystem);
    return made ? static_cast<uint32_t>(*made) : 0u;
  }();
  return address;
}

void ReportMissingAudio(const char* what, uint32_t value) {
  // Never serialize the audio jobs on the logger once the sample budget
  // has been exhausted. A single missing effect can recur every tick.
  static std::atomic<bool> full{false};
  if (full.load(std::memory_order_relaxed)) return;
  static std::mutex mutex;
  static std::unordered_set<uint64_t> seen;
  const uint64_t key = (uint64_t(uint32_t(what[0])) << 32) | value;
  std::lock_guard lock(mutex);
  if (seen.size() >= 32 || !seen.insert(key).second) return;
  if (seen.size() == 32) full.store(true, std::memory_order_relaxed);
  REXLOG_WARN("[Audio] {} {:#x}: skipping playback", what, value);
}

}  // namespace

// TU6 sub_833972C0, immediately after the descriptor lookup, before either
// wrapper constructor links it into the playing sounds. Skipping only Start
// leaves a null handle for the next mix pass (833882C0 -> 82F954E8).
bool Bfbc2SkipMissingHostSound(PPCContext& ctx) {
  if (!HostedMatch()) return false;
  const uint32_t sp = ctx.r1.u32 + rex::ppc::kRedZone;
  const uint32_t desc = AudioWord(sp + 80);
  if (!desc || !AudioWord(sp + 84) || !AudioWord(sp + 88)) {
    ReportMissingAudio("incomplete hosted sound lookup", desc);
    return true;
  }
  // A lookup can return a descriptor before its wave is resident. Leave
  // the slot empty for retry. In particular, don't let a sound we didn't
  // start clear shared mixer flags at 8339749C.
  const auto wave = AudioWord(desc + 52);
  if (wave) return false;
  ReportMissingAudio("unresolved hosted sound descriptor", desc);
  return true;
}

// A drop of the flamethrower hits a soldier. The game knows fire by the name of the bullet's material, "FireBullets": only
// then does a hit do its damage at once and set him on fire (+328, bit 7), and only a burning soldier can die of what the
// fire does afterwards (sub_82CBC148). Vietnam's maps alone have that material, so the armory gives the M1 another one
// everywhere else (bfbc2_armory.cpp), and all of this was lost: 20 damage spread over 7 seconds instead of 20 at once, and
// a soldier whose health ran out that way stood there without health and without having died. His player got a new one,
// and what was left of the old one in the world's collision ended the match (logs 165, 167 and 174, 29 December 2026).
// Fire is therefore also known by what it does: damage, more of it to spread, and the time for that. Nothing else has it.
void Bfbc2FireHitsSoldier(PPCRegister& fire, PPCRegister& bullet) {
  if (fire.u32 & 0xFF) return;
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || !bullet.u32) return;
  const auto positive = [&](uint32_t at) {
    const auto word = memory->Load<rex::be_u32>(bullet.u32 + at);
    return word && std::bit_cast<float>(uint32_t(*word)) > 0.0f;
  };
  // StartDamage, DamageToDistribute, DistributeDamageOverTime.
  if (positive(0xDC) && positive(0x114) && positive(0x11C)) fire.u64 = 1;
}

// A job can still visit a recycled broadphase entry. Check the actual
// register used by the guest, without rereading the object or taking a
// memory lock for every valid candidate. TU6 class tables live in the XEX.
bool Bfbc2StaleCollisionTarget(PPCRegister& table) {
  const uint32_t p = table.u32;
  if (!(p & 3) && p >= REX_IMAGE_BASE && p <= REX_IMAGE_BASE + REX_IMAGE_SIZE - 188) return false;
  // Accommodate aligned runtime tables if their virtual slot points to code.
  if (!(p & 3) && p >= 0x10000 && p <= 0xFFFFFF44) {
    const auto method = AudioWord(p + 184);
    if (!(method & 3) && method >= REX_CODE_BASE && method < REX_CODE_BASE + REX_CODE_SIZE) return false;
  }
  static std::atomic<unsigned> skipped{0};
  if (skipped.fetch_add(1, std::memory_order_relaxed) < 4)
    REXLOG_WARN("[Collision] skipped stale target table 0x{:08X}", p);
  return true;
}

// Both cached and newly created voices arrive here. Check the actual
// playback descriptor (r30), not a previous lookup's stack scratch.
bool Bfbc2InvalidHostPlayback(PPCRegister& descriptor, PPCRegister& wrapper) {
  if (!HostedMatch()) return false;
  if (descriptor.u32 && wrapper.u32 && AudioWord(descriptor.u32 + 52) && AudioWord(wrapper.u32 + 20))
    return false;
  ReportMissingAudio("invalid hosted playback slot", descriptor.u32);
  return true;
}

// A missing template leaves the slot in the sound graph empty. The graph
// still emits notifications for that index. Both queue formats carry the
// wrapper as their first word, and both listeners read its owner at +8.
bool Bfbc2MissingHostSoundEvent(PPCRegister& wrapper) {
  if (!HostedMatch() || (wrapper.u32 && AudioWord(wrapper.u32 + 8))) return false;
  ReportMissingAudio("orphaned hosted sound event", wrapper.u32);
  return true;
}

bool Bfbc2EmptyHostVoice(PPCRegister& handle) {
  return !handle.u32 && HostedMatch();
}

// TU6 82EDE2DC loads the section's draw data from r30+76. The submit
// helper assumes it is present and reads r4+20 after advancing its arena.
// Skip the call before allocation, but still pop the state pushed at 82EDE2D4.
bool Bfbc2MissingArmoryDraw(PPCRegister& data, PPCRegister& section) {
  if (data.u32) return false;
  const auto* bridge = bfbc2::GameUiBridge();
  const int set = bridge ? bridge->kit_set.load(std::memory_order_relaxed) : 0;
  if (set != 4 && set != 6) return false;  // all of them, or Battlefield 3's
  static std::atomic<uint32_t> missing{0};
  const auto count = missing.fetch_add(1, std::memory_order_relaxed) + 1;
  if (count <= 4 || (count & (count - 1)) == 0)
    REXLOG_WARN("[Armory] Skipped empty draw data for mixed kit section {} at 82EDE2E0 (total {})", section.u32, count);
  return true;
}

// TU6 sub_82E4E4D0 already returns 1 for a missing hit object. Its
// entity-less branch assumes a material at hit+48, even on converted maps.
bool Bfbc2EmptyHostHit(PPCRegister& material) {
  if (material.u32 || !HostedMatch()) return false;
  static std::once_flag report;
  std::call_once(report, [] { REXLOG_WARN("[Armory] ignored a hosted hit without entity or material"); });
  return true;
}

// SoundTemplate lookup by id: log only misses so the missing pack audio can be identified.
REX_EXTERN(__imp__sub_833900A8);
REX_HOOK_RAW(sub_833900A8) {
  const uint32_t id = ctx.r4.u32;
  __imp__sub_833900A8(ctx, base);
  if (!ctx.r3.u32) ReportMissingAudio("missing sound template", id);
}

// The descriptor's template is null when the lookup missed: leave the playback wrapper empty and give desc+52 a safe
// object for the caller's post-call float read. Returning early avoids calling into the null template.
REX_EXTERN(__imp__sub_833959D0);
REX_HOOK_RAW(sub_833959D0) {
  const uint32_t desc = ctx.r5.u32, wrapper = ctx.r7.u32;
  if (!desc || !AudioWord(desc + 52)) {
    // Hosted playback has a pre-dereference check at 83397408. Never
    // publish a dummy as a resolved template in a shared hosted graph.
    if (desc && !HostedMatch()) {
      const uint32_t dummy = DummyAudioTemplate();
      if (dummy) AudioStore(desc + 52, dummy);
    }
    if (wrapper) AudioStore(wrapper + 20, 0);
    ReportMissingAudio("missing sound template on descriptor", desc);
    return;
  }
  __imp__sub_833959D0(ctx, base);
}

// Playback of a wrapper with no sound handle: there is nothing to start, and calling through handle 0 crashes.
REX_EXTERN(__imp__sub_83387130);
REX_HOOK_RAW(sub_83387130) {
  const uint32_t wrapper = ctx.r3.u32;
  if (!wrapper || !AudioWord(wrapper + 20)) {
    ReportMissingAudio("empty sound playback handle", wrapper);
    return;
  }
  __imp__sub_83387130(ctx, base);
}
