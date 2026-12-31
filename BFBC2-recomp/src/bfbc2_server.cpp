// The game's own server, for matches hosted on this PC. Compiled into the multiplayer module when it is Title Update 6's
// game_03.xex (CMakeLists.txt).
//
// The console's program has the whole dedicated server in it, as Battlefield 1943's has (BF1943 Reborn's
// server_mode.cpp, server_rotation.cpp and match_rules.cpp; the same engine, these are the same functions here):
// - The game object's constructor sub_82C035E8(game, is_server, callback) is only ever called with is_server 0. With 1
//   it leaves the player's side out and starts ServerMain on Server.Level at once: --bfbc2.server=true.
// - A console's dedicated server expects EA's backend object (params +44 = 2). The one of a match on the own machine (1)
//   needs none: it is what a match hosted from the menu has.
// - The player's side also loads what both need: "async/startup" when it is made (the soldiers' kits, awards and points),
//   and a level's own "loader" with its loading page (the level's description). Without them the server's level never
//   gets ready, and whoever joins looks at the loading page forever. So the server loads them itself: the first before
//   ServerMain (sub_82BE2530), the second before the level's other bundles (sub_82CDC680).
// - At a round's end the level's Mission entity asks for the next level with sub_82C4C3D8(level name, 0, 1), an empty
//   name for this level again. The next map of the list goes there, and the players stay.
// - Onslaught's difficulty is the server's at +0x60 when it loads the level: 0 to 2 are the campaign's, 3 to 6 are
//   Ons_Casual, Ons_Normal, Ons_Hard and Ons_Hardcore of AI/Difficulty (sub_82C879E8). How much health a soldier starts
//   with is sub_82CAD5E8(soldier), the difficulty's share in it; the AI's say so in function 0x28 of what is at +0xC0.
// - A team's tickets are its ServerTicketCounterEntity's: the level's InitialTicketCount (data +148), read when it is
//   made and at each start of a round.
#include "bfbc2_recomp_init.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging/log_category.h>
#include <rex/ppc/recompiled_code.h>
#include <rex/types.h>

#include "bfbc2_settings_access.h"
#include "bfbc2_host.h"
#include "bfbc2_progression.h"
#include "bfbc2_ui_bridge.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace bfbc2 {
void SaveBotNavigation();  // bfbc2_bots.cpp, server thread
void MakeRoomForPlayer(PPCContext& ctx, uint8_t* base);
// The program's one (bfbc2_ui_bridge.h).
UiBridge* GameUiBridge() {
#ifdef _WIN32
  static UiBridge* const bridge = [] {
    const auto get = reinterpret_cast<UiBridge* (*)()>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(nullptr), "Bfbc2UiBridge")));
    return get ? get() : nullptr;
  }();
  return bridge;
#else
  return nullptr;
#endif
}
}  // namespace bfbc2

namespace {

using Clock = std::chrono::steady_clock;

bool Dedicated() {
  static const bool on = bfbc2::ReadSetting<bool>("bfbc2.server", false);
  return on;
}
int Port() {
  const auto* bridge = bfbc2::GameUiBridge();
  const int port = bridge ? bridge->hosting.port.load(std::memory_order_relaxed) : 0;
  return port ? port : bfbc2::ReadSetting<int32_t>("bfbc2.online_port", 19567);
}

uint32_t Word(uint32_t address) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || address < 0x10000) return 0;
  const auto v = memory->Load<rex::be_u32>(address);
  return v ? static_cast<uint32_t>(*v) : 0;
}
bool Store(uint32_t address, uint32_t value) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || address < 0x10000) return false;
  auto span = memory->GetWritableSpan(address, 4);
  if (!span) return false;
  const uint8_t bytes[4] = {uint8_t(value >> 24), uint8_t(value >> 16), uint8_t(value >> 8), uint8_t(value)};
  std::memcpy(span->data(), bytes, 4);
  return true;
}
bool StoreByte(uint32_t address, uint8_t value) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || address < 0x10000) return false;
  auto span = memory->GetWritableSpan(address, 1);
  if (!span) return false;
  std::memcpy(span->data(), &value, 1);
  return true;
}

