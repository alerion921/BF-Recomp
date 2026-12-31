// Compiled into Game and GameDlc. Keyboard and mouse in vehicles, written into the game's own input concepts.
//
// Once a tick the local player's input update maps the pad to the seat's input concepts with the mapper's
// virtual sub_82CCC088(mapper r3, state r4) (Title Update 6; sub_82CCBBE0 in Multiplayer Update 3, 0x4A8 lower).
// Its first loop asks the seat's mapping which of the 32 concepts (EntryInputActionEnum, below) are analog; its
// second asks, for each concept, the pad inputs that feed it in this seat (the mapper's virtual +0x10, a list of
// InputNodeTypes: a stick, a trigger, a button) and reads them: an analog value is a float at state+8+4c (concepts
// 0 to 7), a digital one a bit of the big-endian u64 at state+0x68 (bits 0 to 7 there are the analog flags).
// BF1943 Reborn found the same function in 1943 (sub_822BDB90, docs/native-input.md): what is written right after
// it is the tick's input exactly as the game would have mapped it, and what the server gets.
//
// Bfbc2InputNode, at the two places the second loop has a concept's input (r3, the concept r26), keeps the
// seat's layout. Bfbc2VehicleInput, at the loop's end (mapper r27, state r28), writes the keyboard and mouse in
// any seat that is not on foot (on foot the controls stay as they are: the keys as a pad, the mouse through the
// soldier's aim, bfbc2_mouse_look.cpp):
//   - by the concept and the pad input this seat reads it from: W and S throttle and brake/reverse a land
//     vehicle and climb and descend a helicopter (its throttle is a stick), A and D steer and yaw;
//   - turrets and mounted guns turn by as many degrees as the mouse says, as the soldier's aim does, as fast as the
//     vehicle can (Turret below). Flight retains the spring stick response.
//   - the buttons from the Vehicle keys (bfbc2_vkey_*, F1 > Controls), each written where the seat has it;
//   - 1 to 5 are the seats, as the HUD lists them. The game has no "seat N" action: Change seat is pressed until
//     the player sits there (ReadSeat), and which free seat comes next is its own.
// Gunners and passengers have the soldier's layout (DefaultSoldierInput), whether they fire a mounted gun or their
// own weapon, so which of the two it is comes from the player himself (ReadSeat): a mounted gun turns with the mouse
// as the driver's turret does, and in a seat where the soldier aims his own weapon the keys and mouse stay as on foot,
// but for the seat keys.
// Where the soldier's layout is there and nothing aims (a place in the story where he can only look about), the mouse
// is written as its right stick and the keys stay the pad's.
//
// On foot (bfbc2.bfbc2_native_keys) the keys of the PC layout (the keybind_* rows, F1 > Controls) are written the
// same way: each concept gets the keys of the pad input the game's on-foot layout reads it from (Space jumps
// because the layout jumps on the pad's A), so the bindings and the HUD's key prompts stay one; the movement keys
// give exactly +1 or -1 (no stick curve or dead zone), the wheel's notches press their action for a tick. Where the
// pad has one button for several actions (Back: spot, scoreboard, special equipment; Y: the two weapons in turn) each
// has a key of its own (bfbc2_fkey_*). A number is the weapon that comes to the hands, whatever is in them
// (ChooseWeapon below).
//
// While the player is in the world with these (alive on foot, the soldier's aim running, or in a vehicle seat),
// the keyboard and mouse stop feeding the SDK's pad (IInputSystem::SetKeyboardPadFeed, our SDK patch
// rexglue-v015-keyboard-pad-feed.patch), so a key presses only its own actions; a controller's pad stays and adds
// to them (the stronger value, any press). Out of the world (dead, the spawn and loading screens, the main menu:
// no mapping for a quarter of a second) and while the game's own pause menu is open (its key pressed, until it is
// pressed again, a movement key is held or fire is pressed), the keyboard is the pad again, as before.
#include "bfbc2_recomp_init.h"

#include <algorithm>
#include <atomic>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <rex/hid/input_system.h>
#include <rex/logging/log_category.h>
#include <rex/input_keys.h>
#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_runtime.h>
#include <rex/ppc/recompiled_code.h>

#include "bfbc2_aim_motion.h"
#include "bfbc2_game_ui.h"
#include "bfbc2_keybinds.h"
#include "bfbc2_settings_access.h"
#include "bfbc2_ui_bridge.h"

namespace {
using Clock = std::chrono::steady_clock;
namespace keybinds = bfbc2::keybinds;

// EntryInputActionEnum (Title Update 6's reflection, the names' records 0x18 apart from 0x83D501F0).
enum Concept : uint32_t {
  kThrottle = 0, kStrafe = 1, kBrake = 2, kHandBrake = 3, kYaw = 4, kPitch = 5, kRoll = 6, kFire = 7,
  kCountermeasure = 8, kAltFire = 9, kZoom = 11, kJump = 12, kChangeVehicle = 13, kChangeEntry = 14, kChangePose = 15, kReload = 18,
  kToggleCamera = 19, kSprint = 20, kIngameMenu = 21, kScoreboard = 22, kSwitchWeapon = 23,
  kLauncher = 24, kStaticGadget = 25, kGadget1 = 26, kGadget2 = 27, kMelee = 28, kGrenade = 29,
  kOrder = 30, kSnapView = 31,
};
constexpr uint32_t kConcepts = 32;
// InputNodeType (from 0x83D50508): 0 Start ... 16 LeftThumbX, 17 LeftThumbY, 20 RightThumbX, 21 RightThumbY,
// their Squared and Normalized forms and halves, 46 Undefined.
constexpr uint8_t kUndefined = 46;
enum Family { kOther, kLeftX, kLeftY, kRightX, kRightY };
struct Node {
  Family family = kOther;
  int half = 0;  // a stick's half: +1 right or up, -1 left or down, 0 the whole axis
};
Node NodeOf(uint8_t n) {
  switch (n) {
    case 16: case 18: return {kLeftX, 0};
    case 17: case 19: return {kLeftY, 0};
    case 20: case 22: case 24: return {kRightX, 0};
    case 21: case 23: case 25: return {kRightY, 0};
    case 26: case 30: return {kLeftX, -1};
    case 27: case 31: return {kLeftX, +1};
    case 28: case 32: return {kLeftY, +1};
    case 29: case 33: return {kLeftY, -1};
    case 34: case 38: case 42: return {kRightX, -1};
    case 35: case 39: case 43: return {kRightX, +1};
    case 36: case 40: case 44: return {kRightY, +1};
    case 37: case 41: case 45: return {kRightY, -1};
    default: return {};
  }
}

// The vehicle actions, in keybinds::kVehicleActions' order.
enum Action : size_t {
  aForward, aBack, aLeft, aRight, aHandBrake, aClimb, aDescend, aYawLeft, aYawRight, aUavUp, aUavDown,
  aFire, aSecondary, aZoom, aAltFire, aCountermeasure, aReload, aSwitchWeapon, aExit,
  aSeat1, aSeat2, aSeat3, aSeat4, aSeat5, aNextSeat, aCamera, aLookBack, aSpot, aScoreboard, aMenu, aActionCount,
};
static_assert(aActionCount == keybinds::kVehicleActions.size());

enum Role { kUnknown, kOnFoot, kDriver, kPassenger, kGunner };

struct PersonalControls {
  uint32_t soldier = 0;
  bool aim_down = false, aiming = false, confirmed = false;
  uint32_t started = 0;
  int slot = -1;
  bool crouch_requested = false, crouch_key = false, crouch_target = false, cancel_sprint = false;

  bool Aim(bool down, bool cancel, uint32_t updates) {
    const bool pressed = down && !aim_down;
    aim_down = down;
    if (bfbc2::ReadSetting<bool>("bfbc2.bfbc2_hold_to_aim", true)) {
      aiming = false;
      return down;
    }
    const int current = bfbc2::g_weapon_slot.load(std::memory_order_relaxed);
    if (cancel || (aiming && current != slot)) aiming = false;
    if (pressed && !cancel) {
      aiming = !aiming;
      confirmed = false;
      started = updates;
      slot = current;
    }
    if (!aiming) return false;

    // The trigger also operates explosives. Only extend a tap during sight
    // acquisition for the two firearm slots. Other slots must actually zoom.
    if (updates != started && bfbc2::ReadSetting<bool>("bfbc2.zoomed", false)) {
      confirmed = true;
    } else if (confirmed || (!down && (slot < 0 || slot > 1 || updates - started >= 4))) {
      aiming = false;
    }
    return aiming;
  }

  // ChangePose is a rising-edge toggle. A pulse must last one mapping tick,
  // then stay up for a tick so the next pulse can fire wentDown again.
  // The soldier also ignores the next ChangePose until the crouch or stand
  // transition finishes. A tap releases inside that window, the stand pulse
  // is dropped, and the soldier stays crouched until the next press.
  bool pulse_release = false;
  Clock::time_point pose_busy{};

