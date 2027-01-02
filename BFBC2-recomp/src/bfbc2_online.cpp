// Online play without Xbox Live (see bfbc2_online.h).
//
// Battlefield: Bad Company 2's multiplayer lives in the downloadable content's
// Game.xex. These hooks drive its own frontend actions from the launcher:
//  - hosting: the menu handler's "hostMultiplayerLocal" action with the map,
//    the server made to listen on every interface (not loopback only), a beacon
//    for the launcher's server list, and the master server announcements;
//  - joining: the client's "connect to the secondary server" message (40) with
//    the address, also set as Client.SecondaryServerIp.
// Only functions the game calls through vtables are hooked: direct calls
// between generated functions bypass the dispatcher.

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winhttp.h>
#endif

#include "bfbc2_online.h"
#include "bfbc2_admin.h"
#include "bfbc2_armory.h"
#include "bfbc2_host.h"
#include "bfbc2_map_packs.h"
#include "bfbc2_package_manifest.h"
#include "bfbc2_ui_bridge.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/memory.h>
#include <rex/kernel/title_runtime.h>
#include <rex/kernel/title_paths.h>
#include <rex/kernel/guest_memory.h>
#include <rex/kernel/heap.h>
#include <rex/kernel/function_dispatcher.h>
#include <rex/kernel/module.h>
#include <rex/kernel/object/object_table.h>
#include <rex/kernel/object/module_object.h>
#include <rex/filesystem/file_system.h>
#include <rex/filesystem/mount.h>

#include "generated/default/bfbc2_recomp_init.h"

REXCVAR_DEFINE_STRING(online_host_map, "", "BFBC2/Online",
                      "Host this multiplayer map (a level folder such as MP_001) as a "
                      "listen server once the main menu is up");
REXCVAR_DEFINE_STRING(online_join, "", "BFBC2/Online",
                      "Join the server at this address (ip or ip:port) once the main menu is up");
REXCVAR_DEFINE_STRING(online_join_map, "", "BFBC2/Online",
                      "Advertised multiplayer level for ReGPU shader preparation");
REXCVAR_DEFINE_BOOL(online_join_onslaught, false, "BFBC2/Online",
                    "The joined server plays Onslaught (co-op)");
REXCVAR_DEFINE_INT32(online_port, 19567, "BFBC2/Online",
                     "The game's server port (Network.ServerPort)")
    .range(1, 65535);
REXCVAR_DEFINE_STRING(online_server_name, "BC2 Server", "BFBC2/Online",
                      "The hosted server's name in the server lists");
REXCVAR_DEFINE_INT32(online_max_players, 24, "BFBC2/Online",
                     "The hosted server's player limit shown in the server lists")
    .range(2, bfbc2::host::kMaxSlots);
REXCVAR_DEFINE_STRING(online_master, "", "BFBC2/Online",
                      "Announce the hosted server to this master server (its api.php URL)");
REXCVAR_DEFINE_INT32(online_auto_delay_ms, 4000, "BFBC2/Online",
                     "Host or join this long after the main menu is first used (F9 does it now)")
    .range(0, 120000);
REXCVAR_DEFINE_BOOL(online_force_listen, true, "BFBC2/Online",
                    "Make the hosted server listen on every network interface, not only "
                    "this PC");
REXCVAR_DEFINE_BOOL(psrestored, true, "BFBC2/Online",
                    "Load PS Restored's plugin (online play on their servers) when the launcher "
                    "installed it and Title Update 6 is in use");
REXCVAR_DEFINE_INT32(online_beacon_port, 19432, "BFBC2/Online",
                     "UDP port answering the launcher's and master server's server queries")
    .range(1, 65535);
REXCVAR_DEFINE_BOOL(online_trace, false, "BFBC2/Online",
                    "Log the multiplayer menu actions and network messages");

namespace bfbc2 {
namespace {

using Clock = std::chrono::steady_clock;

// The multiplayer program's addresses: Multiplayer Update 3's game.xex (game.xex#83200e28), or
// Title Update 6's game_03.xex (game.xex#83201ac8, moved by matching the code around each) when
// the build translated that one (BFBC2_DLC_ENTRY, from the launcher's DLC support step).
#ifdef BFBC2_DLC_ENTRY
constexpr std::string_view kDlcEntry = BFBC2_DLC_ENTRY;
#else
constexpr std::string_view kDlcEntry = "";
#endif
constexpr bool kTitleUpdate6 = kDlcEntry == "83201ac8" || kDlcEntry == "83201AC8";
constexpr uint32_t kMenuVtable = kTitleUpdate6 ? 0x82A15058 : 0x82A14FD4;         // constructor at 82D85E4C
constexpr uint32_t kMenuHandler = kTitleUpdate6 ? 0x82D90D10 : 0x82D91048;        // (this, char* action, char* arg)
constexpr uint32_t kMenuHandlerVtableSlot = kTitleUpdate6 ? 0x82A15080 : 0x82A14FFC;
constexpr uint32_t kHostActionName = kTitleUpdate6 ? 0x82A26F50 : 0x82A26F20;     // "hostMultiplayerLocal"
constexpr uint32_t kFrontendPump = kTitleUpdate6 ? 0x82ECDC40 : 0x82ECD068;       // once a frontend frame
constexpr uint32_t kServerCreate = kTitleUpdate6 ? 0x82D8B3D0 : 0x82D8B708;       // (this, 39, 16, params)
constexpr uint32_t kClientListener = kTitleUpdate6 ? 0x82C09340 : 0x82C09600;     // (client, category, type, msg)
constexpr uint32_t kSocketOpen = kTitleUpdate6 ? 0x82BA7220 : 0x82BA6CC0;         // (socket, address, arg): UDP/VDP bind
constexpr uint32_t kSocketOpenVtableSlot = kTitleUpdate6 ? 0x82A03640 : 0x82A03600;
constexpr uint32_t kSocketDestroy = kTitleUpdate6 ? 0x82BB03A0 : 0x82BAFE08;      // (socket, flags): closes, frees
constexpr uint32_t kSocketSend = kTitleUpdate6 ? 0x82BA6E70 : 0x82BA6910;         // (socket, buffer, length)
constexpr uint32_t kSocketReceive = kTitleUpdate6 ? 0x82BABDE0 : 0x82BAB828;      // (socket, buffer, length, length*)
constexpr uint32_t kLoopback = 0x7F000001;           // 127.0.0.1
constexpr uint32_t kLoadingManager = kTitleUpdate6 ? 0x837AC4A8 : 0x8379C4A8;
constexpr uint32_t kOnStartLoading = kTitleUpdate6 ? 0x82A1467C : 0x82A1460C;     // "onStartLoading"
constexpr uint32_t kNotify = kTitleUpdate6 ? 0x82EA5290 : 0x82EA44E0;             // (manager, char* event)
constexpr uint32_t kAllocate = kTitleUpdate6 ? 0x82B7D8A0 : 0x82B7D7D0;           // (size) -> memory
constexpr uint32_t kConstructMessage = kTitleUpdate6 ? 0x82BEABB0 : 0x82BEAE48;   // (memory) -> message
constexpr uint32_t kAssignString = kTitleUpdate6 ? 0x82B70C98 : 0x82B70C98;       // (string*, begin, end)
constexpr uint32_t kClientInstance = kTitleUpdate6 ? 0x82CED8F0 : 0x82CED470;     // () -> client network
constexpr uint32_t kConnectSecondaryMessage = 40;
constexpr uint32_t kMessageSize = 144;
constexpr std::string_view kHostActionText = "hostMultiplayerLocal";

// Game.xex#83200e28. Same typed settings lookup used at 82C41D74 and
// 82E20BD4. Resolve on the frontend thread, never from ImGui.
constexpr uint32_t kSettings = kTitleUpdate6 ? 0x83672F5C : 0x83662F5C;
constexpr uint32_t kFindSetting = kTitleUpdate6 ? 0x82BB0130 : 0x82BAFB98;
constexpr uint32_t kOnslaughtName = kTitleUpdate6 ? 0x82A09D68 : 0x82A09C70;
constexpr uint32_t kPlayersName = kTitleUpdate6 ? 0x82A1CFD0 : 0x82A1CEF8;
constexpr uint32_t kServerPortName = kTitleUpdate6 ? 0x82A06F40 : 0x82A06E60;
constexpr uint32_t kBoolType = kTitleUpdate6 ? 0x83D13614 : 0x83D03614;
constexpr uint32_t kIntType = kTitleUpdate6 ? 0x83D13664 : 0x83D03664;
constexpr uint32_t kFloatType = kTitleUpdate6 ? 0x83D136A4 : 0x83D036A4;

struct Hook {
  uint32_t address;
  PPCFunc* hook;
  std::atomic<PPCFunc*> original{nullptr};
};

void MenuHandlerHook(PPCContext& ctx, uint8_t* base);
void FrontendPumpHook(PPCContext& ctx, uint8_t* base);
void ServerCreateHook(PPCContext& ctx, uint8_t* base);
void ClientListenerHook(PPCContext& ctx, uint8_t* base);
void SocketOpenHook(PPCContext& ctx, uint8_t* base);
void SocketDestroyHook(PPCContext& ctx, uint8_t* base);
void SocketSendHook(PPCContext& ctx, uint8_t* base);
void SocketReceiveHook(PPCContext& ctx, uint8_t* base);

Hook g_menu{kMenuHandler, &MenuHandlerHook};
Hook g_pump{kFrontendPump, &FrontendPumpHook};
Hook g_server{kServerCreate, &ServerCreateHook};
Hook g_listener{kClientListener, &ClientListenerHook};
Hook g_socket{kSocketOpen, &SocketOpenHook};
Hook g_socket_destroy{kSocketDestroy, &SocketDestroyHook};
Hook g_socket_send{kSocketSend, &SocketSendHook};
Hook g_socket_receive{kSocketReceive, &SocketReceiveHook};

enum class Mode { kNone, kHost, kJoin };

struct PrivateRequest {
  int level = -2;  // Idle. -1 resumes the original online request, -3 joins State::join_address.
  int port = 0;    // Local only unless explicitly selected for this match.
};

struct State {
  Mode mode = Mode::kNone;
  bool trace = false;
  std::string map;      // hosting: the level folder (MP_001)
  std::string address;  // joining: ip:port
  std::atomic<bool> trigger{false};
  std::atomic<bool> graphics_pending{false};
  std::atomic<bool> auto_done{false};
  std::atomic<bool> hosting{false};
  std::atomic<bool> in_frontend{false};
  std::atomic<PrivateRequest> private_request{};
  std::mutex request_lock;      // the two below, written before private_request
  host::Plan plan;              // of a match hosted from the page; no maps: a plain private one
  std::string join_address;
  bool join_onslaught = false;
  // The rules set for a match in the running game, and what they were.
  struct Rule {
    uint32_t address, old;
    bool byte;
  };
  std::vector<Rule> rules;
  std::atomic<int> direct_port{0};
  bool port_changed = false;
  uint32_t previous_port = 0;
  bool private_active = false;
  uint32_t previous_players = 0;
  uint8_t previous_onslaught = 0;
  std::atomic<uint32_t> menu_this{0};
  std::atomic<int64_t> menu_seen_ms{0};
  std::atomic<int64_t> first_pump_ms{0};
  std::atomic<OnlineMode*> owner{nullptr};
  // PS Restored's plugin: to be loaded on the first frontend frame of Title Update 6's program.
  rex::kernel::TitleRuntime* runtime = nullptr;
  std::atomic<bool> psrestored_wanted{false};
  std::atomic<bool> psrestored_tried{false};
} g;

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             Clock::now().time_since_epoch())
      .count();
}