std::string EngineName(uint32_t string, uint32_t limit = 64) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || !string) return {};
  const uint32_t begin = Word(string), end = Word(string + 4);
  if (!begin || end <= begin || end - begin > limit) return {};
  const auto span = memory->GetReadOnlySpan(begin, end - begin);
  if (!span) return {};
  return std::string(reinterpret_cast<const char*>(span->data()), span->size());
}

std::string InlineName(uint32_t address) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || !address) return {};
  const auto span = memory->GetReadOnlySpan(address, 16);
  if (!span) return {};
  const char* data = reinterpret_cast<const char*>(span->data());
  size_t size = 0;
  while (size < 16 && data[size]) ++size;
  return std::string(data, size);
}

bool PutInlineName(uint32_t address, const std::string& name) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || !address) return false;
  auto span = memory->GetWritableSpan(address, 16);
  if (!span) return false;
  std::memset(span->data(), 0, 16);
  std::memcpy(span->data(), name.data(), std::min<size_t>(name.size(), 15));
  return true;
}

uint32_t MakeNameString(const std::string& name) {
  static uint32_t place = 0;
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || name.empty() || name.size() > 64) return 0;
  if (!place) {
    auto made = memory->Allocate(256, 16, rex::kernel::GuestProtect::kReadWrite, rex::kernel::GuestHeap::kSystem);
    if (!made) return 0;
    place = *made;
  }
  auto span = memory->GetWritableSpan(place, 128);
  if (!span) return 0;
  std::memset(span->data(), 0, 128);
  std::memcpy(span->data() + 16, name.data(), name.size());
  const uint32_t begin = place + 16, end = begin + uint32_t(name.size());
  return Store(place, begin) && Store(place + 4, end) && Store(place + 8, end + 1) ? place : 0;
}

thread_local uint32_t g_joining_conn = 0;
thread_local std::string g_joining_name;

void PutPlayerName(PPCContext& from, uint8_t* base, uint32_t player, const std::string& name) {
  const uint32_t string = MakeNameString(name);
  if (!string || !player) return;
  PPCContext call = from;
  call.r1.u64 = (from.r1.u32 - 256) & ~15u;
  call.r3.u64 = player + 0xB2C;
  call.r4.u64 = Word(string);
  call.r5.u64 = Word(string + 4);
  sub_82B70C98(call, base);
}

// The next map as the engine's own string {begin, end, end of its room} with the text behind it; its request copies it.
uint32_t LevelName(const std::string& level) {
  static uint32_t place = 0;
  auto* memory = REX_GUEST_MEMORY();
  if (!memory) return 0;
  if (!place) {
    auto made = memory->Allocate(4096, 4096, rex::kernel::GuestProtect::kReadWrite, rex::kernel::GuestHeap::kSystem);
    if (!made) return 0;
    place = *made;
  }
  auto span = memory->GetWritableSpan(place, 128);
  if (!span || level.size() > 100) return 0;
  std::memset(span->data(), 0, 128);
  std::memcpy(span->data() + 16, level.data(), level.size());
  const uint32_t text = place + 16, end = text + uint32_t(level.size());
  return Store(place, text) && Store(place + 4, end) && Store(place + 8, end + 1) ? place : 0;
}

// What a dedicated server says of itself, for the game that started it (bfbc2_host.cpp reads it).
void WriteStatus(const char* state) {
  auto* bridge = bfbc2::GameUiBridge();
  if (!Dedicated() || !bridge) return;
  const auto folder = bfbc2::ReadSetting<std::string>("bfbc2.server_folder", "");
  if (folder.empty()) return;
  const auto& hosting = bridge->hosting;
  std::ofstream out(std::filesystem::path(std::u8string(folder.begin(), folder.end())) / "status.txt", std::ios::trunc);
  out << state << '\n'
      << (hosting.map < hosting.map_count ? hosting.maps[hosting.map] : "") << '\n'
      << bridge->players_seen.load() << '\n'
      << hosting.round.load() << '\n'
      << hosting.bots.load() << ' ' << hosting.bot_skill.load() << ' ' << hosting.tickets.load() << ' ' << int(hosting.locked.load()) << '\n'
      << hosting.roster_people.load() << ' ' << hosting.roster_bots.load() << ' ' << hosting.engine_slots.load() << '\n';
}