  bool Pose(bool down, bool stand, Clock::time_point now) {
    const bool pressed = down && !crouch_key;
    crouch_key = down;
    const bool hold = bfbc2::ReadSetting<bool>("bfbc2.bfbc2_hold_to_crouch", true);
    const bool target = !stand && (hold ? down : pressed != crouch_target);
    if (target != crouch_target || stand) crouch_target = target;
    if (stand) {
      crouch_requested = false;
      pulse_release = false;
      pose_busy = {};
      return false;
    }

    if (pulse_release) {
      pulse_release = false;
      return false;
    }
    if (crouch_target == crouch_requested) return false;
    if (now < pose_busy) return false;
    crouch_requested = crouch_target;
    pulse_release = true;
    pose_busy = now + std::chrono::milliseconds(400);
    return true;
  }
};

// A part of a vehicle that an input turns (ChildRotationBodyData), and how the game turns it. In each step of
// sub_832CD500 its momentum first loses a share (kept, or kept_less when the input asks for less than there is, or for
// the other way), then the input's force adds to it (sub_82C68E60). A stick held over needs half a second to bring a
// turret to its speed, and it runs on after. The mouse does not want that: Turn asks for the force that gives the speed
// that the mouse has now, as far as the vehicle has it, and remembers what is still to turn.
struct Turret {
  double force = 0;  // of the whole input
  double kept = 0, kept_less = 0, limit = 0, inertia = 0, mass = 0;
  bool linear = true;  // else the input counts squared
  bool known = false;
};
struct Turning {
  double momentum = 0, left = 0;  // left: radians the mouse has asked for and the turret has not turned yet
};

// The input (-1 to 1, at most most) with which the turret follows the mouse by angle radians in a step of dt seconds.
double Turn(const Turret& t, Turning& now, double angle, double most, double dt) {
  const double strongest = t.linear ? most : most * most, step = t.force * dt;
  if (angle * now.left < 0) now.left = 0;  // the other way at once
  now.left += angle;
  const double top = std::min(t.limit, step * strongest / (1 - t.kept)) / t.inertia;
  now.left = std::clamp(now.left, -0.2 * top, 0.2 * top);
  if (angle == 0 && std::abs(now.left) < 2e-5 && std::abs(now.momentum) * dt < 2e-5 * t.inertia) {
    now = {};
    return 0;
  }
  const double wanted = now.left * t.inertia / dt, m = now.momentum;
  const auto stronger = [&](double u) { return u * m > 0 && t.force * std::abs(u) >= std::abs(m); };
  const auto ask = [&](double kept) { return std::clamp((wanted - 1.5 * kept * m) / step, -strongest, strongest); };
  double u = ask(t.kept), kept = t.kept;
  if (m != 0 && !stronger(u)) {
    kept = t.kept_less;
    u = ask(kept);
    if (stronger(u)) u = std::copysign(0.999 * std::abs(m) / t.force, m);
  }
  now.momentum = std::clamp(kept * m + step * u, -t.limit, t.limit);
  now.left -= dt * 0.5 * (kept * m + now.momentum) / t.inertia;
  return t.linear ? u : std::copysign(std::sqrt(std::abs(u)), u);
}

// The answer of a pad's stick in this seat (InputCurveData): half way over is an eighth of the way in one of them. Every
// machine that moves the vehicle puts it on the input it gets (sub_82CD9678), so the mouse is written as the place of a
// stick with which the wanted value comes out.
struct Curve {
  std::vector<uint32_t> inputs;
  std::vector<std::array<float, 2>> points;
  bool square = false;  // the inputs' length together, else the largest

  double Before(double value) const {
    for (size_t i = 0; i + 1 < points.size(); ++i) {
      const auto [x, y] = points[i];
      const auto [x2, y2] = points[i + 1];
      if (value <= y2 && y2 > y) return std::clamp(x + (value - y) * (x2 - x) / (y2 - y), 0.0, 1.0);
    }
    return value;
  }
};

// What the game's own functions tell of the player's seat (below): his entry in the vehicle, its curves, what turns with
// each input, and which part of an input is left while he looks through a sight (sub_82DB5078).
struct SeatWorks {
  std::mutex lock;
  uint32_t entry = 0, data = 0;
  bool curves_known = false;
  std::vector<Curve> curves;
  std::array<Turret, 8> turrets{};
  std::array<double, 8> share{};
};
SeatWorks g_works;
std::atomic<uint32_t> g_entry{0};
[[maybe_unused]] std::atomic<uint32_t> g_switcher{0}, g_switcher_seen{0};
std::atomic<bool> g_may_switch{false};

// The steps a second that a match of one's own asks for, 0 the game's 30. Only the multiplayer module has the bridge.
int StepRate() {
#ifdef BFBC2_TU6_EFFECTS
  if (const auto* bridge = bfbc2::GameUiBridge()) return bridge->tick_rate.load(std::memory_order_relaxed);
#endif
  return 0;
}

struct State {
  PersonalControls personal;
  // Each concept's pad inputs in this seat (InputNodeType, kUndefined-free; at most 4 kept) and the one its
  // direction is taken from (a stick's first, else the first; kUndefined: none; 255: a list this cannot read).
  std::array<std::array<uint8_t, 4>, kConcepts> nodes{};
  std::array<uint8_t, kConcepts> node_count{};
  std::array<uint8_t, kConcepts> node{};
  std::array<uint32_t, kConcepts> raw{};  // the mapping's entry for each concept (kUndefined: not asked this tick)
  bool node_reset = false;
  std::array<std::string, aActionCount> text{};
  std::array<std::vector<rex::InputSource>, aActionCount> sources{};
  std::array<bool, aActionCount> was_held{};
  double stick_x = 0, stick_y = 0;
  uint32_t aim_vehicle = 0;
  int aim_seat = -1;
  double quiet_x = 0, quiet_y = 0;
  Turning turn_x, turn_y;
  Clock::time_point last{};
  uint32_t aim_updates = 0;
  Clock::time_point aim_seen{};
  // A seat may stop producing vehicle input before the soldier aim hook runs.
  Clock::time_point last_layout{};
  bool in_seat = false, awaiting_aim = false;
  unsigned exit_logs = 0;
  // Seat keys: the seat wanted, Change seat presses so far, ticks to wait for the seat to change.
  int seek = -1, seek_from = -1, presses = 0, wait = 0;
  bool pulse = false;
  // On foot: the keybind_* rows' keys, by their text, and whether each was held last tick.
  std::array<std::string, 16> pad_text{};
  std::array<std::vector<rex::InputSource>, 16> pad_sources{};
  // The actions on foot with a key of their own, in kFootRows' order.
  std::array<std::string, 7> foot_text{};
  std::array<std::vector<rex::InputSource>, 7> foot_sources{};
  // The weapon asked for by its key: 0 or 1, -1 none; the one that was there at the last press of Switch weapon.
  int weapon = -1, weapon_from = -1, weapon_presses = 0;
  bool weapon_pressed = false, primary_was = false, sidearm_was = false;
  Clock::time_point weapon_at{};
  // The place in the hands that a number asks for (Place), -1 none, and the numbers held in the last tick.
  int ask = -1;
  bool ask_pressed = false;
  unsigned ask_presses = 0, ask_was = 0;
  Clock::time_point ask_at{};
  // Give consecutive wheel detents separate rising edges.
  int wheel_up = 0, wheel_down = 0;
  int pending_wheel = 0;
  // The keyboard feeds the pad (SDK) unless the player is in the world; the game's pause menu has it back.
  std::atomic<bool> feed{true};
  bool menu = false, menu_key_was = false;
  Clock::time_point menu_release{};  // the pad keeps the keyboard until then (the menu's own close)
  double move_held = 0;
  std::atomic<int64_t> last_native{0};  // steady clock ticks of the last tick written natively
};
State g;

void ResetNodes() {
  g.node.fill(kUndefined);
  g.node_count.fill(0);
  g.raw.fill(kUndefined);
  g.node_reset = true;
}

// The keys in a binding's text ("W,Up", "LMB", "Shift+F"). The keybind code (bfbc2_keybinds.cpp, in the
// executable, not in this module) writes the settings with the input system's own names.
std::vector<std::string> SplitKeys(std::string_view text) {
  std::vector<std::string> keys;
  while (!text.empty()) {
    const size_t comma = text.find(',');
    std::string_view key = text.substr(0, comma);
    while (!key.empty() && (key.front() == ' ' || key.front() == '\t')) key.remove_prefix(1);
    while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) key.remove_suffix(1);
    if (!key.empty()) keys.emplace_back(key);
    if (comma == std::string_view::npos) break;
    text.remove_prefix(comma + 1);
  }
  return keys;
}

// The keys that the bindings use, looked at in every drawn frame. The game takes them 30 times a second: a short press
// that fell between two steps was lost, and so was letting go between two quick presses. Each change now lasts a step.
struct WatchedKey {
  bool watched = false, down = false, given = false;
  int changes = 0;  // since what was given to the last step
};
std::array<WatchedKey, 256> g_keys;

bool KeyDown(rex::hid::IInputSystem& in, uint32_t code) {
  switch (code) {
    case 0x01: return in.IsButtonDown(rex::MouseButton::kLeft);
    case 0x02: return in.IsButtonDown(rex::MouseButton::kRight);
    case 0x04: return in.IsButtonDown(rex::MouseButton::kMiddle);
    case 0x05: return in.IsButtonDown(rex::MouseButton::kX1);
    case 0x06: return in.IsButtonDown(rex::MouseButton::kX2);
    default: return in.IsKeyDown(static_cast<rex::VirtualKey>(code));
  }
}

void LookAtKeys(rex::hid::IInputSystem& in) {
  for (uint32_t code = 0; code < g_keys.size(); ++code) {
    WatchedKey& key = g_keys[code];
    if (!key.watched) continue;
    const bool down = KeyDown(in, code);
    if (down == key.down) continue;
    key.down = down;
    if (++key.changes > 3) key.changes -= 2;
  }
}

// One step of the game: each key goes on by one change at most.
void StepKeys(rex::hid::IInputSystem& in) {
  LookAtKeys(in);
  for (WatchedKey& key : g_keys) {
    if (!key.changes) continue;
    --key.changes;
    key.given = !key.given;
  }
}

