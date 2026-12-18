#include "bfbc2_checkpoint_save_gate.h"

#include <cassert>

int main() {
  using Gate = bfbc2::NormalCheckpointSaveGate;

  {
    Gate gate;
    assert(!gate.Observe(true, false, false));
    assert(gate.phase() == Gate::Phase::kWaitingForMilestone);
    assert(!gate.Observe(true, true, false));
    assert(!gate.Observe(true, false, false));
    assert(gate.phase() == Gate::Phase::kWaitingForMilestone);
  }

  {
    Gate gate;
    assert(!gate.Observe(true, false, true));
    assert(gate.phase() == Gate::Phase::kWaitingForSave);
    assert(!gate.Observe(true, true, true));
    assert(gate.phase() == Gate::Phase::kWaitingForCompletion);
    assert(gate.Observe(true, false, true));
    assert(gate.phase() == Gate::Phase::kComplete);
    assert(gate.Observe(true, false, true));
  }

  {
    Gate gate;
    assert(!gate.Observe(true, true, true));
    assert(gate.phase() == Gate::Phase::kWaitingForCompletion);
    assert(gate.Observe(true, false, true));
  }

  {
    Gate gate;
    assert(!gate.Observe(false, false, true));
    assert(gate.phase() == Gate::Phase::kWaitingForMilestone);
    assert(!gate.Observe(false, true, true));
    assert(gate.phase() == Gate::Phase::kWaitingForMilestone);
    assert(!gate.Observe(true, false, true));
    assert(gate.phase() == Gate::Phase::kWaitingForSave);
  }

  return 0;
}
