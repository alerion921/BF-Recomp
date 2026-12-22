// A sampling profiler for finding where frame time goes, ported from Battlefield 1943 Reborn's dev_profiler.cpp
// (BF_DEV_PROFILE). Off unless bfbc2_profile is set: "<start s>,<seconds>" (for example "60,20": from a minute after
// the start, for 20 seconds). It measures each thread's CPU share over one second, then samples the busy ones (5 % of
// a processor or more) about 1000 times a second: suspends each, reads its instruction pointer, resumes it, and walks
// its stack to the first frame in our own modules (the game's, the runtime's, the renderer's: those in the
// executable's folder) for a thread that waits. Then it logs each busy thread with the functions it was in most and
// the callers of its waits. The build writes no PDBs, so a function is named as module+offset; the linker's map files
// (CMakeLists.txt: /MAP) give the names. Nothing changes in the game while it runs but the sampling's own cost.
#include "bfbc2_profiler.h"

#if defined(_WIN32)

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <map>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>
#include <timeapi.h>
#include <tlhelp32.h>

#include <rex/cvar.h>
#include <rex/logging.h>

REXCVAR_DEFINE_STRING(bfbc2_profile, "", "BFBC2",
                      "Sampling profiler (a measuring aid, ported from BF1943 Reborn's BF_DEV_PROFILE): \"<start s>,"
                      "<seconds>\" samples every busy thread from that many seconds after the start, then logs where "
                      "each spent its time. Empty: off");

namespace bfbc2::profiler {
namespace {

std::string ThreadName(HANDLE h, DWORD id) {
  using GetDescription = HRESULT(WINAPI*)(HANDLE, PWSTR*);
  static auto get = reinterpret_cast<GetDescription>(
      GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetThreadDescription"));
  std::string name;
  PWSTR w = nullptr;
  if (get && SUCCEEDED(get(h, &w)) && w) {
    for (const wchar_t* p = w; *p; ++p) name += char(*p < 128 ? *p : '?');
    LocalFree(w);
  }
  return name.empty() ? "thread " + std::to_string(id) : name + " (" + std::to_string(id) + ")";
}

// A module in the executable's folder: the game's modules, the runtime and the renderer (not Windows' or a driver's).
bool IsOurs(DWORD64 image) {
  static std::unordered_map<DWORD64, bool> known;
  static const std::wstring folder = [] {
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring p(path);
    return p.substr(0, p.find_last_of(L"\\/") + 1);
  }();
  auto it = known.find(image);
  if (it != known.end()) return it->second;
  wchar_t path[MAX_PATH] = {};
  const bool ours = image && GetModuleFileNameW(reinterpret_cast<HMODULE>(image), path, MAX_PATH) &&
                    _wcsnicmp(path, folder.c_str(), folder.size()) == 0;
  known[image] = ours;
  return ours;
}

struct Thread {
  HANDLE handle;
  std::string name;
  std::unordered_map<DWORD64, uint32_t> pcs;
  std::unordered_map<DWORD64, uint32_t> callers;  // waits: the first frame up the stack in our own modules
  uint32_t samples = 0;
  uint64_t cpu_start = 0;  // its CPU time when the window began (100 ns units)
  double cpu_share = 0;    // its CPU time over the first second, a share of one processor
};

uint64_t CpuTime(HANDLE h) {
  FILETIME c{}, e{}, k{}, u{};
  if (!GetThreadTimes(h, &c, &e, &k, &u)) return 0;
  return (uint64_t(k.dwHighDateTime) << 32 | k.dwLowDateTime) + (uint64_t(u.dwHighDateTime) << 32 | u.dwLowDateTime);
}

std::atomic<double> g_until{0};  // when the run that is on ends, by the steady clock; 0: none

double Clock() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

void Run(double start, double seconds) {
  std::this_thread::sleep_for(std::chrono::duration<double>(start));
  const DWORD self = GetCurrentThreadId(), pid = GetCurrentProcessId();
  std::map<DWORD, Thread> threads;
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  THREADENTRY32 te{sizeof(te)};
  for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
    if (te.th32OwnerProcessID != pid || te.th32ThreadID == self || threads.count(te.th32ThreadID)) continue;
    HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_LIMITED_INFORMATION, FALSE,
                          te.th32ThreadID);
    if (h) threads[te.th32ThreadID] = {h, ThreadName(h, te.th32ThreadID)};
  }
  CloseHandle(snap);
  // A second of CPU times first: only the threads that are busy get sampled.
  for (auto& [id, t] : threads) t.cpu_start = CpuTime(t.handle);
  std::this_thread::sleep_for(std::chrono::seconds(1));
  std::string shares;
  constexpr double kMinShare = 0.05;
  for (auto& [id, t] : threads) {
    t.cpu_share = double(CpuTime(t.handle) - t.cpu_start) / 1e7;
    if (t.cpu_share >= kMinShare) shares += std::format("\n    {:5.1f}%  {}", t.cpu_share * 100, t.name);
  }
  for (auto it = threads.begin(); it != threads.end();) {
    if (it->second.cpu_share < kMinShare) {
      CloseHandle(it->second.handle);
      it = threads.erase(it);
    } else {
      ++it;
    }
  }
  REXLOG_INFO("BC2 profile: threads using 5% of a processor or more over a second:{}", shares);
  REXLOG_INFO("BC2 profile: sampling {} threads for {:.0f} s", threads.size(), seconds);
  timeBeginPeriod(1);
  const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
  uint32_t rounds = 0;
  while (std::chrono::steady_clock::now() < end) {
    ++rounds;
    for (auto& [id, t] : threads) {
      if (SuspendThread(t.handle) == DWORD(-1)) continue;
      CONTEXT c{};
      c.ContextFlags = CONTEXT_FULL;
      if (GetThreadContext(t.handle, &c)) {
        // A thread that waits sits in a kernel call: counted under that function like any other, and its stack walked
        // to the first frame in our own modules.
        ++t.pcs[c.Rip];
        ++t.samples;
        CONTEXT u = c;
        for (int depth = 0; depth < 24; ++depth) {
          DWORD64 image = 0;
          PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(u.Rip, &image, nullptr);
          if (depth > 0 && image && IsOurs(image)) {
            ++t.callers[u.Rip];
            break;
          }
          if (!fn) {
            u.Rip = *reinterpret_cast<DWORD64*>(u.Rsp);
            u.Rsp += 8;
          } else {
            void* handler_data = nullptr;
            DWORD64 frame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, u.Rip, fn, &u, &handler_data, &frame, nullptr);
          }
          if (!u.Rip) break;
        }
      }
      ResumeThread(t.handle);
    }
    Sleep(1);
  }
  timeEndPeriod(1);
  REXLOG_INFO("BC2 profile: {} rounds", rounds);