bool KeyHeld(rex::hid::IInputSystem& in, uint32_t code) {
  if (code >= g_keys.size()) return KeyDown(in, code);
  WatchedKey& key = g_keys[code];
  if (!key.watched) {
    key.watched = true;
    key.down = key.given = KeyDown(in, code);
    key.changes = 0;
  }
  return key.given;
}

bool score_right = false, score_pointer = false, swallow_right = false;
bool SourceHeld(rex::hid::IInputSystem& in, const rex::InputSource& s) {
  if (s.type == rex::InputSourceType::kMouseWheel) return s.sign > 0 ? g.wheel_up > 0 : g.wheel_down > 0;
  if (s.type != rex::InputSourceType::kKey) return false;  // pad inputs are the controller's
  if ((score_pointer && s.code <= 6) || (swallow_right && s.code == 2)) return false;
  if (s.modifiers != rex::KeyModifiers::kNone) {
    const auto held = static_cast<uint8_t>(in.GetModifiers()), want = static_cast<uint8_t>(s.modifiers);
    if ((held & want) != want) return false;
  }
  return KeyHeld(in, uint32_t(s.code));
}

bool Held(rex::hid::IInputSystem& in, size_t action) {
  const keybinds::Action& a = keybinds::kVehicleActions[action];
  std::string text = bfbc2::ReadSetting<std::string>(std::string("bfbc2.") + a.cvar, std::string(a.keys));
  if (text != g.text[action]) {
    g.sources[action].clear();
    for (const std::string& key : SplitKeys(text)) {
      if (auto parsed = rex::ParseInputSource(key)) g.sources[action].push_back(*parsed);
    }
    g.text[action] = std::move(text);
  }
  return std::ranges::any_of(g.sources[action], [&](const auto& s) { return SourceHeld(in, s); });
}

// The keybind_* row whose keys press pad input n (InputNodeType 0 to 15), or null.
const char* PadRow(uint8_t n) {
  static constexpr const char* kRows[16] = {
      "keybind_start", "keybind_back", "keybind_y", "keybind_a", "keybind_x", "keybind_b",
      "keybind_dpad_up", "keybind_dpad_down", "keybind_dpad_left", "keybind_dpad_right",
      "keybind_left_trigger", "keybind_left_shoulder", "keybind_right_trigger", "keybind_right_shoulder",
      "keybind_lstick_press", "keybind_rstick_press"};
  return n < 16 ? kRows[n] : nullptr;
}

bool PadRowHeld(rex::hid::IInputSystem& in, uint8_t n) {
  const char* row = PadRow(n);
  if (!row) return false;
  std::string text = bfbc2::ReadSetting<std::string>(std::string("hid.") + row, std::string());
  if (text != g.pad_text[n]) {
    g.pad_sources[n].clear();
    for (const std::string& key : SplitKeys(text)) {
      if (auto parsed = rex::ParseInputSource(key)) g.pad_sources[n].push_back(*parsed);
    }
    g.pad_text[n] = std::move(text);
  }
  return std::ranges::any_of(g.pad_sources[n], [&](const auto& s) { return SourceHeld(in, s); });
}

enum Foot : size_t { fSpot, fScoreboard, fBigMap, fSpecial, fNextWeapon, fPrimary, fSidearm };
bool FootHeld(rex::hid::IInputSystem& in, Foot action) {
  static constexpr const char* kRows[7][2] = {
      {"bfbc2.bfbc2_fkey_spot", "Q"},        {"bfbc2.bfbc2_fkey_scoreboard", "Tab"},
      {"bfbc2.bfbc2_fkey_bigmap", "M"},      {"bfbc2.bfbc2_fkey_special", "5"},
      {"bfbc2.bfbc2_fkey_next_weapon", "WheelUp,WheelDown"},
      {"bfbc2.bfbc2_fkey_primary", "2"},     {"bfbc2.bfbc2_fkey_sidearm", "1"}};
  std::string text = bfbc2::ReadSetting<std::string>(kRows[action][0], std::string(kRows[action][1]));
  if (text != g.foot_text[action]) {
    g.foot_sources[action].clear();
    for (const std::string& key : SplitKeys(text)) {
      if (auto parsed = rex::ParseInputSource(key)) g.foot_sources[action].push_back(*parsed);
    }
    g.foot_text[action] = std::move(text);
  }
  return std::ranges::any_of(g.foot_sources[action], [&](const auto& s) { return SourceHeld(in, s); });
}

// Whether Switch weapon is pressed in this tick. The game has only that one action: it goes from the primary weapon to
// the sidearm and back, and from a gadget to the one of the two that was used last.
bool SwitchWeapon(rex::hid::IInputSystem& in, bool numbers, Clock::time_point now) {
  const bool primary = numbers && FootHeld(in, fPrimary), sidearm = numbers && FootHeld(in, fSidearm);
  const int slot = bfbc2::g_weapon_slot.load(std::memory_order_relaxed);
  const bool asked = (primary && !g.primary_was) || (sidearm && !g.sidearm_was);
  if (asked) {
    g.weapon = primary && !g.primary_was ? 0 : 1;
    g.weapon_presses = 0;
    g.weapon_from = -1;
  }
  g.primary_was = primary;
  g.sidearm_was = sidearm;
  if (FootHeld(in, fNextWeapon)) {
    g.weapon = -1;
    g.weapon_pressed = true;
    return true;
  }
  const bool released = !std::exchange(g.weapon_pressed, false);
  if (g.weapon < 0) return false;
  if (slot == g.weapon || g.weapon_presses >= 3 || (slot < 0 && g.weapon_presses)) {
    g.weapon = -1;
    return false;
  }
  // The next press once the last one did something, or did nothing for a while.
  if (!released || (g.weapon_presses && slot == g.weapon_from && now - g.weapon_at < std::chrono::milliseconds(450))) return false;
  g.weapon_from = slot;
  g.weapon_at = now;
  ++g.weapon_presses;
  g.weapon_pressed = true;
  return true;
}

// What the soldier has in his hands, from the game's own object for it (soldier +588, sub_82CB8350).
struct Hands {
  bool known = false;
  int place = -1;       // WeaponSwitchingEnum: 0 the first weapon, 1 the sidearm, 2 and 3 the launchers below them,
                        // 4 the special equipment, 5 and 6 the gadgets, 7 knife, 8 grenade
  float cooldown = 0;   // seconds until the next gadget can be chosen
  std::array<bool, 9> has{};
};

template <typename Memory>
Hands ReadHands(Memory& memory, uint32_t soldier) {
  Hands hands;
#ifdef BFBC2_TU6_EFFECTS
  const auto at = [&](uint32_t address) -> uint32_t {
    if (address < 0x10000) return 0;
    const auto value = memory.template Load<rex::be_u32>(address);
    return value ? static_cast<uint32_t>(*value) : 0;
  };
  const uint32_t switcher = soldier ? at(soldier + 588) : 0;
  g_switcher.store(switcher, std::memory_order_relaxed);
  if (!switcher || g_switcher_seen.load(std::memory_order_acquire) != switcher) return hands;
  const uint32_t list = at(soldier + 608), end = at(soldier + 612), place = at(switcher + 332);
  if (!list || end < list || end - list > 4 * 32 || place > 8) return hands;
  hands.known = true;
  hands.place = int(place);
  hands.cooldown = std::bit_cast<float>(at(switcher + 344));
  for (uint32_t i = 0; i < hands.has.size(); ++i) hands.has[i] = list + 4 * i < end && at(list + 4 * i) != 0;
#else
  (void)memory;
  (void)soldier;
#endif
  return hands;
}

// The concept that is pressed in this tick for the weapon that a number asked for, or kConcepts. The game knows only
// actions: Switch weapon goes from the first weapon to the sidearm and back, and from a gadget to the one of the two that
// was used last; a gadget's action takes it, or puts it away again. It also forgets a press while the soldier runs,
// fires, or has just taken another gadget (sub_82CB3BA0, sub_82CB0298). So the action is pressed until the weapon is in
// the hands: once, or twice in a row where there is one in between.
uint32_t ChooseWeapon(rex::hid::IInputSystem& in, const Hands& hands, bool launcher, bool gadget1, bool gadget2,
                      Clock::time_point now) {
  enum Place { kPrimary, kSidearm, kUnder, kUnder2, kSpecial, kFirst, kSecond };
  const std::array<std::pair<Place, bool>, 6> keys{{{kPrimary, FootHeld(in, fPrimary)},
                                                    {kSidearm, FootHeld(in, fSidearm)},
                                                    {kUnder, launcher},
                                                    {kSpecial, FootHeld(in, fSpecial)},
                                                    {kFirst, gadget1},
                                                    {kSecond, gadget2}}};
  unsigned held = 0;
  for (const auto& [place, down] : keys) {
    if (!down) continue;
    held |= 1u << place;
    if (g.ask_was & (1u << place)) continue;
    g.ask = place;
    g.ask_presses = 0;
    g.ask_at = now;
  }
  g.ask_was = held;
  const bool released = !std::exchange(g.ask_pressed, false);
  if (FootHeld(in, fNextWeapon)) {
    g.ask = -1;
    g.ask_pressed = true;
    return kSwitchWeapon;
  }
  if (g.ask < 0) return kConcepts;
  const bool under = g.ask == kUnder, there = hands.place == g.ask || (under && hands.place == kUnder2);
  const bool has = hands.has[size_t(g.ask)] || (under && hands.has[kUnder2]);
  if (there || !has || now - g.ask_at > std::chrono::milliseconds(2500)) {
    g.ask = -1;
    return kConcepts;
  }
  // The knife or a grenade first does what it does; the first press also ends a run, and the next waits for that.
  if (!released || hands.place > kSecond || (g.ask > kSidearm && hands.cooldown > 0) ||
      (g.ask_presses && !g_may_switch.load(std::memory_order_acquire))) {
    return kConcepts;
  }
  ++g.ask_presses;
  g.ask_pressed = true;
  switch (g.ask) {
    case kUnder: return kLauncher;
    case kSpecial: return kStaticGadget;
    case kFirst: return kGadget1;
    case kSecond: return kGadget2;
    default: return kSwitchWeapon;
  }
}