// The launcher reads these from the game's standard output.
void Announce(const std::string& line) {
  std::printf("%s\n", line.c_str());
  std::fflush(stdout);
}

bool Committed(uint32_t address, uint32_t size) {
  auto* memory = REX_GUEST_MEMORY();
  return memory && address >= 0x1000 && size &&
         size - 1 <= UINT32_MAX - address &&
         memory->GetReadOnlySpan(address, size).has_value();
}

uint32_t LoadWord(uint32_t address) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory) return 0;
  auto word = memory->Load<rex::be_u32>(address & ~3u);
  return word ? static_cast<uint32_t>(*word) : 0;
}

std::string LoadString(uint32_t address, size_t max = 96) {
  std::string out;
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || !address) return out;
  for (size_t i = 0; i < max && i <= UINT32_MAX - address; ++i) {
    auto byte = memory->Load<uint8_t>(address + static_cast<uint32_t>(i));
    if (!byte || !*byte) break;
    out.push_back(std::isprint(*byte) ? static_cast<char>(*byte) : '?');
  }
  return out;
}

uint32_t GuestString(std::string_view text) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || text.size() >= UINT32_MAX) return 0;
  auto size = static_cast<uint32_t>(text.size() + 1);
  auto address = memory->Allocate(size, 4096, rex::kernel::GuestProtect::kReadWrite,
                                  rex::kernel::GuestHeap::kSystem);
  if (!address) return 0;
  auto span = memory->GetWritableSpan(*address, size);
  if (!span) return 0;
  std::memcpy(span->data(), text.data(), text.size());
  (*span)[text.size()] = std::byte{0};
  return *address;
}

// Keep the module pinned while accessing its dispatcher.
auto PinGameModule(rex::kernel::TitleRuntime& runtime) {
  // Title Update 6's program is loaded from game_03.xex (the pack's game.xex leads there) and
  // names itself game_03, so it is found by that name.
  auto handle = runtime.GetModuleRegistry().FindUserModule(kTitleUpdate6 ? "game_03.xex" : "Game.xex");
  if (!handle) handle = runtime.GetModuleRegistry().FindUserModule("Game.xex");
  return handle ? runtime.GetObjectTable().Get<rex::kernel::ModuleObject>(*handle)
                : rex::kernel::Pinned<rex::kernel::ModuleObject>{};
}

// The Game.xex this was written against: the downloadable content's, loaded.
bool GameDataMatches() {
  if (LoadWord(kMenuHandlerVtableSlot) != kMenuHandler ||
      LoadWord(kSocketOpenVtableSlot) != kSocketOpen ||
      !Committed(kHostActionName, static_cast<uint32_t>(kHostActionText.size() + 1))) {
    return false;
  }
  return LoadString(kHostActionName, kHostActionText.size() + 1) == kHostActionText;
}

// Calls a guest function from inside a hook, on a stack frame below the
// caller's; the caller's registers are left untouched.
uint32_t CallGuest(PPCContext& ctx, uint8_t* base, PPCFunc* function, uint32_t r3,
                   uint32_t r4 = 0, uint32_t r5 = 0, double f1 = 0.0) {
  if (!function) {
    return 0;
  }
  PPCContext call = ctx;
  const uint32_t stack = (ctx.r1.u32 - 1024) & ~15u;
  REX_STORE_U32(stack, ctx.r1.u32);
  call.r1.u64 = stack;
  call.r3.u64 = r3;
  call.r4.u64 = r4;
  call.r5.u64 = r5;
  call.f1.f64 = f1;
  call.lr = 0;
  function(call, base);
  return call.r3.u32;
}

PPCFunc* Guest(uint32_t address) {
  auto* runtime = REX_RUNTIME();
  if (!runtime) return nullptr;
  auto module = PinGameModule(*runtime);
  auto* dispatcher = module && module->processor_module
      ? module->processor_module->GetFunctionDispatcher() : nullptr;
  return dispatcher ? dispatcher->GetFunction(address) : nullptr;
}

std::string ModeName(const std::string& map) {
  auto ends = [&map](std::string_view suffix) {
    return map.size() > suffix.size() &&
           map.compare(map.size() - suffix.size(), suffix.size(), suffix) == 0;
  };
  if (const map_packs::Map* own = map_packs::Find(map)) {
    std::string mode = own->mode;
    if (const size_t space = mode.find(' '); space != std::string::npos) mode.replace(space, 1, "%20");
    return mode;
  }
  if (map.rfind("ONS_", 0) == 0) return "Onslaught";
  if (ends("SDM")) return "Squad%20Deathmatch";
  if (ends("SQR") || ends("SR")) return "Squad%20Rush";
  if (ends("CQ")) return "Conquest";
  if (ends("GR") || ends("R")) return "Rush";
  // Without a suffix it is the level's own mode.
  for (const char* conquest : {"MP_001", "MP_003", "MP_005", "MP_007"}) {
    if (map == conquest) return "Conquest";
  }
  return "Rush";
}

// ---- Hosting and joining ----

