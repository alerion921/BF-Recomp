// A player's own server at 60 steps a second instead of the console's 30, and the players who join it. After BF1943
// Reborn's bf_tick_rate (bf/src/tick_rate.cpp, vehicle_mouse.cpp, net_rate.cpp): the same engine, and each function
// here is the one that has the same instructions in Title Update 6's game_03.xex (CMakeLists.txt).
//
// Only UiBridge::tick_rate switches it on. The program sets that for a match of one's own or when a server says that it
// runs so (bfbc2_host.cpp, WantRate), and takes it back in the menu. PS Restored's servers run at 30, and with 0 every
// hook here hands on to the game untouched.
//
// Where the rate comes from:
// - A timer's step (sub_82CD5250) counts Game.MaxFps steps a second (sub_82CD2AF8 reads it, 30), or its own rate (+0x2C)
//   without one. The rate also gives its averages; the game's own sub_82CCCB80(timer, steps) makes them all again and
//   sets its clock to that many steps, so a switch is: the new rate, then that with the steps it has already.
// - A GameTime (rate +4, the kept 1 / rate +0x14 when +0x28 is set) gives each step its time: sub_82CC9568, and
//   sub_82CC9520 the seconds so far.
// - One shared 1/30 in the program's own data, 0x82A0E5B0.
// What the game counts by steps and not by time is put right below, so that a soldier runs, jumps and shoots at 60 as he
// does at 30.
#include "bfbc2_recomp_init.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <mutex>

#include <rex/logging/log_category.h>
#include <rex/ppc/recompiled_code.h>

#include "bfbc2_ui_bridge.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace bfbc2 {
UiBridge* GameUiBridge();  // bfbc2_server.cpp
}

