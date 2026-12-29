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
//
// XAudio2 is only the way out, though. A match's sounds are mixed before it, by EA's rw::audio::core, a chain of plug-ins
// for each voice and each bus (their list from 8363D808: process, name, size, create, ...). In log 166 the mix held no
// numbers sixteen seconds after the spawn on Sharqi Peninsula while none of the functions above had been given one, and
// then the match was silent until it was left: one plug-in on the way out kept them. So each plug-in's settings are looked
// at before it works (+16: pairs of a kind and a value), and its samples after; what holds no numbers is emptied and
// starts again, instead of taking the sound of the whole match with it.
//
// Where most of that came from: a plug-in remembers how loud it was for each speaker, and goes from there to the new
// loudness within a block of 256 samples. All of them write those down when they are made (Send sub_83007890, MatrixPanner
// sub_83007B10, GainFader sub_83008248) but Pan2D1, which places a sound around the player (sub_83008040): it starts from
// whatever lay in that memory, unless it is told that it begins. Two thousand sounds of an hour on Karkand did (log 168,
// 29 December 2026), each a block of noise: emptied above where it was no sound anymore, and a crackle where it was just
// too loud. Now it starts from silence.
#include "bfbc2_recomp_init.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>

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

namespace {
constexpr uint32_t kFloat = 0x7FF7FFF1;  // the kind of a setting that is a float

// What a plug-in keeps from one block of samples to the next, and so has to forget.
enum class Memory { kNothing, kFilters56, kFilters64, kButterworth, kCompressor, kResample, kReverb };

void Zero(uint8_t* base, uint32_t address, uint32_t bytes) {
  for (uint32_t at = 0; at + 4 <= bytes; at += 4) REX_STORE_U32(address + at, 0);
}

void Forget(uint8_t* base, uint32_t plug, uint32_t channels, Memory memory) {
  switch (memory) {
    case Memory::kNothing: break;
    // Four samples for each channel (sub_830128E0), and for a filter that comes out of something that is no number its
    // factors again: the frequency they were made for is one that nobody asks for.
    case Memory::kFilters56:
      Zero(base, plug + 56, 16 * channels);
      Write(base, plug + 204, -1.0f);
      break;
    case Memory::kFilters64:
      Zero(base, plug + 64, 16 * channels);
      Write(base, plug + 216, -1.0f);
      break;
    // As sub_83018DD8 does.
    case Memory::kButterworth: {
      const uint32_t filter = plug + REX_LOAD_U16(plug + 80), number = REX_LOAD_U32(filter + 40);
      if (number > 64) break;
      Zero(base, filter + REX_LOAD_U16(filter + 44), 20 * number);
      Zero(base, filter + REX_LOAD_U16(filter + 46), 20 * number);
      Write(base, plug + 68, -1.0f);
      break;
    }
    case Memory::kCompressor:
      Zero(base, plug + 88, 32);  // sub_8301BAE8
      Write(base, plug + 232, 1e9f);
      break;
    case Memory::kResample: Zero(base, plug + REX_LOAD_U16(plug + 76), 24 * channels); break;
    // sub_8301EE10 empties its buffers where this is 0; the two rooms are made again when their settings are new.
    case Memory::kReverb:
      REX_STORE_U8(plug + 244 + 176, 0);
      Write(base, plug + 56, -1.0f);
      Write(base, plug + 60, -1.0f);
      break;
  }
}

bool Tell(std::atomic<uint32_t>& told, uint32_t& count) {
  count = told.fetch_add(1, std::memory_order_relaxed) + 1;
  return count <= 12 || !(count & (count - 1));
}

void Settings(uint8_t* base, uint32_t plug, const char* name, uint32_t settings) {
  const uint32_t list = REX_LOAD_U32(plug + 16);
  if (!list) return;
  for (uint32_t i = 0; i < settings; ++i) {
    const uint32_t at = list + 8 * i;
    if (REX_LOAD_U32(at) != kFloat || std::isfinite(Read(base, at + 4))) continue;
    Write(base, at + 4, 0.0f);
    static std::atomic<uint32_t> told{0};
    uint32_t count = 0;
    if (Tell(told, count)) REXLOG_WARN("[Audio] {} is given no number as setting {} (number {}): 0 instead", name, i, count);
  }
}

// The samples that the plug-in leaves for the next one: the mixer's (r4) buffer at +28, its samples at +4, as many for
// each channel as +14 says, the plug-in's channels at +42.
void Samples(uint8_t* base, uint32_t plug, uint32_t mixer, const char* name, uint32_t settings, Memory memory) {
  const uint32_t buffer = REX_LOAD_U32(mixer + 28), channels = REX_LOAD_U8(plug + 42);
  if (!buffer || !channels || channels > 8) return;
  const uint32_t samples = REX_LOAD_U32(buffer + 4), each = REX_LOAD_U16(buffer + 14);
  const uint32_t length = std::min<uint32_t>(each, 256);
  if (!samples || !length) return;
  // No number, or beyond what sound can be (16 million): the exponent is in the first two bytes of the big-endian float.
  uint32_t bad = 0;
  for (uint32_t c = 0; c < channels; ++c) {
    const auto* row = const_cast<const uint8_t*>(&REX_LOAD_U8(samples + 4 * each * c));
    for (uint32_t i = 0; i < length; ++i) {
      uint32_t raw;
      std::memcpy(&raw, row + 4 * i, 4);
      const uint32_t exponent = ((raw & 0x7F) << 1) | ((raw >> 15) & 1);
      bad |= uint32_t(exponent >= 151);
    }
  }
  if (!bad) return;
  static std::atomic<uint32_t> told{0};
  uint32_t count = 0;
  if (Tell(told, count)) {
    float first[4]{};
    const uint32_t list = REX_LOAD_U32(plug + 16);
    for (uint32_t i = 0; list && i < std::min<uint32_t>(settings, 4); ++i) first[i] = Read(base, list + 8 * i + 4);
    REXLOG_WARN("[Audio] {} makes samples that are no sound (settings {} {} {} {}, number {}): emptied", name, first[0],
                first[1], first[2], first[3], count);
  }
  for (uint32_t c = 0; c < channels; ++c) Zero(base, samples + 4 * each * c, 4 * length);
  Forget(base, plug, channels, memory);
}
}  // namespace