// The players a server has: the addresses its socket heard in the last seconds.
struct Players {
  std::mutex mutex;
  std::map<uint64_t, Clock::time_point> heard;
  Clock::time_point told{};
} g_players;
std::atomic<bool> g_listens{false}, g_loaded{false};

void Count(Clock::time_point now) {  // the lock is held
  g_players.told = now;
  std::erase_if(g_players.heard, [&](const auto& h) { return now - h.second > std::chrono::seconds(12); });
  if (auto* bridge = bfbc2::GameUiBridge()) bridge->players_seen = int(g_players.heard.size());
}

void Heard(uint32_t address, uint32_t port) {
  const auto now = Clock::now();
  std::lock_guard lock(g_players.mutex);
  g_players.heard[uint64_t(address) << 16 | port] = now;
  if (now - g_players.told > std::chrono::seconds(1)) Count(now);
}

// Every two seconds, also while nobody is there.
void Report() {
  static std::atomic<bool> once{false};
  if (once.exchange(true)) return;
  std::thread([] {
    while (true) {
      {
        std::lock_guard lock(g_players.mutex);
        Count(Clock::now());
      }
      WriteStatus(g_listens && g_loaded ? "playing" : "starting");
      std::this_thread::sleep_for(std::chrono::seconds(2));
    }
  }).detach();
}

// A counter that was just made, or set back for a new round.
void SetTickets(uint32_t counter) {
  auto* bridge = bfbc2::GameUiBridge();
  if (!bridge || !bridge->hosting.on.load()) return;
  const int percent = bridge->hosting.tickets.load();
  const uint32_t data = Word(counter + 12);
  if (!data) return;
  const int now = int32_t(Word(data + 148));
  if (now < 1 || now > 20000) return;
  // The data keeps what is written, and the next round reads it again: the level's own count is remembered.
  static std::mutex mutex;
  static std::map<uint32_t, std::pair<int, int>> known;  // data: own, written
  std::lock_guard lock(mutex);
  auto& [own, written] = known[data];
  if (now != written) own = now;
  // Rush uses LifeCounterEntityData instead of this Conquest counter.
  written = std::max(1, own * percent / 100);
  if (written == now && percent == 100) return;
  if (Store(data + 148, uint32_t(written)) && Store(counter + 128, std::bit_cast<uint32_t>(float(written)))) {
    REXLOG_INFO("[Server] a team has {} tickets (the level's own: {})", written, own);
  }
}

}  // namespace

// The server reads LevelData +520 (normal) or +536 (hardcore) for
// same-team damage. Override the returned scale without mutating the map.
static void HostedFriendlyDamage(PPCContext& ctx) {
  const auto* bridge = bfbc2::GameUiBridge();
  if (!bridge || !bridge->hosting.on.load()) return;
  const auto rule = static_cast<bfbc2::host::Rule>(bridge->hosting.friendly_fire.load());
  if (rule == bfbc2::host::Rule::kOn) ctx.f1.f64 = 1.0;
  if (rule == bfbc2::host::Rule::kOff) ctx.f1.f64 = 0.0;
}

REX_EXTERN(__imp__sub_82C0E4B0);
REX_HOOK_RAW(sub_82C0E4B0) {
  __imp__sub_82C0E4B0(ctx, base);
  HostedFriendlyDamage(ctx);
}

REX_EXTERN(__imp__sub_82C0E4C0);
REX_HOOK_RAW(sub_82C0E4C0) {
  __imp__sub_82C0E4C0(ctx, base);
  HostedFriendlyDamage(ctx);
}