namespace {

constexpr int kGame = 30, kFast = 60;
constexpr uint32_t kSharedStep = 0x82A0E5B0;
constexpr uint32_t kSharedBits = 0x3D088889;  // 1/30

// Something was made at another rate or switched to one: from then on what is used is looked at.
std::atomic<bool> g_switched{false};

int Rate() {
  static bfbc2::UiBridge* const bridge = bfbc2::GameUiBridge();
  return bridge && bridge->tick_rate.load(std::memory_order_relaxed) == kFast ? kFast : kGame;
}
bool Known(uint32_t rate) { return rate == uint32_t(kGame) || rate == uint32_t(kFast); }

uint32_t Get(const uint8_t* base, uint32_t at) {
  const uint8_t* p = base + at;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
void Put(uint8_t* base, uint32_t at, uint32_t v) {
  uint8_t* p = base + at;
  p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
}
float GetFloat(const uint8_t* base, uint32_t at) { return std::bit_cast<float>(Get(base, at)); }
void PutFloat(uint8_t* base, uint32_t at, float v) { Put(base, at, std::bit_cast<uint32_t>(v)); }

// What the game made while it ran: never the program's own, which cannot be written.
bool Made(uint32_t at) { return at >= 0x10000 && at < 0xF0000000 && !(at >= 0x82000000 && at < 0x84000000) && !(at & 3); }

// A share that the game takes at each step, for 30 steps a second: the one that takes as much in the same time.
float Share(float share, int rate) {
  if (!(share > 0.0f && share < 1.0f)) return share;
  return float(1.0 - std::pow(1.0 - double(share), double(kGame) / rate));
}

void SharedStep(uint8_t* base, int rate) {
#ifdef _WIN32
  static std::mutex mutex;
  std::lock_guard lock(mutex);
  const uint32_t want = rate == kGame ? kSharedBits : std::bit_cast<uint32_t>(float(1.0 / rate));
  const uint32_t now = Get(base, kSharedStep);
  if (now == want) return;
  if (now != kSharedBits && now != std::bit_cast<uint32_t>(float(1.0 / kFast))) return;  // not what it is taken for
  DWORD old = 0;
  if (!VirtualProtect(base + kSharedStep, 4, PAGE_READWRITE, &old)) return;
  Put(base, kSharedStep, want);
  VirtualProtect(base + kSharedStep, 4, old, &old);
#else
  (void)base, (void)rate;
#endif
}

// The most steps in one late picture, as long at any rate: the game's 2.
void MostSteps(uint8_t* base, uint32_t timer, int rate) {
  const uint32_t now = Get(base, timer + 0x38), want = uint32_t(2 * rate / kGame);
  if (now != want && (now == 2 || now == uint32_t(2 * kFast / kGame))) Put(base, timer + 0x38, want);
}

void KeepGameTime(uint8_t* base, uint32_t time) {
  if (!g_switched.load(std::memory_order_relaxed) || !Made(time)) return;
  const uint32_t was = Get(base, time + 4);
  const int rate = Rate();
  if (was == uint32_t(rate) || !Known(was)) return;
  Put(base, time + 4, uint32_t(rate));
  if (base[time + 0x28] && std::abs(GetFloat(base, time + 0x14) - 1.0f / float(was)) < 1e-5f) PutFloat(base, time + 0x14, float(1.0 / rate));
  REXLOG_INFO("[TickRate] the time at 0x{:08X} goes from {} to {} steps a second", time, was, rate);
}

}  // namespace

// ---- The rate

// Game.MaxFps, as only the timers read it.
REX_EXTERN(__imp__sub_82CD2AF8);
REX_HOOK_RAW(sub_82CD2AF8) {
  __imp__sub_82CD2AF8(ctx, base);
  if (const int rate = Rate(); rate != kGame && std::abs(ctx.f1.f64 - kGame) < 0.01) ctx.f1.f64 = rate;
}

// A timer is made: (timer, rate, mode).
REX_EXTERN(__imp__sub_82CD5090);
REX_HOOK_RAW(sub_82CD5090) {
  const uint32_t timer = ctx.r3.u32;
  const int rate = Rate();
  const bool ours = rate != kGame && ctx.r4.u32 == uint32_t(kGame);
  if (ours) {
    ctx.r4.u64 = uint32_t(rate);
    g_switched = true;
    SharedStep(base, rate);
    REXLOG_INFO("[TickRate] a timer is made at {} steps a second (mode {})", rate, ctx.r5.u32);
  }
  __imp__sub_82CD5090(ctx, base);
  if (ours) MostSteps(base, timer, rate);
}

REX_EXTERN(__imp__sub_82CCCB80);  // (timer, steps)
REX_EXTERN(__imp__sub_82CD5250);
REX_HOOK_RAW(sub_82CD5250) {
  const uint32_t timer = ctx.r3.u32;
  const int rate = Rate();
  if (rate != kGame) g_switched = true;
  if (g_switched.load(std::memory_order_relaxed)) {
    const uint32_t was = Get(base, timer + 0x2C);
    if (was != uint32_t(rate) && Known(was)) {
      Put(base, timer + 0x2C, uint32_t(rate));
      PPCContext set = ctx;
      set.r4.u64 = Get(base, timer + 0x30);
      __imp__sub_82CCCB80(set, base);
      SharedStep(base, rate);
      REXLOG_INFO("[TickRate] the timer at 0x{:08X} goes from {} to {} steps a second", timer, was, rate);
    }
    MostSteps(base, timer, rate);
  }
  __imp__sub_82CD5250(ctx, base);
}

// A GameTime is made: (time, rate).
REX_EXTERN(__imp__sub_82CC9448);
REX_HOOK_RAW(sub_82CC9448) {
  if (const int rate = Rate(); g_switched.load(std::memory_order_relaxed) && Known(ctx.r4.u32)) ctx.r4.u64 = uint32_t(rate);
  __imp__sub_82CC9448(ctx, base);
}
REX_EXTERN(__imp__sub_82CC9568);
REX_HOOK_RAW(sub_82CC9568) {
  KeepGameTime(base, ctx.r3.u32);
  __imp__sub_82CC9568(ctx, base);
}
REX_EXTERN(__imp__sub_82CC9520);
REX_HOOK_RAW(sub_82CC9520) {
  KeepGameTime(base, ctx.r3.u32);
  __imp__sub_82CC9520(ctx, base);
}

// ---- What is counted by steps

// Every way to move (seven states) goes toward the wanted speed by a share of it at each step: (request, velocity), the
// share at the request's start.
REX_EXTERN(__imp__sub_834F95A8);
REX_HOOK_RAW(sub_834F95A8) {
  const int rate = Rate();
  const uint32_t request = ctx.r3.u32;
  if (rate == kGame || !Made(request)) return __imp__sub_834F95A8(ctx, base);
  const float share = GetFloat(base, request);
  PutFloat(base, request, Share(share, rate));
  __imp__sub_834F95A8(ctx, base);
  PutFloat(base, request, share);
}

// A jump holds its upward speed for two steps, counted at physics +0x54: (state, physics, ...).
REX_EXTERN(__imp__sub_832A6468);
REX_HOOK_RAW(sub_832A6468) {
  const int rate = Rate();
  const uint32_t physics = ctx.r4.u32;
  if (rate == kGame || !Made(physics)) return __imp__sub_832A6468(ctx, base);
  const uint32_t steps = uint32_t(2 * rate / kGame), done = Get(base, physics + 0x54);
  // The game adds one and ends the jump at 2.
  Put(base, physics + 0x54, done + 1 >= steps ? 1 : 0);
  __imp__sub_832A6468(ctx, base);
  if (Get(base, physics + 0x54) == 1) Put(base, physics + 0x54, done + 1);
}

// The weapon in the hands: how fast its lag lets go (the camera data's shares, below 0 when not set) and how its springs
// calm down: (effect, input, zoomed). The data belongs to every weapon of the kind, so one at a time, and it is put back.
REX_EXTERN(__imp__sub_82DA4908);
REX_HOOK_RAW(sub_82DA4908) {
  const int rate = Rate();
  const uint32_t effect = ctx.r3.u32;
  if (rate == kGame || !Made(effect)) return __imp__sub_82DA4908(ctx, base);
  static std::mutex mutex;
  std::lock_guard lock(mutex);
  uint32_t at[24];
  float was[24];
  int n = 0;
  const auto take = [&](uint32_t where) {
    if (!Made(where) || n == 24 || std::find(at, at + n, where) != at + n) return;
    at[n] = where;
    was[n] = GetFloat(base, where);
    PutFloat(base, where, Share(was[n], rate));
    ++n;
  };
  if (const uint32_t data = Get(base, effect); Made(data)) {
    for (const uint32_t field : {0x30, 0x34, 0x38, 0x40, 0x44, 0x48, 0x50, 0x54, 0x58}) take(data + field);
  }
  for (const uint32_t field : {0x70, 0x74}) {
    const uint32_t springs = Get(base, effect + field);
    if (!Made(springs)) continue;
    for (uint32_t i = 0; i < 6; ++i) {
      if (const uint32_t axis = Get(base, springs + 0x30 + 4 * i); Made(axis)) take(Get(base, axis));
    }
  }
  __imp__sub_82DA4908(ctx, base);
  while (n > 0) --n, PutFloat(base, at[n], was[n]);
}

// The recoil's two springs: (recoil, step's time), each with its data first; the damping at +0x10 of it.
REX_EXTERN(__imp__sub_82C98038);
REX_HOOK_RAW(sub_82C98038) {
  const int rate = Rate();
  const uint32_t recoil = ctx.r3.u32;
  if (rate == kGame || !Made(recoil)) return __imp__sub_82C98038(ctx, base);
  static std::mutex mutex;
  std::lock_guard lock(mutex);
  uint32_t at[2] = {};
  float was[2] = {};
  int n = 0;
  for (const uint32_t field : {0x04, 0x14}) {
    const uint32_t data = Get(base, recoil + field);
    if (!Made(data) || (n == 1 && at[0] == data + 0x10)) continue;
    at[n] = data + 0x10;
    was[n] = GetFloat(base, at[n]);
    PutFloat(base, at[n], Share(was[n], rate));
    ++n;
  }
  __imp__sub_82C98038(ctx, base);
  while (n > 0) --n, PutFloat(base, at[n], was[n]);
}

// A turret or a mounted gun is pushed at each step: (part, input), its data at +0x10 with the push at +0x2C.
REX_EXTERN(__imp__sub_82C68E60);
REX_HOOK_RAW(sub_82C68E60) {
  const int rate = Rate();
  const uint32_t part = ctx.r3.u32, data = rate != kGame && Made(part) ? Get(base, part + 0x10) : 0;
  if (!Made(data)) return __imp__sub_82C68E60(ctx, base);
  static std::recursive_mutex mutex;
  std::lock_guard lock(mutex);
  const float push = GetFloat(base, data + 0x2C);
  PutFloat(base, data + 0x2C, push * float(rate) / float(kGame));
  __imp__sub_82C68E60(ctx, base);
  PutFloat(base, data + 0x2C, push);
}

// ---- The network

// How often a connection sends: (sender, bytes a second, times a second). The other side's wishes are at +0x100 and
// +0x104 when +0x124 is set, and the smaller ones win: 30 on both sides. Here both are as many as there are steps, and a
// packet holds as much as before.
REX_EXTERN(__imp__sub_831C2900);
REX_HOOK_RAW(sub_831C2900) {
  const int rate = Rate();
  const uint32_t sender = ctx.r3.u32;
  if (rate != kGame && Made(sender)) {
    const auto more = [rate](uint32_t bytes, double times) { return uint32_t(std::min(double(bytes) / times * rate, 1048576.0)); };
    if (ctx.f1.f64 >= 1 && ctx.f1.f64 < rate) {
      ctx.r4.u64 = more(ctx.r4.u32, ctx.f1.f64);
      ctx.f1.f64 = rate;
    }
    const float asked = GetFloat(base, sender + 0x104);
    if (base[sender + 0x124] && asked >= 1 && asked < float(rate)) {
      Put(base, sender + 0x100, more(Get(base, sender + 0x100), asked));
      PutFloat(base, sender + 0x104, float(rate));
    }
  }
  __imp__sub_831C2900(ctx, base);
}