#define BFBC2_SOUND_PLUG(function, name, settings, memory)      \
  REX_EXTERN(__imp__##function);                                \
  REX_HOOK_RAW(function) {                                      \
    const uint32_t plug = ctx.r3.u32, mixer = ctx.r4.u32;       \
    Settings(base, plug, name, settings);                       \
    __imp__##function(ctx, base);                               \
    Samples(base, plug, mixer, name, settings, Memory::memory); \
  }

BFBC2_SOUND_PLUG(sub_83014828, "SndPlayer1", 0, kNothing)
BFBC2_SOUND_PLUG(sub_83015D70, "Resample", 1, kResample)
BFBC2_SOUND_PLUG(sub_8300FE90, "SubMix", 0, kNothing)
BFBC2_SOUND_PLUG(sub_83010628, "Send", 1, kNothing)
BFBC2_SOUND_PLUG(sub_830109D8, "MatrixPanner", 8, kNothing)
BFBC2_SOUND_PLUG(sub_830116F8, "Pan2D1", 11, kNothing)
BFBC2_SOUND_PLUG(sub_83011DD8, "GainFader", 1, kNothing)
BFBC2_SOUND_PLUG(sub_83010B60, "LowPassButterworth", 2, kButterworth)
BFBC2_SOUND_PLUG(sub_830120B8, "LowPassIir2", 1, kFilters56)
BFBC2_SOUND_PLUG(sub_83012900, "HighPassIir2", 1, kFilters56)
BFBC2_SOUND_PLUG(sub_83013DF8, "LowShelfIir2", 2, kFilters64)
BFBC2_SOUND_PLUG(sub_83013F98, "HighShelfIir2", 2, kFilters64)
BFBC2_SOUND_PLUG(sub_830142D8, "Compressor1", 5, kCompressor)
BFBC2_SOUND_PLUG(sub_83014498, "DistortionClip", 1, kNothing)
BFBC2_SOUND_PLUG(sub_83015FD0, "ReverbIR1", 8, kReverb)
#undef BFBC2_SOUND_PLUG

REX_EXTERN(__imp__sub_83008040);
REX_HOOK_RAW(sub_83008040) {
  // Eight inputs with eight speakers each, then the settings they were made for, and a factor that is only written for
  // some of its kinds.
  constexpr uint32_t kLoudness = 452, kMadeFor = 708, kFactor = 752;
  const uint32_t plug = ctx.r3.u32;
  if (plug) {
    Zero(base, plug + kLoudness, kMadeFor - kLoudness);
    Write(base, plug + kFactor, 1.0f);
  }
  __imp__sub_83008040(ctx, base);
  if (plug) Write(base, plug + kMadeFor, -1e30f);  // no angle: they are made for the first block in any case
}