bool Host(PPCContext& ctx, uint8_t* base, const std::string& level, bool from_menu) {
  PPCFunc* handler = g_menu.original.load();
  const uint32_t self = g.menu_this.load();
  const uint32_t map = GuestString(level);
  if (!handler || !map || (from_menu && !self)) {
    REXLOG_ERROR("[Online] cannot host {}: the menu is not hooked yet", level);
    return false;
  }
  if (!self) {
    REXLOG_WARN("[Online] the main menu has not been used yet; hosting without its object");
  }
  REXLOG_INFO("[Online] hosting {} (menu 0x{:08X}, from_menu={})", level, self, from_menu);
  g.hosting = !from_menu;
  CallGuest(ctx, base, handler, self, kHostActionName, map);
  if (from_menu) return true;  // Menu hosts already started any requested beacon and master listing.
  Announce("hosting " + level);
  if (auto* owner = g.owner.load()) {
    const host::Plan plan = host::PlanFromSettings();
    host::Publish(plan);
    owner->StartServices(plan);
  }
  return true;
}

void Join(PPCContext& ctx, uint8_t* base) {
  REXLOG_INFO("[Online] joining {}", g.address);
  if (const uint32_t manager = LoadWord(kLoadingManager)) {
    CallGuest(ctx, base, Guest(kNotify), manager, kOnStartLoading);
  }
  const uint32_t memory = CallGuest(ctx, base, Guest(kAllocate), kMessageSize);
  const uint32_t message = memory ? CallGuest(ctx, base, Guest(kConstructMessage), memory) : 0;
  const uint32_t text = GuestString(g.address);
  if (!message || !text) {
    REXLOG_ERROR("[Online] cannot join {}: no message (memory 0x{:08X})", g.address, memory);
    return;
  }
  CallGuest(ctx, base, Guest(kAssignString), message + 40, text,
            text + static_cast<uint32_t>(g.address.size()));
  const uint32_t client = CallGuest(ctx, base, Guest(kClientInstance), 0);
  const uint32_t poster = client ? LoadWord(client + 24) : 0;
  const uint32_t vtable = poster ? LoadWord(poster) : 0;
  const uint32_t post = vtable ? LoadWord(vtable + 36) : 0;
  PPCFunc* function = post ? Guest(post) : nullptr;
  if (!function) {
    REXLOG_ERROR("[Online] cannot join {}: no client network (client 0x{:08X} poster 0x{:08X} "
                 "post 0x{:08X})",
                 g.address, client, poster, post);
    return;
  }
  CallGuest(ctx, base, function, poster, kConnectSecondaryMessage, message, 0.0);
  REXLOG_INFO("[Online] connect message posted (client 0x{:08X} message 0x{:08X})", client,
              message);
  Announce("joining " + g.address);
}

// Keep launcher and campaign defaults intact. The title caches pointers to
// these fields, so edit their values and resolve them again after a level.
bool PrivateSettings(PPCContext& ctx, uint8_t* base, bool restore, bool coop = false,
                     int direct_port = 0) {
  // Stop widening socket binds even if a level change invalidated the
  // settings manager. Retain the saved port for a later restore attempt.
  if (restore) g.direct_port = 0;
  auto* lookup = Guest(kFindSetting);
  const uint32_t manager = LoadWord(kSettings);
  if (!lookup || manager < 4 || !Committed(manager - 4, 100)) return false;
  const uint32_t flag = CallGuest(ctx, base, lookup, manager, kOnslaughtName, kBoolType);
  const uint32_t players = CallGuest(ctx, base, lookup, manager, kPlayersName, kIntType);
  const bool change_port = restore ? g.port_changed : direct_port != 0;
  const uint32_t port = change_port
      ? CallGuest(ctx, base, lookup, manager, kServerPortName, kIntType) : 0;
  if (change_port && (!Committed(port, 4) || (port & 3))) return false;
  if (!Committed(flag, 1) || !Committed(players, 4) || (players & 3) ||
      REX_LOAD_U8(flag) > 1 || REX_LOAD_U32(players) > 64) {
    return false;
  }
  if (!restore) {
    g.previous_players = REX_LOAD_U32(players);
    g.previous_onslaught = REX_LOAD_U8(flag);
  }
  REX_STORE_U8(flag, restore ? g.previous_onslaught : uint8_t(coop));
  REX_STORE_U32(players, restore ? g.previous_players : 1u);
  if (change_port) {
    if (!restore) g.previous_port = REX_LOAD_U32(port);
    REX_STORE_U32(port, restore ? g.previous_port : static_cast<uint32_t>(direct_port));
  }
  g.direct_port = direct_port;
  g.port_changed = direct_port != 0;
  g.private_active = !restore;
  return true;
}

// The host page's rules, in the game's own settings; a dedicated server has them in its settings file.
void SetRules(PPCContext& ctx, uint8_t* base, const host::Plan& plan) {
  auto* lookup = Guest(kFindSetting);
  const uint32_t manager = LoadWord(kSettings);
  if (!lookup || manager < 4 || !Committed(manager - 4, 100)) return;
  const auto set = [&](const char* name, uint32_t type, uint32_t value) {
    static std::map<std::string, uint32_t> names;  // the guest's copies stay
    uint32_t& text = names[name];
    if (!text) text = GuestString(name);
    const uint32_t at = text ? CallGuest(ctx, base, lookup, manager, text, type) : 0;
    const bool byte = type == kBoolType;
    if (!Committed(at, byte ? 1 : 4) || (!byte && (at & 3)) || (byte && REX_LOAD_U8(at) > 1)) {
      REXLOG_WARN("[Online] the game does not have the setting {} now", name);
      return;
    }
    g.rules.push_back({at, byte ? uint32_t(REX_LOAD_U8(at)) : uint32_t(REX_LOAD_U32(at)), byte});
    if (byte) REX_STORE_U8(at, uint8_t(value));
    else REX_STORE_U32(at, value);
  };
  const auto rule = [&](const char* name, host::Rule r) {
    if (r != host::Rule::kGame) set(name, kBoolType, r == host::Rule::kOn);
  };
  // Never Game.MaxPlayerCount: this process's player's side has made its network objects by the one from the start
  // (bfbc2_host.cpp, Directives).
  set("Network.MaxClientCount", kIntType, uint32_t(host::PlayersOf(plan)));
  set("Server.PlayerCountNeededForMultiplayer", kIntType, uint32_t(plan.start));
  if (plan.rate) set("Server.OutgoingFrequency", kFloatType, std::bit_cast<uint32_t>(float(plan.rate)));
  set("Server.IsHardcore", kBoolType, plan.hardcore);
  rule("Server.IsDestructionEnabled", plan.destruction);
  rule("Server.IsSpotWhenZoomedEnabled", plan.spotting);
  rule("Server.UnrestrictedUnlocks", plan.unlocks);
  if (plan.kicks) set("Game.TeamKillCountForKick", kIntType, uint32_t(plan.kicks));
}

void EndHosting(uint8_t* base) {
  for (size_t i = g.rules.size(); i-- > 0;) {
    const auto& r = g.rules[i];
    if (!Committed(r.address, r.byte ? 1 : 4)) continue;
    if (r.byte) REX_STORE_U8(r.address, uint8_t(r.old));
    else REX_STORE_U32(r.address, r.old);
  }
  g.rules.clear();
  GetUiBridge().hosting.on = false;
  if (auto* owner = g.owner.load(); owner && g.mode == Mode::kNone) owner->StopServices();
}

void RunPrivateRequest(PPCContext& ctx, uint8_t* base) {
  if (g.private_request.load().level == -2) return;
  const auto request = g.private_request.exchange(PrivateRequest{});
  auto* owner = g.owner.load();
  if (request.level == -2 || !owner || !owner->PrivateReady() || !GameDataMatches()) return;
  if (request.level == -3) {
    bool onslaught = false;
    {
      std::lock_guard lock(g.request_lock);
      g.address = g.join_address;
      onslaught = g.join_onslaught;
    }
    if (g.private_active || !PrivateSettings(ctx, base, false, onslaught)) {
      REXLOG_ERROR("[Online] could not set the game up to join {}", g.address);
      return;
    }
    g.in_frontend = false;
    Join(ctx, base);
    return;
  }
  const uint32_t self = g.menu_this.load();
  const uint32_t table = LoadWord(self);
  if (table != kMenuVtable) {
    REXLOG_ERROR("[Online] local menu object changed (vtable 0x{:08X}), ignoring request", table);
    owner->ShowPrivate(PrivatePage::kError);
    return;
  }
  if (request.level == -1) {
    const uint32_t action = GuestString("presenceRequestOnline");
    const uint32_t arg = GuestString("1");
    if (action && arg) CallGuest(ctx, base, g_menu.original.load(), self, action, arg);
    return;
  }
  const auto& levels = owner->private_levels();
  if (static_cast<size_t>(request.level) >= levels.size() || g.private_active) return;
  const auto& level = levels[request.level].id;
  if (!PrivateSettings(ctx, base, false, level.starts_with("ONS_"), request.port)) {
    REXLOG_ERROR("[Online] could not resolve local server settings");
    owner->ShowPrivate(PrivatePage::kError);
    return;
  }
  host::Plan plan;
  {
    std::lock_guard lock(g.request_lock);
    plan = std::exchange(g.plan, {});
  }
  if (!plan.maps.empty()) {
    SetRules(ctx, base, plan);
    host::Publish(plan);
    if (plan.where != host::Where::kThisPc) owner->StartServices(plan);
  }
  g.in_frontend = false;
  if (!Host(ctx, base, level, true)) {
    EndHosting(base);
    PrivateSettings(ctx, base, true);
    g.in_frontend = true;
    owner->ShowPrivate(PrivatePage::kError);
  }
}