  HANDLE process = GetCurrentProcess();
  SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
  SymInitialize(process, nullptr, TRUE);
  auto name_of = [&](DWORD64 pc) -> std::string {
    alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 512];
    auto* sym = reinterpret_cast<SYMBOL_INFO*>(buffer);
    sym->SizeOfStruct = sizeof(SYMBOL_INFO);
    sym->MaxNameLen = 511;
    DWORD64 displacement = 0;
    // Exports only without PDBs (a module's exported functions, Windows' own): module+offset for the rest.
    HMODULE module = nullptr;
    std::string where;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(pc), &module)) {
      char path[MAX_PATH] = {};
      GetModuleFileNameA(module, path, MAX_PATH);
      const char* file = std::strrchr(path, '\\');
      char text[64];
      std::snprintf(text, sizeof(text), "+%llx", static_cast<unsigned long long>(pc - DWORD64(module)));
      where = std::string(file ? file + 1 : path) + text;
    }
    if (SymFromAddr(process, pc, &displacement, sym) && displacement < 0x10000) {
      return std::string(sym->Name) + (where.empty() ? "" : " [" + where + "]");
    }
    return where.empty() ? "?" : where;
  };
  std::vector<Thread*> order;
  for (auto& [id, t] : threads) order.push_back(&t);
  std::sort(order.begin(), order.end(), [](Thread* a, Thread* b) { return a->cpu_share > b->cpu_share; });
  for (size_t i = 0; i < order.size() && i < 12; ++i) {
    Thread& t = *order[i];
    // By function: samples within 0x100 bytes of each other merged under the lowest (without symbols, a function's
    // samples would otherwise be spread over many offsets).
    std::map<DWORD64, uint32_t> sorted(t.pcs.begin(), t.pcs.end());
    std::vector<std::pair<uint32_t, std::string>> top;
    std::map<std::string, uint32_t> by_function;
    for (const auto& [pc, n] : sorted) by_function[name_of(pc)] += n;
    for (const auto& [name, n] : by_function) top.push_back({n, name});
    std::sort(top.rbegin(), top.rend());
    std::string text;
    for (size_t k = 0; k < top.size() && k < 20; ++k)
      text += std::format("\n    {:5.1f}%  {}", 100.0 * top[k].first / std::max(1u, t.samples), top[k].second);
    std::map<std::string, uint32_t> by_caller;
    for (const auto& [pc, n] : t.callers) by_caller[name_of(pc)] += n;
    std::vector<std::pair<uint32_t, std::string>> callers;
    for (const auto& [name, n] : by_caller) callers.push_back({n, name});
    std::sort(callers.rbegin(), callers.rend());
    if (!callers.empty()) text += "\n    called from (first frame in our modules):";
    for (size_t k = 0; k < callers.size() && k < 10; ++k)
      text += std::format("\n    {:5.1f}%  {}", 100.0 * callers[k].first / std::max(1u, t.samples), callers[k].second);
    REXLOG_INFO("BC2 profile: {} ({:.0f}% busy, {} samples):{}", t.name, t.cpu_share * 100, t.samples, text);
  }
  for (auto& [id, t] : threads) CloseHandle(t.handle);
}

}  // namespace

void Start() {
  const std::string v = REXCVAR_GET(bfbc2_profile);
  if (v.empty()) return;
  const double start = std::atof(v.c_str());
  const size_t comma = v.find(',');
  const double seconds = comma != std::string::npos ? std::atof(v.c_str() + comma + 1) : 10.0;
  if (!(start >= 0) || !(seconds > 0) || seconds > 600) return;
  REXLOG_INFO("BC2 profile: {:.0f} s from now, for {:.0f} s (bfbc2_profile)", start, seconds);
  std::thread([start, seconds] { Run(start, seconds); }).detach();
}

void Now(double seconds, const std::string& what) {
  double none = 0;
  if (!g_until.compare_exchange_strong(none, Clock() + seconds + 1)) return;
  REXLOG_INFO("BC2 profile: started by its key: {}", what);
  std::thread([seconds] {
    Run(0, seconds);
    g_until = 0;
  }).detach();
}

double Left() {
  const double until = g_until.load();
  return until > 0 ? std::max(0.1, until - Clock()) : 0;
}

}  // namespace bfbc2::profiler

#else

namespace bfbc2::profiler {
void Start() {}
void Now(double, const std::string&) {}
double Left() { return 0; }
}  // namespace bfbc2::profiler

#endif
