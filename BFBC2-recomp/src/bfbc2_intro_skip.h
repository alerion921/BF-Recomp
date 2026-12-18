#pragma once

#include <chrono>
#include <cstdint>
#include <string_view>

namespace bfbc2 {

class IntroSkipGate final {
 public:
  using Clock = std::chrono::steady_clock;
  using TimePoint = Clock::time_point;

  enum class Phase { kIdle, kWaiting, kInputQueued, kConfirmed, kFailed };
  enum class Timeout { kNone, kIntroNotFound, kSkipUnconfirmed };

  bool Arm(std::string_view level, TimePoint now) {
    if (level == "SP_02") {
      return ArmScene("CS_11", now);
    } else if (level == "SP_04") {
      return ArmScene("CS_26 - Intro", now);
    }
    if (phase_ == Phase::kIdle) {
      phase_ = Phase::kFailed;
    }
    return false;
  }

  bool ArmScene(std::string_view scene, TimePoint now,
                Clock::duration discovery_timeout = std::chrono::seconds(180)) {
    if (phase_ != Phase::kIdle) {
      return false;
    }
    if (scene.empty() || discovery_timeout <= Clock::duration::zero()) {
      phase_ = Phase::kFailed;
      return false;
    }
    expected_scene_ = scene;
    phase_ = Phase::kWaiting;
    deadline_ = now + discovery_timeout;
    return true;
  }

  bool TryQueue(uint32_t object, std::string_view scene, bool skippable,
                bool blocked, uint32_t playback_state, uint32_t skip_state,
                TimePoint now) {
    if (phase_ != Phase::kWaiting || now >= deadline_ || object == 0 ||
        scene != expected_scene_ || !skippable || blocked || playback_state != 4 ||
        skip_state != UINT32_MAX) {
      return false;
    }
    phase_ = Phase::kInputQueued;
    target_ = object;
    deadline_ = now + std::chrono::seconds(5);
    return true;
  }

  bool Confirm(uint32_t object, uint32_t before, uint32_t after) {
    if (phase_ != Phase::kInputQueued || object != target_ || before == 5 ||
        after != 5) {
      return false;
    }
    phase_ = Phase::kConfirmed;
    return true;
  }

  Timeout Expire(TimePoint now) {
    if (now < deadline_) {
      return Timeout::kNone;
    }
    if (phase_ == Phase::kWaiting) {
      phase_ = Phase::kFailed;
      return Timeout::kIntroNotFound;
    }
    if (phase_ == Phase::kInputQueued) {
      phase_ = Phase::kFailed;
      return Timeout::kSkipUnconfirmed;
    }
    return Timeout::kNone;
  }

  bool Cancel() {
    const bool clear_input = phase_ == Phase::kInputQueued;
    if (phase_ == Phase::kWaiting || clear_input) {
      phase_ = Phase::kFailed;
    }
    return clear_input;
  }

  Phase phase() const { return phase_; }
  std::string_view expected_scene() const { return expected_scene_; }

 private:
  Phase phase_ = Phase::kIdle;
  std::string_view expected_scene_;
  uint32_t target_ = 0;
  TimePoint deadline_{};
};

}  // namespace bfbc2
