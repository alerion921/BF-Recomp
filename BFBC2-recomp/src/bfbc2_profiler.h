#pragma once

#include <string>

namespace bfbc2::profiler {

// Starts the sampling profiler on a thread of its own if bfbc2_profile is set (bfbc2_profiler.cpp).
void Start();
// Samples from now on for this long, if it does not run already. what: where the game is, for the log.
void Now(double seconds, const std::string& what);
// The seconds that a run still takes, 0 without one.
double Left();

}  // namespace bfbc2::profiler