REX_EXTERN(__imp__sub_82C035E8);
REX_HOOK_RAW(sub_82C035E8) {
  if (Dedicated()) {
    REXLOG_INFO("[Server] the game starts as a dedicated server");
    ctx.r4.u64 = 1;
    Report();
  }
  __imp__sub_82C035E8(ctx, base);
}

// One of the game's bundles, as the player's side asks for them: (name, put together at once, 1).
REX_EXTERN(sub_82B90820);
REX_EXTERN(sub_82B89578);
static void LoadBundle(PPCContext& from, uint8_t* base, const std::string& name) {
  static uint32_t place = 0;
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || name.empty() || name.size() > 120) return;
  if (!place) {
    auto made = memory->Allocate(4096, 4096, rex::kernel::GuestProtect::kReadWrite, rex::kernel::GuestHeap::kSystem);
    if (!made) return;
    place = *made;
  }
  std::memcpy(base + place, name.c_str(), name.size() + 1);
  const auto start = Clock::now();
  PPCContext ctx = from;
  ctx.r1.u64 = (from.r1.u32 - 256) & ~15u;
  ctx.r3.u64 = place;
  ctx.r4.u64 = 1;
  ctx.r5.u64 = 1;
  sub_82B90820(ctx, base);
  REXLOG_INFO("[Server] {} is loaded ({} ms)", name, std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count());
}

REX_EXTERN(__imp__sub_82BE2530);
REX_HOOK_RAW(sub_82BE2530) {
  if (Dedicated()) {
    LoadBundle(ctx, base, "async/startup");
    // What the player's side does with it then.
    constexpr uint32_t kResources = 0x83672D34;
    const uint32_t resources = Word(kResources), function = resources ? Word(Word(resources) + 0x58) : 0;
    if (function) {
      PPCContext call = ctx;
      call.r1.u64 = (ctx.r1.u32 - 256) & ~15u;
      call.r3.u64 = resources;
      call.ctr.u64 = function;
      PPCContext& own = call;
      [&](PPCContext& ctx) { REX_CALL_INDIRECT_FUNC(function); }(own);
      sub_82B89578(call, base);
    }
  }
  __imp__sub_82BE2530(ctx, base);
}

// The bundles of a level: r4 is its name, "Levels/MP_008".
REX_EXTERN(__imp__sub_82CDC680);
REX_HOOK_RAW(sub_82CDC680) {
  if (Dedicated() && ctx.r4.u32) {
    const uint32_t begin = Word(ctx.r4.u32), end = Word(ctx.r4.u32 + 4);
    if (begin && end > begin && end - begin < 100) {
      std::string name(reinterpret_cast<const char*>(base + begin), end - begin);
      std::ranges::transform(name, name.begin(), [](unsigned char c) { return char(c >= 'A' && c <= 'Z' ? c + 32 : c); });
      LoadBundle(ctx, base, name + "/loader");
    }
  }
  __imp__sub_82CDC680(ctx, base);
}

// An option of the command line: (name, what to answer without it, null); null when it is not there. A dedicated server
// only loads its level's bundles when it was started with "dedicated"; else it takes the level's files as developers had
// them, which no disc has, and stands still there.
REX_EXTERN(__imp__sub_82BB14E8);
REX_HOOK_RAW(sub_82BB14E8) {
  constexpr uint32_t kLevelAsks = 0x82C2738C;
  if (Dedicated() && uint32_t(ctx.lr) == kLevelAsks) return;  // r3, the name: there
  __imp__sub_82BB14E8(ctx, base);
}

// The whole loading of a level on the server.
REX_EXTERN(__imp__sub_82D79C40);
REX_HOOK_RAW(sub_82D79C40) {
  const auto start = Clock::now();
  if (const auto* bridge = bfbc2::GameUiBridge(); bridge && bridge->hosting.on.load() && ctx.r3.u32) {
    if (const int wanted = bridge->hosting.difficulty.load(); wanted >= 3 && wanted <= 6) {
      REXLOG_INFO("[Server] Onslaught's difficulty is {} (it was {})", wanted, Word(ctx.r3.u32 + 0x60));
      Store(ctx.r3.u32 + 0x60, uint32_t(wanted));
    }
  }
  __imp__sub_82D79C40(ctx, base);
  if (!Dedicated()) return;
  g_loaded = true;
  REXLOG_INFO("[Server] the level is ready ({} ms)", std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count());
}

