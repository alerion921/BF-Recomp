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
#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include <rex/logging.h>
#include <rex/ppc/image.h>
#include <rex/ppc/recompiled_code.h>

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

// The recompiled modules: each guest function's host code, to name frames in generated code.
struct GuestModule {
  const char* name = "";
  uintptr_t low = 0;
  uintptr_t high = 0;
  std::vector<std::pair<uintptr_t, uint32_t>> functions;  // host start, guest address; sorted
};

void AddGuestModule(std::vector<GuestModule>& modules, const char* name,
                    const PPCFuncMapping* mappings) {
  if (!mappings) {
    return;
  }
  GuestModule module;
  module.name = name;
  for (const PPCFuncMapping* m = mappings; m->address != 0; ++m) {
    if (m->host) {
      module.functions.emplace_back(reinterpret_cast<uintptr_t>(m->host),
                                    static_cast<uint32_t>(m->address));
    }
  }
  if (module.functions.empty()) {
    return;
  }
  std::sort(module.functions.begin(), module.functions.end());
  module.low = module.functions.front().first;
  // The last function's code ends somewhere after its start: allow 1 MB.
  module.high = module.functions.back().first + 0x100000;
  modules.push_back(std::move(module));
}

const std::vector<GuestModule>& GuestModules() {
  static const std::vector<GuestModule> modules = [] {
    std::vector<GuestModule> list;
    AddGuestModule(list, "Default", kPPCFuncMappings);
    using GetImage = const rex::ppc::PPCImage* (*)();
    for (const auto& [file, name] :
         {std::pair{L"bfbc2_recomp_Game.dll", "Game"}, std::pair{L"bfbc2_recomp_GameDlc.dll", "GameDlc"},
          std::pair{L"bfbc2_recomp_PsRestored.dll", "PsRestored"},
          std::pair{L"bfbc2_recomp_Splash.dll", "Splash"}}) {
      HMODULE handle = GetModuleHandleW(file);
      auto get = handle ? reinterpret_cast<GetImage>(GetProcAddress(handle, "ReXGetModuleImage"))
                        : nullptr;
      const rex::ppc::PPCImage* image = get ? get() : nullptr;
      if (image) {
        AddGuestModule(list, name, image->func_mappings);
      }
    }
    return list;
  }();
  return modules;
}

// " [GameDlc sub_82D90D10+0x34]" for a frame in generated code, or nothing.
std::string GuestFrameName(uintptr_t address) {
  for (const GuestModule& module : GuestModules()) {
    if (address < module.low || address >= module.high) {
      continue;
    }
    auto it = std::upper_bound(module.functions.begin(), module.functions.end(),
                               std::pair{address, ~uint32_t{0}});
    if (it == module.functions.begin()) {
      continue;
    }
    --it;
    char text[96];
    std::snprintf(text, sizeof(text), " [%s sub_%08X+0x%llx]", module.name, it->second,
                  static_cast<unsigned long long>(address - it->first));
    return text;
  }
  return {};
}

// "module.dll+0x1234" for an address in a loaded module.
std::string ModuleOffset(uintptr_t address) {
  HMODULE module = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCWSTR>(address), &module) ||
      !module) {
    return {};
  }
  wchar_t path[MAX_PATH] = {};
  GetModuleFileNameW(module, path, MAX_PATH);
  const wchar_t* base = wcsrchr(path, L'\\');
  base = base ? base + 1 : path;
  char name[MAX_PATH] = {};
  WideCharToMultiByte(CP_UTF8, 0, base, -1, name, MAX_PATH, nullptr, nullptr);
  char text[MAX_PATH + 32];
  std::snprintf(text, sizeof(text), "%s+0x%llx", name,
                static_cast<unsigned long long>(address - reinterpret_cast<uintptr_t>(module)));
  return text;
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
    const uintptr_t address = reinterpret_cast<uintptr_t>(frames[i]);
    const std::string where = ModuleOffset(address);
    const std::string guest = GuestFrameName(address);
    char line[512];
    std::snprintf(line, sizeof(line), "  #%02d %p %s+0x%llx (%s)%s\n", i, frames[i], name,
                  static_cast<unsigned long long>(displacement), where.c_str(), guest.c_str());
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

static std::atomic<uint32_t> g_report_key{uint32_t(VK_F12) | 0x100};  // 0x100 Ctrl, 0x200 Shift, 0x400 Alt

