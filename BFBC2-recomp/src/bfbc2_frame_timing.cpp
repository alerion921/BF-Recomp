// Compiled into Game and GameDlc. The hook runs on the client loop thread
// just before the main timer's SetMode call, once per client frame.
#include "bfbc2_recomp_init.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>

#include "bfbc2_aim_motion.h"
#include "bfbc2_game_ui.h"
#include "bfbc2_settings_access.h"
#include <rex/gpu/graphics_system.h>
#include <rex/hid/input_system.h>
#include <rex/logging/log_category.h>
#include <rex/kernel/title_runtime.h>
#include <rex/kernel/guest_memory.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

std::atomic<uint32_t> bfbc2::g_client_game{0};
std::atomic<bool> bfbc2::g_game_menu{false};

namespace {

bool InFrontend(uint32_t game) {
  auto* memory = REX_GUEST_MEMORY();
  if (!game || !memory) return false;
  auto read = [memory](uint32_t address) {
    return memory->Load<rex::be_u32>(address);
  };

  // Same client and state fields used in the surrounding mode selection.
  // Leave loading screens, in-level overlays and the F1 dialog alone.
  const auto client = read(game + 0xb4);
  if (!client) return false;
  if (!static_cast<uint32_t>(*client)) return true;
  const auto state = read(static_cast<uint32_t>(*client) + 0xa0);
  if (!state) return false;
  constexpr uint32_t kStateFrontEnd = 1;
  constexpr uint32_t kStateWaitingUIFrontend = 12;
  return static_cast<uint32_t>(*state) == kStateFrontEnd ||
         static_cast<uint32_t>(*state) == kStateWaitingUIFrontend;
}

void PaceClient(double fps) {
  using Clock = std::chrono::steady_clock;
  static thread_local Clock::time_point next{};
  static thread_local double previous_fps = 0;
  if (fps != previous_fps) {
    next = {};
    previous_fps = fps;
  }
  if (fps <= 0) return;

  // Wait only for the remainder of a frame. Retain the cadence across small
  // scheduler delays, but never replay missed frames after a stall.
  const auto interval = std::chrono::duration_cast<Clock::duration>(
      std::chrono::duration<double>(1.0 / fps));
  const auto now = Clock::now();
  if (next > now) {
    std::this_thread::sleep_until(next);
    next += interval;
  } else {
    next = now + interval;
  }
}

// ReGPU (in the host executable) runs guest vblanks at the video mode rate for
// splash and frontend videos, and much faster in gameplay so BC2's vblank
// presents don't cap it at 30 fps. Only the state change is reported.
void ReportGameplayVblank(bool gameplay) {
#ifdef _WIN32
  using SetFn = void (*)(bool);
  static const SetFn set = reinterpret_cast<SetFn>(reinterpret_cast<void*>(
      GetProcAddress(GetModuleHandleW(nullptr), "Bfbc2RegpuSetGameplayVblank")));
  static thread_local int last = -1;
  if (!set || last == int(gameplay)) return;
  last = int(gameplay);
  set(gameplay);
#else
  (void)gameplay;
#endif
}

// How often the client loop, the simulation and the aim advance, every 10 s of
// gameplay. Frames well above the others mean new pictures of old motion: the
// game then feels slower than its frame rate says.
void ReportRates(uint32_t game, bool frontend) {
  using Clock = std::chrono::steady_clock;
  static thread_local Clock::time_point start{};
  static thread_local uint32_t frames = 0, first_tick = 0, first_aim = 0;
  auto* memory = REX_GUEST_MEMORY();
  if (frontend || !game || !memory) {
    start = {};
    return;
  }
  // The main timer and its tick counter, as sub_82D26328 reads it.
  const auto timer = memory->Load<rex::be_u32>(game + 0xbc);
  if (!timer || !static_cast<uint32_t>(*timer)) return;
  const auto tick = memory->Load<rex::be_u32>(static_cast<uint32_t>(*timer) + 0x30);
  if (!tick) return;
  const auto now = Clock::now();
  const uint32_t aim = bfbc2::g_aim_motion.updates.load(std::memory_order_relaxed);
  if (start != Clock::time_point{}) {
    ++frames;
    const double seconds = std::chrono::duration<double>(now - start).count();
    if (seconds < 10.0) return;
    REXLOG_INFO("[FrameTiming] per second: {:.1f} client frames, {:.1f} simulation ticks, {:.1f} aim updates",
                frames / seconds, int32_t(static_cast<uint32_t>(*tick) - first_tick) / seconds,
                int32_t(aim - first_aim) / seconds);
  }
  start = now;
  frames = 0;
  first_tick = *tick;
  first_aim = aim;
}

}  // namespace

