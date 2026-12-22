#pragma once

// Windows-only host diagnostics: the abort report and the stack and CPU text
// that ReGPU's diagnostic callbacks ask for.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace bfbc2 {

struct HostThreadCpuSample {
  uint32_t id = 0;
  uint64_t creation_time_100ns = 0;
  uint64_t cpu_time_100ns = 0;
  std::string name;
};

// Appends a reason, an optional detail, and the calling thread's symbolized
// stack to bfbc2_abort_report.txt in the abort report directory, or in the
// working directory until one is set or if it cannot be opened. Writes
// directly to the file because the ReXGlue logger may be unavailable then.
void WriteAbortReport(const char* reason, const char* detail);

// Places later abort reports in this directory, beside the runtime log.
// Call once logging is initialized, before any abort can be reported.
void SetAbortReportDirectory(const std::filesystem::path& directory);

// The calling thread's stack, one symbolized frame a line.
std::string CurrentStackText(int max_frames);

// Every other thread's stack in this process, by thread id and name. Each
// thread is suspended only while its raw frames are copied; symbolizing
// happens after it resumes.
std::string AllThreadStacksText(int max_frames);

// CPU use of each thread since the previous call, busiest first, as
// " name:85% name:40%" (threads under 1% are left out).
std::string ThreadCpuUsageText(double wall_seconds);

// Current cumulative kernel + user CPU time for every queryable host thread.
std::vector<HostThreadCpuSample> QueryHostThreadCpuSamples();

// The key of the hang report: a Windows key code and what is held with it. Ctrl+F12 until this is called.
void SetHangReportKey(int key, bool ctrl, bool shift, bool alt);

// Starts a thread that writes a hang report when that key is pressed: the CPU use of each thread
// over one second, then every thread's stack, with frames in recompiled code named by their guest
// function (sub_XXXXXXXX). It goes to the log and to bfbc2_hang_report.txt beside it.
void StartHangReporter();

// Watches for a freeze: beat is asked once a second, and when its count has been the same (not 0) for as many seconds as
// it says, each thread's CPU use and stack are written to bfbc2_hang_report.txt beside the log, once for each of the
// first three freezes. Does nothing else.
struct Beat {
  uint32_t count = 0;
  int seconds = 0;
};
void StartHangWatch(std::function<Beat()> beat);

}  // namespace bfbc2