// Who a player is, from his game's answer to the server: (connection, {account's number, 16 letters}, ..). With a number the
// name that comes with it is his name in the match, and it is empty when his game is not signed in with one. On a player's
// own server he has the name of his profile, which came before with his wish to join (connection +0x8C0).
REX_EXTERN(__imp__sub_82BF7690);
REX_EXTERN(__imp__sub_82C2FA88);
REX_HOOK_RAW(sub_82BF7690) {
  auto* bridge = bfbc2::GameUiBridge();
  auto* memory = REX_GUEST_MEMORY();
  g_joining_conn = 0;
  g_joining_name.clear();
  if (bridge && memory && bridge->hosting.on.load() && ctx.r3.u32 && ctx.r4.u32) {
    const uint32_t begin = Word(ctx.r3.u32 + 0x8C0), end = Word(ctx.r3.u32 + 0x8C4);
    const uint32_t size = begin && end > begin ? std::min(end - begin, 15u) : 0;
    const auto name = size ? memory->GetReadOnlySpan(begin, size) : decltype(memory->GetReadOnlySpan(begin, size)){};
    const auto to = memory->GetWritableSpan(ctx.r4.u32 + 8, 16);
    if (name && to) {
      const bool same = std::memcmp(to->data(), name->data(), size) == 0 && to->data()[size] == std::byte{0}, empty = to->data()[0] == std::byte{0};
      if (!same) {
        std::memset(to->data(), 0, 16);
        std::memcpy(to->data(), name->data(), size);
      }
      g_joining_conn = ctx.r3.u32;
      g_joining_name.assign(reinterpret_cast<const char*>(name->data()), size);
      REXLOG_INFO("[Server] a player comes in with the name of his profile ({} letters; his answer had {})", size, same ? "the same" : empty ? "none" : "another");
    } else {
      REXLOG_INFO("[Server] a player comes in without the name of a profile");
    }
  }
  __imp__sub_82BF7690(ctx, base);
  if (g_joining_conn) {
    const uint32_t conn = g_joining_conn, player = Word(conn + 1712);
    if (player && !g_joining_name.empty() && EngineName(player + 0xB2C, 200).empty()) {
      PutPlayerName(ctx, base, player, g_joining_name);
      REXLOG_INFO("[Server] the player's name is set to '{}' after joining", g_joining_name);
    }
    if (player) {
      REXLOG_INFO("[Server] the player in the match is '{}' (answer name '{}')", EngineName(player + 0xB2C, 200), InlineName(conn + 2224));
    }
    g_joining_conn = 0;
    g_joining_name.clear();
  }
}

// The player is made for the joining connection: (players, number, name). The local-match backend's own identity can
// leave the connection's name empty, so the name that came with the wish to join is given to the player here.
REX_HOOK_RAW(sub_82C2FA88) {
  const auto* bridge = bfbc2::GameUiBridge();
  if (bridge && bridge->hosting.on.load() && bridge->hosting.difficulty.load() < 0)
    bfbc2::MakeRoomForPlayer(ctx, base);
  if (bridge && bridge->hosting.on.load() && g_joining_conn && !g_joining_name.empty() && ctx.r5.u32) {
    if (EngineName(ctx.r5.u32).empty()) {
      if (const uint32_t string = MakeNameString(g_joining_name)) {
        ctx.r5.u64 = string;
        PutInlineName(g_joining_conn + 2224, g_joining_name);
        REXLOG_INFO("[Server] the joining player's name '{}' is used in place of an empty answer", g_joining_name);
      }
    } else if (InlineName(g_joining_conn + 2224).empty()) {
      PutInlineName(g_joining_conn + 2224, g_joining_name);
    }
  }
  __imp__sub_82C2FA88(ctx, base);
}

