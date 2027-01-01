// Computer players in the matches that are hosted on this PC, in the game itself and in the background server. Compiled
// into the multiplayer module when it is Title Update 6's game_03.xex (CMakeLists.txt). Never anywhere else: without
// UiBridge::hosting.on nothing here runs, so PS Restored's servers and the campaign know nothing of it.
//
// What the engine needs is known from Project Phoenix' work for the PC server (third_party/phoenix, docs/ENGINE-NOTES.md
// of its project; this program is the same engine), with local extensions to its walking maps (nav.c):
// - A player is made as the server makes one for a connection (sub_82BF7408): sub_82C2E048, its team and squad, an input
//   of its own (sub_82CCF0B0, at +0xB38), its name with sub_82C24250, its ids, its tag (sub_82C1E7A0), and its record of
//   points with sub_82C5AB78. It goes as one whose connection ends: sub_82C2D788, sub_82C5AD80, sub_82C1F008.
// - It is a normal player without a connection, not one of the game's own computer players (+0xC5D): those get no points,
//   no awards, no medkits, cannot use anything, and are removed at their death. +0xC5D is set only while it is made, or
//   the match would choose a side for it as for a person (sub_82E0D750).
// - Each life it is ready (sub_82C11B50), takes a kit (sub_82C1C678) and a spawn point (sub_82C1C788, never number 0).
// - An input's state: floats of the actions 0 to 7 at +8, the others as bits at +0x68, time at +0x70, yaw and pitch at
//   +0x78 and +0x7C (bit 33: there are some), the step's number at +0x88. An old number stands still.
// - A person's soldier is stepped when his connection says so (sub_82CAD530, body +0xDE); ours by the world.
// - Who comes into the match gets a side then (sub_82C2E588, on many levels the other one than he had), and all of them
//   can be mixed anew (sub_82C2E0F8). Both do it with sub_82C2AB88: ours keep the one they were made for.
// - Three functions send a player's connection something without asking whether there is one: below.
// - Vehicles (names, seats and inputs from the game's own files, Objects/Vehicles): the driver has seat 0, throttle and
//   brake (which backs up a slow one), +yaw turns it to a smaller heading; every gun turns with roll (+ to a smaller
//   heading) and is raised with pitch.
#include "bfbc2_recomp_init.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <mutex>
#include <numbers>
#include <optional>
#include <queue>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <xmmintrin.h>

#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging/log_category.h>
#include <rex/ppc/recompiled_code.h>
#include <rex/types.h>

#include "bfbc2_settings_access.h"
#include "bfbc2_bot_detour.h"
#include "bfbc2_bot_ladders.h"
#include "bfbc2_bot_objectives.h"
#include "bfbc2_bot_traffic.h"
#include "bfbc2_host.h"
#include "bfbc2_progression.h"
#include "bfbc2_ui_bridge.h"

namespace bfbc2 {
UiBridge* GameUiBridge();  // bfbc2_server.cpp
bool MapChangeReady(bool ahead);
}

REX_EXTERN(sub_82C11398);  // the server's context
REX_EXTERN(sub_82C2E048);  // a new player: (players, 0)
REX_EXTERN(sub_82C24250);  // into the match, with a name: (players, player, string)
REX_EXTERN(sub_82C11C88);  // leader, private flag
REX_EXTERN(sub_82C171B0);  // a squad: (player, number)
REX_EXTERN(sub_82C0B780);  // its online id: (player, {number, 16 letters})
REX_EXTERN(sub_82C1E7A0);  // its tag: (player, string)
REX_EXTERN(sub_82C5AB78);  // its record of points: (statistics, player)
REX_EXTERN(sub_82C5AD80);  // and away with it
REX_EXTERN(sub_82C0C030);  // a rank: (its points, rank)
REX_EXTERN(sub_82C2D788);  // it leaves the match
REX_EXTERN(sub_82C1F008);  // it is removed: (players, player)
REX_EXTERN(sub_82C11B50);  // ready to choose a kit: (player)
REX_EXTERN(sub_82C1C678);  // a kit: (player, its number, weapons, 0)
REX_EXTERN(sub_82C1C788);  // a spawn point: (player, its number)
REX_EXTERN(sub_82C2CEA8);  // into a vehicle: (player, vehicle, seat)
REX_EXTERN(sub_82C2A668);  // out of it: (player, 0)
REX_EXTERN(sub_82C6BEB0);  // the health of a vehicle: (armour), in f1
REX_EXTERN(sub_82C6BF88);  // and its health when whole
REX_EXTERN(sub_82CAE5D0);  // whether he may have a seat: (vehicle, player, seat)
REX_EXTERN(__imp__sub_82CAE5D0);
REX_EXTERN(sub_82CA09B8);  // the weapon in the hands: (weapon switching, place, only if it can be)
REX_EXTERN(sub_82C454B0);  // the number of a thing of the game's files: (all of them, the thing)
REX_EXTERN(sub_82C67878);  // the number of a spawn point: (spawn point)
REX_EXTERN(sub_82CCF0B0);  // an input is made
REX_EXTERN(sub_82CCF1F8);  // an input's next state: (input, state)
REX_EXTERN(sub_82CDE460);  // a ray: (world, name, 1, from, to, hit, what to leave out, two things to leave out)
REX_EXTERN(__imp__sub_82CC2AC0);
REX_EXTERN(__imp__sub_82C33A18);
REX_EXTERN(__imp__sub_82CAD530);
REX_EXTERN(__imp__sub_82C2AB88);
REX_EXTERN(__imp__sub_82BF26A0);
REX_EXTERN(__imp__sub_82BF1A68);
REX_EXTERN(__imp__sub_82BDF4D8);
REX_EXTERN(__imp__sub_831FC1C8);
REX_EXTERN(__imp__sub_831F7150);
REX_EXTERN(sub_82E08648);
REX_EXTERN(sub_82C3C510);  // a player's connection: (.., his number); 0: none
REX_EXTERN(sub_82BFCB20);  // sends it away, "kicked out": (connection). What the game does after too many team kills
REX_EXTERN(sub_82C11860);  // a side without asking: (player, side)
REX_EXTERN(sub_82C2AB88);  // a side: (player, side, 0: without a squad, 1: only if there is room), whether he has got it
REX_EXTERN(sub_82CB2590);  // a soldier dies: (soldier)
REX_EXTERN(sub_82C4C3D8);  // the next level: (its name, empty at a round's end, 0, 1)

namespace {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr int kMost = bfbc2::host::kMaxSlots;
constexpr uint32_t kRoom = 0x200;   // of the game's memory for each
static_assert(kRoom * kMost <= 0x8000);  // Calls() uses the second half
static_assert(kMost <= 64);  // Phoenix owners 0..63 on foot and 64..127 driving
constexpr uint32_t kIsComputer = 0xC5D, kSoldier = 0xB3C, kInput = 0xB38, kTeam = 0x30, kNumber = 0x64, kKit = 0xC14, kName = 0xB2C;
constexpr uint32_t kVehicle = 0xB44, kSeat = 0xB40;  // the vehicle he sits in and where; 0 on foot (sub_82C1E7F0)
constexpr uint32_t kFiles = 0x836899F0, kPlaces = 0x83634B14;  // all files' things; how many each side takes
constexpr uint32_t kFlagClass = 0x83D18340, kInteractionClass = 0x83D16FD0, kVehicleClass = 0x83D15150;

// The game's own numbers of what a player can do (EntryInputActionEnum).
enum Action {
  kThrottle = 0, kStrafe = 1, kBrake = 2, kYaw = 4, kPitch = 5, kRoll = 6, kFire = 7, kZoom = 11, kJump = 12, kInteract = 16,
  kParachute = 17, kReload = 18, kSprint = 20, kMelee = 28, kThrowGrenade = 29
};

using bfbc2::bot_navigation::Vec;
using bfbc2::bot_navigation::Ladder;
using bfbc2::bot_navigation::Crossing;
using bfbc2::bot_navigation::FenceAction;
using bfbc2::bot_navigation::RoofExit;
using bfbc2::bot_navigation::StalledTravel;
using bfbc2::bot_navigation::VaultAttempt;
using bfbc2::bot_navigation::WallFace;
using bfbc2::bot_navigation::Parapet;
using bfbc2::bot_navigation::Goal;
using bfbc2::bot_navigation::Duty;
using bfbc2::bot_navigation::SquadGroup;
using bfbc2::bot_navigation::SquadOrder;
using bfbc2::bot_navigation::CaptureAvailable;
using bfbc2::bot_navigation::MoveOn;
using bfbc2::bot_navigation::PingTarget;
float Flat(const Vec& a, const Vec& b) { return std::hypot(a.x - b.x, a.z - b.z); }
float Far(const Vec& a, const Vec& b) { return std::hypot(Flat(a, b), a.y - b.y); }
float Heading(const Vec& from, const Vec& to) { return std::atan2(to.x - from.x, to.z - from.z); }
float Turn(float a) { return std::remainder(a, 2 * kPi); }

// ---- The game's memory

uint8_t* g_base = nullptr;

uint32_t Word(uint32_t address) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || address < 0x10000) return 0;
  const auto v = memory->Load<rex::be_u32>(address);
  return v ? static_cast<uint32_t>(*v) : 0;
}
uint32_t Byte(uint32_t address) { return Word(address & ~3u) >> (24 - 8 * (address & 3)) & 0xFF; }
uint32_t Half(uint32_t address) { return Word(address & ~3u) >> (address & 2 ? 0 : 16) & 0xFFFF; }
float Real(uint32_t address) { return std::bit_cast<float>(Word(address)); }
bool Store(uint32_t address, uint32_t value) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || address < 0x10000) return false;
  auto span = memory->GetWritableSpan(address, 4);
  if (!span) return false;
  const uint8_t bytes[4] = {uint8_t(value >> 24), uint8_t(value >> 16), uint8_t(value >> 8), uint8_t(value)};
  std::memcpy(span->data(), bytes, 4);
  return true;
}
bool StoreReal(uint32_t address, float value) { return Store(address, std::bit_cast<uint32_t>(value)); }
bool StoreByte(uint32_t address, uint8_t value) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || address < 0x10000) return false;
  auto span = memory->GetWritableSpan(address, 1);
  if (!span) return false;
  std::memcpy(span->data(), &value, 1);
  return true;
}
// The engine's own string {begin, end, end of its room}.
std::string Text(uint32_t string) {
  const uint32_t begin = Word(string), end = Word(string + 4);
  std::string out;
  if (!begin || end <= begin || end - begin > 200) return out;
  for (uint32_t at = begin; at < end; ++at) out += char(Byte(at));
  return out;
}

// One block of the game's memory for all of them; the last part of it is for calls.
uint32_t Block() {
  static uint32_t place = 0;
  if (place) return place;
  auto* memory = REX_GUEST_MEMORY();
  if (!memory) return 0;
  auto made = memory->Allocate(0x10000, 4096, rex::kernel::GuestProtect::kReadWrite, rex::kernel::GuestHeap::kSystem);
  if (made) place = *made;
  return place;
}
uint32_t Calls() { return Block() + 0x8000; }

// ---- Calls into the game, with a copy of the registers of the call that brought us here

PPCContext* g_ctx = nullptr;
uint32_t g_stack = 0;

template <class Function>
uint32_t Call(Function* function, std::initializer_list<uint32_t> arguments, double real = 0) {
  PPCContext& c = *g_ctx;
  c.r1.u64 = g_stack;
  PPCRegister* const to[] = {&c.r3, &c.r4, &c.r5, &c.r6, &c.r7, &c.r8, &c.r9, &c.r10};
  size_t i = 0;
  for (const uint32_t argument : arguments) to[i++]->u64 = argument;
  c.f1.f64 = real;
  function(c, g_base);
  return c.r3.u32;
}

// ---- What there is in the match

struct Someone {
  uint32_t player = 0, soldier = 0, number = 0;  // soldier: 0 when he is dead
  uint32_t body = 0;                             // his soldier, dead or alive
  uint32_t vehicle = 0;
  int team = 0, seat = 0;
  bool ours = false, person = false, order_down = false;
  uint32_t squad = ~0u;
  double joined_squad = 0;
  float health = 0;
  Vec at, motion;  // metres per second, sampled once for the whole team
  double revive_until = 0;
};
struct Ride {
  enum Kind { kOther, kCar, kTank, kBoat, kHeli, kGun, kRocketGun, kPlane } kind = kOther;
  uint32_t entity = 0;
  Vec at, front, up;
  float heading = 0, health = 0, whole = 0;      // whole: undamaged
  float speed = 0;
  Vec moves;                                     // the same, m/s each way
  double stood = 0;                              // how long nobody has sat in it
  bool hangs = false;                            // a boat in its rack under the carrier
  int seats = 0, team = 0;                       // the side of who sits in it
  std::array<uint32_t, 10> who{};
};
constexpr uint32_t kSquad = 0x34, kSquadFlags = 0xAC8, kNoSquad = 24;
bool Leader(uint32_t p) { return (Byte(p + kSquadFlags) & 0x80) != 0; }
struct Match {
  bool protect_team = true;
  bool destruction = true;
  double sample_at = 0;
  std::array<SquadOrder, kNoSquad> orders{};
  std::array<SquadGroup, kNoSquad> squads{};
  double squads_at = 0;
  int rush_logs = 0, conquest_logs = 0;
  std::unordered_map<uint32_t, double> live_since;  // each charge that can be defused
  bool carrier = false, logged_flags = false;
  int carrier_logs = 0;
  uint32_t context = 0, players = 0, level = 0, teams = 0, spawns = 0, rays = 0, step = 0;
  std::vector<Someone> all, previous;
  std::vector<Goal> goals;
  bool FlagBattle() const { return !goals.empty() && goals.front().kind == Goal::kFlag; }
  std::vector<Vec> stations;                          // of the whole match, those of later bases too
  std::unordered_map<uint32_t, uint32_t> defuser;     // each live charge: the one who goes to it (a player)
  std::vector<Ride> rides;
  bfbc2::bot_navigation::RoadReports roads;
  std::unordered_map<uint32_t, Ride::Kind> kinds;     // by a vehicle's data
  std::unordered_map<uint32_t, double> banned;        // vehicles that did not get on, until when
  float rack_low = 0, rack_high = 0;                  // where the boats hang under a carrier
  struct Past {
    Vec at;
    double time = 0, used = 0;
    float speed = 0;
    Vec moves;
  };
  std::unordered_map<uint32_t, Past> past;            // where a vehicle was, and when somebody last sat in it
  std::unordered_map<uint32_t, int> lost;             // how often a kind of helicopter got out of hand
  Vec low, high;                                      // where the match is
  double bounds_at = 0;
  double goals_at = 0, began = 0;
} g_match;

// Who a computer player is. He stays the same from map to map, as people do.
struct Who {
  std::string name, tag;
  int rank = 1;
  uint64_t id = 0;
};

// What a kit's second place and fifth place hold.
enum class Tool { kNone, kRocket, kLauncher, kMine, kC4, kMortar, kDefibrillator, kAmmo, kMedkit, kRepair, kSensor };

struct Bot {
  enum State { kGone, kWaiting, kAlive, kLeaving } state = kGone;
  uint32_t player = 0, soldier = 0;
  int team = 0;
  double next = 0, since = 0;
  int tries = 0;
  Tool second = Tool::kNone, fifth = Tool::kNone;
  bool slow = false;                  // a rifle that is fired shot by shot
  bool close = false;                 // a shotgun

  Vec at;
  float yaw = 0, pitch = 0;           // where it looks
  // Its enemy
  uint32_t enemy = 0;
  size_t scan = 0;
  Vec enemy_at, enemy_speed;
  double enemy_since = 0, enemy_seen = -100, look = 0;
  float miss_yaw = 0, miss_pitch = 0;
  double miss_until = 0, fire_until = 0, pause_until = 0, fired = 0, reload = 0;
  double grenade = 0, grenade_until = 0, knife = 0;
  // Its way
  Vec goal, from, leg;
  bool has_goal = false, asked = false;
  uint32_t goal_entity = 0, ordered = 0, excluded = kNoSquad;
  uint32_t next_flag = 0, retake = 0;
  bool flag_ping = false;
  int squad_team = 0;
  Goal::Kind goal_kind = Goal::kFlag;
  Duty duty = Duty::kObjective;
  float watch = 0;
  float hold = 0;
  Vec failed_work;
  double retry_work = 0;
  bool work = false;                  // the goal is a charge to set or to take away
  bool defends = false;               // the goal is its own side's flag, and somebody comes for it
  double step_again = 0, glance_again = 0;
  float glance = 0;
  double goal_until = 0, way_again = 0, work_since = 0;
  double asked_at = 0, stride_at = 0;
  Vec requested;
  std::vector<Vec> way;
  size_t on = 0;
  bool partial = false;
  int approach = -1;                  // next committed node of the objective survey
  double approach_off = 0;
  int entry = -1;                     // the place where it wants to come to that
  Vec was;
  double was_at = 0, aside_until = 0;
  float aside = 0;
  int stuck = 0;
  StalledTravel travel;
  std::optional<Vec> redeploy_from;
  RoofExit roof;
  bfbc2::bot_navigation::FootTrail trail;
  struct Recovery {
    bfbc2::bot_navigation::Detour route;
    size_t on = 0, resume = 0;
    int retries = 0, join = -1;
    double moved = 0, searching_since = 0;
    float closest = 0;
    bool active = false, reposition = false, escaping = false, tried_stand = false;
  } recovery;
  struct DeadEnd { Vec at, blocked; double until = 0; bool stalled = false; };
  std::array<DeadEnd, 4> dead_ends{};
  size_t next_dead_end = 0;
  double retry_exit = 0;
  float flag_distance = 0;
  float progress_left = 0, leg_left = 0;
  double progress_at = 0;
  struct FenceAttempt {
    Vec at, landing;
    int from = -1, to = -1;
    double until = 0, tried = 0;
    FenceAction action = FenceAction::kAvoid;
  } fence;
  double fence_again = 0;
  uint32_t waiting_player = 0;
  double waiting_since = 0;
  float escape = 0, wall_side = 0;
  double wall_until = 0;
  double escape_until = 0, probe_at = 0, jump_again = 0;
  double local_drive_at = 0, detour_until = 0, blocked_since = 0;
  float detour_side = 0, detour_heading = 0, steering = 0;
  Vec local_drive, detour_from;
  double foot_wait = 0, push_until = 0, push_again = 0;
  Vec pushing;
  bool bypass = false;
  bool local_clear = false;
  uint32_t yielding_to = 0;
  double yield_since = 0, avoid_until = 0, pass_at = 0, rear_at = 0;
  Vec avoid_ride;
  float obstacle_distance = 0;
  bool jump = false;
  VaultAttempt vault;
  Parapet parapet;
  bfbc2::bot_navigation::Climb climb;
  int ladder_exit = -1, ladder_link = -1;
  uint32_t failed_ladder = 0;
  double ladder_retry = 0, ladder_probe = 0, edge_until = 0;
  float edge_side = 0;
  // Something on the way to it
  enum Errand { kNothing, kRevive, kRepair, kBoard, kBlast } errand = kNothing;
  uint32_t errand_for = 0;            // a player or a vehicle
  int errand_seat = 0;
  double errand_until = 0, errand_look = 0;
  // A tool in its hands
  int tool = -1;                      // its place
  Vec tool_at;
  uint32_t tool_on = 0;               // the vehicle that a rocket is for
  float tool_time = 0;                // how long it is used
  double tool_since = 0, tool_used = 0, tool_taken = 0, hands = 0;
  double second_again = 0, fifth_again = 0;
  double revive_again = 0, revive_attempt = 0;
  // Its C4
  enum Charge { kNoCharge, kPlace, kAway, kBlow } charge = kNoCharge;
  uint32_t charge_on = 0;             // a vehicle
  Vec charge_at;
  int charges = 0;                    // how many are on it
  bool charge_flies = false, charge_fired = false;
  double charge_since = 0, charge_step = 0;
  // Falling
  float fall = 0, fall_from = 0;
  double fall_at = 0, chute_until = 0, chute_again = 0;
  // A vehicle
  uint32_t vehicle = 0;
  double ride_check = 0, in_since = 0, no_ride = 0, back_until = 0, recover_at = 0, moved_at = 0, idle_since = 0, alone_since = 0, speed_at = 0, ahead_at = 0, wait_until = 0, shot = 0;
  float speed = 0, back_yaw = 0, turn_sum = 0, raise_sum = 0;
  bool ahead = false;
  Vec speed_from, moved_from, back_from;
  int troubles = 0, no_way = 0;
  double no_route_since = 0, drive_report_at = 0;
  bfbc2::bot_navigation::DriveProgress drive;
  std::optional<float> failed_tank_exit;
  struct TankTurn {
    enum Phase { kOff, kBack, kPivot, kPullOut, kAlign } phase = kOff;
    Vec from;
    float heading = 0;
    double until = 0, check = 0;
    bool escaping = false;
  } tank;
  uint32_t target = 0;                // a player or a vehicle
  Vec target_at, target_speed;
  double target_seen = -100;
  // In a helicopter
  enum Air { kUp, kCruise, kCircle, kLand, kGround, kDown } air = kUp;
  double air_at = 0, circle_until = 0, break_until = 0, closer_at = 0, low_since = 0, flown_at = 0;
  float rise = 0, pitch_rate = 0, roll_rate = 0, turn_rate = 0, was_pitch = 0, was_roll = 0, was_heading = 0, lift = 0, orbit = 0, break_heading = 0, closest = 0;
  Vec flown, land, flies_to;
  bool can_land = false;
  // At the helm of a boat
  double water_look = 0, aground = 0;
  float water_heading = 0, water_ahead = 0;
  bool ashore = false;
  // Its points
  double rank_look = 0;
};
std::array<Bot, kMost> g_bots;
std::array<Who, kMost> g_who;
std::array<uint32_t, kMost> g_ours{};  // their players, for the game's functions below
double g_now = 0, g_next_new = 0;
int g_people = 0;
float g_dt = 1.f / 30;
std::minstd_rand g_random{std::random_device{}()};

float Random(float low, float high) { return std::uniform_real_distribution<float>(low, high)(g_random); }
bool Chance(float of) { return Random(0, 1) < of; }
template <class List>
const auto& AnyOf(const List& list) { return list[g_random() % std::size(list)]; }

bool Ours(uint32_t player) {
  const auto* bridge = bfbc2::GameUiBridge();
  return player && bridge && bridge->hosting.on.load(std::memory_order_relaxed) && std::ranges::find(g_ours, player) != g_ours.end();
}
int IndexOf(const Bot& bot) { return int(&bot - g_bots.data()); }
uint32_t InputOf(const Bot& bot) { return Block() + kRoom * uint32_t(IndexOf(bot)); }
uint32_t StateOf(const Bot& bot) { return InputOf(bot) + 0x150; }

// A string of the engine's in the room for calls.
uint32_t String(std::string_view text) {
  const uint32_t string = Calls() + 0x100, begin = string + 0x10;
  for (uint32_t at = 0; at <= text.size(); ++at) StoreByte(begin + at, at < text.size() ? uint8_t(text[at]) : 0);
  Store(string, begin);
  Store(string + 4, begin + uint32_t(text.size()));
  Store(string + 8, begin + uint32_t(text.size()) + 1);
  return string;
}

struct Skill {
  float miss, react, turn;  // degrees, seconds, radians a second
};
int Level() {
  const auto* bridge = bfbc2::GameUiBridge();
  return std::clamp(bridge ? bridge->hosting.bot_skill.load(std::memory_order_relaxed) : 1, 0, 3);
}
const Skill& TheSkill() {
  constexpr static Skill kSkills[] = {{3.4f, 1.0f, 4.0f}, {1.9f, 0.6f, 5.5f}, {1.0f, 0.35f, 7.5f}, {0.5f, 0.2f, 10.0f}};
  return kSkills[Level()];
}

// sub_82C67078: where a thing of the match is; its axes, 16 bytes each, and its place.
uint32_t Matrix(uint32_t entity) {
  const uint32_t at = Word(entity + 0x28);
  return Half(entity + 0x26) & 0x100 ? at + Byte(at + 0xE) * 0x50 + 0x10 : at;
}
Vec Place(uint32_t entity) {
  const uint32_t at = Matrix(entity);
  return {Real(at + 0x30), Real(at + 0x34), Real(at + 0x38)};
}
bool Active(uint32_t entity) { return Half(entity + 0x26) & 0x1000; }
bool Good(const Vec& v) { return std::isfinite(v.x + v.y + v.z) && std::abs(v.x) < 20000 && std::abs(v.y) < 20000 && std::abs(v.z) < 20000; }

// What a soldier can do, by the game's own file (Objects/Soldiers/Common/DefaultSoldierPhysics): MaxAscendAngle 45,
// StepHeight 0.3, JumpHeight 0.95, and a jump within 2 s of the last one is worth a third of that (JumpPenaltyTime).
constexpr float kFlatEnough = 0.72f;  // the least of a normal's height that he can walk up
constexpr float kShinHeight = .32f;  // just above StepHeight
constexpr double kNextJump = 2.1;

// What can be armed and defused. The game keeps no list of these: only of the classes that say so (their virtual function
// at +0x3C, asked by sub_831FCF58), and the flags and vehicles do, GameInteractionEntity does not. Without them the bots
// took the two bases of a Rush for flags, went to stand there and did nothing else (log 146). So they are noted here as
// they come into a world and leave it (sub_831FC1C8 and sub_831F7150: world r3, thing r4, class r8).
constexpr uint32_t kInteractionFunctions = 0x82A1C558;
constexpr uint32_t kLadderFunctions = 0x82A1F948;  // ServerLadderEntity
std::mutex g_interactions_lock;
std::unordered_map<uint32_t, uint32_t> g_ladders;       // as below
std::unordered_map<uint32_t, uint32_t> g_interactions;  // the world that each is in

void NoteInteraction(uint32_t world, uint32_t thing, uint32_t type, bool comes) {
  const bool ladder = Word(thing) == kLadderFunctions;
  if (type != kInteractionClass && !ladder) return;
  auto& things = ladder ? g_ladders : g_interactions;
  std::lock_guard lock(g_interactions_lock);
  if (comes) things[thing] = world;
  else if (const auto it = things.find(thing); it != things.end() && it->second == world) things.erase(it);
}

// All things of a class, as sub_831F1820 and sub_831EF250 walk them.
std::vector<uint32_t> All(uint32_t type) {
  std::vector<uint32_t> out;
  if (type == kInteractionClass) {
    const uint32_t world = Word(Word(g_match.context + 4) + 4);
    std::lock_guard lock(g_interactions_lock);
    for (const auto& [thing, in] : g_interactions)
      if (in == world && Word(thing) == kInteractionFunctions) out.push_back(thing);
    std::ranges::sort(out);
    return out;
  }
  const uint32_t lists = Word(Word(Word(g_match.context + 4) + 4) + 0x30A4);
  if (!lists) return out;
  const uint32_t list = lists + 16 * (Word(type + 0x1C) >> 16), begin = Word(list), end = Word(list + 4);
  if (!begin || end < begin || end - begin > 4 * 1024) return out;
  for (uint32_t at = begin; at < end; at += 4) {
    if (const uint32_t entity = Word(at)) out.push_back(entity);
  }
  return out;
}

// ---- Rays. What they leave out: 2 what a bullet goes through, 8 the soldiers, 0x10 their bodies.

bool Ray(const Vec& from, const Vec& to, uint32_t without, Vec* hit = nullptr, Vec* normal = nullptr, uint32_t not_this = 0, uint32_t nor_this = 0) {
  const uint32_t room = Calls();
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || !g_match.rays) return false;
  auto span = memory->GetWritableSpan(room, 0x80);
  if (!span) return false;
  uint32_t words[32]{};
  const float reals[8] = {from.x, from.y, from.z, 0, to.x, to.y, to.z, 0};
  for (int i = 0; i < 8; ++i) words[i] = __builtin_bswap32(std::bit_cast<uint32_t>(reals[i]));
  words[8 + 9] = words[8 + 10] = 0xFFFFFFFFu;  // the hit is at 0x20
  words[24] = __builtin_bswap32(not_this);
  words[25] = __builtin_bswap32(nor_this);
  std::memcpy(span->data(), words, sizeof(words));
  constexpr uint32_t kName = 0x82A0CD64;  // "SSE/isEntityOccluded", for the game's own measuring
  if (!(Call(&sub_82CDE460, {g_match.rays, kName, 1, room, room + 0x10, room + 0x20, without, not_this ? room + 0x60 : 0}) & 0xFF)) return false;
  if (hit) *hit = {Real(room + 0x20), Real(room + 0x24), Real(room + 0x28)};
  if (normal) *normal = {Real(room + 0x30), Real(room + 0x34), Real(room + 0x38)};
  return true;
}

Vec g_ray_from, g_ray_to, g_ray_hit, g_ray_normal;

int MapRay(const float* from, const float* to, float* hit, float* normal) {
  Vec h, n;
  g_ray_from = {from[0], from[1], from[2]};
  g_ray_to = {to[0], to[1], to[2]};
  if (!Ray(g_ray_from, g_ray_to, 0x18, &h, &n) || !Good(h)) return 0;
  g_ray_hit = h;
  g_ray_normal = n;
  if (hit) hit[0] = h.x, hit[1] = h.y, hit[2] = h.z;
  if (normal) normal[0] = n.x, normal[1] = n.y, normal[2] = n.z;
  return 1;
}

int DriveRay(const float* from, const float* to, float*, float*) {
  const int driver = nav_active_path_owner() - 64;
  const uint32_t hull = driver >= 0 && driver < kMost ? g_bots[size_t(driver)].vehicle : 0;
  return Ray({from[0], from[1], from[2]}, {to[0], to[1], to[2]}, 0x18, nullptr, nullptr, hull);
}

// Measure perpendicular to the face. A side offset used to count as
// thickness, and nine reverse probes ran for every wall and vehicle path.
bool ThinSheet(const Vec& hit, const Vec& normal, uint32_t ignore) {
  if (!Good(normal) || std::abs(normal.y) > .35f) return false;
  const Vec behind{hit.x - .38f * normal.x, hit.y, hit.z - .38f * normal.z};
  const Vec front{hit.x + .06f * normal.x, hit.y, hit.z + .06f * normal.z};
  Vec back, n;
  if (!Ray(behind, front, 0x18, &back, &n, ignore) || !Good(back) || !Good(n)) return false;
  return Flat(hit, back) < .115f && n.x * normal.x + n.z * normal.z < -.75f;
}

// A bullet that meets the same face stops near the movement hit. A hit a
// few centimetres away is still that wall: the old 8 cm test called those
// walls fences, and every bot stopped to shoot them.
bool BulletPasses(const Vec& from, const Vec& to, const Vec& hit, uint32_t ignore = 0) {
  Vec bullet;
  if (!Ray(from, to, 0x1A, &bullet, nullptr, ignore) || !Good(bullet)) return true;
  return Flat(from, bullet) > Flat(from, hit) + 0.28f;
}
bool NearRide(const Vec& hit, uint32_t ignore = 0) {
  return std::ranges::any_of(g_match.rides, [&](const Ride& ride) {
    return ride.entity != ignore && ride.health > 0 && Flat(ride.at, hit) < 3.6f && std::abs(ride.at.y - hit.y) < 3.2f;
  });
}
// The survey records possible crossings, not permission to fire. Even
// thin, bullet-stopping walls can be marked as fences.
int MapRayHit() {
  Vec h;
  if (std::abs(g_ray_from.y - g_ray_to.y) > Flat(g_ray_from, g_ray_to))
    return !Ray(g_ray_from, g_ray_to, 0x1A, &h) || Far(h, g_ray_hit) > 0.05f ? NAV_HIT_WATER : 0;
  if (!Good(g_ray_normal) || std::abs(g_ray_normal.y) > .35f) return 0;
  return ThinSheet(g_ray_hit, g_ray_normal, 0) || BulletPasses(g_ray_from, g_ray_to, g_ray_hit)
      ? NAV_HIT_FENCE : 0;
}

// ---- Ladders

std::vector<uint32_t> WorldLadders() {
  std::vector<uint32_t> things;
  {
    const uint32_t world = Word(Word(g_match.context + 4) + 4);
    std::lock_guard lock(g_interactions_lock);
    for (const auto& [thing, in] : g_ladders)
      if (in == world && Word(thing) == kLadderFunctions) things.push_back(thing);
  }
  return things;
}

bool ReadLadder(uint32_t thing, Ladder& one, const Vec& where, float far) {
  if (Word(thing) != kLadderFunctions) return false;
  const uint32_t at = Matrix(thing);
  one = {Place(thing), Real(at + 0x20), Real(at + 0x28)};
  const float length = std::hypot(one.x, one.z);
  if (!at || !Good(one.at) || Flat(one.at, where) > far || !(length > 0.9f && length < 1.1f) || Real(at + 0x14) < 0.95f) return false;
  one.entity = thing;
  one.x /= length, one.z /= length;
  // sub_82E08648: its box, low and high.
  const uint32_t box = Calls() + 0x400;
  Call(&sub_82E08648, {thing, box});
  const float height = Real(box + 0x14) - Real(box + 4);
  if (!(height > 1.5f && height < 60)) return false;
  one.top = one.at.y + height;
  return true;
}

std::vector<Ladder> LaddersAround(const Vec& where, float far) {
  std::vector<Ladder> out;
  for (const uint32_t thing : WorldLadders()) {
    Ladder one;
    if (ReadLadder(thing, one, where, far)) out.push_back(one);
  }
  return out;
}

// ---- The walking map: made once for a map with the game's own rays, kept in Games\bfbc2\walking.

// Learning is separate from the collision survey. Node numbers include the
// floor. No remembered passage grants permission to cross an absent edge.
struct RouteSample {
  uint32_t node;
  int16_t foot, drive;
};
struct GridKey {
  uint32_t version;
  int w, h;
  float x, z, cell;
  char level[32];
};
struct Walking {
  NavGrid* grid = nullptr;
  struct Passage { Crossing route; int link = -1; bool tried = false; };
  std::vector<Passage> passages;
  std::vector<uint32_t> survey;
  int ladder_logs = 0;
  int exit_logs = 0, fence_logs = 0, traffic_logs = 0, roof_logs = 0, vault_logs = 0;
  int parapet_logs = 0, parapet_rejections = 0, drive_logs = 0, tank_logs = 0, route_logs = 0, course_logs = 0;
  int ladder_count = 0;
  std::array<int, 3> last_survey{-1, -1, -1};
  bool survey_changed = false;
  double survey_at = 0;
  bool ready = false, failed = false, stairs = false, dirty = false;
  unsigned char* drive = nullptr;
  bool slopes = false;                // every link that climbs was looked at
  int slope_cursor = 0, slope_removed = 0;
  double began = 0, said = 0, learn_at = 0, save_at = 0, scan_at = 0;
  std::vector<unsigned char> trails, trouble, base_drive;
  std::unordered_map<uint32_t, RouteSample> memory;
  std::set<std::pair<int, int>> failed_fences;
  std::vector<Vec> failed_panels;
  struct Exit { Vec origin, target; std::vector<Vec> path; std::optional<WallFace> wall; };
  std::vector<Exit> exits;
  struct Track {
    Vec at;
    uint32_t body, vehicle;
    double time;
    Vec before;
    bool pending = false;
  };
  std::unordered_map<uint32_t, Track> tracks;
  struct Observation { Vec at; bool drive; int strength; };
  std::vector<Observation> pending;
  size_t replay = 0;
  std::string file;
  std::ofstream checkpoint;
  size_t written = 0;
} g_walk;

int AllowFence(int from, int to) {
  return g_match.destruction && !g_walk.failed_fences.contains(std::minmax(from, to));
}

// One measurement per step, even during the initial navigation build. Keep
// usable local escapes when the grid has no node on a narrow landing.
void KeepLadders() {
  auto& w = g_walk;
  if (w.survey.empty() && g_now >= w.survey_at) {
    w.survey_at = g_now + 6;
    w.survey = WorldLadders();
    w.ladder_count = int(w.survey.size());
    w.survey_changed = true;
    std::erase_if(w.passages, [&](const Walking::Passage& p) {
      const auto found = std::ranges::find(w.survey, p.route.ladder.entity);
      if (found == w.survey.end()) {
        nav_disable_link(p.link);
        return true;
      }
      w.survey.erase(found);
      return false;
    });
  }
  if (!w.survey.empty()) {
    Crossing c;
    const uint32_t thing = w.survey.back();
    w.survey.pop_back();
    const auto floor = [](Vec& p, float above, float below) {
      Vec hit, normal;
      if (!Ray({p.x, p.y + above, p.z}, {p.x, p.y - below, p.z}, 0x18, &hit, &normal) ||
          !Good(hit) || normal.y < kFlatEnough ||
          Ray({hit.x, hit.y + 0.2f, hit.z}, {hit.x, hit.y + 1.8f, hit.z}, 0x18)) return false;
      p = hit;
      return true;
    };
    if (ReadLadder(thing, c.ladder, {}, 30000) && c.Measure(floor)) w.passages.push_back({c});
  }
  if (!w.survey_changed) return;
  if (w.ready) {
    for (auto& passage : w.passages) {
      if (passage.tried) continue;
      passage.tried = true;
      passage.link = passage.route.Connect(w.grid);
      return;
    }
  }
  if (!w.survey.empty()) return;
  w.survey_changed = !w.ready;
  const int links = w.ready ? int(std::ranges::count_if(w.passages, [](const auto& p) { return p.link >= 0; })) : -1;
  const std::array<int, 3> counts{w.ladder_count, int(w.passages.size()), links};
  if (counts != w.last_survey) {
    w.last_survey = counts;
    REXLOG_INFO("[Bots] {} ladders, {} with clear landings, walking map links: {}",
                w.ladder_count, w.passages.size(), w.ready ? std::to_string(links) : "pending");
  }
}

GridKey KeyFor(const NavGrid& grid) {
  GridKey key{1, grid.w, grid.h, grid.x0, grid.z0, grid.cell, {}};
  std::memcpy(key.level, grid.level, sizeof(key.level));
  return key;
}

bool SameGrid(std::istream& file, const NavGrid& grid) {
  GridKey stored{}, current = KeyFor(grid);
  return file.read(reinterpret_cast<char*>(&stored), sizeof(stored)) &&
         std::memcmp(&stored, &current, sizeof(current)) == 0;
}

bool CommitFile(std::ofstream& out, const std::string& path) {
  out.close();
  std::error_code error;
  if (out) std::filesystem::rename(path + ".tmp", path, error);
  if (out && !error) return true;
  REXLOG_WARN("[Bots] could not save {}", path);
  return false;
}

// Incomplete surveys never appear as finished .nav files. Freeze the builder
// while writing a consistent snapshot, in small slices on the server thread.
bool SaveScan(bool finish) {
  auto& w = g_walk;
  if (!w.grid || w.ready || w.file.empty() || !w.grid->raysCast) return false;
  if (!finish && !w.checkpoint.is_open() && g_now < w.scan_at) return false;
  const auto& grid = *w.grid;
  const auto path = w.file + ".scan";
  auto& out = w.checkpoint;
  if (!out.is_open()) {
    w.scan_at = g_now + 40;
    out.open(path + ".tmp", std::ios::binary | std::ios::trunc);
    if (!out) return false;
    const auto key = KeyFor(grid);
    out.write(reinterpret_cast<const char*>(&key), sizeof(key));
    const int state[] = {grid.phase, grid.cursor};
    out.write(reinterpret_cast<const char*>(state), sizeof(state));
    w.written = 0;
  }
  const size_t n = size_t(grid.w) * grid.h * NAV_LAYERS;
  const void* arrays[] = {grid.height, grid.flags, grid.edges, grid.fences};
  size_t offset = 0;
  for (int i = 0; i < 4; ++i) {
    const size_t end = offset + (i == 0 ? 4 * n : n);
    if (w.written < end) {
      const size_t count = std::min<size_t>(end - w.written, finish ? end : 256 * 1024);
      out.write(static_cast<const char*>(arrays[i]) + (w.written - offset), count);
      w.written += count;
      if (!finish && w.written < end) return true;
    }
    offset = end;
  }
  // Save observations from the first visits too, before the grid is usable.
  const auto count = uint32_t(w.pending.size());
  out.write(reinterpret_cast<const char*>(&count), sizeof(count));
  for (const auto& p : w.pending) {
    const int values[] = {int(p.drive), p.strength};
    out.write(reinterpret_cast<const char*>(&p.at), sizeof(p.at));
    out.write(reinterpret_cast<const char*>(values), sizeof(values));
  }
  CommitFile(out, path);
  return true;
}

void ResumeScan(NavGrid& grid, const std::string& path) {
  std::ifstream in(path + ".scan", std::ios::binary);
  int state[2]{};
  const size_t n = size_t(grid.w) * grid.h * NAV_LAYERS;
  if (!SameGrid(in, grid) || !in.read(reinterpret_cast<char*>(state), sizeof(state)) ||
      (state[0] != 0 && state[0] != 1) || state[1] < 0 ||
      state[1] >= grid.w * grid.h * (state[0] ? 4 : 1)) return;
  // Never let a truncated snapshot partially populate the new grid.
  std::vector<char> bytes(7 * n);
  uint32_t count = 0;
  if (!in.read(bytes.data(), bytes.size()) ||
      !in.read(reinterpret_cast<char*>(&count), sizeof(count)) || count > 16384) return;
  std::vector<Walking::Observation> pending;
  for (uint32_t i = 0; i < count; ++i) {
    Vec at;
    int values[2]{};
    if (!in.read(reinterpret_cast<char*>(&at), sizeof(at)) || !Good(at) ||
        !in.read(reinterpret_cast<char*>(values), sizeof(values)) ||
        (values[1] != 3 && values[1] != 1 && values[1] != -2)) return;
    pending.push_back({at, values[0] != 0, values[1]});
  }
  for (size_t i = 0; i < n; ++i) {
    float height;
    std::memcpy(&height, bytes.data() + 4 * i, sizeof(height));
    if (!std::isfinite(height)) return;
  }
  std::memcpy(grid.height, bytes.data(), 4 * n);
  std::memcpy(grid.flags, bytes.data() + 4 * n, n);
  std::memcpy(grid.edges, bytes.data() + 5 * n, n);
  std::memcpy(grid.fences, bytes.data() + 6 * n, n);
  g_walk.pending = std::move(pending);
  grid.phase = state[0];
  grid.cursor = state[1];
  REXLOG_INFO("[Bots] resumed {} survey, phase {} at {}", grid.level, grid.phase, grid.cursor);
}

void ApplyRoute(const RouteSample& sample) {
  auto& w = g_walk;
  const auto i = sample.node;
  w.trails[i] = sample.foot >= 5 ? 1 : sample.foot >= 2 ? 2 : 0;
  w.trouble[i] = sample.foot <= -3 ? static_cast<unsigned char>(-sample.foot * 16) : 0;
  if (w.drive) w.drive[i] = bfbc2::bot_navigation::DriveClass(w.base_drive[i], sample.drive);
}

constexpr uint32_t kMaxRoutes = 65536;

void LoadRoutes() {
  auto& w = g_walk;
  const auto& grid = *w.grid;
  const size_t n = size_t(grid.w) * grid.h * NAV_LAYERS;
  w.trails.resize(n);
  w.trouble.resize(n);
  if (w.drive) w.base_drive.assign(w.drive, w.drive + n);
  nav_set_danger(w.grid, w.trouble.data());
  w.save_at = g_now + 15;
  if (w.file.empty()) return;
  std::ifstream in(w.file + ".routes", std::ios::binary);
  uint32_t count = 0;
  if (!SameGrid(in, grid) || !in.read(reinterpret_cast<char*>(&count), sizeof(count)) || count > kMaxRoutes) return;
  std::vector<RouteSample> rows(count);
  if (count && !in.read(reinterpret_cast<char*>(rows.data()), count * sizeof(RouteSample))) return;
  for (auto row : rows) {
    if (row.node >= n || !(grid.flags[row.node] & NAV_WALKABLE) ||
        std::abs(row.foot) > 8 || std::abs(row.drive) > 8) continue;
    // Old failures fade. Passing through a formerly blocked spot also clears it.
    if (row.foot < 0) ++row.foot, w.dirty = true;
    if (row.drive < 0) ++row.drive, w.dirty = true;
    if (!row.foot && !row.drive) continue;
    w.memory[row.node] = row;
    ApplyRoute(row);
  }
  if (!w.memory.empty()) nav_set_road_mask(w.grid, w.trails.data());
  REXLOG_INFO("[Bots] {} loaded {} learned route points", grid.level, w.memory.size());
}

void SaveRoutes() {
  auto& w = g_walk;
  if (!w.dirty || w.file.empty() || !w.stairs) return;
  const auto path = w.file + ".routes";
  std::ofstream out(path + ".tmp", std::ios::binary | std::ios::trunc);
  const auto key = KeyFor(*w.grid);
  const auto count = uint32_t(w.memory.size());
  out.write(reinterpret_cast<const char*>(&key), sizeof(key));
  out.write(reinterpret_cast<const char*>(&count), sizeof(count));
  for (const auto& item : w.memory)
    out.write(reinterpret_cast<const char*>(&item.second), sizeof(RouteSample));
  if (CommitFile(out, path)) {
    w.dirty = false;
    REXLOG_INFO("[Bots] {} saved {} learned route points", w.grid->level, count);
  }
}

void FlushWalking() {
  SaveScan(true);
  SaveRoutes();
}

void ForgetApproaches();
void ForgetWalking() {
  FlushWalking();
  nav_cancel_paths();
  nav_clear_links();
  for (Bot& bot : g_bots) {
    bot.approach = bot.entry = -1;
    bot.recovery = {};
    bot.travel = {};
    bot.redeploy_from.reset();
    bot.roof = {};
    bot.vault = {};
    bot.parapet = {};
    bot.trail = {};
    bot.fence = {};
    bot.fence_again = 0;
    bot.climb = {};
    bot.ladder_link = bot.ladder_exit = -1;
    bot.ladder_retry = bot.ladder_probe = bot.edge_until = 0;
  }
  nav_set_road_mask(nullptr, nullptr);
  nav_set_danger(nullptr, nullptr);
  nav_set_fence_filter(nullptr);
  if (g_walk.drive) nav_mask_free(g_walk.drive);
  if (g_walk.grid) nav_free(g_walk.grid);
  g_walk = Walking{};
  ForgetApproaches();
}

void Bounds(Vec& low, Vec& high) {
  constexpr float kMax = std::numeric_limits<float>::max();
  low = {kMax, kMax, kMax};
  high = {-kMax, -kMax, -kMax};
  const auto with = [&](const Vec& v) {
    if (!Good(v) || (v.x == 0 && v.z == 0)) return;
    low = {std::min(low.x, v.x), std::min(low.y, v.y), std::min(low.z, v.z)};
    high = {std::max(high.x, v.x), std::max(high.y, v.y), std::max(high.z, v.z)};
  };
  const uint32_t begin = Word(g_match.spawns + 4), end = Word(g_match.spawns + 8);
  if (begin && end > begin && end - begin <= 4 * 1024) {
    for (uint32_t at = begin; at < end; at += 4) {
      if (const uint32_t spawn = Word(at)) with(Place(spawn));
    }
  }
  for (const uint32_t entity : All(kFlagClass)) with(Place(entity));
  for (const uint32_t entity : All(kInteractionClass)) {
    if (const uint32_t kind = Word(Word(entity + 0xC) + 0xAC); kind == 2 || kind == 3) with(Place(entity));
  }
}

const Ride* RideOf(uint32_t vehicle);

int RouteNode(const Vec& at, bool vehicle) {
  const auto& w = g_walk;
  if (!w.stairs) return -1;
  const auto* grid = w.grid;
  const int cell = nav_cell_index(grid, at.x, at.z);
  if (cell < 0) return -1;
  int nearest = -1;
  float best = vehicle ? 2.5f : 1.35f;
  for (int i = cell * NAV_LAYERS; i < (cell + 1) * NAV_LAYERS; ++i) {
    if (!(grid->flags[i] & NAV_WALKABLE) || (grid->flags[i] & NAV_WATER)) continue;
    if (vehicle && (!w.drive || !w.base_drive[i])) continue;
    const float dy = std::abs(grid->height[i] - at.y);
    if (dy < best) nearest = i, best = dy;
  }
  return nearest;
}

int FootScore(const Vec& at) {
  const int node = RouteNode(at, false);
  if (node < 0) return 0;
  const auto it = g_walk.memory.find(uint32_t(node));
  return it == g_walk.memory.end() ? 0 : it->second.foot;
}

float WalkingCost(const Vec& at) {
  return 1.f - .05f * float(FootScore(at));
}

// Favor the side of a wall that led to successful detours on previous visits.
// Only a preference: the live clearance and floor probes still have to pass.
float DetourValue(const Vec& at, float angle) {
  float score = 0;
  for (float distance : {2.5f, 5.f, 7.5f}) {
    score += float(FootScore({at.x + distance * std::sin(angle), at.y, at.z + distance * std::cos(angle)})) * .08f;
  }
  return score;
}

void ObserveRoute(const Vec& at, bool vehicle, int amount) {
  auto& w = g_walk;
  if (!w.stairs) {
    if (w.pending.size() < 16384) w.pending.push_back({at, vehicle, amount});
    return;
  }
  const int nearest = RouteNode(at, vehicle);
  if (nearest < 0) return;
  const auto node = uint32_t(nearest);
  if (w.memory.size() >= kMaxRoutes && !w.memory.contains(node)) return;
  auto& row = w.memory[node];
  row.node = node;
  auto& score = vehicle ? row.drive : row.foot;
  // Human routes carry more weight. Bot traffic alone should not make
  // everyone use the same path. Confirmed progress cancels old warnings.
  const int next = bfbc2::bot_navigation::RouteScore(score, amount);
  if (score == next) return;
  score = int16_t(next);
  w.dirty = true;
  ApplyRoute(row);
  if (!vehicle) nav_set_road_mask(w.grid, w.trails.data());
}

void LearnPassages() {
  auto& w = g_walk;
  if (w.stairs && !w.pending.empty()) {
    for (int i = 0; i < 128 && w.replay < w.pending.size(); ++i) {
      const auto& sample = w.pending[w.replay++];
      ObserveRoute(sample.at, sample.drive, sample.strength);
    }
    if (w.replay == w.pending.size()) w.pending.clear();
  }
  if (g_now < w.learn_at) return;
  w.learn_at = g_now + 0.35;
  for (const auto& one : g_match.all) {
    const bool driver = one.vehicle != 0;
    if (!one.soldier || (!one.person && !one.ours) || (driver && one.seat != 0)) {
      w.tracks.erase(one.player);
      continue;
    }
    if (driver) {
      const auto* ride = RideOf(one.vehicle);
      if (!ride || (ride->kind != Ride::kTank && ride->kind != Ride::kCar) ||
          ride->moves.x * ride->front.x + ride->moves.z * ride->front.z < 1) {
        w.tracks.erase(one.player);
        continue;
      }
    }
    auto& track = w.tracks[one.player];
    const auto prev = track;
    track = {one.at, one.soldier, one.vehicle, g_now, {}, false};
    if (prev.body != one.soldier || prev.vehicle != one.vehicle || g_now - prev.time > 0.75) continue;
    const float distance = Flat(prev.at, one.at);
    if (distance < (driver ? 2.f : 1.f) || distance > (driver ? 14.f : 4.f) ||
        std::abs(prev.at.y - one.at.y) > (driver ? 2.5f : 1.25f)) continue;
    if (one.ours) {
      const auto bot = std::ranges::find(g_bots, one.player, &Bot::player);
      if (bot == g_bots.end() || !bot->has_goal || bot->stuck || bot->recovery.active ||
          (driver ? bot->tank.phase != Bot::TankTurn::kOff || g_now < bot->recover_at || bot->ahead || bot->yielding_to ||
                    bot->drive.attempts || g_now < bot->detour_until :
                    bot->roof.jumped || g_now < bot->roof.until || g_now < bot->escape_until || g_now < bot->trail.until ||
                    Flat(one.at, bot->leg) >= Flat(prev.at, bot->leg) - .4f)) continue;
    }
    track.before = prev.at;
    track.pending = nav_cell_index(w.grid, prev.at.x, prev.at.z) != nav_cell_index(w.grid, one.at.x, one.at.z);
    if (!prev.pending || !bfbc2::bot_navigation::PassedThrough(prev.before, prev.at, one.at)) continue;
    // Fast vehicles can pass several cells between samples. Don't bridge
    // corners by drawing a line between non-consecutive observations.
    const int steps = driver ? std::max(1, int(std::ceil(Flat(prev.before, prev.at) / w.grid->cell))) : 1;
    int last = -1;
    for (int i = 0; i < steps; ++i) {
      const float t = float(i) / float(steps);
      const Vec p{prev.before.x + t * (prev.at.x - prev.before.x), prev.before.y + t * (prev.at.y - prev.before.y),
                  prev.before.z + t * (prev.at.z - prev.before.z)};
      const int cell = nav_cell_index(w.grid, p.x, p.z);
      if (cell >= 0 && cell != last) ObserveRoute(p, driver, one.person ? 3 : 1);
      last = cell;
    }
  }
  if (w.stairs && g_now >= w.save_at) {
    w.save_at = g_now + 30;
    SaveRoutes();
  }
}

void KeepWalking() {
  if (g_walk.failed) return;
  const auto* bridge = bfbc2::GameUiBridge();
  if (!g_walk.grid) {
    if (!g_walk.began) g_walk.began = g_now;
    if (g_now - g_walk.began < 4) return;  // until everything of the level is there
    Vec low, high;
    Bounds(low, high);
    if (low.x > high.x) return;
    char map[24]{};
    const auto& hosting = bridge->hosting;
    if (hosting.map >= 0 && hosting.map < hosting.map_count && hosting.map < int(std::size(hosting.maps))) std::snprintf(map, sizeof(map), "%s", hosting.maps[hosting.map]);
    if (*map && *hosting.folder) {
      const std::filesystem::path folder = std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(hosting.folder))) / "walking";
      std::error_code error;
      std::filesystem::create_directories(folder, error);
      try {
        std::string name = map;
        // A pack's map can be another one after the pack is installed anew: what was learnt on the old one does not
        // fit it.
        if (const uint32_t mark = hosting.marks[hosting.map]) name += "-" + std::to_string(mark);
        g_walk.file = (folder / (name + "-fence6.nav")).string();  // as fopen takes it
      } catch (const std::exception&) {
        g_walk.file.clear();
      }
    }
    nav_set_hit_classifier(&MapRayHit);
    nav_set_fence_filter(&AllowFence);
    nav_set_probe_range(high.y + 120, low.y - 60);
    constexpr float kAround = 80;
    if (!g_walk.file.empty()) g_walk.grid = nav_load(g_walk.file.c_str());
    if (g_walk.grid && nav_covers(g_walk.grid, low.x, low.z, 4) && nav_covers(g_walk.grid, high.x, high.z, 4)) {
      g_walk.ready = true;
      REXLOG_INFO("[Bots] the walking map of {} is there ({}x{})", map, g_walk.grid->w, g_walk.grid->h);
      return;
    }
    if (g_walk.grid) nav_free(g_walk.grid);
    float cell = 2.5f;
    const float x0 = low.x - kAround, z0 = low.z - kAround, x1 = high.x + kAround, z1 = high.z + kAround;
    while ((x1 - x0) * (z1 - z0) / (cell * cell) > 400000.f) cell += 0.5f;
    g_walk.grid = nav_create(*map ? map : "map", x0, z0, x1, z1, cell);
    if (!g_walk.grid) {
      g_walk.failed = true;
      REXLOG_INFO("[Bots] no walking map for {}: {:.0f} x {:.0f} m", map, x1 - x0, z1 - z0);
      return;
    }
    g_walk.scan_at = g_now + 20;
    if (!g_walk.file.empty()) ResumeScan(*g_walk.grid, g_walk.file);
    REXLOG_INFO("[Bots] makes the walking map of {}: {:.0f} x {:.0f} m, {}x{}", map, x1 - x0, z1 - z0, g_walk.grid->w, g_walk.grid->h);
    return;
  }
  static const bool server = bfbc2::ReadSetting<bool>("bfbc2.server", false);
  LearnPassages();
  if (!g_walk.ready) {
    if (SaveScan(false)) return;
    // Next to a game that is played there is less time for it.
    if (nav_build_step(g_walk.grid, &MapRay, server ? 24000 : 8000, server ? 3 : 1.2)) {
      g_walk.ready = true;
      bool kept = false;
      if (!g_walk.file.empty() && nav_save(g_walk.grid, (g_walk.file + ".tmp").c_str())) {
        std::error_code error;
        std::filesystem::rename(g_walk.file + ".tmp", g_walk.file, error);
        kept = !error;
        if (kept) std::filesystem::remove(g_walk.file + ".scan", error);
      }
      REXLOG_INFO("[Bots] the walking map is made: {} rays, {:.0f} s; {}", g_walk.grid->raysCast, g_walk.grid->buildMs / 1000, kept ? "kept" : "not kept");
    } else if (g_now - g_walk.said > 20) {
      g_walk.said = g_now;
      REXLOG_INFO("[Bots] the walking map: {} rays so far", g_walk.grid->raysCast);
    }
    return;
  }
  if (!g_walk.stairs) {
    int removed = 0;
    if (nav_fix_stairs_step(g_walk.grid, &MapRay, server ? 700 : 160, &removed)) {
      g_walk.stairs = true;
      int open = 0;
      g_walk.drive = nav_drive_mask(g_walk.grid, &open);
      LoadRoutes();
      REXLOG_INFO("[Bots] vehicles get along on {} places of the map", open);
    }
  }
  if (g_walk.stairs && !g_walk.slopes &&
      nav_fix_slopes_step(g_walk.grid, &MapRay, server ? 40 : 12, &g_walk.slope_cursor, &g_walk.slope_removed)) {
    g_walk.slopes = true;
    REXLOG_INFO("[Bots] {} ways up of the walking map are too steep for a soldier", g_walk.slope_removed);
  }
  nav_unblock_expired(g_walk.grid, 0);
  const double budget = server ? 2.5 : 1.2;
  nav_process_paths_balanced(budget);
}

// ---- The last metres to a charge or flag

// The walking map has a place every two or three metres: enough for streets, not for the stairs of a house. A station on
// an upper floor was no more than a place above their heads to the bots; they went to stand below it (Sharqi Peninsula,
// 29 December 2026). So the surroundings of each station are looked at closely, from the station outwards: every 60 cm
// where a soldier could come from, over steps and ramps, through doors, with room for his head and shoulders. Each of
// these places knows the next one on the shortest way to the objective, so all bots have the way from all sides at once.
bool ObjectiveInReach(const Vec& at, const Vec& goal, bool flag) {
  const Vec hand{at.x, at.y + 1.1f, at.z}, target{goal.x, goal.y + .7f, goal.z};
  Vec hit;
  return !Ray(hand, target, 0x18, &hit) ||
         (Good(hit) && Far(hit, target) <= std::min(flag ? .3f : .75f, .55f * Far(hand, target)));
}

bool BodyClear(const Vec& from, const Vec& to);

struct Approach {
  static constexpr float kCell = 0.6f, kFar = 21;
  using Node = bfbc2::bot_navigation::ApproachNode;
  struct Open {
    float cost;
    int from;           // a node, -1 the station itself
    int x, z;
    float y;
    bool jump;
    bool steep = false;
    int climb = -1;
    bool operator<(const Open& other) const { return cost > other.cost; }
  };
  Vec goal;
  double used = 0, began = 0, again = 0;
  bool flag = false, ready = false, told = false;
  int trouble = 0;
  std::vector<Node> nodes;
  std::unordered_map<uint64_t, std::vector<int>> cells;
  std::vector<int> rim;  // where one comes to it from the rest of the map
  std::vector<Ladder> ladders;
  std::vector<bool> steep;  // of each node: nobody walks up from there or to there
  std::unordered_map<uint64_t, std::vector<std::pair<float, float>>> queued;  // height and cost of what waits
  std::priority_queue<Open> open;

  static uint64_t Key(int x, int z) { return uint64_t(uint32_t(x)) << 32 | uint32_t(z); }
  Vec Middle(int x, int z, float y) const { return {goal.x + kCell * float(x), y, goal.z + kCell * float(z)}; }

  int Known(int x, int z, float low, float high) const {
    const auto cell = cells.find(Key(x, z));
    if (cell == cells.end()) return -1;
    for (const int i : cell->second) {
      if (nodes[size_t(i)].at.y >= low && nodes[size_t(i)].at.y <= high) return i;
    }
    return -1;
  }

  // The node where somebody stands, -1 none.
  int At(const Vec& at) const {
    const int x = int(std::lround((at.x - goal.x) / kCell)), z = int(std::lround((at.z - goal.z) / kCell));
    int best = -1;
    float least = 1.1f;
    for (int dx : {0, -1, 1}) {
      for (int dz : {0, -1, 1}) {
        const auto cell = cells.find(Key(x + dx, z + dz));
        if (cell == cells.end()) continue;
        for (const int i : cell->second) {
          const Vec& p = nodes[size_t(i)].at;
          const float up = std::abs(p.y - at.y), far = Flat(p, at) + up;
          // A blocked nearest sample must not hide the reachable one beside it.
          if (up < .65f && far < least && (far < .1f || BodyClear(at, p))) least = far, best = i;
        }
      }
    }
    return best;
  }
};
std::vector<std::unique_ptr<Approach>> g_approaches;
void ForgetApproaches() { g_approaches.clear(); }

bool Wall(const Vec& a, const Vec& b) {
  Vec normal;
  return Ray(a, b, 0x18, nullptr, &normal) && std::abs(normal.y) < 0.6f;
}

// Whether a soldier gets from one place to the one next to it, and how hard that is; below 0: he does not.
float Passage(const Vec& from, const Vec& to, bool steep, bool& jump) {
  const float up = to.y - from.y, far = Flat(from, to);
  jump = false;
  if (steep && up > 0.1f) return -1;
  if (std::abs(up) > 0.3f) {
    // Steps and ramps have something in the middle; a wall or the edge of a floor does not.
    const Vec middle{(from.x + to.x) / 2, std::max(from.y, to.y) + 0.5f, (from.z + to.z) / 2};
    Vec floor, normal;
    const bool there = Ray(middle, {middle.x, std::min(from.y, to.y) - 0.3f, middle.z}, 0x18, &floor, &normal);
    if (there && up > 0 && normal.y < kFlatEnough && floor.y > from.y + 0.1f) return -1;
    const float half = std::max(0.33f, 0.5f * far + 0.03f);
    const bool steps = there && std::abs(floor.y - from.y) < half && std::abs(floor.y - to.y) < half && std::abs(up) < far + 0.04f;
    if (!steps && up > 0.33f) {
      if (up > 0.85f) return -1;
      jump = true;
    }
  }
  const float height = std::max(from.y, to.y);
  const auto lifted = [](const Vec& v, float by) { return Vec{v.x, v.y + by, v.z}; };
  // Above a jump's edge all of him has to get through; else each foot stands on its own height.
  const Vec a = jump ? Vec{from.x, height, from.z} : from, b = jump ? Vec{to.x, height, to.z} : to;
  if (Wall(lifted(a, 1.4f), lifted(b, 1.4f)) || Wall(lifted(a, jump ? 0.3f : 0.7f), lifted(b, jump ? 0.3f : 0.7f))) return -1;
  const float x = (to.z - from.z) / far * 0.24f, z = -(to.x - from.x) / far * 0.24f;
  const bool left = Wall({a.x + x, a.y + 1, a.z + z}, {b.x + x, b.y + 1, b.z + z});
  const bool right = Wall({a.x - x, a.y + 1, a.z - z}, {b.x - x, b.y + 1, b.z - z});
  if (left && right) return -1;
  return far + 0.3f * std::abs(up) + (left || right ? 0.8f : 0.f) + (jump ? 9.f : 0.f);
}

// Goes on with one approach. True when it is done.
bool Survey(Approach& a, std::chrono::steady_clock::time_point until) {
  bool steep = false;
  const auto floor_at = [&](const Vec& from, float down, Vec& floor) {
    Vec normal;
    if (!Ray(from, {from.x, from.y - down, from.z}, 0x18, &floor, &normal) || normal.y < 0.55f || !Good(floor)) return false;
    steep = normal.y < kFlatEnough;
    return !Ray({floor.x, floor.y + 0.35f, floor.z}, {floor.x, floor.y + 1.75f, floor.z}, 0x18);
  };
  if (a.nodes.empty() && a.open.empty()) {
    a.ladders = LaddersAround(a.goal, Approach::kFar + 1.5f);
    // Where it can be reached with the hand: on its own floor, and nothing but itself in between.
    for (int x = -2; x <= 2; ++x) {
      for (int z = -2; z <= 2; ++z) {
        const Vec from = a.Middle(x, z, a.goal.y + 1.2f);
        const float far = Flat(from, a.goal);
        Vec floor;
        if (far < 0.5f || far > 1.45f || !floor_at(from, a.flag ? 3.2f : 2.4f, floor) ||
            std::abs(floor.y - a.goal.y) > (a.flag ? 2.f : 1.1f) || !ObjectiveInReach(floor, a.goal, a.flag)) continue;
        a.open.push({far, -1, x, z, floor.y, false, steep});
      }
    }
  }
  constexpr int kAround[8][2] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}, {1, 1}, {-1, 1}, {-1, -1}, {1, -1}};
  while (!a.open.empty()) {
    if (std::chrono::steady_clock::now() >= until) return false;
    const Approach::Open one = a.open.top();
    a.open.pop();
    if (a.Known(one.x, one.z, one.y - 0.35f, one.y + 0.35f) >= 0) continue;
    const int index = int(a.nodes.size());
    a.nodes.push_back({a.Middle(one.x, one.z, one.y), one.x, one.z, one.from, one.cost, one.jump, one.climb});
    a.steep.push_back(one.steep);
    a.cells[Approach::Key(one.x, one.z)].push_back(index);
    const Vec at = a.nodes.back().at;
    if (Flat(at, a.goal) > Approach::kFar) {
      a.rim.push_back(index);
      continue;
    }
    if (a.nodes.size() > 14000) break;
    // Whoever gets here may have come up a ladder: it ends on this floor, or stands up over it a little.
    for (int i = 0; i < int(a.ladders.size()); ++i) {
      const Ladder& ladder = a.ladders[size_t(i)];
      const float before = (at.x - ladder.at.x) * ladder.x + (at.z - ladder.at.z) * ladder.z;
      if (before > -0.2f || Flat(at, ladder.at) > 1.7f || at.y < ladder.at.y + 1.6f || at.y > ladder.top + 0.4f || at.y < ladder.top - 2.4f) continue;
      const Vec foot{ladder.at.x + 0.7f * ladder.x, ladder.at.y + 1.4f, ladder.at.z + 0.7f * ladder.z};
      Vec floor;
      if (!floor_at(foot, 3, floor) || steep) continue;
      a.open.push({one.cost + 3 + 2.2f * (at.y - floor.y), index, int(std::lround((foot.x - a.goal.x) / Approach::kCell)),
                   int(std::lround((foot.z - a.goal.z) / Approach::kCell)), floor.y, false, false, i});
    }
    for (const auto& [dx, dz] : kAround) {
      const int x = one.x + dx, z = one.z + dz;
      if (a.Known(x, z, at.y - 1.05f, at.y + 1.2f) >= 0) continue;
      // A place that waits already, on a way that is about as short: no need to look at it from here too.
      auto& waits = a.queued[Approach::Key(x, z)];
      const float reach = one.cost + Approach::kCell * (dx && dz ? 1.41f : 1.f) + 0.36f;
      if (std::ranges::any_of(waits, [&](const auto& w) { return std::abs(w.first - at.y) < 0.4f && w.second <= reach; })) continue;
      Vec floor;
      if (!floor_at(a.Middle(x, z, at.y + 1.6f), 2.7f, floor)) continue;
      bool jump = false;
      const float cost = Passage(floor, at, steep || a.steep[size_t(index)], jump) * WalkingCost(floor);
      if (cost <= 0) continue;
      a.open.push({one.cost + cost, index, x, z, floor.y, jump, steep});
      waits.push_back({floor.y, one.cost + cost});
    }
  }
  a.open = {};
  a.queued.clear();
  a.ready = true;
  return true;
}

Approach* ApproachTo(const Vec& goal) {
  for (const auto& a : g_approaches) {
    if (Far(a->goal, goal) < 0.8f) return a.get();
  }
  return nullptr;
}

void KeepApproaches() {
  for (const Goal& goal : g_match.goals) {
    if (Approach* known = ApproachTo(goal.at)) {
      known->used = g_now;
      continue;
    }
    auto made = std::make_unique<Approach>();
    made->goal = goal.at;
    made->flag = goal.kind == Goal::kFlag;
    made->used = made->began = g_now;
    g_approaches.push_back(std::move(made));
  }
  // Those of the next bases while there is nothing else to look at, so that the way is known when they open.
  if (g_walk.stairs && std::ranges::all_of(g_approaches, [](const auto& a) { return a->ready; })) {
    for (const Vec& at : g_match.stations) {
      if (ApproachTo(at)) continue;
      auto made = std::make_unique<Approach>();
      made->goal = at;
      made->used = made->began = g_now;
      g_approaches.push_back(std::move(made));
      break;
    }
  }
  for (const Vec& at : g_match.stations)
    if (Approach* known = ApproachTo(at)) known->used = g_now;
  std::erase_if(g_approaches, [](const auto& a) { return g_now - a->used > 60; });
  static const bool server = bfbc2::ReadSetting<bool>("bfbc2.server", false);
  const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(server ? 3000 : 1800);
  for (const auto& a : g_approaches) {
    // A wall that fell can have opened or closed a way: where bots do not get on, it is looked at again.
    if (a->ready && a->trouble > 5 && g_now >= a->again) {
      const Vec goal = a->goal;
      const bool flag = a->flag;
      const double used = a->used;
      *a = Approach{};
      a->goal = goal;
      a->flag = flag;
      a->used = used;
      a->began = g_now;
      a->told = true;
      for (Bot& bot : g_bots) {
        if (Far(bot.goal, goal) < .8f) bot.entry = bot.approach = bot.recovery.join = -1;
      }
    }
    if (a->ready) continue;
    if (!Survey(*a, until)) return;
    a->again = g_now + 45;
    if (!a->told) {
      a->told = true;
      float low = a->goal.y, high = a->goal.y;
      for (const auto& node : a->nodes) low = std::min(low, node.at.y), high = std::max(high, node.at.y);
      REXLOG_INFO("[Bots] the way to the {} at {:.1f} {:.1f} {:.1f}: {} places from {:.1f} to {:.1f} m, {} of them to the outside, {} of {} ladders, after {:.0f} s",
                  a->flag ? "flag" : "station", a->goal.x, a->goal.y, a->goal.z, a->nodes.size(), low, high, a->rim.size(),
                  std::ranges::count_if(a->nodes, [](const auto& node) { return node.climb >= 0; }), a->ladders.size(), g_now - a->began);
    }
  }
}

// ---- Who they are

std::vector<std::string> g_clans;

std::string MakeName() {
  constexpr static const char* kHow[] = {
      "Sneaky", "Grumpy", "Sleepy", "Angry", "Tiny", "Lazy", "Rusty", "Soggy", "Salty", "Clumsy", "Crispy", "Spicy", "Sweaty", "Dizzy", "Fluffy",
      "Turbo", "Captain", "Sgt", "Major", "Uncle", "Grandma", "Silent", "Loud", "Hungry", "Lucky", "Unlucky", "Mighty", "Wobbly", "Cranky", "Frozen",
      "Toasty", "Bouncy", "Smelly", "Lonely", "Jolly", "Rowdy", "Tactical", "Stealthy", "Retired", "Confused", "Nervous", "Brave", "Mister", "Doctor",
      "Cosmic", "Electric", "Flying", "Deadly", "Harmless", "Muddy", "Nordic", "Rapid", "Shady", "Wild", "Extra", "Double", "Half", "Midnight"};
  constexpr static const char* kWhat[] = {
      "Waffle", "Pickle", "Badger", "Moose", "Penguin", "Potato", "Noodle", "Taco", "Burrito", "Llama", "Walrus", "Goose", "Toaster", "Muffin",
      "Pancake", "Meatball", "Hamster", "Otter", "Ferret", "Cactus", "Donut", "Biscuit", "Nugget", "Raccoon", "Yeti", "Viking", "Sausage", "Gnome",
      "Turnip", "Pigeon", "Beaver", "Lobster", "Turtle", "Banana", "Cabbage", "Pretzel", "Wombat", "Goblin", "Wizard", "Pirate", "Ninja", "Sniper",
      "Medic", "Camper", "Rookie", "Plumber", "Trucker", "Lemon", "Bacon", "Cheese", "Weasel", "Squirrel", "Panda", "Kebab", "Troll", "Duck", "Yak"};
  constexpr static const char* kSaid[] = {
      "IMissedAgain", "OopsWrongTeam", "RespawnExpert", "NadesForDays", "WhereIsMyTank", "MyDogIsPlaying", "StillReloading", "ShotByGrandma",
      "PingOfDeath", "CtrlAltDefeat", "SpawnPeeker", "BulletMagnet", "MedicPlease", "NoScopeNoHope", "ParkedTheTank", "CouldBeWorse", "FreeKillsHere",
      "ILikeTrains", "RunsWithC4", "LostMyGlasses", "DadOnDuty", "MomSaidDinner", "SnackBreak", "OneMoreRound", "TripsOnMines", "CoffeeFirst",
      "BehindYouLol", "AlmostPro", "ProbablyAFK", "WrongGrenade", "TankYouNext", "LagIsMyShield", "CampingIsFun", "SorryBoutThat", "WhoShotMe",
      "NotTheMedic", "UphillBothWays", "ItWasLikeThat", "ForgotToReload", "WallsAreLies", "SmokeAndHope", "MostlyHarmless", "AimedAtTheSky",
      "KnifeToAFight", "TwoLeftFeet", "SpareTheMoose", "BoomGoesDave", "HideAndSneak", "DroppedMySoda", "BadAtFlying", "GravityWins"};
  constexpr static const char* kFirst[] = {"Bob", "Dave", "Steve", "Olaf", "Gunther", "Igor", "Lars", "Kevin", "Brenda", "Ingrid", "Sven", "Boris", "Greg",
                                           "Nils", "Frank", "Hank", "Tina", "Gary", "Odd", "Kari", "Knut", "Pete", "Marge", "Walter"};
  constexpr static const char* kIs[] = {"TheTank", "TheGreat", "OnWheels", "GoesBoom", "NoScope", "TheCamper", "OnFire", "InABush", "TheBrave", "WithAGun",
                                        "TheLost", "Reloads", "IsLate", "TheMedic", "OnTour", "OfDoom", "TheThird", "Again"};
  const float kind = Random(0, 1);
  std::string a, b;
  if (kind < 0.52f) a = AnyOf(kHow), b = AnyOf(kWhat);
  else if (kind < 0.80f) a = AnyOf(kSaid);
  else a = AnyOf(kFirst), b = AnyOf(kIs);
  const float style = Random(0, 1);
  std::string name = a + (!b.empty() && style < 0.14f ? "_" : "") + b;
  if (style > 0.88f) {
    for (char& c : name) c = char(std::tolower(static_cast<unsigned char>(c)));
  } else if (style > 0.85f && name.size() <= 9) {
    name = "xX" + name + "Xx";
  } else if (style > 0.81f) {
    for (char& c : name) c = c == 'e' ? '3' : c == 'o' ? '0' : c;
  }
  if (name.size() <= 13 && Chance(0.36f)) {
    constexpr static const char* kNumbers[] = {"42", "007", "1337", "360", "99", "13", "101", "404", "11", "77", "2010", "500", "47", "3000"};
    std::string number = Chance(0.5f) ? AnyOf(kNumbers) : std::to_string(int(Random(2, 87.9f)));
    if (name.size() + number.size() <= 15) name += number;
  }
  return name;
}

void MakeWho(Who& who, int team) {
  who = {};
  std::vector<std::string> taken;
  for (const Someone& one : g_match.all) taken.push_back(Text(one.player + kName));
  for (const Who& other : g_who) taken.push_back(other.name);
  do who.name = MakeName();
  while (who.name.size() > 15 || std::ranges::find(taken, who.name) != taken.end());
  if (g_clans.empty()) {
    constexpr static const char* kTags[] = {"BFF", "AFK", "TNT", "NAP", "BBQ", "PRO", "OWL", "VIK", "NOR", "DAD", "MOM", "LOL", "GG",  "RIP",
                                            "ACE", "FOX", "WLF", "BRO", "ZZZ", "OMG", "MRE", "DIY", "TEA", "PIE", "HUG", "GUN", "ELK", "YAK",
                                            "BEE", "DOC", "MAD", "RUN", "UFO", "VIP", "EZ",  "360", "404", "BRB", "LAG", "OLD", "1UP", "BUN"};
    while (g_clans.size() < 6) {
      std::string tag = AnyOf(kTags);
      if (std::ranges::find(g_clans, tag) == g_clans.end()) g_clans.push_back(std::move(tag));
    }
  }
  // Friends are mostly on the same side.
  if (Chance(0.45f)) who.tag = g_clans[size_t(team + 2 * int(Random(0, 2.999f))) % g_clans.size()];
  who.rank = 1;
  who.id = 0xE000BFBC20000000ull | (uint64_t(g_random()) & 0x0FFFFFFFu);  // an account that is nowhere but here
}

// ---- Coming and going

int TeamsInPlay() {
  // A squad deathmatch has four, each with spawn points of its own.
  for (int team = 3; team <= 4; ++team) {
    const uint32_t list = g_match.spawns + 0x10 + 16 * uint32_t(team);
    if (Word(list + 4) && Word(list + 8) > Word(list + 4)) return 4;
  }
  return 2;
}
int PlacesOf(int team) {
  const uint32_t begin = Word(kPlaces), end = Word(kPlaces + 4), at = begin + 8 * uint32_t(team);
  const int places = begin && at + 8 <= end ? int(Word(at)) : 0;
  return places > 0 && places <= 32 ? places : 12;
}

// His points: 0 when the match has no record of him.
uint32_t PointsOf(uint32_t player) {
  const uint32_t statistics = Word(g_match.context + 0x48), points = statistics ? Word(statistics + 0x24) : 0;
  const uint32_t begin = points ? Word(points + 8) : 0, end = points ? Word(points + 12) : 0, at = begin + 4 * Word(player + kNumber);
  return begin && at + 4 <= end ? Word(at) : 0;
}
// What keeps people's points somewhere hears nothing of them.
template <class Function>
void Unheard(Function&& call) {
  const uint32_t place = g_match.context + 0x4C, keeper = Word(place);
  if (keeper) Store(place, 0);
  call();
  if (keeper) Store(place, keeper);
}

void Forget(Bot& bot) {
  const int i = IndexOf(bot);
  g_ours[size_t(i)] = 0;
  nav_cancel_path(i);
  nav_cancel_path(i + 64);
  bot = {};
}

// First he leaves the match, which ends his soldier; a moment later he is gone.
void Leave(Bot& bot) {
  if (bot.state == Bot::kLeaving) return;
  Call(&sub_82C2D788, {bot.player});
  bot.state = Bot::kLeaving;
  bot.next = g_now + 0.4;
}
void Remove(Bot& bot) {
  if (bot.state != Bot::kLeaving) Call(&sub_82C2D788, {bot.player});
  if (PointsOf(bot.player)) Unheard([&] { Call(&sub_82C5AD80, {Word(g_match.context + 0x48), bot.player}); });
  Call(&sub_82C1F008, {g_match.players, bot.player});
  Forget(bot);
}

void SetId(uint32_t place, const Who& who) {
  Store(place, uint32_t(who.id >> 32));
  Store(place + 4, uint32_t(who.id));
  for (uint32_t i = 0; i < 16; ++i) StoreByte(place + 8 + i, i < who.name.size() ? uint8_t(who.name[i]) : 0);
}

bool Create(Bot& bot, int team) {
  if (!Word(g_match.context + 0x48) || !Word(Word(g_match.context + 0x48) + 0x24) || !Word(Word(g_match.context + 0x48) + 0x20)) return false;
  const uint32_t player = Call(&sub_82C2E048, {g_match.players, 0});
  if (!player) return false;
  Who& who = g_who[size_t(IndexOf(bot))];
  if (who.name.empty()) MakeWho(who, team);
  bot = {};
  bot.player = player;
  bot.team = team;
  g_ours[size_t(IndexOf(bot))] = player;
  // Before the match knows it: no "changed the team" for everybody.
  Store(player + kTeam, uint32_t(team));
  StoreByte(player + kIsComputer, 1);
  const uint32_t input = InputOf(bot);
  for (uint32_t at = 0; at < kRoom; at += 4) Store(input + at, 0);
  Call(&sub_82CCF0B0, {input});
  for (uint32_t at = 0; at < 0xA0; at += 4) Store(StateOf(bot) + at, Word(input + at));
  Store(player + kInput, input);
  Call(&sub_82C24250, {g_match.players, player, String(who.name)});
  // Every weapon of its kits (sub_82CC8B00).
  const uint32_t bits = Word(player + 0x74), count = Word(player + 0x7C), words = Word(player + 0x80);
  if (bits && words && words <= 1024 && count <= words * 32) {
    for (uint32_t w = 0; w < words; ++w) Store(bits + 4 * w, w == words - 1 && count % 32 ? (1u << count % 32) - 1 : 0xFFFFFFFFu);
  }
  // Assign after the player appears in the authoritative roster.
  const uint32_t id = Calls() + 0x180;
  SetId(id, who);
  Call(&sub_82C0B780, {player, id});
  if (!who.tag.empty()) Call(&sub_82C1E7A0, {player, String(who.tag)});
  StoreByte(player + kIsComputer, 0);
  Unheard([&] { Call(&sub_82C5AB78, {Word(g_match.context + 0x48), player}); });
  if (!PointsOf(player)) {  // without it the first kill would look for what is not there
    REXLOG_INFO("[Bots] {} gets no record of points", who.name);
    StoreByte(player + kIsComputer, 1);
    Call(&sub_82C2D788, {player});
    Call(&sub_82C1F008, {g_match.players, player});
    Forget(bot);
    return false;
  }
  bot.state = Bot::kWaiting;
  bot.since = g_now;
  bot.next = g_now + Random(0.5f, 2.f);
  REXLOG_INFO("[Bots] {}{}{} (rank {}) comes for team {}", who.tag, who.tag.empty() ? "" : " ", who.name, who.rank, team);
  return true;
}

// The match forgets a rank at the start of a round (sub_82C56FB8).
void KeepRank(Bot& bot) {
  const auto* bridge = bfbc2::GameUiBridge();
  if (bridge && bridge->hosting.on.load(std::memory_order_relaxed)) return;
  if (g_now < bot.rank_look) return;
  bot.rank_look = g_now + 1;
  const uint32_t record = PointsOf(bot.player), points = record ? Word(record + 0x48) : 0;
  const int rank = g_who[size_t(IndexOf(bot))].rank;
  if (points && int(Word(points + 0x48)) != rank) Call(&sub_82C0C030, {points, uint32_t(rank)});
}

std::string Small(std::string text) {
  for (char& c : text) c = char(std::tolower(static_cast<unsigned char>(c)));
  return text;
}
Tool ToolOf(std::string_view name) {
  constexpr static std::pair<std::string_view, Tool> kTools[] = {
      {"rpg7", Tool::kRocket},     {"carlgustaf", Tool::kRocket}, {"m136", Tool::kRocket},     {"bf3_at_smaw", Tool::kRocket}, {"_rgl_", Tool::kLauncher},
      {"at_mine", Tool::kMine},    {"defib", Tool::kDefibrillator}, {"ammobox", Tool::kAmmo},  {"medkit", Tool::kMedkit},
      {"powertool", Tool::kRepair}, {"motionsensor", Tool::kSensor}, {"c4_explosives", Tool::kC4}, {"mortarstrike", Tool::kMortar},
      // The converted maps' own (Battlefield 1943)
      {"bf1943_m18", Tool::kRocket}, {"m18jap", Tool::kRocket}, {"type5grenade", Tool::kLauncher},
      {"m1garandgrenade", Tool::kLauncher}, {"bf1943_wrench", Tool::kRepair}, {"wrench", Tool::kRepair},
      {"bf1943_expack", Tool::kC4}, {"expack", Tool::kC4},
  };
  for (const auto& [part, tool] : kTools) {
    if (name.find(part) != std::string_view::npos) return tool;
  }
  return Tool::kNone;
}

bool ChooseKit(Bot& bot) {
  const uint32_t files = Word(kFiles);
  uint32_t data = 0;
  for (const int team : {bot.team, bot.team - 2}) {  // the third and fourth squad have the first two's
    if (team > 0) data = Word(Word(g_match.teams + 4 * uint32_t(team)) + 0x88);
    if (data && Word(data + 0x2C)) break;
  }
  const uint32_t count = data ? Word(data + 0x2C) : 0, kits = data ? Word(data + 0x30) : 0;
  static int missed = 0;
  const auto miss = [&](const char* why, uint32_t asset = 0, uint32_t kit = 0, uint32_t number = 0) {
    if (missed++ < 8) {
      REXLOG_INFO("[Bots] no kit for team {}: {} ({} kits, asset {}, kit {}, number {})", bot.team, why, count, asset, kit, number);
    }
    return false;
  };
  if (!files) return miss("no files");
  if (!count || count > 32 || !kits) return miss("no team kit list");
  const uint32_t asset = Word(kits + 4 * (g_random() % count)), kit = asset ? Word(asset + 0x50) : 0;
  if (!asset) return miss("no soldier asset");
  if (!kit) return miss("no kit data", asset);
  const uint32_t number = Call(&sub_82C454B0, {files, kit});
  if (!number) return miss("no kit number", asset, kit);

  struct Choice {
    uint32_t place, number;
    bool free;            // people choose it
    std::string name;     // Objects/Weapons/Handheld/BU_rif_F2000/BU_rif_F2000: the last part
    float weight;
  };
  // Converted BC1/BF1943 kits carry broken WeaponUnlocks rows; run their carried loadout untouched.
  const std::string asset_name = Small(Text(asset + 0xC));
  const bool converted = asset_name.find("/bc1_") != std::string::npos || asset_name.find("/bf1943/") != std::string::npos;
  std::vector<Choice> choices;
  const uint32_t begin = Word(kit + 0x19C + 8), end = Word(kit + 0x19C + 12);
  if (!converted && begin && end > begin && (end - begin) % 12 == 0 && end - begin <= 200 * 12) {
    for (uint32_t at = begin; at < end; at += 12) {
      const uint32_t weapon = Word(at + 4), thing = weapon ? Word(weapon + 0x50) : 0, n = thing ? Call(&sub_82C454B0, {files, thing}) : 0;
      if (!n || Word(at) > 8) continue;
      Choice c{Word(at), n, Byte(at + 9) != 0, Small(Text(weapon + 0xC)), 1};
      c.name.erase(0, c.name.find_last_of('/') + 1);
      if (c.name.find("tracerdart") != std::string::npos) c.weight = 0;
      // The shotguns and the four old rifles are every kit's: there would be too many of them.
      if (c.place == 0 && (c.name.find("_shg_") != std::string::npos || c.name.find("mk14ebr") != std::string::npos || c.name.find("rif_g3") != std::string::npos ||
                           c.name.starts_with("thompson") || c.name.starts_with("m1garand"))) c.weight = 0.12f;
      if (c.name == "at_mine") c.weight = 0.4f;
      // Battlefield 3's small ones are every class's too: a class mostly takes its own.
      if (c.place == 0 && c.name.starts_with("bf3_smg_")) c.weight = 0.2f;
      choices.push_back(std::move(c));
    }
  }
  const uint32_t vector = Calls() + 0x200, pairs = vector + 0x10;
  uint32_t chosen = 0;
  const auto take = [&](const Choice& c) {
    Store(pairs + 8 * chosen, c.place);
    Store(pairs + 8 * chosen + 4, c.number);
    ++chosen;
  };
  bot.slow = bot.close = false;
  bot.second = bot.fifth = Tool::kNone;
  std::string first, second, fifth;
  // The kits of the converted maps have little to choose: what the kit itself carries (its nine places, the weapon's file
  // at each) is what the soldier gets.
  const auto carried = [&](uint32_t place) {
    const uint32_t places = Word(kit + 0x1AC + 0xC), list = Word(kit + 0x1AC + 0x10);
    const uint32_t weapon = list && place < places && places <= 16 ? Word(list + 4 * place) : 0;
    std::string name = weapon ? Small(Text(weapon + 0xC)) : std::string();
    name.erase(0, name.find_last_of('/') + 1);
    return name;
  };
  for (uint32_t place = 0; place < 8; ++place) {
    // Keep the paddles on kits that carry them, including mixed-era kits
    // where a launcher competes for the same gadget slot.
    if (place == 2 || place == 5) {
      auto& name = place == 2 ? second : fifth;
      const auto own = carried(place);
      if (ToolOf(own) == Tool::kDefibrillator) {
        name = own;
        continue;
      }
      const auto paddles = std::ranges::find_if(choices, [place](const Choice& c) {
        return c.place == place && c.free && ToolOf(c.name) == Tool::kDefibrillator;
      });
      if (paddles != choices.end()) {
        name = paddles->name;
        take(*paddles);
        continue;
      }
    }
    float all = 0;
    for (const Choice& c : choices) all += c.place == place && c.free ? c.weight : 0;
    if (all <= 0) continue;
    // What Battlefield 3's classes start with is not among the choices: it is as likely as another. Taking none gives it.
    if (const std::string own = carried(place); own.starts_with("bf3_") &&
        std::none_of(choices.begin(), choices.end(), [&](const Choice& c) { return c.name == own; }) && Random(0, all + 1) < 1) continue;
    float at = Random(0, all);
    const Choice* one = nullptr;
    for (const Choice& c : choices) {
      if (c.place != place || !c.free || c.weight <= 0) continue;
      one = &c;
      if ((at -= c.weight) <= 0) break;
    }
    if (!one) continue;
    // Who does not take the mortar has the kit's own C4.
    if (ToolOf(one->name) == Tool::kMortar && Chance(0.5f)) continue;
    take(*one);
    if (place == 0) first = one->name;
    if (place == 2) second = one->name;
    if (place == 5) fifth = one->name;
  }
  if (first.empty()) first = carried(0);
  bot.slow = first.find("_sni_") != std::string::npos || first == "bf1943_springfield" || first == "bf1943_k98";
  bot.close = first.find("_shg_") != std::string::npos;
  // Under an assault rifle its own launcher: people get it with the rifle, and here every upgrade is there.
  constexpr static std::pair<const char*, const char*> kLaunchers[] = {
      {"f2000", "rgl_f2000"}, {"xm8", "rgl_xm320"}, {"aek971", "rgl_gp30"}, {"steyraug", "rgl_m203"}, {"an94", "rgl_an94"}, {"hk416", "rgl_hk416"}, {"m16a2", "rgl_m16a2"}};
  if (second.empty()) {
    const auto sight = [](const std::string& name) { return name.find("kobra") != std::string::npos ? 1 : name.find("scope") != std::string::npos ? 2 : 0; };
    for (const auto& [rifle, launcher] : kLaunchers) {
      if (first.find(rifle) == std::string::npos) continue;
      for (const Choice& c : choices) {
        if (c.place != 2 || c.name.find(launcher) == std::string::npos || sight(c.name) != sight(first)) continue;
        if (c.name.starts_with("upg_") != first.starts_with("upg_")) continue;
        take(c);
        second = c.name;
        break;
      }
      break;
    }
  }
  if (second.empty()) second = carried(2);
  bot.second = ToolOf(second);
  if (fifth.empty()) fifth = carried(5);
  bot.fifth = ToolOf(fifth);
  Store(vector, pairs);
  Store(vector + 4, pairs + 8 * chosen);
  Store(vector + 8, pairs + 8 * chosen);
  Call(&sub_82C11B50, {bot.player});
  Call(&sub_82C1C678, {bot.player, number, vector, 0});
  static int said = 0;
  if (said++ < 8) {
    REXLOG_INFO("[Bots] a kit for team {}: {} with {} and {} ({} chosen){}", bot.team, Text(asset + 0xC), first, second.empty() ? "nothing" : second, chosen,
                Word(bot.player + kKit) ? "" : ", refused");
  }
  return Word(bot.player + kKit) != 0;
}

const Someone* NearestOpponent(const Bot& bot, Vec at) {
  const Someone* best = nullptr;
  float least = std::numeric_limits<float>::max();
  for (const auto& one : g_match.all) {
    if (!one.soldier || !one.team || one.team == bot.team) continue;
    const float cost = Far(at, one.at);
    if (cost < least) least = cost, best = &one;
  }
  return best;
}

bool NeedsWorker(const Bot& bot, const Goal& goal) {
  if (bot.vehicle) {
    const auto* ride = RideOf(bot.vehicle);
    if (ride && ride->kind != Ride::kTank && ride->kind != Ride::kCar) return true;
    if (goal.kind != Goal::kFlag || (ride && ride->who[0] != bot.player)) return false;
  }
  // Keep a small assault group on the actual interaction point. An
  // escort can take over if it gets well ahead of a stalled attacker.
  int ahead = 0;
  if (goal.CaptureFor(bot.team) || (goal.kind == Goal::kArm && goal.interaction_team == bot.team)) {
    if (bot.work_since && bot.goal_entity == goal.entity) return true;
    const auto cost = [&](const Bot& b) {
      const bool committed = b.goal_entity == goal.entity && b.duty == Duty::kObjective;
      return Far(b.at, goal.at) - (committed ? 8.f : 0.f) +
             (b.no_way >= 2 || b.stuck >= 2 || g_now < b.retry_work ? 25.f : 0.f);
    };
    const float mine = cost(bot);
    bool driver_ahead = false;
    for (const auto& other : g_bots) {
      if (&other == &bot || other.state != Bot::kAlive || other.team != bot.team ||
          other.goal_entity != goal.entity || other.duty != Duty::kObjective) continue;
      const float theirs = cost(other);
      if (!other.work_since && (theirs > mine || (theirs == mine && other.player > bot.player))) continue;
      if (other.vehicle) {
        const auto* ride = RideOf(other.vehicle);
        if (!ride || ride->who[0] != other.player || (ride->kind != Ride::kCar && ride->kind != Ride::kTank)) continue;
        // A convoy outside a courtyard can't replace the infantry
        // needed inside it. Send only the lead vehicle to the flag.
        if (driver_ahead) continue;
        driver_ahead = true;
      }
      ++ahead;
    }
    if (bot.vehicle && driver_ahead && !bot.flag_ping && !goal.Capturing(bot.team, bot.player)) return false;
  }
  const auto it = g_match.defuser.find(goal.entity);
  return bfbc2::bot_navigation::NeedsWorker(goal, bot.team, bot.player, bot.flag_ping,
                                            it == g_match.defuser.end() ? 0 : it->second, ahead);
}

// A threatened friendly flag is a fallback, not a reason to stop a capture push.
const Goal* CurrentGoal(const Bot& bot) {
  if (!bot.goal_entity) return nullptr;
  const auto it = std::ranges::find(g_match.goals, bot.goal_entity, &Goal::entity);
  if (it == g_match.goals.end() || it->kind != bot.goal_kind) return nullptr;
  if (!bot.flag_ping && MoveOn(g_match.goals, *it, bot.team, bot.player)) return nullptr;
  if (it->kind == Goal::kFlag && it->owner == bot.team && !bot.flag_ping &&
      CaptureAvailable(g_match.goals, bot.team)) return nullptr;
  if ((bot.duty == Duty::kObjective) != NeedsWorker(bot, *it)) return nullptr;
  return &*it;
}

bool NeedsObjective(const Bot& bot, const Goal* current) {
  if (!bot.work_since && !bot.vehicle) {
    for (const auto& [station, player] : g_match.defuser)
      if (player == bot.player && bot.goal_entity != station) return true;
  }
  if (bot.goal_entity) return !current;
  // Pick up the next sector or flag without cancelling a rescue or boarding.
  return bot.errand == Bot::kNothing && bot.charge == Bot::kNoCharge && !g_match.goals.empty();
}

const Goal* ChooseGoal(const Bot& bot, const Vec& from) {
  // An armed station takes priority over a previous order to defend another.
  const Goal* urgent = nullptr;
  for (const auto& goal : g_match.goals) {
    if (goal.kind != Goal::kDisarm || goal.interaction_team != bot.team) continue;
    const auto it = g_match.defuser.find(goal.entity);
    if (it != g_match.defuser.end() && it->second == bot.player) return &goal;
    if (!urgent || Flat(from, goal.at) < Flat(from, urgent->at)) urgent = &goal;
  }
  if (urgent) return urgent;
  if (const uint32_t wanted = bot.ordered ? bot.ordered : bot.next_flag) {
    for (const Goal& goal : g_match.goals) {
      if (goal.entity != wanted) continue;
      if (bot.flag_ping || goal.kind != Goal::kFlag) return &goal;
      if (goal.owner == bot.team && CaptureAvailable(g_match.goals, bot.team)) break;
      if (!MoveOn(g_match.goals, goal, bot.team, bot.player)) return &goal;
    }
  }
  const auto assigned = [&](const Goal& goal) {
    return std::ranges::count_if(g_bots, [&](const Bot& other) {
      if (&other == &bot || other.state != Bot::kAlive || other.team != bot.team) return false;
      if (goal.kind != Goal::kFlag) return other.goal_entity == goal.entity;
      if (other.errand == Bot::kBoard) return !other.errand_seat && other.next_flag == goal.entity;
      if (other.goal_entity != goal.entity) return false;
      const Ride* ride = other.vehicle ? RideOf(other.vehicle) : nullptr;
      return !ride || ride->who[0] == other.player;
    });
  };
  // Attackers close to a live charge cover it while others move to arm the next.
  for (const Goal& goal : g_match.goals) {
    if (goal.kind != Goal::kDisarm || goal.interaction_team == bot.team || Flat(from, goal.at) > 24) continue;
    if (assigned(goal) < 2) return &goal;
  }
  if (const auto* flag = bfbc2::bot_navigation::CaptureTarget(g_match.goals, bot.team, from, assigned)) return flag;
  const Goal* best = nullptr;
  float least = std::numeric_limits<float>::max();
  for (const Goal& goal : g_match.goals) {
    float cost = Flat(from, goal.at) + Random(0, 90) + 25.f * float(assigned(goal));
    if (goal.kind == Goal::kFlag) {
      // With every flag held, screen the approaches to the front rather
      // than chasing opponents back to their spawn.
      if (const auto* enemy = NearestOpponent(bot, goal.at)) cost += 2 * Flat(goal.at, enemy->at);
    } else if (goal.interaction_team == bot.team) cost -= 120;
    if (cost < least) least = cost, best = &goal;
  }
  return best;
}

bool Spawn(Bot& bot) {
  const uint32_t list = g_match.spawns + 0x10 + 16 * uint32_t(bot.team), begin = Word(list + 4), end = Word(list + 8);
  if (!begin || end <= begin || (end - begin) % 4 || end - begin > 4 * 512) return false;
  // Keep the normal ranking and engine fallback if other spawns are closed.
  std::vector<uint32_t> alternatives;
  if (bot.redeploy_from && bot.tries == 1) {
    for (uint32_t at = begin; at < end; at += 4) {
      const uint32_t one = Word(at);
      if (!one) continue;
      const Vec point = Place(one);
      if (Good(point) && !StalledTravel::SameSpawn(*bot.redeploy_from, point)) alternatives.push_back(one);
    }
  }
  const size_t count = alternatives.empty() ? (end - begin) / 4 : alternatives.size();
  const auto candidate = [&](size_t i) { return alternatives.empty() ? Word(begin + 4 * uint32_t(i)) : alternatives[i]; };
  uint32_t spawn = candidate(g_random() % count);
  bot.next_flag = 0;
  if (g_match.FlagBattle()) {
    // Rejoin the fight we left. A new player has no last position yet.
    if (const Goal* goal = ChooseGoal(bot, bot.has_goal || !spawn ? bot.at : Place(spawn))) {
      std::vector<std::pair<float, uint32_t>> choices;
      for (size_t i = 0; i < count; ++i) {
        const uint32_t one = candidate(i);
        if (!one) continue;
        const Vec point = Place(one);
        if (!Good(point)) continue;
        float nearest = 25;
        for (const auto& enemy : g_match.all)
          if (enemy.soldier && enemy.team && enemy.team != bot.team)
            nearest = std::min(nearest, Far(point, enemy.at));
        const float cost = bfbc2::bot_navigation::FlagSpawnCost(Flat(point, goal->at), nearest);
        choices.emplace_back(cost + Random(0, 8), one);
      }
      if (!choices.empty()) {
        // A spawn can close while the flag is changing hands. Try the
        // next ranked team spawn if the engine refused the previous one.
        std::ranges::sort(choices);
        spawn = choices[size_t(bot.tries - 1) % choices.size()].second;
        bot.next_flag = goal->entity;
      }
    }
  } else {
    const bool live = std::ranges::any_of(g_match.goals, [&](const Goal& g) { return g.kind == Goal::kDisarm && g.interaction_team == bot.team; });
    if (bot.flag_ping || Chance(live ? 0.93f : 0.65f)) {
      if (const Goal* goal = ChooseGoal(bot, Place(spawn))) {
        float least = std::numeric_limits<float>::max();
        for (size_t i = 0; i < count; ++i) {
          const uint32_t one = candidate(i);
          if (!one) continue;
          if (const float far = Flat(Place(one), goal->at) + Random(0, 25); far < least) least = far, spawn = one;
        }
      }
    }
  }
  const uint32_t number = spawn ? Call(&sub_82C67878, {spawn}) : 0;
  return number && (Call(&sub_82C1C788, {bot.player, number}) & 0xFF);
}

// ---- What they do

struct Input {
  std::array<float, 8> level{};
  uint64_t bits = 0;
  void Press(int action) { bits |= uint64_t(1) << action; }
};

void Push(const Bot& bot, const Input& input) {
  const uint32_t state = StateOf(bot);
  for (uint32_t a = 0; a < 8; ++a) StoreReal(state + 8 + 4 * a, std::isfinite(input.level[a]) ? std::clamp(input.level[a], -1.f, 1.f) : 0.f);
  const uint64_t bits = input.bits | uint64_t(1) << 33;  // it looks somewhere
  Store(state + 0x68, uint32_t(bits >> 32));
  Store(state + 0x6C, uint32_t(bits));
  StoreReal(state + 0x70, g_dt);
  float yaw = std::fmod(bot.yaw, 2 * kPi);
  if (yaw < 0) yaw += 2 * kPi;
  StoreReal(state + 0x78, yaw < 2 * kPi ? yaw : 0);
  StoreReal(state + 0x7C, std::clamp(bot.pitch, -1.4f, 1.4f));
  Store(state + 0x88, g_match.step);
  Call(&sub_82CCF1F8, {InputOf(bot), state});
}

const Someone* PlayerOf(uint32_t player) {
  const auto it = std::ranges::find(g_match.all, player, &Someone::player);
  return player && it != g_match.all.end() ? &*it : nullptr;
}
const Ride* RideOf(uint32_t vehicle) {
  const auto it = std::ranges::find(g_match.rides, vehicle, &Ride::entity);
  return vehicle && it != g_match.rides.end() ? &*it : nullptr;
}
bool Armoured(const Ride& ride) { return ride.kind == Ride::kTank || ride.kind == Ride::kHeli; }
// Whom a rifle can hurt: not him in a tank.
bool Exposed(const Someone& one) {
  if (!one.vehicle) return true;
  const Ride* ride = RideOf(one.vehicle);
  return !ride || !Armoured(*ride);
}

bool Sees(const Bot& bot, const Someone& other) {
  const Vec eye{bot.at.x, bot.at.y + 1.6f, bot.at.z};
  const uint32_t his = other.vehicle ? other.vehicle : other.soldier, mine = bot.vehicle ? bot.vehicle : bot.soldier;
  return !Ray(eye, {other.at.x, other.at.y + 1.2f, other.at.z}, 0xA, nullptr, nullptr, mine, his) ||
         !Ray(eye, {other.at.x, other.at.y + 1.6f, other.at.z}, 0xA, nullptr, nullptr, mine, his);
}
// Clip the shot to the teammate's height first. Check the whole remaining
// segment, including the muzzle and target, even for near-vertical shots.
bool FriendBetween(const Bot& bot, const Vec& from, const Vec& to) {
  const float dx = to.x - from.x, dy = to.y - from.y, dz = to.z - from.z;
  const float flat2 = dx * dx + dz * dz;
  const float inv = flat2 > .0001f ? 1.f / flat2 : 0.f;
  for (const Someone& one : g_match.all) {
    if (!one.soldier || one.team != bot.team || one.player == bot.player ||
        (bot.vehicle && one.vehicle == bot.vehicle)) continue;
    const float radius = one.vehicle ? 2.3f : (g_match.protect_team ? .85f : .7f);
    const auto blocks = [&](float lead) {
      const float x = one.at.x + lead * one.motion.x - from.x;
      const float z = one.at.z + lead * one.motion.z - from.z;
      if (!one.vehicle && x * dx + z * dz < 0 && flat2 > .01f) return false;
      const float y = one.at.y + lead * one.motion.y - from.y;
      const float low = y - (one.vehicle ? 1.5f : .35f), high = y + (one.vehicle ? 3.f : 2.2f);
      float first = 0, last = 1;
      if (std::abs(dy) > .001f) {
        first = std::max(0.f, (dy > 0 ? low : high) / dy);
        last = std::min(1.f, (dy > 0 ? high : low) / dy);
        if (first > last) return false;
      } else if (low > 0 || high < 0) return false;
      const float t = std::clamp((x * dx + z * dz) * inv, first, last);
      const float a = x - t * dx, b = z - t * dz;
      return a * a + b * b < radius * radius;
    };
    if (blocks(0) || (g_match.protect_team && blocks(.14f))) return true;
  }
  return false;
}

bool ClearOfTeam(const Bot& bot, const Vec& impact, float radius) {
  for (const Someone& one : g_match.all) {
    if (!one.soldier || one.player == bot.player || one.team != bot.team) continue;
    const float x = impact.x - one.at.x, y = impact.y - one.at.y - 1.f, z = impact.z - one.at.z;
    const float reach = radius + (one.vehicle ? 2.f : 0.f);
    const auto& v = one.motion;
    const float speed2 = v.x * v.x + v.y * v.y + v.z * v.z;
    const float t = speed2 > .01f ? std::clamp((x*v.x + y*v.y + z*v.z) / speed2, 0.f, .5f) : 0.f;
    const float a = x - t*v.x, b = y - t*v.y, c = z - t*v.z;
    if (a*a + b*b + c*c < reach * reach) return false;
  }
  return true;
}

Vec AimEnd(const Bot& bot, const Vec& eye, float distance) {
  const float flat = distance * std::cos(bot.pitch);
  return {eye.x - flat * std::sin(bot.yaw), eye.y + distance * std::sin(bot.pitch), eye.z + flat * std::cos(bot.yaw)};
}

// Keep checking the nearest threats, but don't let three enemies behind
// a wall hide the entire visible squad indefinitely.
template<class Target>
void LimitSightChecks(Bot& bot, std::vector<Target>& near) {
  if (near.size() <= 3) return;
  std::swap(near[2], near[2 + bot.scan++ % (near.size() - 2)]);
  near.resize(3);
}

void Look(Bot& bot) {
  if (g_now < bot.look) return;
  bot.look = g_now + Random(0.2f, 0.35f);
  const float reach = bot.slow ? 170.f : bot.close ? 45.f : 95.f, heading = -bot.yaw;
  std::vector<std::pair<float, const Someone*>> near;
  for (const Someone& other : g_match.all) {
    if (!other.soldier || other.team == bot.team || !other.team || !Exposed(other)) continue;
    const float far = Far(bot.at, other.at);
    if (far > reach) continue;
    // Behind it nobody is seen, only heard.
    if (other.player != bot.enemy && far > 9 && std::abs(Turn(Heading(bot.at, other.at) - heading)) > 1.25f) continue;
    near.push_back({other.player == bot.enemy ? far * 0.6f : far, &other});
  }
  std::ranges::sort(near, {}, &std::pair<float, const Someone*>::first);
  LimitSightChecks(bot, near);
  for (const auto& [far, other] : near) {
    if (!Sees(bot, *other)) continue;
    if (bot.enemy != other->player) {
      bot.enemy = other->player;
      bot.enemy_since = g_now;
      bot.enemy_at = other->at;
      bot.enemy_speed = {};
      bot.miss_until = 0;
    }
    bot.enemy_seen = g_now;
    return;
  }
  if (g_now - bot.enemy_seen > 2.5) bot.enemy = 0;
}

void NewWay(Bot& bot) {
  if (bot.tank.phase == Bot::TankTurn::kAlign) bot.tank = {};
  if (bot.asked) {
    nav_cancel_path(IndexOf(bot));
    nav_cancel_path(IndexOf(bot) + 64);
  }
  bot.way.clear();
  bot.recovery = {};
  bot.approach = -1;
  bot.partial = false;
  bot.ladder_exit = bot.ladder_link = -1;
  bot.on = 0;
  bot.asked = false;
  bot.way_again = bot.stride_at = 0;
  bot.local_drive_at = 0;
  bot.stuck = 0;
  bot.was_at = bot.escape_until = bot.progress_at = bot.wall_until = 0;
  bot.fence = {};
}

// ---- Tools and weapons

uint32_t WeaponIn(uint32_t soldier, uint32_t place) {
  const uint32_t begin = Word(soldier + 0x2B4), end = Word(soldier + 0x2B8);
  return begin && begin + 4 * place + 4 <= end ? Word(begin + 4 * place) : 0;
}
int Held(uint32_t soldier) {
  const uint32_t switching = Word(soldier + 0x2B0);
  return switching ? int(Word(switching + 0x14C)) : -1;
}
bool Take(uint32_t soldier, int place) {
  if (Held(soldier) == place) return true;
  const uint32_t switching = Word(soldier + 0x2B0);
  if (!switching || !WeaponIn(soldier, uint32_t(place))) return false;
  Call(&sub_82CA09B8, {switching, uint32_t(place), 1});
  return Held(soldier) == place;
}

// How a weapon fires (sub_82CB38E8): what it does now at +0x3C (2: nothing), what is in it at +0x7C. The C4's own way
// (4, sub_82CABC38) has two hands: with +0xA6 set, as it is taken out, fire is the detonator's, and zoom throws a charge
// and gives the detonator back.
uint32_t FiringOf(uint32_t soldier, uint32_t place) {
  const uint32_t weapon = WeaponIn(soldier, place);
  return weapon ? Word(weapon + 0x10) : 0;
}
bool IsC4(uint32_t firing) { return firing && Word(Word(Word(firing + 8) + 0x40) + 0x24) == 4; }

// It takes the tool, aims at the place, uses it for so long and has its weapon again.
bool UseTool(Bot& bot, int place, const Vec& at, float time) {
  if (bot.tool >= 0 || bot.charge != Bot::kNoCharge || g_now < bot.grenade_until || !Take(bot.soldier, place)) return false;
  bot.tool = place;
  bot.tool_at = at;
  bot.tool_on = 0;
  bot.tool_time = time;
  bot.tool_since = g_now;
  bot.tool_used = 0;
  bot.fire_until = 0;
  return true;
}
void PutAway(Bot& bot) {
  bot.tool = -1;
  bot.hands = g_now + 0.2;
}
// The height over a target at which something slow and heavy is shot: m/s, and how much of it falls.
float Over(float far, float speed, float falls) { return 0.5f * 9.81f * falls * (far / speed) * (far / speed); }

// ---- Where to

void SetErrand(Bot& bot, Bot::Errand errand, uint32_t whom, const Vec& at, float time, int seat = 0) {
  bot.trail = {};
  bot.errand = errand;
  bot.revive_attempt = 0;
  bot.errand_for = whom;
  bot.errand_seat = seat;
  bot.errand_until = g_now + time;
  bot.goal = at;
  bot.has_goal = true;
  bot.work = bot.defends = false;
  bot.goal_entity = 0;
  bot.duty = Duty::kObjective;
  bot.goal_until = bot.errand_until + 1;
  NewWay(bot);
}
void EndErrand(Bot& bot) {
  if (bot.errand == Bot::kRevive && bot.tool >= 0) PutAway(bot);
  bot.errand = Bot::kNothing;
  bot.goal_until = 0;
}

bool Reserved(const Bot& bot, uint32_t vehicle, int seat) {
  return std::ranges::any_of(g_bots, [&](const Bot& other) {
    return &other != &bot && other.state == Bot::kAlive && other.errand == Bot::kBoard && other.errand_for == vehicle && other.errand_seat == seat;
  });
}
bool Aircraft(const Ride& ride) { return ride.kind == Ride::kHeli || ride.kind == Ride::kPlane; }
float Reach(const Ride& ride) { return ride.kind == Ride::kTank || Aircraft(ride) ? 6.f : ride.kind == Ride::kBoat ? 5.5f : ride.kind == Ride::kCar ? 4.5f : 3.f; }

// ---- Water. The walking map knows nothing of it: who is at the helm looks where there is some.

// The height of the water at a place, about where it should be; false: there is land, or it is shallow.
bool WaterAt(float x, float z, float& height) {
  const Vec from{x, height + 3, z}, to{x, height - 6, z};
  Vec top, normal, bed;
  if (!Ray(from, to, 0x18, &top, &normal)) return true;
  if (top.y < height - 0.9f) return true;
  if (std::abs(top.y - height) > 0.7f || normal.y < 0.97f) return false;
  // Water stops a ray unless it is a bullet's: how deep is it?
  if (Ray(from, to, 0x1A, &bed) && bed.y > top.y - 0.7f) return false;
  height = top.y;
  return true;
}
// The water that a boat is on: beside it, for it is higher itself.
float WaterLine(const Ride& ride) {
  for (int k = 0; k < 6; ++k) {
    const float heading = ride.heading + float(k) * kPi / 3, x = ride.at.x + std::sin(heading) * 7, z = ride.at.z + std::cos(heading) * 7;
    Vec top, normal, bed;
    if (!Ray({x, ride.at.y + 3, z}, {x, ride.at.y - 3, z}, 0x18, &top, &normal, ride.entity) || normal.y < 0.97f) continue;
    if (!Ray({x, ride.at.y + 3, z}, {x, ride.at.y - 6, z}, 0x1A, &bed, nullptr, ride.entity) || bed.y < top.y - 0.4f) return top.y;
  }
  return ride.at.y;
}
// How far a boat gets in a direction.
float WaterAhead(const Vec& from, float heading, float most, uint32_t boat) {
  const float x = std::sin(heading), z = std::cos(heading);
  float far = 0;
  for (float at = 4; at <= most; at += 4) {
    float height = from.y;
    if (!WaterAt(from.x + x * at, from.z + z * at, height)) break;
    far = at;
  }
  // Rocks, piers and bridges
  Vec hit;
  if (far > 0 && Ray({from.x, from.y + 1.2f, from.z}, {from.x + x * far, from.y + 1.2f, from.z + z * far}, 0x1A, &hit, nullptr, boat)) far = std::clamp(Flat(from, hit) - 2, 0.f, far);
  return far;
}
// A boat gets nearer to the goal.
bool GoesByWater(const Ride& ride, const Vec& goal) {
  if (Flat(ride.at, goal) < 120) return false;
  const float to = Heading(ride.at, goal);
  const Vec from{ride.at.x, WaterLine(ride), ride.at.z};
  for (const float aside : {0.f, 0.5f, -0.5f, 1.f, -1.f}) {
    if (WaterAhead(from, to + aside, 40, ride.entity) >= 28) return true;
  }
  return false;
}

// Something to drive to a goal that is far, a seat next to one of its side, or a gun that stands there.
bool FindRide(Bot& bot, float left) {
  const auto* bridge = bfbc2::GameUiBridge();
  if (g_now < bot.no_ride || (bridge && bridge->hosting.infantry_only.load())) return false;
  const bool push = !g_match.carrier && bot.goal_entity && bot.goal_kind == Goal::kFlag && !bot.defends;
  if (bot.flag_ping && !g_match.carrier && !push) return false;
  // Keep an infantry planter on each active station. Carrier spawns
  // still need transport to get ashore.
  if (bot.work && !g_match.carrier && std::ranges::none_of(g_bots, [&](const Bot& other) {
        return &other != &bot && other.team == bot.team && other.state == Bot::kAlive &&
               !other.vehicle && other.work && other.goal_entity == bot.goal_entity;
      })) return false;
  bfbc2::bot_navigation::GroundCrew crew;
  const Ride* best = nullptr;
  int seat = 0, flying = 0, afloat = 0;
  float least = std::numeric_limits<float>::max();
  const bool people = std::ranges::any_of(g_match.all, [&](const Someone& one) { return one.person && one.team == bot.team; });
  for (const Ride& ride : g_match.rides) {
    if ((ride.team ? ride.team == bot.team : Reserved(bot, ride.entity, 0))) flying += Aircraft(ride), afloat += ride.kind == Ride::kBoat;
  }
  for (const Bot& other : g_bots) {
    if (other.state != Bot::kAlive || other.team != bot.team) continue;
    const bool boarding = other.errand == Bot::kBoard;
    ++crew.alive;
    if (!boarding && !other.vehicle) continue;
    const Ride* in = RideOf(boarding ? other.errand_for : other.vehicle);
    if (!in) continue;
    ++crew.mounted;
    if (in->kind != Ride::kCar && in->kind != Ride::kTank) continue;
    if (boarding ? other.errand_seat == 0 : in->who[0] == other.player) ++crew.drivers;
  }
  for (const Ride& ride : g_match.rides) {
    if (ride.kind == Ride::kOther || ride.health <= 0 || ride.up.y < 0.6f) continue;
    if (ride.team && ride.team != bot.team) continue;
    if (ride.whole > 0 && ride.health < ride.whole * 0.35f) continue;
    if (const auto it = g_match.banned.find(ride.entity); it != g_match.banned.end() && g_now < it->second) continue;
    const float far = Far(bot.at, ride.at);
    const bool gun = ride.kind == Ride::kGun || ride.kind == Ride::kRocketGun;
    const bool flies = Aircraft(ride), swims = ride.kind == Ride::kBoat;
    const bool ground = ride.kind == Ride::kCar || ride.kind == Ride::kTank;
    if (bot.flag_ping && (push ? !ground || ride.team || far > 30 : !swims)) continue;
    if (ground && !(ride.team ? crew.CanRide() : crew.CanDrive())) continue;
    if (gun && (bot.work || (push && bot.duty == Duty::kObjective))) continue;
    const float seek = gun ? 16.f : ride.team ? (flies ? 40.f : 24.f) : flies ? 80.f : left > 90.f ? 85.f : 60.f;
    if (far > seek || std::abs(bot.at.y - ride.at.y) > 12) continue;
    int free = -1;
    if (gun) {
      if (ride.who[0] || !Chance(0.5f)) continue;
      free = 0;
    } else if (!ride.team) {
      // Empty: take it when the goal is far enough that driving beats running.
      // A person who is already closer keeps it. A seat a teammate sits in is not free.
      if (ride.who[0]) continue;
      if (flies || swims) {
        // People have some time to take it first.
        if (left < 110 || (people && ride.stood < (g_match.carrier ? 3 : flies ? 20 : 10)) || (flies ? flying >= 2 : afloat >= 3)) continue;
        if (flies && g_match.lost[Word(ride.entity + 0xC)] >= 3) continue;
      } else if (left < (ride.kind == Ride::kTank ? 22.f : 32.f) || far + 10.f > left ||
                 (bot.work && crew.alive - crew.mounted <= 1)) {
        continue;
      }
      if (std::ranges::any_of(g_match.all, [&](const Someone& one) {
            return one.person && one.soldier && one.team == bot.team && !one.vehicle &&
                   Flat(one.at, ride.at) + 1.5f < far && Flat(one.at, ride.at) < (g_match.carrier ? 6.f : 9.f);
          }))
        continue;
      free = 0;
    } else {
      // With one of its own who is about to go, or waits. The driver's seat stays his.
      if (left < 32 || !ride.who[0] || ride.team != bot.team || (ground && ride.speed > 4 && far > Reach(ride))) continue;
      if (push && ground) {
        const auto driver = std::ranges::find(g_bots, ride.who[0], &Bot::player);
        if (driver != g_bots.end() && driver->goal_entity != bot.goal_entity) continue;
      }
      for (int i = 1; i < ride.seats && free < 0; ++i) free = ride.who[size_t(i)] || Reserved(bot, ride.entity, i) ? -1 : i;
    }
    if (free < 0 || Reserved(bot, ride.entity, free)) continue;
    const float cost = far - (ride.kind == Ride::kTank ? 25.f : flies ? 45.f : 0.f) + Random(0, 15)
                       - (ground && free == 0 ? 35.f : 0.f);
    // On the carrier the sea is below the rack, outside WaterLine's probe.
    if (cost >= least || (swims && !ride.team && !ride.hangs && !GoesByWater(ride, bot.goal))) continue;
    least = cost;
    best = &ride;
    seat = free;
  }
  if (!best) return false;
  if (push) bot.next_flag = bot.goal_entity;
  bot.ride_check = 0;
  SetErrand(bot, Bot::kBoard, best->entity, best->at, best->team ? 11.f : 14 + 0.3f * Far(bot.at, best->at), seat);
  static int said = 0;
  if (said++ < 10)
    REXLOG_INFO("[Bots] number {} walks to a free vehicle, {:.0f} m, goal {:.0f} m", Word(bot.player + kNumber),
                Far(bot.at, best->at), left);
  return true;
}

// Prefer a firing position behind low cover, not the back of a blank wall.
// Pick a destination once, so moving contacts don't restart queued paths.
void SupportPost(Bot& bot, const Goal& goal) {
  const bool live = goal.kind == Goal::kDisarm;
  const bool assault = goal.kind == Goal::kArm && goal.interaction_team == bot.team;
  const bool close = !bot.vehicle && (live || assault) && std::ranges::count_if(g_bots, [&](const Bot& other) {
    return &other != &bot && other.state == Bot::kAlive && other.team == bot.team &&
           other.goal_entity == goal.entity && !other.vehicle && Flat(other.goal, goal.at) < 20;
  }) < 4;
  const auto* enemy = NearestOpponent(bot, goal.at);
  bot.duty = bfbc2::bot_navigation::SupportDuty(Random(0, 1), close, bot.vehicle != 0);
  const bool hunting = bot.duty == Duty::kHunt;
  const bool hiding = bot.duty == Duty::kAmbush;
  const float front = enemy ? Heading(goal.at, enemy->at) : Random(-kPi, kPi);
  const float radius = close ? Random(6, 18) : live ? Random(24, 36) : hunting ? Random(30, 65) :
                       hiding ? Random(14, 22) : Random(18, 38);
  const float reach = hunting && enemy ? std::clamp(Flat(goal.at, enemy->at), 15.f, radius) : radius;
  const float flank = Chance(.5f) ? 1.f : -1.f;
  float best = std::numeric_limits<float>::max();
  const Approach* survey = ApproachTo(goal.at);
  for (int i = 0; i < 6; ++i) {
    const float angle = front + (hunting ? Random(-.32f, .32f) : flank * Random(.25f, 1.65f));
    const float distance = reach * Random(.75f, 1.f);
    Vec at{goal.at.x + std::sin(angle) * distance, goal.at.y, goal.at.z + std::cos(angle) * distance};
    float point[3];
    if (bot.vehicle && g_walk.drive) {
      if (!nav_drive_near(g_walk.grid, g_walk.drive, at.x, at.y, at.z, 14, point)) continue;
      at = {point[0], point[1], point[2]};
    } else if (g_walk.ready && nav_snap(g_walk.grid, at.x, at.y, at.z, point)) {
      at = {point[0], point[1], point[2]};
    } else {
      Vec floor, normal;
      if (Ray({at.x, at.y + 5, at.z}, {at.x, at.y - 8, at.z}, 0x1A, &floor, &normal) &&
          Good(floor) && normal.y >= kFlatEnough) at = floor;
      else if (survey && !survey->nodes.empty()) at = AnyOf(survey->nodes).at;
      else continue;
    }
    const float away = Flat(at, goal.at);
    if (away < (goal.kind == Goal::kFlag ? 10.f : 4.f) || away > radius + 5 || std::abs(at.y - goal.at.y) > 10) continue;
    float cost = std::abs(away - reach) + 2 * std::abs(at.y - goal.at.y);
    if (Flat(at, bot.at) < 6) cost += 18;
    for (const auto& other : g_bots) {
      if (&other != &bot && other.team == bot.team && other.state == Bot::kAlive &&
          other.has_goal && Flat(other.goal, at) < 6) cost += 15;
    }
    if (enemy) {
      const Vec aim{enemy->at.x, enemy->at.y + 1.25f, enemy->at.z};
      if (hunting) cost += .6f * Flat(at, aim);
      if (hiding) {
        if (Ray({at.x, at.y + 1.6f, at.z}, aim, 0x1A, nullptr, nullptr, enemy->soldier, enemy->vehicle)) cost += 30;
        else if (Ray({at.x, at.y + .8f, at.z}, aim, 0x18, nullptr, nullptr, enemy->soldier, enemy->vehicle)) cost -= 20;
      }
    }
    if (cost < best) best = cost, bot.goal = at;
  }
  bot.watch = enemy ? -Heading(bot.goal, enemy->at) : -front;
  bot.goal_until = g_now + (hunting ? Random(7, 12) : Random(12, 20)) + std::min(18.f, Flat(bot.at, bot.goal) / 5);
  bot.step_again = 0;
}

void NewGoal(Bot& bot) {
  if (bot.errand == Bot::kRevive) EndErrand(bot);
  if (bot.errand == Bot::kBoard) {
    const Ride* ride = RideOf(bot.errand_for);
    const bool defusing = std::ranges::any_of(g_match.defuser, [&](const auto& entry) { return entry.second == bot.player; });
    if (!defusing && ride && ride->health > 0 && !ride->who[size_t(bot.errand_seat)] && g_now < bot.errand_until) return;
    EndErrand(bot);
  }
  bot.trail = {};
  bot.work_since = bot.retry_work = 0;
  bot.step_again = 0;
  bot.has_goal = false;
  bot.work = bot.defends = false;
  bot.duty = Duty::kObjective;
  bot.goal_entity = 0;
  bot.errand = Bot::kNothing;
  bot.entry = -1;
  if (!bot.vehicle) bot.no_way = 0;
  bot.approach_off = bot.retry_exit = 0;
  NewWay(bot);
  const Goal* goal = ChooseGoal(bot, bot.at);
  bot.next_flag = 0;
  if (goal) {
    const bool worker = NeedsWorker(bot, *goal);
    bot.defends = goal->kind == Goal::kFlag && goal->owner == bot.team;
    bot.goal = goal->at;
    bot.goal_entity = goal->entity;
    bot.goal_kind = goal->kind;
    bot.flag_distance = Flat(bot.at, goal->at);
    bot.goal_until = g_now + (bot.vehicle ? Random(70, 100) : Random(25, 45));
    bot.has_goal = true;
    if (!worker) SupportPost(bot, *goal);
    else bot.step_again = g_now + Random(2, 5);
    if (bot.vehicle) return;
    bot.work = goal->kind != Goal::kFlag && bot.duty == Duty::kObjective;
    bot.hold = goal->hold;
    return;
  }
  // Between Rush sectors an enemy can already be in an unopened base.
  const Ride* vehicle = bot.vehicle ? RideOf(bot.vehicle) : nullptr;
  const bool driver = vehicle && (vehicle->kind == Ride::kTank || vehicle->kind == Ride::kCar);
  if (driver && !g_match.stations.empty() && g_match.goals.empty()) {
    bot.goal_until = g_now + 1;
    return;
  }
  // Nothing to take: where the nearest enemy is.
  float least = std::numeric_limits<float>::max();
  for (const Someone& other : g_match.all) {
    if (!other.soldier || other.team == bot.team || !other.team) continue;
    if (const float far = Flat(bot.at, other.at) + Random(0, 40); far < least) {
      least = far;
      bot.goal = other.at;
      bot.has_goal = true;
    }
  }
  bot.duty = Duty::kHunt;
  bot.goal_until = g_now + (bot.has_goal ? Random(4, 8) : 1);
  if (!bot.has_goal && TeamsInPlay() == 4 && Good(g_match.low) && Good(g_match.high)) {
    // Between deathmatch waves, advance toward the middle instead of
    // looking around at spawn. Reacquire as soon as opponents return.
    bot.goal = {(g_match.low.x + g_match.high.x) * .5f, bot.at.y, (g_match.low.z + g_match.high.z) * .5f};
    bot.has_goal = true;
  }
}

bool FloorStep(const Vec& from, Vec& to);

// The way to the goal is asked for and comes some steps later; wheels: only where a vehicle gets along; goal: where to.
void KeepWay(Bot& bot, bool wheels, float left, const Vec& goal) {
  const int owner = IndexOf(bot) + (wheels ? 64 : 0);
  if (!g_walk.ready || (wheels && !g_walk.drive)) return;
  const bool waiting = bot.asked && nav_path_waiting(owner);
  if (waiting && wheels && !bot.avoid_until) bot.from = bot.at;
  if ((!bot.asked || (waiting && !wheels && g_now >= bot.stride_at)) &&
      g_now >= bot.way_again && bot.on >= bot.way.size() &&
      (left > 3 || (!wheels && (bot.partial || std::abs(bot.at.y - goal.y) >= 2.2f)))) {
    // Leave the shared queue for real searches. Check both the walking
    // links and the soldier's clearance before taking a direct route.
    const auto blocked = [&](Vec to) {
      return std::ranges::any_of(bot.dead_ends, [&](const Bot::DeadEnd& dead) {
        return dead.stalled && g_now < dead.until &&
               bfbc2::bot_navigation::RepeatsBlockedStep(dead.at, dead.blocked, bot.at, to);
      });
    };
    const bool can_step = !wheels && !bot.stuck && g_now >= bot.trail.until && g_now >= bot.retry_exit;
    // A stationary retry needs local clearance, not the same long grid
    // and physics checks from the same spot every quarter second.
    const bool shortcut = can_step && !bot.no_way && (!waiting || !bot.stride_at) && !blocked(goal);
    if (shortcut && left > 3 && left < 50) {
      const float from[] = {bot.at.x, bot.at.y, bot.at.z}, to[] = {goal.x, goal.y, goal.z};
      if (nav_direct_route(g_walk.grid, &MapRay, from, to)) {
        NewWay(bot);
        bot.way.push_back(goal);
        bot.no_way = 0;
        return;
      }
    }
    bot.from = bot.at;
    if (!wheels) bot.stride_at = g_now + .25;
    if (left > 4 && (shortcut || (waiting && can_step))) {
      std::optional<Vec> step;
      if (shortcut) step = bfbc2::bot_navigation::WalkStride(g_walk.grid, &MapRay, bot.at, goal);
      if (step && blocked(*step)) step.reset();
      if (!step) {
        const float side = waiting && g_now - bot.asked_at > .35 ? (IndexOf(bot) % 2 ? 1.f : -1.f) : 0.f;
        step = bfbc2::bot_navigation::WalkOut(bot.at, goal, side, [&](Vec from, Vec& next) {
          return !blocked(next) && FloorStep(from, next);
        });
      }
      if (step) {
        // Keep taking safe steps until Phoenix actually starts searching.
        // Once started, the last step remains the fixed join to its route.
        if (!waiting) NewWay(bot);
        bot.stride_at = 0;
        bot.way.assign(1, *step);
        bot.on = 0;
        bot.partial = true;
        if (!waiting && Flat(bot.at, *step) > 8) return;
        bot.from = *step;
      }
    }
    if (!bot.asked) {
      bot.asked = true;
      bot.asked_at = g_now;
    }
    bot.requested = goal;
    if (wheels && g_now >= bot.avoid_until) bot.avoid_until = 0;
    if (wheels) {
      // A blocked entrance isn't a reason to abandon the vehicle. Try
      // alternate approaches; keep the endpoint fixed during each search.
      const bool alternate = bot.troubles >= 2 && left > 40;
      if (alternate) {
        const float side = (bot.troubles % 2 ? -1.f : 1.f) * std::min(32.f, left * .4f);
        bot.requested.x += (goal.z - bot.at.z) * side / left;
        bot.requested.z -= (goal.x - bot.at.x) * side / left;
      }
      float near[3];
      if (nav_drive_near(g_walk.grid, g_walk.drive, bot.requested.x, bot.requested.y, bot.requested.z, 60, near) ||
          (alternate && nav_drive_near(g_walk.grid, g_walk.drive, goal.x, goal.y, goal.z, 60, near)))
        bot.requested = {near[0], near[1], near[2]};
      if (!bot.avoid_until) {
        if (const auto* block = g_match.roads.Ahead(bot.at, bot.requested, 2.f, g_now)) {
          bot.avoid_ride = *block;
          bot.avoid_until = g_now + 6;
        }
      }
    }
  }
  if (!bot.asked) return;
  float points[3 * 96], from[3] = {bot.from.x, bot.from.y, bot.from.z}, to[3] = {bot.requested.x, bot.requested.y, bot.requested.z};
  if (wheels) {
    // The planner snaps the start node itself. Keep the actual position
    // for the first clearance check, even when parked off the road.
    nav_set_path_mask(g_walk.drive);
    const Ride* ride = RideOf(bot.vehicle);
    nav_set_vehicle_width(bfbc2::bot_navigation::Footprint(ride && ride->kind == Ride::kTank).width);
    if (bot.avoid_until) {
      const float avoid[] = {bot.avoid_ride.x, bot.avoid_ride.y, bot.avoid_ride.z};
      // Never put the driver's own start inside the exclusion.
      nav_set_vehicle_avoid(avoid, std::clamp(Flat(bot.from, bot.avoid_ride) - 1.f, 0.f, 5.5f));
    }
  }
  nav_set_path_owner(owner);
  const int n = nav_find_path(g_walk.grid, wheels ? &DriveRay : &MapRay, from[0], from[1], from[2], to[0], to[1], to[2], points, 96);
  const bool later = !n && nav_last_deferred();
  const bool partial = n && nav_last_partial();
  nav_set_path_owner(-1);
  if (wheels) {
    nav_set_path_mask(nullptr);
    nav_set_vehicle_width(1.5f);
    nav_set_vehicle_avoid(nullptr, 0);
    if (!later && g_walk.route_logs < 80) {
      ++g_walk.route_logs;
      const Ride* ride = RideOf(bot.vehicle);
      REXLOG_INFO("[Bots] driver {} {} road route {:.2f}s from {:.1f} {:.1f} to {:.1f} {:.1f}: {} legs, first {:.1f} {:.1f}, {}",
                  IndexOf(bot), ride && ride->kind == Ride::kTank ? "tank" : "car", g_now - bot.asked_at,
                  bot.from.x, bot.from.z, bot.requested.x, bot.requested.z, n,
                  n ? points[0] : bot.from.x, n ? points[2] : bot.from.z, nav_last_error());
    }
    if (n > 0) {
      bot.ahead = false;
      bot.ahead_at = bot.blocked_since = 0;
    }
  }
  if (n > 0) {
    const bool prefix = !wheels && bot.on < bot.way.size();
    bot.way.clear();
    if (prefix) bot.way.push_back(bot.from);
    bot.ladder_exit = bot.ladder_link = -1;
    for (int i = 0; i < n; ++i) {
      bot.way.push_back({points[3 * i], points[3 * i + 1], points[3 * i + 2]});
      // Replan from the landing, so only the first crossing matters.
      if (!wheels && bot.ladder_exit < 0 && nav_path_link(i) >= 0) {
        bot.ladder_exit = int(bot.way.size()) - 1;
        bot.ladder_link = nav_path_link(i);
      }
    }
    bot.on = 0;
    bot.asked = false;
    bot.no_way = 0;
    bot.partial = partial;
    bot.way_again = bot.partial ? 0 : g_now + 2;
    if (!wheels) bot.was_at = bot.progress_at = bot.escape_until = bot.wall_until = bot.probe_at = 0;
  } else if (!later) {
    bot.asked = false;
    bot.partial = false;
    bot.way_again = g_now + Random(2, 4);
    ++bot.no_way;
    if (!wheels && bot.entry >= 0)
      bot.dead_ends[bot.next_dead_end++ % bot.dead_ends.size()] = {bot.at, goal, g_now + 15};
    bot.entry = -1;
    if (!wheels && !bot.goal_entity && ++bot.stuck > 3) bot.goal_until = bot.errand_until = 0;
  }
}

bool BodyClear(const Vec& from, const Vec& to) {
  const float distance = Flat(from, to);
  if (distance < .01f) return std::abs(from.y - to.y) < .35f;
  const float dx = (to.x - from.x) / distance, dz = (to.z - from.z) / distance;
  const auto blocked = [&](float side, float height) {
    return Ray({from.x + side * dz, from.y + height, from.z - side * dx},
               {to.x + side * dz, to.y + height, to.z - side * dx}, 0x18);
  };
  return !blocked(0, .34f) && !blocked(0, 1.55f) && !blocked(-.25f, .95f) && !blocked(.25f, .95f);
}

bool FloorStep(const Vec& from, Vec& to) {
  Vec floor, normal;
  if (!Ray({to.x, from.y + .6f, to.z}, {to.x, from.y - .85f, to.z}, 0x18, &floor, &normal) ||
      !Good(floor) || normal.y < kFlatEnough || floor.y > from.y + .5f) return false;
  to.y = floor.y;
  return BodyClear(from, to) && !Ray({to.x, to.y + .35f, to.z}, {to.x, to.y + 1.7f, to.z}, 0x18);
}

bool CanDetour(const Bot& bot) {
  return bot.has_goal && !bot.asked && !bot.recovery.active && !bot.jump && !bot.work_since &&
         bot.charge == Bot::kNoCharge && !bot.fence.until && std::abs(bot.fall) < 3 &&
         g_now >= bot.retry_exit && int(bot.on) != bot.ladder_exit;
}

bool FailedWorkSpot(const Bot& bot, const Vec& at) {
  return bot.work && g_now < bot.retry_work && Far(at, bot.failed_work) < .8f;
}

std::optional<WallFace> BlockingWall(const Bot& bot, Vec target) {
  const float distance = Flat(bot.at, target);
  if (distance < .5f) return std::nullopt;
  const float t = std::min(1.f, 4.f / distance);
  const Vec from{bot.at.x, bot.at.y + 1.15f, bot.at.z};
  const Vec to{from.x + t * (target.x - from.x), from.y, from.z + t * (target.z - from.z)};
  Vec hit, normal;
  if (!Ray(from, to, 0x18, &hit, &normal, bot.soldier) || !Good(hit) || !Good(normal) ||
      std::abs(normal.y) > .5f || NearRide(hit)) return std::nullopt;
  const float length = std::hypot(normal.x, normal.z);
  if (length < .5f) return std::nullopt;
  const float scale = ((to.x - from.x) * normal.x + (to.z - from.z) * normal.z > 0 ? -1.f : 1.f) / length;
  const WallFace face{hit, {normal.x * scale, 0, normal.z * scale}};
  if (!face.Across(target)) return std::nullopt;
  return face;
}

void BeginDetour(Bot& bot, bool reposition = false) {
  auto& r = bot.recovery;
  Vec target = r.route.target;
  if (!r.active) {
    r.active = true;
    r.reposition = reposition;
    r.resume = bot.on;
    // Look beyond a bad corner, but never skip a ladder's mounting point.
    if (bot.on + 1 < bot.way.size() && Flat(bot.at, bot.leg) < 4 &&
        (bot.ladder_exit < 0 || int(bot.on + 1) < bot.ladder_exit)) ++r.resume;
    target = r.resume < bot.way.size() ? bot.way[r.resume] : (bot.approach >= 0 || reposition ? bot.goal : bot.leg);
  }
  r.join = -1;
  r.escaping = r.escaping || (!r.reposition && g_now < bot.trail.until && bot.trail.Crosses(bot.at, bot.leg, 3.f));
  r.on = 0;
  r.moved = 0;
  r.searching_since = g_now;
  r.route.Begin(bot.at, target, r.retries % 2 != 0, std::move(r.route.passed));
  if (!r.reposition) {
    if (const auto face = BlockingWall(bot, target)) r.route.wall.emplace().face = *face;
  }
  if (!r.retries && !r.reposition && !r.escaping) {
    for (auto it = g_walk.exits.rbegin(); it != g_walk.exits.rend(); ++it) {
      if (r.route.wall && it->wall) {
        r.route.trail = r.route.wall->face.Join(bot.at, *it->wall, it->path);
        if (!r.route.trail.empty()) break;
      } else if (Far(it->origin, bot.at) < .4f && Far(it->target, target) < 3) {
        r.route.trail = it->path;
        break;
      }
    }
  }
  if (!r.reposition) {
    const bool stalled = r.retries || bot.stuck;
    bot.dead_ends[bot.next_dead_end++ % bot.dead_ends.size()] = {bot.at, bot.leg, g_now + 12, stalled};
  }
  bot.escape_until = bot.wall_until = bot.was_at = bot.progress_at = 0;
}

void SearchExit(Bot& bot) {
  auto& route = bot.recovery.route;
  const bool escaping = bot.recovery.escaping;
  const bool outside = escaping && !bot.trail.Crosses(route.origin, route.origin);
  const auto stalled = [&](Vec from, Vec to) {
    return std::ranges::any_of(bot.dead_ends, [&](const Bot::DeadEnd& dead) {
      return dead.stalled && g_now < dead.until &&
             bfbc2::bot_navigation::RepeatsBlockedStep(dead.at, dead.blocked, from, to);
    });
  };
  const auto step = [&](const Vec& from, Vec& to) {
    // The only doorway is still usable from inside. Once clear, don't
    // let the search cut back through the room to a valid endpoint.
    if (outside && bot.trail.Crosses(from, to)) return false;
    if (!escaping || bot.recovery.retries) {
      for (const auto& dead : bot.dead_ends) {
        if (g_now < dead.until && Far(dead.blocked, dead.at) < 1 && Far(to, dead.blocked) < .35f &&
            Far(from, dead.at) < .75f) return false;
      }
    }
    if (stalled(from, to) || !FloorStep(from, to)) return false;
    if (!route.wall || route.wall->Finished()) return true;
    const float length = Flat(from, to);
    if (length < .01f) return true;
    // Leave space to turn at the end of a stride, not just to get the
    // centre of the soldier there with a shoulder embedded in the wall.
    const float extra = .3f / length;
    return !Ray({from.x, from.y + 1.15f, from.z},
                {to.x + extra * (to.x - from.x), to.y + 1.15f, to.z + extra * (to.z - from.z)}, 0x18);
  };
  const auto returns = [&](Vec from, Vec to) {
    return stalled(from, to) || bfbc2::bot_navigation::NearLeg(route.origin, from, to, .8f) ||
           route.DoublesBack(from, to) || (escaping && bot.trail.Crosses(from, to));
  };
  const auto connect = [&](const Vec& at) {
    const float moved = Flat(at, route.origin);
    if (moved < 1) return false;
    if (bot.recovery.reposition)
      return !FailedWorkSpot(bot, at) && Flat(at, bot.goal) < 1.45f && Far(at, bot.goal) < 1.8f &&
             ObjectiveInReach(at, bot.goal, false);
    // Stepping through the old ground is legal (it can include the only
    // door). Joining a route before getting clear of it is not.
    if (escaping && bot.trail.Crosses(at, at, 2.f)) {
      return Far(at, bot.goal) < 1.45f && (!bot.goal_entity ||
             ObjectiveInReach(at, bot.goal, bot.goal_kind == Goal::kFlag));
    }
    const Approach* a = bot.goal_entity && bot.duty == Duty::kObjective &&
                            Flat(at, bot.goal) < Approach::kFar && g_now >= bot.approach_off ?
                            ApproachTo(bot.goal) : nullptr;
    if (a) {
      const int here = a->At(at);
      if (here >= 0) {
        const auto& node = a->nodes[size_t(here)];
        if (bot.approach < 0 || size_t(bot.approach) >= a->nodes.size() ||
            here == bot.approach || node.cost < a->nodes[size_t(bot.approach)].cost) {
          // The survey allows one shoulder to clip a corner at extra
          // cost. Don't reconnect to that same pinch point after a stall.
          if (node.next >= 0 && !node.jump && node.climb < 0 &&
              !BodyClear(node.at, a->nodes[size_t(node.next)].at)) return false;
          Vec from = at;
          int i = here;
          for (int n = 0; n < 8 && i >= 0; ++n) {
            const auto& next = a->nodes[size_t(i)];
            if (returns(from, next.at)) return false;
            if (next.climb >= 0) break;
            from = next.at;
            i = next.next;
          }
          bot.recovery.join = here;
          return true;
        }
      }
    }
    const float left = Flat(at, route.target);
    if (left < .45f && std::abs(at.y - route.target.y) < .55f && !returns(at, route.target) &&
        BodyClear(at, route.target)) return true;
    if (left < 1.5f && bot.goal_entity && Far(route.target, bot.goal) < .1f && Far(at, bot.goal) < 1.8f)
      return ObjectiveInReach(at, bot.goal, bot.goal_kind == Goal::kFlag);
    const bool across = route.wall && route.wall->face.Across(at);
    if (moved < 2 || (bot.approach >= 0 && !across)) return false;
    // Walk the checked stretch beyond the turn before letting a nearby
    // objective approach or a new grid search take over again.
    const auto through = [&](Vec target, int steps) {
      const float distance = Flat(at, target);
      if (distance < .45f) return std::abs(at.y - target.y) < .55f && BodyClear(at, target);
      Vec from = at;
      for (int i = 1; i <= steps; ++i) {
        const float t = std::min(1.f, .7f * float(i) / distance);
        Vec next{at.x + (target.x - at.x) * t, from.y, at.z + (target.z - at.z) * t};
        if (!FloorStep(from, next)) return false;
        from = next;
        if (t == 1) {
          if (std::abs(from.y - target.y) >= .55f) return false;
          break;
        }
      }
      if (returns(at, from)) return false;
      route.continuation = from;
      return true;
    };
    if (bot.recovery.resume < bot.way.size()) {
      // Rejoin a saved leg only where the grid AND live geometry agree.
      // A clear view over a pit or through a window is not a route.
      if (!g_walk.ready) return false;
      const auto resume = bfbc2::bot_navigation::Detour::Rejoin(
          bot.way, bot.recovery.resume, bot.ladder_exit, [&](Vec target) {
            if (returns(at, target)) return false;
            const float from[] = {at.x, at.y, at.z}, to[] = {target.x, target.y, target.z};
            return nav_direct_route(g_walk.grid, &MapRay, from, to) != 0 && through(target, 3);
          });
      if (resume) {
        bot.recovery.resume = *resume;
        route.target = bot.way[*resume];
        return true;
      }
      if (!across || bot.ladder_exit >= 0) return false;
    }
    // Rounding a long wall can take us farther from the destination.
    // Walk a checked stretch on the far side, then replan from there.
    if (route.wall) {
      if (!across || !through(route.target, 7)) return false;
      bot.recovery.resume = bot.way.size();
      return true;
    }
    if (a && a->ready && !a->nodes.empty()) return false;
    if (left < 5 || (!escaping && left > Flat(route.origin, route.target) + 2)) return false;
    return through(route.target, 7);
  };
  const auto score = [&](const Vec& at) {
    // No connection yet (including while the map builds): prefer a new
    // patch of open ground to pacing between the same two wall contacts.
    const float moved = Flat(at, route.origin);
    if (bot.recovery.reposition) {
      if (moved < 1.25f || Far(at, bot.goal) > 3.5f || FailedWorkSpot(bot, at))
        return -std::numeric_limits<float>::infinity();
      return moved - Far(at, bot.goal);
    }
    if (moved < 2 || (escaping && bot.trail.Crosses(at, at, 1.5f)))
      return -std::numeric_limits<float>::infinity();
    float value = escaping ? moved : moved - .65f * Far(at, route.target);
    if (!route.passed.empty())
      value += .8f * (Flat(at, route.passed.back()) - Flat(route.origin, route.passed.back()));
    if (Wall({route.origin.x, route.origin.y + 1, route.origin.z}, {at.x, at.y + 1, at.z})) value += 5;
    const int node = RouteNode(at, false);
    if (node >= 0) value += .5f * float(std::popcount(g_walk.grid->edges[node]));
    for (const auto& dead : bot.dead_ends)
      if (g_now < dead.until) value -= 2 * std::max(0.f, 4.f - Far(at, dead.at));
    return value;
  };
  route.Advance(step, connect, score, WalkingCost, escaping);
}

void KeepDetours() {
  static size_t cursor = 0;
  static const bool server = bfbc2::ReadSetting<bool>("bfbc2.server", false);
  const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(server ? 1800 : 900);
  size_t idle = 0;
  while (idle < g_bots.size()) {
    Bot& bot = g_bots[cursor++ % g_bots.size()];
    if (bot.state != Bot::kAlive || bot.recovery.route.open.empty()) {
      ++idle;
      continue;
    }
    SearchExit(bot);
    idle = 0;
    if (std::chrono::steady_clock::now() >= until) break;
  }
}

bool TryFence(Bot& bot, bool stalled);

bool RecoverWalk(Bot& bot, float& heading) {
  auto& r = bot.recovery;
  auto& route = r.route;
  if (std::abs(bot.fall) > 4 || bot.charge != Bot::kNoCharge ||
      (!r.on && !r.moved && Far(bot.at, route.origin) > 1)) {
    NewWay(bot);
    return false;
  }
  if (!route.open.empty() && (r.reposition || g_now - r.searching_since < .4 ||
                              !route.TakeProgress(r.escaping ? &bot.trail : nullptr))) return false;
  // A door between two half-metre samples can look like a sealed room.
  if (!route.connected && route.path.empty() && !r.reposition && route.spacing == bfbc2::bot_navigation::Detour::kStep) {
    route.Restart(bot.at, true);
    r.searching_since = g_now;
    return false;
  }
  const bool leaving_loop = r.escaping && !route.path.empty();
  if (!route.connected && !leaving_loop && route.passed.empty() &&
      !r.reposition && !r.retries && !r.on && !r.moved && TryFence(bot, true)) {
    r = {};
    heading = Heading(bot.at, bot.fence.at);
    return true;
  }
  const size_t previous = r.on;
  const Vec* next = route.Next(bot.at, r.on, BodyClear);
  if (r.on != previous) r.moved = 0;
  if (!next) {
    if (leaving_loop && bot.trail.Crosses(route.origin, route.origin) && !bot.trail.Crosses(bot.at, bot.at))
      bot.trail.until = g_now + 12;
    if (!r.reposition && route.Extend(bot.at)) {
      r.on = 0;
      r.moved = 0;
      r.searching_since = g_now;
      return false;
    }
    const bool wall_exit = route.connected && route.wall && !route.path.empty() &&
                           route.wall->face.Across(route.path.back()) && route.wall->face.Across(bot.at);
    if (g_walk.exit_logs < 24) {
      ++g_walk.exit_logs;
      REXLOG_INFO("[Bots] {} detour at {:.1f} {:.1f} {:.1f}: {} steps, {}",
                  IndexOf(bot), route.origin.x, route.origin.y, route.origin.z, route.path.size(),
                  leaving_loop ? "leaving loop" :
                  !route.connected ? "no connection" : r.reposition ? "new interaction spot" :
                  r.join >= 0 ? "joined objective approach" :
                  wall_exit ? (route.checked ? "reused wall exit" : "walked around wall") : "resumed route");
    }
    // Credit an escape only once the soldier actually walked it. A partial
    // search, an abandoned path or an interaction retry isn't a shortcut.
    const bool clear_of_loop = !r.escaping || (wall_exit && !bot.trail.Crosses(bot.at, bot.at));
    if (route.connected && !r.reposition && clear_of_loop && Flat(route.origin, bot.at) >= 2) {
      if (!route.checked) {
        if (g_walk.exits.size() == 64) g_walk.exits.erase(g_walk.exits.begin());
        std::optional<WallFace> wall;
        if (wall_exit) wall = route.wall->face;
        g_walk.exits.push_back({route.origin, route.target, route.path, wall});
      }
      int last = nav_cell_index(g_walk.grid, route.origin.x, route.origin.z);
      for (const Vec& p : route.path) {
        const int cell = nav_cell_index(g_walk.grid, p.x, p.z);
        if (cell >= 0 && cell != last) ObserveRoute(p, false, 1);
        last = cell;
      }
    }
    bot.retry_exit = g_now + (leaving_loop ? 0 : route.connected ? .4 : 1.5);
    if (!route.connected && bot.approach >= 0) {
      if (Approach* a = ApproachTo(bot.goal)) ++a->trouble;
      bot.approach_off = g_now + 3;
    }
    if (route.connected && r.join >= 0) {
      const int join = r.join;
      NewWay(bot);
      bot.entry = -1;
      bot.approach = join;
    } else if (route.connected && r.resume < bot.way.size()) {
      bot.on = r.resume;
      bot.stuck = 0;
      r = {};
    } else {
      NewWay(bot);
      bot.entry = -1;
    }
    return false;
  }
  bot.leg = *next;
  const float left = Flat(bot.at, bot.leg);
  if (!r.moved || left < r.closest - .08f) {
    r.closest = left;
    r.moved = g_now;
  } else if (g_now - r.moved > .65 || (r.on < route.path.size() && left > 1.5f)) {
    if (++r.retries < 4) {
      BeginDetour(bot);
    } else {
      // Leave room for a ladder or fresh map route if the
      // soldier cannot actually follow the locally measured steps.
      bot.retry_exit = g_now + 3;
      NewWay(bot);
      bot.entry = -1;
    }
    return false;
  }
  heading = Heading(bot.at, bot.leg);
  return true;
}

// A thin metal panel can stop a bullet but still break under a knife hit.
// Check both faces across its width, the open top and the landing first.
bool ProbeFence(const Bot& bot, const Vec& hit, float heading, Vec& face, Vec& landing, bool& passes) {
  const float x = std::sin(heading), z = std::cos(heading);
  const Vec chest{bot.at.x, bot.at.y + (bot.vault.FailedHere(hit, g_now) ? .65f : 1.12f), bot.at.z};
  const Vec end{hit.x + .75f * x, chest.y, hit.z + .75f * z};
  Vec normal;
  if (!Ray(chest, end, 0x18, &face, &normal, bot.soldier) || !Good(face) ||
      Flat(face, hit) > .15f || Flat(chest, face) >= Flat(chest, bot.leg) ||
      !ThinSheet(face, normal, bot.soldier) || normal.x * x + normal.z * z > -.7f) return false;
  passes = !Ray(chest, end, 0x1A, nullptr, nullptr, bot.soldier);
  for (float side : {-.22f, .22f}) {
    const Vec a{chest.x - side * z, chest.y, chest.z + side * x};
    const Vec b{end.x - side * z, end.y, end.z + side * x};
    Vec other, n;
    if (!Ray(a, b, 0x18, &other, &n, bot.soldier) || !Good(other) ||
        std::abs(Flat(a, other) - Flat(chest, face)) > .24f || !ThinSheet(other, n, bot.soldier)) return false;
    if (Ray(a, b, 0x1A, nullptr, nullptr, bot.soldier)) passes = false;
  }
  const Vec above{end.x, chest.y + 2.f, end.z};
  Vec up;
  return !Ray(chest, {chest.x, above.y, chest.z}, 0x18, nullptr, nullptr, bot.soldier) &&
         !Ray({chest.x, above.y, chest.z}, above, 0x18, nullptr, nullptr, bot.soldier) &&
         Ray(above, {end.x, bot.at.y - .85f, end.z}, 0x18, &landing, &up, bot.soldier) &&
         Good(landing) && up.y >= kFlatEnough && landing.y <= bot.at.y + .5f &&
         !Ray(end, {face.x + .18f * x, end.y, face.z + .18f * z}, 0x18, nullptr, nullptr, bot.soldier);
}

bool TryFence(Bot& bot, bool stalled) {
  if (!g_match.destruction || bot.enemy || bot.tool >= 0 || g_now < bot.grenade_until ||
      g_now < bot.fence_again || bot.work_since) return false;
  const float heading = Heading(bot.at, bot.leg);
  const float reach = std::min(Flat(bot.at, bot.leg), 1.8f);
  const Vec start{bot.at.x, bot.at.y + .65f, bot.at.z};
  Vec hit;
  if (!Ray(start, {start.x + std::sin(heading) * reach, start.y, start.z + std::cos(heading) * reach},
           0x18, &hit, nullptr, bot.soldier) || !Good(hit) || NearRide(hit)) return false;
  const int here = RouteNode(bot.at, false);
  const int from = bot.on && bot.on < bot.way.size() ? RouteNode(bot.way[bot.on - 1], false) : here;
  const int to = RouteNode(bot.leg, false);
  const bool marked = g_walk.stairs && bot.on < bot.way.size() &&
                      bfbc2::bot_navigation::MarkedFence(*g_walk.grid, from, to);
  if (marked && ((here != from && here != to) || !AllowFence(from, to))) return false;
  if (std::ranges::any_of(g_walk.failed_panels, [&](Vec p) { return Far(hit, p) < 1.5f; }) ||
      std::ranges::any_of(g_bots, [&](const Bot& other) {
        return other.fence.until && Far(other.fence.at, hit) < 1.5f;
      }))
    return false;
  Vec face, landing;
  bool passes = false;
  const bool panel = ProbeFence(bot, hit, heading, face, landing, passes);
  const auto action = bfbc2::bot_navigation::FenceResponse(g_match.destruction, marked, stalled, panel, passes);
  if (action == FenceAction::kAvoid) {
    if (marked && stalled) g_walk.failed_fences.insert(std::minmax(from, to));
    return false;
  }
  bot.fence = {face, landing, marked ? from : -1, to, g_now + 1.8, 0, action};
  bot.fence_again = g_now + 6;
  return true;
}

bool ObstacleAt(const Bot& bot, Vec to, float height, Vec* hit = nullptr, Vec* face = nullptr) {
  Vec surface;
  Vec& normal = face ? *face : surface;
  const Vec from{bot.at.x, bot.at.y + height, bot.at.z};
  to.y = from.y;
  return Ray(from, to, 0x18, hit, &normal, bot.soldier) && normal.y < kFlatEnough;
}

bool JumpHeadroom(const Bot& bot) {
  const Vec from = bot.at;
  return !Ray({from.x, from.y + 1.6f, from.z}, {from.x, from.y + 2.55f, from.z}, 0x18, nullptr, nullptr, bot.soldier);
}

std::optional<float> JumpFloor(const Bot& bot, Vec p, float depth, float min_drop) {
  const Vec from{p.x, p.y + 1.15f, p.z}, down{p.x, p.y - depth, p.z};
  Vec floor, normal, solid;
  if (!Ray(from, down, 0x18, &floor, &normal, bot.soldier) || !Good(floor) || !Good(normal) || normal.y < kFlatEnough ||
      p.y - floor.y < min_drop || NearRide(floor) ||
      (g_walk.ready && nav_is_water(g_walk.grid, floor.x, floor.y, floor.z)) ||
      !Ray(from, down, 0x1A, &solid, nullptr, bot.soldier) || !Good(solid) || Far(floor, solid) > .05f)
    return std::nullopt;
  return floor.y;
}

bool ClearParapet(const Bot& bot) {
  const auto& p = bot.parapet;
  const auto street = Parapet::Street(*g_walk.grid, bot.at, p.Heading());
  if (!street) return false;
  const bool landing = p.CanLand(bot.at.y, *street, [&](Vec point) {
    return JumpFloor(bot, point, VaultAttempt::kMaxDrop + .1f, 1.1f);
  });
  const auto& [hit, normal] = p.face;
  const Vec over{hit.x - normal.x, bot.at.y + .82f, hit.z - normal.z};
  if (landing && JumpHeadroom(bot) && BodyClear({bot.at.x, over.y, bot.at.z}, over) &&
      !ObstacleAt(bot, {hit.x - 3.8f * normal.x, bot.at.y, hit.z - 3.8f * normal.z}, 1.55f)) return true;
  if (g_walk.parapet_rejections < 12) {
    ++g_walk.parapet_rejections;
    REXLOG_INFO("[Bots] {} parapet at {:.1f} {:.1f} {:.1f}: rejected {}, street height {:.1f}",
                IndexOf(bot), hit.x, hit.y, hit.z, landing ? "clearance" : "landing", *street);
  }
  return false;
}

// Look across the wall toward the objective, not along a detour waypoint.
// The cheap grid check keeps live probes local to actual drops.
bool FindParapet(Bot& bot) {
  auto& p = bot.parapet;
  if (g_now < p.probe_at) return false;
  p.probe_at = g_now + .2;
  const float toward = Heading(bot.at, bot.goal);
  for (float offset : {0.f, .8f, -.8f}) {
    const float angle = toward + offset;
    if (!Parapet::Street(*g_walk.grid, bot.at, angle)) continue;
    const Vec end{bot.at.x + 1.8f * std::sin(angle), bot.at.y, bot.at.z + 1.8f * std::cos(angle)};
    Vec hit, n;
    if ((!ObstacleAt(bot, end, .65f, &hit, &n) && !ObstacleAt(bot, end, kShinHeight, &hit, &n)) ||
        !Good(hit) || !Good(n) || !p.Aim(bot.at, bot.goal, hit, n)) continue;
    const auto& face = p.face;
    if (bot.vault.FailedHere(face.hit, g_now) || !ClearParapet(bot)) continue;
    Vec back{face.hit.x + 1.6f * face.normal.x, bot.at.y, face.hit.z + 1.6f * face.normal.z};
    p.Begin(g_now, -face.Beyond(bot.at) < 1.2f && FloorStep(bot.at, back) && std::abs(back.y - bot.at.y) < .35f);
    NewWay(bot);
    bot.entry = -1;
    bot.trail = {};
    return true;
  }
  return false;
}

bool CrossParapet(Bot& bot, float& heading) {
  auto& p = bot.parapet;
  if (p.phase == Parapet::kJump) {
    if (g_walk.parapet_logs < 32) {
      ++g_walk.parapet_logs;
      REXLOG_INFO("[Bots] {} parapet at {:.1f} {:.1f} {:.1f}: {} after jump at {:.1f} {:.1f} {:.1f}",
                  IndexOf(bot), p.face.hit.x, p.face.hit.y, p.face.hit.z,
                  p.face.Across(bot.at) ? "crossed" : "still blocked", bot.at.x, bot.at.y, bot.at.z);
    }
    p.phase = Parapet::kIdle;
  }
  if (!g_walk.ready || !bot.has_goal || bot.enemy || bot.work_since || bot.recovery.reposition || bot.fence.until ||
      bot.tool >= 0 || bot.charge != Bot::kNoCharge || bot.errand != Bot::kNothing || g_now < bot.grenade_until ||
      g_now < bot.jump_again || std::abs(bot.fall) > 2 || int(bot.on) == bot.ladder_exit || Flat(bot.at, bot.goal) < 8) {
    p.phase = Parapet::kIdle;
    return false;
  }
  if (p.phase == Parapet::kIdle && !FindParapet(bot)) return false;
  const bool aligned = std::abs(Turn(p.Heading() + bot.yaw)) < .4f;
  const auto phase = p.Step(bot.at, g_now, aligned);
  if (phase == Parapet::kIdle || (phase == Parapet::kJump && !ClearParapet(bot))) {
    p.phase = Parapet::kIdle;
    p.probe_at = g_now + 2;
    return false;
  }
  heading = phase == Parapet::kBack ? Turn(p.Heading() + kPi) : p.Heading();
  if (phase == Parapet::kJump) {
    bot.vault = {p.face.hit, g_now + 4, heading, g_now + .65};
    bot.jump = true;
    bot.no_way = 0;
  }
  return true;
}

bool Vault(Bot& bot, float heading, std::optional<Vec> wall, bool recovery = false) {
  const float x = std::sin(heading), z = std::cos(heading);
  const auto ahead = [&](float d) { return Vec{bot.at.x + x * d, bot.at.y, bot.at.z + z * d}; };
  const Vec hit = wall.value_or(ahead(.7f));
  const float distance = Flat(bot.at, hit);
  if (!Good(hit) || distance > 1.65f || g_now < bot.jump_again || bot.vault.FailedHere(hit, g_now) ||
      bot.work_since || bot.tool >= 0 || bot.charge != Bot::kNoCharge || g_now < bot.grenade_until) return false;
  const bool stranded = recovery && bot.travel.Stranded(g_now);
  const auto drop = VaultAttempt::LandingDrop(bot.at.y, distance, wall.has_value(), stranded, [&](float d) {
    return JumpFloor(bot, ahead(d), VaultAttempt::kMaxDrop + .1f, -.9f);
  });
  const Vec over = ahead(distance + .85f);
  if (!drop || !JumpHeadroom(bot) || ObstacleAt(bot, over, .98f) || ObstacleAt(bot, ahead(distance + 2.4f), 1.55f) ||
      !BodyClear({bot.at.x, bot.at.y + .8f, bot.at.z}, {over.x, bot.at.y + .8f, over.z})) return false;
  if (recovery || *drop > 1.1f || (bot.on < bot.way.size() && Flat(bot.leg, hit) < 1.5f)) {
    // Replan from the landing, not a waypoint on the floor we just left.
    NewWay(bot);
    bot.entry = -1;
    bot.trail = {};
    bot.no_way = 0;
  }
  bot.vault = {hit, g_now + 4, heading, g_now + .65};
  bot.jump = true;
  bot.was_at = bot.progress_at = 0;
  if ((recovery || *drop > 1.1f) && g_walk.vault_logs < 32) {
    ++g_walk.vault_logs;
    REXLOG_INFO("[Bots] {} jumping {} at {:.1f} {:.1f} {:.1f}, drop {:.1f}m", IndexOf(bot),
                wall ? "low wall" : "ledge", bot.at.x, bot.at.y, bot.at.z, *drop);
  }
  return true;
}

// A detour or pending path can bypass AvoidObstacle entirely. Check one
// direction at a time for a low wall or a bare lip before giving up.
bool RecoverLedge(Bot& bot, float& heading) {
  if (!bot.has_goal || bot.enemy || bot.work_since || bot.recovery.reposition || bot.fence.until ||
      bot.tool >= 0 || bot.charge != Bot::kNoCharge || g_now < bot.grenade_until ||
      g_now < bot.jump_again || std::abs(bot.fall) > 2 || Far(bot.at, bot.goal) <= 3) return false;
  auto& travel = bot.travel;
  const auto offset = travel.NextProbe(bot.at, g_now);
  if (!offset) return false;
  const float angle = Heading(bot.at, bot.goal) + (IndexOf(bot) % 2 ? *offset : -*offset);
  const auto ahead = [&](float d) {
    return Vec{bot.at.x + d * std::sin(angle), bot.at.y, bot.at.z + d * std::cos(angle)};
  };
  const bool approach = std::abs(*offset) < 1.f;
  if (std::abs(*offset) <= 1.5f) {
    Vec hit;
    const Vec end = ahead(1.65f);
    const bool wall = ObstacleAt(bot, end, .65f, &hit) || ObstacleAt(bot, end, kShinHeight, &hit);
    if (Vault(bot, angle, wall ? std::optional{hit} : std::nullopt, true)) {
      heading = angle;
      return true;
    }
    // The edge may still be outside jumping range. Walk closer on
    // supported ground and measure again from the actual takeoff point.
    const float depth = travel.Stranded(g_now) ? VaultAttempt::kMaxDrop : VaultAttempt::kWalkDrop;
    if (approach && (wall || !JumpFloor(bot, ahead(3.f), depth, .35f))) return false;
  }
  if (!approach && g_now < travel.sidestep_at) return false;
  Vec from = bot.at;
  for (float d : {.7f, 1.4f, 2.1f}) {
    if (approach && d > 1.4f) break;
    Vec next = ahead(d);
    if (!FloorStep(from, next)) return false;
    from = next;
  }
  // Give Walk the checked approach or sidestep as a short route.
  NewWay(bot);
  bot.entry = -1;
  bot.approach_off = std::max(bot.approach_off, g_now + 1);
  bot.way.push_back(from);
  bot.partial = true;
  if (!approach) travel.sidestep_at = g_now + 3;
  return false;
}

// The walking grid and FloorStep cannot connect a rooftop to the street.
// Probe one direction at a time even while a route or detour is pending.
bool LeaveRoof(Bot& bot, float& heading) {
  auto& roof = bot.roof;
  if (g_now < roof.until || (roof.jumped && bot.fall < -1.f)) {
    heading = g_now >= roof.until && bot.has_goal ? Heading(bot.at, bot.goal) : roof.heading;
    return true;
  }
  roof.jumped = false;
  const bool stalled = bot.travel.since >= 0 && g_now - bot.travel.since > 2;
  if (!bot.has_goal || bot.at.y - bot.goal.y < RoofExit::kMinDrop || g_now < roof.probe_at ||
      g_now < bot.jump_again || std::abs(bot.fall) > 2 || bot.work_since || bot.recovery.reposition ||
      bot.charge != Bot::kNoCharge || bot.fence.until || bot.tool >= 0 || g_now < bot.grenade_until ||
      bot.errand != Bot::kNothing) return false;
  // A route to a distant ladder is not proof we can get past this wall.
  if (!stalled && (bot.ladder_exit >= 0 || bot.approach >= 0 ||
      (!bot.recovery.active && !bot.stuck && !bot.partial && bot.on < bot.way.size()))) return false;

  roof.probe_at = g_now + .18;
  ++roof.probes;
  constexpr float angles[] = {0.f, .65f, -.65f, 1.25f, -1.25f, 1.9f, -1.9f, 2.5f, -2.5f, kPi};
  const float side = IndexOf(bot) % 2 ? 1.f : -1.f;
  const float angle = Heading(bot.at, bot.goal) + side * angles[roof.direction % std::size(angles)];
  const auto landing = [&](Vec p) { return JumpFloor(bot, p, 100, RoofExit::kMinDrop); };
  const auto clear = [&](Vec from, Vec to) {
    ++roof.landings;
    // Check the jump at the wall, not a standing soldier's entire width
    // suspended five to eight metres out over the street.
    const Vec over{from.x + 1.8f * std::sin(angle), from.y, from.z + 1.8f * std::cos(angle)};
    return Ray({from.x, from.y + .3f, from.z}, {from.x, from.y - .85f, from.z}, 0x18, nullptr, nullptr, bot.soldier) &&
           JumpHeadroom(bot) && !ObstacleAt(bot, over, 1.15f) && !ObstacleAt(bot, to, 1.55f);
  };
  const auto lip = [&](Vec from, Vec to) {
    ++roof.clearances;
    if (ObstacleAt(bot, to, .65f) || ObstacleAt(bot, to, kShinHeight)) return true;
    Vec normal;
    return Ray({to.x, from.y + .65f, to.z}, {to.x, from.y - RoofExit::kMinDrop, to.z},
               0x18, nullptr, &normal, bot.soldier) && normal.y < kFlatEnough;
  };
  const auto move = RoofExit::Probe(bot.at, bot.goal, angle, landing, clear, lip, FloorStep);
  if (move == RoofExit::kNone) {
    ++roof.direction;
    return false;
  }
  NewWay(bot);
  bot.entry = -1;
  bot.trail = {};
  bot.no_way = 0;
  roof.heading = heading = angle;
  roof.jumped = move == RoofExit::kJump;
  roof.until = g_now + (roof.jumped ? 1.25 : .18);
  // A clear step on the mesh can still be blocked by the crowd at spawn.
  // Don't keep picking the same approach while pinned in place.
  if (roof.jumped || (stalled && Flat(bot.travel.anchor, bot.at) < .5f)) ++roof.direction;
  if (roof.jumped) {
    roof.chute_requested = false;
    bot.jump = true;
  }
  return true;
}

// Probe only when moving. A short wall can be vaulted. At a tall
// obstruction keep one world-space heading long enough to clear a corner,
// even if a replacement path arrives while the bot is moving sideways.
void AvoidObstacle(Bot& bot, float& heading, float left) {
  if (bot.fence.until) return;
  if (g_now < bot.trail.until && bot.trail.Reenters(bot.at, bot.leg) && CanDetour(bot)) {
    BeginDetour(bot);
    return;
  }
  if (g_now < bot.escape_until) {
    heading = bot.escape;
    return;
  }
  if (g_now < bot.probe_at || left < .8f || std::abs(bot.fall) > 4) return;
  bot.probe_at = g_now + Random(.12f, .21f);
  const auto ahead = [&](float angle, float length) {
    return Vec{bot.at.x + std::sin(angle) * length, bot.at.y, bot.at.z + std::cos(angle) * length};
  };
  // A solid wall needs sustained motion along its face. Keep the chosen
  // side until the route opens, even when the waypoint moves behind us.
  const bool following = g_now < bot.wall_until;
  Vec wall, hit;
  // A wall beyond a turn isn't blocking this leg. Probing past a doorway
  // used to send a soldier sideways just before he reached it.
  const float reach = std::min(Flat(bot.at, bot.leg), following ? 3.2f : 1.8f);
  const Vec probe_end = ahead(heading, reach);
  const bool blocked = ObstacleAt(bot, probe_end, .65f, &hit, &wall);
  // JumpHeight is 0.95. A tiny wall that stops the shin or chest and is open
  // above that is jumped. The fence probe used to shoot it first.
  Vec shin_hit;
  const bool shin_blocked = !blocked && ObstacleAt(bot, probe_end, kShinHeight, &shin_hit);
  const bool low = (blocked || shin_blocked) && !ObstacleAt(bot, probe_end, 1.15f) && !ObstacleAt(bot, probe_end, 1.55f);
  // A clear chest ray can lead straight into a pool. Follow the rim in a
  // consistent direction, allowing deliberate descents to a lower waypoint.
  if (!blocked && !shin_blocked && bot.approach < 0 && bot.leg.y >= bot.at.y - 1.6f &&
      std::ranges::any_of(g_walk.passages, [&](const auto& p) {
        return std::abs(p.route.exit.y - bot.at.y) < 0.9f && Flat(bot.at, p.route.exit) < 22;
      })) {
    const auto supported = [&](float angle, float distance) {
      const float x = bot.at.x + distance * std::sin(angle), z = bot.at.z + distance * std::cos(angle);
      Vec normal;
      return Ray({x, bot.at.y + 0.65f, z}, {x, bot.at.y - 1.6f, z}, 0x18, nullptr, &normal, bot.soldier) &&
             normal.y >= kFlatEnough;
    };
    if (!supported(heading, std::min(Flat(bot.at, bot.leg), 2.8f))) {
      if (g_now >= bot.edge_until) bot.edge_side = IndexOf(bot) % 2 ? 1.f : -1.f;
      for (float side : {bot.edge_side, -bot.edge_side}) {
        for (float offset : {0.75f, 1.2f, 1.65f, 2.1f}) {
          const float angle = Turn(heading + side * offset);
          if (!supported(angle, 3.2f) || !supported(angle, 1.5f) || ObstacleAt(bot, ahead(angle, 3.2f), .75f)) continue;
          bot.edge_side = side;
          bot.edge_until = g_now + 1.6;
          bot.escape = heading = angle;
          bot.escape_until = g_now + 0.32;
          return;
        }
      }
    }
  }
  // Approach before jumping. If the same obstacle is still in the way
  // after landing, try a breach or detour instead of jumping in place.
  if (!blocked && !shin_blocked) {
    bot.wall_until = 0;
    return;
  }
  if (low) {
    const Vec obstacle = blocked ? hit : shin_hit;
    const bool failed = bot.vault.FailedHere(obstacle, g_now);
    if (Flat(bot.at, obstacle) > 1.65f || (!failed && g_now < bot.jump_again) || Vault(bot, heading, obstacle)) return;
    if (CanDetour(bot)) {
      if (failed && TryFence(bot, true)) return;
      bot.stuck = std::max(1, bot.stuck);
      BeginDetour(bot);
      return;
    }
  }
  if (blocked && Good(hit) && Good(wall) && std::hypot(wall.x, wall.z) > 0.5f) {
    if (!low && CanDetour(bot) && TryFence(bot, following || bot.stuck > 0)) return;
    if ((following || bot.stuck || g_now < bot.trail.until) && Flat(hit, bot.leg) > .2f && CanDetour(bot)) {
      // The far side of a wall may be a perfectly good route. Penalize
      // repeated approaches on this side, not a cell through the wall.
      if (g_walk.stairs && std::ranges::any_of(bot.dead_ends, [&](const Bot::DeadEnd& dead) {
            return g_now < dead.until && Far(dead.at, bot.at) < 1.5f && Far(dead.blocked, bot.leg) < 1;
          }) && !NearRide(hit) && !ThinSheet(hit, wall, bot.soldier) && !BodyClear(bot.at, bot.leg))
        ObserveRoute(bot.at, false, -2);
      BeginDetour(bot);
      return;
    }
    const float normal = std::atan2(wall.x, wall.z);
    const float tangent = Turn(normal + kPi / 2);
    if (!following) {
      const float toward = Turn(Heading(bot.at, bot.leg) - tangent);
      const float bias = DetourValue(bot.at, tangent) - DetourValue(bot.at, tangent + kPi);
      bot.wall_side = std::cos(toward) + bias >= 0 ? 1.f : -1.f;
    }
    // A little outward bias gives the shoulders room past corners.
    for (const float side : {bot.wall_side, -bot.wall_side}) {
      const float angle = Turn(normal + side * 1.41f);
      Vec mid{bot.at.x + std::sin(angle), bot.at.y, bot.at.z + std::cos(angle)};
      Vec end{bot.at.x + 2 * std::sin(angle), bot.at.y, bot.at.z + 2 * std::cos(angle)};
      if (!FloorStep(bot.at, mid) || !FloorStep(mid, end)) continue;
      bot.wall_side = side;
      bot.wall_until = g_now + 2;
      bot.escape = heading = angle;
      bot.escape_until = g_now + 0.42;
      return;
    }
    if (CanDetour(bot)) {
      BeginDetour(bot);
      return;
    }
  }
  const float prefer = bot.aside < 0 ? -1.f : 1.f;
  // Turn back only when both sides are closed. A random about-face is the wander.
  const float offsets_open[] = {0.88f, -0.88f, 1.55f, -1.55f, 2.2f, -2.2f};
  const float offsets_stuck[] = {0.88f, -0.88f, 1.55f, -1.55f, 2.2f, -2.2f, kPi};
  const float* offsets = bot.stuck >= 2 ? offsets_stuck : offsets_open;
  const int offset_count = bot.stuck >= 2 ? 7 : 6;
  for (int i = 0; i < offset_count; ++i) {
    const float offset = offsets[i];
    const float angle = Turn(heading + offset * prefer);
    if (ObstacleAt(bot, ahead(angle, 2.4f), .85f)) continue;
    const float x = bot.at.x + 2 * std::sin(angle), z = bot.at.z + 2 * std::cos(angle);
    Vec normal;
    if (!Ray({x, bot.at.y + 1, z}, {x, bot.at.y - 2, z}, 0x18, nullptr, &normal, bot.soldier) || normal.y < kFlatEnough) continue;
    bot.aside = offset > 0 ? prefer : -prefer;
    bot.escape = heading = angle;
    bot.escape_until = g_now + (bot.stuck ? 0.8 : 0.52);
    return;
  }
}

// The heading to walk, false: stay.
bool Walk(Bot& bot, float& heading, float& left) {
  left = Flat(bot.at, bot.goal);
  // A parked hull is not a walkable destination. Close the last few
  // metres on a checked approach instead of routing to its centre.
  if (bot.errand == Bot::kBoard && !bot.recovery.active) {
    const Ride* ride = RideOf(bot.errand_for);
    if (ride && left < Reach(*ride) + 6 && left > 2.5f && std::abs(bot.at.y - ride->at.y) < 3) {
      const float to = Heading(bot.at, ride->at);
      const float length = std::clamp(left - Reach(*ride) + .4f, .5f, 1.5f);
      Vec next{bot.at.x + length * std::sin(to), bot.at.y, bot.at.z + length * std::cos(to)};
      if (FloorStep(bot.at, next)) {
        if (bot.asked) NewWay(bot);
        bot.leg = next;
        bot.leg_left = left;
        heading = to;
        return true;
      }
    }
  }
  // Final approach must be closer than defibrillator reach.
  if (bot.has_goal && bot.errand == Bot::kRevive && left < 2.5f && std::abs(bot.goal.y - bot.at.y) < 1.1f) {
    if (bot.asked) NewWay(bot);
    bot.recovery = {};
    bot.leg = bot.goal;
    bot.leg_left = left;
    heading = Heading(bot.at, bot.goal);
    return left > (bot.revive_attempt ? .55f : .8f);
  }
  if (bot.has_goal && !bot.recovery.active && FailedWorkSpot(bot, bot.at) && CanDetour(bot)) {
    NewWay(bot);
    BeginDetour(bot, true);
    return false;
  }
  if (!bot.has_goal || (!bot.recovery.reposition && left < (bot.work ? 1.1f : 1.5f) &&
      std::abs(bot.goal.y - bot.at.y) < (bot.work ? 1.5f : 2.2f) &&
      (!bot.goal_entity || bot.duty != Duty::kObjective || bot.work_since ||
       ObjectiveInReach(bot.at, bot.goal, bot.goal_kind == Goal::kFlag)))) {
    if (bot.asked) NewWay(bot);
    bot.recovery = {};
    bot.trail = {};
    bot.approach = -1;
    return false;
  }
  // Even a connected approach can still lead back to the same wall.
  const bool track_exit = bot.recovery.route.open.empty();
  if ((bot.errand == Bot::kNothing || bot.errand == Bot::kBoard) && !bot.work_since &&
      !bot.recovery.reposition && !bot.recovery.escaping && track_exit &&
      !bot.fence.until && bot.charge == Bot::kNoCharge && std::abs(bot.fall) < 3 &&
      int(bot.on) != bot.ladder_exit && bot.trail.Record(bot.at, g_now)) {
    NewWay(bot);
    bot.entry = -1;
    bot.leg = bot.goal;
    BeginDetour(bot);
    bot.recovery.route.trail = bot.trail.WayOut();
    return false;
  }
  if (bot.recovery.active) {
    if (RecoverWalk(bot, heading)) return true;
    if (bot.recovery.active) return false;
  }
  if (bot.fence.until) {
    heading = Heading(bot.at, bot.fence.at);
    return true;
  }
  Vec to = bot.goal;
  const bool objective = bot.goal_entity && bot.duty == Duty::kObjective;
  Approach* a = objective && left < 400 ? ApproachTo(bot.goal) : nullptr;
  if (bot.approach >= 0 && (!a || g_now < bot.approach_off || size_t(bot.approach) >= a->nodes.size() ||
      Far(bot.at, a->nodes[size_t(bot.approach)].at) > 5)) bot.approach = -1;
  if (a) {
    // Follow decreasing route cost, even when the exit is behind us.
    if (bot.approach < 0 && left < Approach::kFar + 2 && g_now >= bot.approach_off) {
      const int here = a->At(bot.at);
      if (here >= 0) {
        NewWay(bot);
        bot.approach = here;
      }
    }
    if (bot.approach >= 0) {
      bot.no_way = 0;
      bot.entry = -1;
      const auto& node = a->nodes[size_t(bot.approach)];
      const bool arrived = bfbc2::bot_navigation::AtStep(bot.at, node.at);
      if (arrived && node.climb >= 0 && node.next >= 0 && bot.charge == Bot::kNoCharge) {
        const Ladder& l = a->ladders[size_t(node.climb)];
        bot.climb.Begin({l, l.Point(0.9f, node.at.y), a->nodes[size_t(node.next)].at}, g_now, true);
        return true;
      }
      if (arrived && node.jump && g_now >= bot.jump_again) bot.jump = true;
      const int next = bfbc2::bot_navigation::FollowApproach(a->nodes, bot.approach, bot.at, BodyClear);
      if (next != bot.approach) {
        bot.approach = next;
        bot.probe_at = bot.escape_until = bot.wall_until = 0;
      }
      const auto& step = a->nodes[size_t(next)];
      const bool last = arrived && node.next < 0;
      bot.leg = last ? bot.goal : step.at;
      bot.leg_left = step.cost + Flat(bot.at, bot.leg);
      if (last && !ObjectiveInReach(bot.at, bot.goal, bot.goal_kind == Goal::kFlag) && CanDetour(bot)) {
        BeginDetour(bot);
        return false;
      }
      heading = Heading(bot.at, bot.leg);
      left = std::max(left, step.cost);
      AvoidObstacle(bot, heading, std::max(left, 2.f));
      return !bot.recovery.active;
    }
    // Inside the survey but off its paths (e.g. in a container), find a
    // connection from this floor before heading back to the distant rim.
    if (a->ready && !a->nodes.empty() && left < Approach::kFar - 1 && bot.on >= bot.way.size() &&
        g_now >= bot.approach_off && CanDetour(bot)) {
      bot.leg = bot.goal;
      BeginDetour(bot);
      return false;
    }
    if (a->ready && !a->rim.empty()) {
      // From farther away: to the edge of these places from which the whole way is short.
      if (bot.entry < 0 || size_t(bot.entry) >= a->nodes.size()) {
        float least = std::numeric_limits<float>::max();
        for (const int i : a->rim) {
          const auto& node = a->nodes[size_t(i)];
          float cost = Flat(bot.at, node.at) + 2 * std::abs(bot.at.y - node.at.y) + node.cost;
          if (g_walk.stairs && RouteNode(node.at, false) < 0) cost += 8;
          for (const auto& dead : bot.dead_ends)
            if (g_now < dead.until) cost += 3 * std::max(0.f, 8.f - Far(node.at, dead.blocked));
          if (cost < least) least = cost, bot.entry = i;
        }
        NewWay(bot);
        if (bot.no_way) bot.way_again = g_now + 0.5;
      }
      if (bot.entry >= 0) to = a->nodes[size_t(bot.entry)].at;
    }
  }
  KeepWay(bot, false, Flat(bot.at, to), to);
  const size_t before = bot.on;
  while (bot.on < bot.way.size() && int(bot.on) != bot.ladder_exit) {
    const Vec step = bot.way[bot.on];
    const bool reached = Flat(bot.at, step) < .45f && std::abs(bot.at.y - step.y) < 1.2f;
    if (!reached && (bot.on + 1 >= bot.way.size() || int(bot.on + 1) == bot.ladder_exit ||
        !bfbc2::bot_navigation::OnNextLeg(bot.at, step, bot.way[bot.on + 1], BodyClear))) break;
    ++bot.on;
    bot.progress_at = bot.escape_until = bot.wall_until = bot.probe_at = 0;
  }
  if (bot.on != before && bot.on == bot.way.size() && bot.partial &&
      (!bot.asked || nav_path_waiting(IndexOf(bot)))) {
    KeepWay(bot, false, Flat(bot.at, to), to);
  }
  if (bot.asked && bot.on >= bot.way.size()) {
    // A fence or step just outside spawn can prevent even a short grid
    // stride. Don't wait behind a long search to deal with it.
    if (g_now - bot.asked_at < .35 || g_now < bot.probe_at || bot.work_since || std::abs(bot.fall) > 3) return false;
    bot.leg = to;
    bot.leg_left = Flat(bot.at, to);
    heading = Heading(bot.at, to);
    bot.probe_at = g_now + .4;
    const Vec end{bot.at.x + std::sin(heading) * 1.65f, bot.at.y, bot.at.z + std::cos(heading) * 1.65f};
    Vec hit;
    if ((!ObstacleAt(bot, end, .65f, &hit) && !ObstacleAt(bot, end, kShinHeight, &hit)) ||
        (!Vault(bot, heading, hit) && !TryFence(bot, true))) return false;
    if (bot.asked) nav_cancel_path(IndexOf(bot));
    bot.asked = false;
    bot.way.clear();
    bot.on = 0;
    bot.partial = false;
    bot.way_again = g_now + .6;
    return true;
  }
  if (bot.on && bot.on == bot.way.size()) {
    // Phoenix ends at a snapped cell, not necessarily at the requested
    // entrance. Do not keep requesting the cell we are already standing on.
    if (objective && Far(bot.at, to) > 3 && CanDetour(bot)) {
      bot.leg = to;
      BeginDetour(bot);
      return false;
    }
  }
  bot.leg = bot.on < bot.way.size() ? bot.way[bot.on] : to;
  bot.leg_left = Far(bot.at, bot.leg);
  heading = Heading(bot.at, bot.leg);
  AvoidObstacle(bot, heading, std::max(left, bot.leg_left));
  return !bot.recovery.active;
}

// What a kit is for: who is down, what is broken, who has nothing left. True while it stands and works.
bool Help(Bot& bot, bool danger, float left, bool holding_flag) {
  const int defib = bot.second == Tool::kDefibrillator ? 2 : bot.fifth == Tool::kDefibrillator ? 5 : -1;
  // What it walks to
  if (bot.errand != Bot::kNothing) {
    if (g_now > bot.errand_until) {
      if (bot.errand == Bot::kBoard) bot.no_ride = g_now + Random(8, 15);
      EndErrand(bot);
      return false;
    }
    Vec there;
    uint32_t body = 0;
    float reach = 0;
    if (bot.errand == Bot::kRevive) {
      const Someone* one = PlayerOf(bot.errand_for);
      if (one && one->soldier && one->team == bot.team && bot.revive_attempt &&
          g_now - bot.revive_attempt < 2 && Far(one->at, bot.goal) < 3) {
        static int observed = 0;
        if (observed++ < 16) REXLOG_INFO("[Bots] team {} player {} alive near defib site after {:.2f}s",
                                         bot.team, bot.errand_for, g_now - bot.revive_attempt);
      }
      if (!one || one->soldier || one->revive_until <= g_now || one->team != bot.team || defib < 0) return EndErrand(bot), false;
      there = one->at;
      body = one->body;
      // Let the first shock finish. Step closer for the retry, but do
      // not lose the whole rescue window if debris blocks the approach.
      const double since = g_now - bot.revive_attempt;
      reach = bot.revive_attempt && since > 1.05 && since < 1.85 ? .8f : 1.15f;
      if (bot.tool == defib) {
        if (Flat(bot.at, there) > reach || std::abs(bot.at.y - there.y) > 1.1f)
          PutAway(bot);
        else
          bot.tool_at = {there.x, there.y + .3f, there.z};
      }
    } else {
      const Ride* ride = RideOf(bot.errand_for);
      const bool blast = bot.errand == Bot::kBlast;
      if (!ride || ride->health <= 0 || (blast ? !ride->team || ride->team == bot.team || ride->speed > 4 : ride->team && ride->team != bot.team)) return EndErrand(bot), false;
      if (bot.errand == Bot::kBoard && ride->who[size_t(bot.errand_seat)]) return EndErrand(bot), false;
      if (bot.errand == Bot::kRepair && ride->health > ride->whole * 0.97f) return EndErrand(bot), false;
      there = ride->at;
      reach = bot.errand == Bot::kBoard ? Reach(*ride) : std::max(Reach(*ride) - 1, 3.5f);
    }
    if (Flat(there, bot.goal) > (bot.errand == Bot::kRevive ? 0.25f : 2.f)) {
      bot.goal = there;
      if (!bot.asked) NewWay(bot);
    }
    if (Flat(bot.at, there) > reach || std::abs(bot.at.y - there.y) > (bot.errand == Bot::kRevive ? 1.1f : 4.f)) return false;
    if (bot.errand == Bot::kBoard) {
      if (g_now < bot.ride_check) return false;
      const uint32_t vehicle = bot.errand_for;
      if (Call(&sub_82CAE5D0, {vehicle, bot.player, uint32_t(bot.errand_seat)}) & 0xFF) Call(&sub_82C2CEA8, {bot.player, vehicle, uint32_t(bot.errand_seat)});
      if (g_match.carrier && g_match.carrier_logs++ < 24)
        REXLOG_INFO("[Carrier] {} seat {} {}", Text(Word(vehicle + 0xC) + 0xC), bot.errand_seat,
                    Word(bot.player + kVehicle) == vehicle ? "boarded" : "entry refused");
      if (Word(bot.player + kVehicle) != vehicle) {
        // The engine can refuse a seat at the edge of the boarding radius.
        // Retain the reservation and close the gap before trying again.
        if (Flat(bot.at, there) > 2.5f && bot.errand_until > g_now + .3) {
          bot.errand_until = std::min(bot.errand_until, g_now + 2.);
          bot.ride_check = g_now + .25;
          return false;
        }
        bot.no_ride = g_now + 8;
      }
      EndErrand(bot);
      return true;
    }
    if (bot.errand == Bot::kBlast) {
      if (bot.tool >= 0) return false;
      const uint32_t vehicle = bot.errand_for;
      EndErrand(bot);
      bot.goal_until = g_now + 20;
      bot.has_goal = false;
      bot.charge = Bot::kPlace;
      bot.charge_on = vehicle;
      bot.charge_at = {there.x, there.y + 1, there.z};
      bot.charges = 0;
      bot.charge_flies = bot.charge_fired = false;
      bot.charge_since = bot.charge_step = g_now;
      bot.tool_taken = 0;
      return true;
    }
    if (bot.errand == Bot::kRevive) {
      if (bot.tool < 0 && g_now >= bot.revive_again) {
        const Vec target{there.x, there.y + 0.3f, there.z};
        if (Ray({bot.at.x, bot.at.y + 1.3f, bot.at.z}, target, 0x18, nullptr, nullptr, bot.soldier, body)) {
          EndErrand(bot);
          bot.errand_look = g_now + 0.6;
          return false;
        }
        if (UseTool(bot, defib, target, 0.55f)) bot.revive_again = g_now + 1.25;
      }
      return true;
    }
    if (bot.tool < 0) UseTool(bot, 5, {there.x, there.y + 0.9f, there.z}, 4.f);
    return true;
  }
  if (bot.recovery.active || bot.tool >= 0 || bot.charge != Bot::kNoCharge || g_now < bot.errand_look || (bot.work && left < 30)) return false;
  if (defib >= 0) {
    bot.errand_look = g_now + Random(0.18f, 0.35f);
    const Someone* closest = nullptr;
    float best = holding_flag ? 5.f : danger ? 7.f : 24.f;
    for (const Someone& one : g_match.all) {
      if (one.soldier || one.revive_until <= g_now || one.team != bot.team || one.player == bot.player) continue;
      const float distance = Far(bot.at, one.at);
      if (distance >= best || std::max(g_now + distance / 5.f, bot.revive_again) + .45 >= one.revive_until || std::abs(bot.at.y - one.at.y) > 3.f) continue;
      if (std::ranges::any_of(g_bots, [&](const Bot& other) {
            return other.state == Bot::kAlive && other.errand == Bot::kRevive && other.errand_for == one.player && other.errand_until > g_now;
          })) continue;
      best = distance;
      closest = &one;
    }
    if (closest) {
      SetErrand(bot, Bot::kRevive, closest->player, closest->at, float(closest->revive_until - g_now));
      return false;
    }
  }
  if (danger || holding_flag) return false;
  if (defib < 0) bot.errand_look = g_now + Random(0.8f, 1.4f);
  if (bot.fifth == Tool::kRepair) {
    for (const Ride& ride : g_match.rides) {
      if (ride.health <= 0 || ride.whole <= 0 || ride.health > ride.whole * 0.8f || ride.team != bot.team || Far(bot.at, ride.at) > 30) continue;
      SetErrand(bot, Bot::kRepair, ride.entity, ride.at, 25);
      return false;
    }
  }
  if (g_now >= bot.fifth_again && (bot.fifth == Tool::kMedkit || bot.fifth == Tool::kAmmo)) {
    for (const Someone& one : g_match.all) {
      if (!one.soldier || one.team != bot.team || one.vehicle || Far(bot.at, one.at) > 7) continue;
      const bool me = one.player == bot.player;
      // How many rounds somebody has left is not looked at: a box now and then where some of them are.
      if (bot.fifth == Tool::kMedkit ? one.health > (me ? 55.f : 70.f) : me) continue;
      const float to = me ? -bot.yaw : Heading(bot.at, one.at), far = me ? 1.5f : std::clamp(Flat(bot.at, one.at), 1.5f, 5.f);
      if (UseTool(bot, 5, {bot.at.x + std::sin(to) * far, bot.at.y + 0.6f, bot.at.z + std::cos(to) * far}, 0.25f)) bot.fifth_again = g_now + Random(25, 50);
      return false;
    }
  }
  if (bot.second == Tool::kMine && g_now >= bot.second_again && left < 12) {
    const float to = -bot.yaw;
    if (UseTool(bot, 2, {bot.at.x + std::sin(to) * 1.6f, bot.at.y, bot.at.z + std::cos(to) * 1.6f}, 0.25f)) bot.second_again = g_now + Random(35, 70);
  }
  return false;
}

// Where shells may fall: one of the enemy's who stands or drives slowly, is in sight, has only sky over him and none of
// its own side around him.
void CallShells(Bot& bot) {
  if (g_now < bot.second_again) return;
  bot.second_again = g_now + Random(1.2f, 2.f);
  if (bot.enemy && g_now - bot.enemy_seen < 2 && Far(bot.at, bot.enemy_at) < 45) return;
  const Vec eye{bot.at.x, bot.at.y + 1.6f, bot.at.z};
  std::vector<std::pair<float, const Someone*>> near;
  for (const Someone& one : g_match.all) {
    if (!one.soldier || !one.team || one.team == bot.team) continue;
    const Ride* ride = RideOf(one.vehicle);
    if (ride && (ride->speed > 3 || ride->kind == Ride::kHeli)) continue;
    const float far = Far(bot.at, one.at);
    if (far > 45 && far < 300) near.push_back({far * (ride ? 0.4f : 1.f), &one});
  }
  std::ranges::sort(near, {}, &std::pair<float, const Someone*>::first);
  if (near.size() > 4) near.resize(4);
  for (const auto& [cost, whom] : near) {
    const Vec at = whom->at;
    if (std::ranges::any_of(g_match.all, [&](const Someone& one) { return one.soldier && one.team == bot.team && Flat(one.at, at) < 14; })) continue;
    const Vec over{at.x, at.y + 1.2f, at.z};
    if (Ray(eye, over, 0x1A, nullptr, nullptr, bot.soldier, whom->vehicle) || Ray({at.x, at.y + 2.5f, at.z}, {at.x, at.y + 60, at.z}, 0x1A, nullptr, nullptr, whom->vehicle)) continue;
    // Its key is held for 2.6 s (mortarstrike_firing), then it is called.
    if (UseTool(bot, 2, {at.x, at.y + 0.2f, at.z}, 3.f)) bot.second_again = g_now + Random(50, 80);
    return;
  }
}

// Where to aim a rocket or a grenade of a launcher at a vehicle: where it will be, and above it.
Vec Ahead(const Bot& bot, const Ride& ride) {
  const bool rocket = bot.second == Tool::kRocket;
  const float speed = rocket ? 140.f : 75.f, far = Far(bot.at, ride.at), time = std::min(far / speed, 1.2f);
  const bool goes = ride.speed > 1.5f && ride.speed < 90;
  return {ride.at.x + (goes ? ride.moves.x * time : 0), ride.at.y + 1.1f + (goes ? ride.moves.y * time : 0) + Over(far, speed, rocket ? 0.35f : 1.f),
          ride.at.z + (goes ? ride.moves.z * time : 0)};
}

// An enemy's vehicle for a rocket, for its C4, for shells. stays: it holds a flag, and only shoots from there.
void Hunt(Bot& bot, bool stays) {
  if (bot.second == Tool::kNone && g_now >= bot.second_again) {
    bot.second_again = g_now + 4;
    if (IsC4(FiringOf(bot.soldier, 2))) bot.second = Tool::kC4;  // the kit's own
    return;
  }
  if (bot.tool >= 0 || bot.charge != Bot::kNoCharge) return;
  if (stays && bot.second != Tool::kRocket && bot.second != Tool::kLauncher) return;
  if (bot.second == Tool::kMortar && bot.errand == Bot::kNothing && !bot.work) return CallShells(bot);
  if (bot.second == Tool::kC4 && bot.errand == Bot::kNothing && !(bot.work && Flat(bot.at, bot.goal) < 30) && g_now >= bot.second_again) {
    bot.second_again = g_now + Random(0.8f, 1.3f);
    for (const Ride& ride : g_match.rides) {
      if (!ride.team || ride.team == bot.team || ride.health <= 0 || ride.speed > 1.5f || Far(bot.at, ride.at) > 34 || std::abs(ride.at.y - bot.at.y) > 5) continue;
      if (std::ranges::any_of(g_bots, [&](const Bot& other) { return other.charge_on == ride.entity && other.charge != Bot::kNoCharge; })) continue;
      if (std::ranges::any_of(g_bots, [&](const Bot& other) { return other.errand == Bot::kBlast && other.errand_for == ride.entity; })) continue;
      return SetErrand(bot, Bot::kBlast, ride.entity, ride.at, 13);
    }
    return;
  }
  if ((bot.second != Tool::kRocket && bot.second != Tool::kLauncher) || bot.tool >= 0 || g_now < bot.second_again) return;
  bot.second_again = g_now + 0.6;
  const float reach = bot.second == Tool::kRocket ? 130.f : 70.f;
  const Vec eye{bot.at.x, bot.at.y + 1.6f, bot.at.z};
  for (const Ride& ride : g_match.rides) {
    if (!ride.team || ride.team == bot.team || ride.health <= 0) continue;
    if (bot.second == Tool::kLauncher && ride.kind == Ride::kHeli) continue;
    const float far = Far(bot.at, ride.at);
    if (far > reach || far < 9) continue;
    const Vec at{ride.at.x, ride.at.y + 1.1f, ride.at.z};
    // What the ray meets close to it is a part of it or of who sits in it.
    Vec hit;
    if (Ray(eye, at, 0xA, &hit, nullptr, bot.soldier, ride.entity) && Far(hit, at) > 4.5f) continue;
    if (FriendBetween(bot, eye, at) || (g_match.protect_team && !ClearOfTeam(bot, at, 8.f))) continue;
    if (UseTool(bot, 2, Ahead(bot, ride), 0.2f)) {
      bot.tool_on = ride.entity;
      bot.second_again = g_now + Random(6, 10);
      static int said = 0;
      if (said++ < 12) REXLOG_INFO("[Bots] {} of team {} shoots at a vehicle (kind {}), {:.0f} m", bot.second == Tool::kRocket ? "a rocket" : "a launcher", bot.team, int(ride.kind), far);
    }
    return;
  }
}

// ---- In a vehicle

struct Gun {
  Vec at, front;
  bool there = false;
};
// Check the barrel itself, including while a turret is turning or an
// aircraft is partway through a salvo. Aim error can put a teammate in
// the shot even when the line to the selected enemy is clear.
bool SafeMountedShot(const Bot& bot, const Gun& gun, float range, const Vec& impact, float blast) {
  if (!g_match.protect_team) return true;
  const Vec end{gun.at.x + gun.front.x * range, gun.at.y + gun.front.y * range, gun.at.z + gun.front.z * range};
  if (FriendBetween(bot, gun.at, end)) return false;
  return !blast || (ClearOfTeam(bot, impact, blast) && ClearOfTeam(bot, end, blast));
}

// The weapon that a seat fires (its places +0xFC, which one +0xF4) as it stands in the world: a part's own axes come
// after those of its thing, 64 bytes each.
Gun GunOf(const Ride& ride, int seat) {
  Gun gun;
  if (seat == 0 && ride.kind == Ride::kCar) return gun;  // what a jeep's driver of 1943 fires is the horn
  const uint32_t entry = Word(Word(ride.entity + 0x90) + 4 * uint32_t(seat));
  const uint32_t begin = entry ? Word(entry + 0xFC) : 0, end = entry ? Word(entry + 0x100) : 0, one = entry ? Word(entry + 0xF4) : 0;
  if (!begin || one >= 16 || begin + 4 * one + 4 > end) return gun;
  const uint32_t part = Word(begin + 4 * one), base = part ? Word(part + 0x24) : 0;
  if (!base) return gun;
  const uint32_t at = base + 0x50 * (Byte(base + 0xE) + 1) + 0x40 * Byte(part + 0x28);
  gun.front = {Real(at + 0x20), Real(at + 0x24), Real(at + 0x28)};
  gun.at = {Real(at + 0x30), Real(at + 0x34), Real(at + 0x38)};
  const float length = std::hypot(gun.front.x, gun.front.y, gun.front.z);
  gun.there = Good(gun.at) && std::isfinite(length) && std::abs(length - 1) < 0.1f && Far(gun.at, ride.at) < 15;
  return gun;
}

void GetOut(Bot& bot, const char* why) {
  if (!(Call(&sub_82C2A668, {bot.player, 0}) & 0xFF) && Word(bot.player + kVehicle) == bot.vehicle) {
    bot.wait_until = g_now + 1;  // no room there
    return;
  }
  static int said = 0;
  if (said++ < 12) REXLOG_INFO("[Bots] number {} gets out: {}", Word(bot.player + kNumber), why);
  bot.no_ride = g_now + Random(12, 30);
  bot.goal_until = 0;
  NewWay(bot);
}
void Ban(uint32_t vehicle, float time) { g_match.banned[vehicle] = g_now + time; }

// Whom its gun can reach.
void Spot(Bot& bot, const Ride& ride, const Vec& eye, bool big) {
  if (g_now < bot.look) return;
  bot.look = g_now + Random(0.25f, 0.4f);
  struct Target {
    float cost;
    uint32_t who, body;
    Vec at;
  };
  std::vector<Target> near;
  const float reach = big ? 260.f : 170.f;
  for (const Someone& one : g_match.all) {
    if (!one.soldier || one.vehicle || !one.team || one.team == bot.team) continue;
    if (const float far = Far(eye, one.at); far < reach * 0.8f) near.push_back({far, one.player, one.soldier, {one.at.x, one.at.y + 1.1f, one.at.z}});
  }
  for (const Ride& one : g_match.rides) {
    if (!one.team || one.team == bot.team || one.health <= 0) continue;
    if (const float far = Far(eye, one.at); far < reach) near.push_back({far * (big ? 0.5f : Armoured(one) ? 2.5f : 0.9f), one.entity, one.entity, {one.at.x, one.at.y + 1.2f, one.at.z}});
  }
  for (Target& one : near) one.cost *= one.who == bot.target ? 0.6f : 1.f;
  std::ranges::sort(near, {}, &Target::cost);
  LimitSightChecks(bot, near);
  for (const Target& one : near) {
    if (Ray(eye, one.at, 0xA, nullptr, nullptr, ride.entity, one.body)) continue;
    if (bot.target != one.who) {
      bot.target = one.who;
      bot.target_at = one.at;
      bot.target_speed = {};
      bot.enemy_since = g_now;
      bot.turn_sum = bot.raise_sum = 0;
    }
    bot.target_seen = g_now;
    return;
  }
  if (g_now - bot.target_seen > 2) bot.target = 0;
}
bool TargetNow(Bot& bot) {
  Vec at;
  if (const Someone* one = PlayerOf(bot.target)) {
    if (!one->soldier || !one->team || one->team == bot.team) return false;
    at = {one->at.x, one->at.y + 1.1f, one->at.z};
  } else if (const Ride* ride = RideOf(bot.target)) {
    if (!ride->team || ride->team == bot.team || ride->health <= 0) return false;
    at = {ride->at.x, ride->at.y + 1.2f, ride->at.z};
  } else {
    return false;
  }
  const float share = std::min(1.f, g_dt * 5) / std::max(g_dt, 0.001f);
  const auto speed = [&](float& kept, float now, float before) { kept += std::clamp((now - before) * share - kept * std::min(1.f, g_dt * 5), -5.f, 5.f); };
  speed(bot.target_speed.x, at.x, bot.target_at.x);
  speed(bot.target_speed.y, at.y, bot.target_at.y);
  speed(bot.target_speed.z, at.z, bot.target_at.z);
  bot.target_at = at;
  return true;
}

void Shoot(Bot& bot, const Ride& ride, int seat, Input& input) {
  const Gun gun = GunOf(ride, seat);
  if (!gun.there) return;
  // The driver of a tank has its main gun; what stands against tanks is as slow.
  const bool big = (ride.kind == Ride::kTank && seat == 0) || ride.kind == Ride::kRocketGun;
  const Vec eye{gun.at.x, gun.at.y + 0.3f, gun.at.z};
  Spot(bot, ride, eye, big);
  const bool has = bot.target && TargetNow(bot);
  if (!has) bot.target = 0;
  const float heading = std::atan2(gun.front.x, gun.front.z), raised = std::asin(std::clamp(gun.front.y, -1.f, 1.f));
  float to = ride.heading, up = 0;
  float far = 100;
  Vec impact = bot.target_at;
  if (has) {
    far = std::max(Far(gun.at, bot.target_at), 1.f);
    const float speed = ride.kind == Ride::kRocketGun ? 90.f : big ? 300.f : 600.f, time = far / speed;
    Vec at{bot.target_at.x + bot.target_speed.x * time, bot.target_at.y + bot.target_speed.y * time, bot.target_at.z + bot.target_speed.z * time};
    impact = at;
    if (big && ride.kind == Ride::kTank && far > 100) at.y += Over(far - 100, 300, 0.5f);
    if (g_now >= bot.miss_until) {
      const float settled = std::clamp(1.f - float(g_now - bot.enemy_since) * 0.2f, 0.3f, 1.f);
      std::normal_distribution<float> miss(0, TheSkill().miss * 0.5f * settled * kPi / 180);
      bot.miss_yaw = miss(g_random);
      bot.miss_pitch = miss(g_random) * 0.5f;
      bot.miss_until = g_now + Random(0.4f, 0.9f);
    }
    to = Heading(gun.at, at) + bot.miss_yaw;
    up = std::atan2(at.y - gun.at.y, std::max(Flat(gun.at, at), 0.5f)) + bot.miss_pitch;
  } else if (g_now - bot.target_seen < 4) {
    return;  // it may come back there
  }
  const float turn = Turn(to - heading), raise = up - raised;
  // The turning parts are pushed, not set: what is left over adds up until they follow a moving target.
  bot.turn_sum = std::abs(turn) < 0.15f ? std::clamp(bot.turn_sum + turn * g_dt * 4, -0.4f, 0.4f) : 0;
  bot.raise_sum = std::abs(raise) < 0.15f ? std::clamp(bot.raise_sum + raise * g_dt * 4, -0.4f, 0.4f) : 0;
  input.level[kRoll] = -(turn * 2.5f + bot.turn_sum);
  input.level[kPitch] = raise * 3.f + bot.raise_sum;
  bot.yaw = -to;
  bot.pitch = std::clamp(up, -1.2f, 1.2f);
  if (!has || g_now - bot.target_seen > 0.7 || g_now - bot.enemy_since < TheSkill().react) return;
  if (std::hypot(turn * std::cos(up), raise) > std::min(0.09f, 1.3f / far + 0.006f) || FriendBetween(bot, gun.at, bot.target_at)) return;
  if (!SafeMountedShot(bot, gun, far, impact, big ? 8.f : 0.f)) return;
  // A wall between the gun and the target is driven around, not shot.
  Vec wall_hit, wall_n;
  if (Ray(eye, bot.target_at, 0x18, &wall_hit, &wall_n, ride.entity) && Good(wall_hit) &&
      Flat(eye, wall_hit) + 1.6f < far && wall_n.y < 0.55f)
    return;
  if (big) {
    if (g_now >= bot.shot) {
      input.level[kFire] = 1;
      if (g_now > bot.shot + 0.25) bot.shot = g_now + Random(0.3f, 1.2f);
    }
  } else if (g_now < bot.fire_until) {
    input.level[kFire] = 1;
  } else if (g_now >= bot.pause_until) {
    input.level[kFire] = 1;
    bot.fire_until = g_now + Random(0.5f, 1.3f);
    bot.pause_until = bot.fire_until + Random(0.25f, 0.6f);
  }
}

// How fast it goes forward
void Move(Bot& bot, const Ride& ride) {
  if (const double time = g_now - bot.speed_at; time > 0.015) {
    if (time < 0.5) {
      const float speed = ((ride.at.x - bot.speed_from.x) * std::sin(ride.heading) + (ride.at.z - bot.speed_from.z) * std::cos(ride.heading)) / float(time);
      if (std::abs(speed) < 60) bot.speed += (speed - bot.speed) * 0.4f;
      const float rate = Turn(ride.heading - bot.was_heading) / float(time);
      if (std::abs(rate) < 6.f) bot.turn_rate += (rate - bot.turn_rate) * .35f;
    }
    bot.was_heading = ride.heading;
    bot.speed_from = ride.at;
    bot.speed_at = g_now;
  }
}

bool ClearLane(const Ride& ride, float heading, float distance) {
  const float x = std::sin(heading), z = std::cos(heading);
  const float half = bfbc2::bot_navigation::Footprint(ride.kind == Ride::kTank).width;
  const Vec end{ride.at.x + distance * x, ride.at.y, ride.at.z + distance * z};
  if (g_match.roads.Ahead(ride.at, end, half, g_now)) return false;
  for (const float side : {-half, 0.f, half}) {
    const Vec p{ride.at.x + side * z, ride.at.y + 1, ride.at.z - side * x};
    Vec face;
    if (Ray(p, {p.x + distance * x, p.y, p.z + distance * z}, 0x18, nullptr, &face, ride.entity) &&
        face.y < .6f) return false;
    if (Ray({p.x, p.y - .55f, p.z}, {p.x + distance * x, p.y - .55f, p.z + distance * z}, 0x18, nullptr, &face, ride.entity) &&
        face.y < .6f) return false;
    for (float d : {distance * .5f, distance}) {
      const Vec q{p.x + d * x, p.y, p.z + d * z};
      Vec floor, normal;
      if (!Ray(q, {q.x, q.y - 3.5f, q.z}, 0x1A, &floor, &normal, ride.entity) ||
          !Good(floor) || normal.y < .75f) return false;
    }
  }
  return true;
}

// Short, supported segments until the driving grid is available or
// when a disconnected patch has no route.
bool LocalDrive(Bot& bot, const Ride& ride) {
  if (g_now < bot.local_drive_at) return bot.local_clear;
  bot.local_drive_at = g_now + .3;
  bot.local_clear = false;
  const float goal_turn = Turn(Heading(ride.at, bot.goal) - ride.heading);
  const float toward = std::clamp(goal_turn, -0.65f, 0.65f);
  const float side_hint = bot.detour_side ? bot.detour_side : (toward < 0 ? -1.f : 1.f);
  for (const float offset : {toward, 0.f, side_hint * .68f, -side_hint * .68f, side_hint * 1.15f, -side_hint * 1.15f}) {
    const float x = std::sin(ride.heading + offset), z = std::cos(ride.heading + offset);
    const float range = std::abs(offset) < .35f ? 15.f : 9.f;
    if (!bfbc2::bot_navigation::ApproachesGoal(Flat(ride.at, bot.goal), goal_turn - offset, range)) continue;
    if (!ClearLane(ride, ride.heading + offset, range)) continue;
    if (std::abs(offset) >= .68f) bot.detour_side = offset > 0 ? 1.f : -1.f;
    bot.local_drive = {ride.at.x + x * range, ride.at.y, ride.at.z + z * range};
    bot.local_clear = true;
    break;
  }
  return bot.local_clear;
}

bfbc2::bot_navigation::Traffic RoadTraffic(const Ride& ride, float heading, float speed, const Ride*& blocker,
                                          bool reversing = false) {
  using namespace bfbc2::bot_navigation;
  const float x = std::sin(heading), z = std::cos(heading);
  const Hull self = Footprint(ride.kind == Ride::kTank);
  Traffic traffic;
  blocker = nullptr;
  for (const Ride& other : g_match.rides) {
    if (other.entity == ride.entity || other.health <= 0 || std::abs(other.at.y - ride.at.y) > 3 ||
        (other.kind != Ride::kCar && other.kind != Ride::kTank)) continue;
    const float dx = other.at.x - ride.at.x, dz = other.at.z - ride.at.z;
    const float alignment = std::cos(other.heading - heading);
    const auto conflict = TrafficAhead(self, Footprint(other.kind == Ride::kTank), speed, dx * x + dz * z,
                                       dx * z - dz * x, other.moves.x * x + other.moves.z * z,
                                       other.moves.x * z - other.moves.z * x, alignment, reversing);
    if (conflict.limit < traffic.limit) {
      traffic = conflict;
      blocker = &other;
    }
  }
  return traffic;
}

bool TankLane(const Ride& ride, float heading, float distance) {
  const Ride* blocker = nullptr;
  if (RoadTraffic(ride, heading, 4, blocker).limit < 5) return false;
  const float x = std::sin(heading), z = std::cos(heading);
  for (const Someone& one : g_match.all) {
    if (!one.soldier || one.vehicle || std::abs(one.at.y - ride.at.y) > 3) continue;
    const float dx = one.at.x - ride.at.x, dz = one.at.z - ride.at.z;
    const float along = dx * x + dz * z;
    if (along >= 0 && along < distance && std::abs(dx * z - dz * x) < 2.6f) return false;
  }
  return ClearLane(ride, heading, distance);
}

// A narrow, bullet-permeable sheet can be tried once at low speed. Check
// solid ground and the exit across the hull, not just a gap at the centre.
bool TryLightPanel(Bot& bot, const Ride& ride, Vec hit, Vec normal, float distance) {
  if (!g_match.destruction || g_now < bot.push_again || NearRide(hit, ride.entity) ||
      !ThinSheet(hit, normal, ride.entity)) return false;
  const float x = std::sin(ride.heading), z = std::cos(ride.heading);
  if (x * normal.x + z * normal.z > -.8f) return false;
  const float half = bfbc2::bot_navigation::Footprint(ride.kind == Ride::kTank).width;
  for (float side : {-half, 0.f, half}) {
    const Vec p{ride.at.x + z * side, ride.at.y + .8f, ride.at.z - x * side};
    const Vec past{p.x + x * (distance + .45f), p.y, p.z + z * (distance + .45f)};
    const Vec end{p.x + x * (distance + 4), p.y, p.z + z * (distance + 4)};
    if (Ray(p, end, 0x1A, nullptr, nullptr, ride.entity) || Ray(past, end, 0x18, nullptr, nullptr, ride.entity)) return false;
    for (const Vec& q : {past, end}) {
      Vec ground;
      if (!Ray(q, {q.x, q.y - 2.5f, q.z}, 0x1A, nullptr, &ground, ride.entity) || ground.y < .75f) return false;
    }
  }
  bot.pushing = hit;
  bot.push_until = g_now + 1.65;
  bot.push_again = g_now + 12;
  return true;
}

void BeginBypass(Bot& bot, const Ride& ride, float angle) {
  NewWay(bot);
  if (angle) bot.detour_side = angle > 0 ? 1.f : -1.f;
  bot.detour_heading = Turn(ride.heading + angle);
  bot.detour_from = ride.at;
  bot.detour_until = g_now + 3;
  bot.ahead_at = 0;
  bot.bypass = true;
}

bool Bypass(Bot& bot, const Ride& ride, float turn, float gap) {
  const float prefer = bot.detour_side ? bot.detour_side : (turn < 0 ? -1.f : 1.f);
  const float angle = bfbc2::bot_navigation::BypassTurn(prefer, gap, [&](float offset) {
    return TankLane(ride, ride.heading + offset, 12);
  });
  if (!angle) return false;
  BeginBypass(bot, ride, angle);
  return true;
}

bool CanPivot(const Ride& ride, float turn) {
  using namespace bfbc2::bot_navigation;
  const Hull hull = Footprint(true);
  for (const Someone& one : g_match.all) {
    if (one.soldier && !one.vehicle && std::abs(one.at.y - ride.at.y) < 3 &&
        InPivotSweep(hull, {.4f, .4f}, one.at.x - ride.at.x, one.at.z - ride.at.z)) return false;
  }
  for (const Ride& other : g_match.rides) {
    if (other.entity == ride.entity || std::abs(other.at.y - ride.at.y) > 3) continue;
    const float x = std::sin(other.heading), z = std::cos(other.heading);
    const float dx = ride.at.x - other.at.x, dz = ride.at.z - other.at.z;
    if (InPivotSweep(hull, Footprint(other.kind == Ride::kTank), dx * x + dz * z, dx * z - dz * x)) return false;
  }
  // Sweep the next part of the turn, including the rear overhang.
  for (float end : {-hull.length, hull.length}) {
    for (float side : {-hull.width, hull.width}) {
      const auto corner = [&](float a) {
        return Vec{ride.at.x + end * std::sin(a) + side * std::cos(a), ride.at.y + 1,
                   ride.at.z + end * std::cos(a) - side * std::sin(a)};
      };
      const Vec to = corner(ride.heading + std::clamp(turn, -.35f, .35f));
      Vec normal;
      if (Ray(corner(ride.heading), to, 0x18, nullptr, nullptr, ride.entity) ||
          !Ray(to, {to.x, to.y - 3.5f, to.z}, 0x1A, nullptr, &normal, ride.entity) || normal.y < .75f)
        return false;
    }
  }
  return true;
}

bool BeginTankRun(Bot& bot, const Ride& ride) {
  using namespace bfbc2::bot_navigation;
  // troubles survives goal changes and short pull-outs until we leave the
  // area. Don't automatically reverse back into the same corner again.
  if (bot.troubles < 2 || std::abs(bot.speed) > .5f || Flat(ride.at, bot.goal) < kDriveExit + 8) return false;
  const float toward = Heading(ride.at, bot.goal);
  const float side = bot.detour_side ? -bot.detour_side : (Turn(toward - ride.heading) < 0 ? -1.f : 1.f);
  const auto exit = TankRunHeading(ride.heading, toward, side, bot.failed_tank_exit, [&](float course) {
    const float turn = Turn(course - ride.heading);
    if (std::abs(turn) < .18f) course = ride.heading;
    const Vec end{ride.at.x + std::sin(course) * kDriveExit, ride.at.y, ride.at.z + std::cos(course) * kDriveExit};
    if (g_walk.drive && RouteNode(end, true) < 0) return false;
    return TankLane(ride, course, kDriveExit + Footprint(true).length + 2) &&
           (std::abs(turn) < .18f || CanPivot(ride, turn));
  });
  // A passing vehicle may have blocked the only exit. Try alternatives
  // first, but let a later scan reconsider it after repositioning.
  if (!exit) {
    bot.failed_tank_exit.reset();
    return false;
  }
  bot.back_until = 0;
  const float heading = std::abs(Turn(*exit - ride.heading)) < .18f ? ride.heading : Turn(*exit);
  bot.tank = {Bot::TankTurn::kPivot, ride.at, heading, g_now + 6, g_now + .12, true};
  return true;
}

void StartTankTurn(Bot& bot, const Ride& ride, Input& input) {
  NewWay(bot);
  ++bot.troubles;
  bot.tank = {Bot::TankTurn::kBack, ride.at};
  bot.bypass = false;
  bot.back_until = g_now + (bot.troubles >= 2 ? 1.8 : 1.15);
  bot.back_yaw = bot.steering = 0;
  bot.detour_until = bot.blocked_since = bot.local_drive_at = bot.ahead_at = bot.rear_at = 0;
  bot.yield_since = g_now;
  bot.no_route_since = 0;
  input.level[kYaw] = input.level[kThrottle] = input.level[kBrake] = 0;
  BeginTankRun(bot, ride);
}

void TurnTank(Bot& bot, const Ride& ride, Input& input) {
  using TurnState = Bot::TankTurn;
  auto& t = bot.tank;
  const auto finish = [&](bool moved) {
    if (t.escaping) {
      if (g_walk.tank_logs < 32) {
        ++g_walk.tank_logs;
        REXLOG_INFO("[Bots] driver {} tank exit {} at {:.1f} {:.1f} {:.1f}, heading {:.2f}, goal {:.0f}m",
                    IndexOf(bot), moved ? "cleared" : "blocked", ride.at.x, ride.at.y, ride.at.z,
                    t.heading, Flat(ride.at, bot.goal));
      }
      if (moved) {
        // Keep the next route out of the loop without closing a road for everyone.
        bot.avoid_ride = t.from;
        bot.avoid_until = g_now + 10;
        bot.back_from = ride.at;
        bot.troubles = 0;
        bot.drive = {};
        bot.failed_tank_exit.reset();
      } else {
        bot.failed_tank_exit = t.heading;
      }
    }
    const bool align = t.phase == TurnState::kAlign;
    t = {};
    bot.ahead = false;
    bot.steering = 0;
    bot.local_drive_at = bot.ahead_at = 0;
    bot.moved_at = bot.yield_since = g_now;
    bot.moved_from = ride.at;
    bot.recover_at = g_now + (moved ? 1.5 : 3);
    if (!moved && bot.speed > .5f) input.level[kBrake] = 1;
    if (!align && !moved && bot.troubles % 3 == 0) bot.goal_until = 0;
  };
  if (t.phase == TurnState::kBack) {
    if (std::abs(bot.speed) > .5f) {
      input.level[bot.speed < 0 ? kThrottle : kBrake] = 1;
      return;
    }
    if (Flat(ride.at, t.from) > 1 && BeginTankRun(bot, ride)) return;
    if (bot.troubles >= 2 && g_walk.tank_logs < 32) {
      ++g_walk.tank_logs;
      REXLOG_INFO("[Bots] driver {} tank exit unavailable at {:.1f} {:.1f} {:.1f}, trying short turn",
                  IndexOf(bot), ride.at.x, ride.at.y, ride.at.z);
    }
    const float toward = Turn(Heading(ride.at, bot.goal) - ride.heading);
    const float side = bot.detour_side ? -bot.detour_side : (toward < 0 ? -1.f : 1.f);
    const float angle = bfbc2::bot_navigation::TankExit(toward, side, [&](float delta) {
      return TankLane(ride, ride.heading + delta, 10) && CanPivot(ride, delta);
    });
    if (!angle) return finish(false);
    bot.detour_side = angle < 0 ? -1.f : 1.f;
    t = {TurnState::kPivot, ride.at, Turn(ride.heading + angle), g_now + 6, g_now + .12};
  }
  const float turn = Turn(t.heading - ride.heading);
  if (t.phase == TurnState::kAlign && std::abs(turn) < .18f) return finish(true);
  if (t.phase == TurnState::kPivot && std::abs(turn) < .18f) {
    t = {TurnState::kPullOut, ride.at, t.heading, g_now + (t.escaping ? 6 : 3), 0, t.escaping};
  }
  const bool pivot = t.phase == TurnState::kPivot || t.phase == TurnState::kAlign;
  if (!pivot) {
    const float forward = (ride.at.x - t.from.x) * std::sin(t.heading) + (ride.at.z - t.from.z) * std::cos(t.heading);
    if (forward >= (t.escaping ? bfbc2::bot_navigation::kDriveExit : 5.f)) return finish(true);
  }
  if (g_now >= t.until || (pivot && Flat(ride.at, t.from) > 2)) return finish(false);
  if (g_now >= t.check) {
    t.check = g_now + .12;
    if (pivot ? !CanPivot(ride, turn) : !TankLane(ride, ride.heading, 9)) return finish(false);
  }
  input.level[kYaw] = std::clamp(-turn * 1.6f + bot.turn_rate * .3f, -1.f, 1.f);
  if (!pivot) {
    if (bot.speed < 4) input.level[kThrottle] = .65f;
  } else if (t.phase != TurnState::kAlign && g_now > t.until - 5 && std::abs(bot.turn_rate) < .12f && bot.speed < .6f &&
             TankLane(ride, ride.heading, 6)) {
    // Some hulls need a little motion before steering takes effect.
    input.level[kThrottle] = .3f;
  }
}

void RecoverDrive(Bot& bot, const Ride& ride, Input& input, const Ride* blocker,
                  const bfbc2::bot_navigation::Traffic& traffic) {
  bot.drive.Retry(ride.at, g_now);
  const char* reason = blocker ? "traffic" : bot.ahead ? "obstacle" :
                       bot.no_way ? "no route" : "no movement";
  const auto report = [&](const char* action) {
    if (g_walk.drive_logs >= 80 || (bot.drive.attempts > 1 && bot.drive.attempts % 3)) return;
    ++g_walk.drive_logs;
    REXLOG_INFO("[Bots] driver {} stalled {:.1f}s at {:.1f} {:.1f} {:.1f}, goal {:.0f}m: {} -> {} (attempt {})",
                IndexOf(bot), g_now - bot.drive.since, ride.at.x, ride.at.y, ride.at.z, Flat(ride.at, bot.goal),
                reason, action, bot.drive.attempts);
  };
  if (blocker) {
    bot.yield_since = g_now;
    bot.avoid_ride = blocker->at;
    bot.avoid_until = g_now + 6;
  }
  if (!blocker && !bot.ahead && g_now >= bot.avoid_until && LocalDrive(bot, ride)) {
    const float course = Heading(ride.at, bot.local_drive);
    const float turn = Turn(course - ride.heading);
    if (TankLane(ride, course, Flat(ride.at, bot.local_drive)) &&
        (ride.kind != Ride::kTank || std::abs(turn) < .18f || CanPivot(ride, turn))) {
      report("local drive");
      return BeginBypass(bot, ride, turn);
    }
  }
  if (ride.kind == Ride::kTank) {
    report("tank turn");
    return StartTankTurn(bot, ride, input);
  }
  const float gap = blocker ? traffic.gap : bot.ahead ? bot.obstacle_distance : 6.f;
  const bool opposing = blocker && blocker->who[0] && traffic.oncoming;
  if (!opposing && gap > (blocker ? 1.5f : 2.f) && bot.drive.attempts % 2 &&
      Bypass(bot, ride, Turn(Heading(ride.at, bot.goal) - ride.heading), gap)) {
    report("bypass");
    return;
  }
  report("back out");
  ++bot.troubles;
  NewWay(bot);
  bot.detour_side = bot.detour_side > 0 ? -1.f : 1.f;
  bot.back_yaw = bot.detour_side * .75f;
  bot.back_until = g_now + 1.1;
  bot.recover_at = g_now + 3;
  bot.ahead_at = bot.rear_at = 0;
}

void Drive(Bot& bot, const Ride& ride, Input& input) {
  const bool tracks = ride.kind == Ride::kTank;
  const bool convoy = bot.goal_entity && bot.goal_kind == Goal::kFlag;
  Move(bot, ride);
  const auto stop = [&] {
    if (bot.speed > .5f) input.level[kBrake] = 1;
    else if (bot.speed < -.5f) input.level[kThrottle] = 1;
    bot.moved_at = g_now;
    bot.moved_from = ride.at;
  };
  if (Flat(ride.at, bot.back_from) > 14.f) {
    bot.troubles = 0;
    bot.back_from = ride.at;
    bot.failed_tank_exit.reset();
  }
  const float left = Flat(ride.at, bot.goal);
  const float near = 8.f;
  // People who run to it are taken along.
  if (g_now - bot.in_since < 4 && std::ranges::any_of(g_match.all, [&](const Someone& one) {
        if (!one.soldier || one.team != bot.team || one.vehicle || Flat(one.at, ride.at) >= 14) return false;
        if (one.person) return Flat(one.at, ride.at) < Reach(ride) ||
            (ride.at.x - one.at.x) * one.motion.x + (ride.at.z - one.at.z) * one.motion.z > 2;
        const auto mate = std::ranges::find(g_bots, one.player, &Bot::player);
        return mate != g_bots.end() && mate->errand == Bot::kBoard && mate->errand_for == ride.entity;
      }) && std::ranges::any_of(ride.who.begin(), ride.who.begin() + ride.seats, [](uint32_t who) { return !who; })) {
    bot.drive = {};
    if (bot.has_goal && left >= near) KeepWay(bot, true, left, bot.goal);
    return stop();
  }
  const bool busy = bot.target && g_now - bot.target_seen < 4;
  // There
  if (!bot.has_goal || left < near) {
    if (bot.asked) NewWay(bot);
    bot.drive = {};
    bot.tank = {};
    bot.back_until = 0;
    stop();
    if (!bot.idle_since) bot.idle_since = g_now;
    bot.no_route_since = 0;
    if (bot.has_goal && !tracks && !convoy && ride.speed < 1 && g_now - bot.idle_since > 1.5 && !busy)
      return GetOut(bot, "it is there");
    if (bot.has_goal && !busy && bot.duty != Duty::kObjective && g_now - bot.idle_since > 2)
      bot.idle_since = 0, bot.goal_until = 0;
    return;
  }
  bot.idle_since = 0;
  if (g_now >= bot.back_until && bot.speed >= -.5f && bot.drive.Track(ride.at, g_now) && g_walk.drive_logs < 80) {
    ++g_walk.drive_logs;
    REXLOG_INFO("[Bots] driver {} left stall area at {:.1f} {:.1f} {:.1f}, goal {:.0f}m",
                IndexOf(bot), ride.at.x, ride.at.y, ride.at.z, left);
  }
  if (bot.bypass && (g_now >= bot.detour_until || Flat(ride.at, bot.detour_from) >= 9)) {
    bot.bypass = false;
    bot.detour_until = bot.local_drive_at = 0;
    NewWay(bot);
  }
  if (bot.tank.phase != Bot::TankTurn::kOff) {
    if (bot.tank.phase == Bot::TankTurn::kBack &&
        Flat(ride.at, bot.tank.from) >= (bot.troubles >= 2 ? 6.f : 2.5f)) bot.back_until = 0;
    if (g_now >= bot.back_until) return TurnTank(bot, ride, input);
  }
  // Yield to infantry without counting the wait as a failed route.
  const bool reversing = g_now < bot.back_until;
  const float fx = std::sin(ride.heading), fz = std::cos(ride.heading);
  for (const Someone& one : g_match.all) {
    if (!one.soldier || one.vehicle || one.player == bot.player || (one.team != bot.team && !reversing) ||
        std::abs(one.at.y - ride.at.y) >= 3) continue;
    const float dx = one.at.x - ride.at.x, dz = one.at.z - ride.at.z;
    const float along = (dx * fx + dz * fz) * (reversing ? -1.f : 1.f);
    if (along > 0 && along < 5 + std::abs(bot.speed) * .45f + bot.speed * bot.speed / 10.f &&
        std::abs(dx * fz - dz * fx) < (tracks ? 2.5f : 1.9f)) {
      if (!bot.foot_wait) bot.foot_wait = g_now;
      if (!reversing && g_now - bot.foot_wait > 1.5 && g_now >= bot.recover_at && ride.speed < 1) {
        // Back out before steering around a stationary teammate. Never
        // teach a pedestrian's position as a permanent road obstruction.
        bot.avoid_ride = one.at;
        bot.avoid_until = g_now + 6;
        bot.foot_wait = 0;
        if (tracks) return StartTankTurn(bot, ride, input);
        NewWay(bot);
        bot.back_yaw = dx * fz - dz * fx > 0 ? -.8f : .8f;
        bot.back_until = g_now + 1;
        bot.recover_at = g_now + 3;
        bot.detour_until = 0;
        bot.bypass = false;
      }
      bot.no_route_since = 0;
      return stop();
    }
  }
  bot.foot_wait = 0;
  const Ride* blocker = nullptr;
  auto traffic = RoadTraffic(ride, ride.heading + (reversing ? kPi : 0.f), std::abs(bot.speed), blocker, reversing);
  if (reversing) {
    if ((blocker && traffic.limit < std::max(3.f, -bot.speed + 1)) ||
        (g_now >= bot.rear_at && !ClearLane(ride, ride.heading + kPi, 8))) {
      bot.back_until = 0;
      bot.ahead_at = 0;
      return stop();
    }
    if (g_now >= bot.rear_at) bot.rear_at = g_now + .15;
    if (bot.asked) NewWay(bot);
    input.level[kBrake] = 1;
    input.level[kYaw] = bot.back_yaw;
    bot.moved_at = g_now;
    bot.moved_from = ride.at;
    return;
  }
  bot.rear_at = 0;
  // A vehicle on the outgoing leg of a curve can be outside both tracks
  // until the driver has already turned into it.
  if (bot.on < bot.way.size() && g_now >= bot.detour_until && Flat(ride.at, bot.way[bot.on]) > 5) {
    const float course = Heading(ride.at, bot.way[bot.on]);
    const float bend = std::abs(Turn(course - ride.heading));
    if (bend > .15f && bend < 1.1f) {
      const Ride* other = nullptr;
      const auto next = RoadTraffic(ride, course, std::abs(bot.speed), other);
      if (next.limit < traffic.limit) traffic = next, blocker = other;
    }
  }
  const bool yielding = blocker && traffic.limit < std::max(3.f, bot.speed + 1);
  if (!yielding || bot.yielding_to != blocker->entity || blocker->speed >= 1.5f) {
    bot.yielding_to = yielding ? blocker->entity : 0;
    bot.yield_since = g_now;
  }
  // Replanning, switching queue leaders and braking all reset the short
  // throttle-stall timer below. None of them means the hull went anywhere.
  const bool stalled = bot.drive.Due(g_now, ride.speed, bot.asked, yielding) &&
                       g_now >= bot.recover_at && g_now >= bot.detour_until &&
                       !traffic.crossing && (!blocker || blocker->speed < 1);
  if (blocker) {
    // Other drivers are temporary, not evidence that this road is bad.
    if (yielding) {
      bot.moved_from = ride.at;
      bot.moved_at = g_now;
      bot.no_route_since = bot.blocked_since = 0;
    }
    const float gap = Flat(ride.at, blocker->at);
    const double waited = g_now - bot.yield_since;
    if (!stalled && !traffic.crossing && (traffic.oncoming || (blocker->speed < 1 && waited > .8)) &&
        g_now >= bot.detour_until && g_now >= bot.pass_at && traffic.gap > 1.5f) {
      // Both oncoming drivers keep right. Never steer around a moving
      // convoy leader or turn into the next lane without checking it.
      bot.pass_at = g_now + .35;
      for (float side : {1.f, -1.f}) {
        if (side < 0 && traffic.oncoming) break;
        const float angle = ride.heading + side * std::clamp(7.f / gap, .24f, .72f);
        const Ride* other = nullptr;
        if (RoadTraffic(ride, angle, std::abs(bot.speed), other).limit <= 8 || !ClearLane(ride, angle, 13)) continue;
        bot.detour_side = side;
        bot.detour_heading = angle;
        bot.detour_until = g_now + 1.1;
        break;
      }
    }
    if (!stalled && traffic.limit < 2 && waited > 1.2 && !bot.asked && g_now >= bot.avoid_until && g_now >= bot.detour_until) {
      // Freeze the exclusion for this request: moving it every tick would
      // restart the async search. Don't change the map for other drivers.
      bot.avoid_ride = blocker->at;
      bot.avoid_until = g_now + 6;
      if (g_walk.traffic_logs < 16) {
        ++g_walk.traffic_logs;
        REXLOG_INFO("[Bots] driver {} replanning around traffic at {:.1f} {:.1f} {:.1f}",
                    IndexOf(bot), blocker->at.x, blocker->at.y, blocker->at.z);
      }
      NewWay(bot);
      if (traffic.gap < 2.5f && (!blocker->who[0] || !Ours(blocker->who[0]) || ride.entity > blocker->entity)) {
        bot.back_yaw = .65f;
        bot.back_until = g_now + .95;
        bot.ahead_at = 0;
        return stop();
      }
    }
  }
  const bool at_road_end = !bot.asked && !bot.partial && !bot.way.empty() && bot.on >= bot.way.size();
  bool rolling = at_road_end && LocalDrive(bot, ride);
  if (bot.on < bot.way.size() && !bot.asked && g_now >= bot.detour_until && g_now >= bot.avoid_until) {
    // A convoy leader may have reported a wall after we planned this leg.
    const auto hull = bfbc2::bot_navigation::Footprint(tracks);
    if (const auto* block = g_match.roads.Ahead(ride.at, bot.way[bot.on], hull.width, g_now)) {
      bot.avoid_ride = *block;
      bot.avoid_until = g_now + 8;
      NewWay(bot);
    }
  }
  // Queue the road route on departure, before committing to a heading.
  // Until the search actually starts, roll on a checked lane. From a
  // standstill require a proven road, not just open ground facing the flag.
  const bool waiting = bot.asked && !bot.avoid_until && nav_path_waiting(IndexOf(bot) + 64);
  if (!bot.bypass && left > 32 && g_walk.drive && waiting && !bot.troubles && !bot.no_way &&
      !blocker && g_now >= bot.detour_until && LocalDrive(bot, ride) &&
      std::abs(Turn(Heading(ride.at, bot.local_drive) - ride.heading)) < .35f &&
      !g_match.roads.Ahead(ride.at, bot.local_drive, bfbc2::bot_navigation::Footprint(tracks).width, g_now)) {
    const int node = RouteNode(bot.local_drive, true);
    if (node >= 0 && (bot.speed > 1 || g_walk.drive[node] >= 6)) {
      const float from[] = {ride.at.x, ride.at.y, ride.at.z};
      const float to[] = {bot.local_drive.x, bot.local_drive.y, bot.local_drive.z};
      nav_set_path_mask(g_walk.drive);
      rolling = nav_direct_route(g_walk.grid, nullptr, from, to) != 0;
      nav_set_path_mask(nullptr);
    }
  }
  if ((!rolling || waiting) && g_now >= bot.detour_until) KeepWay(bot, true, left, bot.goal);
  const bool local = bot.way.empty() || bot.on >= bot.way.size();
  // The old forward sweep says nothing about a newly planned road.
  if (stalled && (yielding || (local && !rolling && !bot.asked))) {
    RecoverDrive(bot, ride, input, blocker, traffic);
    return stop();
  }
  if (blocker && traffic.limit < 1 && g_now >= bot.detour_until && (bot.asked || g_now >= bot.avoid_until)) return stop();
  if (local && !rolling && g_now >= bot.detour_until &&
      (bot.asked || (g_walk.drive && !bot.no_way) || !LocalDrive(bot, ride))) {
    if (yielding) return stop();
    if (!bot.no_route_since || busy || ride.speed >= 1) bot.no_route_since = g_now;
    if (!bot.asked && g_now >= bot.recover_at && (bot.no_way || !g_walk.drive)) {
      const float turn = Turn(Heading(ride.at, bot.goal) - ride.heading);
      if (!blocker && !bot.troubles && Bypass(bot, ride, turn, 6)) {
        ++bot.troubles;
        return stop();
      }
      // A fence across the only exit can prevent the planner from
      // returning even the first driving leg. Check it before reversing.
      if (!blocker && g_match.destruction && g_now >= bot.push_again && std::abs(turn) < .35f) {
        const Vec from{ride.at.x, ride.at.y + .8f, ride.at.z};
        Vec hit, normal;
        if (Ray(from, {from.x + fx * 9, from.y, from.z + fz * 9}, 0x18, &hit, &normal, ride.entity) &&
            Good(hit) && TryLightPanel(bot, ride, hit, normal, Flat(from, hit))) {
          bot.detour_heading = ride.heading;
          bot.detour_until = bot.push_until;
          bot.ahead_at = 0;
          return stop();
        }
      }
      if (tracks) return StartTankTurn(bot, ride, input);
      // Make room for a different heading on a disconnected route.
      ++bot.troubles;
      if (!bot.detour_side) bot.detour_side = turn < 0 ? -1.f : 1.f;
      else if (bot.troubles % 2 == 0) bot.detour_side = -bot.detour_side;
      bot.back_yaw = bot.detour_side * .75f;
      bot.back_until = g_now + 1.1;
      bot.recover_at = bot.back_until + 1.5;
      bot.local_drive_at = 0;
      return stop();
    }
    if (!bot.asked && g_now - bot.no_route_since > 8) bot.goal_until = 0, bot.no_route_since = g_now;
    return stop();
  }
  bot.no_route_since = 0;
  // Where it is on its way, and the place some metres on
  while (bot.on + 1 < bot.way.size()) {
    const Vec &a = bot.way[bot.on], &b = bot.way[bot.on + 1];
    const Vec& from = bot.on ? bot.way[bot.on - 1] : bot.from;
    if (Flat(ride.at, a) > 30 || !bfbc2::bot_navigation::ReachedBend(from, ride.at, a, b)) break;
    ++bot.on;
  }
  if (bot.on + 1 == bot.way.size() && Flat(ride.at, bot.way[bot.on]) < (bot.partial ? 2.5f : 6.f)) {
    ++bot.on;
    if (Flat(bot.from, ride.at) < 3 && left > near) {
      // Repeatedly receiving the same snapped end cell isn't progress.
      bot.no_way = 1;
      bot.way_again = g_now + 2;
    }
    return;
  }
  const float ahead = std::clamp(5 + std::abs(bot.speed) * .7f, 5.f, 19.f);
  Vec to = local ? (g_now < bot.detour_until ? bot.goal : bot.local_drive) : bot.way[bot.on];
  if (!local && bot.on > 0) {  // on the line between the places, not straight at the next one
    const Vec& a = bot.way[bot.on - 1];
    const float x = to.x - a.x, z = to.z - a.z, length = std::hypot(x, z);
    if (length > 1) {
      const float along = std::clamp(((ride.at.x - a.x) * x + (ride.at.z - a.z) * z) / length + ahead, 0.f, length);
      to = {a.x + x / length * along, to.y, a.z + z / length * along};
    }
  }
  float corner = 0;  // how sharp the next bend is, when it is near
  if (bot.on + 1 < bot.way.size()) {
    corner = std::abs(Turn(Heading(bot.way[bot.on], bot.way[bot.on + 1]) - Heading(ride.at, bot.way[bot.on])));
  }
  float turn = Turn(Heading(ride.at, to) - ride.heading);
  if (g_now < bot.detour_until) turn = Turn(bot.detour_heading - ride.heading);
  const bool on_road = !local && g_now >= bot.detour_until;
  // A failed pivot must fall through to normal recovery, not restart
  // the same stationary turn every time its cooldown expires.
  const bool align = tracks && on_road && std::abs(turn) > .7f && g_now >= bot.recover_at &&
                     g_now - bot.moved_at <= 2.6 && !yielding;
  if (align && std::abs(bot.speed) < .7f) {
    // Rotate onto the planned street, not a fresh heading toward the flag.
    bot.tank = {Bot::TankTurn::kAlign, ride.at, Heading(ride.at, to), g_now + 5};
    return TurnTank(bot, ride, input);
  }
  // At the wrap boundary both turns are equally good. Keep the same side.
  if (std::abs(turn) > 2.8f && bot.detour_side) turn = bot.detour_side * std::abs(turn);
  if (!tracks && g_now >= bot.recover_at && std::abs(turn) > 2.1f && std::abs(bot.speed) < 4) {  // it turns by going back
    bot.back_until = g_now + 1.4;
    bot.back_yaw = bot.detour_side = turn > 0 ? 1.f : -1.f;
    bot.recover_at = bot.back_until + 2;
    bot.steering = 0;
    return;
  }
  const float demand = std::abs(turn) < .045f ? 0.f :
      std::clamp(-turn * 1.25f + bot.turn_rate * .32f, -1.f, 1.f);
  bot.steering += std::clamp(demand - bot.steering, -3.5f * g_dt, 3.5f * g_dt);
  input.level[kYaw] = bot.steering;
  const float to_bend = local ? 0.f : Flat(ride.at, bot.way[bot.on]);
  float want = align ? 0.f : bfbc2::bot_navigation::CruiseSpeed(tracks, !on_road, turn, corner, to_bend, left - near);
  if (bot.target && tracks && g_now - bot.target_seen < 1) want = std::min(want, 7.f);
  if (std::abs(turn) > .2f && (g_now < bot.detour_until || g_now < bot.avoid_until)) {
    const Ride* beside = nullptr;
    const float course = ride.heading + std::clamp(turn, -.7f, .7f);
    const auto lane = RoadTraffic(ride, course, std::abs(bot.speed), beside);
    // Only creep into the checked alternate lane when the bumper is clear.
    const float pass = traffic.gap > 1.5f && !traffic.crossing && g_now < bot.detour_until ? 3.f : 0.f;
    want = std::min({want, lane.limit, std::max(traffic.limit, pass)});
  } else {
    want = std::min(want, traffic.limit);
  }

  // Sweep at bumper and chest height. A following driver can turn off
  // before reaching the same barricade, even on a previously queued route.
  if (g_now >= bot.ahead_at) {
    bot.ahead_at = g_now + 0.15;
    bot.ahead = false;
    const auto hull = bfbc2::bot_navigation::Footprint(tracks);
    const float half = hull.width, x = fx, z = fz;
    const float reach = hull.length + 12.f + std::abs(bot.speed) * .45f + bot.speed * bot.speed / 10.f;
    bot.obstacle_distance = reach;
    Vec nearest, face;
    for (const float side : {-half, 0.f, half}) {
      for (const float height : {.45f, 1.1f}) {
        const Vec from{ride.at.x + z * side, ride.at.y + height, ride.at.z - x * side};
        Vec hit, normal;
        if (!Ray(from, {from.x + x * reach, from.y + ride.front.y * reach, from.z + z * reach},
                 0x18, &hit, &normal, ride.entity, blocker ? blocker->entity : 0) || normal.y >= .6f || !Good(hit)) continue;
        const float gap = Flat(from, hit) - hull.length;
        if (gap < bot.obstacle_distance) {
          bot.ahead = true;
          bot.obstacle_distance = gap;
          nearest = hit;
          face = normal;
        }
      }
    }
    const bool fixed = bot.ahead && !yielding && !NearRide(nearest, ride.entity);
    if (!fixed || bot.obstacle_distance > 12) {
      bot.blocked_since = 0;
      bot.push_until = 0;
    } else {
      if (!bot.blocked_since) bot.blocked_since = g_now;
      const bool turning_off = on_road && bfbc2::bot_navigation::TurningAway(turn, corner, to_bend, bot.obstacle_distance);
      if (!turning_off && !blocker && bot.obstacle_distance < 6 && std::abs(turn) < .35f)
        TryLightPanel(bot, ride, nearest, face, bot.obstacle_distance + hull.length);
      if (turning_off || blocker || !g_match.destruction || Far(nearest, bot.pushing) > 2.5f) bot.push_until = 0;
      if (g_now >= bot.push_until && g_now >= bot.detour_until && g_now - bot.blocked_since >= .15 &&
          !turning_off && (bot.obstacle_distance < 6 || std::abs(turn) < .35f) && g_now >= bot.pass_at) {
        bot.pass_at = g_now + .45;
        const bool solid = !ThinSheet(nearest, face, ride.entity);
        const bool resisted = g_now < bot.push_again && Far(nearest, bot.pushing) < 2.5f;
        if (solid || resisted) {
          g_match.roads.Report(nearest, g_now);
          bot.avoid_ride = nearest;
          bot.avoid_until = g_now + 8;
        }
        if ((solid || resisted) && on_road && g_now >= bot.recover_at && !stalled) {
          NewWay(bot);
          bot.recover_at = g_now + 2;
          return stop();
        }
        if (!on_road && !stalled && bot.obstacle_distance > 2 && Bypass(bot, ride, turn, bot.obstacle_distance)) return stop();
      }
    }
  }
  if (bot.ahead) {
    const bool pushing = g_now < bot.push_until && !blocker && g_match.destruction && std::abs(turn) < .35f;
    if (!pushing && !blocker && bot.obstacle_distance <= 2.5f && g_now >= bot.recover_at &&
        std::abs(bot.speed) < .7f && on_road && !tracks && std::abs(turn) >= .35f && !bot.troubles) {
      // Make steering room for this bend, keeping the route through it.
      ++bot.troubles;
      bot.back_yaw = turn > 0 ? 1.f : -1.f;
      bot.back_until = g_now + 1.1;
      bot.recover_at = bot.back_until + 2;
      bot.steering = 0;
      bot.ahead_at = bot.rear_at = 0;
      return stop();
    }
    if (!pushing && stalled && bot.obstacle_distance <= 2.5f && !bot.asked) {
      RecoverDrive(bot, ride, input, blocker, traffic);
      return stop();
    }
    want = std::min(want, pushing ? 4.f : bfbc2::bot_navigation::BrakingSpeed(bot.obstacle_distance - 2 - bot.speed * .35f));
  }
  if (bot.speed > want + .75f) input.level[kBrake] = std::clamp((bot.speed - want) * .3f, .2f, 1.f);
  else if (bot.speed < want) input.level[kThrottle] = std::clamp((want - bot.speed) * 0.3f + 0.3f, 0.f, 1.f);

  // Does it get on?
  if (!bot.moved_at || Flat(ride.at, bot.moved_from) > 1.5f) {
    bot.moved_from = ride.at;
    bot.moved_at = g_now;
  } else if (g_now - bot.moved_at > 2.6 && !bot.asked && g_now >= bot.recover_at) {
    bot.drive.Retry(ride.at, g_now);
    if (!tracks) ++bot.troubles;
    // Back, and another way round this place
    if (!blocker && bot.ahead && bot.avoid_until > g_now && Far(bot.pushing, bot.avoid_ride) > 2.5f &&
        !NearRide(bot.avoid_ride, ride.entity) &&
        g_match.roads.Ahead(ride.at, bot.avoid_ride, 2.f, g_now)) {
      ObserveRoute(bot.avoid_ride, true, -3);
    }
    if (tracks) return StartTankTurn(bot, ride, input);
    bot.back_until = g_now + Random(1.3f, 2.2f);
    if (!bot.detour_side) bot.detour_side = turn < 0 ? -1.f : 1.f;
    if (bot.troubles % 2 == 0) bot.detour_side = -bot.detour_side;
    bot.back_yaw = .8f * bot.detour_side;
    bot.detour_heading = ride.heading + bot.detour_side * .85f;
    bot.detour_until = bot.back_until + 1.3;
    bot.bypass = false;
    bot.recover_at = bot.detour_until + .6;
    bot.steering = 0;
    nav_cancel_path(IndexOf(bot) + 64);
    NewWay(bot);
    bot.way_again = bot.back_until;
  }
}

// ---- At the helm: where there is water, as near to the goal as it goes, and ashore there (Phoenix' way)

void Steer(Bot& bot, const Ride& ride, Input& input) {
  Move(bot, ride);
  const float left = Flat(ride.at, bot.goal);
  if (!bot.has_goal) return;
  if (std::abs(Far(bot.flies_to, bot.goal)) > 15) {  // another goal
    bot.flies_to = bot.goal;
    bot.closest = left;
    bot.closer_at = g_now;
    bot.ashore = false;
  }
  if (left < bot.closest - 6) bot.closest = left, bot.closer_at = g_now;
  if (g_now - bot.in_since < 6 && std::ranges::any_of(g_match.all, [&](const Someone& one) {
        return one.person && one.soldier && one.team == bot.team && !one.vehicle && Flat(one.at, ride.at) < 14;
      }) && std::ranges::any_of(ride.who.begin(), ride.who.begin() + ride.seats, [](uint32_t who) { return !who; })) {
    bot.closer_at = bot.aground = g_now;
    return;
  }
  const float to = Heading(ride.at, bot.goal);
  if (left < 85 || g_now - bot.closer_at > 40) bot.ashore = true;
  if (g_now >= bot.water_look) {
    bot.water_look = g_now + 0.35;
    float best = -1e9f;
    const Vec from{ride.at.x, WaterLine(ride), ride.at.z};
    for (int k = -6; k <= 6; ++k) {
      const float heading = ride.heading + float(k) * 0.3f, ahead = WaterAhead(from, heading, 48, ride.entity);
      const float worth = std::min(ahead, 40.f) - std::abs(Turn(heading - to)) * 9 - std::abs(float(k)) * 0.8f - (ahead < 8 ? 100.f : 0.f);
      if (k == 0) bot.water_ahead = ahead;
      if (worth > best) best = worth, bot.water_heading = heading;
    }
  }
  const float turn = Turn((bot.ashore ? to : bot.water_heading) - ride.heading);
  float throttle = std::abs(turn) < 0.4f ? 1.f : 0.6f;
  if (bot.ashore) throttle = std::min(throttle, 0.7f);
  else if (bot.water_ahead < 10) throttle = 0.4f;
  if (left < 15) throttle = 0;
  input.level[kThrottle] = throttle;
  input.level[kYaw] = -std::clamp(turn * 1.8f, -1.f, 1.f);
  // On the beach, or against something
  if (std::abs(bot.speed) > 0.7f || g_now - bot.in_since < 4) bot.aground = g_now;
  if (left < 15 || g_now - bot.aground > 2.5 || g_now - bot.closer_at > 90) {
    Ban(ride.entity, 40);  // whoever sits with it gets out too
    bot.wait_until = g_now + 1;
    GetOut(bot, left < 120 ? "the boat is ashore" : "the boat gets no nearer");
  }
}

// ---- In the air. The controls are known from Phoenix (flown on the PC): throttle climbs and brake sinks, as the pad's
// triggers do (sub_83297438: the one less the other), +pitch lowers the nose, +roll leans to the left, +yaw turns to a
// smaller heading. It holds a height over the ground and its hull level, and flies forward with the nose down.

float GroundUnder(const Vec& at, uint32_t not_this) {
  Vec hit;
  return Ray({at.x, at.y + 1.5f, at.z}, {at.x, at.y - 300, at.z}, 0x18, &hit, nullptr, not_this) && Good(hit) ? hit.y : at.y - 100;
}

// Flat, open ground some way before the goal
bool LandingPlace(const Vec& goal, const Vec& from, Vec& out) {
  const float to = Heading(goal, from);
  for (int k = 0; k < 14; ++k) {
    const float heading = to + float(k / 2) * (k & 1 ? 0.35f : -0.35f), far = 35 + float(k % 3) * 14;
    const float x = goal.x + std::sin(heading) * far, z = goal.z + std::cos(heading) * far;
    Vec ground, normal, bed;
    if (!Ray({x, goal.y + 90, z}, {x, goal.y - 70, z}, 0x18, &ground, &normal) || normal.y < 0.94f) continue;
    if (!Ray({x, goal.y + 90, z}, {x, goal.y - 70, z}, 0x1A, &bed) || std::abs(bed.y - ground.y) > 0.3f) continue;  // water, a net
    bool open = true;
    for (int side = 0; side < 6 && open; ++side) {
      const float s = float(side) * kPi / 3;
      open = !Ray({ground.x, ground.y + 2, ground.z}, {ground.x + std::sin(s) * 10, ground.y + 2.5f, ground.z + std::cos(s) * 10}, 0x18);
    }
    if (!open) continue;
    out = ground;
    return true;
  }
  return false;
}

void Air(Bot& bot, Bot::Air air) {
  bot.air = air;
  bot.air_at = g_now;
  bot.low_since = 0;
}

void Fly(Bot& bot, const Ride& ride, Input& input) {
  const Vec& at = ride.at;
  const float ground = GroundUnder(at, ride.entity), high = std::max(at.y - ground, 0.f);
  const float pitch = std::asin(std::clamp(ride.front.y, -1.f, 1.f));
  const float roll = std::asin(std::clamp(ride.up.z * ride.front.x - ride.up.x * ride.front.z, -1.f, 1.f));  // its right side up
  if (const double time = g_now - bot.flown_at; time > 0.5) {
    bot.rise = bot.pitch_rate = bot.roll_rate = bot.turn_rate = bot.speed = 0;
    bot.flown_at = g_now;
    bot.flown = at, bot.was_pitch = pitch, bot.was_roll = roll, bot.was_heading = ride.heading;
  } else if (time > 0.03) {
    const float t = float(time);
    const auto rate = [](float& kept, float now) { kept += (now - kept) * 0.6f; };
    rate(bot.rise, (at.y - bot.flown.y) / t);
    rate(bot.pitch_rate, (pitch - bot.was_pitch) / t);
    rate(bot.roll_rate, (roll - bot.was_roll) / t);
    rate(bot.turn_rate, Turn(ride.heading - bot.was_heading) / t);
    rate(bot.speed, ((at.x - bot.flown.x) * std::sin(ride.heading) + (at.z - bot.flown.z) * std::cos(ride.heading)) / t);
    bot.flown_at = g_now;
    bot.flown = at, bot.was_pitch = pitch, bot.was_roll = roll, bot.was_heading = ride.heading;
  }
  bot.yaw = -ride.heading;
  bot.pitch = 0;

  // Fixed wings need forward speed throughout takeoff and turns.
  if (ride.kind == Ride::kPlane) {
    const double elapsed = g_now - bot.in_since;
    if (elapsed > 10 && high < 4 && ride.speed < 2) {
      Ban(ride.entity, 40);
      return GetOut(bot, "plane cannot take off");
    }
    const bool climb = elapsed < 5 || high < 22;
    const float turn = !climb && bot.has_goal && Flat(at, bot.goal) > 90 ?
        Turn(Heading(at, bot.goal) - ride.heading) : climb ? 0.f : 0.55f;
    const float bank = std::clamp(-turn, -0.72f, 0.72f);
    const float nose = climb ? 0.28f : std::clamp((70.f - high) * 0.006f, -0.12f, 0.22f);
    input.level[kThrottle] = 1;
    input.level[kPitch] = (pitch - nose) * 3.f + bot.pitch_rate * 0.45f;
    input.level[kRoll] = (bank - roll) * 2.f - bot.roll_rate * 0.45f;
    input.level[kYaw] = -turn * 0.65f + bot.turn_rate * 0.2f;
    return;
  }

  // Who comes along: on the ground it waits for him.
  const double in = g_now - bot.in_since;
  if (high < 3 && in < 14 && bot.air == Bot::kUp) {
    const bool comes = std::ranges::any_of(g_bots, [&](const Bot& other) { return other.state == Bot::kAlive && other.errand == Bot::kBoard && other.errand_for == ride.entity; }) ||
                       (in < 9 && std::ranges::any_of(ride.who.begin(), ride.who.begin() + ride.seats, [](uint32_t who) { return !who; }) &&
                        std::ranges::any_of(g_match.all, [&](const Someone& one) { return one.person && one.soldier && one.team == bot.team && !one.vehicle && Flat(one.at, at) < 20; }));
    if (comes || in < 3) {
      bot.air_at = bot.closer_at = g_now;
      return;
    }
  }
  if ((std::abs(roll) > 1.2f || std::abs(pitch) > 1.2f) && bot.air != Bot::kDown) {
    const int lost = ++g_match.lost[Word(ride.entity + 0xC)];
    REXLOG_INFO("[Bots] number {} lost control of a helicopter ({} so far): pitch {:.2f}, roll {:.2f}, {:.0f} m up", Word(bot.player + kNumber), lost, pitch, roll, high);
    Air(bot, Bot::kDown);
  }

  const Vec goal = bot.has_goal ? bot.goal : at;
  if (Far(bot.flies_to, goal) > 60) {  // another goal
    bot.flies_to = goal;
    bot.can_land = false;
    bot.closest = Flat(at, goal);
    bot.closer_at = g_now;
    if (bot.air == Bot::kCircle) Air(bot, Bot::kCruise);
  }
  // Who sits in it without a gun is brought to the goal.
  int guests = 0;
  for (int i = 1; i < ride.seats; ++i) guests += ride.who[size_t(i)] && !GunOf(ride, i).there;
  const Gun gun = GunOf(ride, 0);

  float want_high = 35, want_pitch = 0, want_heading = ride.heading;
  bool sinks = false;
  const auto forward = [&](float want) { return -std::clamp((want - bot.speed) * 0.03f, -0.25f, 0.30f); };
  switch (bot.air) {
    case Bot::kUp:
      if (high > 6) want_heading = Heading(at, goal);
      if (high > 25) Air(bot, Bot::kCruise);
      if (g_now - bot.air_at > 25 && high < 3) {
        Ban(ride.entity, 120);
        return GetOut(bot, "it does not take off");
      }
      break;
    case Bot::kCruise: {
      if (guests && !bot.can_land && g_now >= bot.water_look) {
        bot.water_look = g_now + 1;
        bot.can_land = LandingPlace(goal, at, bot.land);
      }
      const Vec to = guests && bot.can_land ? bot.land : goal;
      const float left = Flat(at, to);
      if (left < bot.closest - 8) bot.closest = left, bot.closer_at = g_now;
      want_heading = Heading(at, to);
      float want = std::min(28.f, left * 0.18f);
      if (std::abs(Turn(want_heading - ride.heading)) > 0.5f) want = 3;
      want_pitch = forward(want);
      if (guests && bot.can_land) {
        if (left < 12 && std::abs(bot.speed) < 5) Air(bot, Bot::kLand);
      } else if (left < 85) {
        Air(bot, Bot::kCircle);
        bot.circle_until = g_now + Random(60, 100);
        bot.orbit = Heading(goal, at);
      }
      if (g_now - bot.closer_at > 45) Air(bot, Bot::kDown);
      break;
    }
    case Bot::kCircle: {
      want_high = 42;
      bot.closer_at = g_now;
      bot.orbit = Turn(bot.orbit + g_dt * 0.13f);
      const Vec to{goal.x + std::sin(bot.orbit) * 75, goal.y, goal.z + std::cos(bot.orbit) * 75};
      want_heading = Heading(at, to);
      want_pitch = std::clamp(forward(12), -0.2f, 0.2f);
      if (g_now > bot.circle_until) {
        bot.goal_until = 0;
        Air(bot, Bot::kCruise);
        bot.closest = 1e9f;
      }
      break;
    }
    case Bot::kLand:
      sinks = true;
      break;
    case Bot::kGround:
      sinks = true;
      bot.closer_at = g_now;
      if (g_now - bot.air_at > (guests ? 14 : 3)) {  // who stays in it flies on
        bot.can_land = false;
        bot.goal_until = 0;
        bot.closest = 1e9f;
        Air(bot, Bot::kUp);
      }
      break;
    case Bot::kDown:
      sinks = true;
      break;
  }

  const bool flies = bot.air == Bot::kCruise || bot.air == Bot::kCircle;
  if (flies && gun.there && !guests) {
    // What its rockets are for: a run at it with the nose on it, one salvo, and away.
    Spot(bot, ride, gun.at, true);
    const bool has = bot.target && TargetNow(bot);
    if (!has) bot.target = 0;
    if (g_now < bot.break_until) {
      want_high = 52;
      want_heading = bot.break_heading;
      want_pitch = bot.break_until - g_now > 4 ? 0.18f : -0.18f;
    } else if (has && g_now - bot.target_seen < 1.5) {
      const float far = std::max(Far(gun.at, bot.target_at), 1.f), time = far / 220;
      if (Flat(at, bot.target_at) < 70 || high < 18) {
        bot.break_until = g_now + 5;
        bot.break_heading = Turn(ride.heading + (Chance(0.5f) ? 0.8f : -0.8f));
        bot.fire_until = 0;
      } else {
        const Vec aim{bot.target_at.x + bot.target_speed.x * time, bot.target_at.y + bot.target_speed.y * time + 0.5f * 9.81f * time * time, bot.target_at.z + bot.target_speed.z * time};
        const float turn = Turn(Heading(gun.at, aim) - std::atan2(gun.front.x, gun.front.z));
        const float raise = std::atan2(aim.y - gun.at.y, std::max(Flat(gun.at, aim), 1.f)) - std::asin(std::clamp(gun.front.y, -1.f, 1.f));
        want_heading = Turn(ride.heading + turn);
        want_pitch = std::abs(turn) > 0.5f ? 0.f : std::clamp(pitch + raise, -0.5f, 0.05f);
        const bool on_it = std::hypot(turn, raise) < 0.02f + 0.025f * (TheSkill().miss / 3.4f);
        const auto safe = [&] {
          Vec impact = aim;
          impact.y -= .5f * 9.81f * time * time;
          return SafeMountedShot(bot, gun, far, impact, 9.f);
        };
        if (g_now < bot.fire_until) {
          if (safe()) input.level[kFire] = 1;
        } else if (bot.fire_until > 0 && g_now - bot.fire_until < 4) {
          bot.break_until = g_now + 5;
          bot.break_heading = Turn(ride.heading + (Chance(0.5f) ? 0.8f : -0.8f));
          bot.fire_until = 0;
        } else if (on_it && g_now - bot.enemy_since > TheSkill().react && !FriendBetween(bot, gun.at, bot.target_at) && safe()) {
          input.level[kFire] = 1;
          bot.fire_until = g_now + 1;
        }
      }
      bot.closer_at = g_now;
    }
  }
  if (flies) {
    // Over what is on its way, and not out of the match.
    for (const float ahead : {25.f, 60.f}) {
      const Vec there{at.x + std::sin(ride.heading) * ahead, at.y + 60, at.z + std::cos(ride.heading) * ahead};
      want_high = std::max(want_high, GroundUnder(there, ride.entity) + 28 - ground);
    }
    const Vec &low = g_match.low, &top = g_match.high;
    constexpr float kOut = 45;
    if (at.x < low.x - kOut || at.x > top.x + kOut || at.z < low.z - kOut || at.z > top.z + kOut) {
      want_heading = Heading(at, {(low.x + top.x) / 2, 0, (low.z + top.z) / 2});
      want_pitch = std::abs(Turn(want_heading - ride.heading)) > 0.6f ? std::clamp(forward(0), -0.1f, 0.2f) : -0.14f;
      input.level[kFire] = 0;
    }
  }

  if (sinks) {
    want_pitch = std::clamp(forward(0), -0.12f, 0.12f);
    // It stands when it gets no lower.
    if (high > 5 || bot.rise < -0.35f) bot.low_since = 0;
    else if (!bot.low_since) bot.low_since = g_now;
    const bool stands = bot.low_since && g_now - bot.low_since > 1;
    if (stands && bot.air == Bot::kLand) Air(bot, Bot::kGround);
    if ((stands || g_now - bot.air_at > 40) && bot.air == Bot::kDown && g_now >= bot.wait_until) {
      Ban(ride.entity, 30);
      bot.wait_until = g_now + 1;
      return GetOut(bot, stands ? "it has landed" : "it cannot land");
    }
  }
  const float want_rise = sinks ? (high > 8 ? -3.5f : -std::max(0.6f, high * 0.35f)) : std::clamp((want_high - high) * 0.5f, -4.f, 5.f);
  bot.lift = std::clamp(bot.lift + (want_rise - bot.rise) * 0.12f * g_dt, -0.8f, 0.8f);
  float lift = std::clamp((want_rise - bot.rise) * 0.25f + bot.lift, -1.f, 1.f);
  if (sinks && (high < 1 || bot.low_since)) lift = -0.3f;
  input.level[kThrottle] = std::max(lift, 0.f);
  input.level[kBrake] = std::max(-lift, 0.f);
  input.level[kPitch] = -((want_pitch - pitch) * 2.f - bot.pitch_rate * 0.5f);
  input.level[kRoll] = -roll * 2.f - bot.roll_rate * 0.5f;
  if (!sinks || high > 3) input.level[kYaw] = -(Turn(want_heading - ride.heading) * 1.5f - bot.turn_rate * 0.3f);
}

// Extend a capture while closing in or on the point, not merely because the
// destination is still far away. CurrentGoal releases it on full ownership.
bool KeepCapture(Bot& bot, const Goal* goal) {
  if (!goal || goal->kind != Goal::kFlag || !bot.has_goal || bot.duty != Duty::kObjective) return false;
  const float left = Flat(bot.at, goal->at);
  const bool near_flag = goal->NearFlag(bot.at);
  bot.defends = goal->owner == bot.team;
  if (!bot.defends && (near_flag || (left + 12 < bot.flag_distance && bot.goal_until > 0))) {
    bot.flag_distance = left;
    bot.goal_until = std::max(bot.goal_until, g_now + 24);
  }
  return near_flag;
}

void Sit(Bot& bot, const Someone& self) {
  bot.travel = {};
  bot.roof = {};
  bot.vault = {};
  bot.parapet = {};
  Input input;
  const Ride* found = RideOf(self.vehicle);
  if (!found) {
    Push(bot, input);
    return;
  }
  const Ride& ride = *found;
  const int seat = self.seat;
  if (bot.vehicle != ride.entity) {
    bot.recovery = {};
    bot.trail = {};
    bot.dead_ends = {};
    bot.climb = {};
    bot.ladder_retry = bot.ladder_probe = bot.edge_until = 0;
    bot.vehicle = ride.entity;
    bot.waiting_player = 0;
    bot.in_since = bot.moved_at = g_now;
    bot.drive_report_at = g_now + 5;
    bot.moved_from = bot.speed_from = ride.at;
    bot.speed_at = g_now;
    bot.speed = 0;
    bot.troubles = bot.no_way = 0;
    bot.drive = {};
    bot.failed_tank_exit.reset();
    bot.tank = {};
    bot.no_route_since = 0;
    bot.local_drive_at = bot.detour_until = bot.blocked_since = bot.ahead_at = 0;
    bot.foot_wait = bot.push_until = bot.push_again = 0;
    bot.bypass = false;
    bot.yielding_to = 0;
    bot.avoid_until = bot.pass_at = bot.rear_at = 0;
    bot.detour_side = bot.steering = bot.turn_rate = 0;
    bot.was_heading = ride.heading;
    bot.back_until = bot.recover_at = bot.idle_since = bot.alone_since = bot.wait_until = 0;
    bot.back_from = ride.at;
    bot.back_yaw = 0;
    bot.target = bot.enemy = 0;
    bot.look = 0;
    bot.tool = -1;
    bot.errand = Bot::kNothing;
    bot.charge = Bot::kNoCharge;
    bot.goal_until = 0;
    bot.air = Bot::kUp;
    bot.air_at = bot.closer_at = bot.aground = g_now;
    bot.lift = 0;
    bot.flown_at = bot.break_until = bot.low_since = bot.fire_until = bot.water_look = 0;
    bot.flies_to = {};
    bot.closest = 1e9f;
    bot.can_land = bot.ashore = false;
    NewWay(bot);
    static int said = 0;
    if (said++ < 24) REXLOG_INFO("[Bots] number {} of team {} is in a vehicle (kind {}, seat {} of {})", self.number, bot.team, int(ride.kind), seat, ride.seats);
  }
  bot.at = ride.at;
  if (seat != 0) bot.drive = {};
  const bool can_leave = g_now >= bot.wait_until;
  if (can_leave && (ride.kind == Ride::kOther || ride.up.y < 0.25f || (ride.whole > 0 && ride.health < ride.whole * 0.17f))) {
    bot.wait_until = g_now + 1;
    GetOut(bot, ride.up.y < 0.25f ? "it lies on its roof" : "it burns");
    Push(bot, input);
    return;
  }
  const bool stands = ride.kind == Ride::kGun || ride.kind == Ride::kRocketGun;
  // All riders see the same occupancy snapshot. Only one bot may yield,
  // preferring the last passenger and keeping a multi-seat driver in place.
  uint32_t waiting = 0;
  if (can_leave && ride.speed < .65f && ride.seats > 0 &&
      std::ranges::all_of(ride.who.begin(), ride.who.begin() + ride.seats, [](uint32_t p) { return p != 0; })) {
    int yield = ride.seats - 1;
    while (yield > 0 && !Ours(ride.who[size_t(yield)])) --yield;
    if (seat == yield && (seat != 0 || ride.seats == 1)) {
      for (const auto& one : g_match.all) {
        if (!one.person || !one.soldier || one.vehicle || one.team != bot.team ||
            Far(one.at, ride.at) > Reach(ride)) continue;
        waiting = one.player;
        break;
      }
    }
  }
  if (waiting != bot.waiting_player) {
    bot.waiting_player = waiting;
    bot.waiting_since = g_now;
  }
  if (waiting && g_now - bot.waiting_since > 1.25) {
    bot.wait_until = g_now + 1;
    GetOut(bot, "somebody wants the seat");
    Push(bot, input);
    return;
  }
  const bool parked_passenger = seat > 0 && (ride.kind == Ride::kCar || ride.kind == Ride::kTank) &&
      ride.speed < 1 && g_now - bot.moved_at > 5;
  if (can_leave && bot.flag_ping && (stands || parked_passenger)) {
    GetOut(bot, "squad flag order");
    Push(bot, input);
    return;
  }
  if (stands) {
    Shoot(bot, ride, seat, input);
    if (bot.target) bot.idle_since = g_now;
    else if (!bot.idle_since) bot.idle_since = g_now;
    const bool close = std::ranges::any_of(g_match.all, [&](const Someone& one) { return one.soldier && one.team && one.team != bot.team && Far(one.at, ride.at) < 9; });
    if (can_leave && (g_now - bot.idle_since > 14 || g_now - bot.in_since > 80 || close)) GetOut(bot, "nothing to do at the gun");
    Push(bot, input);
    return;
  }
  const Goal* current = CurrentGoal(bot);
  if (ride.kind == Ride::kBoat) KeepCapture(bot, current);
  if (g_now >= bot.goal_until || NeedsObjective(bot, current)) NewGoal(bot);
  if (seat == 0 && (ride.kind == Ride::kCar || ride.kind == Ride::kTank)) {
    if (ride.kind == Ride::kTank) Shoot(bot, ride, seat, input);
    if (can_leave) Drive(bot, ride, input);
    if (can_leave && bot.has_goal && g_now >= bot.drive_report_at && g_walk.course_logs < 80) {
      bot.drive_report_at = g_now + 10;
      ++g_walk.course_logs;
      const bool routed = bot.on < bot.way.size();
      const Vec next = routed ? bot.way[bot.on] : ride.at;
      const char* state = bot.asked ? "pending" : bot.tank.phase != Bot::TankTurn::kOff ? "turn" :
                          g_now < bot.back_until ? "reverse" : g_now < bot.detour_until ? "detour" :
                          routed ? "road" : "local";
      REXLOG_INFO("[Bots] driver {} {} course {} at {:.1f} {:.1f} heading {:.2f} speed {:.1f}, leg {}/{} to {:.1f} {:.1f}, "
                  "goal {:.1f} {:.1f} ({:.0f}m), throttle {:.2f} brake {:.2f} yaw {:.2f}",
                  IndexOf(bot), ride.kind == Ride::kTank ? "tank" : "car", state, ride.at.x, ride.at.z,
                  ride.heading, bot.speed, bot.on, bot.way.size(), next.x, next.z,
                  bot.goal.x, bot.goal.z, Flat(ride.at, bot.goal), input.level[kThrottle], input.level[kBrake], input.level[kYaw]);
    }
    if (ride.kind == Ride::kCar || !bot.target) bot.yaw = -ride.heading, bot.pitch = 0;
    Push(bot, input);
    return;
  }
  if (seat == 0 && Aircraft(ride)) {
    Fly(bot, ride, input);
    Push(bot, input);
    return;
  }
  if (seat == 0 && ride.kind == Ride::kBoat) {
    if (ride.hangs && g_now - bot.in_since < 5) {
      bot.aground = g_now;
      input.level[kThrottle] = 0.35f;
    } else if (can_leave) Steer(bot, ride, input);
    // Some have a gun at the helm.
    if (GunOf(ride, 0).there) Shoot(bot, ride, 0, input);
    else bot.yaw = -ride.heading, bot.pitch = 0;
    Push(bot, input);
    return;
  }
  // Next to the driver
  if (!ride.who[0]) {
    if (!bot.alone_since) bot.alone_since = g_now;
    if (g_now - bot.alone_since > 1.5 && can_leave) {
      bot.wait_until = g_now + 1;
      const auto banned = g_match.banned.find(ride.entity);
      const bool drives = (ride.kind == Ride::kHeli || ride.kind == Ride::kBoat || ride.kind == Ride::kCar || ride.kind == Ride::kTank) && (banned == g_match.banned.end() || g_now >= banned->second);
      if (drives) Call(&sub_82C2CEA8, {bot.player, ride.entity, 0});
      if (Word(bot.player + kVehicle) == ride.entity && Word(bot.player + kSeat) == 0) bot.alone_since = 0;
      else if (g_now - bot.alone_since > 8 && Word(bot.player + kVehicle) == ride.entity && Word(bot.player + kSeat) != 0)
        GetOut(bot, "nobody drives");
    }
  } else {
    bot.alone_since = 0;
    // Where it wants to be, or the driver stays where he is.
    if (Flat(ride.at, bot.moved_from) > 4) bot.moved_from = ride.at, bot.moved_at = g_now;
    const bool high = ride.kind == Ride::kHeli && Ray({ride.at.x, ride.at.y + 1, ride.at.z}, {ride.at.x, ride.at.y - 4, ride.at.z}, 0x1A, nullptr, nullptr, ride.entity) == false;
    const float left = bot.has_goal ? Flat(ride.at, bot.goal) : 1000;
    const Someone* driver = PlayerOf(ride.who[0]);
    const bool convoy = (ride.kind == Ride::kTank || ride.kind == Ride::kCar) && driver && driver->ours;
    if (can_leave && convoy && ride.speed < 1 && !bot.target && !GunOf(ride, seat).there) {
      const auto lead = std::ranges::find(g_bots, driver->player, &Bot::player);
      const Goal* destination = lead != g_bots.end() ? CurrentGoal(*lead) : nullptr;
      const bool arrived = (destination && Flat(ride.at, destination->at) < 22) ||
                           (lead != g_bots.end() && lead->has_goal && Flat(ride.at, lead->goal) < 12);
      if ((arrived && g_now - bot.moved_at > 1.25) || g_now - bot.moved_at > 12) {
        if (destination && destination->kind == Goal::kFlag && !bot.flag_ping) bot.next_flag = destination->entity;
        GetOut(bot, "infantry deploying from transport");
        Push(bot, input);
        return;
      }
    }
    // Its pilot has landed for it.
    const auto pilot = ride.kind == Ride::kHeli ? std::ranges::find(g_bots, ride.who[0], &Bot::player) : g_bots.end();
    if (pilot != g_bots.end() && pilot->air == Bot::kGround && g_now - pilot->air_at > 0.3 * seat && can_leave && !GunOf(ride, seat).there) {
      bot.wait_until = g_now + 1;
      GetOut(bot, "the helicopter has landed");
      Push(bot, input);
      return;
    }
    if (can_leave && !convoy && !high && ride.kind != Ride::kTank && ride.speed < 1 && !bot.target &&
        g_now - bot.in_since > 5 && g_now - bot.moved_at > (left < 22 ? 2 : driver && driver->person ? 35 : 25)) {
      bot.wait_until = g_now + 1;
      GetOut(bot, left < 22 ? "it is where it goes" : "nobody drives on");
      Push(bot, input);
      return;
    }
  }
  if (GunOf(ride, seat).there) {
    Shoot(bot, ride, seat, input);
  } else {
    // Its own weapon out of the side
    Look(bot);
    const Someone* enemy = PlayerOf(bot.enemy);
    if (enemy && enemy->soldier && enemy->team && enemy->team != bot.team && g_now - bot.enemy_seen < 0.7) {
      const Vec at{enemy->at.x, enemy->at.y + 1.1f, enemy->at.z};
      bot.yaw = -Heading(self.at, at);
      bot.pitch = std::atan2(at.y - (self.at.y + 1.3f), std::max(Flat(self.at, at), 0.5f));
      const Vec eye{self.at.x, self.at.y + 1.3f, self.at.z};
      if (g_now - bot.enemy_since > TheSkill().react + 0.3f && std::fmod(g_now + IndexOf(bot), 1.1) < 0.45 &&
          !FriendBetween(bot, eye, at) &&
          !Ray(eye, at, 0x1A, nullptr, nullptr, ride.entity, enemy->vehicle ? enemy->vehicle : enemy->soldier))
        input.level[kFire] = 1;
    } else {
      bot.yaw = -ride.heading;
      bot.pitch = 0;
    }
  }
  Push(bot, input);
}

// ---- On foot

// Its C4: beside the vehicle it throws one or two at it, gets away from it and blows them up. True while its hands and
// eyes are busy with that.
bool Blast(Bot& bot, const Vec& eye, Input& input, float& want_yaw, float& want_pitch, bool& walks, bool& fire) {
  const uint32_t firing = FiringOf(bot.soldier, 2);
  const Ride* ride = RideOf(bot.charge_on);
  if (ride) bot.charge_at = {ride->at.x, ride->at.y + 1, ride->at.z};
  const auto done = [&] {
    bot.charge = Bot::kNoCharge;
    bot.charge_on = 0;
    bot.hands = g_now + 0.1;
    bot.second_again = g_now + Random(20, 40);
    bot.goal_until = 0;
    return false;
  };
  if (!IsC4(firing) || g_now - bot.charge_since > 18) return done();
  if (Held(bot.soldier) != 2) {
    if (g_now - bot.charge_since > 3 && !bot.charges) return done();
    if (g_now >= bot.tool_taken && !Take(bot.soldier, 2)) bot.tool_taken = g_now + 0.4;
    bot.tool_since = g_now;
  }
  const bool held = Held(bot.soldier) == 2 && g_now - bot.tool_since > 0.7;
  const bool idle = Word(firing + 0x3C) == 2, detonator = Byte(firing + 0xA6) != 0;
  const float far = Far(bot.at, bot.charge_at);
  if (bot.charge == Bot::kPlace) {
    walks = false;
    want_yaw = -Heading(eye, bot.charge_at);
    want_pitch = std::atan2(bot.charge_at.y - eye.y, std::max(Flat(eye, bot.charge_at), 0.5f)) + 0.1f;
    const bool on_it = std::abs(Turn(want_yaw - bot.yaw)) < 0.12f && std::abs(want_pitch - bot.pitch) < 0.2f;
    if (held && !detonator) {
      bot.charge_flies = true;
    } else if (held && bot.charge_flies) {
      bot.charge_flies = false;
      ++bot.charges;
      bot.charge_step = g_now;
    }
    const int want = ride && Armoured(*ride) ? 2 : 1;
    const bool gone = !ride || ride->health <= 0 || far > 8;
    if (bot.charges >= want || (bot.charges && (gone || g_now - bot.charge_step > 2.5))) {
      bot.charge = Bot::kAway;
      bot.charge_step = g_now;
      const float to = Heading(bot.charge_at, bot.at) + Random(-0.5f, 0.5f);
      bot.goal = {bot.at.x + std::sin(to) * 18, bot.at.y, bot.at.z + std::cos(to) * 18};
      bot.has_goal = true;
      bot.work = bot.defends = false;
      bot.goal_entity = 0;
      bot.goal_until = g_now + 12;
      NewWay(bot);
      return true;
    }
    if (!bot.charges && (gone || g_now - bot.charge_step > 5)) return done();
    if (held && idle && on_it) {
      if (!detonator) fire = true;
      else if (!bot.charge_flies) input.Press(kZoom);
    }
    return true;
  }
  if (bot.charge == Bot::kAway) {
    // It blows up 8 m around.
    if (far > 11.5f || g_now - bot.charge_step > 7) {
      if (far < 9) return done();
      bot.charge = Bot::kBlow;
      bot.charge_step = g_now;
    }
    return true;
  }
  walks = false;
  want_yaw = -Heading(eye, bot.charge_at);
  want_pitch = 0;
  if (held && idle && detonator && !bot.charge_fired &&
      (!g_match.protect_team || ClearOfTeam(bot, bot.charge_at, 10.f))) fire = true;
  if (held && !idle && !bot.charge_fired && g_now - bot.charge_step > 0.1) {
    bot.charge_fired = true;
    bot.charge_step = g_now;
  }
  if (g_now - bot.charge_step > (bot.charge_fired ? 1.0 : 2.5)) return done();
  return true;
}

// Prefer the planned ladder. If the survey is unfinished or a bot keeps
// circling a wall, let it reach a visible ladder on its own floor directly.
bool SeekLadder(Bot& bot) {
  if (!bot.has_goal || bot.work_since || bot.fence.until || bot.charge != Bot::kNoCharge ||
      g_now < bot.grenade_until || std::abs(bot.fall) > 4) return false;
  const bool planned = bot.ladder_exit >= 0 && bot.on < bot.way.size() &&
                       int(bot.on) == bot.ladder_exit;
  if (!planned && (g_now < bot.ladder_probe || bot.approach >= 0)) return false;
  const bool stalled = bot.stuck || g_now < bot.wall_until || bot.no_way ||
                       (bot.progress_at && g_now - bot.progress_at > 2.5);
  const bool needs_up = bot.goal.y > bot.at.y + 1.25f;
  const bool needs_down = bot.at.y > bot.goal.y + 1.25f;
  if (!planned && !stalled && !needs_up && !needs_down) return false;
  bot.ladder_probe = g_now + Random(0.45f, 0.8f);
  const Crossing* best = nullptr;
  bool best_down = false;
  float least = 1e6f;
  for (const auto& p : g_walk.passages) {
    const auto& c = p.route;
    const bool up = c.UpFrom(bot.at), down = c.DownFrom(bot.at) && (!up || bot.goal.y < bot.at.y - 1.25f);
    if ((!up && !down) || (c.ladder.entity == bot.failed_ladder && g_now < bot.ladder_retry)) continue;
    const Vec& start = down ? c.exit : c.foot;
    const Vec& end = down ? c.foot : c.exit;
    const bool chosen = planned && p.link == bot.ladder_link;
    const float distance = Flat(bot.at, start);
    if (!chosen) {
      // Don't abandon a good ground route just to climb a nearby tower.
      if (!stalled && ((!planned && bot.on < bot.way.size()) || distance > 16)) continue;
      if (!down) {
        if (end.y > std::max(bot.goal.y + 1.5f, bot.at.y + (stalled ? 4.5f : 0.f))) continue;
        if (!stalled && Flat(end, bot.goal) > Flat(bot.at, bot.goal) + 2) continue;
      } else {
        if (end.y < std::min(bot.goal.y - 1.5f, bot.at.y - (stalled ? 4.5f : 0.f))) continue;
        if (!stalled && Flat(end, bot.goal) > Flat(bot.at, bot.goal) + 2) continue;
      }
    }
    int using_it = 0;
    for (const auto& other : g_bots) {
      if (&other != &bot && other.state == Bot::kAlive && other.climb.phase != other.climb.kIdle &&
          other.climb.route.ladder.entity == c.ladder.entity) ++using_it;
    }
    const float cost = distance + 0.35f * Flat(end, bot.goal) + 14.f * using_it - (chosen ? 10.f : 0.f);
    if (cost >= least || Word(c.ladder.entity) != kLadderFunctions) continue;
    const auto obstruction = [&](float y) {
      return Ray({bot.at.x, bot.at.y + y, bot.at.z}, {start.x, start.y + y, start.z}, 0x18, nullptr, nullptr, bot.soldier);
    };
    if (distance > 0.3f && (obstruction(0.55f) || obstruction(1.45f))) continue;
    if (distance > 4) {
      const Vec mid{(bot.at.x + start.x) / 2, (bot.at.y + start.y) / 2, (bot.at.z + start.z) / 2};
      if (!Ray({mid.x, mid.y + 0.6f, mid.z}, {mid.x, mid.y - 1, mid.z}, 0x18)) continue;
    }
    least = cost;
    best = &c;
    best_down = down;
  }
  if (!best) {
    if (planned) {
      NewWay(bot);
      bot.way_again = g_now + 1;
    }
    return false;
  }
  bot.climb.Begin(*best, g_now, false, best_down);
  return true;
}

bool Climb(Bot& bot) {
  auto& climb = bot.climb;
  if (climb.phase == climb.kIdle) return false;
  const auto& c = climb.route;
  const auto& l = c.ladder;
  const auto phase = Word(l.entity) == kLadderFunctions ? climb.Step(bot.at, g_now) : climb.kFailed;
  if (phase == climb.kDone || phase == climb.kFailed) {
    const bool success = phase == climb.kDone;
    if (!success) {
      bot.failed_ladder = l.entity;
      bot.ladder_retry = g_now + 8;
      if (climb.rush) {
        bot.approach_off = g_now + 5;
        if (Approach* a = ApproachTo(bot.goal)) ++a->trouble;
      }
    }
    if (g_walk.ladder_logs++ < 30)
      REXLOG_INFO("[Bots] ladder at {:.1f} {:.1f} {:.1f}: {} after {:.1f}s, height {:.1f}/{:.1f}",
                  l.at.x, l.at.y, l.at.z, success ? "exited" : "retry elsewhere", g_now - climb.since,
                  bot.at.y - c.foot.y, c.exit.y - c.foot.y);
    climb = {};
    NewWay(bot);
    bot.trail = {};
    bot.was_at = bot.fall_at = bot.probe_at = 0;
    bot.fall = 0;
    bot.no_way = 0;
    bot.entry = -1;
    bot.ladder_probe = g_now + (success ? 1.5 : 0.2);
    if (!success) bot.stuck = 1;
    return false;
  }
  bot.travel = {};
  if (bot.tool >= 0) PutAway(bot);
  bot.work_since = 0;
  bot.fence = {};
  bot.jump = false;
  const bool approaching = phase == climb.kApproach;
  const bool down = climb.down;
  const Vec& start = down ? c.exit : c.foot;
  const float distance = Flat(bot.at, start);
  const float upright = down ? std::atan2(l.x, l.z) : std::atan2(-l.x, -l.z);
  const float heading = approaching ? Heading(bot.at, start) : upright;
  const float face = approaching && distance > 1.4f ? heading : upright;
  const float turn = TheSkill().turn * g_dt;
  const float pitch = phase == climb.kOff ? 0.f : approaching ? 0.1f : 0.55f;
  bot.yaw += std::clamp(Turn(-face - bot.yaw), -turn, turn);
  bot.pitch += std::clamp(pitch - bot.pitch, -turn, turn);
  Input input;
  // Take turns at the rungs. A tie between two approaching bots goes to
  // the earlier arrival, and the progress timeout still bounds the wait.
  if ((approaching || phase == climb.kMount) && distance < 1.6f) {
    for (const auto& other : g_bots) {
      if (&other == &bot || other.state != Bot::kAlive || other.climb.phase == climb.kIdle ||
          other.climb.route.ladder.entity != l.entity || Flat(other.at, start) > 1.6f ||
          other.at.y > bot.at.y + 1.9f) continue;
      if (other.climb.phase == climb.kUp || other.climb.phase == climb.kDown ||
          (other.climb.phase == phase && (other.climb.since < climb.since ||
           (other.climb.since == climb.since && IndexOf(other) < IndexOf(bot)))) ||
          (approaching && other.climb.phase == climb.kMount)) {
        Push(bot, input);
        return true;
      }
    }
  }
  const float to = Turn(heading + bot.yaw);
  if (approaching) {
    const float speed = std::clamp(distance * 1.8f, 0.3f, 1.f);
    input.level[kThrottle] = speed * std::cos(to);
    input.level[kStrafe] = -speed * std::sin(to);
  } else if (std::abs(to) < 0.35f) {
    input.level[kThrottle] = 1.f;
    if (phase == climb.kMount) input.level[kStrafe] = std::clamp(l.Side(bot.at) * -2.f, -0.3f, 0.3f);
  }
  // A first rung above the floor or a lip at the top can need a jump.
  if (!approaching && !down && (phase == climb.kMount || c.exit.y - bot.at.y < 0.75f) &&
      g_now - climb.moved > 1.1 && g_now >= bot.jump_again && std::abs(to) < 0.3f) {
    input.Press(kJump);
    bot.jump_again = g_now + kNextJump;
  }
  Push(bot, input);
  return true;
}

void Live(Bot& bot, const Someone& self) {
  const Skill& skill = TheSkill();
  bot.at = self.at;
  bot.soldier = self.soldier;
  if (bot.vehicle) {  // it has just got out
    bot.vehicle = 0;
    bot.target = 0;
    // Re-evaluate interaction duties and routes as infantry.
    bot.goal_entity = 0;
    bot.goal_until = 0;
    bot.was_at = 0;
    bot.hands = 0;
  }
  if (Climb(bot)) return;
  Look(bot);
  const Someone* enemy = PlayerOf(bot.enemy);
  if (enemy && (!enemy->soldier || !enemy->team || enemy->team == bot.team)) enemy = nullptr;
  if (!enemy) bot.enemy = 0;
  const bool visible = enemy && g_now - bot.enemy_seen < 0.6;
  if (visible) bot.enemy_at = enemy->at;
  const float enemy_far = enemy ? Far(bot.at, bot.enemy_at) : 1000;

  const Goal* current = CurrentGoal(bot);
  const bool holding_flag = KeepCapture(bot, current);
  const bool retarget = NeedsObjective(bot, current);
  const bool urgent = (!bot.goal_entity || bot.goal_kind != Goal::kDisarm) && !bot.work_since &&
      std::ranges::any_of(g_match.goals, [&](const Goal& g) {
        return g.kind == Goal::kDisarm && g.interaction_team == bot.team;
      });
  if (retarget || urgent || g_now >= bot.goal_until) {
    // A detour is not a change of orders. A completed or newly armed
    // station, however, takes precedence even if the old goal was far away.
    const bool en_route = bot.duty == Duty::kObjective && bot.no_way < 4 && (bot.asked || bot.approach >= 0 || bot.on < bot.way.size() ||
        (bot.goal_kind != Goal::kFlag && Flat(bot.at, bot.goal) > 14));
    const bool finishing_detour = bot.recovery.active && bot.goal_until > 0 && bot.errand == Bot::kNothing;
    if (!retarget && !urgent && bot.has_goal && (finishing_detour || (bot.goal_entity && en_route)))
      bot.goal_until = g_now + (bot.goal_entity ? 18 : 1);
    else
      NewGoal(bot);
  }
  float heading = 0;
  // Keep carrying the jump forward even if the next route is still pending.
  bool crossing = bot.vault.Following(g_now, bot.fall);
  if (crossing) heading = bot.vault.heading;
  else crossing = (bot.parapet.phase == Parapet::kIdle && LeaveRoof(bot, heading)) ||
                  CrossParapet(bot, heading) || RecoverLedge(bot, heading);
  // A free vehicle beside the walk is taken when the goal is still far.
  // This used to run only on the carrier, so on land they kept walking past it.
  if (!crossing && bot.has_goal && bot.errand == Bot::kNothing && !bot.vehicle && !bot.recovery.active && g_now >= bot.trail.until &&
      !bot.work_since && !(bot.work && bot.goal_kind == Goal::kDisarm) && bot.charge == Bot::kNoCharge &&
      !(visible && enemy_far < 18) && g_now >= bot.no_ride && g_now >= bot.ride_check && Flat(bot.at, bot.goal) > 22) {
    bot.ride_check = g_now + Random(1, 2);
    FindRide(bot, Flat(bot.at, bot.goal));
  }

  float left = crossing ? Flat(bot.at, bot.goal) : 0;
  bool walks = crossing || Walk(bot, heading, left);
  if (bot.jump && g_now < bot.vault.follow_until) crossing = true;
  const bool needs_height = bot.has_goal && bot.goal.y - bot.at.y > 2.2f;
  const bool needs_drop = bot.has_goal && bot.at.y - bot.goal.y > 2.2f;
  if (!crossing && (bot.climb.phase != bot.climb.kIdle ||
      (!bot.recovery.active && (walks || needs_height || needs_drop) && SeekLadder(bot))) && Climb(bot)) return;
  // Hunters reacquire quickly. A sentry holds a firing position for a
  // short watch, then rotates rather than camping the same spot all round.
  if (!walks && bot.has_goal && bot.duty != Duty::kObjective && !bot.step_again &&
      !bot.asked && !bot.recovery.active && left < 1.5f) {
    bot.step_again = g_now + (bot.duty == Duty::kAmbush ? Random(5, 10) : Random(.4f, 1.5f));
    bot.goal_until = std::min(bot.goal_until, bot.step_again);
  }
  if (!walks && !bot.asked && !bot.recovery.active && left < 1.5f && bot.has_goal && bot.goal_entity &&
      bot.duty == Duty::kObjective && !bot.work && bot.errand == Bot::kNothing && !enemy && g_now >= bot.step_again) {
    bot.step_again = g_now + Random(2, 5);
    const auto goal = std::ranges::find(g_match.goals, bot.goal_entity, &Goal::entity);
    if (goal != g_match.goals.end()) {
      const float angle = Random(-kPi, kPi), far = Random(1, bot.defends ? 5.f : 2.5f);
      Vec patrol{goal->at.x + std::sin(angle) * far, goal->at.y, goal->at.z + std::cos(angle) * far};
      if (FloorStep(bot.at, patrol)) {
        bot.goal = patrol;
        NewWay(bot);
      }
    }
  }
  // Only the selected defuser has an interaction job. Escorts fight on the approaches.
  const bool defusing = bot.work && bot.goal_kind == Goal::kDisarm;
  const bool runs = defusing && walks && left > 4 && enemy_far > 12;
  const bool rush_priority = bot.goal_entity && bot.goal_kind != Goal::kFlag &&
      (bot.goal_kind == Goal::kDisarm || (bot.work && left < 30));
  const bool advancing = bot.goal_entity && bot.goal_kind == Goal::kFlag && !bot.defends && bot.duty == Duty::kObjective;
  const bool near_capture = holding_flag || (advancing && left < 48);
  const bool directed = bot.goal_entity && bot.flag_ping;
  const bool medic = bot.second == Tool::kDefibrillator || bot.fifth == Tool::kDefibrillator;
  const bool helps = !crossing && (!near_capture || medic) && !rush_priority && !directed &&
      Help(bot, visible && enemy_far < (medic ? 16.f : 45.f), left, near_capture);
  const bool reviving = bot.errand == Bot::kRevive;
  if (Word(bot.player + kVehicle)) return Push(bot, {});  // it sits now
  if (helps) walks = false;
  if (!crossing && !rush_priority && !reviving && !bot.recovery.active && !(visible && enemy_far < 18)) Hunt(bot, near_capture || directed);
  Input input;
  float want_yaw = bot.yaw, want_pitch = 0;
  bool fire = false;
  float shot_range = 0;
  const Vec eye{bot.at.x, bot.at.y + 1.6f, bot.at.z};

  // Use the same fall speed and ground clearance after a roof jump or an air bailout.
  if (const double time = g_now - bot.fall_at; time > 0.06) {
    bot.fall = time < 0.5 ? (bot.at.y - bot.fall_from) / float(time) : 0;
    bot.fall_from = bot.at.y;
    bot.fall_at = g_now;
  }
  if (bot.fall < -9 && g_now >= bot.chute_again && !Ray(bot.at, {bot.at.x, bot.at.y - 9, bot.at.z}, 0x18)) {
    if (bot.roof.jumped && !bot.roof.chute_requested && g_walk.roof_logs < 32) {
      bot.roof.chute_requested = true;
      ++g_walk.roof_logs;
      REXLOG_INFO("[Bots] {} requesting parachute at {:.1f} {:.1f} {:.1f}", IndexOf(bot), bot.at.x, bot.at.y, bot.at.z);
    }
    bot.chute_until = g_now + 0.15;
    bot.chute_again = g_now + 0.7;
  }
  if (g_now < bot.chute_until) input.Press(kParachute);

  // Face the station before holding Interact. Do not break a timed hold
  // just because an enemy entered view, or wait forever on a blocked side.
  bool working = false;
  if (!crossing && bot.work && !bot.recovery.reposition && !FailedWorkSpot(bot, bot.at) &&
      left < 1.65f && Far(bot.at, bot.goal) < 1.95f &&
      (bot.work_since || ObjectiveInReach(bot.at, bot.goal, false)) &&
      (bot.work_since || bot.goal_kind == Goal::kDisarm || !visible || enemy_far > 4)) {
    working = true;
    walks = false;
    want_yaw = -Heading(bot.at, bot.goal);
    want_pitch = std::atan2(bot.goal.y + 0.4f - eye.y, std::max(left, 0.4f));
    if (bot.work_since && g_now - bot.work_since > bot.hold + 1.5) {
      bot.work_since = 0;
      bot.failed_work = bot.at;
      bot.retry_work = g_now + 12;
      NewWay(bot);
      BeginDetour(bot, true);
    } else if (bot.work_since || std::abs(Turn(want_yaw - bot.yaw)) < 0.45f) {
      if (!bot.work_since) {
        bot.work_since = g_now;
        if (g_match.rush_logs < 48) {
          ++g_match.rush_logs;
          REXLOG_INFO("[Bots] Rush team {} attempting {} at {:.1f} {:.1f} {:.1f}, hold {:.1f}s",
                      bot.team, bot.goal_kind == Goal::kArm ? "arm" : "defuse", bot.goal.x, bot.goal.y, bot.goal.z, bot.hold);
        }
        bot.goal_until = std::max(bot.goal_until, g_now + bot.hold + 2);
      }
      input.Press(kInteract);
    }
  } else {
    bot.work_since = 0;
  }

  if (working && bot.tool >= 0) PutAway(bot);
  const bool blasts = !working && bot.charge != Bot::kNoCharge && !helps && Blast(bot, eye, input, want_yaw, want_pitch, walks, fire);
  if (blasts) {
    if (bot.charge == Bot::kAway && walks) want_yaw = -heading;
  } else if (bot.tool >= 0) {
    // The tool has the trigger until it is done with.
    const bool rocket = bot.tool == 2 && (bot.second == Tool::kRocket || bot.second == Tool::kLauncher || bot.second == Tool::kMortar);
    const Ride* ride_at = bot.tool_on ? RideOf(bot.tool_on) : nullptr;
    if (ride_at && !bot.tool_used) bot.tool_at = Ahead(bot, *ride_at);
    want_yaw = -Heading(eye, bot.tool_at);
    want_pitch = std::atan2(bot.tool_at.y - eye.y, std::max(Flat(eye, bot.tool_at), 0.3f));
    const bool on_it = std::abs(Turn(want_yaw - bot.yaw)) < (ride_at ? 0.04f : rocket ? 0.02f : 0.25f) && std::abs(std::clamp(want_pitch, -1.4f, 1.4f) - bot.pitch) < (ride_at ? 0.04f : rocket ? 0.02f : 0.3f);
    if (g_now - bot.tool_since > bot.tool_time + (rocket ? 5 : 3.5) || working || (visible && enemy_far < (reviving ? 3.f : !rocket ? 14.f : bot.second == Tool::kMortar ? 30.f : 0.f))) {
      PutAway(bot);
    } else if (Held(bot.soldier) != bot.tool) {
      if (g_now >= bot.tool_taken && !Take(bot.soldier, bot.tool)) bot.tool_taken = g_now + 0.4;
    } else if (!bot.tool_used) {
      if (g_now - bot.tool_since > (reviving ? 0.4 : rocket ? 1.3 : 0.9) && on_it) {
        bot.tool_used = g_now;
        if (reviving) {
          bot.revive_attempt = g_now;
          static int attempts = 0;
          if (attempts++ < 16) REXLOG_INFO("[Bots] team {} medic using defibrillator on player {} at {:.2f} m",
                                           bot.team, bot.errand_for, Flat(bot.at, bot.tool_at));
        }
      }
    } else if (g_now - bot.tool_used < bot.tool_time) {
      // Tools may have spent seconds equipping or marking a target.
      // Only gate offensive tools: medics and repair tools aim at allies.
      fire = true;
      if (rocket && g_match.protect_team) {
        const bool mortar = bot.second == Tool::kMortar;
        Vec impact = bot.tool_at;
        if (!ride_at && !mortar) impact.y -= Over(Flat(eye, impact), 75.f, 1.f);
        fire = on_it && (!bot.tool_on || (ride_at && ride_at->team && ride_at->team != bot.team &&
                                          ClearOfTeam(bot, ride_at->at, 8.f))) &&
               ClearOfTeam(bot, impact, mortar ? 15.f : 8.f);
        if (fire && !mortar) shot_range = Far(eye, bot.tool_at);
      }
    } else if (g_now - bot.tool_used > bot.tool_time + 0.5) {
      PutAway(bot);
    }
    if (rocket || g_now - bot.tool_since > 0.5) walks = false;
  } else if (!working && !runs && !reviving && enemy && g_now - bot.enemy_seen < 2.5) {
    // Never with a tool in its hands
    if (Held(bot.soldier) != 0 && g_now >= bot.hands) {
      Take(bot.soldier, 0);
      bot.hands = g_now + 0.3;
    }
    const Vec aim{bot.enemy_at.x, bot.enemy_at.y + 1.15f, bot.enemy_at.z};
    const float far = std::max(Flat(eye, aim), 0.5f);
    if (g_now >= bot.miss_until) {
      // It misses less the longer it sees him.
      const float settled = std::clamp(1.f - float(g_now - bot.enemy_since) * 0.22f, 0.35f, 1.f);
      std::normal_distribution<float> miss(0, skill.miss * settled * kPi / 180);
      bot.miss_yaw = miss(g_random);
      bot.miss_pitch = miss(g_random) * 0.7f;
      bot.miss_until = g_now + Random(0.25f, 0.6f);
    }
    want_yaw = -Heading(eye, aim) + bot.miss_yaw;
    want_pitch = std::atan2(aim.y - eye.y, far) + bot.miss_pitch;
    const bool on_him = std::abs(Turn(want_yaw - bot.yaw)) < std::max(0.04f, 0.6f / far) && std::abs(want_pitch - bot.pitch) < std::max(0.05f, 0.8f / far);
    const bool ready = visible && g_now - bot.enemy_since > skill.react && Held(bot.soldier) <= 1;
    if (g_now < bot.grenade_until) {
      // Its hand is held back, then it flies: over him, the more the farther.
      want_yaw = -Heading(eye, bot.enemy_at);
      want_pitch = std::atan2(bot.enemy_at.y - eye.y, far) + std::clamp(far * 0.017f, 0.12f, 0.6f);
      if (g_now < bot.grenade_until - 0.5) {
        if (!g_match.protect_team || (ClearOfTeam(bot, aim, 10.f) && !FriendBetween(bot, eye, aim)))
          input.Press(kThrowGrenade);
        else bot.grenade_until = 0;
      }
    } else if (ready && far < 2.6f && g_now >= bot.knife && !FriendBetween(bot, eye, aim)) {
      input.Press(kMelee);
      bot.knife = g_now + 1.1;
    } else if (ready && on_him && (g_now < bot.fire_until || g_now >= bot.pause_until) &&
               !FriendBetween(bot, eye, aim) &&
               !Ray(eye, aim, 0x1A, nullptr, nullptr, bot.soldier, enemy->vehicle ? enemy->vehicle : enemy->soldier)) {
      shot_range = Far(eye, aim);
      if (g_now < bot.fire_until) {
        fire = true;
      } else if (g_now >= bot.pause_until) {
        fire = true;
        const bool single = bot.slow || bot.close;
        bot.fire_until = g_now + (single ? 0.08 : far > 45 ? Random(0.15f, 0.35f) : Random(0.35f, 0.9f));
        bot.pause_until = bot.fire_until + (bot.slow ? Random(1.0f, 1.8f) : bot.close ? Random(0.45f, 0.8f) : far > 45 ? Random(0.35f, 0.7f) : Random(0.15f, 0.4f));
      }
    }
    if (ready && !working && far > 9 && far < 34 && g_now >= bot.grenade && g_now - bot.enemy_since > 1.2 && !FriendBetween(bot, eye, aim) &&
        (!g_match.protect_team || ClearOfTeam(bot, aim, 10.f))) {
      bot.grenade = g_now + Random(16, 40);
      if (Chance(0.35f + 0.12f * float(Level()))) {
        bot.grenade_until = g_now + 1.1;
        bot.fire_until = 0;
        fire = false;
      }
    }
    // Its other weapons, now and then
    if (ready && !fire && g_now >= bot.grenade_until && !FriendBetween(bot, eye, aim)) {
      if (bot.second == Tool::kLauncher && far > 18 && far < 75 && g_now >= bot.second_again && Chance(0.25f * g_dt) &&
          (!g_match.protect_team || ClearOfTeam(bot, aim, 8.f))) {
        if (UseTool(bot, 2, {bot.enemy_at.x, bot.enemy_at.y + 0.3f + Over(far, 75, 1), bot.enemy_at.z}, 0.2f)) bot.second_again = g_now + Random(16, 30);
      } else if (bot.fifth == Tool::kSensor && far > 12 && far < 35 && g_now >= bot.fifth_again && Chance(0.3f * g_dt)) {
        if (UseTool(bot, 5, {bot.enemy_at.x, bot.enemy_at.y + 1 + far * 0.25f, bot.enemy_at.z}, 0.25f)) bot.fifth_again = g_now + Random(30, 60);
      }
    }
    if (far > 28 && visible && g_now >= bot.grenade_until) input.Press(kZoom);
    // Not into him, and slower while it shoots far. To a live charge it goes on, whoever stands there.
    if (!crossing && visible && far < (defusing ? 1.5f : 6.f)) walks = false;
    if (!crossing && !bot.recovery.active && !bot.work && !advancing && !bot.flag_ping && bot.slow && visible && far > 30) walks = false;
  } else if (!working && walks) {
    want_yaw = bot.parapet.phase == Parapet::kBack ? -bot.parapet.Heading() : -heading;
  }
  auto& fence = bot.fence;
  if (fence.until && (!walks || enemy || working || helps || blasts || bot.tool >= 0 ||
      g_now < bot.grenade_until || !g_match.destruction || NearRide(fence.at) ||
      (fence.from >= 0 && (bot.on >= bot.way.size() || RouteNode(bot.leg, false) != fence.to ||
                          !AllowFence(fence.from, fence.to))))) {
    fence = {};
    bot.probe_at = 0;
  }
  if (fence.until) {
    const Vec aim{fence.at.x + .3f * (fence.at.x - eye.x),
                  fence.at.y + .3f * (fence.at.y - eye.y),
                  fence.at.z + .3f * (fence.at.z - eye.z)};
    Vec hit;
    const bool melee = fence.action == FenceAction::kMelee;
    const bool same = Ray(eye, aim, 0x18, &hit, nullptr, bot.soldier) &&
                      bfbc2::bot_navigation::SamePanel(fence.at, hit);
    if (g_now >= fence.until || (!same && !fence.tried)) {
      // A hole at the aim point isn't a passage for a standing soldier.
      const Vec& end = fence.landing;
      const bool open = BodyClear(bot.at, end) &&
          !Ray({bot.at.x, bot.at.y + .65f, bot.at.z}, {end.x, end.y + .65f, end.z}, 0x18) &&
          !Ray({bot.at.x, bot.at.y + 1.12f, bot.at.z}, {end.x, end.y + 1.12f, end.z}, 0x18);
      if (fence.tried && g_walk.fence_logs < 24) {
        ++g_walk.fence_logs;
        REXLOG_INFO("[Bots] {} at fence {:.1f} {:.1f} {:.1f} after {}: {}", IndexOf(bot),
                    fence.at.x, fence.at.y, fence.at.z, melee ? "melee" : "burst", open ? "open" : "still blocked");
      }
      if (!open && same && melee && fence.tried) {
        fence.action = FenceAction::kFire;
        fence.tried = 0;
        fence.until = g_now + 1.2;
        walks = false;
      } else {
        const bool replan = !open && fence.tried && fence.from >= 0;
        if (!open && fence.tried) {
          if (replan) g_walk.failed_fences.insert(std::minmax(fence.from, fence.to));
          if (g_walk.failed_panels.size() == 128) g_walk.failed_panels.erase(g_walk.failed_panels.begin());
          g_walk.failed_panels.push_back(fence.at);
        }
        fence = {};
        bot.probe_at = 0;
        if (replan) {
          NewWay(bot);
          bot.entry = -1;
          walks = false;
        } else if (!open && CanDetour(bot)) {
          BeginDetour(bot);
          walks = false;
        }
      }
    } else {
      want_yaw = -Heading(eye, fence.at);
      want_pitch = std::atan2(fence.at.y - eye.y, std::max(Flat(eye, fence.at), 0.4f));
      walks = melee && !fence.tried && Flat(bot.at, fence.at) > .9f;
      const int held = Held(bot.soldier);
      const float tolerance = melee ? .18f : .04f;
      if (same && !walks && (held == 0 || held == 1) && g_now >= bot.reload &&
          std::abs(Turn(want_yaw - bot.yaw)) < tolerance && std::abs(want_pitch - bot.pitch) < tolerance &&
          !FriendBetween(bot, eye, hit)) {
        if (melee && !fence.tried && g_now >= bot.knife) {
          input.Press(kMelee);
          fence.tried = g_now;
          fence.until = g_now + .9;
          bot.knife = g_now + 1.1;
        } else if (!melee && (!fence.tried || g_now - fence.tried < .3)) {
          shot_range = Far(eye, hit);
          fire = true;
        }
      }
    }
  }
  // Its weapon is in its hands again after a tool, a pistol, a vehicle.
  if (bot.tool < 0 && !blasts && g_now >= bot.hands && g_now >= bot.grenade_until) {
    bot.hands = g_now + 0.6;
    if (Held(bot.soldier) > 0) Take(bot.soldier, 0);
  }
  if (!enemy && !fence.until && bot.fired > (bot.slow ? 0.2 : 1.0)) {
    bot.fired = 0;
    bot.reload = g_now + 0.2;
  }
  if (!working && g_now < bot.reload && bot.tool < 0 && !blasts) input.Press(kReload);
  // Where nothing happens it looks around.
  if (!walks && !enemy && !working && !helps && !blasts && bot.tool < 0 && !fence.until) {
    if (g_now >= bot.glance_again) {
      bot.glance = bot.goal_entity && bot.duty != Duty::kObjective ? Turn(bot.watch + Random(-.85f, .85f))
                                                                  : Turn(bot.yaw + Random(-2.2f, 2.2f));
      bot.glance_again = g_now + Random(1.2f, 2.8f);
    }
    want_yaw = bot.glance;
  }

  const float turn = skill.turn * g_dt;
  want_pitch = std::clamp(want_pitch, -1.4f, 1.4f);
  bot.yaw += std::clamp(Turn(want_yaw - bot.yaw), -turn, turn);
  bot.pitch += std::clamp(want_pitch - bot.pitch, -turn * 0.8f, turn * 0.8f);

  // The target can be visible around a corner while the actual barrel
  // still points into it. Check the final aim on every tick of a burst.
  if (fire && shot_range > 0) {
    if (bot.tool < 0) {
      const uint32_t target = enemy ? (enemy->vehicle ? enemy->vehicle : enemy->soldier) : 0;
      const float range = fence.until ? shot_range + .3f : shot_range;
      Vec impact;
      // A shot at a destructible panel may stop on that exact face. Never
      // waive the obstruction check for a different hit or a combat shot.
      if (Ray(eye, AimEnd(bot, eye, range), 0x1A, &impact, nullptr, bot.soldier, target) &&
          (!fence.until || !bfbc2::bot_navigation::SamePanel(fence.at, impact))) fire = false;
      shot_range += 2.f;
    }
    if ((g_match.protect_team || fence.until) && FriendBetween(bot, eye, AimEnd(bot, eye, shot_range))) fire = false;
  }
  // Start the burst only once the trigger is allowed, then give the
  // collision mesh a moment to update before checking the crossing.
  if (fire && fence.until && !fence.tried) {
    fence.tried = g_now;
    fence.until = g_now + .5;
  }
  if (fire && bot.tool < 0 && !blasts) bot.fired += g_dt;

  float throttle = 0, strafe = 0;
  if (walks) {
    // Running back and forth is movement, not progress. Measure the
    // current leg (or remaining approach cost), not distance to the flag.
    if (!bot.progress_at || bot.leg_left < bot.progress_left - .5f) {
      bot.progress_at = g_now;
      bot.progress_left = bot.leg_left;
    }
    const bool loop = g_now - bot.progress_at > 2.5 && !working && !helps;
    if (crossing || bot.recovery.active || (bot.asked && g_now - bot.asked_at < 1)) {
      bot.was_at = bot.progress_at = 0;
    } else if (!loop && (!bot.was_at || Flat(bot.at, bot.was) > 0.8f)) {
      if (bot.was_at && g_now - bot.was_at < 1.0) bot.stuck = 0;
      bot.was = bot.at;
      bot.was_at = g_now;
    } else if (loop || g_now - bot.was_at > 0.9) {
      bot.was_at = g_now;
      if (loop) {
        bot.progress_at = 0;
        bot.stuck = std::max(bot.stuck, 1);
      }
      const int again = ++bot.stuck;
      if (bot.asked) {
        nav_cancel_path(IndexOf(bot));
        bot.asked = false;
      }
      bot.probe_at = bot.escape_until = 0;
      if (again % 2 == 0 && g_now >= bot.wall_until) {
        bot.aside = bot.aside < 0 ? 1.f : -1.f;
        bot.wall_side = -bot.wall_side;
      }
      if (bot.approach >= 0) {
        // Not a word to the walking map: it knows nothing of these places.
        if (again == 2 && g_now >= bot.jump_again && g_now >= bot.vault.until) bot.jump = true;
        if (again >= 4) {
          bot.approach_off = g_now + 6;
          if (Approach* a = ApproachTo(bot.goal)) ++a->trouble;
        }
      } else if (again >= 2 && g_walk.ready && !g_walk.slopes) {
        // Only measured slopes belong on the shared map. A missed turn
        // or a crowded doorway must not cut the exit for every soldier.
        nav_repair_around(g_walk.grid, &MapRay, bot.at.x, bot.at.y, bot.at.z, g_walk.grid->cell,
                          bot.leg.x - bot.at.x, bot.leg.z - bot.at.z);
      }
      if (again >= 8 && bot.no_way >= 3 && !bot.goal_entity) bot.goal_until = bot.errand_until = 0;
      if (!blasts && (bot.goal_entity || left > 1.5f) && CanDetour(bot) && !TryFence(bot, true)) BeginDetour(bot);
    }

    // Forward and sideways of where it looks; +1 sideways is to the left there.
    const float to = Turn(heading + bot.yaw);
    throttle = std::cos(to);
    strafe = -std::sin(to);
    auto& recovery = bot.recovery;
    // ChangePose toggles either way. A forward sprint requests standing
    // without crouching an upright soldier or sprinting through the turn.
    if (recovery.active && recovery.moved && !recovery.reposition && !recovery.tried_stand &&
        (recovery.escaping || recovery.retries || bot.stuck || g_now - recovery.moved > .25) &&
        !enemy && !bot.jump && !blasts && bot.tool < 0 && g_now >= bot.reload && g_now >= bot.grenade_until &&
        std::abs(to) < .25f && !Ray({bot.at.x, bot.at.y + .35f, bot.at.z},
                                   {bot.at.x, bot.at.y + 1.8f, bot.at.z}, 0x18, nullptr, nullptr, bot.soldier)) {
      input.Press(kSprint);
      recovery.tried_stand = true;
    }
    if (crossing) {
      if (bot.parapet.phase == Parapet::kTurn) throttle = strafe = 0;
      const bool run_up = bot.parapet.phase == Parapet::kRun || (g_now < bot.roof.until && !bot.roof.jumped);
      if (!enemy && (bot.jump || run_up) && std::abs(to) < .4f) input.Press(kSprint);
    } else if (!recovery.active && !fence.until && (!enemy || blasts || runs) && !working && bot.tool < 0 && left > (runs ? 4.f : 10.f) &&
               Flat(bot.at, bot.leg) > 1.5f && std::abs(to) < 0.4f && g_now >= bot.aside_until) input.Press(kSprint);
  } else {
    bot.was_at = bot.progress_at = 0;
    // A deliberate stop to fight or use a tool isn't a failed step.
    if (bot.recovery.active && bot.recovery.moved) bot.recovery.moved = g_now;
    if (!bot.recovery.active && enemy && visible && !reviving && !working && !blasts && bot.tool < 0 && !fence.until) {
      // It does not stand still in front of him.
      if (g_now >= bot.aside_until) {
        bot.aside = Random(-1, 1);
        bot.aside_until = g_now + Random(0.5f, 1.2f);
      }
      strafe = bot.slow ? bot.aside * 0.4f : bot.aside;
    }
  }
  // Use the host's normal respawn action, never a teleport or player removal.
  // A pending search can withhold movement input for the entire stall.
  const bool travelling = bot.has_goal && Far(bot.at, bot.goal) > 3 && (walks || bot.asked || bot.recovery.active) &&
      !enemy && !working && !helps && !blasts && bot.tool < 0 && !holding_flag && !bot.recovery.reposition &&
      !std::ranges::any_of(g_match.goals, [&](const Goal& goal) {
        return goal.CaptureFor(bot.team) && goal.NearFlag(bot.at);
      });
  if (bot.travel.Due(bot.at, g_now, travelling) && !crossing && !bot.jump && g_now >= bot.jump_again && !fence.until &&
      std::abs(bot.fall) < 2 && self.ours && !self.person && Ours(bot.player) &&
      Word(bot.player + kInput) == InputOf(bot) && Word(bot.player + kSoldier) == self.soldier &&
      !Word(bot.player + kVehicle)) {
    REXLOG_INFO("[Bots] {} requesting respawn after {:.1f}s stuck at {:.1f} {:.1f} {:.1f}",
                IndexOf(bot), g_now - bot.travel.since, bot.at.x, bot.at.y, bot.at.z);
    if (bot.at.y - bot.goal.y >= RoofExit::kMinDrop)
      REXLOG_INFO("[Bots] {} roof search: {} probes, {} dry landings, {} clear launches, {} jump inputs, goal height {:.1f}",
                  IndexOf(bot), bot.roof.probes, bot.roof.landings, bot.roof.clearances, bot.roof.jumps, bot.goal.y);
    bot.redeploy_from = bot.at;
    bot.travel = {};
    NewWay(bot);
    Call(&sub_82CB2590, {self.soldier});
    return;
  }
  if (bot.jump) {
    if (walks) {
      input.Press(kJump);
      if (bot.roof.jumped) {
        ++bot.roof.jumps;
        if (g_walk.roof_logs < 32) {
          ++g_walk.roof_logs;
          REXLOG_INFO("[Bots] {} jumping off roof at {:.1f} {:.1f} {:.1f}", IndexOf(bot), bot.at.x, bot.at.y, bot.at.z);
        }
      }
      bot.jump_again = g_now + kNextJump;
    }
    bot.jump = false;
  }
  input.level[kThrottle] = throttle;
  input.level[kStrafe] = strafe;
  input.level[kFire] = fire ? 1.f : 0.f;
  Push(bot, input);
}

// ---- Each step of the server

// The names that the game's own files give them (Objects/Vehicles and Objects/Weapons/Stationary, all of them).
Ride::Kind KindOf(const std::string& name) {
  const auto id_lower = Small(name.substr(name.find_last_of("/\\") + 1));
  if (id_lower == "corsair" || id_lower == "us_corsair" || id_lower == "zero" || id_lower == "zero_fighter") return Ride::kPlane;
  if (id_lower == "lcvp" || id_lower == "lcvp-landingcraft") return Ride::kBoat;
  constexpr static std::pair<std::string_view, Ride::Kind> kKinds[] = {
      {"willys", Ride::kCar}, {"kurogane", Ride::kCar}, {"cobra", Ride::kCar}, {"cart", Ride::kCar},
      {"humv", Ride::kCar}, {"cavj", Ride::kCar}, {"vodn", Ride::kCar}, {"cobr", Ride::kCar}, {"quad", Ride::kCar},
      {"trck", Ride::kCar}, {"g69v", Ride::kCar}, {"m151v", Ride::kCar}, {"tuktukv", Ride::kCar},
      {"sherman", Ride::kTank}, {"chi-ha", Ride::kTank}, {"stalkert2", Ride::kTank}, {"blackeagle", Ride::kTank},
      {"m1a2", Ride::kTank}, {"t90r", Ride::kTank}, {"m3a3", Ride::kTank}, {"bmd3", Ride::kTank},
      {"bmda", Ride::kTank}, {"m48v", Ride::kTank}, {"t54v", Ride::kTank}, {"mrkv", Ride::kTank},
      {"pblb", Ride::kBoat}, {"pbrv", Ride::kBoat}, {"jets", Ride::kBoat}, {"pwc", Ride::kBoat},
      {"ah60", Ride::kHeli}, {"ah64", Ride::kHeli}, {"mi24", Ride::kHeli}, {"mi24 hind", Ride::kHeli},
      {"mi28", Ride::kHeli}, {"hueyv", Ride::kHeli}, {"ka52", Ride::kHeli},
      {"hmg", Ride::kGun}, {"bofors", Ride::kGun}, {"x312", Ride::kGun}, {"kord", Ride::kGun},
      {"x307", Ride::kGun}, {"qlz8", Ride::kGun}, {"zu23", Ride::kGun}, {"vads", Ride::kGun},
      {"tow2", Ride::kRocketGun}, {"korn", Ride::kRocketGun},
  };
  for (const auto& [id, kind] : kKinds) {
    if (id == id_lower) return kind;
  }
  return Ride::kOther;
}

void SeeRides() {
  Match& m = g_match;
  m.rides.clear();
  for (const uint32_t entity : All(kVehicleClass)) {
    if (!Active(entity)) continue;
    const uint32_t data = Word(entity + 0xC);
    auto known = m.kinds.find(data);
    if (known == m.kinds.end()) {
      const auto name = Text(data + 0xC);
      known = m.kinds.emplace(data, KindOf(name)).first;
      if (m.carrier) REXLOG_INFO("[Carrier] vehicle '{}' kind {} height {:.1f}", name, int(known->second), Place(entity).y);
    }
    Ride ride;
    ride.kind = known->second;
    ride.entity = entity;
    const uint32_t at = Matrix(entity), begin = Word(entity + 0x90), end = Word(entity + 0x94);
    ride.at = {Real(at + 0x30), Real(at + 0x34), Real(at + 0x38)};
    if (!Good(ride.at) || !begin || end <= begin) continue;
    ride.up = {Real(at + 0x10), Real(at + 0x14), Real(at + 0x18)};
    ride.front = {Real(at + 0x20), Real(at + 0x24), Real(at + 0x28)};
    ride.heading = std::atan2(ride.front.x, ride.front.z);
    if (!std::isfinite(ride.heading)) continue;
    // A soldier has his health in himself, a vehicle in its armour at +0x114
    // (its virtual functions sub_82C9DD08 and sub_82C9DD00 ask that).
    if (const uint32_t armour = Word(entity + 0x114)) {
      Call(&sub_82C6BF88, {armour});
      ride.whole = float(g_ctx->f1.f64);
      Call(&sub_82C6BEB0, {armour});
      ride.health = float(g_ctx->f1.f64);
    }
    if (!std::isfinite(ride.whole) || !std::isfinite(ride.health)) ride.whole = ride.health = 0;
    if (ride.whole <= 0) ride.whole = ride.health = 1;  // nothing can hurt it; the game lets people in as well
    ride.hangs = m.carrier && ride.kind == Ride::kBoat && ride.at.y > m.rack_low && ride.at.y < m.rack_high;
    Match::Past& past = m.past[entity];
    if (!past.time) past = {ride.at, g_now, g_now, 0, {}};
    if (const double time = g_now - past.time; time > 0.25) {
      const float each = 1 / float(time);
      const Vec moves{(ride.at.x - past.at.x) * each, (ride.at.y - past.at.y) * each, (ride.at.z - past.at.z) * each};
      past = {ride.at, g_now, past.used, Far(ride.at, past.at) * each, moves};
    }
    ride.seats = int(std::min<uint32_t>((end - begin) / 4, uint32_t(ride.who.size())));
    for (int i = 0; i < ride.seats; ++i) {
      const uint32_t seat = Word(begin + 4 * uint32_t(i)), who = seat ? Word(seat + 0xE8) : 0;
      ride.who[size_t(i)] = who;
      if (who && !ride.team) ride.team = int(Word(who + kTeam));
    }
    if (ride.team) past.used = g_now;
    ride.speed = past.speed;
    ride.moves = past.moves;
    ride.stood = g_now - past.used;
    m.rides.push_back(ride);
  }
}

bool See(uint32_t players) {
  const uint32_t context = Call(&sub_82C11398, {});
  if (!context || Word(context + 0x2C) != players) return false;
  const uint32_t level = Word(context + 0x30), parts = level ? Word(level + 0x78) : 0;
  const uint32_t teams = parts ? Word(parts + 4) : 0, spawns = parts ? Word(parts + 8) : 0, clock = Word(context + 0xC);
  if (!teams || !spawns || !clock) return false;
  Match& m = g_match;
  const bool other_level = m.level != level || m.spawns != spawns;
  m.context = context;
  m.players = players;
  m.level = level;
  m.teams = teams;
  m.spawns = spawns;
  m.rays = Word(context + 4);
  m.step = Word(clock);
  if (other_level) {
    ForgetWalking();
    m.orders = {};
    m.squads = {};
    for (auto& bot : g_bots) bot.retake = bot.next_flag = 0;
    m.squads_at = 0;
    m.rush_logs = m.conquest_logs = m.carrier_logs = 0;
    m.live_since.clear();
    m.logged_flags = false;
    m.goals.clear();
    m.stations.clear();
    m.kinds.clear();
    m.banned.clear();
    m.roads = {};
    m.past.clear();
    m.lost.clear();
    m.bounds_at = 0;
    m.goals_at = 0;
    m.began = g_now;
  }
  SeeRides();
  if (other_level) m.all.clear();
  const float elapsed = float(g_now - m.sample_at);
  m.sample_at = g_now;
  m.previous.swap(m.all);
  m.all.clear();
  const uint32_t begin = Word(players + 0x58), end = Word(players + 0x5C);
  if (begin && end > begin && end - begin <= 4 * 64) {
    for (uint32_t at = begin; at < end; at += 4) {
      Someone one;
      one.player = Word(at);
      if (!one.player) continue;
      one.number = Word(one.player + kNumber);
      one.team = int(Word(one.player + kTeam));
      one.ours = Ours(one.player);
      one.person = !one.ours && !Byte(one.player + kIsComputer);
      one.squad = Word(one.player + kSquad);
      one.joined_squad = g_now;
      one.body = Word(one.player + kSoldier);
      if (one.body) {
        one.health = Real(one.body + 0x34);
        const uint32_t vehicle = Word(one.player + kVehicle);
        const Ride* ride = RideOf(vehicle);
        if (ride) {
          one.vehicle = vehicle;
          one.seat = int(Word(one.player + kSeat));
          one.at = ride->at;
          if (ride->speed < 90.f) one.motion = ride->moves;
        } else {
          one.at = Place(one.body);
        }
        if (!Good(one.at)) one.body = 0;
        else if (one.health > 0) one.soldier = one.body;
      }
      // Server commands may refresh this snapshot more than once per tick.
      const auto prev = std::ranges::find(m.previous, one.player, &Someone::player);
      if (prev != m.previous.end() && prev->team == one.team && prev->number == one.number && prev->person == one.person) {
        if (one.squad == prev->squad) one.joined_squad = prev->joined_squad;
        if (one.soldier && one.soldier == prev->soldier) {
          one.order_down = prev->order_down;
          if (!one.vehicle && !prev->vehicle && elapsed > .001f && elapsed < .25f) {
            const float vx = (one.at.x - prev->at.x) / elapsed, vz = (one.at.z - prev->at.z) / elapsed;
            if (vx * vx + vz * vz < 144.f) one.motion = {vx, 0, vz};
          }
        }
        // A detached corpse can outlive its player->soldier link. Keep only the last
        // position for a short rescue window, never dereference the old soldier.
        if (!one.soldier && !one.vehicle && one.team && !prev->vehicle) {
          one.revive_until = prev->soldier ? g_now + 7.0 : prev->revive_until;
          // Don't send a medic back into the spot a teammate just redeployed from.
          if (one.revive_until && one.ours && std::ranges::any_of(g_bots, [&](const Bot& bot) {
                return bot.player == one.player && bot.redeploy_from.has_value();
              })) one.revive_until = 0;
          if (!one.body && one.revive_until > g_now) one.at = prev->at;
        }
      }
      m.all.push_back(one);
    }
  }
  if (other_level) {
    // They come anew, the same people: their kits and points were the last level's.
    for (Bot& bot : g_bots) {
      if (bot.state == Bot::kGone) continue;
      const Someone* self = PlayerOf(bot.player);
      if (self && !Word(bot.player + kSoldier)) {
        const uint32_t player = bot.player;
        Remove(bot);
        std::erase_if(m.all, [player](const Someone& s) { return s.player == player; });
      }
    }
    g_next_new = g_now + 3;
    g_clans.clear();
  }
  return true;
}

void CountCapturers(Goal& goal, const Goal* previous) {
  // A crew moves as one unit. Don't count the seats in a passing transport
  // as a whole capture group, or let roster reordering replace the first arrivals.
  const auto count = [&](const Someone& one) {
    if (!one.soldier || !one.team || !goal.NearFlag(one.at)) return;
    if (one.vehicle) {
      const auto* ride = RideOf(one.vehicle);
      if (one.seat || !ride || ride->speed >= 2 || (ride->kind != Ride::kTank && ride->kind != Ride::kCar)) return;
    }
    if (one.person) return goal.group.Arrive(one.player, one.team);
    // A bot crossing on its way elsewhere can contest the point but
    // isn't a reason to send the incoming capture group away.
    const auto bot = std::ranges::find(g_bots, one.player, &Bot::player);
    goal.group.Arrive(one.player, one.team, bot != g_bots.end() && bot->goal_entity == goal.entity && bot->duty == Duty::kObjective);
  };
  for (const auto& one : g_match.all)
    if (one.person) count(one);
  if (previous) {
    for (const auto player : previous->group.players) {
      const auto* one = player ? PlayerOf(player) : nullptr;
      if (one && one->ours) count(*one);
    }
  }
  for (const auto& one : g_match.all)
    if (one.ours && !goal.group.Contains(one.player)) count(one);
}

// A loss can happen while every squad is already en route. Send a nearby
// response once, without pulling the capture group off another point.
void Counterattack(const Goal& lost) {
  if (lost.Covered(lost.lost_by)) return;
  std::vector<std::pair<float, int>> nearby;
  Bot* driver = nullptr;
  float closest = std::numeric_limits<float>::max();
  for (Bot& bot : g_bots) {
    if (bot.state != Bot::kAlive || bot.team != lost.lost_by || bot.flag_ping || bot.retake ||
        bot.errand != Bot::kNothing || bot.charge != Bot::kNoCharge) continue;
    const Someone* one = PlayerOf(bot.player);
    if (!one || !one->soldier || one->team != bot.team) continue;
    if (std::ranges::any_of(g_match.goals, [&](const Goal& g) {
          return g.entity != lost.entity && g.Capturing(bot.team, bot.player);
        })) continue;
    const float far = Flat(one->at, lost.at);
    if (!one->vehicle) {
      nearby.emplace_back(far, IndexOf(bot));
    } else if (!one->seat && far < closest) {
      const auto* ride = RideOf(one->vehicle);
      if (!ride || (ride->kind != Ride::kTank && ride->kind != Ride::kCar)) continue;
      closest = far;
      driver = &bot;
    }
  }
  std::ranges::sort(nearby);
  if (driver) driver->retake = lost.entity;
  const size_t soldiers = driver ? 2 : 3;
  for (size_t i = 0; i < std::min(soldiers, nearby.size()); ++i)
    g_bots[size_t(nearby[i].second)].retake = lost.entity;
}

void FindGoals() {
  Match& m = g_match;
  if (g_now < m.goals_at) return;
  m.goals_at = g_now + 0.7;
  std::vector<Goal> previous;
  if (m.FlagBattle()) previous.swap(m.goals);
  else m.goals.clear();
  // Some converted deathmatch levels still contain flag or station entities.
  if (TeamsInPlay() == 4) {
    m.defuser.clear();
    return;
  }
  bool charges = false;
  for (const uint32_t entity : All(kInteractionClass)) {
    // TU6 GameInteractionEntityData (8357A0D0): TeamId, HoldToInteractTime,
    // InteractionEntityType. Converted maps can reverse the attacking side.
    const auto data = Word(entity + 0xC);
    if (!data) continue;
    uint32_t kind = Word(data + 0xAC);
    // Converted Rush stations also retain their explicit Arm / Defuse names.
    const auto name = Small(Text(data + 0xC));
    if (name == "arm") kind = 2;
    else if (name == "defuse") kind = 3;
    if (kind != 2 && kind != 3) continue;
    charges = true;
    if (const Vec at = Place(entity); Good(at) && std::ranges::none_of(m.stations, [&](const Vec& v) { return Far(v, at) < 0.8f; }) && m.stations.size() < 24)
      m.stations.push_back(at);
    if (!Active(entity)) continue;
    const auto side = Word(data + 0xA0);
    const auto hold = Real(data + 0xA4);
    const int team = side == 1 || side == 2 ? int(side) : (kind == 2 ? 1 : 2);
    m.goals.push_back({kind == 2 ? Goal::kArm : Goal::kDisarm, entity, Place(entity), 0, team,
                       hold > 0 && hold <= 15 ? hold : (kind == 2 ? 2.f : 5.f)});
  }
  // Whoever has to defuse: how far away they are when a charge is set, and whether they come (Rush, 28 Dec 2026: of the
  // first four charges none was even tried).
  for (const auto& goal : m.goals) {
    if (goal.kind != Goal::kDisarm) continue;
    double& since = m.live_since.try_emplace(goal.entity, g_now - 1000).first->second;
    const bool known = g_now - since < 60;
    if (known) continue;
    since = g_now;
    float nearest = 1000;
    int alive = 0;
    for (const Bot& bot : g_bots) {
      if (bot.state != Bot::kAlive || bot.team != goal.interaction_team) continue;
      ++alive;
      nearest = std::min(nearest, Flat(bot.at, goal.at));
    }
    if (m.rush_logs < 48)
      REXLOG_INFO("[Bots] Rush: a charge is live at {:.1f} {:.1f} {:.1f}; team {} has {} bots alive, the nearest {:.0f} m away",
                  goal.at.x, goal.at.y, goal.at.z, goal.interaction_team, alive, nearest);
  }
  // One of them defuses, whoever is there first; the others cover him. All of them on their knees around it were shot
  // one after the other (log 168: four tries at one charge within 6 s, and it blew up).
  std::erase_if(m.defuser, [&](const auto& one) { return std::ranges::none_of(m.goals, [&](const Goal& g) { return g.entity == one.first && g.kind == Goal::kDisarm; }); });
  for (const auto& goal : m.goals) {
    if (goal.kind != Goal::kDisarm) continue;
    const Approach* way = ApproachTo(goal.at);
    uint32_t& who = m.defuser[goal.entity];
    uint32_t best = 0;
    float least = std::numeric_limits<float>::max();
    for (const Bot& bot : g_bots) {
      if (bot.state != Bot::kAlive || bot.team != goal.interaction_team || bot.vehicle) continue;
      if (std::ranges::any_of(m.defuser, [&](const auto& one) { return one.first != goal.entity && one.second == bot.player; })) continue;
      const int node = way ? way->At(bot.at) : -1;
      float cost = node >= 0 ? way->nodes[size_t(node)].cost : Flat(bot.at, goal.at) + 3 * std::abs(bot.at.y - goal.at.y);
      cost += 8.f * float(bot.stuck) - (bot.player == who ? bot.work_since ? 50.f : 7.f : 0.f);
      if (cost < least) least = cost, best = bot.player;
    }
    who = best;
  }
  if (charges && !m.logged_flags && !m.goals.empty() && g_now - m.began > 5) {
    m.logged_flags = true;
    for (const auto& goal : m.goals)
      REXLOG_INFO("[Bots] Rush active {} team {} at {:.1f} {:.1f} {:.1f}, hold {:.1f}s",
                  goal.kind == Goal::kArm ? "arm" : "defuse", goal.interaction_team,
                  goal.at.x, goal.at.y, goal.at.z, goal.hold);
  }
  size_t flag_count = 0;
  if (!charges || (m.carrier && m.goals.empty())) {  // the flags of such a match are only the two bases
    const auto flags = All(kFlagClass);
    flag_count = flags.size();
    for (const uint32_t entity : flags) {
      if (!Byte(entity + 0xAD) || Byte(Word(entity + 0xC) + 0x13A)) continue;
      // TU6 82E3C1F8 switches +7C to the raising team at neutralization.
      // Only 82E51C10 sets +AC when the flag reaches the top.
      const auto old = std::ranges::find(previous, entity, &Goal::entity);
      const Goal* before = old == previous.end() ? nullptr : &*old;
      auto flag = Goal::Flag(entity, Place(entity), int(Word(entity + 0x7C)), Byte(entity + 0xAC) != 0, before);
      CountCapturers(flag, before);
      m.goals.push_back(flag);
    }
  }
  std::erase_if(m.goals, [](const Goal& g) { return !Good(g.at); });
  for (const auto& old : previous) {
    if (!old.owner) continue;
    const auto flag = std::ranges::find(m.goals, old.entity, &Goal::entity);
    if (flag != m.goals.end() && flag->lost_by == old.owner) Counterattack(*flag);
  }
  if (m.carrier && !m.logged_flags && g_now - m.began > 5) {
    m.logged_flags = true;
    REXLOG_INFO("[Carrier] {} capture goals from {} flags", m.goals.size(), flag_count);
  }
  if (flag_count && !charges && m.conquest_logs < 8 && g_now - m.began >= 10 + 20 * m.conquest_logs) {
    ++m.conquest_logs;
    for (int team : {1, 2}) {
      int alive = 0, attacking = 0, near_flag = 0, waiting = 0, detouring = 0, riding = 0, boarding = 0;
      int drivers = 0, moving = 0, responding = 0;
      int infantry = 0, walking = 0, walking_pending = 0, walking_detour = 0, searching = 0, stalled = 0;
      for (const Bot& bot : g_bots) {
        if (bot.state != Bot::kAlive || bot.team != team) continue;
        ++alive;
        riding += bot.vehicle != 0;
        boarding += bot.errand == Bot::kBoard;
        responding += bot.retake != 0;
        const Ride* ride = bot.vehicle ? RideOf(bot.vehicle) : nullptr;
        if (ride && ride->who[0] == bot.player && (ride->kind == Ride::kTank || ride->kind == Ride::kCar)) {
          ++drivers;
          moving += ride->speed >= 1;
        }
        if (!bot.vehicle) {
          const auto* self = PlayerOf(bot.player);
          const bool moving_on_foot = self && std::hypot(self->motion.x, self->motion.z) >= .5f;
          ++infantry;
          walking += moving_on_foot;
          waiting += bot.asked;
          walking_pending += bot.asked && moving_on_foot;
          detouring += bot.recovery.active;
          walking_detour += bot.recovery.active && moving_on_foot;
          searching += !bot.recovery.route.open.empty();
          stalled += bot.travel.since >= 0 && g_now - bot.travel.since > 10;
        }
        const Goal* goal = CurrentGoal(bot);
        if (!goal || !goal->CaptureFor(team)) continue;
        ++attacking;
        near_flag += goal->NearFlag(bot.at);
      }
      REXLOG_INFO("[Bots] Conquest team {}: {}/{} flags held ({} entities), {}/{} bots attacking, {} near flag, "
                  "{}/{} infantry moving, {} awaiting paths ({} moving), {} detouring ({} moving), "
                  "{} boarding, {} riding, {}/{} ground drivers moving, {} counterattacking, "
                  "{} searching detours, {} stuck over 10s",
                  team, std::ranges::count(m.goals, team, &Goal::owner), m.goals.size(), flag_count,
                  attacking, alive, near_flag, walking, infantry, waiting, walking_pending, detouring, walking_detour,
                  boarding, riding, moving, drivers, responding, searching, stalled);
    }
  }
}

// TU6 checks the first word of each 8-byte team entry in sub_82C2AB88.
// Map defaults can still say twelve even after starting the larger player
// manager. Never extend a guest array or advertise extra places to the AI
// beyond the manager's actual capacity.
void ExpandTeams(uint32_t players, int teams, int slots) {
  const uint32_t capacity = Word(players + 4);
  const uint32_t begin = Word(kPlaces), end = Word(kPlaces + 4);
  const bool valid = begin && end > begin && end - begin >= 8u * (teams + 1) && end - begin <= 8u * 5;
  static uint32_t last_level = 0, last_capacity = 0;
  if (last_level != g_match.level || last_capacity != capacity) {
    last_level = g_match.level;
    last_capacity = capacity;
    REXLOG_INFO("[Bots] {} requested slots, engine has {}, {} teams, map team limit {}",
                slots, capacity, teams, valid ? Word(begin + 8) : 0);
  }
  if (!valid || capacity < uint32_t(slots) || capacity > kMost) return;
  const uint32_t per_team = uint32_t((slots + teams - 1) / teams);
  for (int team = 1; team <= teams; ++team) {
    const uint32_t at = begin + 8 * uint32_t(team);
    const uint32_t limit = Word(at);
    if (limit && limit < per_team) Store(at, per_team);
  }
}

std::array<int, 5> Wanted(int teams, const std::array<int, 5>& people, int persons) {
  const auto& hosting = bfbc2::GameUiBridge()->hosting;
  if (!hosting.on.load() || hosting.difficulty.load() >= 0) return {};
  const int slots = std::min(hosting.players.load(), int(Word(g_match.players + 4)));
  std::array<int, 5> places{};
  for (int team = 1; team <= teams; ++team) places[team] = PlacesOf(team);
  return bfbc2::host::BotTargets(teams, slots, hosting.bots.load(), persons, people, places);
}

// The one that is missed least: who is dead, else who is farthest from all people.
Bot* WhoGoes(int team, bool dead) {
  Bot* best = nullptr;
  float most = -1;
  for (Bot& bot : g_bots) {
    if (bot.state == Bot::kGone || bot.state == Bot::kLeaving || bot.team != team) continue;
    if (dead && bot.state != Bot::kWaiting) continue;
    float far = bot.state == Bot::kWaiting ? 10000.f : bot.vehicle ? 0.f : 1000.f;
    if (bot.state == Bot::kAlive && !bot.vehicle) {
      for (const Someone& one : g_match.all) {
        if (one.person && one.soldier) far = std::min(far, Far(bot.at, one.at));
      }
    }
    if (far > most) most = far, best = &bot;
  }
  return best;
}

// UI and simulation run on different threads. Never pass guest pointers
// between them. Resolve both names again on the server before changing a squad.
std::mutex g_remove_lock;
std::atomic<bool> g_remove_pending{false};
std::string g_remove_name;

void RemoveMate() {
  std::string name;
  {
    std::lock_guard lock(g_remove_lock);
    name.swap(g_remove_name);
    g_remove_pending = false;
  }
  const auto profile = bfbc2::ReadSetting<std::string>("bfbc2.user_profile_name", "");
  const Someone *leader = nullptr, *target = nullptr;
  for (const auto& one : g_match.all) {
    const auto who = Text(one.player + kName);
    if (one.person && Leader(one.player) && (who.empty() || who == profile)) {
      if (leader) return;
      leader = &one;
    }
    if (who == name) {
      if (target) return;
      target = &one;
    }
  }
  if (!leader || !target || leader == target || leader->team != target->team) return;
  const auto id = Word(leader->player + kSquad);
  if (id >= kNoSquad || Word(target->player + kSquad) != id) return;
  Call(&sub_82C171B0, {target->player, kNoSquad});
  for (auto& bot : g_bots)
    if (bot.player == target->player) bot.excluded = id;
  REXLOG_INFO("[Squad] removed {} from squad {}", name, id);
}

void ArrangeSquads() {
  // Squad IDs are global. TU6 uses 24 for unassigned and tests all
  // players (including the opposing side) when electing the first leader.
  std::array<SquadGroup, kNoSquad> groups{};
  for (const auto& one : g_match.all) {
    const auto id = Word(one.player + kSquad);
    if (id >= kNoSquad) continue;
    const auto flags = Byte(one.player + kSquadFlags);
    groups[id].Add({one.player, one.team, one.person, (flags & 0x80) != 0, (flags & 0x10) != 0, one.joined_squad},
                   g_match.squads[id], g_now);
  }
  for (uint32_t id = 0; id < kNoSquad; ++id) {
    auto& group = groups[id];
    if (group.Elect(g_match.squads[id])) Call(&sub_82C11C88, {group.leader, 1, uint32_t(group.locked)});
  }
  g_match.squads = groups;
  // Leadership and order permissions change this step; bot placement can wait.
  if (g_now < g_match.squads_at) return;
  g_match.squads_at = g_now + 1;
  for (auto& bot : g_bots) {
    if (bot.state == Bot::kGone || bot.state == Bot::kLeaving) continue;
    const auto* self = PlayerOf(bot.player);
    if (!self || self->team < 1 || self->team > 2) continue;
    if (bot.squad_team != self->team) {
      bot.squad_team = self->team;
      bot.excluded = kNoSquad;
    }
    const auto current = Word(bot.player + kSquad);
    const bool assigned = current < kNoSquad && groups[current].team == self->team && groups[current].count <= 4;
    if (assigned && (groups[current].human || (Leader(bot.player) && groups[current].count > 1))) continue;
    uint32_t best = kNoSquad;
    // Move a follower from a bot-only squad when a human opens a squad.
    int score = assigned ? 7 : -1;
    for (uint32_t id = 0; id < kNoSquad; ++id) {
      const auto& group = groups[id];
      if (id == current || id == bot.excluded || group.count >= 4 || (group.count && group.team != self->team)) continue;
      if (group.locked) continue;
      const int value = (group.human ? 8 : 0) + group.count;
      if (value > score) best = id, score = value;
    }
    if (best == kNoSquad) continue;
    Call(&sub_82C171B0, {bot.player, best});
    if (current < kNoSquad && !--groups[current].count) groups[current] = {};
    groups[best].team = self->team;
    ++groups[best].count;
  }
}

void SquadOrders() {
  for (uint32_t id = 0; id < kNoSquad; ++id) {
    auto& order = g_match.orders[id];
    if (!order.goal) continue;
    const auto* issuer = PlayerOf(order.issuer);
    if (!issuer || issuer->team != order.team || Word(issuer->player + kSquad) != id || !Leader(issuer->player) ||
        (order.kind == SquadOrder::kFollow ? !issuer->ours : !issuer->person) ||
        !order.Active(g_match.goals, g_now)) order = {};
  }
  for (auto& one : g_match.all) {
    const auto id = Word(one.player + kSquad);
    if (id >= kNoSquad || !one.soldier || !one.team) continue;
    auto& order = g_match.orders[id];
    if (one.ours) {
      if (!Leader(one.player)) continue;
      auto bot = std::ranges::find(g_bots, one.player, &Bot::player);
      if (one.vehicle && one.seat && g_match.FlagBattle()) {
        const Ride* ride = RideOf(one.vehicle);
        if (ride && (ride->kind == Ride::kTank || ride->kind == Ride::kCar))
          bot = std::ranges::find(g_bots, ride->who[0], &Bot::player);
      }
      if (bot != g_bots.end() && bot->team == one.team && !bot->flag_ping && CurrentGoal(*bot))
        order = {SquadOrder::kFollow, one.player, bot->goal_entity, one.team, g_now + 4};
      continue;
    }
    if (!one.person) continue;
    // EiaOrder comes from the player's bound Communicate / spot action.
    // Edges belong to players, not to the squad or whoever leads it.
    const auto input = Word(one.player + kInput);
    const auto state = input ? Word(input + 0x140) : 0;
    const bool down = state && (Word(state + 0x6C) & (1u << 30));
    const bool pressed = down && !one.order_down;
    one.order_down = down;
    if (!pressed) continue;
    const Goal* goal = PingTarget(g_match.goals, one.at, Real(state + 0x78), Real(state + 0x7C), Leader(one.player));
    if (!goal) continue;
    const auto kind = goal->kind != Goal::kFlag ? SquadOrder::kStation :
                      goal->CaptureFor(one.team) ? SquadOrder::kCapture : SquadOrder::kDefend;
    order = {kind, one.player, goal->entity, one.team, g_now + 45};
    if (order.FlagPing())
      REXLOG_INFO("[Bots] team {} squad {}: player {} marked flag at {:.1f} {:.1f} {:.1f} to {}",
                  one.team, id, one.number, goal->at.x, goal->at.y, goal->at.z, goal->CaptureFor(one.team) ? "capture" : "defend");
  }
  for (auto& bot : g_bots) {
    if (bot.state == Bot::kGone || bot.state == Bot::kLeaving || bot.work_since) continue;
    const auto id = Word(bot.player + kSquad);
    uint32_t goal = 0;
    bool flag_ping = false;
    if (id < kNoSquad) {
      const auto& order = g_match.orders[id];
      if (order.goal && order.issuer != bot.player && order.team == int(Word(bot.player + kTeam))) {
        goal = order.goal;
        flag_ping = order.FlagPing();
      }
    }
    if (flag_ping || bot.state != Bot::kAlive) bot.retake = 0;
    if (!flag_ping && g_match.FlagBattle()) {
      // A human order wins. Otherwise a leader moving on must not take
      // the last two soldiers off the flag or drag late arrivals back.
      if (bot.retake) {
        const auto it = std::ranges::find(g_match.goals, bot.retake, &Goal::entity);
        if (it == g_match.goals.end() || !it->CaptureFor(bot.team) ||
            MoveOn(g_match.goals, *it, bot.team, bot.player)) bot.retake = 0;
        else goal = bot.retake;
      }
      for (const auto& flag : g_match.goals) {
        if (flag.entity == goal && MoveOn(g_match.goals, flag, bot.team, bot.player)) goal = 0;
        if (flag.entity == bot.goal_entity && flag.Capturing(bot.team, bot.player)) {
          goal = flag.entity;
          break;
        }
      }
    }
    if (goal != bot.ordered || flag_ping != bot.flag_ping) {
      bot.ordered = goal;
      bot.flag_ping = flag_ping;
      if (flag_ping && bot.errand != Bot::kNothing) EndErrand(bot);
      // A bot leader picking the same flag doesn't invalidate a route
      // already in flight. Nor does a follow order lapsing en route.
      if (bot.goal_entity && bot.goal_kind == Goal::kFlag &&
          (bot.goal_entity == goal || (!goal && CurrentGoal(bot) && !bot.defends))) continue;
      bot.goal_entity = 0;
      bot.goal_until = 0;
    }
  }
}

void Step(uint32_t players) {
  auto* bridge = bfbc2::GameUiBridge();
  const bool hosted = bridge && bridge->hosting.on.load() && bridge->hosting.difficulty.load() < 0;
  const bool wanted = hosted && bridge->hosting.bots.load(std::memory_order_relaxed) > 0;
  const bool some = std::ranges::any_of(g_bots, [](const Bot& b) { return b.state != Bot::kGone; });
  if (!hosted) g_remove_pending = false;
  if (!wanted && !some && g_walk.grid) ForgetWalking();
  const int map_index = hosted ? bridge->hosting.map : -1;
  const auto* map = map_index >= 0 && map_index < bridge->hosting.map_count &&
                    map_index < int(std::size(bridge->hosting.maps)) ? bridge->hosting.maps[map_index] : "";
  const bool wake = !std::strcmp(map, "BF1943_WAKE_ISLAND_S") || !std::strcmp(map, "bf1943_wake_island_s");
  const bool carrier = wake || !std::strcmp(map, "BF1943_IWO_JIMA_S") || !std::strcmp(map, "bf1943_iwo_jima_s");
  const bool expanded = hosted && bridge->hosting.players.load() > bfbc2::host::kStandardSlots;
  if (!some && !wanted && !g_remove_pending && !expanded) {
    if (hosted) bridge->hosting.roster_bots = 0;
    return;
  }
  g_match.carrier = carrier;
  g_match.rack_low = wake ? 224.f : 15.f;
  g_match.rack_high = wake ? 232.f : 23.f;
  if (!bridge || !Block() || !See(players)) return;

  // Whom the game took away itself.
  for (Bot& bot : g_bots) {
    if (bot.state != Bot::kGone && !PlayerOf(bot.player)) Forget(bot);
  }
  if (hosted && g_remove_pending) RemoveMate();
  if (hosted) {
    bridge->hosting.roster_people = int(std::ranges::count(g_match.all, true, &Someone::person));
    bridge->hosting.roster_bots = int(std::ranges::count(g_match.all, true, &Someone::ours));
    bridge->hosting.engine_slots = int(Word(players + 4));
  }
  if (expanded) ExpandTeams(players, TeamsInPlay(), bridge->hosting.players.load());
  if (!some && !wanted) return;
  // Game defaults vary by map. Treat them as live unless explicitly off.
  g_match.protect_team = bridge->hosting.friendly_fire.load() != int(bfbc2::host::Rule::kOff);
  g_match.destruction = bridge->host_destruction.load() != int(bfbc2::host::Rule::kOff);
  FindGoals();
  const int teams = TeamsInPlay();
  if (hosted && teams == 2) {
    ArrangeSquads();
    SquadOrders();
  }
  if (g_now >= g_match.bounds_at) {
    g_match.bounds_at = g_now + 10;
    Bounds(g_match.low, g_match.high);
  }

  std::array<int, 5> people{}, bots{};
  int persons = 0;
  for (const Someone& one : g_match.all) {
    if (!one.person) continue;
    ++persons;
    if (one.team >= 1 && one.team <= 4) ++people[size_t(one.team)];
  }
  if (persons < g_people) g_next_new = std::max(g_next_new, g_now + Random(4, 11));  // somebody else finds the free place
  g_people = persons;
  for (const Bot& bot : g_bots) {
    if (bot.state != Bot::kGone && bot.state != Bot::kLeaving) ++bots[size_t(bot.team)];
  }
  const std::array<int, 5> want = Wanted(teams, people, persons);
  int all_bots = 0, all_wanted = 0;
  for (size_t t = 1; t < 5; ++t) all_bots += bots[t], all_wanted += want[t];

  // A dedicated host can run bot-only rounds between human visits.
  if (wanted) KeepWalking();
  if (wanted) KeepLadders();
  if (wanted) KeepApproaches();
  if (wanted) KeepDetours();

  // Too many: at once when the whole match is too full, else first who is dead anyway.
  static double g_too_many = 0;
  bool too_many = false;
  for (int team = 1; team <= 4; ++team) {
    const size_t t = size_t(team);
    if (bots[t] <= want[t]) continue;
    too_many = true;
    if (!g_too_many) g_too_many = g_now;
    Bot* goes = WhoGoes(team, true);
    if (!goes && (all_bots > all_wanted || g_now - g_too_many > 8)) goes = WhoGoes(team, false);
    if (!goes) continue;
    REXLOG_INFO("[Bots] {} makes room", g_who[size_t(IndexOf(*goes))].name);
    g_who[size_t(IndexOf(*goes))] = {};  // who comes for him later is somebody else
    g_next_new = std::max(g_next_new, g_now + 3.0);  // never one out and one in at once
    Leave(*goes);
    --bots[t];
    --all_bots;
  }
  if (!too_many) g_too_many = 0;

  if (!too_many && g_now >= g_next_new) {
    // The side that lacks most first
    int team = 0;
    for (int t = 1; t <= teams; ++t) {
      const uint32_t list = g_match.spawns + 0x10 + 16 * uint32_t(t);
      if (bots[size_t(t)] >= want[size_t(t)] || !Word(list + 4) || Word(list + 8) <= Word(list + 4)) continue;
      if (!team || want[size_t(t)] - bots[size_t(t)] > want[size_t(team)] - bots[size_t(team)]) team = t;
    }
    const auto free = std::ranges::find(g_bots, Bot::kGone, &Bot::state);
    if (team && free != g_bots.end() &&
        int(g_match.all.size()) < std::min(int(Word(players + 4)), bridge->hosting.players.load())) {
      const bool made = Create(*free, team);
      // At the start they are there soon; later they come one by one, as people do.
      g_next_new = g_now + (!made ? 5.f : g_now - g_match.began < 40 ? 0.35f : Random(1.5f, 6));
    }
  }

  for (Bot& bot : g_bots) {
    if (bot.state == Bot::kGone) continue;
    if (bot.state == Bot::kLeaving) {
      if (g_now >= bot.next) Remove(bot);
      continue;
    }
    const Someone* self = PlayerOf(bot.player);
    if (!self) continue;  // new in this step
    KeepRank(bot);
    // The match may have put it on another side.
    if (self->team >= 1 && self->team <= 4) bot.team = self->team;
    if (self->soldier) {
      if (bot.state != Bot::kAlive) {
        bot.state = Bot::kAlive;
        bot.tries = 0;
        bot.at = self->at;
        const uint32_t at = Matrix(self->soldier);
        bot.yaw = -std::atan2(Real(at + 0x20), Real(at + 0x28));
        if (!std::isfinite(bot.yaw)) bot.yaw = 0;
        bot.pitch = 0;
        bot.enemy = bot.target = bot.vehicle = 0;
        bot.goal_until = 0;
        bot.was_at = bot.fired = bot.work_since = 0;
        bot.recovery = {};
        bot.travel = {};
        bot.redeploy_from.reset();
        bot.roof = {};
        bot.fall = 0;
        bot.fall_from = bot.at.y;
        bot.fall_at = g_now;
        bot.chute_until = bot.chute_again = 0;
        bot.trail = {};
        bot.dead_ends = {};
        bot.escape_until = bot.probe_at = bot.jump_again = 0;
        bot.jump = false;
        bot.vault = {};
        bot.parapet = {};
        bot.tool = -1;
        bot.charge = Bot::kNoCharge;
        bot.errand = Bot::kNothing;
        bot.grenade_until = bot.fire_until = 0;
        bot.grenade = g_now + Random(3, 15);
        bot.second_again = bot.second == Tool::kDefibrillator || bot.fifth == Tool::kDefibrillator ? g_now : g_now + Random(2, 6);
        bot.errand_look = 0;
        bot.revive_again = g_now;
        bot.fifth_again = g_now + Random(5, 20);
        bot.climb = {};
        bot.fence = {};
        bot.fence_again = 0;
        bot.ladder_retry = bot.ladder_probe = bot.edge_until = 0;
        bot.goal_entity = 0;
        bot.ride_check = 0;
        bot.no_ride = g_now;
        static int said = 0;
        if (said++ < 8) REXLOG_INFO("[Bots] number {} of team {} is in the match at {:.0f} {:.0f} {:.0f}", self->number, bot.team, bot.at.x, bot.at.y, bot.at.z);
      }
      if (self->vehicle) Sit(bot, *self);
      else Live(bot, *self);
      continue;
    }
    if (bot.state == Bot::kAlive) {
      bot.state = Bot::kWaiting;
      bot.retake = bot.next_flag = 0;
      bot.soldier = bot.vehicle = 0;
      bot.errand = Bot::kNothing;
      bot.charge = Bot::kNoCharge;
      bot.tool = -1;
      bot.next = g_now + Random(5, 10);
      nav_cancel_path(IndexOf(bot));
      nav_cancel_path(IndexOf(bot) + 64);
      NewWay(bot);
    }
    Push(bot, {});
    // Until then somebody may have brought it back.
    if (g_now < bot.next) continue;
    ++bot.tries;
    const bool kit = ChooseKit(bot);
    const bool in = kit && Spawn(bot);
    bot.next = g_now + (in ? 2.0 : Random(1.0f, 2.0f));
    if (!in && bot.tries % 15 == 0) REXLOG_INFO("[Bots] number {} of team {} does not get in ({} tries, {})", self->number, bot.team, bot.tries, kit ? "no spawn point takes it" : "no kit");
  }
}

}  // namespace

namespace bfbc2 {
void SaveBotNavigation() { FlushWalking(); }
// The connection has been accepted. TU6 allocates its player immediately,
// before the next Step can see the newcomer. Bots use sub_82C2E048 directly.
void MakeRoomForPlayer(PPCContext& ctx, uint8_t* base) {
  const uint32_t players = ctx.r3.u32;
  if (!players || players != g_match.players || Word(g_match.context + 0x2C) != players) return;
  const uint32_t begin = Word(players + 0x58), end = Word(players + 0x5C);
  const uint32_t limit = std::min(Word(players + 4), uint32_t(GameUiBridge()->hosting.players.load()));
  if (!limit || !begin || end <= begin || end - begin > 4 * kMost || (end - begin) / 4 < limit) return;
  Bot* replace = nullptr;
  for (uint32_t at = begin; at < end; at += 4) {
    const uint32_t player = Word(at);
    if (!player) continue;
    const auto it = std::ranges::find(g_bots, player, &Bot::player);
    if (it == g_bots.end() || it->state == Bot::kGone) continue;
    if (!replace || it->state == Bot::kWaiting || (replace->vehicle && !it->vehicle)) replace = &*it;
    if (it->state == Bot::kLeaving) { replace = &*it; break; }
  }
  if (!replace) return;
  PPCContext own = ctx;
  const auto old_ctx = g_ctx;
  const auto old_stack = g_stack;
  const auto old_base = g_base;
  g_ctx = &own;
  g_stack = (ctx.r1.u32 - 512) & ~15u;
  g_base = base;
  REXLOG_INFO("[Bots] {} gives a slot to a joining player", g_who[size_t(IndexOf(*replace))].name);
  Remove(*replace);
  g_next_new = g_now + 3;
  g_ctx = old_ctx;
  g_stack = old_stack;
  g_base = old_base;
}
bool IsBotPlayer(uint32_t player) { return Ours(player); }
void RemoveHostedMate(const std::string& target) {
  std::lock_guard lock(g_remove_lock);
  g_remove_name = target;
  g_remove_pending = true;
}
}  // namespace bfbc2

// ---- What the host tells his server (UiBridge::Orders)

namespace {
struct Door {
  uint32_t session = 0;
  std::set<std::string> kept_out;       // by name, for as long as this server runs
  std::string host;                     // of a server in the background, who plays on it like anybody
  std::set<std::string> inside;         // who was there when it was locked
  double again = 0;
} g_door;

bool SendAway(const Someone& one) {
  const uint32_t connection = Call(&sub_82C3C510, {0, one.number});
  return connection && (Call(&sub_82BFCB20, {connection}) & 0xFF);
}

// As when he joins a friend on the other side (sub_82C2E850): out of his side and squad, into the new one, and a soldier
// of the old side dies. Without room he stays where he was.
bool OtherSide(const Someone& one) {
  const uint32_t side = Word(one.player + kTeam), squad = Word(one.player + kSquad);
  if (side != 1 && side != 2) return false;
  Call(&sub_82C11860, {one.player, 0});
  Call(&sub_82C171B0, {one.player, kNoSquad});
  if (!(Call(&sub_82C2AB88, {one.player, 3 - side, 1, 1}) & 0xFF)) {
    Call(&sub_82C11860, {one.player, side});
    Call(&sub_82C171B0, {one.player, squad});
    return false;
  }
  if (one.body) Call(&sub_82CB2590, {one.body});
  return true;
}

void Orders(uint32_t players) {
  auto* bridge = bfbc2::GameUiBridge();
  if (!bridge) return;
  auto& hosting = bridge->hosting;
  if (!hosting.on.load(std::memory_order_relaxed)) {
    if (bridge->orders.waiting.load(std::memory_order_relaxed)) {
      while (bridge->orders.busy.test_and_set(std::memory_order_acquire)) {}
      bridge->orders.count = 0;
      bridge->orders.waiting = false;
      bridge->orders.busy.clear(std::memory_order_release);
    }
    return;
  }
  if (const uint32_t session = hosting.session.load(std::memory_order_relaxed); session != g_door.session) {
    g_door = {};
    g_door.session = session;
  }
  // The next map's weapons are made while this one is played; a change that waited for them comes once they are there.
  static int round = -1;
  static double round_at = 0, look_at = 0;
  if (const int now_round = hosting.round.load() + int(g_door.session << 16); round != now_round) {
    round = now_round;
    round_at = g_now;
    look_at = 0;
  }
  if (g_now >= look_at || g_now < round_at) {
    look_at = g_now + .5;
    if (bfbc2::MapChangeReady(g_now - round_at > 45) && Block()) {
      Call(&sub_82C4C3D8, {String(""), 0, 1});
      return;
    }
  }
  const bool guards = (hosting.locked.load() || !g_door.kept_out.empty()) && g_now >= g_door.again;
  if (!bridge->orders.waiting.load(std::memory_order_relaxed) && !guards) return;
  if (!Block() || !See(players)) return;
  // The host himself stays. A server in the background has nobody of its own name, and is told his.
  const std::string host = bfbc2::ReadSetting<bool>("bfbc2.server", false) ? std::string()
                                                                          : bfbc2::ReadSetting<std::string>("bfbc2.user_profile_name", "");
  const auto is_host = [&](const std::string& name) { return name.empty() || name == host || name == g_door.host; };

  std::vector<std::string> lines;
  while (bridge->orders.busy.test_and_set(std::memory_order_acquire)) {}
  for (int i = 0; i < bridge->orders.count; ++i) lines.emplace_back(bridge->orders.line[i]);
  bridge->orders.count = 0;
  bridge->orders.waiting = false;
  bridge->orders.busy.clear(std::memory_order_release);

  bool level = false;
  for (const std::string& line : lines) {
    const size_t space = line.find(' ');
    const std::string what = line.substr(0, space), about = space == std::string::npos ? std::string() : line.substr(space + 1);
    const int number = std::atoi(about.c_str());
    bool done = false;
    if (what == "next" || what == "restart" || what == "map") {
      const int count = hosting.map_count;
      if (count < 1 || level) continue;
      // bfbc2_server.cpp takes it when the level is asked for.
      hosting.wanted = what == "next" ? -1 : what == "restart" ? hosting.map : std::clamp(number, 0, count - 1);
      level = done = true;
    } else if (what == "bots") {
      hosting.bots = std::clamp(number, 0, bfbc2::host::kMaxFill);
      done = true;
    } else if (what == "tickets") {
      hosting.tickets = std::clamp(number, 10, 1000);  // of the next round (SetTickets)
      done = true;
    } else if (what == "host") {
      g_door.host = about;
      done = true;
    } else if (what == "skill") {
      hosting.bot_skill = std::clamp(number, 0, 3);
      done = true;
    } else if (what == "lock") {
      hosting.locked = number != 0;
      g_door.inside.clear();
      if (number) {
        for (const Someone& one : g_match.all) {
          if (one.person) g_door.inside.insert(Text(one.player + kName));
        }
      }
      done = true;
    } else {
      const Someone* found = nullptr;
      bool two = false;
      for (const Someone& one : g_match.all) {
        if (Text(one.player + kName) != about) continue;
        two = found != nullptr;
        found = &one;
      }
      if (found && !two) {
        if (what == "respawn") {
          if (found->body) Call(&sub_82CB2590, {found->body}), done = true;
        } else if (what == "team") {
          done = found->person && hosting.difficulty.load() < 0 && TeamsInPlay() == 2 && OtherSide(*found);
        } else if ((what == "kick" || what == "keepout") && !is_host(about)) {
          if (found->ours) {
            // Another one takes his place, as many as are set.
            for (Bot& bot : g_bots) {
              if (bot.state != Bot::kGone && bot.player == found->player) Leave(bot), done = true;
            }
          } else {
            if (what == "keepout") g_door.kept_out.insert(about);
            done = SendAway(*found);
          }
        }
      }
    }
    REXLOG_INFO("[Server] the host: {}{}", line, done ? "" : " (not possible)");
    if (!See(players)) return;  // somebody can have left
  }

  if (guards) {
    g_door.again = g_now + 1;
    for (const Someone& one : g_match.all) {
      if (!one.person) continue;
      const std::string name = Text(one.player + kName);
      if (is_host(name)) continue;
      const bool out = g_door.kept_out.contains(name);
      if (!out && !(hosting.locked.load() && !g_door.inside.contains(name))) continue;
      if (SendAway(one)) REXLOG_INFO("[Server] {} is sent away again: {}", name, out ? "kept out by the host" : "the server is locked");
      break;  // the list of them has changed
    }
  }
  if (level) Call(&sub_82C4C3D8, {String(""), 0, 1});
}
}  // namespace

// The server's players, once a step: (players), f1 its time.
REX_HOOK_RAW(sub_82CAE5D0) {
  const auto* bridge = bfbc2::GameUiBridge();
  if (bridge && bridge->hosting.on.load() && bridge->hosting.infantry_only.load()) {
    ctx.r3.u64 = 0;
    return;
  }
  __imp__sub_82CAE5D0(ctx, base);
}

REX_HOOK_RAW(sub_82C33A18) {
  const uint32_t players = ctx.r3.u32;
  const float dt = float(ctx.f1.f64);
  __imp__sub_82C33A18(ctx, base);
  if (dt > 0 && dt < 0.5f) {
    g_dt = std::min(dt, 0.1f);
    g_now += dt;
  }
  const unsigned rounding = _mm_getcsr();
  PPCContext own = ctx;
  g_ctx = &own;
  g_base = base;
  g_stack = (ctx.r1.u32 - 512) & ~15u;
  PPCContext prog = own;
  bfbc2::progression::Frame(players, g_dt, &prog, base, g_stack);
  Orders(players);
  Step(players);
  g_ctx = nullptr;
  _mm_setcsr(rounding);
}

// A soldier gets its player (soldier, player). A person's body waits for his connection's steps; ours have none.
REX_HOOK_RAW(sub_82CC2AC0) {
  const uint32_t soldier = ctx.r3.u32, player = ctx.r4.u32;
  __imp__sub_82CC2AC0(ctx, base);
  if (!Ours(player)) {
    // What his choice of more ammunition came to: his first weapon's magazines (the factor at +120 of what fires, the
    // bullets in it at +124 and beside it at +128).
    static int said = 0;
    const auto* bridge = bfbc2::GameUiBridge();
    if (player && said < 20 && bridge && bridge->hosting.on.load(std::memory_order_relaxed)) {
      const uint32_t begin = Word(soldier + 692), end = Word(soldier + 696);
      const uint32_t weapon = begin && end > begin ? Word(begin) : 0, fires = weapon ? Word(weapon + 16) : 0;
      if (fires) {
        ++said;
        REXLOG_INFO("[Armory] the player's first weapon: {} bullets and {} more, {:.2f} times the magazines",
                    int32_t(Word(fires + 124)), int32_t(Word(fires + 128)), std::bit_cast<float>(Word(fires + 120)));
      }
    }
    return;
  }
  if (const uint32_t body = Word(soldier + 0x120)) StoreByte(body + 0xDE, 0);
}
// A thing comes into a world, and leaves it.
REX_HOOK_RAW(sub_831FC1C8) {
  NoteInteraction(ctx.r3.u32, ctx.r4.u32, ctx.r8.u32, true);
  __imp__sub_831FC1C8(ctx, base);
}
REX_HOOK_RAW(sub_831F7150) {
  NoteInteraction(ctx.r3.u32, ctx.r4.u32, ctx.r8.u32, false);
  __imp__sub_831F7150(ctx, base);
}
// Whether a soldier takes his input with those steps only: (soldier).
REX_HOOK_RAW(sub_82CAD530) {
  if (Ours(Word(ctx.r3.u32 + 0x220))) {
    ctx.r3.u64 = 0;
    return;
  }
  __imp__sub_82CAD530(ctx, base);
}

// A side for a player: (player, side, .., ..), whether he has got it. Ours have theirs from the start: their kits and
// their places to spawn are that side's.
REX_HOOK_RAW(sub_82C2AB88) {
  if (Ours(ctx.r3.u32)) {
    ctx.r3.u64 = 1;
    return;
  }
  __imp__sub_82C2AB88(ctx, base);
}

// What is sent to a player's connection (its first argument) by three functions that do not ask whether he has one.
REX_HOOK_RAW(sub_82BF26A0) {
  if (ctx.r3.u32) __imp__sub_82BF26A0(ctx, base);
}
REX_HOOK_RAW(sub_82BF1A68) {
  if (ctx.r3.u32) __imp__sub_82BF1A68(ctx, base);
}
REX_HOOK_RAW(sub_82BDF4D8) {
  if (ctx.r3.u32) __imp__sub_82BDF4D8(ctx, base);
}