bool PrivateMenu(PPCContext& ctx, uint8_t* base, OnlineMode& owner,
                 std::string_view action, std::string_view arg) {
  const bool entering = action == "onEnterPage" || action == "transitionTo";
  const bool campaign = action == "newSP" || action == "startSingleplayer" ||
                        action == "startSavedSingleplayer" || action == "continueSP";
  const bool main = entering && (arg == "main" || arg == "main_nam" || arg == "river-main");
  if (g.private_active && (main || campaign)) {
    EndHosting(base);
    if (!PrivateSettings(ctx, base, true)) REXLOG_ERROR("[Online] could not restore server settings on return to menu");
  }
  if (main || (entering && (arg == "coop-create" || arg == "mp-teammatch"))) {
    g.in_frontend = !g.private_active;
  } else if (campaign || entering || action == "doSpawn") {
    g.in_frontend = false;
    g.private_request = PrivateRequest{};
  }
  if (!owner.PrivateReady()) return false;
  // With PS Restored's plugin the game's own online menus lead to their servers (Quick Match,
  // Server Browser): leave them to the game. F9 still opens the local menu.
  if (g.psrestored_wanted.load()) return false;
  if (action == "onEnterPage" && (arg == "coop-create" || arg == "mp-teammatch")) {
    owner.ShowPrivate(arg == "coop-create" ? PrivatePage::kCoop : PrivatePage::kTeam);
    return false;  // Keep the page transition and Back handling intact.
  }
  if (action == "startPeerHostedGame" && arg.find(",string,public,NO") != arg.npos) {
    owner.ShowPrivate(PrivatePage::kCoop);
    return true;
  }
  // The main movie can ask to go online *before* naming the selected
  // page. This request is shared, so keep a route to its original action.
  if (action == "presenceRequestOnline" && arg == "1") {
    owner.ShowPrivate(PrivatePage::kOnlineChoice);
    return true;
  }
  return false;
}

// ---- Hooks ----

void MenuHandlerHook(PPCContext& ctx, uint8_t* base) {
  static std::atomic<uint32_t> logged{0};
  g.menu_this = ctx.r3.u32;
  int64_t expected = 0;
  g.menu_seen_ms.compare_exchange_strong(expected, NowMs());
  // Vietnam's menu and music go with the heading of our start menu. The game's own menu asks for one or the other with
  // every column it passes on its way to an entry, and each change would start the music again.
  if (const int mod = GetUiBridge().menu_mod.load(); mod && (mod == 2 || GetUiBridge().main_menu.load() == 1)) {
    if (LoadString(ctx.r4.u32) == "changeMod" && (LoadString(ctx.r5.u32, 96) == "VIETNAM") != (mod == 2)) return;
  }
  const bool log = g.trace || (g.mode != Mode::kNone && logged.fetch_add(1) < 60);
  if (g.mode == Mode::kNone || log) {
    const auto action = LoadString(ctx.r4.u32);
    const auto arg = LoadString(ctx.r5.u32, action == "startPeerHostedGame" ? 512 : 96);
    auto* owner = g.owner.load();
    if (g.mode == Mode::kNone && owner && PrivateMenu(ctx, base, *owner, action, arg)) {
      REXLOG_INFO("[Online] local menu opened for {}", action);
      return;
    }
    if (log) {
      REXLOG_INFO("[Online] menu 0x{:08X} action '{}' arg '{}'", ctx.r3.u32, action, arg);
    }
  }
  if (PPCFunc* original = g_menu.original.load()) {
    original(ctx, base);
  }
}

// ---- PS Restored's plugin ----

[[maybe_unused]] constexpr std::string_view kPsRestoredFolder = "plugins/454108A8";      // in the user data
[[maybe_unused]] constexpr std::string_view kPsRestoredBuilt = "plugins/PsRestored.xex";  // in the game folder
[[maybe_unused]] constexpr std::string_view kPluginDevice = "\\Device\\Plugins";
// The name it has in the manifest; it leads to the translated copy, so the code always fits.
constexpr std::string_view kPluginGuestPath = "game:\\plugins\\psrestored-bfbc2.xex";
[[maybe_unused]] constexpr std::string_view kPluginBuiltGuestPath = "game:\\plugins\\PsRestored.xex";
// The import stubs in game_03.xex that the plugin takes over (bfbc2_psrestored_hooks.cpp). Before it
// patches one it checks that the stub is what Xenia writes there. The SDK leaves the import record
// in place, and recompiled code never runs the stub, so the same words go there before it loads.
constexpr std::array<uint32_t, 16> kPsRestoredImportStubs = {
    0x83554C3C, 0x83554C5C, 0x83554C1C, 0x835555AC, 0x835555BC, 0x8355550C, 0x8355554C, 0x8355555C,
    0x8355552C, 0x8355553C, 0x835555EC, 0x8355567C, 0x8355570C, 0x83554BEC, 0x83554C9C, 0x835557DC};
constexpr std::array<uint32_t, 4> kXeniaImportStub = {0x44000042, 0x4E800020, 0x60000000, 0x60000000};

// Every site in the plugin's patch table (Title Update 6), with the words it reads or writes there.
// The game image is mapped read-only and the SDK's MmSetAddressProtect leaves the image alone, so
// the plugin could not write its patches; these pages are opened for writing before it loads.
// Nothing runs from the image (the code is recompiled), so only the plugin's writes change.
constexpr std::array<std::pair<uint32_t, uint32_t>, 39> kPsRestoredSites = {{
    {0x8326F708, 1}, {0x832E6E48, 1}, {0x832E7568, 1}, {0x82AC726C, 3}, {0x83341C7C, 4},
    {0x8326F6E8, 4}, {0x832E756C, 1}, {0x832E74B4, 1}, {0x83554C3C, 4}, {0x83554C5C, 4},
    {0x83554C1C, 4}, {0x835555AC, 4}, {0x835555BC, 4}, {0x8355550C, 4}, {0x8355554C, 4},
    {0x8355555C, 4}, {0x8355552C, 4}, {0x8355553C, 4}, {0x835555EC, 4}, {0x8355567C, 4},
    {0x8355570C, 4}, {0x83554BEC, 4}, {0x83554C9C, 4}, {0x835557DC, 4}, {0x83109D88, 4},
    {0x83109D98, 1}, {0x830F1928, 4}, {0x830F0440, 1}, {0x82AC8058, 1}, {0x82AC806C, 1},
    {0x833369E0, 4}, {0x82A0A970, 2}, {0x82A0AF38, 2}, {0x82DE5C74, 4}, {0x82C50028, 4},
    {0x82D79F90, 4}, {0x82A15394, 1}, {0x8322A9D8, 4}, {0x8322A958, 4}}};

bool OpenPsRestoredSites() {
  auto module = PinGameModule(*g.runtime);
  auto* dispatcher = module && module->processor_module
      ? module->processor_module->GetFunctionDispatcher() : nullptr;
  auto* space = dispatcher ? dispatcher->GetAddressSpace() : nullptr;
  if (!space) {
    REXLOG_ERROR("[PS Restored] cannot reach the game's memory to open the patch sites");
    return false;
  }
  int opened = 0;
  for (const auto& [address, words] : kPsRestoredSites) {
    auto* heap = space->LookupHeap(address);
    uint32_t protect = 0;
    if (!heap || !heap->QueryProtect(address, &protect)) {
      REXLOG_ERROR("[PS Restored] the patch site {:08X} is not mapped", address);
      return false;
    }
    if (protect & rex::kernel::kMemoryProtectWrite) continue;
    if (!heap->Protect(address, words * 4, protect | rex::kernel::kMemoryProtectWrite)) {
      REXLOG_ERROR("[PS Restored] cannot open the patch site {:08X} for writing", address);
      return false;
    }
    ++opened;
  }
  REXLOG_INFO("[PS Restored] opened {} pages of the game for the plugin's patches", opened);
  return true;
}