// f1: how much health a soldier starts with.
REX_EXTERN(__imp__sub_82CAD5E8);
REX_HOOK_RAW(sub_82CAD5E8) {
  const uint32_t soldier = ctx.r3.u32;
  __imp__sub_82CAD5E8(ctx, base);
  const auto* bridge = bfbc2::GameUiBridge();
  if (!bridge || !bridge->hosting.on.load(std::memory_order_relaxed)) return;
  const int percent = bridge->hosting.enemy_health.load(std::memory_order_relaxed);
  if (percent == 100 || percent < 10) return;
  const uint32_t functions = Word(soldier + 0xC0), function = functions ? Word(functions + 0x28) : 0;
  if (!function) return;
  const double health = ctx.f1.f64;
  bool computer = false;
  {
    PPCContext call = ctx;
    call.r1.u64 = (ctx.r1.u32 - 256) & ~15u;
    call.r3.u64 = soldier + 0xC0;
    call.ctr.u64 = function;
    PPCContext& ctx = call;
    REX_CALL_INDIRECT_FUNC(function);
    computer = (ctx.r3.u32 & 0xFF) != 0;
  }
  if (computer) ctx.f1.f64 = double(float(health * percent / 100));
}

// The server is made: (this, 39, 16, params).
REX_EXTERN(__imp__sub_82D8B3D0);
REX_HOOK_RAW(sub_82D8B3D0) {
  if (Dedicated() && ctx.r4.u32 == 39 && ctx.r5.u32 == 16 && ctx.r6.u32) {
    const uint32_t params = ctx.r6.u32;
    REXLOG_INFO("[Server] made with backend {} instead of {}", 1, Word(params + 44));
    StoreByte(params + 41, 1);
    Store(params + 44, 1);
  }
  __imp__sub_82D8B3D0(ctx, base);
}

// socket(), bind(): the server's own port on every network, not only on this PC.
REX_EXTERN(__imp__sub_82BA7220);
REX_HOOK_RAW(sub_82BA7220) {
  bool ours = false;
  if (Dedicated() && ctx.r4.u32) {
    const uint32_t address = ctx.r4.u32 + 4;
    if ((Word(address) & 0xFFFF) == uint32_t(Port()) && Word(address + 4) == 0x7F000001) {
      const auto* bridge = bfbc2::GameUiBridge();
      const bool only_here = bridge && bridge->hosting.only_here.load();
      if (!only_here) Store(address + 4, 0);
      ours = true;
      REXLOG_INFO("[Server] listens on UDP port {}{}", Port(), only_here ? ", for this PC only" : "");
    }
  }
  __imp__sub_82BA7220(ctx, base);
  if (ours) g_listens = (ctx.r3.u32 & 0xFF) != 0;
}

// A datagram came: where from is at the socket's +80 then (family, port, address).
REX_EXTERN(__imp__sub_82BABDE0);
REX_HOOK_RAW(sub_82BABDE0) {
  const uint32_t socket = ctx.r3.u32, length = ctx.r6.u32;
  __imp__sub_82BABDE0(ctx, base);
  auto* bridge = bfbc2::GameUiBridge();
  if (!bridge || !(Dedicated() || bridge->hosting.on.load(std::memory_order_relaxed))) return;
  if (!length || !Word(length) || Word(length) > 65535 || (Word(socket + 172) & 0xFFFF) != uint32_t(Port())) return;
  Heard(Word(socket + 84), Word(socket + 80) & 0xFFFF);
}

// The weapons of the match are put together for each map (bfbc2_armory.cpp, in the program). They have to be ready and in
// their place before the server begins to load the next one.
namespace {
template <class Fn>
Fn Exported(const char* name) {
#ifdef _WIN32
  return reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(nullptr), name)));
#else
  return nullptr;
