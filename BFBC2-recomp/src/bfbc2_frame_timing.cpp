// Compiled into Game and GameDlc. The hook runs on the client loop thread
// just before the main timer's SetMode call, once per client frame.
#include "bfbc2_recomp_init.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <thread>

#include <rex/cvar.h>
#ifdef BFBC2_VULKAN_PACING
#include <rex/ui/bc2_video.h>
#endif
#include <rex/logging.h>
#include <rex/memory.h>
#include <rex/runtime.h>
#include <rex/system/xmemory.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

bool InFrontend(uint32_t game) {
  auto* runtime = rex::Runtime::instance();
  if (!game || !runtime || !runtime->memory()) return false;
  auto read = [memory = runtime->memory()](uint32_t address) -> uint32_t {
    return *memory->TranslateVirtual<rex::be<uint32_t>*>(address);
  };

  // Same client and state fields used in the surrounding mode selection.
  // Leave loading screens, in-level overlays and the F1 dialog alone.
  const uint32_t client = read(game + 0xb4);
  if (!client) return true;
  const uint32_t state = read(client + 0xa0);
  constexpr uint32_t kStateFrontEnd = 1;
  constexpr uint32_t kStateWaitingUIFrontend = 12;
  return state == kStateFrontEnd || state == kStateWaitingUIFrontend;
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

}  // namespace

void Bfbc2FrameTiming(PPCRegister& mode, PPCRegister& game) {
  const bool realtime = rex::cvar::Query<bool>("bfbc2_realtime_frames");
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
#ifdef BFBC2_VULKAN_PACING
  rex::ui::bc2::ReportFrontend(frontend);
  const auto backend = rex::cvar::Query<std::string>("gpu_backend");
  bool paced = backend == "vulkan";
#ifdef BFBC2_DX_PACING
  paced = paced || backend == "d3d12" || backend == "auto";
#endif
  if (paced) {
    if (realtime) mode.u64 = 3;
    return;  // The renderer paces both real and generated presentations.
  }
#endif
  if (!realtime) {
    PaceClient(0);
    return;
  }

  // Mode 3 is BC2's variable-delta path, also used by its second clock.
  // It computes elapsed time and derives whole ticks from the original
  // tick frequency. Modes 0/2 wait for Game.MaxFps or two vblanks, while
  // mode 1 advances a fixed step per frame. Don't edit Game.MaxFps, the
  // tick frequency, or the independent server job's timer.
  mode.u64 = 3;

  // Older SDK builds without Vulkan presenter pacing use the client limiter.
  // D3D12 and ReGPU already limit presentation, so only add a slower menu cap.
  const int menu = rex::cvar::Query<int32_t>("bfbc2_menu_fps");
  double fps = menu > 0 && frontend ? double(menu) : 0.0;
  if (rex::cvar::Query<bool>("d3d12_present_frame_limiter")) {
    const double limit = std::clamp(
        rex::cvar::Query<double>("d3d12_present_frame_limiter_fps"), 1.0, 1000.0);
    if (rex::cvar::Query<std::string>("gpu_backend") == "vulkan") {
      fps = fps > 0 ? std::min(fps, limit) : limit;
    } else if (limit <= fps) {
      fps = 0;
    }
  }
  PaceClient(fps);
}