void Bfbc2FrameTiming(PPCRegister& mode, PPCRegister& game) {
  const bool realtime = bfbc2::ReadSetting<bool>("bfbc2.bfbc2_realtime_frames", true);
  // Log from the game call site, so the log confirms the client actually
  // reached the hook rather than just reporting the requested F1 setting.
  static thread_local int last_setting = -1;
  if (last_setting != static_cast<int>(realtime)) {
    REXLOG_INFO("[FrameTiming] Client clock hook active, game mode {}, selected mode {}",
                mode.u32, realtime ? 3u : mode.u32);
    last_setting = static_cast<int>(realtime);
  }
  const bool frontend = InFrontend(game.u32);
  ReportGameplayVblank(realtime && !frontend);
  bfbc2::g_client_game.store(game.u32, std::memory_order_relaxed);
  ReportRates(game.u32, frontend);
  static auto* phase = []() -> rex::Setting<int32_t>* {
    auto found = REX_SETTINGS().Find("bfbc2.client_phase");
    if (!found || (*found)->GetType() != rex::detail::TypeOf<int32_t>()) return nullptr;
    return static_cast<rex::Setting<int32_t>*>(*found);
  }();
  const int32_t current = frontend ? 1 : 2;
  if (phase && phase->Get() != current) {
    (void)phase->Set(rex::SettingLayer::kRuntime, current);
    REXLOG_INFO("[FrameTiming] Entered {}", frontend ? "main menu" : "gameplay/loading");
  }
  // TakeMotion only receives deltas while the pointer is locked. Keep
  // mouse-to-stick translation off during raw aim so counts are used once.
  if (auto* input = REX_INPUT()) {
    auto& hid = input->GetSettings();
    const bool keyboard = hid.mnk_mode.Get();
    // The pause, deploy and kit menus have a free pointer, as the main menu has.
    const bool capture = keyboard && !frontend && !bfbc2::g_game_menu.load(std::memory_order_acquire) &&
        bfbc2::ReadSetting<bool>("bfbc2.mnk_capture_mouse", true);
    const bool raw = bfbc2::ReadSetting<bool>("bfbc2.mnk_raw_aim", true);
    static thread_local int previous = -1;
    const int mode_key = (capture ? 2 : 0) | (raw ? 1 : 0);
    if (previous != mode_key) {
      previous = mode_key;
      (void)hid.mnk_mouse.Set(rex::SettingLayer::kRuntime, capture && !raw);
      input->SetPointerMode(capture ? rex::PointerMode::kLocked : rex::PointerMode::kFree);
      (void)input->TakeMotion();
    }
  }

  // Mode 3 is BC2's variable-delta path, also used by its second clock.
  // It computes elapsed time and derives whole ticks from the original
  // tick frequency. Modes 0/2 wait for Game.MaxFps or two vblanks, while
  // mode 1 advances a fixed step per frame. Don't edit Game.MaxFps, the
  // tick frequency, or the independent server job's timer.
  if (realtime) mode.u64 = 3;

  // The SDK limits presents, but it may discard intermediate swaps. Pace
  // the menu producer too so the UI doesn't advance at the uncapped rate.
  const int menu = bfbc2::ReadSetting<int32_t>("bfbc2.bfbc2_menu_fps", 30);
  double fps = menu > 0 && frontend ? double(menu) : 0.0;
  if (auto* graphics = REX_GRAPHICS()) {
    const double limit = graphics->GetSettings().frame_limit.Get();
    if (limit > 0 && limit < fps) fps = limit;
  }
  PaceClient(fps);
}
