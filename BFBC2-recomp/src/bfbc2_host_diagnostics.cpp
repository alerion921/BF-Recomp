#include "bfbc2_host_diagnostics.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dbghelp.h>
#include <tlhelp32.h>
#pragma comment(lib, "dbghelp.lib")

#include <algorithm>
#include <cstdio>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace bfbc2 {
namespace {

constexpr int kMaxFrames = 64;

wchar_t g_abort_report_path[32768] = {};

// DbgHelp is single-threaded.
std::mutex& SymbolMutex() {
  static std::mutex mutex;
  return mutex;
}

void EnsureSymbols(HANDLE process) {
  static bool initialized = false;
  if (!initialized) {
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitialize(process, nullptr, TRUE);
    initialized = true;
  }
}

void AppendFrames(std::string& out, void* const* frames, int count) {
  std::lock_guard lock(SymbolMutex());
  HANDLE process = GetCurrentProcess();
  EnsureSymbols(process);
  alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 256] = {};
  auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
  for (int i = 0; i < count; ++i) {
    symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
    symbol->MaxNameLen = 255;
    DWORD64 displacement = 0;
    const char* name = SymFromAddr(process, reinterpret_cast<DWORD64>(frames[i]),
                                   &displacement, symbol)
                           ? symbol->Name
                           : "?";
    char line[384];
    std::snprintf(line, sizeof(line), "  #%02d %p %s+0x%llx\n", i, frames[i], name,
                  static_cast<unsigned long long>(displacement));
    out += line;
  }
}

std::string ThreadName(HANDLE thread) {
  std::string name;
  PWSTR description = nullptr;
  if (SUCCEEDED(GetThreadDescription(thread, &description)) && description) {
    const int bytes =
        WideCharToMultiByte(CP_UTF8, 0, description, -1, nullptr, 0, nullptr, nullptr);
    if (bytes > 1) {
      name.resize(size_t(bytes - 1));
      WideCharToMultiByte(CP_UTF8, 0, description, -1, name.data(), bytes, nullptr, nullptr);
    }
    LocalFree(description);
  }
  return name;
}

std::string ThreadName(DWORD thread_id) {
  HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, thread_id);
  if (!thread) {
    return {};
  }
  std::string name = ThreadName(thread);
  CloseHandle(thread);
  return name;
}

std::vector<DWORD> ProcessThreadIds() {
  std::vector<DWORD> ids;
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (snapshot == INVALID_HANDLE_VALUE) {
    return ids;
  }
  const DWORD process_id = GetCurrentProcessId();
  THREADENTRY32 entry{};
  entry.dwSize = sizeof(entry);
  for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry)) {
    if (entry.th32OwnerProcessID == process_id) {
      ids.push_back(entry.th32ThreadID);
    }
  }
  CloseHandle(snapshot);
  return ids;
}

// Walks a suspended thread's stack from its context. Must not allocate: the
// suspended thread may own the heap lock. (RtlLookupFunctionEntry takes the
// dynamic function table lock only for code registered at run time, which
// this process does not use on its hot paths.)
int UnwindFrames(CONTEXT context, void** frames, int max_frames) {
  int count = 0;
  while (count < max_frames && context.Rip) {
    frames[count++] = reinterpret_cast<void*>(context.Rip);
    DWORD64 image_base = 0;
    PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(context.Rip, &image_base, nullptr);
    if (!function) {
      // A leaf function: the return address is on top of the stack.
      context.Rip = *reinterpret_cast<const DWORD64*>(context.Rsp);
      context.Rsp += 8;
      continue;
    }
    PVOID handler_data = nullptr;
    DWORD64 establisher_frame = 0;
    RtlVirtualUnwind(UNW_FLAG_NHANDLER, image_base, context.Rip, function, &context,
                     &handler_data, &establisher_frame, nullptr);
  }
  return count;
}

}  // namespace

void SetAbortReportDirectory(const std::filesystem::path& directory) {
  // Copied into a fixed buffer so the abort path needs no allocation.
  const std::wstring path = (directory / "bfbc2_abort_report.txt").wstring();
  if (path.size() >= std::size(g_abort_report_path)) {
    return;
  }
  std::copy(path.begin(), path.end(), g_abort_report_path);
  g_abort_report_path[path.size()] = L'\0';
}

void WriteAbortReport(const char* reason, const char* detail) {
  FILE* file = nullptr;
  if (g_abort_report_path[0] != L'\0') {
    _wfopen_s(&file, g_abort_report_path, L"a");
  }
  if (!file && (fopen_s(&file, "bfbc2_abort_report.txt", "a") != 0 || !file)) {
    return;
  }
  std::fprintf(file, "=== %s ===\n%s\n", reason, detail ? detail : "");
  void* frames[48] = {};
  const USHORT count = CaptureStackBackTrace(0, 48, frames, nullptr);
  std::string stack;
  AppendFrames(stack, frames, count);
  std::fputs(stack.c_str(), file);
  std::fclose(file);
}