#endif
}
bool ArmoryReady(const char* level) {
  static const auto ready = Exported<int (*)(const char*)>("Bfbc2ArmoryReady");
  return !ready || ready(level) != 0;
}
void ArmoryPut(const char* level) {
  static const auto put = Exported<void (*)(const char*)>("Bfbc2ArmoryLoadLevel");
  if (put) put(level);
}
std::atomic<bool> g_change_waits{false};
thread_local bool g_loading_page = false;

int NextMap(const bfbc2::UiBridge::Hosting& hosting) {
  const int wanted = hosting.wanted.load();
  return (wanted >= 0 ? wanted : hosting.map + 1) % hosting.map_count;
}
}  // namespace

namespace bfbc2 {
// Once in a while on the server's thread. ahead: a round is on, and the next map's weapons can be made meanwhile.
// Returns whether a change of the map that waited for them can be made now.
bool MapChangeReady(bool ahead) {
  const auto* bridge = GameUiBridge();
  if (!bridge || !bridge->hosting.on.load() || bridge->hosting.map_count < 1) {
    g_change_waits = false;
    return false;
  }
  if (!ahead && !g_change_waits.load()) return false;
  return ArmoryReady(bridge->hosting.maps[NextMap(bridge->hosting)]) && g_change_waits.load();
}
// The page of a level that loads is made: around sub_82D85470 (bfbc2_game_ui.cpp).
void LoadingPage(bool on) { g_loading_page = on; }
}  // namespace bfbc2

// A document is asked for by its name: (where to, name, ..). The one of the level that loads names the music for its page.
// BC2's levels have it in their own loader. Converted ones named a track of mp_common's, which is there on the way from the
// menu and gone from one map to the next: the game read the name of something that was no more, and stopped. No music then.
REX_EXTERN(__imp__sub_82B8B148);
REX_HOOK_RAW(sub_82B8B148) {
  const uint32_t to = ctx.r3.u32;
  __imp__sub_82B8B148(ctx, base);
  if (!g_loading_page) return;
  constexpr uint32_t kMusic = 24 + 272;
  const uint32_t page = Word(to), music = page ? Word(page + kMusic) : 0;
  if (!music) return;
  const uint32_t begin = Word(music + 12), end = Word(music + 16);
  std::string name;
  auto* memory = REX_GUEST_MEMORY();
  if (memory && begin >= 0x10000 && end > begin && end - begin < 256) {
    if (const auto text = memory->GetReadOnlySpan(begin, end - begin); text.has_value()) {
      name.assign(reinterpret_cast<const char*>(text->data()), 5 < end - begin ? 5 : end - begin);
    }
  }
  for (char& c : name) c = char(c >= 'A' && c <= 'Z' ? c + 32 : c);
  if (name == "sound") return;
  REXLOG_INFO("[Server] the loading page's music is not in memory: it goes without");
  (void)Store(page + kMusic, 0);
}

REX_EXTERN(__imp__sub_82C4C3D8);
REX_HOOK_RAW(sub_82C4C3D8) {
  auto* bridge = bfbc2::GameUiBridge();
  if (bridge && bridge->hosting.on.load() && bridge->hosting.map_count > 0 && ctx.r3.u32) {
    const uint32_t begin = Word(ctx.r3.u32), end = Word(ctx.r3.u32 + 4);
    // The end of a round; anything else that asks names its level.
    constexpr uint32_t kRoundEnd = 0x82E1A370;
    if (begin == end || uint32_t(ctx.lr) == kRoundEnd) {
      if (const char* next = bridge->hosting.maps[NextMap(bridge->hosting)]; !ArmoryReady(next)) {
        // The round's end and the host ask once: the server's step asks again (Orders in bfbc2_bots.cpp).
        if (!g_change_waits.exchange(true)) REXLOG_INFO("[Server] {} is next as soon as its weapons are ready", next);
        return;
      }
      g_change_waits = false;
      if (bridge->hosting.difficulty.load() < 0) bfbc2::SaveBotNavigation();
      bfbc2::progression::RoundEnd();
      auto& hosting = bridge->hosting;
      const int wanted = hosting.wanted.exchange(-1);
      hosting.map = (wanted >= 0 ? wanted : hosting.map + 1) % hosting.map_count;
      const std::string level = std::string("Levels/") + hosting.maps[hosting.map];
      if (const uint32_t name = LevelName(level)) {
        REXLOG_INFO("[Server] the round is over: {} is next", level);
        hosting.round.fetch_add(1);
        const PPCContext call = ctx;
        ArmoryPut(hosting.maps[hosting.map]);
        ctx = call;
        ctx.r3.u64 = name;
      }
    }
  }
  __imp__sub_82C4C3D8(ctx, base);
}