bool RowHeld(rex::hid::IInputSystem& in, const char* row) {
  for (uint8_t n = 0; n < 16; ++n) {
    if (std::string_view(PadRow(n)) == row) return PadRowHeld(in, n);
  }
  std::vector<rex::InputSource> sources;
  for (const std::string& key :
       SplitKeys(bfbc2::ReadSetting<std::string>(std::string("hid.") + row, std::string()))) {
    if (auto parsed = rex::ParseInputSource(key)) sources.push_back(*parsed);
  }
  return std::ranges::any_of(sources, [&](const auto& s) { return SourceHeld(in, s); });
}

// The keyboard feeds the pad where neither the seat nor one of the game's menus (bfbc2_game_ui.cpp) reads it itself.
std::atomic<bool> g_menu_keys{false}, g_feed_applied{true};

void ApplyFeed(rex::hid::IInputSystem& in) {
  const bool on = g.feed.load() && !g_menu_keys.load();
  if (g_feed_applied.exchange(on) != on) in.SetKeyboardPadFeed(on);
}

void SetFeed(rex::hid::IInputSystem& in, bool on) {
  if (g.feed.exchange(on) != on) ApplyFeed(in);
}

// The keyboard back to the pad when no mapping has been written natively for a quarter of a second.
void StartWatchdog() {
  static std::once_flag once;
  std::call_once(once, [] {
    static std::jthread watchdog([](const std::stop_token& stop) {
      while (!stop.stop_requested()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        const int64_t last = g.last_native.load(std::memory_order_acquire);
        if (!last) continue;
        if (Clock::now().time_since_epoch().count() - last > std::chrono::duration_cast<Clock::duration>(
                                                                 std::chrono::milliseconds(250)).count()) {
          g.last_native.store(0, std::memory_order_release);
          if (!g.feed.exchange(true)) {
            if (auto* in = REX_INPUT()) ApplyFeed(*in);
          }
        }
      }
    });
  });
}

// What the seat is, from the pad inputs its layout reads; kUnknown (nothing is changed) when it is none of these.
// Whether concept c reads any pad input of this family.
bool Reads(uint32_t c, Family family) {
  for (uint8_t i = 0; i < g.node_count[c]; ++i) {
    if (NodeOf(g.nodes[c][i]).family == family) return true;
  }
  return false;
}

bool HasButton(uint32_t c, uint8_t n) {
  for (uint8_t i = 0; i < g.node_count[c]; ++i) {
    if (g.nodes[c][i] == n) return true;
  }
  return false;
}

// Only take over R/F when the seat actually maps the two left controls to
// ascent and descent. A conventional driver uses RT/LT for throttle/brake.
bool UavLayout() {
  return (HasButton(kThrottle, 10) && HasButton(kBrake, 11)) ||
         (HasButton(kThrottle, 11) && HasButton(kBrake, 10));
}

Role RoleOf(bool soldier_aims) {
  if (std::ranges::all_of(g.node, [](uint8_t n) { return n == kUndefined; })) return kUnknown;
  // A list that is not InputNodeTypes: a layout this does not read.
  if (std::ranges::any_of(g.node, [](uint8_t n) { return n > kUndefined; })) return kUnknown;
  if (UavLayout() || Reads(kRoll, kLeftX)) return kDriver;
  if (Reads(kThrottle, kLeftY) && Reads(kStrafe, kLeftX)) return kOnFoot;
  const bool moves = g.node[kThrottle] != kUndefined || g.node[kStrafe] != kUndefined;
  if (soldier_aims) return moves ? kUnknown : kPassenger;  // a passenger with his own weapon cannot walk
  if (g.node[kThrottle] != kUndefined) return kDriver;
  const bool turns = Reads(kYaw, kRightX) || Reads(kRoll, kRightX) || Reads(kPitch, kRightY);
  return g.node[kFire] != kUndefined && turns ? kGunner : kPassenger;
}

// Where the local player sits, from the player himself (Title Update 6): the game's own test for its HUD
// (sub_82D5EC18: sub_82CE95B0, sub_82CF4708) and its list of a vehicle's seats (sub_82DAA7F0, sub_82DAA7D8).
struct Seat {
  uint32_t soldier = 0;
  uint32_t vehicle = 0;
  uint32_t entry = 0;  // his place in it
  bool mounted = false;  // he drives or fires the vehicle's gun; else he sits there with his own weapon
  int index = -1, count = 0;
};

template <typename Memory>
Seat ReadSeat(Memory& memory) {
  Seat seat;
#ifdef BFBC2_TU6_EFFECTS
  const auto at = [&](uint32_t address) -> uint32_t {
    if (address < 0x10000) return 0;
    const auto value = memory.template Load<rex::be_u32>(address);
    return value ? static_cast<uint32_t>(*value) : 0;
  };
  const uint32_t players = at(0x8368C070u + 44), player = players ? at(players + 180) : 0;
  if (!player) return seat;
  const uint32_t holder = at(player + 2900), body = holder ? at(holder) : 0, soldier = body ? body - 4 : 0;
  const uint32_t moves = at(player + 2920);  // what his controls move: the soldier or the vehicle
  if (!moves || !soldier) return seat;
  seat.soldier = soldier;
  seat.mounted = moves != soldier;
  seat.vehicle = seat.mounted ? moves : at(player + 2912);
  if (!seat.vehicle) return seat;
  const uint32_t begin = at(seat.vehicle + 124), end = at(seat.vehicle + 128);
  const uint32_t index = at(player + (seat.mounted ? 2924 : 2916));
  if (begin && end > begin && (end - begin) % 4 == 0 && end - begin <= 4 * 16) seat.count = int((end - begin) / 4);
  if (index < uint32_t(seat.count)) seat.index = int(index);
  if (seat.index >= 0) seat.entry = at(begin + 4 * index);
#else
  (void)memory;
#endif
  return seat;
}

// Whether somebody sits in seat n (sub_82D8BE98's vehEntries: the player at the entry's +440).
template <typename Memory>
bool SeatTaken(Memory& memory, const Seat& seat, int n) {
  const auto begin = memory.template Load<rex::be_u32>(seat.vehicle + 124);
  if (!begin || !static_cast<uint32_t>(*begin)) return true;
  const auto entry = memory.template Load<rex::be_u32>(static_cast<uint32_t>(*begin) + 4 * uint32_t(n));
  if (!entry || !static_cast<uint32_t>(*entry)) return true;
  const auto player = memory.template Load<rex::be_u32>(static_cast<uint32_t>(*entry) + 440);
  return player && static_cast<uint32_t>(*player) != 0;
}

template <typename Memory>
void StoreF(Memory& m, uint32_t a, double v) {
  const rex::be_u32 bits = std::bit_cast<uint32_t>(static_cast<float>(v));
  (void)m.Store(a, bits);
}
}  // namespace

#ifdef BFBC2_TU6_EFFECTS
namespace {
// The input object that the player's own entry works with, on the thread that does.
thread_local uint32_t t_input = 0;

float InputValue(uint8_t* base, uint32_t input, uint32_t c) {
  const uint32_t state = REX_LOAD_U32(input + 320);
  return state ? std::bit_cast<float>(uint32_t(REX_LOAD_U32(state + 8 + 4 * c))) : 0.0f;
}
float DataFloat(uint8_t* base, uint32_t address) { return std::bit_cast<float>(uint32_t(REX_LOAD_U32(address))); }
}  // namespace

// Each step's choice of a weapon: (the soldier's switcher, his input, whether he may change now). The second after a
// gadget in which there is no other is the console's; where this machine runs the match, there is none.
REX_EXTERN(__imp__sub_82CB3BA0);
REX_HOOK_RAW(sub_82CB3BA0) {
  const uint32_t switcher = ctx.r3.u32;
  const bool may = (ctx.r5.u32 & 0xFF) != 0;
  __imp__sub_82CB3BA0(ctx, base);
  const auto* bridge = bfbc2::GameUiBridge();
  if (bridge && bridge->hosting.on.load(std::memory_order_relaxed)) REX_STORE_U32(switcher + 344, 0);
  if (switcher != g_switcher.load(std::memory_order_relaxed)) return;
  g_may_switch.store(may, std::memory_order_release);
  g_switcher_seen.store(switcher, std::memory_order_release);
}