void SetHangReportKey(int key, bool ctrl, bool shift, bool alt) {
  g_report_key = uint32_t(key & 0xFF) | (ctrl ? 0x100u : 0) | (shift ? 0x200u : 0) | (alt ? 0x400u : 0);
}

void StartHangReporter() {
  static std::once_flag once;
  std::call_once(once, [] {
    std::thread([] {
      bool was_down = false;
      for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const uint32_t key = g_report_key;
        const auto held = [](int code) { return (GetAsyncKeyState(code) & 0x8000) != 0; };
        const bool down = (key & 0xFF) && held(int(key & 0xFF)) && (!(key & 0x100) || held(VK_CONTROL)) &&
                          (!(key & 0x200) || held(VK_SHIFT)) && (!(key & 0x400) || held(VK_MENU));
        if (!down || was_down) {
          was_down = down;
          continue;
        }
        was_down = true;
        REXLOG_WARN("[HangReport] its key was pressed: measuring each thread's CPU use for one second");
        ThreadCpuUsageText(1.0);
        std::this_thread::sleep_for(std::chrono::seconds(1));
        const std::string cpu = ThreadCpuUsageText(1.0);
        const std::string stacks = AllThreadStacksText(48);
        std::string report = "=== hang report ===\nCPU over one second:" + cpu + "\n" + stacks;
        if (g_abort_report_path[0] != L'\0') {
          std::wstring path = g_abort_report_path;
          const size_t slash = path.find_last_of(L"\\/");
          path = (slash == std::wstring::npos ? std::wstring() : path.substr(0, slash + 1)) +
                 L"bfbc2_hang_report.txt";
          FILE* file = nullptr;
          if (_wfopen_s(&file, path.c_str(), L"a") == 0 && file) {
            std::fputs(report.c_str(), file);
            std::fclose(file);
          }
        }
        size_t start = 0;
        while (start < report.size()) {
          size_t end = report.find('\n', start);
          if (end == std::string::npos) end = report.size();
          REXLOG_WARN("[HangReport] {}", report.substr(start, end - start));
          start = end + 1;
        }
      }
    }).detach();
  });
}

void StartHangWatch(std::function<Beat()> beat) {
  static std::once_flag once;
  std::call_once(once, [&] {
    std::thread([beat = std::move(beat)] {
      uint32_t last = 0, reported = 0;
      for (int reports = 0; reports < 3; ++reports) {
        int most = 1;
        for (int still = 0; still < most;) {
          std::this_thread::sleep_for(std::chrono::seconds(1));
          const Beat now = beat();
          still = now.count && now.count == last && now.count != reported ? still + 1 : 0;
          most = std::max(now.seconds, 1);
          last = now.count;
        }
        reported = last;
        ThreadCpuUsageText(1.0);
        std::this_thread::sleep_for(std::chrono::seconds(1));
        const std::string cpu = ThreadCpuUsageText(1.0);
        const std::string stacks = AllThreadStacksText(48);
        const std::string report =
            "=== the game stands still for " + std::to_string(most) + " s ===\nCPU over one second:" + cpu + "\n" + stacks + "\n";
        // The file first: what hangs may hold the log.
        if (g_abort_report_path[0] != L'\0') {
          std::wstring path = g_abort_report_path;
          const size_t slash = path.find_last_of(L"\\/");
          path = (slash == std::wstring::npos ? std::wstring() : path.substr(0, slash + 1)) + L"bfbc2_hang_report.txt";
          FILE* file = nullptr;
          // The report of a run before stays, as bfbc2_hang_report.1.txt to .4.txt.
          if (!reports) {
            const std::wstring stem = path.substr(0, path.size() - 4);
            for (int i = 4; i > 0; --i) {
              const std::wstring from = i == 1 ? path : stem + L"." + std::to_wstring(i - 1) + L".txt";
              MoveFileExW(from.c_str(), (stem + L"." + std::to_wstring(i) + L".txt").c_str(), MOVEFILE_REPLACE_EXISTING);
            }
          }
          if (_wfopen_s(&file, path.c_str(), reports ? L"a" : L"w") == 0 && file) {
            std::fputs(report.c_str(), file);
            std::fclose(file);
          }
        }
        REXLOG_WARN("[HangReport] the game stands still: where each thread is stands in bfbc2_hang_report.txt beside this log");
      }
    }).detach();
  });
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
