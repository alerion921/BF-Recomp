#pragma once

namespace bfbc2 {

class NormalCheckpointSaveGate {
 public:
  enum class Phase {
    kWaitingForMilestone,
    kWaitingForSave,
    kWaitingForCompletion,
    kComplete,
  };

  bool Observe(bool frontend_available, bool saving, bool checkpoint_milestone) {
    if (phase_ == Phase::kComplete) {
      return true;
    }
    if (phase_ == Phase::kWaitingForMilestone) {
      if (!checkpoint_milestone || !frontend_available) {
        return false;
      }
      phase_ = saving ? Phase::kWaitingForCompletion
                      : Phase::kWaitingForSave;
      return false;
    }
    if (!frontend_available) {
      return false;
    }

    switch (phase_) {
      case Phase::kWaitingForMilestone:
        break;
      case Phase::kWaitingForSave:
        if (saving) {
          phase_ = Phase::kWaitingForCompletion;
        }
        break;
      case Phase::kWaitingForCompletion:
        if (!saving) {
          phase_ = Phase::kComplete;
        }
        break;
      case Phase::kComplete:
        break;
    }
    return phase_ == Phase::kComplete;
  }

  Phase phase() const { return phase_; }

 private:
  Phase phase_ = Phase::kWaitingForMilestone;
};

}  // namespace bfbc2
