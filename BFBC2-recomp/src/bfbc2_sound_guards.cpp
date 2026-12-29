// Compiled into GameDlc (Title Update 6). What the game tells XAudio2 to do with a sound, before XAudio2 believes it.
//
// XAudio2's voices take any number for a volume, a pitch or a filter. One that is none (NaN) goes into the mix and stays
// there: a filter or a reverb keeps its last samples and never gets rid of it. A filter outside of what the library
// allows (frequency 0 to 1, 1/Q up to 1.5) grows with every sample until it gets there. Matches with weapons and
// maps of other games came to that five times ("Replaced non-finite guest samples", logs 128, 152, 160, 161 and 164),
// and on Sharqi Peninsula it was loud static (28 December 2026). BFBC2's own levels never did.
//
// The voices (vtables at 82A6D518, 82A6D6A0 and 82A6D738): sub_8322F8A8 and sub_8323C600 SetVolume, sub_8322F960 and
// sub_8323B400 SetChannelVolumes, sub_8323BD90 SetOutputMatrix, sub_83230198 SetFrequencyRatio, sub_8323B1A8
// SetFilterParameters, sub_8323B2B0 SetOutputFilterParameters, sub_8323BBE8 SetEffectParameters.
#include "bfbc2_recomp_init.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>

#include <rex/logging/log_category.h>
#include <rex/ppc/recompiled_code.h>

namespace {
constexpr uint32_t kMostLevels = 64;  // eight speakers from eight channels

void Told(const PPCContext& ctx, const char* what, double value) {
  static std::atomic<uint32_t> told{0};
  const uint32_t count = told.fetch_add(1, std::memory_order_relaxed) + 1;
  if (count <= 12 || !(count & (count - 1))) {
    REXLOG_WARN("[Audio] a sound asks for {} {} (from {:08X}, number {}): not taken", what, value, uint32_t(ctx.lr), count);
  }
}

float Read(uint8_t* base, uint32_t address) { return std::bit_cast<float>(uint32_t(REX_LOAD_U32(address))); }
void Write(uint8_t* base, uint32_t address, float value) { REX_STORE_U32(address, std::bit_cast<uint32_t>(value)); }

void Number(PPCContext& ctx, const char* what, double instead) {
  if (std::isfinite(ctx.f1.f64)) return;
  Told(ctx, what, ctx.f1.f64);
  ctx.f1.f64 = instead;
}

void Levels(PPCContext& ctx, uint8_t* base, const char* what, uint32_t address, uint32_t number) {
  if (!address || number > kMostLevels) return;
  for (uint32_t i = 0; i < number; ++i) {
    const float level = Read(base, address + 4 * i);
    if (std::isfinite(level)) continue;
    Told(ctx, what, level);
    Write(base, address + 4 * i, 0.0f);
  }
}

// XAUDIO2_FILTER_PARAMETERS: the type, the frequency, 1/Q
void Filter(PPCContext& ctx, uint8_t* base, uint32_t address) {
  if (!address) return;
  const float frequency = Read(base, address + 4), one_over_q = Read(base, address + 8);
  if (!(frequency >= 0.0f && frequency <= 1.0f)) {
    Told(ctx, "a filter's frequency of", frequency);
    Write(base, address + 4, frequency < 0.0f ? 0.0f : 1.0f);
  }
  if (!(one_over_q >= 0.0f && one_over_q <= 1.5f)) {
    Told(ctx, "a filter's 1/Q of", one_over_q);
    Write(base, address + 8, one_over_q > 1.5f ? 1.5f : 1.0f);
  }
}
}  // namespace

REX_EXTERN(__imp__sub_8322F8A8);
REX_HOOK_RAW(sub_8322F8A8) {
  Number(ctx, "a volume of", 0.0);
  __imp__sub_8322F8A8(ctx, base);
}

REX_EXTERN(__imp__sub_8323C600);
REX_HOOK_RAW(sub_8323C600) {
  Number(ctx, "a volume of", 0.0);
  __imp__sub_8323C600(ctx, base);
}

REX_EXTERN(__imp__sub_83230198);
REX_HOOK_RAW(sub_83230198) {
  Number(ctx, "a pitch of", 1.0);
  __imp__sub_83230198(ctx, base);
}

REX_EXTERN(__imp__sub_8322F960);
REX_HOOK_RAW(sub_8322F960) {
  Levels(ctx, base, "a channel's volume of", ctx.r5.u32, ctx.r4.u32);
  __imp__sub_8322F960(ctx, base);
}

REX_EXTERN(__imp__sub_8323B400);
REX_HOOK_RAW(sub_8323B400) {
  Levels(ctx, base, "a channel's volume of", ctx.r5.u32, ctx.r4.u32);
  __imp__sub_8323B400(ctx, base);
}

REX_EXTERN(__imp__sub_8323BD90);
REX_HOOK_RAW(sub_8323BD90) {
  if (ctx.r5.u32 <= 8 && ctx.r6.u32 <= 8) Levels(ctx, base, "a speaker's volume of", ctx.r7.u32, ctx.r5.u32 * ctx.r6.u32);
  __imp__sub_8323BD90(ctx, base);
}

REX_EXTERN(__imp__sub_8323B1A8);
REX_HOOK_RAW(sub_8323B1A8) {
  Filter(ctx, base, ctx.r4.u32);
  __imp__sub_8323B1A8(ctx, base);
}

REX_EXTERN(__imp__sub_8323B2B0);
REX_HOOK_RAW(sub_8323B2B0) {
  Filter(ctx, base, ctx.r5.u32);
  __imp__sub_8323B2B0(ctx, base);
}

// SetEffectParameters(effect, data, bytes): what the numbers mean is the effect's matter; with one that is none it
// keeps what it had.
REX_EXTERN(__imp__sub_8323BBE8);
REX_HOOK_RAW(sub_8323BBE8) {
  const uint32_t data = ctx.r5.u32, size = ctx.r6.u32;
  if (data && !(data & 3) && size <= 1024) {
    for (uint32_t at = 0; at + 4 <= size; at += 4) {
      // Just what arithmetic makes, 0/0 and 1/0: a setting can be a whole number too, and -1 looks like no number.
      const uint32_t bits = REX_LOAD_U32(data + at) & 0x7FFFFFFF;
      if (bits != 0x7F800000 && bits != 0x7FC00000) continue;
      Told(ctx, "an effect's setting of", Read(base, data + at));
      ctx.r3.u64 = 0;
      return;
    }
  }
  __imp__sub_8323BBE8(ctx, base);
}