// (input, a pointer to the curves of an entry's data, +192): the pad's curves. Those of the player's seat are read once.
REX_EXTERN(__imp__sub_82CD9678);
REX_HOOK_RAW(sub_82CD9678) {
  const uint32_t list = REX_LOAD_U32(ctx.r4.u32), entry = g_entry.load(std::memory_order_acquire);
  __imp__sub_82CD9678(ctx, base);
  if (!entry || !list || REX_LOAD_U32(entry + 12) + 192 != list) return;
  std::lock_guard lock(g_works.lock);
  if (g_works.entry != entry || g_works.curves_known) return;
  const PPCContext before = ctx;
  const auto count = [&](uint32_t array) -> uint32_t {
    ctx.r3.u64 = array;
    const uint32_t function = REX_LOAD_U32(REX_LOAD_U32(array));
    ctx.ctr.u64 = function;
    REX_CALL_INDIRECT_FUNC(function);
    return std::min<uint32_t>(ctx.r3.u32, 32);
  };
  const uint32_t curves = count(list), begin = REX_LOAD_U32(list + 16);
  for (uint32_t i = 0; i < curves && begin; ++i) {
    const uint32_t data = REX_LOAD_U32(begin + 4 * i);
    if (!data) continue;
    Curve curve;
    curve.square = REX_LOAD_U8(data + 44) != 0;
    const uint32_t inputs = count(data + 28), points = count(data + 12);
    for (uint32_t k = 0; k < inputs; ++k) curve.inputs.push_back(REX_LOAD_U32(REX_LOAD_U32(data + 36) + 4 * k));
    for (uint32_t k = 0; k < points; ++k) {
      const uint32_t point = REX_LOAD_U32(data + 20) + 8 * k;
      curve.points.push_back({DataFloat(base, point), DataFloat(base, point + 4)});
    }
    std::string inputs_text, points_text;
    for (uint32_t c : curve.inputs) inputs_text += std::to_string(c) + ' ';
    for (const auto& [x, y] : curve.points) points_text += std::format("{:.2f}>{:.2f} ", x, y);
    REXLOG_INFO("[NativeInput] seat curve: inputs {}{}: {}", inputs_text, curve.square ? "together" : "each", points_text);
    if (curve.points.size() >= 2) g_works.curves.push_back(std::move(curve));
  }
  g_works.curves_known = true;
  ctx = before;
}

// (entry, input): takes from the inputs what the camera in use holds back, a sight's half for example.
REX_EXTERN(__imp__sub_82DB5078);
REX_HOOK_RAW(sub_82DB5078) {
  const uint32_t entry = ctx.r3.u32, input = ctx.r4.u32;
  const bool own = entry && entry == g_entry.load(std::memory_order_acquire);
  t_input = own ? input : 0;
  std::array<float, 3> was{};
  if (own) for (uint32_t i = 0; i < 3; ++i) was[i] = InputValue(base, input, kYaw + i);
  __imp__sub_82DB5078(ctx, base);
  if (!own) return;
  std::lock_guard lock(g_works.lock);
  if (g_works.entry != entry) return;
  for (uint32_t i = 0; i < 3; ++i) {
    if (std::abs(was[i]) < 0.01f) continue;
    const double share = InputValue(base, input, kYaw + i) / was[i];
    g_works.share[kYaw + i] = share >= 0.05 && share < 1 ? share : 1;
  }
}

// (what turns a part of a vehicle, input): +16 its data. What turns with the player's inputs is written down.
REX_EXTERN(__imp__sub_82C68F90);
REX_HOOK_RAW(sub_82C68F90) {
  const uint32_t data = REX_LOAD_U32(ctx.r3.u32 + 16), input = ctx.r4.u32;
  if (t_input && input == t_input && data) {
    const uint32_t c = REX_LOAD_U32(data + 56);
    const float mass = DataFloat(base, data + 16), inertia = DataFloat(base, data + 12);
    const bool damped = REX_LOAD_U8(data + 48) != 0, limited = REX_LOAD_U8(data + 51) != 0;
    if (c >= kYaw && c <= kRoll && damped && mass > 0 && inertia > 0 && DataFloat(base, data + 68) == 0) {
      Turret t;
      t.force = double(DataFloat(base, data + 44)) * DataFloat(base, data + 64) / mass;
      t.kept = DataFloat(base, data + 40);
      t.kept_less = DataFloat(base, data + 32);
      t.limit = limited && DataFloat(base, data + 36) > 0 ? DataFloat(base, data + 36) : 1e9;
      t.inertia = inertia;
      t.mass = mass;
      t.linear = REX_LOAD_U8(data + 72) != 0;
      t.known = t.force > 0 && t.kept >= 0 && t.kept < 0.99 && t.kept_less >= 0 && t.kept_less < 0.99;
      std::lock_guard lock(g_works.lock);
      // The heaviest of those that turn with one input: the turret and not what sits on it.
      if (t.known && t.mass > g_works.turrets[c].mass) {
        g_works.turrets[c] = t;
        REXLOG_INFO("[NativeInput] input {} turns a part of the vehicle at up to {:.0f} degrees a second at 30 steps{}", c,
                    std::min(t.limit, t.force / 30 / (1 - t.kept)) / t.inertia * 57.2958, t.linear ? "" : ", squared");
      }
    }
  }
  __imp__sub_82C68F90(ctx, base);
}
#endif

// r3: the mapper r27's virtual +0x10 for concept r26 (sub_82CC88C8 -> sub_82C7E818): its entry in the seat's
// mapping, 16 bytes per concept, a list of the pad inputs that feed it (begin, end, capacity: u32 InputNodeTypes,
// as sub_82C7E848 walks it, 46 none), or 0 past the mapping's end. The device's readers take the same pointer.
void Bfbc2InputNode(PPCRegister& node, PPCRegister& concept_index, PPCRegister& mapper) {
  (void)mapper;
  if (!g.node_reset) ResetNodes();
  const uint32_t c = concept_index.u32;
  if (c >= kConcepts) return;
  g.raw[c] = node.u32;
  g.node_count[c] = 0;
  g.node[c] = kUndefined;
  if (!node.u32) return;
  auto* memory = REX_GUEST_MEMORY();
  if (!memory) return;
  const auto begin_value = memory->Load<rex::be_u32>(node.u32);
  const auto end_value = memory->Load<rex::be_u32>(node.u32 + 4);
  const uint32_t begin = begin_value ? static_cast<uint32_t>(*begin_value) : 0;
  const uint32_t end = end_value ? static_cast<uint32_t>(*end_value) : 0;
  if (begin == end) return;
  if (!begin || end < begin || (end - begin) % 4 || end - begin > 4 * 16) {
    g.node[c] = 255;
    return;
  }
  uint8_t stick = kUndefined, first = kUndefined;
  for (uint32_t a = begin; a < end; a += 4) {
    const auto value = memory->Load<rex::be_u32>(a);
    const uint32_t n = value ? static_cast<uint32_t>(*value) : 0xFFFFFFFFu;
    if (n == kUndefined) continue;
    if (n > kUndefined) {
      g.node[c] = 255;
      return;
    }
    if (g.node_count[c] < g.nodes[c].size()) g.nodes[c][g.node_count[c]++] = static_cast<uint8_t>(n);
    if (first == kUndefined) first = static_cast<uint8_t>(n);
    if (stick == kUndefined && NodeOf(static_cast<uint8_t>(n)).family != kOther) stick = static_cast<uint8_t>(n);
  }
  g.node[c] = stick != kUndefined ? stick : first;
}

std::atomic<int> bfbc2::g_weapon_slot{-1};
std::atomic<int64_t> bfbc2::g_score_key{0};
std::atomic<uint32_t> bfbc2::g_bigmap_presses{0};
std::atomic<int> bfbc2::g_place{0};
std::atomic<int> bfbc2::g_seats{0};

void bfbc2::WatchKeys() {
  if (auto* in = REX_INPUT()) LookAtKeys(*in);
}

void bfbc2::SetMenuKeys(bool on) {
  if (g_menu_keys.exchange(on) == on) return;
  if (auto* in = REX_INPUT()) ApplyFeed(*in);
}

