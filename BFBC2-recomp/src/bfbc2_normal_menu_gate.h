#pragma once

#include <cstdint>

namespace bfbc2 {

class NormalMenuReadinessGate final {
 public:
  explicit NormalMenuReadinessGate(uint32_t required_samples = 30)
      : required_samples_(required_samples ? required_samples : 1) {}

  bool Observe(uint32_t frontend, int32_t storage_user, int32_t memcard_state,
               int32_t dialogs) {
    const bool valid =
        frontend != 0 && storage_user == 0 &&
        (memcard_state == kLoadedProfileState ||
         memcard_state == kFreshProfileState) &&
        dialogs == 0;
    if (!valid) {
      consecutive_samples_ = 0;
      return false;
    }
    if (consecutive_samples_ < required_samples_) {
      ++consecutive_samples_;
    }
    return consecutive_samples_ == required_samples_;
  }

  uint32_t consecutive_samples() const { return consecutive_samples_; }

 private:
  static constexpr int32_t kLoadedProfileState = 0;
  static constexpr int32_t kFreshProfileState = 3;

  uint32_t required_samples_;
  uint32_t consecutive_samples_ = 0;
};

}  // namespace bfbc2