void LoadPsRestored() {
  if (!g.psrestored_wanted.load() || g.psrestored_tried.exchange(true) || !g.runtime) return;
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || !OpenPsRestoredSites()) return;
  for (uint32_t stub : kPsRestoredImportStubs) {
    auto span = memory->GetWritableSpan(stub, 16);
    if (!span) {
      REXLOG_ERROR("[PS Restored] cannot prepare the import stub at {:08X}; not loading the plugin", stub);
      return;
    }
    for (size_t i = 0; i < kXeniaImportStub.size(); ++i) {
      const uint32_t word = kXeniaImportStub[i];
      const uint8_t bytes[4] = {uint8_t(word >> 24), uint8_t(word >> 16), uint8_t(word >> 8), uint8_t(word)};
      std::memcpy(span->data() + i * 4, bytes, 4);
    }
  }
  auto handle = g.runtime->GetModuleRegistry().LoadUserModule(kPluginGuestPath, true);
  if (!handle) {
    REXLOG_ERROR("[PS Restored] cannot load the plugin '{}': {}", kPluginGuestPath,
                 handle.error().GetDescription());
    Announce("PS Restored: the plugin could not be loaded; see the log");
    return;
  }
  REXLOG_INFO("[PS Restored] plugin loaded; it reports to plugins\\454108A8\\plugin.log");
}

void FrontendPumpHook(PPCContext& ctx, uint8_t* base) {
  if (PPCFunc* original = g_pump.original.load()) {
    original(ctx, base);
  }
  LoadPsRestored();
  // The guest can already be pumping menu events while ReGPU compiles.
  // Keep F9 queued and start the automatic delay after preparation.
  if (g.graphics_pending.load()) return;
  if (g.mode == Mode::kNone) {
    RunPrivateRequest(ctx, base);
    return;
  }
  const int64_t now = NowMs();
  int64_t expected = 0;
  g.first_pump_ms.compare_exchange_strong(expected, now);

  bool fire = g.trigger.exchange(false);
  const char* reason = "F9";
  if (!fire && !g.auto_done.load()) {
    const int64_t delay = REXCVAR_GET(online_auto_delay_ms);
    const int64_t menu_seen = g.menu_seen_ms.load();
    if (menu_seen && now - std::max(menu_seen, g.first_pump_ms.load()) >= delay) {
      fire = true;
      reason = "the main menu is up";
    } else if (!menu_seen && now - g.first_pump_ms.load() >= delay + 12000) {
      fire = true;
      reason = "the frontend has run for a while";
    }
  }
  if (!fire) {
    return;
  }
  g.auto_done = true;
  REXLOG_INFO("[Online] starting: {}", reason);
  if (g.mode == Mode::kHost) {
    Host(ctx, base, g.map, false);
  } else {
    Join(ctx, base);
  }
}

// +41 makes the server listen on 127.0.0.1 (otherwise on an empty address, which
// it cannot open); SocketOpenHook widens that bind to every interface instead.
void ServerCreateHook(PPCContext& ctx, uint8_t* base) {
  const bool create = ctx.r4.u32 == 39 && ctx.r5.u32 == 16 && ctx.r6.u32 &&
                      Committed(ctx.r6.u32, 48);
  if (create) {
    const uint32_t params = ctx.r6.u32;
    REXLOG_INFO("[Online] server create: +40={} +41={} +44=0x{:08X}",
                static_cast<uint32_t>(REX_LOAD_U8(params + 40)),
                static_cast<uint32_t>(REX_LOAD_U8(params + 41)),
                static_cast<uint32_t>(REX_LOAD_U32(params + 44)));
  }
  if (PPCFunc* original = g_server.original.load()) {
    original(ctx, base);
  }
  if (create) {
    REXLOG_INFO("[Online] server create: done");
  }
}

// The game's UDP socket open: socket(), then bind() to the address at +4.
void SocketOpenHook(PPCContext& ctx, uint8_t* base) {
  const uint32_t address = ctx.r4.u32 + 4;
  const bool readable = ctx.r4.u32 && Committed(address, 8);
  uint32_t ip = 0, port = 0;
  if (readable) {
    port = REX_LOAD_U16(address + 2);
    ip = REX_LOAD_U32(address + 4);
    // A private host only opens the explicitly selected game port. Other
    // loopback sockets (including the client's port 1001) stay local.
    const bool direct = port && port == g.direct_port.load();
    if ((g.hosting || direct) && ip == kLoopback && REXCVAR_GET(online_force_listen)) {
      REX_STORE_U32(address + 4, 0);
      REXLOG_INFO("[Online] socket: the server listens on every interface, not only 127.0.0.1");
      ip = 0;
    }
  }
  const uint32_t socket = ctx.r3.u32;
  const uint32_t caller = static_cast<uint32_t>(ctx.lr);
  if (PPCFunc* original = g_socket.original.load()) {
    original(ctx, base);
  }
  REXLOG_INFO("[Online] socket 0x{:08X}: open {}.{}.{}.{}:{} {} (from 0x{:08X})", socket,
              ip >> 24, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF, port,
              ctx.r3.u32 & 0xFF ? "ok" : "FAILED (port in use or blocked?)", caller);
}

// Diagnostics: which sockets close, and the traffic of the first packets.
std::string SocketAddress(uint8_t* base, uint32_t address) {
  if (!address || !Committed(address, 8)) {
    return "?";
  }
  const uint32_t ip = REX_LOAD_U32(address + 4);
  return std::to_string(ip >> 24) + "." + std::to_string((ip >> 16) & 0xFF) + "." +
         std::to_string((ip >> 8) & 0xFF) + "." + std::to_string(ip & 0xFF) + ":" +
         std::to_string(REX_LOAD_U16(address + 2));
}

uint32_t SocketPort(uint8_t* base, uint32_t socket) {
  return socket && Committed(socket, 180) ? REX_LOAD_U32(socket + 172) & 0xFFFF : 0;
}

void SocketDestroyHook(PPCContext& ctx, uint8_t* base) {
  const uint32_t socket = ctx.r3.u32;
  if (socket && Committed(socket, 180)) {
    REXLOG_INFO("[Online] socket 0x{:08X}: closed, port {} handles 0x{:X}/0x{:X} flags 0x{:02X} "
                "(from 0x{:08X})",
                socket, SocketPort(base, socket), REX_LOAD_U32(socket + 164),
                REX_LOAD_U32(socket + 168), static_cast<uint32_t>(REX_LOAD_U8(socket + 176)),
                static_cast<uint32_t>(ctx.lr));
  }
  if (PPCFunc* original = g_socket_destroy.original.load()) {
    original(ctx, base);
  }
}

void SocketSendHook(PPCContext& ctx, uint8_t* base) {
  static std::atomic<uint32_t> logged{0};
  const uint32_t socket = ctx.r3.u32;
  const uint32_t length = ctx.r5.u32;
  std::string to = "?";
  if (socket && Committed(socket, 180)) {
    to = SocketAddress(base, socket + (REX_LOAD_U8(socket + 176) & 0x80 ? 8 : 80));
  }
  if (PPCFunc* original = g_socket_send.original.load()) {
    original(ctx, base);
  }
  if (g.trace || logged.fetch_add(1) < 60) {
    REXLOG_INFO("[Online] socket 0x{:08X} port {}: send {} bytes to {} -> {}", socket,
                SocketPort(base, socket), length, to, ctx.r3.u32 & 0xFF ? "ok" : "FAILED");
  }
}

void SocketReceiveHook(PPCContext& ctx, uint8_t* base) {
  static std::atomic<uint32_t> logged{0};
  const uint32_t socket = ctx.r3.u32;
  const uint32_t length_out = ctx.r6.u32;
  if (PPCFunc* original = g_socket_receive.original.load()) {
    original(ctx, base);
  }
  const uint32_t received =
      length_out && Committed(length_out, 4) ? REX_LOAD_U32(length_out) : 0;
  if (received && (g.trace || logged.fetch_add(1) < 60)) {
    REXLOG_INFO("[Online] socket 0x{:08X} port {}: received {} bytes (from {} / {}) r3={}",
                socket, SocketPort(base, socket), received, SocketAddress(base, socket + 8),
                SocketAddress(base, socket + 80), ctx.r3.u32);
  }
}

