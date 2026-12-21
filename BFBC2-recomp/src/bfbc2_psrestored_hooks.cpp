// Compiled into the multiplayer module when it is Title Update 6's game_03.xex (CMakeLists.txt).
//
// PS Restored's plugin (loaded by bfbc2_psrestored.cpp) patches game_03.xex while it runs, as it
// does on a console or in Xenia. Over 5 functions and the stubs of 16 imports (signing in,
// privileges, XNet, DNS, sockets) it writes a jump to its own code: lis r11; ori r11; mtctr r11;
// bctr. Two calls it replaces with li r3,N, and before the connect call it gives r4 its own
// address. Recompiled code never runs what is in guest memory, so a hook sits at each of those
// places (config/dlc/83201ac8.toml) and, once the plugin's patch is in memory there, does what
// the patched code would: calls the plugin's code and returns, or skips the call. The imports are
// called directly in recompiled code, so their hooks sit at every call. Without the plugin, or
// before it patched, memory holds the original code and the game runs as it always did.
//
// The plugin's two field-of-view inserts (0x82DE5C74, 0x82C50028) reorder vector instructions
// around their own and are not reproduced: its field-of-view option has no effect here.
#include "bfbc2_recomp_init.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <thread>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging/log_category.h>
#include <rex/ppc/recompiled_code.h>
#include <rex/types.h>

namespace {

uint32_t Load(uint32_t address) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory) return 0;
  const auto value = memory->Load<rex::be_u32>(address);
  return value ? static_cast<uint32_t>(*value) : 0;
}

// The far jump the plugin writes over a function or an import stub.
bool JumpsTo(uint32_t site, uint32_t target) {
  return Load(site) == (0x3D600000u | (target >> 16)) && Load(site + 4) == (0x616B0000u | (target & 0xFFFFu)) &&
         Load(site + 8) == 0x7D6903A6u && Load(site + 12) == 0x4E800420u;
}

// The host address of guest address 0, for calling recompiled code. The plugin's code pages are
// read only, so this asks only for read access.
uint8_t* Base(uint32_t mapped) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory) return nullptr;
  auto span = memory->GetReadOnlySpan(mapped, 4);
  return span ? const_cast<uint8_t*>(reinterpret_cast<const uint8_t*>(span->data())) - mapped : nullptr;
}

// Diagnostics: each call into the plugin is logged (the first 400, then every 500th, and any that
// takes a second or more), and a watchdog reports a call that has not returned after 3 s.
struct PluginCall {
  std::atomic<uint32_t> site{0};
  std::atomic<int64_t> start_ms{0};
  std::atomic<uint32_t> thread{0};
  std::atomic<bool> reported{false};
};
std::array<PluginCall, 32> g_calls;
std::atomic<uint32_t> g_call_count{0};

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

uint32_t ThreadId() {
#if defined(_WIN32)
  return static_cast<uint32_t>(::GetCurrentThreadId());
#else
  return 0;
#endif
}

void StartWatchdog() {
  static std::once_flag once;
  std::call_once(once, [] {
    static std::jthread watchdog([](const std::stop_token& stop) {
      while (!stop.stop_requested()) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        const int64_t now = NowMs();
        for (PluginCall& call : g_calls) {
          const uint32_t site = call.site.load();
          if (site && now - call.start_ms.load() >= 3000 && !call.reported.exchange(true)) {
            REXLOG_WARN("[PS Restored] the plugin's code for {:08X} on thread t{:05} has not returned after {} ms",
                        site, call.thread.load(), now - call.start_ms.load());
          }
        }
      }
    });
  });
}

// Runs the plugin's code at function on the game's registers, as the patched code would.
bool CallPlugin(PPCContext& ctx, uint32_t site, uint32_t function) {
  PPCFunc* code = rex::ppc::ResolveFunction(function);
  uint8_t* base = code ? Base(function) : nullptr;
  if (!base) {
    static std::atomic<bool> warned{false};
    if (!warned.exchange(true)) {
      REXLOG_ERROR("[PS Restored] the plugin patched {:08X}, but its code at {:08X} is not in this build. "
                   "Build DLC support again in the launcher.",
                   site, function);
    }
    return false;
  }
  static std::atomic<bool> logged{false};
  if (!logged.exchange(true)) REXLOG_INFO("[PS Restored] the plugin's patches are in effect");
  StartWatchdog();
  PluginCall* slot = nullptr;
  for (PluginCall& call : g_calls) {
    uint32_t expected = 0;
    if (call.site.compare_exchange_strong(expected, site)) {
      slot = &call;
      break;
    }
  }
  const int64_t start = NowMs();
  if (slot) {
    slot->start_ms = start;
    slot->thread = ThreadId();
    slot->reported = false;
  }
  const uint32_t r3_in = ctx.r3.u32;
  code(ctx, base);
  const int64_t took = NowMs() - start;
  if (slot) {
    if (slot->reported.load()) {
      REXLOG_WARN("[PS Restored] the plugin's code for {:08X} returned after {} ms", site, took);
    }
    slot->site = 0;
  }
  const uint32_t count = g_call_count.fetch_add(1);
  if (count < 400 || count % 500 == 0 || took >= 1000) {
    REXLOG_INFO("[PS Restored] call #{} at {:08X} -> {:08X}: r3 {:08X} -> {:08X} ({} ms)", count, site,
                function, r3_in, ctx.r3.u32, took);
  }
  return true;
}

}  // namespace

// A function the plugin replaces: its code runs in its place and returns to the caller.
#define BFBC2_PSR_TAKEOVER(site, stub)                                       \
  bool Bfbc2PsrTakeover_##site(PPCContext& ctx) {                            \
    return JumpsTo(0x##site, 0x##stub) && CallPlugin(ctx, 0x##site, 0x##stub); \
  }