REX_EXTERN(__imp__sub_82E35010);
REX_HOOK_RAW(sub_82E35010) {
  const uint32_t counter = ctx.r3.u32;
  __imp__sub_82E35010(ctx, base);
  SetTickets(counter);
}
REX_EXTERN(__imp__sub_82E35148);
REX_HOOK_RAW(sub_82E35148) {
  const uint32_t counter = ctx.r3.u32;
  __imp__sub_82E35148(ctx, base);
  SetTickets(counter);
}

// The player's own name on the screen. The game puts together what it shows of a player's name in one place, for the kill
// messages, the squad, the scoreboard and the one who killed somebody: sub_82E9E350(where to, .., player), out of the 16
// letters at +32 of the player and his clan at +2960. The results of a round ask it by the number of his account, and take
// the letters at +8 of their own row when he is not found (sub_82EA6428(where to, .., row)). His own game takes his name
// from his account, and leaves it empty without one: nobody else's is. Then he gets the name of his profile, for as long
// as it is read: nothing is kept or sent, and a name that is there, as with PS Restored, is never touched.
namespace {
constexpr uint32_t kGame = 0x8368C070, kGamePlayers = 44, kOwnPlayer = 180;  // the player's side of the game
constexpr uint32_t kAccount = 24, kLetters = 32, kRowLetters = 8;

uint32_t OwnPlayer() {
  const uint32_t players = Word(kGame + kGamePlayers);
  return players ? Word(players + kOwnPlayer) : 0;
}

class ShownName {
 public:
  explicit ShownName(uint32_t at) {
    auto* memory = REX_GUEST_MEMORY();
    if (!memory || at < 0x10000) return;
    const auto letters = memory->GetWritableSpan(at, 16);
    if (!letters) return;
    for (size_t i = 0; i < 16 && (*letters)[i] != std::byte{0}; ++i) {
      if (uint8_t((*letters)[i]) > ' ') return;  // he has a name
    }
    const auto name = bfbc2::ReadSetting<std::string>("bfbc2.user_profile_name", "");
    if (name.empty()) return;
    letters_ = letters->data();
    std::memcpy(before_, letters_, 16);
    std::memset(letters_, 0, 16);
    std::memcpy(letters_, name.data(), std::min<size_t>(name.size(), 15));
  }
  ~ShownName() {
    if (letters_) std::memcpy(letters_, before_, 16);
  }
  ShownName(const ShownName&) = delete;
  ShownName& operator=(const ShownName&) = delete;

 private:
  std::byte* letters_ = nullptr;
  std::byte before_[16]{};
};
}  // namespace

REX_EXTERN(__imp__sub_82E9E350);
REX_HOOK_RAW(sub_82E9E350) {
  const uint32_t player = ctx.r5.u32;
  const ShownName name(player && player == OwnPlayer() ? player + kLetters : 0);
  __imp__sub_82E9E350(ctx, base);
}

REX_EXTERN(__imp__sub_82EA6428);
REX_HOOK_RAW(sub_82EA6428) {
  const uint32_t row = ctx.r5.u32, own = OwnPlayer();
  const bool his = row && own && Word(row) == Word(own + kAccount) && Word(row + 4) == Word(own + kAccount + 4);
  const ShownName name(his ? row + kRowLetters : 0);
  __imp__sub_82EA6428(ctx, base);
}