void ClientListenerHook(PPCContext& ctx, uint8_t* base) {
  static std::atomic<uint32_t> logged{0};
  if (ctx.r4.u32 == kConnectSecondaryMessage && (g.trace || logged.fetch_add(1) < 40)) {
    REXLOG_INFO("[Online] client 0x{:08X} message {} type {} (0x{:08X})", ctx.r3.u32,
                ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
  }
  if (PPCFunc* original = g_listener.original.load()) {
    original(ctx, base);
  }
}

// Match the launcher's level IDs, including maps available only on disc.
std::vector<PrivateLevel> InstalledLevels(rex::kernel::TitleRuntime& runtime,
                                          const EffectivePackageView& packages) {
  std::vector<PrivateLevel> levels;
  const auto disc = runtime.GetTitlePaths().game_root.Get() / "dist/xenon/levels";
  auto add = [&](std::string id, std::string label) {
    const auto file = "levels/" + id + "/level-00.fbrb";
    std::error_code ec;
    if (packages.Find(file) || std::filesystem::is_regular_file(disc / id / "level-00.fbrb", ec)) {
      levels.push_back({std::move(id), std::move(label)});
    }
  };
  add("ONS_MP_002", "Onslaught - Valparaiso");
  add("ONS_MP_004", "Onslaught - Isla Inocentes");
  add("ONS_MP_005", "Onslaught - Atacama Desert");
  add("ONS_MP_008", "Onslaught - Nelson Bay");
  static constexpr const char* maps[][2] = {
      {"MP_001", "Panama Canal"}, {"MP_002", "Valparaiso"}, {"MP_003", "Laguna Alta"},
      {"MP_004", "Isla Inocentes"}, {"MP_005", "Atacama Desert"}, {"MP_006", "Arica Harbor"},
      {"MP_007", "White Pass"}, {"MP_008", "Nelson Bay"}, {"MP_009", "Laguna Presa"},
      {"MP_012", "Port Valdez"}, {"MP_SP_002", "Cold War"}, {"MP_SP_005", "Heavy Metal"},
      {"BC1_OASIS_", "Oasis"}, {"BC1_HARVEST_DAY_", "Harvest Day"},
      {"NAM_MP_002", "Vietnam / Vantage Point"}, {"NAM_MP_003", "Vietnam / Hill 137"},
      {"NAM_MP_005", "Vietnam / Cao Son Temple"}, {"NAM_MP_006", "Vietnam / Phu Bai Valley"},
      {"NAM_MP_007", "Vietnam / Operation Hastings"}};
  for (const auto& [code, name] : maps) {
    for (const char* suffix : {"", "GR", "R", "CQ", "SR", "SQR", "SDM"}) {
      const std::string id = std::string(code) + suffix;
      auto mode = ModeName(id);
      if (mode.starts_with("Squad%20")) mode.replace(5, 3, " ");
      add(id, mode + " - " + name);
    }
  }
  for (const map_packs::Map& map : map_packs::Maps()) levels.push_back({map.id, map.mode + " - " + map.name});
  return levels;
}

bool ValidMap(const std::string& map) {
  return !map.empty() && map.size() <= 32 &&
         std::all_of(map.begin(), map.end(), [](unsigned char c) {
           return std::isalnum(c) || c == '_';
         });
}

bool ValidAddress(const std::string& address) {
  return !address.empty() && address.size() <= 64 &&
         std::all_of(address.begin(), address.end(), [](unsigned char c) {
           return std::isalnum(c) || c == '.' || c == ':' || c == '-';
         });
}

std::string JoinAddress() {
  std::string address = REXCVAR_GET(online_join);
  address.erase(std::remove_if(address.begin(), address.end(),
                               [](unsigned char c) { return std::isspace(c); }),
                address.end());
  if (!ValidAddress(address)) {
    return {};
  }
  if (address.find(':') == std::string::npos) {
    address += ":" + std::to_string(REXCVAR_GET(online_port));
  }
  return address;
}

std::string HostMap() {
  std::string map = REXCVAR_GET(online_host_map);
  for (char& c : map) {
    c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  }
  return ValidMap(map) ? map : std::string();
}

}  // namespace