std::string CurrentStackText(int max_frames) {
  void* frames[kMaxFrames] = {};
  // Skip this function's own frame.
  const USHORT count = CaptureStackBackTrace(
      1, DWORD(std::clamp(max_frames, 1, kMaxFrames)), frames, nullptr);
  std::string out;
  AppendFrames(out, frames, count);
  return out;
}

std::string AllThreadStacksText(int max_frames) {
  max_frames = std::clamp(max_frames, 1, kMaxFrames);
  struct Captured {
    DWORD id;
    int count;
    void* frames[kMaxFrames];
  };
  const std::vector<DWORD> ids = ProcessThreadIds();
  std::vector<Captured> captured;
  captured.reserve(ids.size());
  const DWORD self = GetCurrentThreadId();
  for (const DWORD id : ids) {
    if (id == self) {
      continue;
    }
    HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, id);
    if (!thread) {
      continue;
    }
    Captured& entry = captured.emplace_back();
    entry.id = id;
    entry.count = 0;
    if (SuspendThread(thread) != DWORD(-1)) {
      CONTEXT context{};
      context.ContextFlags = CONTEXT_FULL;
      if (GetThreadContext(thread, &context)) {
        entry.count = UnwindFrames(context, entry.frames, max_frames);
      }
      ResumeThread(thread);
    }
    CloseHandle(thread);
  }

  std::string out;
  for (const Captured& entry : captured) {
    char header[160];
    const std::string name = ThreadName(entry.id);
    std::snprintf(header, sizeof(header), "thread %lu '%s'%s\n",
                  static_cast<unsigned long>(entry.id), name.c_str(),
                  entry.count ? "" : " (no stack)");
    out += header;
    AppendFrames(out, entry.frames, entry.count);
  }
  return out;
}

std::string ThreadCpuUsageText(double wall_seconds) {
  static std::mutex mutex;
  static std::unordered_map<DWORD, uint64_t> previous;
  std::lock_guard lock(mutex);

  struct Usage {
    DWORD id;
    double percent;
  };
  std::vector<Usage> usage;
  std::unordered_map<DWORD, uint64_t> current;
  std::unordered_map<DWORD, std::string> names;
  for (const HostThreadCpuSample& sample : QueryHostThreadCpuSamples()) {
    current[sample.id] = sample.cpu_time_100ns;
    names[sample.id] = sample.name;
    const auto it = previous.find(sample.id);
    if (it != previous.end() && sample.cpu_time_100ns >= it->second &&
        wall_seconds > 0) {
      // FILETIME counts 100 ns units.
      const double percent =
          double(sample.cpu_time_100ns - it->second) /
          (wall_seconds * 1e7) * 100.0;
      if (percent >= 1.0) {
        usage.push_back({sample.id, percent});
      }
    }
  }
  previous = std::move(current);

  std::sort(usage.begin(), usage.end(),
            [](const Usage& a, const Usage& b) { return a.percent > b.percent; });
  std::string out;
  for (const Usage& entry : usage) {
    std::string name = names[entry.id];
    if (name.empty()) {
      name = "t" + std::to_string(entry.id);
    }
    std::replace(name.begin(), name.end(), ' ', '_');
    char item[160];
    std::snprintf(item, sizeof(item), " %s:%.0f%%", name.c_str(), entry.percent);
    out += item;
  }
  return out;
}

std::vector<HostThreadCpuSample> QueryHostThreadCpuSamples() {
  std::vector<HostThreadCpuSample> samples;
  for (const DWORD id : ProcessThreadIds()) {
    HANDLE thread =
        OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, id);
    if (!thread) {
      continue;
    }
    FILETIME creation, exit, kernel, user;
    if (GetThreadTimes(thread, &creation, &exit, &kernel, &user)) {
      HostThreadCpuSample sample;
      sample.id = id;
      sample.creation_time_100ns =
          (uint64_t(creation.dwHighDateTime) << 32) | creation.dwLowDateTime;
      sample.cpu_time_100ns =
          ((uint64_t(kernel.dwHighDateTime) << 32) | kernel.dwLowDateTime) +
          ((uint64_t(user.dwHighDateTime) << 32) | user.dwLowDateTime);
      sample.name = ThreadName(thread);
      samples.push_back(std::move(sample));
    }
    CloseHandle(thread);
  }
  return samples;
}

}  // namespace bfbc2