// A call that the plugin replaces with li r3,N.
#define BFBC2_PSR_SWAP(site)                                          \
  bool Bfbc2PsrSwap_##site(PPCContext& ctx) {                         \
    const uint32_t word = Load(0x##site);                             \
    if ((word & 0xFFFF0000u) != 0x38600000u) return false;            \
    ctx.r3.s64 = static_cast<int16_t>(word & 0xFFFFu);                \
    return true;                                                      \
  }
// A call of an import whose stub the plugin replaced: its code runs instead of the import.
#define BFBC2_PSR_CALL(site, thunk, stub)                                       \
  bool Bfbc2PsrCall_##site(PPCContext& ctx) {                                   \
    return JumpsTo(0x##thunk, 0x##stub) && CallPlugin(ctx, 0x##thunk, 0x##stub); \
  }

BFBC2_PSR_TAKEOVER(8326F6E8, 93012354)  // ip
BFBC2_PSR_TAKEOVER(830F1928, 93012F04)  // cres
BFBC2_PSR_TAKEOVER(82D79F90, 93013114)  // lsio
BFBC2_PSR_TAKEOVER(8322A9D8, 93013274)  // mres
BFBC2_PSR_TAKEOVER(8322A958, 93013324)  // mreb
BFBC2_PSR_SWAP(832E756C)  // svc
BFBC2_PSR_SWAP(832E74B4)  // svst
BFBC2_PSR_CALL(8321D578, 83554BEC, 93012CF4)  // sotp
BFBC2_PSR_CALL(8321D600, 83554BEC, 93012CF4)  // sotp
BFBC2_PSR_CALL(8326FFD8, 83554BEC, 93012CF4)  // sotp
BFBC2_PSR_CALL(832703EC, 83554BEC, 93012CF4)  // sotp
BFBC2_PSR_CALL(8327062C, 83554BEC, 93012CF4)  // sotp
BFBC2_PSR_CALL(83270854, 83554BEC, 93012CF4)  // sotp
BFBC2_PSR_CALL(83422AE0, 83554BEC, 93012CF4)  // sotp
BFBC2_PSR_CALL(83422BB8, 83554BEC, 93012CF4)  // sotp
BFBC2_PSR_CALL(83422C5C, 83554BEC, 93012CF4)  // sotp
BFBC2_PSR_CALL(83422D18, 83554BEC, 93012CF4)  // sotp
BFBC2_PSR_CALL(83422DC8, 83554BEC, 93012CF4)  // sotp
BFBC2_PSR_CALL(83422E74, 83554BEC, 93012CF4)  // sotp
BFBC2_PSR_CALL(83422F40, 83554BEC, 93012CF4)  // sotp
BFBC2_PSR_CALL(83422FF0, 83554BEC, 93012CF4)  // sotp
BFBC2_PSR_CALL(83423094, 83554BEC, 93012CF4)  // sotp
BFBC2_PSR_CALL(8342315C, 83554BEC, 93012CF4)  // sotp
BFBC2_PSR_CALL(83423244, 83554BEC, 93012CF4)  // sotp
BFBC2_PSR_CALL(8321D50C, 83554C1C, 93012564)  // inf
BFBC2_PSR_CALL(8321D660, 83554C3C, 93012404)  // sgn
BFBC2_PSR_CALL(8321D6A4, 83554C3C, 93012404)  // sgn
BFBC2_PSR_CALL(8321D6D4, 83554C3C, 93012404)  // sgn
BFBC2_PSR_CALL(8336B38C, 83554C3C, 93012404)  // sgn
BFBC2_PSR_CALL(8321D6EC, 83554C5C, 930124B4)  // prv
BFBC2_PSR_CALL(8336B604, 83554C5C, 930124B4)  // prv
BFBC2_PSR_CALL(8336B628, 83554C5C, 930124B4)  // prv
BFBC2_PSR_CALL(8321D7AC, 83554C9C, 93012DA4)  // sopt
BFBC2_PSR_CALL(83270730, 83554C9C, 93012DA4)  // sopt
BFBC2_PSR_CALL(83270AC8, 83554C9C, 93012DA4)  // sopt
BFBC2_PSR_CALL(8322A630, 8355550C, 93012774)  // xnfl
BFBC2_PSR_CALL(8322A658, 8355552C, 93012984)  // dns
BFBC2_PSR_CALL(8322A668, 8355553C, 93012A34)  // drel
BFBC2_PSR_CALL(8322A680, 8355554C, 93012824)  // eth
BFBC2_PSR_CALL(8322A690, 8355555C, 930128D4)  // s2i
BFBC2_PSR_CALL(8322A748, 835555AC, 93012614)  // infr
BFBC2_PSR_CALL(8322A754, 835555BC, 930126C4)  // xna
BFBC2_PSR_CALL(8322A830, 835555EC, 93012AE4)  // xcon
BFBC2_PSR_CALL(8322A908, 8355567C, 93012B94)  // xcst
BFBC2_PSR_CALL(8322AA44, 8355570C, 93012C44)  // sock
BFBC2_PSR_CALL(83270740, 835557DC, 93012E54)  // cnct

// Before the connect call: r4 = the plugin's function (r31), then the instructions it moved.
void Bfbc2PsrConnectAddress(PPCContext& ctx) {
  constexpr uint32_t kSite = 0x83109D88, kStub = 0x93012328, kFunction = 0x930133D4;
  if (!JumpsTo(kSite, kStub)) return;
  ctx.r3.u64 = ctx.r31.u64;
  if (CallPlugin(ctx, kSite, kFunction)) ctx.r4.u64 = ctx.r3.u64;
}