#ifdef _WIN32
static bool Http(const std::string& url, const std::string* json, std::string& body, int timeout_ms, size_t most) {
  body.clear();
  std::wstring wide(url.begin(), url.end());
  URL_COMPONENTS parts{};
  parts.dwStructSize = sizeof(parts);
  wchar_t host[256] = {}, path[2048] = {}, extra[2048] = {};
  parts.lpszHostName = host;
  parts.dwHostNameLength = 255;
  parts.lpszUrlPath = path;
  parts.dwUrlPathLength = 2047;
  parts.lpszExtraInfo = extra;
  parts.dwExtraInfoLength = 2047;
  if (!WinHttpCrackUrl(wide.c_str(), 0, 0, &parts)) {
    return false;
  }
  const std::wstring target = std::wstring(path) + extra;
  bool ok = false;
  HINTERNET session = WinHttpOpen(L"BFBC2-Recomp", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (!session) {
    return false;
  }
  WinHttpSetTimeouts(session, timeout_ms, timeout_ms, timeout_ms, timeout_ms);
  HINTERNET connection = WinHttpConnect(session, host, parts.nPort, 0);
  HINTERNET request =
      connection ? WinHttpOpenRequest(connection, json ? L"POST" : L"GET", target.c_str(), nullptr,
                                      WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                      parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE
                                                                             : 0)
                 : nullptr;
  if (request &&
      WinHttpSendRequest(request, json ? L"Content-Type: application/json" : WINHTTP_NO_ADDITIONAL_HEADERS, json ? DWORD(-1) : 0,
                         json ? const_cast<char*>(json->data()) : WINHTTP_NO_REQUEST_DATA, json ? DWORD(json->size()) : 0,
                         json ? DWORD(json->size()) : 0, 0) &&
      WinHttpReceiveResponse(request, nullptr)) {
    DWORD status = 0, size = sizeof(status);
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
    for (DWORD available = 0; WinHttpQueryDataAvailable(request, &available) && available;) {
      std::string chunk(available, '\0');
      DWORD read = 0;
      if (!WinHttpReadData(request, chunk.data(), available, &read) || !read) {
        break;
      }
      body.append(chunk.data(), read);
      if (body.size() > most) {
        break;
      }
    }
    ok = status >= 200 && status < 300;
  }
  if (request) WinHttpCloseHandle(request);
  if (connection) WinHttpCloseHandle(connection);
  WinHttpCloseHandle(session);
  return ok;
}
bool HttpGet(const std::string& url, std::string& body, int timeout_ms, size_t most) { return Http(url, nullptr, body, timeout_ms, most); }
bool HttpPost(const std::string& url, const std::string& json, std::string& body, int timeout_ms, size_t most) {
  return Http(url, &json, body, timeout_ms, most);
}
#else
bool HttpGet(const std::string&, std::string&, int, size_t) { return false; }
bool HttpPost(const std::string&, const std::string&, std::string&, int, size_t) { return false; }
#endif

void SetOnlineGraphicsPending(bool pending) {
  g.graphics_pending.store(pending);
}

std::vector<std::string> OnlineSettingsDirectives() {
  // A cold level can stall both sides of the local connection long enough
  // for the normal load deadline to expire. Cover the wait for the peer
  // after local loading too. Leave active gameplay timeouts unchanged.
  std::vector<std::string> out = {"Client.LoadingTimeout 90.0",
                                  "Client.LoadedTimeout 90.0",
                                  "Server.LoadingTimeout 90.0"};
  // Both ends must create the same number of replicated player objects.
  // Never change this setting from SetRules after the client has started.
  if (host::LargeMatches()) {
    out.push_back("Game.MaxPlayerCount " + std::to_string(host::kMaxSlots));
  }
  if (host::ServerMode()) {
    // The server steps once a frame; more frames than the rate only cost.
    for (std::string& line : host::Directives(host::ServerPlan())) out.push_back(std::move(line));
    out.push_back(host::ServerPlan().rate > 30 ? "Game.MaxFps " + std::to_string(host::ServerPlan().rate) + ".0" : "Game.MaxFps 30.0");
    return out;
  }
  const std::string map = HostMap();
  const std::string join = JoinAddress();
  if (!map.empty()) {
    out.push_back("Network.MaxClientCount " + std::to_string(host::PlayersOf(host::PlanFromSettings())));
  } else if (host::LargeMatches()) {
    out.push_back("Network.MaxClientCount " + std::to_string(host::kMaxSlots));
  }
  if (map.empty() && join.empty()) {
    return out;
  }
  out.push_back("Network.ServerPort " + std::to_string(REXCVAR_GET(online_port)));
  if (!map.empty()) {
    // A private game starts with the host alone.
    out.push_back("Server.PlayerCountNeededForMultiplayer 1");
  }
  if (map.rfind("ONS_", 0) == 0 || (map.empty() && REXCVAR_GET(online_join_onslaught))) {
    out.push_back("Server.IsOnslaught true");
  }
  if (map.empty() && !join.empty()) {
    out.push_back("Client.SecondaryServerIp " + join);
  }
  return out;
}

namespace {
std::filesystem::path g_psrestored_folder;

// Installed, built in, switched on, and its program running.
bool PsRestoredWanted(const EffectivePackageView& packages) {
#ifdef BFBC2_HAS_PSRESTORED
  return REXCVAR_GET(psrestored) && packages.title_update && !g_psrestored_folder.empty();
#else
  (void)packages;
  return false;
#endif
}
}  // namespace

bool RegisterPsRestored(rex::filesystem::IFileSystem& file_system, const std::filesystem::path& game_root,
                        const std::filesystem::path& user_root, const EffectivePackageView& packages) {
  g_psrestored_folder.clear();
  std::error_code error;
#ifndef BFBC2_HAS_PSRESTORED
  (void)file_system;
  (void)game_root;
  (void)user_root;
  (void)packages;
  return false;
#else
  if (!std::filesystem::exists(game_root / kPsRestoredBuilt, error)) {
    REXLOG_WARN("[PS Restored] the plugin's translated copy '{}' is missing", (game_root / kPsRestoredBuilt).string());
    return false;
  }
  if (!REXCVAR_GET(psrestored)) {
    REXLOG_INFO("[PS Restored] the plugin is switched off (psrestored = false)");
    return false;
  }
  if (!packages.title_update) {
    REXLOG_WARN("[PS Restored] the plugin needs Title Update 6 and Update 3 switched on");
    return false;
  }
  const std::filesystem::path folder = user_root / kPsRestoredFolder;
  std::filesystem::create_directories(folder, error);
  rex::filesystem::MountEntry entry;
  entry.path = kPluginDevice;
  entry.source = folder;
  entry.type = rex::filesystem::ProviderType::kHostDirectory;
  // The plugin writes plugin.log and creates console.key here.
  entry.flags = rex::filesystem::MountFlags::kWritable;
  if (auto result = file_system.Mount(entry); !result) {
    REXLOG_ERROR("[PS Restored] cannot use '{}': {}", folder.string(), result.error().GetDescription());
    return false;
  }
  if (auto result = file_system.Link(kPluginGuestPath, kPluginBuiltGuestPath); !result) {
    REXLOG_ERROR("[PS Restored] cannot link {}: {}", kPluginGuestPath, result.error().GetDescription());
    return false;
  }
  g_psrestored_folder = folder;
  REXLOG_INFO("[PS Restored] plugin folder (console.key, plugin.log) '{}'", folder.string());
  return true;
#endif
}

void OnlineMode::Start(rex::kernel::TitleRuntime* runtime, const EffectivePackageView& packages,
                       std::function<void(PrivatePage)> show_private) {
  if (host::ServerMode()) {
    // The game's side is bfbc2_server.cpp; the lists hear of it from here.
    stop_ = false;
    host::Publish(host::ServerPlan());
    host::WatchForStop();
    if (host::ServerPlan().where != host::Where::kThisPc) StartServices(host::ServerPlan());
    return;
  }
  g.trace = REXCVAR_GET(online_trace);
  g.map = HostMap();
  g.address = JoinAddress();
  if (!REXCVAR_GET(online_host_map).empty() && g.map.empty()) {
    REXLOG_ERROR("[Online] --online_host_map='{}' is not a level folder such as MP_001",
                 REXCVAR_GET(online_host_map));
  }
  if (!REXCVAR_GET(online_join).empty() && g.address.empty()) {
    REXLOG_ERROR("[Online] --online_join='{}' is not an address such as 192.168.1.20:19567",
                 REXCVAR_GET(online_join));
  }
  g.mode = !g.map.empty() ? Mode::kHost : !g.address.empty() ? Mode::kJoin : Mode::kNone;
  g.runtime = runtime;
  g.psrestored_tried = false;
  g.psrestored_wanted = PsRestoredWanted(packages);
  if (packages.dlc_version == 0) {
    if (g.mode == Mode::kNone && !g.trace) return;
    REXLOG_WARN("[Online] online play needs the downloadable content's Game.xex; it is not "
                "installed or not active");
    return;
  }
  if (!runtime || install_.joinable()) {
    return;
  }
  if (g.mode == Mode::kNone && packages.dlc_version == 3 && show_private) {
    levels_ = InstalledLevels(*runtime, packages);
    if (!levels_.empty()) show_private_ = std::move(show_private);
  }
  if (g.mode == Mode::kNone && !show_private_ && !g.trace && !g.psrestored_wanted) return;
  REXLOG_INFO("[Online] {} (port {})",
              g.mode == Mode::kHost   ? "hosting " + g.map
              : g.mode == Mode::kJoin ? "joining " + g.address
              : show_private_ ? "local private matches (F9), " + std::to_string(levels_.size()) + " maps"
                              : std::string("tracing"),
              REXCVAR_GET(online_port));
  g.owner = this;
  stop_ = false;
  install_ = std::thread([this, runtime] {
    std::array<Hook*, 8> hooks = {&g_menu,           &g_pump,        &g_server,
                                  &g_listener,       &g_socket,      &g_socket_destroy,
                                  &g_socket_send,    &g_socket_receive};
    int64_t ready_since = 0;
    while (!stop_) {
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
      if (!GameDataMatches()) {
        ready_since = 0;
        continue;
      }
      if (!ready_since) {
        ready_since = NowMs();
      }
      // The function table is filled in after the image is loaded. For
      // ordinary Play, catch the first menu entry as soon as it is available.
      if (g.mode != Mode::kNone && NowMs() - ready_since < 3000) {
        continue;
      }
      auto module = PinGameModule(*runtime);
      auto* dispatcher = module && module->processor_module
          ? module->processor_module->GetFunctionDispatcher() : nullptr;
      if (!dispatcher) continue;
      for (Hook* hook : hooks) {
        if (g.mode == Mode::kNone && !g.trace && hook != &g_menu && hook != &g_pump &&
            hook != &g_socket) {
          continue;
        }
        if (hook == &g_listener && g.mode == Mode::kHost && !g.trace) {
          continue;
        }
        PPCFunc* current = dispatcher->GetFunction(hook->address);
        if (!current || current == hook->hook) {
          continue;
        }
        hook->original = current;
        if (dispatcher->SetFunction(hook->address, hook->hook)) {
          REXLOG_INFO("[Online] hooked 0x{:08X}", hook->address);
        } else {
          REXLOG_ERROR("[Online] cannot hook 0x{:08X}", hook->address);
        }
      }
    }
  });
}

bool OnlineMode::PrivateReady() const {
  return g.owner.load() == this && !stop_ && show_private_ && g.in_frontend &&
         g.menu_this && g_menu.original.load() && g_pump.original.load();
}

int OnlineMode::DirectPort() const {
  return g_socket.original.load() && REXCVAR_GET(online_force_listen)
             ? REXCVAR_GET(online_port) : 0;
}

bool OnlineMode::HostMatch(const host::Plan& plan) {
  if (!PrivateReady() || plan.maps.empty()) return false;
  const int slots = host::PlayersOf(plan);
  if (slots > host::kMaxSlots) return false;
  if (slots > host::kStandardSlots && !host::LargeMatches()) return false;
  const auto level = std::ranges::find(levels_, plan.maps.front(), &PrivateLevel::id);
  if (level == levels_.end()) return false;
  const bool direct = plan.where != host::Where::kThisPc;
  if (direct && !g_socket.original.load()) return false;
  std::lock_guard lock(g.request_lock);
  g.plan = plan;
  PrivateRequest idle;
  return g.private_request.compare_exchange_strong(idle, PrivateRequest{int(level - levels_.begin()), direct ? plan.port : 0});
}

bool OnlineMode::JoinServer(const std::string& address, const std::string& map) {
  if (!PrivateReady() || !ValidAddress(address)) return false;
  std::lock_guard lock(g.request_lock);
  g.join_address = address;
  g.join_onslaught = map.starts_with("ONS_");
  PrivateRequest idle;
  return g.private_request.compare_exchange_strong(idle, PrivateRequest{-3, 0});
}

bool OnlineMode::QueuePrivate(int level, bool direct) {
  if (!PrivateReady() || level < -1 || level >= static_cast<int>(levels_.size())) return false;
  const int port = direct ? DirectPort() : 0;
  if (direct && !port) return false;
  PrivateRequest idle;
  return g.private_request.compare_exchange_strong(idle, PrivateRequest{level, port});
}

void OnlineMode::ShowPrivate(PrivatePage page) {
  if (!stop_ && show_private_) show_private_(page);
}

void OnlineMode::Trigger() {
  if (g.mode == Mode::kNone) {
    ShowPrivate(PrivatePage::kPicker);
    return;
  }
  g.trigger = true;
}

// The master server has the match with an address of the internet; one in the own network lists it for that alone.
static std::atomic<bool> g_on_internet{false};

void OnlineMode::StartServices(const host::Plan& plan) {
#ifdef _WIN32
  // The ones of the match before have ended, or end now.
  if (services_.exchange(true)) {
    services_stop_ = true;
    for (std::thread* thread : {&beacon_, &master_}) {
      if (thread->joinable()) thread->join();
    }
  }
  services_stop_ = false;
  g_on_internet = false;
  const int port = plan.port, max = host::PlayersOf(plan);
  // The map that is played and how many play it, as the server has them now.
  const auto map_now = [first = plan.maps.empty() ? std::string() : plan.maps.front()] {
    const auto& hosting = GetUiBridge().hosting;
    return hosting.on.load() && hosting.map < hosting.map_count ? std::string(hosting.maps[hosting.map]) : first;
  };
  // Once bots are active, count both sides from the same roster. A socket
  // may still have recent traffic from a player who already left.
  const auto players_now = [max] {
    const auto& ui = GetUiBridge();
    const auto& h = ui.hosting;
    const int people = h.engine_slots > 0 && (h.bots > 0 || h.roster_bots > 0)
                           ? h.roster_people.load() : ui.players_seen.load();
    return std::clamp(people, host::ServerMode() ? 0 : 1, max);
  };

  beacon_ = std::thread([this, name = host::CleanServerName(plan.name), sky = plan.sky, rate = plan.rate,
                         weapons = plan.weapons, port, max, beacon_port = plan.beacon,
                         map_now, players_now] {
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
      return;
    }
    SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_ANY);
    local.sin_port = htons(static_cast<u_short>(beacon_port));
    if (sock == INVALID_SOCKET ||
        bind(sock, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0) {
      REXLOG_ERROR("[Online] beacon: cannot use UDP port {} (error {})", beacon_port,
                   WSAGetLastError());
      Announce("master server: UDP port " + std::to_string(beacon_port) +
               " is in use; the server lists cannot see this game");
      if (sock != INVALID_SOCKET) closesocket(sock);
      WSACleanup();
      return;
    }
    REXLOG_INFO("[Online] beacon: answering on UDP port {}", beacon_port);
    const std::string contents = armory::Contents(weapons);  // who joins has to have the same
    while (!stop_ && !services_stop_) {
      fd_set readable{};
      FD_ZERO(&readable);
      FD_SET(sock, &readable);
      timeval timeout{0, 250000};
      if (select(0, &readable, nullptr, nullptr, &timeout) <= 0) {
        continue;
      }
      char buffer[512];
      sockaddr_in from{};
      int from_size = sizeof(from);
      const int got = recvfrom(sock, buffer, sizeof(buffer), 0,
                               reinterpret_cast<sockaddr*>(&from), &from_size);
      if (got >= 6 && std::memcmp(buffer, "BC2", 3) == 0) {
        const uint64_t peer = (uint64_t(from.sin_addr.s_addr) << 16) | from.sin_port;
        const auto reply = admin::Answer(std::string_view(buffer, got), peer, port);
        if (!reply.empty()) sendto(sock, reply.data(), int(reply.size()), 0, reinterpret_cast<sockaddr*>(&from), from_size);
        continue;
      }
      if (got >= 5 && std::memcmp(buffer, "BBC2?", 5) == 0) {
        const auto& hosting = GetUiBridge().hosting;
        const int humans = players_now();
        const int bots = std::clamp(hosting.roster_bots.load(), 0, max - humans);
        std::string reply = "BBC2!" + name + "|" + map_now() + "|" + std::to_string(port) + "|" +
                            std::to_string(humans) + "|" + std::to_string(max) + "|bots=" + std::to_string(bots);
        reply += hosting.hardcore.load() ? "|hardcore" : "|hardcore=0";
        const int fire = hosting.friendly_fire.load();
        if (fire != int(host::Rule::kGame)) reply += fire == int(host::Rule::kOn) ? "|ff=1" : "|ff=0";
        if (sky != "map") reply += "|sky=" + sky;
        if (weapons != "maps") reply += "|w=" + weapons;
        if (!contents.empty()) reply += "|wc=" + contents;
        if (rate > 30) reply += "|hz=" + std::to_string(rate);
        if (g_on_internet) reply += "|on=1";
        if (host::LargeMatches()) reply += "|lg=1";
        sendto(sock, reply.data(), static_cast<int>(reply.size()), 0,
               reinterpret_cast<sockaddr*>(&from), from_size);
      }
    }
    closesocket(sock);
    WSACleanup();
  });

  const std::string master = plan.where == host::Where::kInternet ? host::MasterUrl() : std::string();
  if (master.empty()) {
    Announce("master server: not published (only this network can see this game)");
    return;
  }
  // Who joins has to run at the same rate, also when the beacon does not reach him.
  const std::string version = plan.rate > 30 ? "pc-" + std::to_string(plan.rate) + "hz" : "pc";
  master_ = std::thread([this, master, port, max, map_now, version, hardcore = plan.hardcore] {
    bool listed = false, first = true;
    auto next = Clock::now() + std::chrono::seconds(5);
    while (!stop_ && !services_stop_) {
      if (Clock::now() >= next) {
        next = Clock::now() + std::chrono::seconds(30);
        std::string body;
        const bool ok = HttpGet(master + "?a=announce&game=bfbc2&port=" + std::to_string(port) + "&max=" + std::to_string(max) +
                                    "&mode=" + ModeName(map_now()) + "&v=" + version + "&hardcore=" + (hardcore ? "1" : "0"), body);
        const bool now_listed = ok && body.find("\"listed\":true") != std::string::npos;
        // "local" is left out when it was asked a moment ago.
        const bool outside = now_listed && (body.find("\"local\":false") != std::string::npos ||
                                            (g_on_internet && body.find("\"local\":true") == std::string::npos));
        const bool moved = g_on_internet.exchange(outside) != outside;
        if (first || moved || now_listed != listed || !ok) {
          const std::string reply =
              body.empty() ? "no answer from " + master : master + " answered " + body;
          REXLOG_INFO("[Online] master server: {}", reply);
          std::string why = "it does not answer";
          if (const size_t at = body.find("\"error\":\""); at != std::string::npos) why = body.substr(at + 9, body.find('"', at + 9) - at - 9);
          else if (!body.empty()) why = "it answers, but not as a master server";
          host::SetListing(outside ? "listed" : now_listed ? "listed in the network" : why);
          Announce("master server: " +
                   (outside ? std::string("this game is listed on the internet") : now_listed ? std::string("this game is listed in this network") : reply));
        }
        listed = now_listed;
        first = false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    std::string body;
    HttpGet(master + "?a=remove&game=bfbc2&port=" + std::to_string(port), body, 3000);
    Announce("master server: this game is off the list");
  });
#else
  (void)plan;
#endif
}

void OnlineMode::Shutdown() {
  stop_ = true;
  for (std::thread* thread : {&install_, &beacon_, &master_}) {
    if (thread->joinable()) {
      thread->join();
    }
  }
  OnlineMode* self = this;
  g.owner.compare_exchange_strong(self, nullptr);
}

}  // namespace bfbc2
