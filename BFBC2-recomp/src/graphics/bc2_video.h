#pragma once

#include <atomic>
#include <cstdint>
#include <chrono>
#include <thread>
#include "../bfbc2_settings_access.h"

// GPU drivers and the title live in different DLLs in ReXGlue 0.15.
// Only transient values in the shared registry cross that boundary.
namespace bc2 {
enum class Upscaler { Off, DLSS, DLAA, FSR3, NativeAA };
inline std::atomic<unsigned> video_generation{0};
inline bool Frontend() { return bfbc2::ReadSetting<int32_t>("bfbc2.client_phase", 0) != 2; }
inline bool Zoomed() { return bfbc2::ReadSetting<bool>("bfbc2.zoomed", false); }
inline double OutputLimit() { return bfbc2::ReadSetting<double>("gpu.frame_limit", 0.0); }

namespace dx {
inline std::atomic<int64_t> last_pacer{0};
inline std::atomic<bool> adaptive_idle{false};
}
inline bool pair_submitted = false;

class Pacer {
  using Clock = std::chrono::steady_clock;
  Clock::time_point next_{};
  double last_ = 0;
 public:
  void Wait(double rate) {
    if (last_ != rate) { last_ = rate; next_ = {}; }
    if (rate <= 0) return;
    const auto now = Clock::now();
    const auto interval = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1/rate));
    if (next_ > now) std::this_thread::sleep_until(next_);
    else next_ = now;
    next_ += interval;
  }
};
inline Pacer producer;

template<class T> inline void Publish(const char* name,T value) {
  auto setting = REX_SETTINGS().Find(name);
  if (setting && (*setting)->GetType() == rex::detail::TypeOf<T>()) {
    auto* typed = static_cast<rex::Setting<T>*>(*setting);
    if (typed->Get() != value) (void)typed->Set(rex::SettingLayer::kRuntime,value);
  }
}

// Called on successful presents. Never multiply the configured cap or
// count a requested interpolation that failed or wasn't presented.
inline void Presented(int32_t upscaler, int32_t generator, int count = 1) {
  using Clock = std::chrono::steady_clock;
  static auto start = Clock::now();
  static int frames = 0;
  static int32_t previous = 0, active = 0;
  auto now = Clock::now();
  double seconds = std::chrono::duration<double>(now-start).count();
  if (previous != upscaler || seconds > 1.5) {
    previous = upscaler;
    Publish("bfbc2.active_upscaler",upscaler);
    Publish("bfbc2.active_generator",int32_t(0));
    Publish("bfbc2.presented_fps",0.0);
    frames = active = 0;
    start = now;
    seconds = 0;
  }
  frames += count;
  if (generator) active = generator;
  if (seconds >= .5) {
    Publish("bfbc2.presented_fps",frames/seconds);
    Publish("bfbc2.active_generator",active);
    start = now;
    frames = active = 0;
  }
}
}  // namespace bc2