// The mapping is done: r27 the mapper, r28 the state the game keeps and sends.
void Bfbc2VehicleInput(PPCRegister& mapper, PPCRegister& state_reg) {
  struct Reset {
    ~Reset() { ResetNodes(); }
  } reset;
  auto* memory = REX_GUEST_MEMORY();
  auto* in = REX_INPUT();
  const uint32_t state = state_reg.u32;
  if (!memory || !in || !state || !g.node_reset) return;
  // Sample the merged trigger on PC and the original one on pad.
  const auto publish_weapon = [&](bool action) {
    const auto trigger = memory->Load<rex::be_u32>(state + 8 + 4 * kFire);
    const bool firing = trigger && std::bit_cast<float>(static_cast<uint32_t>(*trigger)) > .01f;
    bfbc2::g_aim_motion.firing.store(firing, std::memory_order_relaxed);
    bfbc2::g_aim_motion.weapon_action.store(firing || action, std::memory_order_relaxed);
  };
  if (!in->GetSettings().mnk_mode.Get()) {
    g.personal = {};
    g.in_seat = g.awaiting_aim = false;
    const auto pad = memory->Load<rex::be_u64>(state + 0x68);
    const uint64_t held_bits = pad ? static_cast<uint64_t>(*pad) : 0;
    constexpr uint64_t actions = (1ull << kZoom) | (1ull << kReload) | (1ull << kSprint) |
                                 (1ull << kMelee) | (1ull << kGrenade) | (1ull << kSwitchWeapon);
    publish_weapon((held_bits & actions) != 0);
    bfbc2::g_aim_motion.mounted.store(false, std::memory_order_relaxed);
    bfbc2::g_place.store(0, std::memory_order_relaxed);
    SetFeed(*in, true);
    return;
  }
  StartWatchdog();
  StepKeys(*in);

  const auto now = Clock::now();
  const double dt = std::clamp(std::chrono::duration<double>(now - g.last).count(), 0.0, 0.1);
  g.last = now;
  const uint32_t aim_updates = bfbc2::g_aim_motion.updates.load(std::memory_order_acquire);
  const bool aim_advanced = aim_updates != g.aim_updates;
  if (aim_advanced) {
    g.aim_updates = aim_updates;
    g.aim_seen = now;
  }
  const bool recent_aim = now - g.aim_seen < std::chrono::milliseconds(400);
  const Seat seat = ReadSeat(*memory);
  if (const uint32_t entry = seat.mounted ? seat.entry : 0; g_entry.load(std::memory_order_relaxed) != entry) {
    std::lock_guard lock(g_works.lock);
    g_works.entry = entry;
    g_works.curves_known = false;
    g_works.curves.clear();
    g_works.turrets.fill({});
    g_works.share.fill(1);
    g_entry.store(entry, std::memory_order_release);
  }
  bfbc2::g_aim_motion.mounted.store(seat.mounted, std::memory_order_relaxed);
  Role role = RoleOf(recent_aim && !seat.mounted);
  // The soldier's layout in a seat: a mounted gun, or his own weapon.
  if (role == kOnFoot && seat.vehicle) role = seat.mounted ? kGunner : kPassenger;
  const bool own_weapon = seat.vehicle && !seat.mounted && role == kPassenger;
  const bool soldier_aims = !seat.mounted && (recent_aim || own_weapon) && role != kDriver;
  const bool flies = role == kDriver && Reads(kRoll, kLeftX);
  const bool uav = role == kDriver && !flies && UavLayout();
  const unsigned context = flies ? keybinds::kPilot : uav ? keybinds::kUav : keybinds::kGround;
  if (role != kUnknown) {
    bfbc2::g_place.store(role == kOnFoot ? 0 : soldier_aims ? bfbc2::kPlaceOwnWeapon
                         : role == kDriver ? int(context) : bfbc2::kPlaceGunner, std::memory_order_relaxed);
  }
  {
    // Each new seat layout once (at most 24 in a session): the pad input of each concept, 2e = none.
    static std::vector<uint64_t> seen;
    uint64_t hash = 0xCBF29CE484222325ull ^ (uint64_t(role) << 1) ^ uint64_t(soldier_aims);
    for (uint32_t c = 0; c < kConcepts; ++c) {
      hash = (hash ^ g.node[c]) * 0x100000001B3ull;
      for (uint8_t k = 0; k < g.node_count[c]; ++k) hash = (hash ^ g.nodes[c][k]) * 0x100000001B3ull;
    }
    if (seen.size() < 24 && std::ranges::find(seen, hash) == seen.end()) {
      seen.push_back(hash);
      static constexpr const char* kRoles[] = {"unknown", "on foot", "driver", "passenger", "gunner"};
      std::string inputs;  // concept:input[/input...], the concepts this seat has
      for (uint32_t c = 0; c < kConcepts; ++c) {
        if (g.node[c] == kUndefined) continue;
        inputs += std::to_string(c) + ':';
        if (g.node[c] == 255) inputs += '?';
        for (uint8_t k = 0; k < g.node_count[c]; ++k) inputs += (k ? "/" : "") + std::to_string(g.nodes[c][k]);
        inputs += ' ';
      }
      REXLOG_INFO("[NativeInput] seat layout: {}{}; concept:input {}",
                  flies ? "pilot" : uav ? "UAV" : kRoles[role],
                  soldier_aims ? " (soldier aims)" : "", inputs);
    }
  }
  const bool on_foot = role == kOnFoot;
  const bool changed_seat = role != kUnknown && (g.in_seat != !on_foot);
  if ((role != kUnknown && g.personal.soldier != seat.soldier) || now - g.last_layout > std::chrono::milliseconds(500) ||
      (role != kUnknown && !on_foot && !soldier_aims) || changed_seat) {
    // A layout gap used to wipe crouch tracking while the soldier stayed
    // crouched. The next crouch key then pulsed ChangePose and stood them up.
    const bool keep_crouch = seat.soldier && g.personal.soldier == seat.soldier;
    const bool crouch_requested = g.personal.crouch_requested;
    const bool crouch_key = g.personal.crouch_key;
    const bool crouch_target = g.personal.crouch_target;
    const bool pulse_release = g.personal.pulse_release;
    const auto pose_busy = g.personal.pose_busy;
    g.personal = {};
    g.personal.soldier = seat.soldier;
    if (keep_crouch) {
      g.personal.crouch_requested = crouch_requested;
      g.personal.crouch_key = crouch_key;
      g.personal.crouch_target = crouch_target;
      g.personal.pulse_release = pulse_release;
      g.personal.pose_busy = pose_busy;
    }
  }
  // An unmapped tick can occur between the pilot and soldier layouts. Keep
  // the transition through that tick, but never carry it across a loading screen.
  if (now - g.last_layout > std::chrono::milliseconds(500)) g.in_seat = g.awaiting_aim = false;
  if (role != kUnknown) g.last_layout = now;
  const bool just_exited = on_foot && g.in_seat;
  if (just_exited) {
    g.in_seat = false;
    g.awaiting_aim = !aim_advanced;
    g.stick_x = g.stick_y = 0;
    g.seek = -1;
    g.pulse = false;
    g.was_held.fill(false);
    g.menu = false;
    g.menu_release = {};
    g.move_held = 0;
    if (g.exit_logs++ < 4) {
      REXLOG_INFO("[NativeInput] seat exit: soldier aim {}, pointer locked {}",
                  aim_advanced ? "active" : "pending",
                  in->GetPointerModeToApply() == rex::PointerMode::kLocked);
    }
  } else if (on_foot && aim_advanced) {
    g.awaiting_aim = false;
  } else if (!on_foot && role != kUnknown) {
    g.in_seat = true;
    g.awaiting_aim = false;
  }
  // On foot, keep native keys even when soldier aim updates pause. Otherwise
  // leave() turns pad feed back on and Control becomes a crouch toggle.
  const bool native = on_foot ? bfbc2::ReadSetting<bool>("bfbc2.bfbc2_native_keys", true)
                              : bfbc2::ReadSetting<bool>("bfbc2.bfbc2_vehicle_mnk", true);
  // The window has no focus, or the F1 menu has the pointer: the pad is blocked, so are these.
  const bool blocked = in->GetPointerModeToApply() == rex::PointerMode::kFree &&
                       bfbc2::ReadSetting<bool>("bfbc2.mnk_capture_mouse", false);
  auto leave = [&]() {
    g.personal.aiming = false;
    g.personal.aim_down = false;
    g.seek = -1;
    g.pulse = false;
    g.stick_x = g.stick_y = 0;
    g.was_held.fill(false);
    g.wheel_up = g.wheel_down = g.pending_wheel = 0;
    SetFeed(*in, true);
  };
  // The mouse as the right stick of the layout: a stick that the mouse moves and that springs back to the centre.
  auto mouse_stick = [&](double gain, bool invert) {
    const auto motion = in->TakeMotion();
    const double spring = std::max(0.0, 1.0 - 10.0 * dt);
    g.stick_x = std::clamp(g.stick_x * spring + motion.dx * gain, -1.0, 1.0);
    g.stick_y = std::clamp(g.stick_y * spring - motion.dy * gain * (invert ? -1.0 : 1.0), -1.0, 1.0);
  };
  // An analog concept: the keys' or mouse's value where it is stronger than the controller's.
  auto analog = [&](uint32_t c, double v) {
    if (g.node[c] == kUndefined) return;
    if (c == kBrake || c == kHandBrake || c == kFire) v = std::clamp(v, 0.0, 1.0);
    v = std::clamp(v, -1.0, 1.0);
    const auto old = memory->Load<rex::be_u32>(state + 8 + 4 * c);
    const float pad = old ? std::bit_cast<float>(static_cast<uint32_t>(*old)) : 0.0f;
    if (std::abs(v) > std::abs(pad)) StoreF(*memory, state + 8 + 4 * c, v);
  };
  // Looking about where nothing aims: a place in the story, or a seat whose camera alone turns.
  auto look = [&]() {
    if (recent_aim || just_exited || in->GetPointerModeToApply() != rex::PointerMode::kLocked) return false;
    mouse_stick(0.02 * in->GetSettings().mnk_sensitivity.Get(), bfbc2::ReadSetting<bool>("bfbc2.mnk_invert_y", false));
    for (uint32_t c : {kYaw, kPitch, kRoll}) {
      const Node node = NodeOf(g.node[c]);
      if (node.family != kRightX && node.family != kRightY) continue;
      const double v = node.family == kRightX ? g.stick_x : g.stick_y;
      analog(c, node.half ? std::max(0.0, v * node.half) : v);
    }
    return true;
  };
  // One of the game's menus is up: its keys are its own (bfbc2_game_ui.cpp). The key that closes it does not open it again.
  if (bfbc2::g_game_menu.load(std::memory_order_acquire)) {
    g.menu = false;
    g.menu_release = {};
    g.menu_key_was = true;
    g.move_held = 0;
    return leave();
  }
  if (on_foot && !native && !blocked && bfbc2::ReadSetting<bool>("bfbc2.mnk_raw_aim", true) &&
      bfbc2::ReadSetting<bool>("bfbc2.bfbc2_native_keys", true)) {
    const double x = g.stick_x, y = g.stick_y;
    leave();
    g.stick_x = x;
    g.stick_y = y;
    if (!look()) g.stick_x = g.stick_y = 0;
    return;
  }
  if (role == kUnknown || !native || blocked ||
      ((on_foot || soldier_aims) && !bfbc2::ReadSetting<bool>("bfbc2.mnk_raw_aim", true))) return leave();

  // Leave a release tick between notches even when both wheel directions
  // share the switch button. Bound the backlog after a fast scroll.
  const int wheel = std::clamp(int(in->TakeWheel()), -4, 4);
#ifdef BFBC2_TU6_EFFECTS
  // Keep the scoreboard key and movement keys live. Never translate its
  // right-click into zoom or its wheel into a weapon switch.
  const bool right = KeyHeld(*in, 2);
  if (!right) swallow_right = false;
  score_pointer = false;
  if (auto* bridge = bfbc2::GameUiBridge(); bridge && bridge->quick_board) {
    if (right && !score_right) {
      bridge->score_mouse = !bridge->score_mouse.load();
      swallow_right = true;
    }
    score_pointer = bridge->score_mouse.load();
    if (score_pointer && wheel) bridge->score_wheel.fetch_add(wheel);
  }
  score_right = right;
#endif
  g.pending_wheel = score_pointer ? 0 : std::clamp(g.pending_wheel + wheel, -4, 4);
  const bool release = g.wheel_up || g.wheel_down;
  g.wheel_up = !release && g.pending_wheel > 0;
  g.wheel_down = !release && g.pending_wheel < 0;
  g.pending_wheel += g.wheel_down - g.wheel_up;

  // The game's pause menu takes the keys as a pad: its key gives it the keyboard until it is pressed again, a
  // movement key is held or fire is pressed.
  std::array<bool, aActionCount> held{};
  if (!on_foot) {
    for (size_t a = 0; a < aActionCount; ++a) {
      if (keybinds::kVehicleActions[a].contexts & context) held[a] = Held(*in, a);
    }
  }
  if (on_foot ? FootHeld(*in, fScoreboard) : held[aScoreboard]) bfbc2::g_score_key.store(now.time_since_epoch().count(), std::memory_order_relaxed);
  static bool big_map_was = false;
  const bool big_map = FootHeld(*in, fBigMap);
  if (big_map && !big_map_was) bfbc2::g_bigmap_presses.fetch_add(1, std::memory_order_relaxed);
  big_map_was = big_map;
  const bool menu_key = on_foot ? RowHeld(*in, "keybind_start") : held[aMenu];
  const bool moving = on_foot ? RowHeld(*in, "keybind_lstick_up") || RowHeld(*in, "keybind_lstick_down") ||
                                    RowHeld(*in, "keybind_lstick_left") || RowHeld(*in, "keybind_lstick_right")
                              : held[aForward] || held[aBack] || held[aLeft] || held[aRight] ||
                                    held[aClimb] || held[aDescend] || held[aYawLeft] || held[aYawRight] ||
                                    held[aUavUp] || held[aUavDown];
  const bool firing = on_foot ? RowHeld(*in, "keybind_right_trigger") : held[aFire];
  const bool menu_pressed = menu_key && !g.menu_key_was;
  g.menu_key_was = menu_key;
  if (menu_pressed) {
    g.menu = !g.menu;
    // Closed by its key: the pad keeps the keyboard a little longer, for the menu to see the key and close.
    if (!g.menu) g.menu_release = now + std::chrono::milliseconds(300);
  }
  g.move_held = moving ? g.move_held + dt : 0.0;
  if (g.menu && (g.move_held >= 0.4 || (firing && !menu_key))) g.menu = false;
  if (g.menu || now < g.menu_release) {
    g.personal.aiming = false;
    g.personal.aim_down = false;
    g.seek = -1;
    g.stick_x = g.stick_y = 0;
    SetFeed(*in, true);
    // Opened this tick: the pad was read before the keyboard was its again, so the game's own action is pressed.
    if (menu_pressed && g.menu && g.node[kIngameMenu] != kUndefined) {
      const auto old = memory->Load<rex::be_u64>(state + 0x68);
      const rex::be_u64 out = (old ? static_cast<uint64_t>(*old) : 0) | (uint64_t(1) << kIngameMenu);
      (void)memory->Store(state + 0x68, out);
    }
    return;
  }
  SetFeed(*in, false);
  g.last_native.store(now.time_since_epoch().count(), std::memory_order_release);

  const auto bits_value = memory->Load<rex::be_u64>(state + 0x68);
  uint64_t bits = bits_value ? static_cast<uint64_t>(*bits_value) : 0;
  // A digital concept this seat has: set while held (a controller's press stays).
  auto press = [&](uint32_t c, bool on) {
    if (c >= 8 && c < kConcepts && g.node[c] != kUndefined && on) bits |= uint64_t(1) << c;
  };
  // Any of concept c's pad buttons held, by the keybind_* rows (the on-foot layout's keys).
  auto buttons = [&](uint32_t c) {
    for (uint8_t k = 0; k < g.node_count[c]; ++k) {
      if (PadRowHeld(*in, g.nodes[c][k])) return true;
    }
    return false;
  };
  // Resolve after weapon changes so a latched sight cannot operate the next gadget.
  const auto personal = [&]() {
    const auto active = [&](uint32_t c) { return (bits & (uint64_t(1) << c)) != 0; };
    const bool crouch = on_foot && RowHeld(*in, "keybind_rstick_press");
    // A fresh crouch press while running must reach the simulation. Give
    // it precedence over sprint until the player releases the sprint key.
    if (!active(kSprint)) g.personal.cancel_sprint = false;
    else if (crouch && (!g.personal.crouch_key || bfbc2::ReadSetting<bool>("bfbc2.bfbc2_hold_to_crouch", true))) g.personal.cancel_sprint = true;
    if (on_foot && g.personal.cancel_sprint) bits &= ~(uint64_t(1) << kSprint);
    const bool stand = on_foot && (active(kJump) || (moving && active(kSprint)));
    const bool interrupt = stand || active(kSwitchWeapon) || active(kReload) ||
                           active(kLauncher) || active(kGadget1) || active(kGadget2) ||
                           active(kMelee) || active(kGrenade) || FootHeld(*in, fSpecial);
    if (g.node[kZoom] != kUndefined)
      press(kZoom, g.personal.Aim(buttons(kZoom), interrupt, aim_updates));
    else
      g.personal.aiming = false;
    if (on_foot) publish_weapon(interrupt || active(kZoom));
    if (on_foot && g.node[kChangePose] != kUndefined) {
      // Mapper and pad feed write ChangePose while the crouch key is held.
      // press() only turns bits on, so a held pad bit would keep the concept
      // down and the game would see one wentDown, which is toggle crouch.
      bits &= ~(uint64_t(1) << kChangePose);
      press(kChangePose, g.personal.Pose(crouch, stand, now));
    }
  };
  // The soldier's own actions: Back and Y have several, each with its key (InputNodeType 1 and 2).
  const auto foot = [&](uint32_t c) {
    if (HasButton(c, 1)) {
      if (c == kScoreboard) return FootHeld(*in, fScoreboard);
      if (c == kOrder) return FootHeld(*in, fSpot);
      if (c == kStaticGadget) return FootHeld(*in, fSpot) || FootHeld(*in, fSpecial);
    }
    if (c == kSwitchWeapon && HasButton(c, 2)) return SwitchWeapon(*in, on_foot, now);
    return buttons(c);
  };
  if (on_foot) {
    g.seek = -1;
    g.pulse = false;
    g.was_held.fill(false);
    const Hands hands = ReadHands(*memory, seat.soldier);
    const uint32_t chosen = hands.known ? ChooseWeapon(*in, hands, buttons(kLauncher), buttons(kGadget1),
                                                       buttons(kGadget2), now)
                                        : kConcepts;
    // Let the raw hook have the first tick after a seat. If it hasn't resumed by the next mapping, the mouse is the
    // stick until it does (TakeMotion drains the counts once). Never synthesize fire.
    if (!look()) g.stick_x = g.stick_y = 0;
    // The PC layout's rows, by the pad input this layout reads each concept from.
    const double forward = RowHeld(*in, "keybind_lstick_up"), back = RowHeld(*in, "keybind_lstick_down");
    const double steer = double(RowHeld(*in, "keybind_lstick_right")) - double(RowHeld(*in, "keybind_lstick_left"));
    for (uint32_t c = 0; c < kConcepts; ++c) {
      const uint8_t n = g.node[c];
      if (n == kUndefined) continue;
      const Node node = NodeOf(n);
      if (c < 8) {
        double v = 0;
        if (node.family == kLeftY) v = forward - back;
        else if (node.family == kLeftX) v = steer;
        else if (node.family == kRightX || node.family == kRightY) continue;  // the mouse aims (bfbc2_mouse_look.cpp)
        else v = buttons(c);
        if (node.half) v = std::max(0.0, v * node.half);
        analog(c, v);
      } else if (hands.known && (c == kSwitchWeapon || c == kLauncher || c == kGadget1 || c == kGadget2)) {
        press(c, c == chosen);
      } else if (hands.known && c == kStaticGadget && HasButton(c, 1)) {
        press(c, c == chosen || FootHeld(*in, fSpot));
      } else if (c != kZoom && c != kChangePose) {
        press(c, foot(c));
      }
    }
    personal();
    (void)memory->Store(state + 0x68, rex::be_u64(bits));
    return;
  }

  const bool seat_key = held[aSeat1] || held[aSeat2] || held[aSeat3] || held[aSeat4] || held[aSeat5] || held[aNextSeat];

  // Seat keys: Change seat until the player sits there (at most once round the seats). A taken seat, his own or one
  // that the vehicle does not have: nothing. Where the seats are not known, one press.
  bool change_seat = false;
  const int shown = bfbc2::g_seats.load(std::memory_order_relaxed), seats = shown > 0 ? std::min(shown, seat.count) : seat.count;
  for (int n = 0; n < 5; ++n) {
    if (!held[aSeat1 + n] || g.was_held[aSeat1 + n]) continue;
    g.pulse = false;
    g.seek = -1;
    g.presses = g.wait = 0;
    if (seat.index < 0) change_seat = true;
    else if (n < seats && n != seat.index && !SeatTaken(*memory, seat, n)) g.seek = n;
  }
  if (held[aNextSeat] || held[aExit]) {
    g.seek = -1;
    g.pulse = false;
  }
  if (g.seek >= 0) {
    if (g.pulse) {
      g.pulse = false;  // released this tick: the game sees one press
      g.wait = 12;      // about 0.4 s for the move
      g.seek_from = seat.index;
    } else if (seat.index == g.seek || g.presses > seat.count || seat.index < 0) {
      g.seek = -1;
    } else if (g.wait > 0 && seat.index == g.seek_from) {
      --g.wait;
    } else {
      g.wait = 0;
      change_seat = g.pulse = true;
      ++g.presses;
    }
  }

  if (!soldier_aims) {
    const bool invert = bfbc2::ReadSetting<bool>("bfbc2.bfbc2_vehicle_invert_y", false);
    const bool turret = role == kGunner || (role == kDriver && !flies && !uav &&
        g.node[kFire] != kUndefined && (Reads(kRoll, kRightX) || Reads(kYaw, kRightX)));
    if (seat.vehicle != g.aim_vehicle || seat.index != g.aim_seat || dt >= 0.1) {
      g.aim_vehicle = seat.vehicle;
      g.aim_seat = seat.index;
      g.stick_x = g.stick_y = g.quiet_x = g.quiet_y = 0;
      g.turn_x = g.turn_y = {};
    }
    // What the mouse's two axes turn in this seat, where the game has said so.
    std::array<Turret, 8> turrets{};
    std::array<double, 8> share{};
    std::vector<Curve> curves;
    Turret across, along;
    double across_share = 1, along_share = 1;
    if (turret) {
      std::lock_guard lock(g_works.lock);
      if (g_works.entry && g_works.entry == seat.entry && g_works.curves_known) {
        turrets = g_works.turrets;
        share = g_works.share;
        curves = g_works.curves;
      }
    }
    for (uint32_t c : {kYaw, kPitch, kRoll}) {
      if (!turrets[c].known || g.node[c] == kUndefined) continue;
      const Family family = NodeOf(g.node[c]).family;
      if (family == kRightX && turrets[c].mass > across.mass) across = turrets[c], across_share = share[c];
      if (family == kRightY && turrets[c].mass > along.mass) along = turrets[c], along_share = share[c];
    }
    const bool follows = across.known && along.known;
    if (follows) {
      // The soldier's own 0.07 degrees for a count and his sensitivity, times the vehicle's. A sight slows it as it
      // slows the pad.
      const auto motion = in->TakeMotion();
      const double angle = 0.07 * 3.14159265358979 / 180 * bfbc2::ReadSetting<double>("hid.mnk_sensitivity", 1.0) *
                           (role == kGunner ? bfbc2::ReadSetting<double>("bfbc2.bfbc2_gunner_sensitivity", 1.0)
                                            : bfbc2::ReadSetting<double>("bfbc2.bfbc2_turret_sensitivity", 1.0));
      // The game's step, not the time between two calls: steps come in pairs when a frame was long.
      const int rate = StepRate();
      const double step = 1.0 / (rate >= 30 && rate <= 120 ? rate : 30);
      g.stick_x = Turn(across, g.turn_x, motion.dx * angle * across_share, across_share, step) / across_share;
      g.stick_y = Turn(along, g.turn_y, motion.dy * (invert ? 1.0 : -1.0) * angle * along_share, along_share, step) /
                  along_share;
    } else if (turret) {
      const auto motion = in->TakeMotion();
      const double sensitivity = role == kGunner
          ? bfbc2::ReadSetting<double>("bfbc2.bfbc2_gunner_sensitivity", 1.0)
          : bfbc2::ReadSetting<double>("bfbc2.bfbc2_turret_sensitivity", 1.0);
      // Average counts per second over a short window, independent of render FPS.
      // Reverse immediately and discard excess travel at the vehicle's turn limit.
      const double elapsed = std::max(0.001, dt);
      const double weight = -std::expm1(-elapsed / 0.010);
      const auto aim = [&](double counts, double previous, double& quiet) {
        quiet = counts == 0 ? quiet + elapsed : 0;
        if (quiet >= 0.022) return 0.0;
        if (counts * previous < 0) previous = 0;
        const double rate = counts * (0.002 * sensitivity) / elapsed;
        return std::clamp(previous + weight * (rate - previous), -1.0, 1.0);
      };
      g.stick_x = aim(motion.dx, g.stick_x, g.quiet_x);
      g.stick_y = aim(motion.dy * (invert ? 1.0 : -1.0), g.stick_y, g.quiet_y);
    } else {
      mouse_stick(0.02 * bfbc2::ReadSetting<double>("bfbc2.bfbc2_vehicle_mouse_sensitivity", 1.0), invert);
    }

    const double forward = flies ? held[aClimb] : uav ? held[aUavUp] : held[aForward];
    const double back = flies ? held[aDescend] : uav ? held[aUavDown] : held[aBack];
    const double steer = flies ? double(held[aYawRight]) - double(held[aYawLeft])
                               : double(held[aRight]) - double(held[aLeft]);
    // A helicopter's pilot: the pad rolls it with the left stick (yaw and pitch on the right, climb and descend on
    // the triggers). On the PC the mouse is its cyclic, pitch and roll; W and S climb and descend, A and D yaw. What
    // else the pilot's layout reads from one of these axes (it strafes with the pitch's) goes with that axis.
    std::array<double, 8> values{};
    std::array<bool, 8> written{}, aims{};
    for (uint32_t c = 0; c < 8; ++c) {
      if (g.node[c] == kUndefined) continue;
      const Node node = NodeOf(g.node[c]);
      // The soldier's layout at a mounted gun: nothing there walks.
      if (role == kGunner && seat.mounted && node.family != kRightX && node.family != kRightY && c != kFire) continue;
      double v = 0;
      switch (c) {
        case kThrottle: v = forward - (g.node[kBrake] != kUndefined ? 0.0 : back); break;
        case kStrafe:
          v = !flies ? steer : node.family == kRightY ? g.stick_y : node.family == kLeftX ? g.stick_x : steer;
          break;
        case kBrake: v = back; break;
        case kHandBrake: v = held[aHandBrake]; break;
        case kFire: v = held[aFire]; break;
        default:  // yaw, pitch, roll
          if (flies) {
            v = c == kRoll ? g.stick_x : c == kPitch ? g.stick_y : steer;
            break;
          }
          v = node.family == kRightX ? g.stick_x
            : node.family == kRightY ? g.stick_y
            : node.family == kLeftY  ? double(held[aForward]) - double(held[aBack])
                                     : steer;
          break;
      }
      if (node.half) v = std::max(0.0, v * node.half);
      values[c] = v;
      written[c] = true;
      aims[c] = follows && c >= kYaw && c <= kRoll && (node.family == kRightX || node.family == kRightY);
    }
    // The game puts the pad's curves on what it reads here, one after the other: back through them for the mouse.
    for (size_t i = follows ? curves.size() : 0; i-- > 0;) {
      const Curve& curve = curves[i];
      double size = 0;
      for (uint32_t c : curve.inputs) {
        const double v = c < 8 ? std::abs(values[c]) : 0;
        size = curve.square ? std::hypot(size, v) : std::max(size, v);
      }
      if (size < 1e-6 || size >= 1) continue;
      const double part = curve.Before(size) / size;
      for (uint32_t c : curve.inputs) {
        if (c < 8 && aims[c]) values[c] *= part;
      }
    }
    for (uint32_t c = 0; c < 8; ++c) {
      if (written[c]) analog(c, values[c]);
    }
  }
  // A seat where the soldier aims his own weapon: his keys are the on-foot ones (the keyboard pad is off here, so
  // they are written as on foot), the mouse stays his aim's.
  if (soldier_aims) {
    if (!look()) g.stick_x = g.stick_y = 0;
    for (uint32_t c = 8; c < kConcepts; ++c) {
      // Number keys belong to seats here, even when firing a personal weapon.
      if (c == kChangeEntry || c == kChangeVehicle) continue;
      if (seat_key && (c == kSwitchWeapon || HasButton(c, 8) || HasButton(c, 9) || HasButton(c, 1))) continue;
      if (c != kZoom && c != kChangePose && g.node[c] != kUndefined) press(c, foot(c));
    }
    personal();
    if (g.node[kFire] != kUndefined && NodeOf(g.node[kFire]).family == kOther) analog(kFire, buttons(kFire));
  } else {
    press(kCountermeasure, held[aCountermeasure]);
    press(kAltFire, held[aAltFire]);
    press(kZoom, held[aZoom]);
    // The secondary mouse button follows the seat's RB specialization.
    // If RB is unassigned, use the available alternate action or zoom.
    // A gunner looks through his sight with it, as the soldier's layout has it on the left trigger.
    if (held[aSecondary] && role == kGunner && g.node[kZoom] != kUndefined) {
      press(kZoom, true);
    } else if (held[aSecondary]) {
      uint32_t secondary = kUndefined;
      for (uint32_t c : {kAltFire, kCountermeasure, kZoom}) {
        if (g.node[c] == kUndefined) continue;
        if (secondary == kUndefined) secondary = c;
        if (HasButton(c, 13)) {
          secondary = c;
          break;
        }
      }
      if (secondary != kUndefined) press(secondary, true);
    }
    press(kReload, held[aReload]);
    press(kToggleCamera, held[aCamera]);
    press(kIngameMenu, held[aMenu]);
    press(kScoreboard, held[aScoreboard]);
    press(kSwitchWeapon, held[aSwitchWeapon]);
    press(kOrder, held[aSpot]);
    press(kSnapView, held[aLookBack]);
  }
  press(kChangeVehicle, held[aExit]);
  press(kChangeEntry, held[aNextSeat] || change_seat);
  (void)memory->Store(state + 0x68, rex::be_u64(bits));
  g.was_held = held;
}
