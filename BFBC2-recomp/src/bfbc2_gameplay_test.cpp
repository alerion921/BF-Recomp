#include "bfbc2_gameplay_test.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <rex/cvar.h>
//#include <rex/graphics/command_processor.h>
#include <rex/system/gpu_plugin.h>
#include <rex/graphics/flags.h>
#include <rex/graphics/graphics_system.h>
#include <rex/graphics/shared_memory.h>
#include <rex/input/input.h>
#include <rex/kernel/xam/input_injection.h>
#include <rex/memory.h>
#include <rex/runtime.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/kernel_state.h>
#include <rex/system/util/object_table.h>
#include <rex/system/xmemory.h>
#include <rex/system/xthread.h>

#ifdef _WIN32
//#include <rex/graphics/d3d12/command_processor.h>
#endif

#include "generated/default/bfbc2_recomp_init.h"

#include "bfbc2_checkpoint_save_gate.h"
#include "bfbc2_guest_memory.h"
#include "bfbc2_intro_skip.h"
#include "bfbc2_normal_menu_gate.h"
#include "bfbc2_storage_result_lookup.h"
#include "bfbc2_stick_script.h"

REXCVAR_DECLARE(std::string, campaign_level);
REXCVAR_DEFINE_BOOL(auto_start_campaign, false, "BFBC2/Debug",
                    "Start the first single-player level after Game initializes");
REXCVAR_DEFINE_BOOL(guest_sampler, false, "BFBC2/Debug",
                    "Sample guest thread call stacks and log hot spots every window");
REXCVAR_DEFINE_INT32(guest_sampler_window_seconds, 10, "BFBC2/Debug",
                     "Seconds per --guest_sampler reporting window")
    .range(1, 120);
REXCVAR_DEFINE_BOOL(guest_physical_memory_trace, false, "BFBC2/Debug",
                    "Periodically log reserved and free guest physical memory");
REXCVAR_DEFINE_INT32(auto_start_campaign_hold_ms, 0, "BFBC2/Debug",
                     "Debug hold on the guest main thread before starting the campaign")
    .range(0, 60000);
REXCVAR_DEFINE_BOOL(friendly_order_trace, false, "BFBC2/Debug",
                    "Trace friendly squad order selection and movement execution");
REXCVAR_DEFINE_BOOL(friendly_position_trace, false, "BFBC2/Debug",
                    "Sample friendly formation positions without navigation probes");
REXCVAR_DEFINE_BOOL(friendly_gpu_write_trace, false, "BFBC2/Debug",
                    "Trace GPU-written pages overlapping friendly formation routes");
REXCVAR_DEFINE_BOOL(gameplay_intro_trace, false, "BFBC2/Debug",
                    "Trace mission cutscene playback and skip input");
REXCVAR_DEFINE_BOOL(auto_skip_mission_intro, false, "BFBC2/Debug",
                    "Skip a recognized mission intro once using Xbox Back");
REXCVAR_DEFINE_INT32(gameplay_gpu_trace_after_intro_ms, 0, "BFBC2/Debug",
                     "Capture one GPU frame this many milliseconds after a confirmed intro skip")
    .range(0, 120000);
REXCVAR_DEFINE_BOOL(auto_start_campaign_storage_user, true, "BFBC2/Debug",
                    "Before --auto_start_campaign, create the storage manager and make "
                    "user 0 the storage user as the skipped frontend would, so "
                    "checkpoints can be saved");
REXCVAR_DEFINE_BOOL(auto_start_campaign_user_login, false, "BFBC2/Debug",
                    "Experimental: create the storage manager through the frontend's "
                    "userLogin handler (memcard setup plus profile load) instead of the "
                    "memcard setup alone; currently deadlocks after the save enumeration");
REXCVAR_DEFINE_STRING(gameplay_call_trace, "", "BFBC2/Debug",
                      "Comma-separated Game function addresses (hex) whose calls through "
                      "the dispatcher (virtual or indirect calls) are logged; "
                      "'ADDR=2/3' logs only calls whose r4 is 2 or 3");
REXCVAR_DEFINE_BOOL(gameplay_memcard_trace, false, "BFBC2/Debug",
                    "Log the frontend's UIMemCard setup call (storage manager creation); "
                    "without --auto_start_campaign, also tap Start until it happens");
REXCVAR_DEFINE_BOOL(gameplay_save_ui_trace, false, "BFBC2/Debug",
                    "Log the frontend object's save components and flags whenever "
                    "they change (hooks its per-frame update)");
REXCVAR_DEFINE_STRING(normal_campaign_flow, "off", "BFBC2/Automation",
                      "Normal Default/Splash/Game frontend flow: off, manual, "
                      "new_game, or continue");
REXCVAR_DEFINE_BOOL(normal_campaign_skip_skippable_videos, true, "BFBC2/Automation",
                    "During a normal automated campaign flow, skip only videos "
                    "whose guest state reports that they are skippable");
REXCVAR_DEFINE_BOOL(normal_campaign_drive_to_checkpoint, false, "BFBC2/Automation",
                    "After entering SP_01 through the normal frontend, drive the "
                    "bounded first-checkpoint route");
REXCVAR_DEFINE_STRING(normal_campaign_status_path, "", "BFBC2/Automation",
                      "Optional JSON status file for the opt-in normal campaign flow");
REXCVAR_DEFINE_STRING(gameplay_dump_game_image, "", "BFBC2/Debug",
                      "Write Game's loaded image (committed pages from 0x82000000) "
                      "to this file once the frontend exists");
REXCVAR_DEFINE_STRING(gameplay_stick_script, "", "BFBC2/Debug",
                      "Timed stick steps after a confirmed intro skip, e.g. "
                      "'ly=32767@40000;ry=-8000@500'");
REXCVAR_DEFINE_INT32(gameplay_stick_script_after_intro_ms, 0, "BFBC2/Debug",
                     "Delay after a confirmed intro skip before --gameplay_stick_script")
    .range(0, 300000);

namespace bfbc2 {
namespace {

constexpr uint32_t kGameUiSingletonAddress = 0x83CA2298;
constexpr uint32_t kCampaignLevelStringAddress = 0x82A1D66C;
constexpr char kDefaultCampaignLevel[] = "Levels/SP_01";
constexpr uint32_t kFriendlyOrderUpdate192Address = 0x832278D0;
constexpr uint32_t kFriendlyOrderUpdate168Address = 0x8322A000;
constexpr uint32_t kFollowPlayerExecutorAddress = 0x832089D0;
constexpr uint32_t kMovementOrderExecutorAddress = 0x83208730;
constexpr uint32_t kRouteOrderExecutorAddress = 0x83208830;
constexpr uint32_t kMoveToOrderFactoryAddress = 0x8321C130;
constexpr uint32_t kFormationRouteSetterAddress = 0x831FE1E8;
constexpr uint32_t kFormationRouteCloneAddress = 0x831E1790;
constexpr uint32_t kFormationRouteCloneCaller = 0x83227AD8;
constexpr uint32_t kFormationRouteDestructorAddress = 0x831D7D80;
constexpr uint32_t kFormationRouteReplacementDestructorCaller = 0x831CD774;
constexpr uint32_t kGoalMoveToRouteClearCaller = 0x83239480;
constexpr uint32_t kFormationActorTransformGetterAddress = 0x831B3348;
constexpr uint32_t kFormationActorTransformGetterCaller = 0x83227B04;
constexpr uint32_t kScheduledBehaviourCaller = 0x83234918;
constexpr uint32_t kScheduledBehaviourStatusAddress = 0x831E7868;
constexpr uint32_t kScheduledIdleStatusAddress = 0x831EB650;
constexpr uint32_t kNavigationSetDestinationAddress = 0x8321D718;
constexpr uint32_t kNavigationUpdateAddress = 0x8321EF80;
constexpr uint32_t kNavigationRequestUpdateAddress = 0x832324A8;
constexpr uint32_t kNavigationSteeringQueryAddress = 0x8343F868;
constexpr uint32_t kNavigationSteeringQueryCaller = 0x8321BAA8;
constexpr uint32_t kNavigationPathQueryAddress = 0x8345D2B0;
constexpr uint32_t kNavigationPathQueryCaller = 0x8343F900;
constexpr uint32_t kNavigationStatusUpdateAddress = 0x8345B880;
constexpr uint32_t kNavigationSearchAddress = 0x83219E38;
constexpr uint32_t kNavigationSearchCaller = 0x83437240;
constexpr uint32_t kNavigationSearchParentQueryAddress = 0x834BAFF0;
constexpr uint32_t kNavigationSearchParentQueryCaller = 0x8342C3C8;
constexpr uint32_t kNavigationGraphLoadAddress = 0x83428738;
constexpr uint32_t kSimulationClockSingletonAddress = 0x836E0574;
constexpr uint32_t kMoveInFormationCreatorAddress = 0x8322A538;
constexpr uint32_t kMoveInFormationScoreAddress = 0x8321B560;
constexpr uint32_t kSquadBehaviourMemberUpdateAddress = 0x832172B8;
constexpr uint32_t kMoveInFormationMemberEnterAddress = 0x8322EE58;
constexpr uint32_t kMoveInFormationMemberExitAddress = 0x8321B660;
constexpr uint32_t kOrderRandomWalkVtable = 0x82A8740C;
constexpr uint32_t kOrderPatrolVtable = 0x82A87438;
constexpr uint32_t kOrderMoveToVtable = 0x82A87464;
constexpr uint32_t kMoveInFormationVtable = 0x82A88024;
constexpr uint32_t kFormationResolverVtable = 0x82A87530;
constexpr uint32_t kFormationRouteVtable = 0x82A857C8;
constexpr uint32_t kEmptyFormationRouteVtable = 0x82A8572C;
constexpr uint32_t kPlanMoveToInfantryVtable = 0x82A898E0;
constexpr uint32_t kNavigationStateVtable = 0x82A87E30;
constexpr uint32_t kCutsceneClockAddress = 0x82EB0718;
constexpr uint32_t kCutsceneInputAddress = 0x82EBDDF8;
constexpr uint32_t kCutsceneUiActionAddress = 0x82DADAF0;
constexpr uint32_t kGamepadUpdateAddress = 0x82CE0068;
constexpr uint32_t kGamepadValueAddress = 0x82CD8AC8;
constexpr uint32_t kClientCutsceneVtable = 0x82A2BCC8;

PPCFunc* g_cutscene_clock = nullptr;
PPCFunc* g_cutscene_input = nullptr;
PPCFunc* g_cutscene_ui_action = nullptr;
PPCFunc* g_gamepad_update = nullptr;
PPCFunc* g_gamepad_value = nullptr;
bool g_cutscene_trace_installed = false;
bool g_cutscene_trace_broken = false;
std::atomic<uint64_t> g_cutscene_clock_calls{0};
std::atomic<uint64_t> g_cutscene_input_calls{0};
std::atomic<uint64_t> g_cutscene_action_bits{UINT64_MAX};
std::atomic<uint64_t> g_cutscene_ui_action_calls{0};
std::atomic<uint64_t> g_intro_back_value_calls{0};
std::mutex g_intro_skip_mutex;
IntroSkipGate g_intro_skip_gate;
rex::kernel::xam::SyntheticInputToken g_intro_input_token = 0;
std::atomic<bool> g_normal_checkpoint_monitor_enabled{false};
std::atomic<bool> g_normal_checkpoint_milestone_seen{false};
std::atomic<bool> g_normal_cutscene_skip_enabled{false};
std::mutex g_intro_gamepad_mutex;
struct IntroGamepadSnapshot {
  uint16_t buttons = 0;
  int16_t lx = 0;
  int16_t ly = 0;
  int16_t rx = 0;
  int16_t ry = 0;

  bool operator==(const IntroGamepadSnapshot&) const = default;
};
std::map<uint32_t, IntroGamepadSnapshot> g_intro_gamepad_snapshots;

struct IntroInputGuardContext {
  uint8_t* base = nullptr;
  uint32_t object = 0;
  uint32_t data = 0;
  uint32_t asset = 0;
};

IntroInputGuardContext g_intro_input_guard;
std::atomic<bool> g_stick_script_allowed{false};

PPCFunc* g_friendly_order_update_192 = nullptr;
PPCFunc* g_friendly_order_update_168 = nullptr;
PPCFunc* g_follow_player_executor = nullptr;
PPCFunc* g_movement_order_executor = nullptr;
PPCFunc* g_route_order_executor = nullptr;
PPCFunc* g_move_to_order_factory = nullptr;
PPCFunc* g_formation_route_setter = nullptr;
PPCFunc* g_formation_route_clone = nullptr;
PPCFunc* g_formation_route_destructor = nullptr;
PPCFunc* g_formation_actor_transform_getter = nullptr;
PPCFunc* g_scheduled_behaviour_status = nullptr;
PPCFunc* g_scheduled_idle_status = nullptr;
PPCFunc* g_navigation_set_destination = nullptr;
PPCFunc* g_navigation_update = nullptr;
PPCFunc* g_navigation_request_update = nullptr;
PPCFunc* g_navigation_steering_query = nullptr;
PPCFunc* g_navigation_path_query = nullptr;
PPCFunc* g_navigation_status_update = nullptr;
PPCFunc* g_navigation_search = nullptr;
PPCFunc* g_probe_point_valid = nullptr;     // 0x832158E0
PPCFunc* g_probe_tile_lookup = nullptr;     // 0x8342E1E8
PPCFunc* g_probe_polygon_contains = nullptr;  // 0x8342D200
PPCFunc* g_navigation_search_parent_query = nullptr;
PPCFunc* g_navigation_graph_load = nullptr;
PPCFunc* g_move_in_formation_creator = nullptr;
PPCFunc* g_move_in_formation_score = nullptr;
PPCFunc* g_squad_behaviour_member_update = nullptr;
PPCFunc* g_move_in_formation_member_enter = nullptr;
PPCFunc* g_move_in_formation_member_exit = nullptr;
bool g_friendly_order_hooks_installed = false;
bool g_friendly_order_hooks_broken = false;
bool g_friendly_position_hook_installed = false;
std::mutex g_friendly_order_trace_mutex;

struct NavigationGateContext {
  uint32_t member = 0;
  uint32_t steering = 0;
};

thread_local NavigationGateContext g_navigation_gate_context;
thread_local bool g_navigation_search_active = false;
thread_local bool g_navigation_search_parent_query_called = false;
std::atomic<uint64_t> g_navigation_steering_query_calls{0};
std::atomic<uint64_t> g_navigation_path_query_calls{0};
std::atomic<uint64_t> g_navigation_status_update_calls{0};
std::atomic<uint64_t> g_navigation_search_calls{0};
std::atomic<uint64_t> g_navigation_graph_load_calls{0};

std::string ReadCutsceneName(uint8_t* base, uint32_t asset) {
  if (!asset) {
    return {};
  }
  const uint32_t begin = REX_LOAD_U32(asset + 12);
  const uint32_t end = REX_LOAD_U32(asset + 16);
  if (!begin || end < begin || end - begin > 128) {
    return {};
  }
  std::string name;
  name.reserve(end - begin);
  for (uint32_t address = begin; address < end; ++address) {
    name += static_cast<char>(REX_LOAD_U8(address));
  }
  return name;
}

bool IsOpeningSceneActive(void* context) noexcept {
  const auto& scene = *static_cast<const IntroInputGuardContext*>(context);
  uint8_t* base = scene.base;
  return base && scene.object && scene.object <= UINT32_MAX - 260 && scene.data &&
         scene.data <= UINT32_MAX - 205 &&
         REX_LOAD_U32(scene.object) == kClientCutsceneVtable &&
         REX_LOAD_U32(scene.object + 12) == scene.data &&
         REX_LOAD_U32(scene.object + 64) == scene.asset &&
         REX_LOAD_U32(scene.object + 68) == 4 &&
         REX_LOAD_U32(scene.object + 256) == UINT32_MAX &&
         REX_LOAD_U8(scene.object + 260) == 0 &&
         REX_LOAD_U8(scene.data + 205) != 0;
}

bool IsStickScriptAllowed(void* context) noexcept {
  return static_cast<const std::atomic<bool>*>(context)->load(std::memory_order_relaxed);
}

void CancelIntroInput() {
  if (g_intro_input_token) {
    rex::kernel::xam::CancelOwnedSyntheticInputSequence(g_intro_input_token);
    g_intro_input_token = 0;
  }
}

void ArmIntroSkip() {
  const std::string level = REXCVAR_GET(campaign_level).empty()
                                ? "SP_01"
                                : REXCVAR_GET(campaign_level);
  std::lock_guard lock(g_intro_skip_mutex);
  if (!g_intro_skip_gate.Arm(level, IntroSkipGate::Clock::now())) {
    REXLOG_ERROR("[IntroSkip] no verified opening scene for {}; no input will be sent", level);
    return;
  }
  REXLOG_INFO("[IntroSkip] armed for {} opening scene '{}'", level,
              g_intro_skip_gate.expected_scene());
}

bool UpdateIntroSkip(bool stopping) {
  std::lock_guard lock(g_intro_skip_mutex);
  const auto phase = g_intro_skip_gate.phase();
  if (stopping) {
    if (g_intro_skip_gate.Cancel()) {
      CancelIntroInput();
    }
    if (phase == IntroSkipGate::Phase::kWaiting ||
        phase == IntroSkipGate::Phase::kInputQueued) {
      REXLOG_WARN("[IntroSkip] test ended before the opening skip was confirmed");
    }
    return true;
  }
  const auto timeout = g_intro_skip_gate.Expire(IntroSkipGate::Clock::now());
  if (timeout == IntroSkipGate::Timeout::kIntroNotFound) {
    REXLOG_ERROR("[IntroSkip] timed out waiting for the recognized opening scene");
    return true;
  }
  if (timeout == IntroSkipGate::Timeout::kSkipUnconfirmed) {
    CancelIntroInput();
    REXLOG_ERROR("[IntroSkip] Back was queued but the opening skip was not confirmed");
    return true;
  }
  return g_intro_skip_gate.phase() == IntroSkipGate::Phase::kConfirmed ||
         g_intro_skip_gate.phase() == IntroSkipGate::Phase::kFailed;
}

// Plays --gameplay_stick_script after a confirmed intro skip. The guest polls
// input many times per frame, so each step holds the longest owned sequence
// and is cancelled by time. Returns false if the test is stopping.
template <typename WaitOrStop>
bool RunStickScript(WaitOrStop& wait_or_stop) {
  const auto steps = ParseStickScript(REXCVAR_GET(gameplay_stick_script));
  if (!steps) {
    REXLOG_ERROR("[StickScript] cannot parse '{}'", REXCVAR_GET(gameplay_stick_script));
    return true;
  }
  {
    std::lock_guard lock(g_intro_skip_mutex);
    if (g_intro_skip_gate.phase() != IntroSkipGate::Phase::kConfirmed) {
      REXLOG_ERROR("[StickScript] not started: the opening skip was not confirmed");
      return true;
    }
  }
  if (wait_or_stop(
          std::chrono::milliseconds(REXCVAR_GET(gameplay_stick_script_after_intro_ms)))) {
    return false;
  }
  g_stick_script_allowed.store(true, std::memory_order_relaxed);
  for (size_t index = 0; index < steps->size(); ++index) {
    const StickScriptStep& step = (*steps)[index];
    rex::kernel::xam::SyntheticInputToken token = 0;
    if (step.buttons || step.lx || step.ly || step.rx || step.ry) {
      rex::kernel::xam::SyntheticInputStep hold[16]{};
      for (auto& entry : hold) {
        entry.poll_count = UINT32_MAX;
        entry.buttons = step.buttons;
        entry.thumb_lx = step.lx;
        entry.thumb_ly = step.ly;
        entry.thumb_rx = step.rx;
        entry.thumb_ry = step.ry;
      }
      token = rex::kernel::xam::TryQueueOwnedSyntheticInputSequence(
          hold, std::size(hold), 0, &IsStickScriptAllowed, &g_stick_script_allowed);
      if (!token) {
        REXLOG_ERROR("[StickScript] step {} skipped: synthetic input is busy", index);
      }
    }
    REXLOG_INFO("[StickScript] step {} bt={} lx={} ly={} rx={} ry={} for {} ms", index,
                step.buttons, step.lx, step.ly, step.rx, step.ry, step.milliseconds);
    const bool stopped = wait_or_stop(std::chrono::milliseconds(step.milliseconds));
    if (token) {
      rex::kernel::xam::CancelOwnedSyntheticInputSequence(token);
    }
    if (stopped) {
      g_stick_script_allowed.store(false, std::memory_order_relaxed);
      return false;
    }
  }
  g_stick_script_allowed.store(false, std::memory_order_relaxed);
  REXLOG_INFO("[StickScript] finished {} steps", steps->size());
  return true;
}

// Game's storage manager (vtable 0x82AF36F0), created by sub_83516D98 into
// the holder at 0x83CF1730 + 8 from UIMemCard's setup. Slot 4 (sub_8350E680)
// sets the active storage user at 0x8364D67C; storage operations do nothing
// while it is -1. --auto_start_campaign skips the frontend that does both.
constexpr uint32_t kStorageManagerPointerAddress = 0x83CF1738;
constexpr uint32_t kStorageManagerVtable = 0x82AF36F0;
constexpr uint32_t kStorageActiveUserAddress = 0x8364D67C;
constexpr uint32_t kStorageSetActiveUserSlot = 4;

void SetStorageUser(rex::Runtime* runtime, rex::runtime::FunctionDispatcher* dispatcher,
                    uint32_t user_index) {
  auto* memory = runtime->memory();
  const uint32_t manager = *memory->TranslateVirtual<rex::be<uint32_t>*>(
      kStorageManagerPointerAddress);
  const uint32_t before = *memory->TranslateVirtual<rex::be<uint32_t>*>(
      kStorageActiveUserAddress);
  if (!manager ||
      *memory->TranslateVirtual<rex::be<uint32_t>*>(manager) != kStorageManagerVtable) {
    REXLOG_ERROR("[Storage] no storage manager at 0x{:08X} (pointer 0x{:08X})",
                 kStorageManagerPointerAddress, manager);
    return;
  }
  const uint32_t set_active_user = *memory->TranslateVirtual<rex::be<uint32_t>*>(
      kStorageManagerVtable + kStorageSetActiveUserSlot * 4);
  uint64_t arguments[] = {manager, user_index};
  auto* current_thread = rex::system::XThread::GetCurrentThread();
  dispatcher->Execute(current_thread->thread_state(), set_active_user, arguments,
                      std::size(arguments));
  const uint32_t after = *memory->TranslateVirtual<rex::be<uint32_t>*>(
      kStorageActiveUserAddress);
  REXLOG_INFO("[Storage] active storage user {} -> {} (manager 0x{:08X})", int32_t(before),
              int32_t(after), manager);
}

// Creates the storage manager as the skipped frontend would. By default it
// runs the frontend's memcard setup, sub_82F0D120(frontend): unless
// Client.IsBeta it stores a new UIMemCard at frontend+0x41B2C (the component
// the save UI and checkpoints use) and runs its slot 3 setup with the wide
// title name and the SAVEDATA_CPOINT and SAVEDATA_PROFILE save types. That
// alone leaves the UIMemCard idle (state -1) and checkpoints are not written.
// --auto_start_campaign_user_login instead runs the whole userLogin handler
// (sub_82F14878, a secondary-vtable slot whose this is frontend+0x4196C):
// the setup, then Settings/GameSettings through the profile manager, the
// SAVEDATA_PROFILE storage request (sub_82F11E70), the userLogin event and
// the frontend's logged-in flag. It reaches storage but then deadlocks.
constexpr uint32_t kFrontendMemCardSetupAddress = 0x82F0D120;
constexpr uint32_t kFrontendUserLoginAddress = 0x82F14878;
constexpr uint32_t kFrontendUserLoginThisOffset = 0x4196C;
constexpr uint32_t kFrontendMemCardOffset = 0x41B2C;
constexpr uint32_t kMessageManagerAddress = 0x836510A0;

bool CreateStorageManager(rex::Runtime* runtime, rex::runtime::FunctionDispatcher* dispatcher,
                          uint32_t frontend) {
  auto* memory = runtime->memory();
  auto load = [memory](uint32_t address) -> uint32_t {
    return *memory->TranslateVirtual<rex::be<uint32_t>*>(address);
  };
  if (load(kStorageManagerPointerAddress)) {
    REXLOG_INFO("[Storage] storage manager already exists");
    return true;
  }
  auto* thread_state = rex::system::XThread::GetCurrentThread()->thread_state();
  if (REXCVAR_GET(auto_start_campaign_user_login)) {
    uint64_t arguments[] = {frontend + kFrontendUserLoginThisOffset};
    dispatcher->Execute(thread_state, kFrontendUserLoginAddress, arguments,
                        std::size(arguments));
  } else {
    uint64_t arguments[] = {frontend};
    dispatcher->Execute(thread_state, kFrontendMemCardSetupAddress, arguments,
                        std::size(arguments));
  }
  const uint32_t memcard = load(frontend + kFrontendMemCardOffset);
  const uint32_t manager = load(kStorageManagerPointerAddress);
  // Message manager (sub_82B7E338) listener list for category 2, which the
  // setup registers UIMemCard+100 into: entry count at +72 + 2 * 28 + 20.
  REXLOG_INFO("[Storage] category 2 listeners: {}", load(kMessageManagerAddress + 148));
  REXLOG_INFO("[Storage] frontend 0x{:08X} UIMemCard 0x{:08X} -> manager 0x{:08X}", frontend,
              memcard, manager);
  return manager != 0;
}

// Writes the committed guest pages of Game's image range, with gaps zero
// filled, so research tools can read its decompressed code and data.
void DumpGameImage(rex::Runtime* runtime, const std::string& path) {
  constexpr uint32_t kBegin = 0x82000000;
  constexpr uint32_t kEnd = 0x84000000;
  auto* memory = runtime->memory();
  std::vector<uint8_t> image;
  uint32_t address = kBegin;
  uint32_t committed = 0;
  while (address < kEnd) {
    auto* heap = memory->LookupHeap(address);
    rex::memory::HeapAllocationInfo info{};
    if (!heap || !heap->QueryRegionInfo(address, &info) || info.region_size == 0) {
      break;
    }
    const uint32_t size = std::min(info.region_size, kEnd - address);
    image.resize(address - kBegin + size);
    if (info.state & rex::memory::kMemoryAllocationCommit) {
      std::memcpy(image.data() + (address - kBegin),
                  memory->TranslateVirtual<const uint8_t*>(address), size);
      committed += size;
    }
    address += size;
  }
  FILE* file = std::fopen(path.c_str(), "wb");
  if (!file || std::fwrite(image.data(), 1, image.size(), file) != image.size()) {
    REXLOG_ERROR("[ImageDump] cannot write '{}'", path);
  } else {
    REXLOG_INFO("[ImageDump] wrote 0x{:08X}-0x{:08X} ({} committed bytes) to '{}'", kBegin,
                kBegin + uint32_t(image.size()), committed, path);
  }
  if (file) {
    std::fclose(file);
  }
}

// UIMemCard (vtable 0x82A994D8, constructor sub_83338460, 208 bytes) slot 3
// copies its argument {string begin, end, capacity; map at +12} into
// this+104 and this+16, then creates the storage manager from the string
// (this+120 holds the result). Traced to learn what the frontend passes.
constexpr uint32_t kMemCardSetupAddress = 0x833385D0;
constexpr uint32_t kStorageResultNameLookupAddress = 0x8331CF30;
constexpr uint32_t kSplashEntryAddress = 0x82DD0000;
constexpr uint16_t kXInputStart = rex::input::X_INPUT_GAMEPAD_START;
constexpr uint16_t kXInputA = rex::input::X_INPUT_GAMEPAD_A;
constexpr uint32_t kMemCardStateOffset = 136;
PPCFunc* g_memcard_setup = nullptr;
std::atomic<bool> g_memcard_setup_seen{false};
std::atomic<bool> g_memcard_taps_allowed{false};

std::string ReadGuestText(uint8_t* base, uint32_t begin, uint32_t end) {
  std::string text;
  if (!begin || end < begin || end - begin > 256) {
    return text;
  }
  for (uint32_t address = begin; address < end; ++address) {
    const char c = static_cast<char>(REX_LOAD_U8(address));
    text += (c >= 32 && c < 127) ? c : '.';
  }
  return text;
}

void TraceMemCardSetup(PPCContext& ctx, uint8_t* base) {
  const uint32_t self = ctx.r3.u32;
  const uint32_t argument = ctx.r4.u32;
  const uint32_t caller = static_cast<uint32_t>(ctx.lr);
  const uint32_t begin = REX_LOAD_U32(argument);
  const uint32_t end = REX_LOAD_U32(argument + 4);
  const uint32_t map_root = REX_LOAD_U32(argument + 24);
  const uint32_t map_count = REX_LOAD_U32(argument + 32);
  REXLOG_INFO(
      "[MemCard] setup this=0x{:08X} vtable=0x{:08X} caller=0x{:08X} arg=0x{:08X} "
      "name='{}' ({} bytes) map root=0x{:08X} count={} fields +96=0x{:08X} "
      "+100=0x{:08X} +116=0x{:08X}",
      self, REX_LOAD_U32(self), caller, argument, ReadGuestText(base, begin, end), end - begin,
      map_root, map_count, REX_LOAD_U32(self + 96), REX_LOAD_U32(self + 100),
      REX_LOAD_U32(self + 116));
  for (uint32_t offset = 0; offset < 48; offset += 16) {
    REXLOG_INFO("[MemCard]   arg+{:02}: {:08X} {:08X} {:08X} {:08X}", offset,
                REX_LOAD_U32(argument + offset), REX_LOAD_U32(argument + offset + 4),
                REX_LOAD_U32(argument + offset + 8), REX_LOAD_U32(argument + offset + 12));
  }
  g_memcard_setup(ctx, base);
  g_memcard_setup_seen.store(true);
  REXLOG_INFO("[MemCard] setup returned: this+120=0x{:08X} manager 0x{:08X} active user {}",
              REX_LOAD_U32(self + 120), REX_LOAD_U32(kStorageManagerPointerAddress),
              int32_t(REX_LOAD_U32(kStorageActiveUserAddress)));
}

// --gameplay_save_ui_trace: sub_82F211B8 is the frontend object's per-frame
// update (virtual) and calls sub_82EFAE40 with the same object. That raises
// isSavingChanged from byte +0x42588 and from component +0x41B2C's slot 10,
// and sends continueWOSaving when that component's state (+136) is 4 or 7.
// +0x41B28 is a second component, +0x41B40 the profile-settings handler and
// +0x82C44 numDialogs. Logged from the guest thread when any of them change.
constexpr uint32_t kFrontendUpdateAddress = 0x82F211B8;
PPCFunc* g_frontend_update = nullptr;

enum class NormalCampaignFlow {
  kOff,
  kManual,
  kNewGame,
  kContinue,
  kInvalid,
};

NormalCampaignFlow GetNormalCampaignFlow() {
  const std::string& flow = REXCVAR_GET(normal_campaign_flow);
  if (flow == "off") {
    return NormalCampaignFlow::kOff;
  }
  if (flow == "manual") {
    return NormalCampaignFlow::kManual;
  }
  if (flow == "new_game") {
    return NormalCampaignFlow::kNewGame;
  }
  if (flow == "continue") {
    return NormalCampaignFlow::kContinue;
  }
  return NormalCampaignFlow::kInvalid;
}

std::mutex g_normal_campaign_status_mutex;

void WriteNormalCampaignStatus(std::string_view phase, uint32_t frontend = 0,
                               int32_t storage_user = -1,
                               std::string_view failure = {},
                               int32_t memcard_state = -1,
                               int32_t dialogs = -1) {
  const std::string& configured_path = REXCVAR_GET(normal_campaign_status_path);
  if (configured_path.empty()) {
    return;
  }
  std::lock_guard lock(g_normal_campaign_status_mutex);
  const std::filesystem::path path(configured_path);
  std::error_code error;
  if (!path.parent_path().empty()) {
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) {
      REXLOG_ERROR("[NormalFlow] cannot create status directory '{}': {}",
                   path.parent_path().string(), error.message());
      return;
    }
  }
  const std::filesystem::path temporary = path.string() + ".tmp";
  {
    std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
    if (!stream) {
      REXLOG_ERROR("[NormalFlow] cannot write status file '{}'", temporary.string());
      return;
    }
    stream << "{\n"
           << "  \"schema\": 1,\n"
           << "  \"phase\": \"" << phase << "\",\n"
           << "  \"flow\": \"" << REXCVAR_GET(normal_campaign_flow) << "\",\n"
           << "  \"frontend\": \"" << fmt::format("{:08X}", frontend) << "\",\n"
           << "  \"storage_user\": " << storage_user << ",\n"
           << "  \"memcard_state\": " << memcard_state << ",\n"
           << "  \"dialogs\": " << dialogs << ",\n"
           << "  \"failure\": \"" << failure << "\"\n"
           << "}\n";
    stream.flush();
    if (!stream) {
      REXLOG_ERROR("[NormalFlow] cannot flush status file '{}'", temporary.string());
      return;
    }
  }
#ifdef _WIN32
  if (!MoveFileExW(temporary.c_str(), path.c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    REXLOG_ERROR("[NormalFlow] cannot publish status file '{}' (error {})",
                 path.string(), GetLastError());
    std::filesystem::remove(temporary, error);
  }
#else
  std::filesystem::rename(temporary, path, error);
  if (error) {
    REXLOG_ERROR("[NormalFlow] cannot publish status file '{}': {}",
                 path.string(), error.message());
    std::filesystem::remove(temporary, error);
  }
#endif
}

void TraceFrontendUpdate(PPCContext& ctx, uint8_t* base) {
  static uint32_t last[12] = {};
  static uint64_t frames = 0;
  const uint64_t frame = frames++;
  const uint32_t self = ctx.r3.u32;
  if (frame % 30 == 0) {
    const uint32_t first = REX_LOAD_U32(self + 0x41B28);
    const uint32_t second = REX_LOAD_U32(self + 0x41B2C);
    auto vtable = [base](uint32_t object) { return object ? REX_LOAD_U32(object) : 0u; };
    auto state = [base](uint32_t object) { return object ? REX_LOAD_U32(object + 136) : 0u; };
    const uint32_t now[12] = {
        self,
        REX_LOAD_U32(self),
        first,
        vtable(first),
        second,
        vtable(second),
        state(second),
        REX_LOAD_U8(self + 0x42588),
        REX_LOAD_U32(self + 0x82C44),
        REX_LOAD_U32(self + 0x41B40),
        REX_LOAD_U32(0x83CA2298),
        REX_LOAD_U32(kStorageActiveUserAddress),
    };
    if (std::memcmp(now, last, sizeof(now)) != 0) {
      std::memcpy(last, now, sizeof(now));
      REXLOG_INFO(
          "[SaveUi] frame {} frontend 0x{:08X} vtable 0x{:08X} +41B28 0x{:08X} (vt 0x{:08X}) "
          "+41B2C 0x{:08X} (vt 0x{:08X} state {}) +42588 {} numDialogs {} +41B40 0x{:08X} "
          "ui singleton 0x{:08X} storage user {}",
          frame, now[0], now[1], now[2], now[3], now[4], now[5], int32_t(now[6]), now[7],
          int32_t(now[8]), now[9], now[10], int32_t(now[11]));
    }
  }
  g_frontend_update(ctx, base);
}

// --gameplay_call_trace: one trampoline per traced address. Direct calls
// between generated functions bypass the dispatcher and are not seen.
constexpr size_t kMaxTracedCalls = 64;
constexpr uint64_t kTracedCallLogLimit = 40;
struct TracedCall {
  uint32_t address = 0;
  uint64_t r4_mask = 0;  // nonzero: log only calls whose r4 is a set bit
  PPCFunc* original = nullptr;
  std::atomic<uint64_t> calls{0};
};
std::array<TracedCall, kMaxTracedCalls> g_traced_calls;

// Reads a guest word only if its page is committed (0 otherwise).
uint32_t LoadCommittedGuestWord(uint32_t address) {
  auto* memory = rex::Runtime::instance()->memory();
  auto* heap = address >= 0x1000 ? memory->LookupHeap(address) : nullptr;
  rex::memory::HeapAllocationInfo info{};
  if (!heap || !heap->QueryRegionInfo(address & ~3u, &info) ||
      !(info.state & rex::memory::kMemoryAllocationCommit)) {
    return 0;
  }
  return *memory->TranslateVirtual<rex::be<uint32_t>*>(address & ~3u);
}

template <size_t I>
void TraceCall(PPCContext& ctx, uint8_t* base) {
  TracedCall& traced = g_traced_calls[I];
  if (traced.r4_mask && (ctx.r4.u32 >= 64 || !(traced.r4_mask >> ctx.r4.u32 & 1))) {
    traced.original(ctx, base);
    return;
  }
  const uint64_t calls = ++traced.calls;
  if (calls <= kTracedCallLogLimit || calls % 1000 == 0) {
    REXLOG_INFO("[CallTrace] 0x{:08X} r3=0x{:08X} r4=0x{:08X} r5=0x{:08X} r6=0x{:08X} "
                "[r5]=0x{:08X} caller=0x{:08X} calls={}",
                traced.address, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                LoadCommittedGuestWord(ctx.r5.u32), static_cast<uint32_t>(ctx.lr), calls);
  }
  traced.original(ctx, base);
}

template <size_t... I>
constexpr std::array<PPCFunc*, sizeof...(I)> MakeCallTraceTrampolines(
    std::index_sequence<I...>) {
  return {&TraceCall<I>...};
}
constexpr auto kCallTraceTrampolines =
    MakeCallTraceTrampolines(std::make_index_sequence<kMaxTracedCalls>());

void InstallCallTrace(rex::runtime::FunctionDispatcher* dispatcher, const std::string& list) {
  size_t count = 0;
  size_t position = 0;
  while (position < list.size()) {
    const size_t comma = std::min(list.find(',', position), list.size());
    const std::string item = list.substr(position, comma - position);
    position = comma + 1;
    if (item.empty()) {
      continue;
    }
    if (count == kMaxTracedCalls) {
      REXLOG_ERROR("[CallTrace] more than {} addresses; ignoring the rest", kMaxTracedCalls);
      break;
    }
    // "ADDR" or "ADDR=2/3/43": the second form logs only calls whose r4 is
    // one of the listed values (each below 64).
    char* rest = nullptr;
    const uint32_t address = static_cast<uint32_t>(std::strtoul(item.c_str(), &rest, 16));
    TracedCall& traced = g_traced_calls[count];
    traced.address = address;
    traced.r4_mask = 0;
    while (*rest == '=' || *rest == '/') {
      const unsigned long value = std::strtoul(rest + 1, &rest, 10);
      if (value < 64) {
        traced.r4_mask |= uint64_t{1} << value;
      }
    }
    traced.original = dispatcher->GetFunction(address);
    if (!traced.original || !dispatcher->SetFunction(address, kCallTraceTrampolines[count])) {
      REXLOG_ERROR("[CallTrace] cannot hook '{}'", item);
      continue;
    }
    ++count;
  }
  REXLOG_INFO("[CallTrace] hooked {} function(s)", count);
}

void TraceCutsceneClock(PPCContext& ctx, uint8_t* base) {
  if (!REXCVAR_GET(gameplay_intro_trace)) {
    g_cutscene_clock(ctx, base);
    return;
  }
  const uint32_t object = ctx.r3.u32 >= 44 ? ctx.r3.u32 - 44 : 0;
  const bool is_cutscene = object && REX_LOAD_U32(object) == kClientCutsceneVtable;
  const uint32_t data = is_cutscene ? REX_LOAD_U32(object + 12) : 0;
  const uint32_t state = is_cutscene ? REX_LOAD_U32(object + 256) : 0;
  const uint32_t clock_state = is_cutscene ? REX_LOAD_U32(object + 68) : 0;
  const uint8_t blocked = is_cutscene ? REX_LOAD_U8(object + 260) : 0;
  const uint8_t skippable = data ? REX_LOAD_U8(data + 205) : 0;
  const uint32_t asset = is_cutscene ? REX_LOAD_U32(object + 64) : 0;
  g_cutscene_clock(ctx, base);
  if (!is_cutscene) {
    return;
  }
  const uint64_t calls = ++g_cutscene_clock_calls;
  if (calls <= 10 || calls % 120 == 0) {
    REXLOG_INFO(
        "[IntroTrace] clock object=0x{:08X} data=0x{:08X} name='{}' "
        "state={} clock_state={} blocked={} skippable={} seconds={} calls={}",
        object, data, ReadCutsceneName(base, asset), state, clock_state, blocked,
        skippable, ctx.f1.f64, calls);
  }
}

void TraceCutsceneInput(PPCContext& ctx, uint8_t* base) {
  const uint32_t object = ctx.r3.u32 >= 220 ? ctx.r3.u32 - 220 : 0;
  const uint32_t event = ctx.r4.u32;
  const uint32_t action = ctx.r5.u32;
  const uint32_t action_state = ctx.r7.u32;
  const uint32_t caller = static_cast<uint32_t>(ctx.lr);
  const bool is_cutscene = object && REX_LOAD_U32(object) == kClientCutsceneVtable;
  const uint32_t state = is_cutscene ? REX_LOAD_U32(object + 256) : 0;
  const uint64_t action_bits =
      REXCVAR_GET(gameplay_intro_trace) && is_cutscene && event == 31 && action == 45 &&
              action_state
          ? REX_LOAD_U64(action_state + 104)
          : 0;
  const bool normal_checkpoint_monitor =
      g_normal_checkpoint_monitor_enabled.load(std::memory_order_relaxed);
  const bool normal_cutscene_skip =
      g_normal_cutscene_skip_enabled.load(std::memory_order_relaxed);
  const bool manage_cutscene_skip =
      REXCVAR_GET(auto_skip_mission_intro) || normal_cutscene_skip;
  if ((normal_checkpoint_monitor || manage_cutscene_skip) && is_cutscene &&
      event == 31 && action == 45) {
    const uint32_t data = REX_LOAD_U32(object + 12);
    const uint32_t asset = REX_LOAD_U32(object + 64);
    const std::string name = ReadCutsceneName(base, asset);
    const bool skippable = data && REX_LOAD_U8(data + 205) != 0;
    const bool blocked = REX_LOAD_U8(object + 260) != 0;
    const uint32_t playback_state = REX_LOAD_U32(object + 68);
    if (normal_checkpoint_monitor && name == "CS_03" && skippable &&
        !blocked && playback_state == 4 && state == UINT32_MAX &&
        !g_normal_checkpoint_milestone_seen.exchange(
            true, std::memory_order_relaxed)) {
      REXLOG_INFO(
          "[NormalFlow] verified SP_01 checkpoint milestone '{}' "
          "(object 0x{:08X})",
          name, object);
    }
  }
  if (manage_cutscene_skip && is_cutscene && event == 31 && action == 45) {
    std::lock_guard lock(g_intro_skip_mutex);
    if (g_intro_skip_gate.phase() == IntroSkipGate::Phase::kWaiting) {
      const uint32_t data = REX_LOAD_U32(object + 12);
      const uint32_t asset = REX_LOAD_U32(object + 64);
      const std::string name = ReadCutsceneName(base, asset);
      const bool skippable = data && REX_LOAD_U8(data + 205) != 0;
      const bool blocked = REX_LOAD_U8(object + 260) != 0;
      const uint32_t playback_state = REX_LOAD_U32(object + 68);
      if (g_intro_skip_gate.TryQueue(object, name, skippable, blocked,
                                    playback_state, state,
                                    IntroSkipGate::Clock::now())) {
        g_intro_input_guard = {base, object, data, asset};
        const rex::kernel::xam::SyntheticInputStep steps[] = {
            {0, 2}, {rex::input::X_INPUT_GAMEPAD_BACK, 10}, {0, 2}};
        g_intro_input_token = rex::kernel::xam::TryQueueOwnedSyntheticInputSequence(
            steps, std::size(steps), 0, &IsOpeningSceneActive, &g_intro_input_guard);
        if (!g_intro_input_token) {
          g_intro_skip_gate.Cancel();
          if (normal_cutscene_skip) {
            g_normal_cutscene_skip_enabled.store(false,
                                                 std::memory_order_relaxed);
          }
          REXLOG_ERROR("[IntroSkip] cannot queue Xbox Back: synthetic input is busy");
        } else {
          REXLOG_INFO("[IntroSkip] queued one Xbox Back press for '{}' object=0x{:08X}",
                      name, object);
        }
      }
    }
  }
  g_cutscene_input(ctx, base);
  if (is_cutscene) {
    const uint32_t state_after = REX_LOAD_U32(object + 256);
    if (manage_cutscene_skip) {
      std::lock_guard lock(g_intro_skip_mutex);
      if (g_intro_skip_gate.Confirm(object, state, state_after)) {
        CancelIntroInput();
        if (normal_cutscene_skip) {
          g_normal_cutscene_skip_enabled.store(false,
                                               std::memory_order_relaxed);
        }
        REXLOG_INFO("[IntroSkip] opening skip transition confirmed for object=0x{:08X}",
                    object);
      }
    }
    if (!REXCVAR_GET(gameplay_intro_trace)) {
      return;
    }
    const uint64_t calls = ++g_cutscene_input_calls;
    const bool action_bits_changed =
        event == 31 && action == 45 && action_state &&
        g_cutscene_action_bits.exchange(action_bits) != action_bits;
    if (calls <= 20 || state != state_after || action_bits_changed ||
        (event == 18 && action == 27)) {
      REXLOG_INFO(
          "[IntroTrace] input object=0x{:08X} caller=0x{:08X} event={} action={} "
          "action_state=0x{:08X} bits=0x{:016X} "
          "state={}->{} calls={}",
          object, caller, event, action, action_state, action_bits, state, state_after,
          calls);
    }
  }
}

void TraceCutsceneUiAction(PPCContext& ctx, uint8_t* base) {
  if (!REXCVAR_GET(gameplay_intro_trace)) {
    g_cutscene_ui_action(ctx, base);
    return;
  }
  const uint32_t action = ctx.r4.u32;
  const uint64_t calls = ++g_cutscene_ui_action_calls;
  if (calls <= 10 || action == 13 || action == 121) {
    REXLOG_INFO("[IntroTrace] UI action={} calls={}", action, calls);
  }
  g_cutscene_ui_action(ctx, base);
}

void TraceIntroGamepadUpdate(PPCContext& ctx, uint8_t* base) {
  const uint32_t object = ctx.r3.u32;
  g_gamepad_update(ctx, base);
  if (!REXCVAR_GET(gameplay_intro_trace) || !object) {
    return;
  }
  const IntroGamepadSnapshot current{
      .buttons = REX_LOAD_U16(object + 16),
      .lx = static_cast<int16_t>(REX_LOAD_U16(object + 20)),
      .ly = static_cast<int16_t>(REX_LOAD_U16(object + 22)),
      .rx = static_cast<int16_t>(REX_LOAD_U16(object + 24)),
      .ry = static_cast<int16_t>(REX_LOAD_U16(object + 26)),
  };
  std::lock_guard lock(g_intro_gamepad_mutex);
  auto& previous = g_intro_gamepad_snapshots[object];
  if (current != previous) {
    REXLOG_INFO(
        "[IntroTrace] gamepad object=0x{:08X} user_slot={} "
        "buttons=0x{:04X}->0x{:04X} sticks=({},{} {},{})->({},{} {},{})",
        object, REX_LOAD_U32(object + 8), previous.buttons, current.buttons,
        previous.lx, previous.ly, previous.rx, previous.ry, current.lx,
        current.ly, current.rx, current.ry);
    previous = current;
  }
}

void TraceIntroGamepadValue(PPCContext& ctx, uint8_t* base) {
  const uint32_t object = ctx.r3.u32;
  const uint32_t control = ctx.r4.u32;
  const uint32_t caller = static_cast<uint32_t>(ctx.lr);
  const uint32_t action_mask = ctx.r26.u32;
  const uint32_t action_target = ctx.r30.u32;
  g_gamepad_value(ctx, base);
  if (!REXCVAR_GET(gameplay_intro_trace) || control != 9) {
    return;
  }
  const uint64_t calls = ++g_intro_back_value_calls;
  if (calls <= 5 || ctx.f1.f64 != 0.0) {
    REXLOG_INFO(
        "[IntroTrace] Back getter object=0x{:08X} caller=0x{:08X} "
        "target=0x{:08X} mask=0x{:08X} value={} calls={}",
        object, caller, action_target, action_mask, ctx.f1.f64, calls);
  }
}

bool InstallCutsceneTrace(rex::runtime::FunctionDispatcher* dispatcher) {
  if (g_cutscene_trace_installed) {
    return true;
  }
  if (g_cutscene_trace_broken) {
    REXLOG_ERROR("[IntroTrace] a previous hook installation could not be rolled back");
    return false;
  }
  struct Hook {
    uint32_t address;
    PPCFunc* replacement;
    PPCFunc** original;
  };
  const std::array<Hook, 5> hooks{{
      {kCutsceneInputAddress, &TraceCutsceneInput, &g_cutscene_input},
      {kCutsceneClockAddress, &TraceCutsceneClock, &g_cutscene_clock},
      {kCutsceneUiActionAddress, &TraceCutsceneUiAction, &g_cutscene_ui_action},
      {kGamepadUpdateAddress, &TraceIntroGamepadUpdate, &g_gamepad_update},
      {kGamepadValueAddress, &TraceIntroGamepadValue, &g_gamepad_value},
  }};
  const size_t hook_count = REXCVAR_GET(gameplay_intro_trace) ? hooks.size() : 1;
  for (size_t i = 0; i < hook_count; ++i) {
    const Hook& hook = hooks[i];
    *hook.original = dispatcher->GetFunction(hook.address);
    if (!*hook.original) {
      REXLOG_ERROR("[IntroTrace] missing hook target 0x{:08X}", hook.address);
      return false;
    }
  }
  for (size_t i = 0; i < hook_count; ++i) {
    if (!dispatcher->SetFunction(hooks[i].address, hooks[i].replacement)) {
      REXLOG_ERROR("[IntroTrace] could not install hook 0x{:08X}", hooks[i].address);
      for (size_t j = i + 1; j > 0; --j) {
        const Hook& hook = hooks[j - 1];
        if (!dispatcher->SetFunction(hook.address, *hook.original)) {
          REXLOG_ERROR("[IntroTrace] could not restore hook 0x{:08X}", hook.address);
          g_cutscene_trace_broken = true;
        }
      }
      return false;
    }
  }
  g_cutscene_trace_installed = true;
  REXLOG_INFO("[IntroTrace] installed {} cutscene hook(s)", hook_count);
  return true;
}

struct FriendlyOrderManagerTrace {
  uint64_t calls = 0;
  uint32_t members = 0;
};

std::map<uint64_t, FriendlyOrderManagerTrace> g_friendly_order_manager_counts;
std::map<uint32_t, uint32_t> g_friendly_order_modes;

struct FollowPlayerExecutorTrace {
  uint64_t calls = 0;
  uint32_t receiver = 0;
  uint32_t target = 0;
  uint8_t owner_flag = 0;
};

std::map<uint32_t, FollowPlayerExecutorTrace> g_follow_player_executors;

struct MovementOrderExecutorTrace {
  uint64_t calls = 0;
  uint32_t receiver = 0;
  uint32_t execution_context = 0;
  uint32_t target = 0;
};

std::map<uint32_t, MovementOrderExecutorTrace> g_movement_order_executors;
std::map<uint32_t, uint64_t> g_route_order_executors;

struct MoveToOrderFactoryTrace {
  uint64_t calls = 0;
  uint64_t created = 0;
};

std::map<uint64_t, MoveToOrderFactoryTrace> g_move_to_order_factory_calls;

struct FormationRouteSetterTrace {
  uint64_t calls = 0;
  uint32_t target = 0;
  uint32_t caller = 0;
};

std::map<uint32_t, FormationRouteSetterTrace> g_formation_route_setters;
std::map<uint32_t, uint64_t> g_formation_route_clones;
std::map<uint32_t, uint64_t> g_formation_route_replacements;
std::map<uint32_t, uint64_t> g_formation_actor_transforms;

struct FormationPositionTrace {
  uint32_t actor;
  uint32_t controller;
  uint32_t transform;
};

std::map<uint32_t, FormationPositionTrace> g_formation_positions;
uint64_t g_move_in_formation_creator_calls = 0;

struct MoveInFormationScoreTrace {
  uint64_t calls = 0;
  double score = 0.0;
};

std::map<uint32_t, MoveInFormationScoreTrace> g_move_in_formation_scores;

struct MoveInFormationUpdateTrace {
  uint64_t calls = 0;
  uint32_t members = 0;
};

std::map<uint32_t, MoveInFormationUpdateTrace> g_move_in_formation_updates;

struct MoveInFormationMemberTrace {
  std::array<uint64_t, 2> calls{};
  uint32_t slot = 0;
  uint32_t state_owner = 0;
  uint32_t state_member = 0;
  uint32_t mode = 0;
  uint8_t active = 0;
};

std::map<uint64_t, MoveInFormationMemberTrace> g_move_in_formation_members;

struct MoveInFormationPathTrace {
  uint64_t calls = 0;
  std::array<uint32_t, 22> fields{};
};

std::map<uint64_t, MoveInFormationPathTrace> g_move_in_formation_paths;

struct ScheduledBehaviourTrace {
  uint64_t calls = 0;
  uint64_t failures = 0;
  uint32_t last_status = UINT32_MAX;
};

std::map<uint64_t, ScheduledBehaviourTrace> g_scheduled_behaviour_traces;
std::map<uint64_t, uint64_t> g_navigation_trace_counts;

bool IsValidRouteSpan(uint32_t begin, uint32_t end);

struct FriendlyGpuRange {
  uint32_t guest = 0;
  uint32_t first = 0;
  uint32_t last = 0;
  bool valid = false;
};

constexpr std::array<const char*, 5> kFriendlyGpuRangeNames = {
    "formation", "target_route", "target_nodes", "current_route", "current_nodes"};
std::mutex g_friendly_gpu_ranges_mutex;
std::map<uint32_t, std::array<FriendlyGpuRange, 5>> g_friendly_gpu_ranges;
std::map<uint64_t, bool> g_friendly_gpu_reported_ranges;
std::atomic<bool> g_friendly_gpu_trace_active = false;
std::atomic<uint64_t> g_friendly_gpu_writes = 0;
std::atomic<uint64_t> g_friendly_gpu_writes_with_ranges = 0;
std::atomic<uint64_t> g_friendly_gpu_overlaps = 0;
std::atomic<uint64_t> g_friendly_gpu_skipped = 0;
std::atomic<uint64_t> g_friendly_gpu_full_ranges = 0;
rex::graphics::SharedMemory* g_friendly_gpu_shared_memory = nullptr;
rex::graphics::SharedMemory::GlobalWatchHandle g_friendly_gpu_watch = nullptr;

FriendlyGpuRange GetFriendlyGpuRange(rex::memory::Memory* memory, uint32_t guest,
                                     uint32_t length) {
  if (!guest || !length || guest > UINT32_MAX - (length - 1)) {
    return {};
  }
  const uint32_t first = memory->GetPhysicalAddress(guest);
  const uint32_t last = memory->GetPhysicalAddress(guest + length - 1);
  if (first == UINT32_MAX || last == UINT32_MAX || last < first ||
      last - first != length - 1) {
    return {};
  }
  return {guest, first, last, true};
}

void UpdateFriendlyGpuRanges(uint32_t member, uint32_t behaviour, uint32_t target,
                             uint32_t target_vtable, uint32_t target_begin,
                             uint32_t target_end, uint32_t current, uint32_t current_vtable,
                             uint32_t current_begin, uint32_t current_end) {
  if (!g_friendly_gpu_trace_active.load(std::memory_order_relaxed)) {
    return;
  }
  auto* runtime = rex::Runtime::instance();
  if (!runtime || !runtime->memory()) {
    REXLOG_ERROR("[FriendlyGpuMemory] runtime memory is unavailable");
    return;
  }
  auto* memory = runtime->memory();
  constexpr uint32_t kRouteObjectBytes = 1100;
  std::array<FriendlyGpuRange, 5> ranges{};
  ranges[0] = GetFriendlyGpuRange(memory, behaviour, 200);
  if (target_vtable == kFormationRouteVtable) {
    ranges[1] = GetFriendlyGpuRange(memory, target, kRouteObjectBytes);
    if (IsValidRouteSpan(target_begin, target_end) && target_end - target_begin <= 131072) {
      ranges[2] = GetFriendlyGpuRange(memory, target_begin, target_end - target_begin);
    }
  }
  if (current_vtable == kFormationRouteVtable) {
    ranges[3] = GetFriendlyGpuRange(memory, current, kRouteObjectBytes);
    if (IsValidRouteSpan(current_begin, current_end) &&
        current_end - current_begin <= 131072) {
      ranges[4] = GetFriendlyGpuRange(memory, current_begin, current_end - current_begin);
    }
  }
  const std::array<bool, 5> expected = {
      behaviour != 0, target_vtable == kFormationRouteVtable,
      target_vtable == kFormationRouteVtable && target_end > target_begin,
      current_vtable == kFormationRouteVtable,
      current_vtable == kFormationRouteVtable && current_end > current_begin};
  std::array<bool, 5> report{};
  {
    std::lock_guard lock(g_friendly_gpu_ranges_mutex);
    g_friendly_gpu_ranges[member] = ranges;
    for (size_t i = 0; i < ranges.size(); ++i) {
      if (expected[i]) {
        const uint64_t key = (static_cast<uint64_t>(member) << 32) |
                             (static_cast<uint64_t>(i) << 1) | ranges[i].valid;
        report[i] = g_friendly_gpu_reported_ranges.emplace(key, true).second;
      }
    }
  }
  for (size_t i = 0; i < ranges.size(); ++i) {
    if (!report[i]) {
      continue;
    }
    const FriendlyGpuRange& range = ranges[i];
    if (range.valid) {
      REXLOG_INFO(
          "[FriendlyGpuMemory] tracking member=0x{:08X} kind={} guest=0x{:08X} "
          "physical=0x{:08X}-0x{:08X}",
          member, kFriendlyGpuRangeNames[i], range.guest, range.first, range.last);
    } else {
      REXLOG_WARN(
          "[FriendlyGpuMemory] cannot map member=0x{:08X} kind={} to a contiguous "
          "guest physical range",
          member, kFriendlyGpuRangeNames[i]);
    }
  }
}

void TraceFriendlyGpuWrite(const std::unique_lock<std::recursive_mutex>&, void*,
                           uint32_t first, uint32_t last, bool invalidated_by_gpu) {
  if (!invalidated_by_gpu) {
    return;
  }
  g_friendly_gpu_writes.fetch_add(1, std::memory_order_relaxed);
  if (first == 0 && last == rex::graphics::SharedMemory::kBufferSize - 1) {
    g_friendly_gpu_full_ranges.fetch_add(1, std::memory_order_relaxed);
  }

  std::unique_lock lock(g_friendly_gpu_ranges_mutex, std::try_to_lock);
  if (!lock.owns_lock()) {
    g_friendly_gpu_skipped.fetch_add(1, std::memory_order_relaxed);
    return;
  }

  bool has_ranges = false;
  uint64_t overlap = 0;
  for (const auto& [member, ranges] : g_friendly_gpu_ranges) {
    for (size_t i = 0; i < ranges.size(); ++i) {
      const FriendlyGpuRange& range = ranges[i];
      if (!range.valid) {
        continue;
      }
      has_ranges = true;
      if (first > range.last || last < range.first) {
        continue;
      }
      if (!overlap) {
        overlap = g_friendly_gpu_overlaps.fetch_add(1, std::memory_order_relaxed) + 1;
      }
      if (overlap <= 20 || overlap % 300 == 0) {
        REXLOG_INFO(
            "[FriendlyGpuMemory] GPU page overlap event={} gpu_pages=0x{:08X}-0x{:08X} "
            "member=0x{:08X} kind={} guest=0x{:08X} physical=0x{:08X}-0x{:08X}",
            overlap, first, last, member, kFriendlyGpuRangeNames[i], range.guest,
            range.first, range.last);
      }
    }
  }
  if (has_ranges) {
    g_friendly_gpu_writes_with_ranges.fetch_add(1, std::memory_order_relaxed);
  }
}

bool InstallFriendlyGpuWriteTrace(rex::Runtime* runtime) {
#ifdef _WIN32
  auto* graphics =
      dynamic_cast<rex::graphics::GraphicsSystem*>(runtime->graphics_system());
  auto* command_processor =
      graphics ? dynamic_cast<rex::graphics::d3d12::D3D12CommandProcessor*>(
                     graphics->command_processor())
               : nullptr;
  if (!command_processor) {
    REXLOG_ERROR("[FriendlyGpuMemory] tracing requires an initialized D3D12 backend");
    return false;
  }
  g_friendly_gpu_shared_memory = &command_processor->GetSharedMemory();
  g_friendly_gpu_watch =
      g_friendly_gpu_shared_memory->RegisterGlobalWatch(&TraceFriendlyGpuWrite, nullptr);
  if (!g_friendly_gpu_watch) {
    REXLOG_ERROR("[FriendlyGpuMemory] could not register the GPU page-write watcher");
    g_friendly_gpu_shared_memory = nullptr;
    return false;
  }
  g_friendly_gpu_trace_active.store(true, std::memory_order_relaxed);
  REXLOG_INFO("[FriendlyGpuMemory] watching GPU-reported writes at page granularity");
  return true;
#else
  REXLOG_ERROR("[FriendlyGpuMemory] GPU page-write tracing is only available for D3D12");
  return false;
#endif
}

void ShutdownFriendlyGpuWriteTrace() {
  g_friendly_gpu_trace_active.store(false, std::memory_order_relaxed);
  if (g_friendly_gpu_shared_memory && g_friendly_gpu_watch) {
    g_friendly_gpu_shared_memory->UnregisterGlobalWatch(g_friendly_gpu_watch);
    g_friendly_gpu_watch = nullptr;
    g_friendly_gpu_shared_memory = nullptr;
  }
}

const char* MovementOrderName(uint32_t vtable) {
  switch (vtable) {
    case kOrderRandomWalkVtable:
      return "OrderRandomWalk";
    case kOrderPatrolVtable:
      return "OrderPatrol";
    case kOrderMoveToVtable:
      return "OrderMoveTo";
    default:
      return "UnknownMovementOrder";
  }
}

bool IsValidRouteSpan(uint32_t begin, uint32_t end) {
  return end >= begin && ((end - begin) & 31) == 0 &&
         (begin != 0 || end == 0);
}

void TraceMoveInFormationPath(uint8_t* base, uint32_t behaviour, uint32_t member,
                              uint32_t resolver) {
  const uint32_t linked_target = REX_LOAD_U32(resolver + 32);
  const uint32_t leader_ref = REX_LOAD_U32(resolver + 52);
  const uint32_t leader_ref_value = leader_ref ? REX_LOAD_U32(leader_ref) : 0;
  const bool valid_leader_ref = leader_ref_value == 0 || leader_ref_value >= 4;
  const uint32_t leader =
      leader_ref_value >= 4 ? leader_ref_value - 4 :
      linked_target ? REX_LOAD_U32(resolver + 12) : 0;
  const bool leader_resolved =
      valid_leader_ref && (leader_ref_value >= 4 || linked_target != 0);
  const uint32_t member_ref = REX_LOAD_U32(member + 140);
  const uint32_t member_ref_value = member_ref ? REX_LOAD_U32(member_ref) : 0;
  const bool valid_member_ref = member_ref_value == 0 || member_ref_value >= 4;
  const uint32_t member_object = member_ref_value >= 4 ? member_ref_value - 4 : 0;
  const uint32_t actor = member_object ? REX_LOAD_U32(member_object + 4) : 0;
  const uint32_t actor_vtable = actor ? REX_LOAD_U32(actor) : 0;
  const uint32_t actor_transform_getter =
      actor_vtable ? REX_LOAD_U32(actor_vtable + 4) : 0;

  const uint32_t target = REX_LOAD_U32(resolver + 44);
  const uint32_t target_vtable = target ? REX_LOAD_U32(target) : 0;
  const uint32_t target_begin = target ? REX_LOAD_U32(target + 16) : 0;
  const uint32_t target_end = target ? REX_LOAD_U32(target + 20) : 0;
  const bool valid_target_span = IsValidRouteSpan(target_begin, target_end);
  const uint32_t target_nodes = valid_target_span ? (target_end - target_begin) / 32 : 0;
  const uint32_t target_type = target ? REX_LOAD_U32(target + 1096) : UINT32_MAX;
  const uint8_t target_flag = target ? REX_LOAD_U8(target + 1080) : 0;
  const uint32_t target_cursor =
      target && target_vtable == kFormationRouteVtable ? REX_LOAD_U32(target + 1072) : 0;
  const std::array<uint32_t, 3> target_first_bits =
      target && valid_target_span && target_nodes != 0
          ? std::array<uint32_t, 3>{REX_LOAD_U32(target_begin),
                                    REX_LOAD_U32(target_begin + 4),
                                    REX_LOAD_U32(target_begin + 8)}
          : std::array<uint32_t, 3>{};

  const uint32_t controller = REX_LOAD_U32(member + 128);
  const uint32_t controller_first_word = controller ? REX_LOAD_U32(controller) : 0;
  const uint8_t controller_enabled = controller ? REX_LOAD_U8(controller + 80) : 0;
  const uint32_t current = controller ? REX_LOAD_U32(controller + 4) : 0;
  const uint32_t current_vtable = current ? REX_LOAD_U32(current) : 0;
  const uint32_t current_begin = current ? REX_LOAD_U32(current + 16) : 0;
  const uint32_t current_end = current ? REX_LOAD_U32(current + 20) : 0;
  const bool valid_current_span = IsValidRouteSpan(current_begin, current_end);
  const uint32_t current_nodes =
      valid_current_span ? (current_end - current_begin) / 32 : 0;
  const uint32_t current_cursor =
      current && current_vtable == kFormationRouteVtable ? REX_LOAD_U32(current + 1072) : 0;
  const bool valid_current_cursor =
      current && current_vtable == kFormationRouteVtable && valid_current_span &&
      current_cursor >= current_begin && current_cursor <= current_end &&
      ((current_cursor - current_begin) & 31) == 0;
  const uint32_t current_index =
      valid_current_cursor ? (current_cursor - current_begin) / 32 : UINT32_MAX;

  const std::array<uint32_t, 22> fields = {
      leader, member_object, target, target_vtable, target_begin, target_end,
      target_type, target_flag, controller, controller_enabled, current,
      current_vtable, current_begin, current_end, leader_ref_value, linked_target,
      actor, actor_vtable, actor_transform_getter, controller_first_word,
      target_cursor, current_cursor,
  };
  uint64_t calls = 0;
  bool should_log = false;
  {
    std::lock_guard lock(g_friendly_order_trace_mutex);
    const uint64_t key = (static_cast<uint64_t>(behaviour) << 32) | member;
    auto [it, inserted] = g_move_in_formation_paths.try_emplace(key);
    MoveInFormationPathTrace& trace = it->second;
    calls = ++trace.calls;
    should_log = inserted || trace.fields != fields || calls % 300 == 0;
    trace.fields = fields;
  }

  if (should_log) {
    UpdateFriendlyGpuRanges(member, behaviour, target, target_vtable, target_begin, target_end,
                            current, current_vtable, current_begin, current_end);
  }
  if (g_friendly_gpu_trace_active.load(std::memory_order_relaxed) &&
      (calls <= 3 || calls % 300 == 0)) {
    REXLOG_INFO(
        "[FriendlyGpuMemory] GPU write summary member=0x{:08X} path_calls={} "
        "events={} events_with_ranges={} overlaps={} skipped={} full_range={}",
        member, calls, g_friendly_gpu_writes.load(std::memory_order_relaxed),
        g_friendly_gpu_writes_with_ranges.load(std::memory_order_relaxed),
        g_friendly_gpu_overlaps.load(std::memory_order_relaxed),
        g_friendly_gpu_skipped.load(std::memory_order_relaxed),
        g_friendly_gpu_full_ranges.load(std::memory_order_relaxed));
  }

  if (!should_log) {
    return;
  }
  if (!valid_leader_ref || !valid_member_ref || !valid_target_span) {
    REXLOG_ERROR(
        "[FriendlyOrder] invalid MoveInFormation path data behaviour=0x{:08X} "
        "member=0x{:08X} leader_ref_value=0x{:08X} member_ref_value=0x{:08X} "
        "target_span=(0x{:08X},0x{:08X})",
        behaviour, member, leader_ref_value, member_ref_value, target_begin, target_end);
  }
  REXLOG_INFO(
      "[FriendlyOrder] MoveInFormation path behaviour=0x{:08X} member=0x{:08X} "
      "calls={} resolver=0x{:08X} leader=0x{:08X} leader_resolved={} "
      "member_object=0x{:08X} actor=0x{:08X} actor_vtable=0x{:08X} "
      "transform_getter=0x{:08X} "
      "target=0x{:08X} target_vtable=0x{:08X} target_nodes={} target_type={} "
      "target_flag={} target_span_valid={} target_first_bits=({:08X},{:08X},{:08X}) "
      "controller=0x{:08X} controller_first_word=0x{:08X} controller_enabled={} "
      "current=0x{:08X} current_vtable=0x{:08X} current_nodes={} "
      "current_span_valid={} current_cursor_index={} current_cursor_valid={}",
      behaviour, member, calls, resolver, leader, leader_resolved, member_object,
      actor, actor_vtable, actor_transform_getter, target, target_vtable,
      target_nodes, target_type, target_flag, valid_target_span, target_first_bits[0],
      target_first_bits[1], target_first_bits[2], controller, controller_first_word,
      controller_enabled, current, current_vtable, current_nodes, valid_current_span,
      current_index, valid_current_cursor);
}

void TraceFriendlyOrderManager(PPCContext& ctx, uint8_t* base, PPCFunc* original,
                               uint32_t function_address, uint32_t mode_array_offset) {
  const uint32_t manager = ctx.r3.u32;
  original(ctx, base);

  const uint32_t begin = REX_LOAD_U32(manager + 12);
  const uint32_t end = REX_LOAD_U32(manager + 16);
  const uint32_t mode_array = REX_LOAD_U32(manager + mode_array_offset);
  if (end < begin || ((end - begin) & 3) != 0 || end - begin > 4096) {
    REXLOG_ERROR(
        "[FriendlyOrder] invalid member array function=0x{:08X} manager=0x{:08X} "
        "begin=0x{:08X} end=0x{:08X}",
        function_address, manager, begin, end);
    return;
  }

  const uint32_t count = (end - begin) / 4;
  {
    std::lock_guard lock(g_friendly_order_trace_mutex);
    const uint64_t key = (static_cast<uint64_t>(function_address) << 32) | manager;
    auto [it, inserted] = g_friendly_order_manager_counts.try_emplace(key);
    FriendlyOrderManagerTrace& trace = it->second;
    ++trace.calls;
    if (inserted || trace.members != count || trace.calls % 300 == 0) {
      REXLOG_INFO(
          "[FriendlyOrder] manager function=0x{:08X} object=0x{:08X} members={} "
          "mode_array=0x{:08X} vtable=0x{:08X} calls={}",
          function_address, manager, count, mode_array, REX_LOAD_U32(manager),
          trace.calls);
    }
    trace.members = count;
  }

  if (count != 0 && mode_array == 0) {
    REXLOG_ERROR(
        "[FriendlyOrder] null mode array function=0x{:08X} manager=0x{:08X} members={}",
        function_address, manager, count);
    return;
  }

  for (uint32_t entry = begin; entry != end; entry += 4) {
    const uint32_t member = REX_LOAD_U32(entry);
    if (member == 0) {
      REXLOG_ERROR(
          "[FriendlyOrder] null member function=0x{:08X} manager=0x{:08X} entry=0x{:08X}",
          function_address, manager, entry);
      continue;
    }

    const uint32_t slot = REX_LOAD_U32(member + 20);
    if (slot > 4096 || mode_array > UINT32_MAX - slot * 16) {
      REXLOG_ERROR(
          "[FriendlyOrder] invalid slot function=0x{:08X} manager=0x{:08X} "
          "member=0x{:08X} slot={}",
          function_address, manager, member, slot);
      continue;
    }

    const uint32_t state = mode_array + slot * 16;
    const uint32_t mode = REX_LOAD_U32(state + 8);
    const uint32_t source = REX_LOAD_U32(state);
    const uint32_t resolver_object = source ? REX_LOAD_U32(source + 8) : 0;
    const uint32_t resolver_vtable =
        resolver_object ? REX_LOAD_U32(resolver_object) : 0;
    const uint32_t eligibility_function =
        resolver_vtable ? REX_LOAD_U32(resolver_vtable + 0x1C) : 0;
    const uint32_t target_function =
        resolver_vtable ? REX_LOAD_U32(resolver_vtable + 0x20) : 0;
    const uint32_t linked_target =
        resolver_object ? REX_LOAD_U32(resolver_object + 0x20) : 0;
    const uint32_t linked_target_vtable =
        linked_target ? REX_LOAD_U32(linked_target) : 0;
    const uint32_t linked_target_type_function =
        linked_target_vtable ? REX_LOAD_U32(linked_target_vtable + 8) : 0;
    {
      std::lock_guard lock(g_friendly_order_trace_mutex);
      const auto [it, inserted] = g_friendly_order_modes.emplace(state, mode);
      if (inserted || it->second != mode) {
        const uint32_t previous = inserted ? 0 : it->second;
        REXLOG_INFO(
            "[FriendlyOrder] state=0x{:08X} member=0x{:08X} slot={} mode={}->{} "
            "follow_player={} follow_leader_into_vehicle={} source=0x{:08X} "
            "resolver=0x{:08X} vtable=0x{:08X} eligibility=0x{:08X} "
            "target_getter=0x{:08X} linked_target=0x{:08X} "
            "linked_target_vtable=0x{:08X} linked_target_type=0x{:08X}",
            state, member, slot, previous, mode, mode != 1, mode == 3,
            source, resolver_object, resolver_vtable, eligibility_function,
            target_function, linked_target, linked_target_vtable,
            linked_target_type_function);
        it->second = mode;
      }
    }
    if (mode < 1 || mode > 3) {
      REXLOG_ERROR(
          "[FriendlyOrder] unexpected mode function=0x{:08X} manager=0x{:08X} "
          "state=0x{:08X} mode={}",
          function_address, manager, state, mode);
    }
    if (function_address == kFriendlyOrderUpdate192Address &&
        resolver_vtable == kFormationResolverVtable) {
      TraceMoveInFormationPath(base, manager, member, resolver_object);
    }
  }
}

void TraceFriendlyOrderUpdate192(PPCContext& ctx, uint8_t* base) {
  TraceFriendlyOrderManager(ctx, base, g_friendly_order_update_192,
                            kFriendlyOrderUpdate192Address, 192);
}

void TraceFriendlyOrderUpdate168(PPCContext& ctx, uint8_t* base) {
  TraceFriendlyOrderManager(ctx, base, g_friendly_order_update_168,
                            kFriendlyOrderUpdate168Address, 168);
}

void TraceMovementOrderExecutor(PPCContext& ctx, uint8_t* base) {
  const uint32_t order = ctx.r3.u32;
  const uint32_t receiver = ctx.r4.u32;
  const uint32_t execution_context = ctx.r5.u32;
  const uint32_t vtable = REX_LOAD_U32(order);
  const uint32_t behaviour = REX_LOAD_U32(order + 12);
  const uint32_t definition = REX_LOAD_U32(order + 24);
  const uint32_t target = REX_LOAD_U32(order + 48);

  g_movement_order_executor(ctx, base);
  const uint32_t result = ctx.r3.u32;

  uint64_t calls = 0;
  bool should_log = false;
  {
    std::lock_guard lock(g_friendly_order_trace_mutex);
    auto [it, inserted] = g_movement_order_executors.try_emplace(order);
    MovementOrderExecutorTrace& trace = it->second;
    ++trace.calls;
    calls = trace.calls;
    should_log =
        inserted || trace.receiver != receiver ||
        trace.execution_context != execution_context ||
        trace.target != target || calls % 300 == 0;
    trace.receiver = receiver;
    trace.execution_context = execution_context;
    trace.target = target;
  }

  if (should_log) {
    REXLOG_INFO(
        "[FriendlyOrder] movement executor type={} vtable=0x{:08X} "
        "order=0x{:08X} calls={} receiver=0x{:08X} context=0x{:08X} "
        "behaviour=0x{:08X} definition=0x{:08X} "
        "target=0x{:08X} result=0x{:08X}",
        MovementOrderName(vtable), vtable, order, calls, receiver,
        execution_context, behaviour, definition, target, result);
  }
}

void TraceRouteOrderExecutor(PPCContext& ctx, uint8_t* base) {
  const uint32_t order = ctx.r3.u32;
  const uint32_t receiver = ctx.r4.u32;
  const uint32_t execution_context = ctx.r5.u32;
  const uint32_t vtable = REX_LOAD_U32(order);
  const uint32_t begin = REX_LOAD_U32(order + 48);
  const uint32_t end = REX_LOAD_U32(order + 52);
  const bool valid_span = IsValidRouteSpan(begin, end);
  const uint32_t nodes = valid_span ? (end - begin) / 32 : 0;
  const uint32_t route_kind = REX_LOAD_U32(order + 1104);
  const uint8_t route_flag = REX_LOAD_U8(order + 1108);
  const uint32_t receiver_vtable = REX_LOAD_U32(receiver);

  g_route_order_executor(ctx, base);
  const uint32_t installed = receiver_vtable == kFormationResolverVtable
                                 ? REX_LOAD_U32(receiver + 44)
                                 : 0;

  uint64_t calls = 0;
  {
    std::lock_guard lock(g_friendly_order_trace_mutex);
    calls = ++g_route_order_executors[order];
  }
  if (!valid_span) {
    REXLOG_ERROR(
        "[FriendlyOrder] invalid route-order span order=0x{:08X} "
        "begin=0x{:08X} end=0x{:08X}",
        order, begin, end);
  }
  if (calls <= 3 || calls % 300 == 0) {
    REXLOG_INFO(
        "[FriendlyOrder] route-order executor order=0x{:08X} vtable=0x{:08X} "
        "calls={} receiver=0x{:08X} receiver_vtable=0x{:08X} context=0x{:08X} "
        "nodes={} span_valid={} route_kind={} route_flag={} installed=0x{:08X}",
        order, vtable, calls, receiver, receiver_vtable, execution_context,
        nodes, valid_span, route_kind, route_flag, installed);
  }
}

void TraceMoveToOrderFactory(PPCContext& ctx, uint8_t* base) {
  const uint32_t factory = ctx.r3.u32;
  const uint32_t owner = ctx.r4.u32;
  const uint32_t definition = ctx.r5.u32;
  const uint32_t caller = static_cast<uint32_t>(ctx.lr);
  const uint32_t definition_vtable = REX_LOAD_U32(definition);
  const uint32_t type_getter = REX_LOAD_U32(definition_vtable + 8);

  g_move_to_order_factory(ctx, base);
  const uint32_t order = ctx.r3.u32;
  const uint32_t target = order ? REX_LOAD_U32(order + 48) : 0;

  uint64_t calls = 0;
  uint64_t created = 0;
  bool should_log = false;
  {
    std::lock_guard lock(g_friendly_order_trace_mutex);
    const uint64_t key = (static_cast<uint64_t>(type_getter) << 32) | caller;
    auto [it, inserted] = g_move_to_order_factory_calls.try_emplace(key);
    MoveToOrderFactoryTrace& trace = it->second;
    calls = ++trace.calls;
    if (order) {
      ++trace.created;
    }
    created = trace.created;
    should_log = inserted || calls % 300 == 0 ||
                 (order && (created <= 3 || created % 300 == 0));
  }

  if (should_log) {
    REXLOG_INFO(
        "[FriendlyOrder] OrderMoveTo factory caller=0x{:08X} factory=0x{:08X} "
        "owner=0x{:08X} definition=0x{:08X} definition_vtable=0x{:08X} "
        "type_getter=0x{:08X} order=0x{:08X} target=0x{:08X} "
        "calls={} created={}",
        caller, factory, owner, definition, definition_vtable, type_getter,
        order, target, calls, created);
  }
}

void TraceFormationRouteSetter(PPCContext& ctx, uint8_t* base) {
  const uint32_t resolver = ctx.r3.u32;
  const uint32_t target = ctx.r4.u32;
  const uint32_t caller = static_cast<uint32_t>(ctx.lr);
  const uint32_t vtable = REX_LOAD_U32(resolver);
  if (vtable != kFormationResolverVtable) {
    g_formation_route_setter(ctx, base);
    return;
  }
  const uint32_t previous = REX_LOAD_U32(resolver + 44);

  g_formation_route_setter(ctx, base);
  const uint32_t installed = REX_LOAD_U32(resolver + 44);

  uint64_t calls = 0;
  bool should_log = false;
  {
    std::lock_guard lock(g_friendly_order_trace_mutex);
    auto [it, inserted] = g_formation_route_setters.try_emplace(resolver);
    FormationRouteSetterTrace& trace = it->second;
    calls = ++trace.calls;
    should_log = inserted || trace.target != target || trace.caller != caller ||
                 calls % 300 == 0;
    trace.target = target;
    trace.caller = caller;
  }

  if (installed != target) {
    REXLOG_ERROR(
        "[FriendlyOrder] formation route setter installed unexpected target "
        "resolver=0x{:08X} target=0x{:08X} installed=0x{:08X}",
        resolver, target, installed);
  }
  if (should_log) {
    REXLOG_INFO(
        "[FriendlyOrder] formation route setter resolver=0x{:08X} "
        "caller=0x{:08X} calls={} previous=0x{:08X} target=0x{:08X}",
        resolver, caller, calls, previous, target);
  }
}

void TraceFormationRouteClone(PPCContext& ctx, uint8_t* base) {
  const uint32_t caller = static_cast<uint32_t>(ctx.lr);
  if (caller != kFormationRouteCloneCaller) {
    g_formation_route_clone(ctx, base);
    return;
  }

  const uint32_t source = ctx.r3.u32;
  const uint32_t behaviour = ctx.r27.u32;
  const uint32_t member = ctx.r29.u32;
  const uint32_t controller = ctx.r31.u32;
  uint64_t calls = 0;
  {
    std::lock_guard lock(g_friendly_order_trace_mutex);
    calls = ++g_formation_route_clones[controller];
  }
  const bool should_log = calls <= 10 || calls % 300 == 0;
  uint32_t current = 0;
  uint32_t current_vtable = 0;
  uint32_t source_nodes = 0;
  uint32_t current_nodes = 0;
  uint32_t diff_node = UINT32_MAX;
  uint32_t diff_offset = UINT32_MAX;
  uint32_t source_bits = 0;
  uint32_t current_bits = 0;
  bool comparison_valid = false;
  if (should_log) {
    current = REX_LOAD_U32(controller + 4);
    const uint32_t source_vtable = source ? REX_LOAD_U32(source) : 0;
    current_vtable = current ? REX_LOAD_U32(current) : 0;
    if (source_vtable == kFormationRouteVtable &&
        (current_vtable == kFormationRouteVtable ||
         current_vtable == kEmptyFormationRouteVtable)) {
      const uint32_t source_begin = REX_LOAD_U32(source + 16);
      const uint32_t source_end = REX_LOAD_U32(source + 20);
      const uint32_t current_begin = REX_LOAD_U32(current + 16);
      const uint32_t current_end = REX_LOAD_U32(current + 20);
      if (IsValidRouteSpan(source_begin, source_end) &&
          IsValidRouteSpan(current_begin, current_end) &&
          (source_begin & 15) == 0 && (current_begin & 15) == 0) {
        source_nodes = (source_end - source_begin) / 32;
        current_nodes = (current_end - current_begin) / 32;
        comparison_valid = source_nodes <= 4096 && current_nodes <= 4096;
        if (comparison_valid && source_nodes == current_nodes) {
          constexpr std::array<uint32_t, 6> kComparedOffsets = {0, 4, 8, 16, 20, 24};
          for (uint32_t node = 0; node < source_nodes && diff_node == UINT32_MAX; ++node) {
            for (uint32_t offset : kComparedOffsets) {
              const uint32_t left = REX_LOAD_U32(source_begin + node * 32 + offset);
              const uint32_t right = REX_LOAD_U32(current_begin + node * 32 + offset);
              if (left != right) {
                diff_node = node;
                diff_offset = offset;
                source_bits = left;
                current_bits = right;
                break;
              }
            }
          }
        }
      }
    }
    if (!comparison_valid) {
      REXLOG_WARN(
          "[FriendlyOrder] could not compare formation route nodes "
          "source=0x{:08X} source_vtable=0x{:08X} current=0x{:08X} "
          "current_vtable=0x{:08X}",
          source, source_vtable, current, current_vtable);
    }
  }

  g_formation_route_clone(ctx, base);
  const uint32_t copy = ctx.r3.u32;
  if (should_log) {
    REXLOG_INFO(
        "[FriendlyOrder] MoveInFormation route clone behaviour=0x{:08X} "
        "member=0x{:08X} controller=0x{:08X} calls={} source=0x{:08X} "
        "current=0x{:08X} current_vtable=0x{:08X} copy=0x{:08X} comparison_valid={} "
        "source_nodes={} current_nodes={} raw_diff_node={} raw_diff_offset={} "
        "source_bits={:08X} current_bits={:08X}",
        behaviour, member, controller, calls, source, current, current_vtable, copy,
        comparison_valid, source_nodes, current_nodes, diff_node, diff_offset,
        source_bits, current_bits);
  }
}

void TraceFormationRouteDestructor(PPCContext& ctx, uint8_t* base) {
  const uint32_t caller = static_cast<uint32_t>(ctx.lr);
  if (caller != kFormationRouteReplacementDestructorCaller) {
    g_formation_route_destructor(ctx, base);
    return;
  }

  const uint32_t controller = ctx.r31.u32;
  uint64_t calls = 0;
  {
    std::lock_guard lock(g_friendly_order_trace_mutex);
    if (g_formation_route_clones.contains(controller)) {
      calls = ++g_formation_route_replacements[controller];
    }
  }
  if (calls == 0) {
    g_formation_route_destructor(ctx, base);
    return;
  }

  const uint32_t old_route = ctx.r3.u32;
  const uint32_t new_route = ctx.r30.u32;
  const uint32_t old_vtable = REX_LOAD_U32(old_route);
  const uint32_t new_vtable = new_route ? REX_LOAD_U32(new_route) : 0;
  const uint32_t replacement_caller = REX_LOAD_U32(ctx.r1.u32 + 120);
  uint32_t goal = 0;
  uint32_t goal_vtable = 0;
  uint32_t member = 0;
  uint32_t gate_object = 0;
  uint32_t gate_first_word = 0;
  uint32_t gate_word4 = 0;
  uint32_t gate_word8 = 0;
  uint32_t gate_word12 = 0;
  uint32_t gate_value = 0;
  uint32_t task_head = 0;
  uint32_t task = 0;
  uint32_t task_vtable = 0;
  uint32_t task_status_getter = 0;
  uint8_t timer_enabled = 0;
  double timer_deadline = 0.0;
  uint32_t route_type = 0;
  uint32_t clock_getter = 0;
  if (replacement_caller == kGoalMoveToRouteClearCaller) {
    goal = static_cast<uint32_t>(REX_LOAD_U64(ctx.r1.u32 + 104));
    goal_vtable = goal ? REX_LOAD_U32(goal) : 0;
    member = REX_LOAD_U32(controller);
    gate_object = member ? REX_LOAD_U32(member + 160) : 0;
    gate_first_word = gate_object ? REX_LOAD_U32(gate_object) : 0;
    gate_word4 = gate_object ? REX_LOAD_U32(gate_object + 4) : 0;
    gate_word8 = gate_object ? REX_LOAD_U32(gate_object + 8) : 0;
    gate_word12 = gate_object ? REX_LOAD_U32(gate_object + 12) : 0;
    gate_value = gate_object ? REX_LOAD_U32(gate_object + 16) : 0;
    task_head = member ? REX_LOAD_U32(member + 68) : 0;
    if (task_head && task_head != member + 64) {
      task = REX_LOAD_U32(task_head + 16);
      task_vtable = task ? REX_LOAD_U32(task) : 0;
      if (task_vtable >= 0x82A00000 && task_vtable <= 0x83DFFFD0) {
        task_status_getter = REX_LOAD_U32(task_vtable + 40);
      }
    }
    timer_enabled = REX_LOAD_U8(controller + 9);
    timer_deadline = std::bit_cast<double>(REX_LOAD_U64(controller + 72));
    route_type = REX_LOAD_U32(old_route + 1096);
    const uint32_t clock = REX_LOAD_U32(kSimulationClockSingletonAddress);
    const uint32_t clock_vtable = clock ? REX_LOAD_U32(clock) : 0;
    clock_getter = clock_vtable ? REX_LOAD_U32(clock_vtable + 4) : 0;
  }
  g_formation_route_destructor(ctx, base);

  if (calls <= 20 || calls % 300 == 0) {
    REXLOG_INFO(
        "[FriendlyOrder] formation controller route replacement controller=0x{:08X} "
        "calls={} caller=0x{:08X} old=0x{:08X} old_vtable=0x{:08X} "
        "new=0x{:08X} new_vtable=0x{:08X}",
        controller, calls, replacement_caller, old_route, old_vtable, new_route,
        new_vtable);
    if (replacement_caller == kGoalMoveToRouteClearCaller) {
      REXLOG_INFO(
          "[FriendlyOrder] GoalMoveTo route-clear gate controller=0x{:08X} "
          "goal=0x{:08X} goal_vtable=0x{:08X} member=0x{:08X} "
          "gate_object=0x{:08X} gate_words=({:08X},{:08X},{:08X},{:08X}) "
          "gate_value={} task_head=0x{:08X} task=0x{:08X} task_vtable=0x{:08X} "
          "task_status_getter=0x{:08X} "
          "timer_enabled={} "
          "timer_deadline={:.6f} route_type={} clock_getter=0x{:08X}",
          controller, goal, goal_vtable, member, gate_object, gate_first_word,
          gate_word4, gate_word8, gate_word12, gate_value, task_head, task,
          task_vtable, task_status_getter, timer_enabled, timer_deadline,
          route_type, clock_getter);
      if (!goal || !member || !gate_object) {
        REXLOG_ERROR("[FriendlyOrder] incomplete GoalMoveTo route-clear gate data");
      }
    }
  }
}

void TraceFormationActorTransformGetter(PPCContext& ctx, uint8_t* base) {
  const uint32_t caller = static_cast<uint32_t>(ctx.lr);
  if (caller != kFormationActorTransformGetterCaller) {
    g_formation_actor_transform_getter(ctx, base);
    return;
  }

  const uint32_t actor = ctx.r3.u32;
  const uint32_t member_entry = ctx.r26.u32;
  const uint32_t member = member_entry ? REX_LOAD_U32(member_entry) : 0;
  const uint32_t behaviour = ctx.r27.u32;
  const uint32_t controller = ctx.r31.u32;
  g_formation_actor_transform_getter(ctx, base);
  const uint32_t transform = ctx.r3.u32;

  if (!transform || transform > UINT32_MAX - 56) {
    REXLOG_ERROR(
        "[FriendlyOrder] invalid formation actor transform behaviour=0x{:08X} "
        "member=0x{:08X} actor=0x{:08X} transform=0x{:08X}",
        behaviour, member, actor, transform);
    return;
  }

  const std::array<float, 3> translation = {
      std::bit_cast<float>(REX_LOAD_U32(transform + 48)),
      std::bit_cast<float>(REX_LOAD_U32(transform + 52)),
      std::bit_cast<float>(REX_LOAD_U32(transform + 56)),
  };
  const bool finite = std::all_of(translation.begin(), translation.end(),
                                  [](float value) { return std::isfinite(value); });
  uint64_t calls = 0;
  {
    std::lock_guard lock(g_friendly_order_trace_mutex);
    calls = ++g_formation_actor_transforms[actor];
    if (member && controller) {
      g_formation_positions[member] = {actor, controller, transform};
    }
  }
  if (!finite) {
    REXLOG_ERROR(
        "[FriendlyOrder] non-finite formation actor translation "
        "member=0x{:08X} actor=0x{:08X} transform=0x{:08X}",
        member, actor, transform);
  }
  REXLOG_INFO(
      "[FriendlyOrder] MoveInFormation transform behaviour=0x{:08X} "
      "member=0x{:08X} controller=0x{:08X} actor=0x{:08X} calls={} "
      "transform=0x{:08X} translation=({:.4f},{:.4f},{:.4f}) finite={}",
      behaviour, member, controller, actor, calls, transform, translation[0],
      translation[1], translation[2], finite);
}

void TraceScheduledBehaviourStatus(PPCContext& ctx, uint8_t* base, PPCFunc* original,
                                   uint32_t function) {
  if (static_cast<uint32_t>(ctx.lr) != kScheduledBehaviourCaller) {
    original(ctx, base);
    return;
  }

  const uint32_t member = ctx.r30.u32;
  const uint32_t task = ctx.r3.u32;
  const uint32_t controller = member ? REX_LOAD_U32(member + 128) : 0;
  bool tracked = false;
  {
    std::lock_guard lock(g_friendly_order_trace_mutex);
    tracked = g_formation_route_clones.contains(controller);
  }
  if (!tracked || !task) {
    original(ctx, base);
    return;
  }

  const uint32_t task_vtable = REX_LOAD_U32(task);
  const uint32_t task_member = REX_LOAD_U32(task + 4);
  const uint32_t action = REX_LOAD_U32(task + 16);
  const uint32_t action_vtable = action ? REX_LOAD_U32(action) : 0;
  const uint32_t action_status_getter =
      action_vtable >= 0x82A00000 && action_vtable <= 0x83DFFFE0
          ? REX_LOAD_U32(action_vtable + 28)
          : 0;
  const uint32_t gate_object = REX_LOAD_U32(member + 160);
  const uint32_t failures_before = gate_object ? REX_LOAD_U32(gate_object + 16) : 0;

  original(ctx, base);
  const uint32_t status = ctx.r3.u32;
  uint32_t plan_flag = 0;
  uint32_t plan_mode = 0;
  uint32_t plan_phase = 0;
  uint32_t plan_context = 0;
  uint32_t path_state = 0;
  uint32_t path_state_vtable = 0;
  uint32_t path_failure_getter = 0;
  if (status == 2 && action_vtable == kPlanMoveToInfantryVtable) {
    plan_flag = REX_LOAD_U8(action + 112);
    plan_mode = REX_LOAD_U32(action + 96);
    plan_phase = REX_LOAD_U32(action + 132);
    plan_context = REX_LOAD_U32(action + 8);
    path_state = plan_context ? REX_LOAD_U32(plan_context + 16) : 0;
    path_state_vtable = path_state ? REX_LOAD_U32(path_state) : 0;
    if (path_state_vtable >= 0x82A00000 && path_state_vtable <= 0x83DFFFCB) {
      path_failure_getter = REX_LOAD_U32(path_state_vtable + 48);
    }
  }
  uint64_t calls = 0;
  uint64_t failures = 0;
  bool should_log = false;
  {
    std::lock_guard lock(g_friendly_order_trace_mutex);
    const uint64_t key = (static_cast<uint64_t>(member) << 32) | task_vtable;
    ScheduledBehaviourTrace& trace = g_scheduled_behaviour_traces[key];
    calls = ++trace.calls;
    if (status == 2) {
      ++trace.failures;
    }
    failures = trace.failures;
    should_log = calls == 1 || trace.last_status != status ||
                 (status == 2 && (failures <= 20 || failures % 300 == 0)) ||
                 calls % 300 == 0;
    trace.last_status = status;
  }

  if (should_log) {
    REXLOG_INFO(
        "[FriendlyOrder] scheduled behaviour member=0x{:08X} controller=0x{:08X} "
        "task=0x{:08X} task_vtable=0x{:08X} task_member=0x{:08X} "
        "getter=0x{:08X} action=0x{:08X} action_vtable=0x{:08X} "
        "action_status_getter=0x{:08X} status={} calls={} failures={} "
        "counter_before={}",
        member, controller, task, task_vtable, task_member, function, action, action_vtable,
        action_status_getter, status, calls, failures, failures_before);
    if (status == 2 && action_vtable == kPlanMoveToInfantryVtable) {
      REXLOG_INFO(
          "[FriendlyOrder] infantry plan failure member=0x{:08X} plan=0x{:08X} "
          "flag={} mode={} phase={} context=0x{:08X} path_state=0x{:08X} "
          "path_state_vtable=0x{:08X} path_failure_getter=0x{:08X}",
          member, action, plan_flag, plan_mode, plan_phase, plan_context, path_state,
          path_state_vtable, path_failure_getter);
    }
  }
}

void TraceScheduledBehaviour(PPCContext& ctx, uint8_t* base) {
  TraceScheduledBehaviourStatus(ctx, base, g_scheduled_behaviour_status,
                                kScheduledBehaviourStatusAddress);
}

void TraceScheduledIdle(PPCContext& ctx, uint8_t* base) {
  TraceScheduledBehaviourStatus(ctx, base, g_scheduled_idle_status,
                                kScheduledIdleStatusAddress);
}

void TraceNavigationEvent(PPCContext& ctx, uint8_t* base, PPCFunc* original,
                          uint32_t function, bool request_owner) {
  const uint32_t object = ctx.r3.u32;
  const uint32_t caller = static_cast<uint32_t>(ctx.lr);
  const uint32_t navigation = object && request_owner ? REX_LOAD_U32(object + 44) : object;
  if (!navigation || REX_LOAD_U32(navigation) != kNavigationStateVtable) {
    original(ctx, base);
    return;
  }
  const uint32_t member = REX_LOAD_U32(navigation + 12);
  const uint32_t controller = member ? REX_LOAD_U32(member + 128) : 0;
  bool tracked = false;
  {
    std::lock_guard lock(g_friendly_order_trace_mutex);
    tracked = g_formation_route_clones.contains(controller);
  }
  if (!tracked) {
    original(ctx, base);
    return;
  }

  const uint8_t active_before = REX_LOAD_U8(navigation + 80);
  const uint8_t failed_before = REX_LOAD_U8(navigation + 81);
  const uint8_t recent_before = REX_LOAD_U8(navigation + 208);
  const uint32_t mode_before = REX_LOAD_U32(navigation + 32);
  const uint32_t argument = ctx.r4.u32;
  const bool inspect_gate = request_owner && mode_before == 1 && active_before &&
                            !failed_before;
  const uint32_t steering = inspect_gate ? REX_LOAD_U32(object + 32) : 0;
  const uint32_t steering_vtable = steering ? REX_LOAD_U32(steering) : 0;
  const uint32_t status_object = steering ? REX_LOAD_U32(steering + 12) : 0;
  const uint32_t status_vtable = status_object ? REX_LOAD_U32(status_object) : 0;
  const uint32_t controller_config =
      inspect_gate && controller ? REX_LOAD_U32(controller + 4) : 0;
  const int config_gate = controller_config ? REX_LOAD_U8(controller_config + 1080) : -1;
  const NavigationGateContext previous_gate_context = g_navigation_gate_context;
  g_navigation_gate_context = inspect_gate ? NavigationGateContext{member, steering}
                                           : NavigationGateContext{};
  original(ctx, base);
  g_navigation_gate_context = previous_gate_context;
  const uint8_t active_after = REX_LOAD_U8(navigation + 80);
  const uint8_t failed_after = REX_LOAD_U8(navigation + 81);
  const uint8_t recent_after = REX_LOAD_U8(navigation + 208);
  const uint32_t mode_after = REX_LOAD_U32(navigation + 32);
  uint64_t calls = 0;
  {
    std::lock_guard lock(g_friendly_order_trace_mutex);
    const uint64_t key = (static_cast<uint64_t>(navigation) << 32) | function;
    calls = ++g_navigation_trace_counts[key];
  }
  if (calls <= 8 ||
      (calls <= 50 && (failed_before != failed_after || recent_before != recent_after)) ||
      calls % 300 == 0) {
    REXLOG_INFO(
        "[FriendlyOrder] navigation event member=0x{:08X} navigation=0x{:08X} "
        "function=0x{:08X} caller=0x{:08X} object=0x{:08X} argument=0x{:08X} "
        "calls={} active={}->{} failed={}->{} recent={}->{} mode={}->{}",
        member, navigation, function, caller, object, argument, calls, active_before,
        active_after, failed_before, failed_after, recent_before, recent_after,
        mode_before, mode_after);
  }
  if (inspect_gate && failed_after && calls <= 50) {
    const bool steering_vtable_valid =
        steering_vtable >= 0x82A00000 && steering_vtable <= 0x83DFFFE7;
    const bool status_vtable_valid =
        status_vtable >= 0x82A00000 && status_vtable <= 0x83DFFFBB;
    REXLOG_INFO(
        "[FriendlyOrder] navigation failure gate member=0x{:08X} request=0x{:08X} "
        "steering=0x{:08X} vtable=0x{:08X} status_methods=(0x{:08X},0x{:08X}) "
        "status_object=0x{:08X} status_vtable=0x{:08X} status_method=0x{:08X} "
        "controller_config=0x{:08X} config_gate={}",
        member, object, steering, steering_vtable,
        steering_vtable_valid ? REX_LOAD_U32(steering_vtable + 20) : 0,
        steering_vtable_valid ? REX_LOAD_U32(steering_vtable + 24) : 0, status_object,
        status_vtable, status_vtable_valid ? REX_LOAD_U32(status_vtable + 68) : 0,
        controller_config, config_gate);
  }
}

void TraceNavigationSetDestination(PPCContext& ctx, uint8_t* base) {
  TraceNavigationEvent(ctx, base, g_navigation_set_destination,
                       kNavigationSetDestinationAddress, false);
}

void TraceNavigationUpdate(PPCContext& ctx, uint8_t* base) {
  TraceNavigationEvent(ctx, base, g_navigation_update, kNavigationUpdateAddress, false);
}

void TraceNavigationRequestUpdate(PPCContext& ctx, uint8_t* base) {
  TraceNavigationEvent(ctx, base, g_navigation_request_update,
                       kNavigationRequestUpdateAddress, true);
}

bool SafeReadGuestU32(rex::Runtime* runtime, uint32_t guest_address, uint32_t* out);

void TraceNavigationSteeringQuery(PPCContext& ctx, uint8_t* base) {
  const uint32_t steering = ctx.r3.u32;
  if (static_cast<uint32_t>(ctx.lr) != kNavigationSteeringQueryCaller ||
      !g_navigation_gate_context.member ||
      steering != g_navigation_gate_context.steering) {
    g_navigation_steering_query(ctx, base);
    return;
  }
  const uint32_t status_object = REX_LOAD_U32(steering + 12);
  const uint32_t status_vtable = status_object ? REX_LOAD_U32(status_object) : 0;
  const bool status_vtable_valid =
      status_vtable >= 0x82A00000 && status_vtable <= 0x83DFFFB3;
  const int status_before = status_object ? REX_LOAD_U8(status_object + 953) : -1;
  g_navigation_steering_query(ctx, base);
  const int status_after = status_object ? REX_LOAD_U8(status_object + 953) : -1;
  const uint64_t calls = ++g_navigation_steering_query_calls;
  if (calls <= 20) {
    REXLOG_INFO(
        "[FriendlyOrder] navigation steering query member=0x{:08X} steering=0x{:08X} "
        "result={} status_object=0x{:08X} status={}->{} "
        "query_method=0x{:08X} fallback_method=0x{:08X} calls={}",
        g_navigation_gate_context.member, steering, ctx.r3.u32 & 0xFF, status_object,
        status_before, status_after,
        status_vtable_valid ? REX_LOAD_U32(status_vtable + 36) : 0,
        status_vtable_valid ? REX_LOAD_U32(status_vtable + 76) : 0, calls);
  }
}

void TraceNavigationPathQuery(PPCContext& ctx, uint8_t* base) {
  const uint32_t object = ctx.r3.u32;
  const uint32_t steering = g_navigation_gate_context.steering;
  if (static_cast<uint32_t>(ctx.lr) != kNavigationPathQueryCaller ||
      !g_navigation_gate_context.member || !steering || !object ||
      object != REX_LOAD_U32(steering + 12)) {
    g_navigation_path_query(ctx, base);
    return;
  }
  const uint64_t calls = ++g_navigation_path_query_calls;
  if (calls > 20) {
    g_navigation_path_query(ctx, base);
    return;
  }

  const uint32_t argument = ctx.r4.u32;
  const std::array<float, 3> target = {
      std::bit_cast<float>(REX_LOAD_U32(argument + 4)),
      std::bit_cast<float>(REX_LOAD_U32(argument + 8)),
      std::bit_cast<float>(REX_LOAD_U32(argument + 12)),
  };
  const uint32_t vtable = REX_LOAD_U32(object);
  const bool vtable_valid = vtable >= 0x82A00000 && vtable <= 0x83DFFF77;
  const uint32_t component = REX_LOAD_U32(object + 320);
  const uint32_t component_vtable = component ? REX_LOAD_U32(component) : 0;
  const bool component_vtable_valid =
      component_vtable >= 0x82A00000 && component_vtable <= 0x83DFFFE7;
  const uint8_t path_flag_before = REX_LOAD_U8(object + 952);
  const uint8_t component_result_before = REX_LOAD_U8(object + 953);
  const uint32_t fallback_before = REX_LOAD_U32(object + 956);
  const uint32_t mode_before = REX_LOAD_U32(object + 36);
  const uint32_t stage_before = REX_LOAD_U32(object + 100);
  const uint32_t reason_before = REX_LOAD_U32(object + 272);
  g_navigation_path_query(ctx, base);
  const uint8_t path_flag_after = REX_LOAD_U8(object + 952);
  const uint8_t component_result_after = REX_LOAD_U8(object + 953);
  const uint32_t fallback_after = REX_LOAD_U32(object + 956);
  const bool path_checked = path_flag_after && !component_result_after;
  const uint32_t path_state = path_checked ? REX_LOAD_U32(object + 96) : 0;
  uint32_t path_begin = 0;
  uint32_t path_end = 0;
  const bool path_bounds_readable =
      path_state && SafeReadGuestU32(rex::Runtime::instance(), path_state + 440, &path_begin) &&
      SafeReadGuestU32(rex::Runtime::instance(), path_state + 444, &path_end);
  REXLOG_INFO(
      "[FriendlyOrder] navigation path query member=0x{:08X} object=0x{:08X} "
      "result={} target=({},{},{}) path_flag={}->{} component_result={}->{} "
      "fallback={}->{} mode={}->{} solver_stage={}->{} reason={}->{} "
      "path_checked={} path_state=0x{:08X} "
      "path_bounds=(0x{:08X},0x{:08X}) path_bounds_readable={} "
      "component=0x{:08X} component_method=0x{:08X} "
      "update_method=0x{:08X} final_method=0x{:08X} calls={}",
      g_navigation_gate_context.member, object, ctx.r3.u32 & 0xFF, target[0],
      target[1], target[2], path_flag_before, path_flag_after, component_result_before,
      component_result_after, fallback_before, fallback_after, mode_before,
      REX_LOAD_U32(object + 36), stage_before, REX_LOAD_U32(object + 100),
      reason_before, REX_LOAD_U32(object + 272), path_checked, path_state, path_begin,
      path_end, path_bounds_readable, component,
      component_vtable_valid ? REX_LOAD_U32(component_vtable + 20) : 0,
      vtable_valid ? REX_LOAD_U32(vtable + 132) : 0,
      vtable_valid ? REX_LOAD_U32(vtable + 136) : 0, calls);
}

void TraceNavigationStatusUpdate(PPCContext& ctx, uint8_t* base) {
  const uint32_t object = ctx.r3.u32;
  const uint32_t steering = g_navigation_gate_context.steering;
  if (!g_navigation_gate_context.member || !steering || !object ||
      object != REX_LOAD_U32(steering + 12)) {
    g_navigation_status_update(ctx, base);
    return;
  }
  const uint64_t calls = ++g_navigation_status_update_calls;
  if (calls > 20) {
    g_navigation_status_update(ctx, base);
    return;
  }
  const uint32_t caller = static_cast<uint32_t>(ctx.lr);
  const uint32_t mode_before = REX_LOAD_U32(object + 36);
  const uint32_t stage_before = REX_LOAD_U32(object + 100);
  const uint32_t reason_before = REX_LOAD_U32(object + 272);
  const uint32_t status_before = REX_LOAD_U32(object + 956);
  const uint32_t source_index_before = REX_LOAD_U32(object + 168);
  const uint32_t target_index_before = REX_LOAD_U32(object + 172);
  const uint32_t searcher = REX_LOAD_U32(object + 500);
  uint32_t searcher_vtable = 0;
  const bool searcher_readable =
      searcher && SafeReadGuestU32(rex::Runtime::instance(), searcher, &searcher_vtable);
  const bool searcher_vtable_valid =
      searcher_vtable >= 0x82A00000 && searcher_vtable <= 0x83DFFFE7;
  const uint32_t searcher_method =
      searcher_vtable_valid ? REX_LOAD_U32(searcher_vtable + 20) : 0;
  const uint32_t query_handle = REX_LOAD_U32(object + 124);
  const std::array<float, 3> source = {
      std::bit_cast<float>(REX_LOAD_U32(object + 548)),
      std::bit_cast<float>(REX_LOAD_U32(object + 552)),
      std::bit_cast<float>(REX_LOAD_U32(object + 556)),
  };
  const std::array<float, 3> destination = {
      std::bit_cast<float>(REX_LOAD_U32(object + 768)),
      std::bit_cast<float>(REX_LOAD_U32(object + 772)),
      std::bit_cast<float>(REX_LOAD_U32(object + 776)),
  };
  const uint8_t flag_before = REX_LOAD_U8(object + 952);
  const uint8_t request_before = REX_LOAD_U8(object + 136);
  g_navigation_status_update(ctx, base);
  REXLOG_INFO(
      "[FriendlyOrder] navigation status update member=0x{:08X} object=0x{:08X} "
      "caller=0x{:08X} mode={}->{} solver_stage={}->{} reason={}->{} "
      "status={}->{} path_flag={}->{} request_flag={}->{} "
      "indices=(0x{:08X}->0x{:08X},0x{:08X}->0x{:08X}) "
      "searcher=0x{:08X} searcher_readable={} search_method=0x{:08X} "
      "query_handle=0x{:08X} "
      "source=({},{},{}) destination=({},{},{}) calls={}",
      g_navigation_gate_context.member, object, caller, mode_before,
      REX_LOAD_U32(object + 36), stage_before, REX_LOAD_U32(object + 100),
      reason_before, REX_LOAD_U32(object + 272), status_before,
      REX_LOAD_U32(object + 956), flag_before, REX_LOAD_U8(object + 952),
      request_before, REX_LOAD_U8(object + 136), source_index_before,
      REX_LOAD_U32(object + 168), target_index_before, REX_LOAD_U32(object + 172),
      searcher, searcher_readable, searcher_method, query_handle, source[0], source[1],
      source[2], destination[0], destination[1], destination[2], calls);
}

void TraceNavigationGraphLoad(PPCContext& ctx, uint8_t* base) {
  const uint64_t calls = g_navigation_graph_load_calls.fetch_add(1, std::memory_order_relaxed) + 1;
  if (calls > 256) {
    if (calls == 257) {
      REXLOG_WARN("[FriendlyOrder] navigation graph load trace reached its 256-event limit");
    }
    g_navigation_graph_load(ctx, base);
    return;
  }

  rex::Runtime* runtime = rex::Runtime::instance();
  const uint32_t graph = ctx.r3.u32;
  const uint32_t caller = static_cast<uint32_t>(ctx.lr);
  uint32_t vtable = 0;
  uint32_t header = 0;
  uint32_t data = 0;
  uint32_t radius_before = 0;
  const bool graph_readable =
      graph && graph <= UINT32_MAX - 56 && SafeReadGuestU32(runtime, graph, &vtable) &&
      SafeReadGuestU32(runtime, graph + 40, &header) &&
      SafeReadGuestU32(runtime, graph + 44, &data) &&
      SafeReadGuestU32(runtime, graph + 56, &radius_before);
  uint32_t count_before = 0;
  uint32_t input_before = 0;
  const bool count_before_readable =
      graph_readable && header && SafeReadGuestU32(runtime, header, &count_before);
  const bool input_before_readable = graph_readable && data && data <= UINT32_MAX - 20 &&
                                     SafeReadGuestU32(runtime, data + 20, &input_before);

  g_navigation_graph_load(ctx, base);

  uint32_t count_after = 0;
  uint32_t input_after = 0;
  uint32_t radius_after = 0;
  const bool count_after_readable =
      graph_readable && header && SafeReadGuestU32(runtime, header, &count_after);
  const bool input_after_readable = graph_readable && data && data <= UINT32_MAX - 20 &&
                                    SafeReadGuestU32(runtime, data + 20, &input_after);
  const bool radius_after_readable =
      graph_readable && SafeReadGuestU32(runtime, graph + 56, &radius_after);
  REXLOG_INFO(
      "[FriendlyOrder] navigation graph load graph=0x{:08X} vtable=0x{:08X} "
      "caller=0x{:08X} graph_readable={} header=0x{:08X} "
      "count=0x{:08X}->0x{:08X} count_readable={}->{} data=0x{:08X} "
      "input=0x{:08X}->0x{:08X} input_readable={}->{} "
      "radius=0x{:08X}->0x{:08X} radius_value={} radius_after_readable={} calls={}",
      graph, vtable, caller, graph_readable, header, count_before, count_after,
      count_before_readable, count_after_readable, data, input_before, input_after,
      input_before_readable, input_after_readable, radius_before, radius_after,
      std::bit_cast<float>(radius_after), radius_after_readable, calls);
}

void TraceNavigationSearch(PPCContext& ctx, uint8_t* base) {
  const uint32_t searcher = ctx.r3.u32;
  const uint32_t steering = g_navigation_gate_context.steering;
  if (static_cast<uint32_t>(ctx.lr) != kNavigationSearchCaller ||
      !g_navigation_gate_context.member || !steering || !searcher) {
    g_navigation_search(ctx, base);
    return;
  }
  const uint32_t object = REX_LOAD_U32(steering + 12);
  if (!object || searcher != REX_LOAD_U32(object + 500)) {
    g_navigation_search(ctx, base);
    return;
  }
  const uint64_t calls = ++g_navigation_search_calls;
  if (calls > 20) {
    g_navigation_search(ctx, base);
    return;
  }

  rex::Runtime* runtime = rex::Runtime::instance();
  const uint32_t source_index = ctx.r8.u32;
  const uint32_t target_index = ctx.r9.u32;
  if (source_index != object + 168 || target_index != object + 172) {
    REXLOG_WARN(
        "[FriendlyOrder] unexpected navigation search outputs object=0x{:08X} "
        "source=0x{:08X} target=0x{:08X}",
        object, source_index, target_index);
    g_navigation_search(ctx, base);
    return;
  }
  const uint32_t parent = REX_LOAD_U32(searcher + 4);
  uint32_t world = 0;
  uint32_t volumes = 0;
  uint32_t volume_count = 0;
  const bool world_readable = parent && SafeReadGuestU32(runtime, parent + 80, &world);
  const bool volume_count_readable =
      world_readable && world && SafeReadGuestU32(runtime, world + 612, &volumes) &&
      volumes && SafeReadGuestU32(runtime, volumes + 12, &volume_count);
  const uint32_t parent_vtable = parent ? REX_LOAD_U32(parent) : 0;
  const bool parent_vtable_valid =
      parent_vtable >= 0x82A00000 && parent_vtable <= 0x83DFFFCB;
  const uint32_t parent_method =
      parent_vtable_valid ? REX_LOAD_U32(parent_vtable + 52) : 0;
  uint32_t validator = 0;
  uint32_t validator_vtable = 0;
  const bool validator_readable =
      parent && SafeReadGuestU32(runtime, parent + 420, &validator) &&
      validator && SafeReadGuestU32(runtime, validator, &validator_vtable);
  const bool validator_vtable_valid =
      validator_vtable >= 0x82A00000 && validator_vtable <= 0x83DFFFEB;
  const uint32_t validator_method =
      validator_vtable_valid ? REX_LOAD_U32(validator_vtable + 16) : 0;
  uint32_t volume_data = 0;
  const bool volume_data_readable =
      volume_count_readable && SafeReadGuestU32(runtime, volumes + 8, &volume_data);
  uint32_t active_volumes = 0;
  bool volume_scan_complete = volume_data_readable && volume_count <= 64 &&
                              (!volume_count || volume_data) &&
                              static_cast<uint64_t>(volume_data) + 64ull * volume_count <=
                                  0x100000000ull;
  if (volume_scan_complete) {
    for (uint32_t i = 0; i < volume_count; ++i) {
      uint32_t first_word = 0;
      if (!SafeReadGuestU32(runtime, volume_data + 64 * i, &first_word)) {
        volume_scan_complete = false;
        break;
      }
      active_volumes += (first_word >> 24) != 0;
    }
  }
  const uint32_t source_before = REX_LOAD_U32(source_index);
  const uint32_t target_before = REX_LOAD_U32(target_index);
  if (calls <= 3) {
    const uint32_t from = ctx.r4.u32;
    const uint32_t to = ctx.r5.u32;
    REXLOG_INFO(
        "[FriendlyOrder] navigation search geometry member=0x{:08X} from=0x{:08X} "
        "to=0x{:08X} from_pos=({},{},{}) to_pos=({},{},{}) calls={}",
        g_navigation_gate_context.member, from, to,
        std::bit_cast<float>(REX_LOAD_U32(from + 4)),
        std::bit_cast<float>(REX_LOAD_U32(from + 8)),
        std::bit_cast<float>(REX_LOAD_U32(from + 12)),
        std::bit_cast<float>(REX_LOAD_U32(to + 4)),
        std::bit_cast<float>(REX_LOAD_U32(to + 8)),
        std::bit_cast<float>(REX_LOAD_U32(to + 12)), calls);
    if (g_probe_point_valid) {
      for (const uint32_t point : {from + 4, to + 4}) {
        PPCContext probe = ctx;
        probe.r1.u32 = ctx.r1.u32 - 1024;
        probe.r3.u32 = parent;
        probe.r4.u32 = point;
        g_probe_point_valid(probe, base);
        REXLOG_INFO("[FriendlyOrder] probe point_valid(parent=0x{:08X}, 0x{:08X}) -> {} calls={}",
                    parent, point, probe.r3.u32 & 0xFF, calls);
      }
    }
    if (volume_scan_complete) {
      const auto f32 = [base](uint32_t address) {
        return std::bit_cast<float>(REX_LOAD_U32(address));
      };
      for (const uint32_t point : {from + 4, to + 4}) {
        const float px = f32(point), py = f32(point + 4), pz = f32(point + 8);
        for (uint32_t i = 0; i < volume_count; ++i) {
          const uint32_t tile = volume_data + 64 * i + 4;
          if (!REX_LOAD_U8(tile - 4)) continue;
          const float margin = f32(tile + 16), min_x = f32(tile + 20),
                      max_x = f32(tile + 24), min_z = f32(tile + 28),
                      max_z = f32(tile + 32), inverse_cell = f32(tile + 12);
          if (px < min_x - margin || px >= max_x + margin || pz < min_z - margin ||
              pz >= max_z + margin) {
            continue;
          }
          const int32_t columns = static_cast<int32_t>(REX_LOAD_U32(tile + 36));
          const int32_t stride = static_cast<int32_t>(REX_LOAD_U32(tile + 40));
          const uint32_t cells = REX_LOAD_U32(tile + 48);
          const int32_t ix = std::clamp(static_cast<int32_t>((px - min_x) * inverse_cell), 0, columns - 1);
          const int32_t iz = std::clamp(static_cast<int32_t>((pz - min_z) * inverse_cell), 0, stride - 1);
          const uint32_t cell = REX_LOAD_U32(cells + 4 * (ix * stride + iz));
          const uint32_t count = cell ? REX_LOAD_U32(cell) : 0;
          REXLOG_INFO(
              "[FriendlyOrder] navigation point=({},{},{}) tile={} cell=({},{}) "
              "cell=0x{:08X} entries={} calls={}",
              px, py, pz, i, ix, iz, cell, count, calls);
          if (g_probe_tile_lookup) {
            PPCContext probe = ctx;
            probe.r1.u32 = ctx.r1.u32 - 1024;
            probe.r3.u32 = tile;
            probe.r4.u32 = point;
            g_probe_tile_lookup(probe, base);
            REXLOG_INFO("[FriendlyOrder] probe tile_lookup(0x{:08X}) -> 0x{:08X} calls={}",
                        tile, probe.r3.u32, calls);
          }
          for (uint32_t e = 0; e < std::min<uint32_t>(count, 8); ++e) {
            const uint32_t entry = cell + 4 + 12 * e;
            const uint32_t poly = REX_LOAD_U32(entry);
            if (g_probe_polygon_contains) {
              for (const double tolerance : {static_cast<double>(f32(poly + 20)), 5.0}) {
                PPCContext probe = ctx;
                probe.r1.u32 = ctx.r1.u32 - 1024;
                probe.r3.u32 = poly;
                probe.r4.u32 = point;
                probe.f1.f64 = tolerance;
                g_probe_polygon_contains(probe, base);
                REXLOG_INFO(
                    "[FriendlyOrder] probe polygon_contains(0x{:08X}, tol={}) -> {} calls={}",
                    poly, tolerance, probe.r3.u32 & 0xFF, calls);
              }
            }
            std::string words;
            for (uint32_t w = 0; w < 24; ++w) {
              words += fmt::format(" {:08X}", REX_LOAD_U32(poly + 4 * w));
            }
            REXLOG_INFO(
                "[FriendlyOrder] navigation cell entry[{}] poly=0x{:08X} y=[{},{}] "
                "y_ok={} tolerance={} words:{} calls={}",
                e, poly, f32(entry + 4), f32(entry + 8),
                py >= f32(entry + 4) && py <= f32(entry + 8), f32(poly + 20), words, calls);
          }
        }
      }
      for (uint32_t i = 0; i < volume_count; ++i) {
        std::string words;
        for (uint32_t w = 0; w < 16; ++w) {
          words += fmt::format(" {:08X}", REX_LOAD_U32(volume_data + 64 * i + 4 * w));
        }
        REXLOG_INFO("[FriendlyOrder] navigation volume[{}]{} calls={}", i, words, calls);
      }
    }
  }
  const uint32_t search_actor = ctx.r6.u32;
  const uint32_t search_state = ctx.r7.u32;
  const auto dump_state = [base](uint32_t address) {
    std::string words;
    if (!address) return std::string("null");
    for (uint32_t w = 0; w < 8; ++w) {
      words += fmt::format(" {:08X}", REX_LOAD_U32(address + 4 * w));
    }
    return words;
  };
  const std::string state_before = dump_state(search_state);
  const uint32_t actor_vtable = search_actor ? REX_LOAD_U32(search_actor) : 0;
  if (calls == 1 && search_actor) {
    const auto hex_words = [base](uint32_t address, uint32_t count) {
      std::string words;
      for (uint32_t w = 0; w < count; ++w) {
        words += fmt::format(" {:08X}", REX_LOAD_U32(address + 4 * w));
      }
      return words;
    };
    const uint32_t descriptor = REX_LOAD_U32(search_actor + 20);
    REXLOG_INFO("[FriendlyOrder] search actor 0x{:08X} words:{}", search_actor,
                hex_words(search_actor, 24));
    if (descriptor) {
      const uint32_t slots = REX_LOAD_U32(descriptor + 4);
      REXLOG_INFO("[FriendlyOrder] search actor descriptor 0x{:08X} words:{}", descriptor,
                  hex_words(descriptor, 24));
      if (slots) {
        REXLOG_INFO("[FriendlyOrder] search actor slots 0x{:08X} words:{}", slots,
                    hex_words(slots, 24));
      }
    }
  }
  if (calls <= 2 && search_actor) {
    const auto f32 = [base](uint32_t address) {
      return std::bit_cast<float>(REX_LOAD_U32(address));
    };
    const auto call_vtable = [base](PPCContext& ctx, uint32_t target) {
      REX_CALL_INDIRECT_FUNC(target);
    };
    float radius = f32(0x82A00D50);
    bool valid_graphs = true;
    for (uint32_t node = search_actor, n = 0; node && n < 32; node = REX_LOAD_U32(node + 64), ++n) {
      const uint32_t graph = REX_LOAD_U32(node + 20);
      if (!graph || graph > UINT32_MAX - 56) {
        REXLOG_ERROR("[FriendlyOrder] invalid search graph node=0x{:08X} graph=0x{:08X}",
                     node, graph);
        valid_graphs = false;
        break;
      }
      radius = std::max(radius, f32(graph + 56));
    }
    if (valid_graphs) {
      const uint32_t from_ptr = ctx.r4.u32;
      REXLOG_INFO(
          "[FriendlyOrder] search box radius={} center=({},{},{}) calls={}", radius,
          f32(from_ptr + 4), f32(from_ptr + 8), f32(from_ptr + 12), calls);
    }
    uint32_t param = 0xFFFFFFFF;
    const uint32_t descriptor = valid_graphs ? REX_LOAD_U32(search_actor + 20) : 0;
    const uint32_t slots = descriptor ? REX_LOAD_U32(descriptor + 4) : 0;
    for (uint32_t i = 0; slots && i < 4; ++i) {
      if (REX_LOAD_U32(slots + 12 * i + 28) == 2) {
        param = REX_LOAD_U32(slots + 12 * i + 32);
        break;
      }
    }
    if (valid_graphs && param == UINT32_MAX) {
      REXLOG_WARN("[FriendlyOrder] search graph header parameter not found actor=0x{:08X}",
                  search_actor);
    }
    uint32_t index = 0;
    for (uint32_t node = valid_graphs && param != UINT32_MAX ? search_actor : 0;
         node && index < 32;
         node = REX_LOAD_U32(node + 64), ++index) {
      const uint32_t graph = REX_LOAD_U32(node + 20);
      const uint32_t vtable = REX_LOAD_U32(graph);
      PPCContext probe = ctx;
      probe.r1.u32 = ctx.r1.u32 - 1024;
      probe.r3.u32 = graph;
      call_vtable(probe, REX_LOAD_U32(vtable + 16));
      const uint32_t count = probe.r3.u32;
      const uint32_t data = REX_LOAD_U32(graph + 44);
      const uint32_t stride = REX_LOAD_U32(REX_LOAD_U32(graph + 4) + 124);
      std::string header;
      for (uint32_t h = 0; h < 4; ++h) {
        const uint32_t base_header = data + 28 + param;
        const uint32_t idx = (static_cast<uint32_t>(REX_LOAD_U8(base_header + 2 * h)) << 8) |
                             REX_LOAD_U8(base_header + 2 * h + 1);
        const uint32_t pt = data + idx * stride;
        header += fmt::format(" [{}: ({},{},{})]", idx, f32(pt + 4), f32(pt + 8), f32(pt + 12));
      }
      REXLOG_INFO(
          "[FriendlyOrder] search node[{}]=0x{:08X} graph=0x{:08X} vtable=0x{:08X} "
          "count={} data=0x{:08X} stride={} param={} bounds:{} calls={}",
          index, node, graph, vtable, count, data, stride, param, header, calls);
    }
  }
  const bool previous_search_active = g_navigation_search_active;
  const bool previous_parent_query_called = g_navigation_search_parent_query_called;
  g_navigation_search_active = true;
  g_navigation_search_parent_query_called = false;
  g_navigation_search(ctx, base);
  const bool parent_query_called = g_navigation_search_parent_query_called;
  g_navigation_search_active = previous_search_active;
  REXLOG_INFO(
      "[FriendlyOrder] navigation search state member=0x{:08X} actor=0x{:08X} "
      "actor_vtable=0x{:08X} state=0x{:08X} before:{} after:{} calls={}",
      g_navigation_gate_context.member, search_actor, actor_vtable, search_state,
      state_before, dump_state(search_state), calls);
  g_navigation_search_parent_query_called = previous_parent_query_called;
  REXLOG_INFO(
      "[FriendlyOrder] navigation search member=0x{:08X} searcher=0x{:08X} "
      "result={} source_index=0x{:08X}->0x{:08X} target_index=0x{:08X}->0x{:08X} "
      "parent=0x{:08X} parent_method=0x{:08X} parent_probe_applicable={} "
      "parent_query_called={} validator=0x{:08X} validator_readable={} "
      "validator_method=0x{:08X} world=0x{:08X} world_readable={} "
      "volumes=0x{:08X} volume_count={} volume_count_readable={} "
      "active_volumes={} volume_scan_complete={} calls={}",
      g_navigation_gate_context.member, searcher, ctx.r3.u32 & 0xFF, source_before,
      REX_LOAD_U32(source_index), target_before, REX_LOAD_U32(target_index), parent,
      parent_method, parent_method == kNavigationSearchParentQueryAddress,
      parent_query_called, validator, validator_readable, validator_method, world,
      world_readable, volumes, volume_count, volume_count_readable, active_volumes,
      volume_scan_complete, calls);
}

void TraceNavigationSearchParentQuery(PPCContext& ctx, uint8_t* base) {
  if (g_navigation_search_active &&
      static_cast<uint32_t>(ctx.lr) == kNavigationSearchParentQueryCaller) {
    g_navigation_search_parent_query_called = true;
  }
  g_navigation_search_parent_query(ctx, base);
}

void TraceMoveInFormationCreator(PPCContext& ctx, uint8_t* base) {
  g_move_in_formation_creator(ctx, base);
  const uint32_t behaviour = ctx.r3.u32;
  const uint32_t vtable = behaviour ? REX_LOAD_U32(behaviour) : 0;

  uint64_t calls = 0;
  {
    std::lock_guard lock(g_friendly_order_trace_mutex);
    calls = ++g_move_in_formation_creator_calls;
  }
  REXLOG_INFO(
      "[FriendlyOrder] SquadBehaviourMoveInFormation creator calls={} "
      "behaviour=0x{:08X} vtable=0x{:08X}",
      calls, behaviour, vtable);
  if (!behaviour || vtable != kMoveInFormationVtable) {
    REXLOG_ERROR(
        "[FriendlyOrder] MoveInFormation creator returned an unexpected object "
        "behaviour=0x{:08X} vtable=0x{:08X} expected=0x{:08X}",
        behaviour, vtable, kMoveInFormationVtable);
  }
}

void TraceMoveInFormationScore(PPCContext& ctx, uint8_t* base) {
  const uint32_t behaviour = ctx.r3.u32;
  const uint32_t caller = static_cast<uint32_t>(ctx.lr);
  const uint32_t resolver = REX_LOAD_U32(behaviour + 8);

  g_move_in_formation_score(ctx, base);
  const double score = ctx.f1.f64;

  uint64_t calls = 0;
  bool should_log = false;
  {
    std::lock_guard lock(g_friendly_order_trace_mutex);
    auto [it, inserted] = g_move_in_formation_scores.try_emplace(behaviour);
    MoveInFormationScoreTrace& trace = it->second;
    calls = ++trace.calls;
    should_log = inserted || trace.score != score || calls % 300 == 0;
    trace.score = score;
  }

  if (should_log) {
    REXLOG_INFO(
        "[FriendlyOrder] MoveInFormation score behaviour=0x{:08X} "
        "resolver=0x{:08X} caller=0x{:08X} calls={} score={}",
        behaviour, resolver, caller, calls, score);
  }
}

void TraceSquadBehaviourMemberUpdate(PPCContext& ctx, uint8_t* base) {
  const uint32_t behaviour = ctx.r3.u32;
  const uint32_t caller = static_cast<uint32_t>(ctx.lr);
  const uint32_t vtable = REX_LOAD_U32(behaviour);
  if (vtable != kMoveInFormationVtable) {
    g_squad_behaviour_member_update(ctx, base);
    return;
  }

  const uint32_t begin = REX_LOAD_U32(behaviour + 12);
  const uint32_t end = REX_LOAD_U32(behaviour + 16);
  const bool valid_members =
      end >= begin && ((end - begin) & 3) == 0 && end - begin <= 4096;
  const uint32_t members = valid_members ? (end - begin) / 4 : 0;

  g_squad_behaviour_member_update(ctx, base);

  uint64_t calls = 0;
  bool should_log = false;
  {
    std::lock_guard lock(g_friendly_order_trace_mutex);
    auto [it, inserted] = g_move_in_formation_updates.try_emplace(behaviour);
    MoveInFormationUpdateTrace& trace = it->second;
    ++trace.calls;
    calls = trace.calls;
    should_log = inserted || trace.members != members || calls % 300 == 0;
    trace.members = members;
  }

  if (!valid_members) {
    REXLOG_ERROR(
        "[FriendlyOrder] invalid MoveInFormation member array "
        "behaviour=0x{:08X} begin=0x{:08X} end=0x{:08X}",
        behaviour, begin, end);
  } else if (should_log) {
    REXLOG_INFO(
        "[FriendlyOrder] MoveInFormation member update behaviour=0x{:08X} "
        "caller=0x{:08X} calls={} members={}",
        behaviour, caller, calls, members);
  }
}

void TraceMoveInFormationMemberEvent(PPCContext& ctx, uint8_t* base,
                                     PPCFunc* original, bool entering) {
  const uint32_t behaviour = ctx.r3.u32;
  const uint32_t member = ctx.r4.u32;
  const uint32_t caller = static_cast<uint32_t>(ctx.lr);
  const uint32_t slot = REX_LOAD_U32(member + 20);
  original(ctx, base);

  const uint32_t begin = REX_LOAD_U32(behaviour + 192);
  const uint32_t end = REX_LOAD_U32(behaviour + 196);
  const bool valid_state = begin != 0 && end >= begin &&
                           ((end - begin) & 15) == 0 &&
                           end - begin <= 4096 && slot < (end - begin) / 16;
  if (!valid_state) {
    REXLOG_ERROR(
        "[FriendlyOrder] invalid MoveInFormation member state "
        "behaviour=0x{:08X} member=0x{:08X} slot={} begin=0x{:08X} "
        "end=0x{:08X} event={}",
        behaviour, member, slot, begin, end, entering ? "enter" : "exit");
    return;
  }

  const uint32_t state = begin + slot * 16;
  const uint32_t state_owner = REX_LOAD_U32(state);
  const uint32_t state_member = REX_LOAD_U32(state + 4);
  const uint32_t mode = REX_LOAD_U32(state + 8);
  const uint8_t active = REX_LOAD_U8(state + 12);

  if (!entering && g_friendly_gpu_trace_active.load(std::memory_order_relaxed)) {
    std::lock_guard lock(g_friendly_gpu_ranges_mutex);
    g_friendly_gpu_ranges.erase(member);
  }

  uint64_t calls = 0;
  bool should_log = false;
  {
    std::lock_guard lock(g_friendly_order_trace_mutex);
    const uint64_t key = (static_cast<uint64_t>(behaviour) << 32) | member;
    auto [it, inserted] = g_move_in_formation_members.try_emplace(key);
    MoveInFormationMemberTrace& trace = it->second;
    calls = ++trace.calls[entering ? 0 : 1];
    should_log = inserted || calls == 1 || trace.slot != slot ||
                 trace.state_owner != state_owner ||
                 trace.state_member != state_member || trace.mode != mode ||
                 trace.active != active || calls % 300 == 0;
    trace.slot = slot;
    trace.state_owner = state_owner;
    trace.state_member = state_member;
    trace.mode = mode;
    trace.active = active;
  }

  if (should_log) {
    REXLOG_INFO(
        "[FriendlyOrder] MoveInFormation member {} behaviour=0x{:08X} "
        "member=0x{:08X} caller=0x{:08X} calls={} slot={} state=0x{:08X} "
        "state_owner=0x{:08X} state_member=0x{:08X} mode={} active={}",
        entering ? "enter" : "exit", behaviour, member, caller, calls, slot,
        state, state_owner, state_member, mode, active);
  }
}

void TraceMoveInFormationMemberEnter(PPCContext& ctx, uint8_t* base) {
  TraceMoveInFormationMemberEvent(ctx, base, g_move_in_formation_member_enter, true);
}

void TraceMoveInFormationMemberExit(PPCContext& ctx, uint8_t* base) {
  TraceMoveInFormationMemberEvent(ctx, base, g_move_in_formation_member_exit, false);
}

void TraceFollowPlayerExecutor(PPCContext& ctx, uint8_t* base) {
  const uint32_t order = ctx.r3.u32;
  const uint32_t receiver = ctx.r4.u32;
  const uint32_t execution_context = ctx.r5.u32;
  const uint32_t behaviour = REX_LOAD_U32(order + 12);
  const uint32_t owner = REX_LOAD_U32(order + 24);
  const uint32_t target = REX_LOAD_U32(order + 48);
  const uint8_t owner_flag = owner ? REX_LOAD_U8(owner + 259) : 0;

  g_follow_player_executor(ctx, base);
  const uint32_t result = ctx.r3.u32;

  uint64_t calls = 0;
  bool should_log = false;
  {
    std::lock_guard lock(g_friendly_order_trace_mutex);
    auto [it, inserted] = g_follow_player_executors.try_emplace(order);
    FollowPlayerExecutorTrace& trace = it->second;
    ++trace.calls;
    calls = trace.calls;
    should_log = inserted || trace.receiver != receiver || trace.target != target ||
                 trace.owner_flag != owner_flag || calls % 300 == 0;
    trace.receiver = receiver;
    trace.target = target;
    trace.owner_flag = owner_flag;
  }

  if (should_log) {
    REXLOG_INFO(
        "[FriendlyOrder] FollowPlayer executor order=0x{:08X} calls={} "
        "receiver=0x{:08X} context=0x{:08X} behaviour=0x{:08X} "
        "owner=0x{:08X} owner_flag={} target=0x{:08X} result=0x{:08X}",
        order, calls, receiver, execution_context, behaviour, owner, owner_flag, target,
        result);
  }
}

bool InstallFriendlyPositionTrace(rex::runtime::FunctionDispatcher* dispatcher) {
  if (g_friendly_position_hook_installed || g_friendly_order_hooks_installed) {
    return true;
  }
  if (g_friendly_order_hooks_broken) {
    REXLOG_ERROR("[FriendlyOrder] a previous hook installation could not be rolled back");
    return false;
  }
  g_formation_actor_transform_getter =
      dispatcher->GetFunction(kFormationActorTransformGetterAddress);
  if (!g_formation_actor_transform_getter) {
    REXLOG_ERROR("[FriendlyOrder] missing position hook target 0x{:08X}",
                 kFormationActorTransformGetterAddress);
    return false;
  }
  if (!dispatcher->SetFunction(kFormationActorTransformGetterAddress,
                               &TraceFormationActorTransformGetter)) {
    REXLOG_ERROR("[FriendlyOrder] could not install position hook 0x{:08X}",
                 kFormationActorTransformGetterAddress);
    if (!dispatcher->SetFunction(kFormationActorTransformGetterAddress,
                                 g_formation_actor_transform_getter)) {
      REXLOG_ERROR("[FriendlyOrder] could not restore position hook target 0x{:08X}",
                   kFormationActorTransformGetterAddress);
      g_friendly_order_hooks_broken = true;
    } else {
      g_formation_actor_transform_getter = nullptr;
    }
    return false;
  }
  g_friendly_position_hook_installed = true;
  REXLOG_INFO("[FriendlyOrder] sampling formation positions via 0x{:08X} at caller 0x{:08X}",
              kFormationActorTransformGetterAddress, kFormationActorTransformGetterCaller);
  return true;
}

bool InstallFriendlyOrderTrace(rex::runtime::FunctionDispatcher* dispatcher) {
  if (g_friendly_order_hooks_installed) {
    return true;
  }
  if (g_friendly_position_hook_installed) {
    REXLOG_ERROR("[FriendlyOrder] full tracing requires a restart after position-only tracing");
    return false;
  }
  if (g_friendly_order_hooks_broken) {
    REXLOG_ERROR("[FriendlyOrder] a previous hook installation could not be rolled back");
    return false;
  }

  struct TraceHook {
    uint32_t address;
    PPCFunc* replacement;
    PPCFunc** original;
  };
  const std::array<TraceHook, 26> hooks{{
      {kFriendlyOrderUpdate192Address, &TraceFriendlyOrderUpdate192,
       &g_friendly_order_update_192},
      {kFriendlyOrderUpdate168Address, &TraceFriendlyOrderUpdate168,
       &g_friendly_order_update_168},
      {kFollowPlayerExecutorAddress, &TraceFollowPlayerExecutor,
       &g_follow_player_executor},
      {kMovementOrderExecutorAddress, &TraceMovementOrderExecutor,
       &g_movement_order_executor},
      {kRouteOrderExecutorAddress, &TraceRouteOrderExecutor,
       &g_route_order_executor},
      {kMoveToOrderFactoryAddress, &TraceMoveToOrderFactory,
       &g_move_to_order_factory},
      {kFormationRouteSetterAddress, &TraceFormationRouteSetter,
       &g_formation_route_setter},
      {kFormationRouteCloneAddress, &TraceFormationRouteClone,
       &g_formation_route_clone},
      {kFormationRouteDestructorAddress, &TraceFormationRouteDestructor,
       &g_formation_route_destructor},
      {kFormationActorTransformGetterAddress, &TraceFormationActorTransformGetter,
       &g_formation_actor_transform_getter},
      {kScheduledBehaviourStatusAddress, &TraceScheduledBehaviour,
       &g_scheduled_behaviour_status},
      {kScheduledIdleStatusAddress, &TraceScheduledIdle, &g_scheduled_idle_status},
      {kNavigationSetDestinationAddress, &TraceNavigationSetDestination,
       &g_navigation_set_destination},
      {kNavigationUpdateAddress, &TraceNavigationUpdate, &g_navigation_update},
      {kNavigationRequestUpdateAddress, &TraceNavigationRequestUpdate,
       &g_navigation_request_update},
      {kNavigationSteeringQueryAddress, &TraceNavigationSteeringQuery,
       &g_navigation_steering_query},
      {kNavigationPathQueryAddress, &TraceNavigationPathQuery, &g_navigation_path_query},
      {kNavigationStatusUpdateAddress, &TraceNavigationStatusUpdate,
       &g_navigation_status_update},
      {kNavigationSearchAddress, &TraceNavigationSearch, &g_navigation_search},
      {kNavigationSearchParentQueryAddress, &TraceNavigationSearchParentQuery,
       &g_navigation_search_parent_query},
      {kNavigationGraphLoadAddress, &TraceNavigationGraphLoad, &g_navigation_graph_load},
      {kMoveInFormationCreatorAddress, &TraceMoveInFormationCreator,
       &g_move_in_formation_creator},
      {kMoveInFormationScoreAddress, &TraceMoveInFormationScore,
       &g_move_in_formation_score},
      {kSquadBehaviourMemberUpdateAddress, &TraceSquadBehaviourMemberUpdate,
       &g_squad_behaviour_member_update},
      {kMoveInFormationMemberEnterAddress, &TraceMoveInFormationMemberEnter,
       &g_move_in_formation_member_enter},
      {kMoveInFormationMemberExitAddress, &TraceMoveInFormationMemberExit,
       &g_move_in_formation_member_exit},
  }};

  g_probe_point_valid = dispatcher->GetFunction(0x832158E0);
  g_probe_tile_lookup = dispatcher->GetFunction(0x8342E1E8);
  g_probe_polygon_contains = dispatcher->GetFunction(0x8342D200);
  for (const TraceHook& hook : hooks) {
    *hook.original = dispatcher->GetFunction(hook.address);
    if (!*hook.original) {
      REXLOG_ERROR("[FriendlyOrder] missing hook target 0x{:08X}", hook.address);
      for (const TraceHook& reset : hooks) {
        *reset.original = nullptr;
      }
      return false;
    }
  }

  for (size_t i = 0; i < hooks.size(); ++i) {
    if (dispatcher->SetFunction(hooks[i].address, hooks[i].replacement)) {
      continue;
    }

    REXLOG_ERROR("[FriendlyOrder] could not install hook 0x{:08X}", hooks[i].address);
    bool restored = true;
    for (size_t j = i + 1; j > 0; --j) {
      const TraceHook& hook = hooks[j - 1];
      if (!dispatcher->SetFunction(hook.address, *hook.original)) {
        REXLOG_ERROR("[FriendlyOrder] could not restore hook target 0x{:08X}",
                     hook.address);
        restored = false;
      }
    }
    if (restored) {
      for (const TraceHook& hook : hooks) {
        *hook.original = nullptr;
      }
    } else {
      g_friendly_order_hooks_broken = true;
    }
    return false;
  }
  g_friendly_order_hooks_installed = true;

  REXLOG_INFO(
      "[FriendlyOrder] tracing 0x{:08X} (mode array +192) and 0x{:08X} "
      "(mode array +168); mode 1 omits FollowPlayerOrder, mode 2 enables it, "
      "and mode 3 also enables FollowLeaderIntoVehicle",
      kFriendlyOrderUpdate192Address, kFriendlyOrderUpdate168Address);
  REXLOG_INFO(
      "[FriendlyOrder] tracing OrderFollowPlayer executor 0x{:08X}; its target "
      "at order +48 must be non-null before it dispatches movement",
      kFollowPlayerExecutorAddress);
  REXLOG_INFO(
      "[FriendlyOrder] tracing OrderRandomWalk/OrderPatrol/OrderMoveTo "
      "executor 0x{:08X}",
      kMovementOrderExecutorAddress);
  REXLOG_INFO("[FriendlyOrder] tracing route-order executor 0x{:08X}",
              kRouteOrderExecutorAddress);
  REXLOG_INFO("[FriendlyOrder] tracing OrderMoveTo factory 0x{:08X}",
              kMoveToOrderFactoryAddress);
  REXLOG_INFO("[FriendlyOrder] tracing formation route setter 0x{:08X}",
              kFormationRouteSetterAddress);
  REXLOG_INFO("[FriendlyOrder] tracing formation route clone 0x{:08X} at caller 0x{:08X}",
              kFormationRouteCloneAddress, kFormationRouteCloneCaller);
  REXLOG_INFO("[FriendlyOrder] tracing controller route replacement via 0x{:08X}",
              kFormationRouteDestructorAddress);
  REXLOG_INFO("[FriendlyOrder] tracing formation actor transform 0x{:08X} at caller 0x{:08X}",
              kFormationActorTransformGetterAddress, kFormationActorTransformGetterCaller);
  REXLOG_INFO(
      "[FriendlyOrder] tracing scheduled behaviour statuses via 0x{:08X} and "
      "0x{:08X} at caller 0x{:08X}",
      kScheduledBehaviourStatusAddress, kScheduledIdleStatusAddress, kScheduledBehaviourCaller);
  REXLOG_INFO(
      "[FriendlyOrder] tracing navigation status at 0x{:08X}, 0x{:08X}, and 0x{:08X}",
      kNavigationSetDestinationAddress, kNavigationUpdateAddress,
      kNavigationRequestUpdateAddress);
  REXLOG_INFO(
      "[FriendlyOrder] tracing SquadBehaviourMoveInFormation creator "
      "0x{:08X}",
      kMoveInFormationCreatorAddress);
  REXLOG_INFO(
      "[FriendlyOrder] tracing MoveInFormation score 0x{:08X}, member update "
      "0x{:08X}, enter 0x{:08X}, and exit 0x{:08X}; vtable=0x{:08X}",
      kMoveInFormationScoreAddress, kSquadBehaviourMemberUpdateAddress,
      kMoveInFormationMemberEnterAddress, kMoveInFormationMemberExitAddress,
      kMoveInFormationVtable);
  REXLOG_INFO("[FriendlyOrder] effective mnk_mode={}",
              rex::cvar::Query<bool>("mnk_mode"));
  return true;
}

// Points the stock single-player startup at another level by rewriting the
// same-length level literal in the mapped Game image (once, when it matches).
void ApplyCampaignLevel(rex::Runtime* runtime) {
  const std::string campaign_level = REXCVAR_GET(campaign_level);
  if (campaign_level.empty()) {
    return;
  }
  char* level_string = runtime->memory()->TranslateVirtual<char*>(kCampaignLevelStringAddress);
  if (std::memcmp(level_string, kDefaultCampaignLevel, sizeof(kDefaultCampaignLevel)) != 0) {
    return;  // already patched, or not the expected image
  }
  const std::string guest_name = "Levels/" + campaign_level;
  if (guest_name.size() != sizeof(kDefaultCampaignLevel) - 1) {
    REXLOG_ERROR("--campaign_level must look like SP_02 (got '{}')", campaign_level);
    return;
  }
  std::memcpy(level_string, guest_name.c_str(), guest_name.size() + 1);
  REXLOG_INFO("--campaign_level: stock startup will load '{}'", guest_name);
}
constexpr uint32_t kStartLoadingSingleplayerAddress = 0x82DCBA60;

void CallPendingGameTarget(PPCContext& ctx, uint8_t* base, uint32_t address) {
  PPCFunc* target = rex::Runtime::instance()->function_dispatcher()->GetFunction(address);
  if (!target) {
    REX_FATAL("Missing generated Game target 0x{:08X}", address);
    return;
  }
  target(ctx, base);
}

void PendingGameFunction82EB0558(PPCContext& ctx, uint8_t*) {
  ctx.r11.s64 = -2083520512;
  ctx.r3.s64 = ctx.r11.s64 - 0x7870;
}

void PendingGameFunction82EB0AC8(PPCContext& ctx, uint8_t*) {
  ctx.r11.s64 = -2103246848;
  ctx.r3.s64 = ctx.r11.s64 - 0x5C00;
}

void PendingGameFunction82E02108(PPCContext& ctx, uint8_t*) {
  ctx.r3.s64 = 0x24;
}

void PendingGameFunction82EAFC18(PPCContext& ctx, uint8_t* base) {
  ctx.r3.u64 = REX_LOAD_U32(ctx.r3.u32 + 0x198);
  CallPendingGameTarget(ctx, base, 0x82CC94C8);
}

void PendingGameFunction82C6F590(PPCContext& ctx, uint8_t* base) {
  ctx.r3.s64 -= 0xA0;
  CallPendingGameTarget(ctx, base, 0x82C6F2D8);
}

// 0x82EB2928: vtable thunk, tail-calls slot 6 (+0x18) of the object at this+4+288.
void PendingGameFunction82EB2928(PPCContext& ctx, uint8_t* base) {
  ctx.r11.u64 = REX_LOAD_U32(ctx.r3.u32 + 4);
  ctx.r3.s64 = ctx.r11.s64 + 288;
  ctx.r11.u64 = REX_LOAD_U32(ctx.r11.u32 + 288);
  ctx.r10.u64 = REX_LOAD_U32(ctx.r11.u32 + 24);
  ctx.ctr.u64 = ctx.r10.u64;
  REX_CALL_INDIRECT_FUNC(ctx.ctr.u32);
}

// 0x82EB2940: vtable thunk, selects the object at +544 or +548 of this->4
// depending on bit 7 of the byte at +276, then tail-calls slot 7 (+0x1C).
void PendingGameFunction82EB2940(PPCContext& ctx, uint8_t* base) {
  ctx.r11.u64 = REX_LOAD_U32(ctx.r3.u32 + 4);
  ctx.r10.u64 = REX_LOAD_U8(ctx.r11.u32 + 276);
  ctx.r9.u64 = ctx.r10.u32 & 0xFFFFFF80;
  if (ctx.r9.u32 != 0) {
    ctx.r3.u64 = REX_LOAD_U32(ctx.r11.u32 + 544);
  } else {
    ctx.r3.u64 = REX_LOAD_U32(ctx.r11.u32 + 548);
  }
  ctx.r11.u64 = REX_LOAD_U32(ctx.r3.u32 + 0);
  ctx.r10.u64 = REX_LOAD_U32(ctx.r11.u32 + 28);
  ctx.ctr.u64 = ctx.r10.u64;
  REX_CALL_INDIRECT_FUNC(ctx.ctr.u32);
}

// 0x83053CC8: argument-shifting thunk, tail-branches to 0x834ECFE0.
void PendingGameFunction83053CC8(PPCContext& ctx, uint8_t* base) {
  ctx.r11.u64 = ctx.r3.u64;
  ctx.r3.u64 = ctx.r4.u64;
  ctx.r4.u64 = ctx.r5.u64;
  ctx.r5.s64 = ctx.r11.s64 + 16;
  CallPendingGameTarget(ctx, base, 0x834ECFE0);
}

// 0x8331CF30: storage-result name lookup, the storage manager's creator
// callback. Codegen split its 34 jump-table targets into separate functions
// and never emitted the dispatcher, so the first storage job faulted. Each
// target (and the out-of-range default 0x8331D174) is
// "lis r11,hi; addi r3,r11,lo; blr", decoded here from the image.
void PendingGameFunction8331CF30(PPCContext& ctx, uint8_t* base) {
  const uint32_t index = ctx.r3.u32 - 1;
  const uint32_t target = index <= 33 ? REX_LOAD_U32(0x8331CF54 + index * 4) : 0x8331D174;
  const uint32_t lis = REX_LOAD_U32(target);
  const uint32_t addi = REX_LOAD_U32(target + 4);
  const auto decoded = DecodeStorageResultLookupInstructions(lis, addi);
  if (!decoded) {
    REX_FATAL("0x8331CF30 case 0x{:08X} is not lis/addi ({:08X} {:08X})", target, lis, addi);
    return;
  }
  ctx.r11.s64 = decoded->r11;
  ctx.r3.s64 = decoded->r3;
}

// 0x83053CE0: argument-shifting thunk, tail-branches to 0x834ED090.
void PendingGameFunction83053CE0(PPCContext& ctx, uint8_t* base) {
  ctx.r11.u64 = ctx.r3.u64;
  ctx.r3.u64 = ctx.r4.u64;
  ctx.r4.s64 = ctx.r11.s64 + 16;
  CallPendingGameTarget(ctx, base, 0x834ED090);
}

// Best-effort cross-thread PPC stack walk. The context is read while the guest
// thread runs, so values can be torn; every pointer is bounds-checked and a
// bad sample is simply dropped.
struct StackSample {
  uint32_t thread_id;
  uint32_t thread_object;
  uint32_t sp;
  uint32_t r3;
  uint32_t r4;
  uint32_t r30;
  uint32_t r31;
  uint32_t frames[7];  // lr, then up to six saved return addresses
};

// Reads a big-endian guest word without faulting if the host page is not
// committed (threads are sampled while they start and stop).
bool SafeReadGuestU32(rex::Runtime* runtime, uint32_t guest_address, uint32_t* out) {
  const void* host = runtime->memory()->TranslateVirtual(guest_address);
  uint32_t raw = 0;
  SIZE_T read = 0;
  if (!ReadProcessMemory(GetCurrentProcess(), host, &raw, sizeof(raw), &read) ||
      read != sizeof(raw)) {
    return false;
  }
  *out = _byteswap_ulong(raw);
  return true;
}

size_t SampleFormationPositions(rex::Runtime* runtime) {
  std::vector<std::pair<uint32_t, FormationPositionTrace>> positions;
  {
    std::lock_guard lock(g_friendly_order_trace_mutex);
    positions.assign(g_formation_positions.begin(), g_formation_positions.end());
  }
  for (const auto& [member, trace] : positions) {
    uint32_t controller = 0;
    std::array<uint32_t, 3> words{};
    const bool readable =
        member <= UINT32_MAX - 128 &&
        SafeReadGuestU32(runtime, member + 128, &controller) &&
        SafeReadGuestU32(runtime, trace.transform + 48, &words[0]) &&
        SafeReadGuestU32(runtime, trace.transform + 52, &words[1]) &&
        SafeReadGuestU32(runtime, trace.transform + 56, &words[2]);
    if (!readable) {
      REXLOG_WARN("[FriendlyOrder] formation position sample unreadable member=0x{:08X} "
                  "transform=0x{:08X}",
                  member, trace.transform);
      continue;
    }
    if (controller != trace.controller) {
      REXLOG_INFO("[FriendlyOrder] formation position sample retired member=0x{:08X} "
                  "controller=0x{:08X}->0x{:08X}",
                  member, trace.controller, controller);
      std::lock_guard lock(g_friendly_order_trace_mutex);
      const auto it = g_formation_positions.find(member);
      if (it != g_formation_positions.end() && it->second.controller == trace.controller &&
          it->second.transform == trace.transform) {
        g_formation_positions.erase(it);
      }
      continue;
    }
    const std::array<float, 3> translation = {
        std::bit_cast<float>(words[0]), std::bit_cast<float>(words[1]),
        std::bit_cast<float>(words[2])};
    const bool finite = std::all_of(translation.begin(), translation.end(),
                                    [](float value) { return std::isfinite(value); });
    if (!finite) {
      REXLOG_WARN("[FriendlyOrder] non-finite formation position sample member=0x{:08X}",
                  member);
    }
    REXLOG_INFO(
        "[FriendlyOrder] formation position sample member=0x{:08X} controller=0x{:08X} "
        "actor=0x{:08X} transform=0x{:08X} translation=({:.4f},{:.4f},{:.4f}) finite={}",
        member, controller, trace.actor, trace.transform, translation[0], translation[1],
        translation[2], finite);
  }
  return positions.size();
}

bool SampleThread(rex::Runtime* runtime, rex::system::XThread* thread, StackSample* out) {
  auto* state = thread->thread_state();
  if (!state || !state->context()) {
    return false;
  }
  const PPCContext* ctx = state->context();
  uint32_t sp = ctx->r1.u32;
  if (sp < 0x70000000u || sp >= 0x80000000u || (sp & 3) != 0) {
    return false;
  }
  out->thread_id = thread->thread_id();
  out->thread_object = thread->guest_object();
  out->sp = sp;
  out->r3 = ctx->r3.u32;
  out->r4 = ctx->r4.u32;
  out->r30 = ctx->r30.u32;
  out->r31 = ctx->r31.u32;
  out->frames[0] = ctx->lr;
  for (int i = 1; i < 7; ++i) {
    uint32_t next_sp = 0;
    if (!SafeReadGuestU32(runtime, sp, &next_sp) || next_sp <= sp || next_sp - sp > 1024 * 1024 ||
        next_sp >= 0x80000000u || !SafeReadGuestU32(runtime, next_sp - 8, &out->frames[i])) {
      out->frames[i] = 0;
      break;
    }
    sp = next_sp;
  }
  return true;
}

size_t LogStorageLockWaiters(
    rex::Runtime* runtime,
    const std::vector<rex::system::object_ref<rex::system::XThread>>& threads) {
  constexpr uint32_t kLockWrapperEnterReturn = 0x82BDA7EC;
  constexpr uint32_t kFrontendLockWrapperReturn = 0x83514920;
  constexpr uint32_t kStorageWorkerLockWrapperReturn = 0x83516C0C;
  size_t waiters = 0;
  for (const auto& thread : threads) {
    StackSample sample{};
    if (!SampleThread(runtime, thread.get(), &sample)) {
      continue;
    }
    const bool in_lock_wrapper =
        sample.frames[0] == kLockWrapperEnterReturn ||
        std::find(std::begin(sample.frames), std::end(sample.frames),
                  kFrontendLockWrapperReturn) != std::end(sample.frames) ||
        std::find(std::begin(sample.frames), std::end(sample.frames),
                  kStorageWorkerLockWrapperReturn) != std::end(sample.frames);
    if (!in_lock_wrapper) {
      continue;
    }

    const uint32_t critical_section = sample.r31;
    uint32_t header = 0;
    uint32_t signal_state = 0;
    uint32_t lock_count = 0;
    uint32_t recursion_count = 0;
    uint32_t owner = 0;
    uint32_t wrapper_count = 0;
    uint32_t timeout = 0;
    const bool readable =
        critical_section >= 0x1000 &&
        SafeReadGuestU32(runtime, critical_section, &header) &&
        SafeReadGuestU32(runtime, critical_section + 4, &signal_state) &&
        SafeReadGuestU32(runtime, critical_section + 16, &lock_count) &&
        SafeReadGuestU32(runtime, critical_section + 20, &recursion_count) &&
        SafeReadGuestU32(runtime, critical_section + 24, &owner) &&
        SafeReadGuestU32(runtime, critical_section + 32, &wrapper_count) &&
        SafeReadGuestU32(runtime, sample.r30, &timeout);
    REXLOG_INFO(
        "[StorageLock] waiter thread={} object=0x{:08X} sp=0x{:08X} r3=0x{:08X} "
        "r4=0x{:08X} r30=0x{:08X} r31=0x{:08X} lock=0x{:08X} readable={} "
        "type={} signal={} lock_count={} recursion={} owner=0x{:08X} wrapper_count={} "
        "timeout={} stack={:08X} {:08X} {:08X} {:08X} {:08X} {:08X} {:08X}",
        sample.thread_id, sample.thread_object, sample.sp, sample.r3, sample.r4, sample.r30,
        sample.r31, critical_section, readable, header >> 24, int32_t(signal_state),
        int32_t(lock_count), int32_t(recursion_count), owner, int32_t(wrapper_count),
        int32_t(timeout), sample.frames[0], sample.frames[1], sample.frames[2], sample.frames[3],
        sample.frames[4], sample.frames[5], sample.frames[6]);
    ++waiters;
  }
  REXLOG_INFO("[StorageLock] captured {} lock-wrapper waiter(s)", waiters);
  return waiters;
}

void RunGuestSampler(rex::Runtime* runtime, std::atomic<bool>& stop,
                     std::condition_variable& cv, std::mutex& mutex) {
  using Key = std::array<uint32_t, 8>;  // thread id, lr, then six saved return addresses
  std::map<Key, uint32_t> tops;
  std::map<uint32_t, uint32_t> inclusive;  // any frame address -> samples containing it
  uint32_t samples = 0;
  auto window_start = std::chrono::steady_clock::now();
  const auto window = std::chrono::seconds(REXCVAR_GET(guest_sampler_window_seconds));
  uint32_t window_index = 0;

  while (true) {
    {
      std::unique_lock lock(mutex);
      if (cv.wait_for(lock, std::chrono::milliseconds(50), [&] { return stop.load(); })) {
        return;
      }
    }
    auto* kernel = runtime->kernel_state();
    if (!kernel) {
      continue;
    }
    for (auto& thread : kernel->object_table()->GetObjectsByType<rex::system::XThread>()) {
      StackSample sample{};
      if (!SampleThread(runtime, thread.get(), &sample)) {
        continue;
      }
      ++samples;
      Key key{};
      key[0] = sample.thread_id;
      for (int i = 0; i < 7; ++i) {
        key[i + 1] = sample.frames[i];
      }
      ++tops[key];
      for (uint32_t frame : sample.frames) {
        if (frame) {
          ++inclusive[frame];
        }
      }
    }

    if (std::chrono::steady_clock::now() - window_start >= window) {
      std::vector<std::pair<uint32_t, Key>> sorted_tops;
      for (const auto& [key, count] : tops) {
        sorted_tops.emplace_back(count, key);
      }
      std::sort(sorted_tops.begin(), sorted_tops.end(),
                [](const auto& a, const auto& b) { return a.first > b.first; });
      REXLOG_INFO("[Sampler] window={} samples={} distinct_tops={}", window_index, samples,
                  tops.size());
      for (size_t i = 0; i < sorted_tops.size() && i < 30; ++i) {
        const auto& [count, key] = sorted_tops[i];
        REXLOG_INFO(
            "[Sampler] top n={} thread={} lr={:08X} c0={:08X} c1={:08X} c2={:08X} c3={:08X} "
            "c4={:08X} c5={:08X}",
            count, key[0], key[1], key[2], key[3], key[4], key[5], key[6], key[7]);
      }
      std::vector<std::pair<uint32_t, uint32_t>> sorted_incl;
      for (const auto& [addr, count] : inclusive) {
        sorted_incl.emplace_back(count, addr);
      }
      std::sort(sorted_incl.begin(), sorted_incl.end(),
                [](const auto& a, const auto& b) { return a.first > b.first; });
      std::string line;
      for (size_t i = 0; i < sorted_incl.size() && i < 40; ++i) {
        line += fmt::format("{:08X}:{} ", sorted_incl[i].second, sorted_incl[i].first);
      }
      REXLOG_INFO("[Sampler] inclusive {}", line);
      tops.clear();
      inclusive.clear();
      samples = 0;
      ++window_index;
      window_start = std::chrono::steady_clock::now();
    }
  }
}

struct PendingGameFunction {
  uint32_t address;
  PPCFunc* function;
};

void RunGuestPhysicalMemorySampler(rex::Runtime* runtime, std::atomic<bool>& stop_requested,
                                   std::condition_variable& condition, std::mutex& mutex) {
  auto* heap = runtime->memory()->GetPhysicalHeap();
  if (!heap) {
    REXLOG_ERROR("[GuestMemory] physical heap is unavailable");
    return;
  }

  bool was_low = false;
  while (!stop_requested.load()) {
    const uint32_t total_pages = heap->GetTotalPageCount();
    const uint32_t free_pages = heap->GetUnreservedPageCount();
    const uint32_t page_size = heap->page_size();
    const auto snapshot = MakeGuestPhysicalMemorySnapshot(total_pages, free_pages, page_size);
    if (!snapshot) {
      REXLOG_ERROR("[GuestMemory] invalid physical heap statistics: total_pages={} "
                   "free_pages={} page_size={}",
                   total_pages, free_pages, page_size);
      return;
    }

    REXLOG_INFO("[GuestMemory] physical_total_bytes={} reserved_bytes={} free_bytes={} "
                "page_size={}",
                snapshot->total_bytes, snapshot->reserved_bytes, snapshot->free_bytes, page_size);
    if (snapshot->IsLow() && !was_low) {
      REXLOG_WARN("[GuestMemory] guest physical free space is below {} bytes; "
                  "allocations may fail earlier due to fragmentation",
                  kLowGuestPhysicalMemoryBytes);
    }
    was_low = snapshot->IsLow();

    std::unique_lock lock(mutex);
    if (condition.wait_for(lock, std::chrono::seconds(10),
                           [&stop_requested]() { return stop_requested.load(); })) {
      return;
    }
  }
}

constexpr PendingGameFunction kPendingGameFunctions[] = {
    {0x82C6F590, &PendingGameFunction82C6F590}, {0x82E02108, &PendingGameFunction82E02108},
    {0x82EAFC18, &PendingGameFunction82EAFC18}, {0x82EB0558, &PendingGameFunction82EB0558},
    {0x82EB0AC8, &PendingGameFunction82EB0AC8}, {0x82EB2928, &PendingGameFunction82EB2928},
    {0x82EB2940, &PendingGameFunction82EB2940}, {0x83053CC8, &PendingGameFunction83053CC8},
    {0x83053CE0, &PendingGameFunction83053CE0},
};

}  // namespace

GameplayTest::~GameplayTest() {
  Shutdown();
}

void GameplayTest::Start(rex::Runtime* runtime, rex::system::XThread* thread) {
  if (runtime && runtime->function_dispatcher()->GetFunction(kMemCardSetupAddress)) {
    auto* dispatcher = runtime->function_dispatcher();
    if (!dispatcher->SetFunction(kStorageResultNameLookupAddress,
                                 &PendingGameFunction8331CF30)) {
      REX_FATAL("Cannot register required BFBC2 storage-result lookup 0x{:08X}",
                kStorageResultNameLookupAddress);
      return;
    }
  }
  const NormalCampaignFlow normal_flow = GetNormalCampaignFlow();
  if (normal_flow == NormalCampaignFlow::kInvalid) {
    REXLOG_ERROR("--normal_campaign_flow must be off, manual, new_game, or continue");
    return;
  }
  const bool observe_normal_frontend = normal_flow != NormalCampaignFlow::kOff;
  const bool automate_normal_frontend =
      normal_flow == NormalCampaignFlow::kNewGame ||
      normal_flow == NormalCampaignFlow::kContinue;
  g_normal_checkpoint_monitor_enabled.store(false,
                                             std::memory_order_relaxed);
  g_normal_checkpoint_milestone_seen.store(false,
                                            std::memory_order_relaxed);
  g_normal_cutscene_skip_enabled.store(false, std::memory_order_relaxed);
  if (REXCVAR_GET(guest_sampler) && runtime && !sampler_thread_.joinable()) {
    sampler_thread_ = std::thread([this, runtime]() {
      RunGuestSampler(runtime, stop_requested_, monitor_condition_, monitor_mutex_);
    });
  }
  if (REXCVAR_GET(guest_physical_memory_trace) && !memory_sampler_thread_.joinable()) {
    if (!runtime || !runtime->memory()) {
      REXLOG_ERROR("--guest_physical_memory_trace requires initialized guest memory");
    } else {
      memory_sampler_thread_ = std::thread([this, runtime]() {
        RunGuestPhysicalMemorySampler(runtime, stop_requested_, monitor_condition_, monitor_mutex_);
      });
    }
  }
  if ((REXCVAR_GET(gameplay_memcard_trace) || !REXCVAR_GET(gameplay_call_trace).empty() ||
       REXCVAR_GET(gameplay_save_ui_trace) || observe_normal_frontend) &&
      runtime && !memcard_thread_.joinable()) {
    memcard_thread_ = std::thread(
        [this, runtime, normal_flow, observe_normal_frontend,
         automate_normal_frontend]() {
      auto wait_or_stop = [this](std::chrono::milliseconds duration) {
        std::unique_lock lock(monitor_mutex_);
        return monitor_condition_.wait_for(lock, duration,
                                           [this]() { return stop_requested_.load(); });
      };
      auto tap_button = [&](std::string_view category, std::string_view target,
                            std::string_view button_name, uint16_t button,
                            bool* applied_out = nullptr) {
        rex::kernel::xam::SyntheticInputStep hold[16]{};
        for (auto& entry : hold) {
          entry.buttons = button;
          entry.poll_count = UINT32_MAX;
        }
        g_memcard_taps_allowed.store(true);
        const auto token = rex::kernel::xam::TryQueueOwnedSyntheticInputSequence(
            hold, std::size(hold), 0, &IsStickScriptAllowed,
            &g_memcard_taps_allowed);
        const bool stopped = wait_or_stop(std::chrono::milliseconds(250));
        if (token) {
          rex::kernel::xam::CancelOwnedSyntheticInputSequence(token);
        }
        g_memcard_taps_allowed.store(false);
        const bool applied =
            rex::kernel::xam::WasOwnedSyntheticInputSequenceApplied(token);
        if (applied_out) {
          *applied_out = applied;
        }
        REXLOG_INFO("[{}] tapped {} {} ({})", category, target, button_name,
                    !token ? "input busy" : applied ? "applied" : "not polled");
        return stopped;
      };
      auto pulse_button = [&](std::string_view category,
                              std::string_view target,
                              std::string_view button_name, uint16_t button,
                              bool* applied_out = nullptr) {
        const rex::kernel::xam::SyntheticInputStep pulse[] = {
            {button, 5},
            {0, 15},
        };
        g_memcard_taps_allowed.store(true);
        const auto token = rex::kernel::xam::TryQueueOwnedSyntheticInputSequence(
            pulse, std::size(pulse), 0, &IsStickScriptAllowed,
            &g_memcard_taps_allowed);
        const bool stopped = wait_or_stop(std::chrono::milliseconds(250));
        if (token) {
          rex::kernel::xam::CancelOwnedSyntheticInputSequence(token);
        }
        g_memcard_taps_allowed.store(false);
        const bool applied =
            rex::kernel::xam::WasOwnedSyntheticInputSequenceApplied(token);
        if (applied_out) {
          *applied_out = applied;
        }
        REXLOG_INFO("[{}] pulsed {} {} ({})", category, target, button_name,
                    !token ? "input busy" : applied ? "applied" : "not polled");
        return stopped;
      };
      auto tap_left_stick_y = [&](std::string_view category,
                                  std::string_view target, int16_t value,
                                  bool* applied_out = nullptr) {
        rex::kernel::xam::SyntheticInputStep hold[16]{};
        for (auto& entry : hold) {
          entry.poll_count = UINT32_MAX;
          entry.thumb_ly = value;
        }
        g_memcard_taps_allowed.store(true);
        const auto token = rex::kernel::xam::TryQueueOwnedSyntheticInputSequence(
            hold, std::size(hold), 0, &IsStickScriptAllowed,
            &g_memcard_taps_allowed);
        const bool stopped = wait_or_stop(std::chrono::seconds(1));
        if (token) {
          rex::kernel::xam::CancelOwnedSyntheticInputSequence(token);
        }
        g_memcard_taps_allowed.store(false);
        const bool applied =
            rex::kernel::xam::WasOwnedSyntheticInputSequenceApplied(token);
        if (applied_out) {
          *applied_out = applied;
        }
        REXLOG_INFO("[{}] tapped {} left stick Y={} ({})", category, target,
                    value,
                    !token ? "input busy" : applied ? "applied" : "not polled");
        return stopped;
      };
      auto tap_start = [&](std::string_view category, std::string_view target) {
        return tap_button(category, target, "Start", kXInputStart);
      };
      auto* dispatcher = runtime->function_dispatcher();
      bool announced_splash_skip = false;
      auto next_splash_tap = std::chrono::steady_clock::now();
      while (!(g_memcard_setup = dispatcher->GetFunction(kMemCardSetupAddress))) {
        const auto now = std::chrono::steady_clock::now();
        if (automate_normal_frontend &&
            REXCVAR_GET(normal_campaign_skip_skippable_videos) &&
            now >= next_splash_tap &&
            dispatcher->GetFunction(kSplashEntryAddress)) {
          next_splash_tap = now + std::chrono::seconds(2);
          if (!announced_splash_skip) {
            announced_splash_skip = true;
            REXLOG_INFO("[NormalFlow] tapping Start only while Splash.xex is active");
            WriteNormalCampaignStatus("skipping_splash");
          }
          if (tap_start("NormalFlow", "Splash")) {
            return;
          }
          continue;
        }
        if (wait_or_stop(std::chrono::milliseconds(50))) {
          return;
        }
      }
      if (dispatcher->GetFunction(kStorageResultNameLookupAddress) !=
              &PendingGameFunction8331CF30 &&
          !dispatcher->SetFunction(kStorageResultNameLookupAddress,
                                   &PendingGameFunction8331CF30)) {
        REX_FATAL("Cannot register required BFBC2 storage-result lookup 0x{:08X}",
                  kStorageResultNameLookupAddress);
        return;
      }
      if (!REXCVAR_GET(gameplay_call_trace).empty()) {
        InstallCallTrace(dispatcher, REXCVAR_GET(gameplay_call_trace));
      }
      const bool normal_cutscene_hooks =
          automate_normal_frontend &&
          (REXCVAR_GET(normal_campaign_skip_skippable_videos) ||
           REXCVAR_GET(normal_campaign_drive_to_checkpoint));
      if ((REXCVAR_GET(gameplay_intro_trace) || normal_cutscene_hooks) &&
          !InstallCutsceneTrace(dispatcher)) {
        REXLOG_ERROR("Gameplay intro hooks could not be installed");
        return;
      }
      if (REXCVAR_GET(gameplay_save_ui_trace) || observe_normal_frontend) {
        g_frontend_update = dispatcher->GetFunction(kFrontendUpdateAddress);
        if (!g_frontend_update ||
            !dispatcher->SetFunction(kFrontendUpdateAddress, &TraceFrontendUpdate)) {
          REXLOG_ERROR("[SaveUi] could not hook 0x{:08X}", kFrontendUpdateAddress);
        } else {
          REXLOG_INFO("[SaveUi] hooked frontend update 0x{:08X}", kFrontendUpdateAddress);
        }
      }
      if (!REXCVAR_GET(gameplay_memcard_trace) && !observe_normal_frontend) {
        return;
      }
      if (!dispatcher->SetFunction(kMemCardSetupAddress, &TraceMemCardSetup)) {
        REXLOG_ERROR("[MemCard] could not hook 0x{:08X}", kMemCardSetupAddress);
        return;
      }
      REXLOG_INFO("[MemCard] hooked UIMemCard setup 0x{:08X}", kMemCardSetupAddress);
      if (REXCVAR_GET(auto_start_campaign)) {
        if (!REXCVAR_GET(gameplay_save_ui_trace)) {
          return;
        }
        // Watch manager+0xB0, read as a critical section (header, lock count,
        // recursion, owner, wrapper count at +32): with
        // --auto_start_campaign_user_login the main thread and the storage
        // worker deadlock in a lock after the save enumeration. Whether this is
        // that lock is unconfirmed; the writes seen here match the device
        // object's fields (device id, status, abort byte).
        auto* memory = runtime->memory();
        auto load = [memory](uint32_t address) -> uint32_t {
          return *memory->TranslateVirtual<rex::be<uint32_t>*>(address);
        };
        uint32_t last[7] = {};
        bool snapped = false;
        while (!wait_or_stop(std::chrono::seconds(1))) {
          // Spin until the lock holds an impossible owner or lock count, then
          // snapshot every guest thread's stack to catch the writer.
          const uint32_t watched = load(kStorageManagerPointerAddress);
          if (watched && !snapped) {
            const uint32_t cs = watched + 144 + 32;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
            while (!stop_requested_.load() && std::chrono::steady_clock::now() < deadline) {
              const uint32_t owner = load(cs + 24);
              if ((owner != 0 && owner < 0x10000) || int32_t(load(cs + 16)) > 0x10000) {
                StackSample samples[64];
                size_t count = 0;
                for (auto& thread : runtime->kernel_state()
                                        ->object_table()
                                        ->GetObjectsByType<rex::system::XThread>()) {
                  if (count < std::size(samples) &&
                      SampleThread(runtime, thread.get(), &samples[count])) {
                    ++count;
                  }
                }
                REXLOG_INFO("[SaveUi] manager+0xB0 (0x{:08X}) changed: lock_count {} owner 0x{:08X} "
                            "wrapper count {}",
                            cs, int32_t(load(cs + 16)), load(cs + 24), int32_t(load(cs + 32)));
                for (size_t i = 0; i < count; ++i) {
                  const auto& f = samples[i].frames;
                  if (f[0]) {
                    REXLOG_INFO("[SaveUi]   thread {} lr={:08X} {:08X} {:08X} {:08X} {:08X} "
                                "{:08X} {:08X}",
                                samples[i].thread_id, f[0], f[1], f[2], f[3], f[4], f[5], f[6]);
                  }
                }
                snapped = true;
                break;
              }
              std::this_thread::yield();
            }
          }
          const uint32_t manager = load(kStorageManagerPointerAddress);
          if (!manager) {
            continue;
          }
          const uint32_t cs = manager + 144 + 32;
          const uint32_t now[7] = {cs,
                                   load(cs) >> 24,
                                   load(cs + 4),
                                   load(cs + 16),
                                   load(cs + 20),
                                   load(cs + 24),
                                   load(cs + 32)};
          if (std::memcmp(now, last, sizeof(now)) != 0) {
            std::memcpy(last, now, sizeof(now));
            REXLOG_INFO(
                "[SaveUi] manager+0xB0 (0x{:08X}): type {} signal {} lock_count {} recursion {} "
                "owner 0x{:08X} wrapper count {}",
                now[0], now[1], int32_t(now[2]), int32_t(now[3]), int32_t(now[4]), now[5],
                int32_t(now[6]));
          }
        }
        return;
      }
      if (!automate_normal_frontend) {
        REXLOG_INFO("[NormalFlow] observing the normal frontend without synthetic input");
        WriteNormalCampaignStatus("observing");
        return;
      }

      // The Game title loop is active once this hook exists. Tap Start only
      // while its memcard setup has not run; the guard cancels each held input
      // immediately when the observed title state advances.
      WriteNormalCampaignStatus("waiting_for_title_login");
      for (int tap = 0; tap < 90 && !g_memcard_setup_seen.load(); ++tap) {
        if (wait_or_stop(std::chrono::seconds(2))) {
          return;
        }
        if (tap_start("MemCard", "title")) {
          return;
        }
      }
      REXLOG_INFO("[MemCard] stopped tapping Start (setup {})",
                  g_memcard_setup_seen.load() ? "seen" : "not seen after 180 s");
      if (!g_memcard_setup_seen.load()) {
        REXLOG_ERROR("[NormalFlow] title login did not reach UIMemCard setup");
        WriteNormalCampaignStatus("failed", 0, -1, "memcard_setup_timeout");
        return;
      }
      auto* memory = runtime->memory();
      uint32_t frontend =
          *memory->TranslateVirtual<rex::be<uint32_t>*>(kGameUiSingletonAddress);
      int32_t storage_user =
          *memory->TranslateVirtual<rex::be<int32_t>*>(kStorageActiveUserAddress);
      WriteNormalCampaignStatus("memcard_setup", frontend, storage_user);

      // The frontend's former +0x82B4C "logged in" sentinel remains zero even
      // after the stock flow reaches the interactive menu. A fresh profile
      // reaches UIMemCard state 3; a loaded PROF_SAVE settles at state 0 after
      // a transient dialog. Require the valid state with no dialogs for three
      // seconds so the loaded-profile path cannot be selected prematurely.
      bfbc2::NormalMenuReadinessGate menu_ready;
      int32_t memcard_state = -1;
      int32_t dialogs = -1;
      for (int sample = 0; sample < 600; ++sample) {
        frontend =
            *memory->TranslateVirtual<rex::be<uint32_t>*>(kGameUiSingletonAddress);
        storage_user =
            *memory->TranslateVirtual<rex::be<int32_t>*>(kStorageActiveUserAddress);
        const uint32_t memcard =
            frontend ? uint32_t(*memory->TranslateVirtual<rex::be<uint32_t>*>(
                           frontend + kFrontendMemCardOffset))
                     : 0;
        memcard_state =
            memcard ? int32_t(*memory->TranslateVirtual<rex::be<int32_t>*>(
                          memcard + kMemCardStateOffset))
                    : -1;
        dialogs =
            frontend ? int32_t(*memory->TranslateVirtual<rex::be<int32_t>*>(
                           frontend + 0x82C44))
                     : -1;
        if (menu_ready.Observe(frontend, storage_user, memcard_state, dialogs)) {
            REXLOG_INFO(
                "[NormalFlow] stock frontend menu ready (frontend 0x{:08X}, "
                "UIMemCard 0x{:08X} state {}, dialogs {}, storage user 0)",
                frontend, memcard, memcard_state, dialogs);
            WriteNormalCampaignStatus("main_menu_ready", frontend, storage_user, {},
                                      memcard_state, dialogs);

            if (normal_flow == NormalCampaignFlow::kContinue) {
              if (wait_or_stop(std::chrono::seconds(2))) {
                return;
              }
              bool up_applied = false;
              if (tap_left_stick_y("NormalFlow", "Resume Campaign", INT16_MAX,
                                   &up_applied)) {
                return;
              }
              if (!up_applied) {
                WriteNormalCampaignStatus("failed", frontend, storage_user,
                                          "menu_up_not_applied", memcard_state,
                                          dialogs);
                return;
              }
              WriteNormalCampaignStatus("resume_campaign_focused", frontend,
                                        storage_user, {}, memcard_state,
                                        dialogs);
              if (wait_or_stop(std::chrono::seconds(5))) {
                return;
              }
              bool select_applied = false;
              if (pulse_button("NormalFlow", "Resume Campaign", "A", kXInputA,
                               &select_applied)) {
                return;
              }
              if (!select_applied) {
                WriteNormalCampaignStatus(
                    "failed", frontend, storage_user,
                    "resume_select_not_applied", memcard_state, dialogs);
                return;
              }
              WriteNormalCampaignStatus("resume_campaign_selected", frontend,
                                        storage_user, {}, memcard_state,
                                        dialogs);
              return;
            }

            bool select_applied = false;
            if (tap_button("NormalFlow", "New Campaign", "A", kXInputA,
                           &select_applied)) {
              return;
            }
            if (!select_applied) {
              WriteNormalCampaignStatus("failed", frontend, storage_user,
                                        "menu_select_not_applied",
                                        memcard_state, dialogs);
              return;
            }
            WriteNormalCampaignStatus(
                "new_campaign_selected",
                frontend, storage_user, {}, memcard_state, dialogs);

            // This page transition is internal to the UI movie and does not
            // change the frontend or UIMemCard state. Keep the sequence
            // bounded and only continue after the first A was applied.
            if (wait_or_stop(std::chrono::milliseconds(750))) {
              return;
            }
            bool difficulty_applied = false;
            if (tap_button("NormalFlow", "Normal difficulty", "A", kXInputA,
                           &difficulty_applied)) {
              return;
            }
            if (!difficulty_applied) {
              WriteNormalCampaignStatus("failed", frontend, storage_user,
                                        "difficulty_select_not_applied",
                                        memcard_state, dialogs);
              return;
            }
            WriteNormalCampaignStatus("normal_difficulty_selected", frontend,
                                      storage_user, {}, memcard_state, dialogs);

            if (REXCVAR_GET(normal_campaign_skip_skippable_videos)) {
              std::lock_guard lock(g_intro_skip_mutex);
              if (!g_intro_skip_gate.ArmScene(
                      "CS_03", IntroSkipGate::Clock::now(),
                      std::chrono::minutes(10))) {
                REXLOG_ERROR(
                    "[NormalFlow] could not arm the verified CS_03 skip");
                WriteNormalCampaignStatus(
                    "failed", frontend, storage_user,
                    "cutscene_skip_arm_failed", memcard_state, dialogs);
                return;
              }
              g_normal_cutscene_skip_enabled.store(true,
                                                   std::memory_order_relaxed);
              REXLOG_INFO(
                  "[NormalFlow] armed Xbox Back for verified skippable "
                  "scene 'CS_03'");
            }

            if (!REXCVAR_GET(normal_campaign_drive_to_checkpoint)) {
              return;
            }

            g_normal_checkpoint_monitor_enabled.store(
                true, std::memory_order_relaxed);
            REXLOG_INFO(
                "[NormalFlow] waiting for the verified SP_01 checkpoint "
                "milestone and following PROF_SAVE cycle");
            WriteNormalCampaignStatus(
                "waiting_for_checkpoint_milestone", frontend, storage_user,
                {}, memcard_state, dialogs);
            bfbc2::NormalCheckpointSaveGate checkpoint_save;
            for (int sample = 0; sample < 7200; ++sample) {
              frontend =
                  *memory->TranslateVirtual<rex::be<uint32_t>*>(
                      kGameUiSingletonAddress);
              const bool frontend_available = frontend != 0;
              const bool saving =
                  frontend_available &&
                  *memory->TranslateVirtual<uint8_t*>(frontend + 0x42588) != 0;
              const bool checkpoint_milestone =
                  g_normal_checkpoint_milestone_seen.load(
                      std::memory_order_relaxed);
              const auto previous_phase = checkpoint_save.phase();
              if (checkpoint_save.Observe(frontend_available, saving,
                                          checkpoint_milestone)) {
                g_normal_checkpoint_monitor_enabled.store(
                    false, std::memory_order_relaxed);
                REXLOG_INFO(
                    "[NormalFlow] verified first SP_01 checkpoint "
                    "PROF_SAVE cycle completed");
                WriteNormalCampaignStatus("checkpoint_saved", frontend,
                                          storage_user, {}, memcard_state,
                                          dialogs);
                return;
              }
              if (previous_phase ==
                      bfbc2::NormalCheckpointSaveGate::Phase::
                          kWaitingForMilestone &&
                  checkpoint_save.phase() != previous_phase) {
                REXLOG_INFO(
                    "[NormalFlow] verified SP_01 checkpoint milestone "
                    "observed; waiting for its save cycle");
                WriteNormalCampaignStatus(
                    "checkpoint_milestone", frontend, storage_user, {},
                    memcard_state, dialogs);
              }
              if (previous_phase != checkpoint_save.phase() &&
                  checkpoint_save.phase() ==
                      bfbc2::NormalCheckpointSaveGate::Phase::
                          kWaitingForCompletion) {
                REXLOG_INFO(
                    "[NormalFlow] first post-start save cycle began");
                WriteNormalCampaignStatus("checkpoint_saving", frontend,
                                          storage_user, {}, memcard_state,
                                          dialogs);
              }
              if (wait_or_stop(std::chrono::milliseconds(100))) {
                return;
              }
            }
            REXLOG_ERROR(
                "[NormalFlow] verified first SP_01 checkpoint did not save "
                "within 12 minutes");
            g_normal_checkpoint_monitor_enabled.store(
                false, std::memory_order_relaxed);
            WriteNormalCampaignStatus("failed", frontend, storage_user,
                                      "checkpoint_save_timeout",
                                      memcard_state, dialogs);
            return;
        }
        if (wait_or_stop(std::chrono::milliseconds(100))) {
          return;
        }
      }
      REXLOG_ERROR(
          "[NormalFlow] UIMemCard setup completed, but the stock frontend menu "
          "did not become ready within 60 seconds");
      WriteNormalCampaignStatus("failed", frontend, storage_user,
                                "main_menu_timeout", memcard_state, dialogs);
    });
  }
  if (!REXCVAR_GET(auto_start_campaign)) {
    if (REXCVAR_GET(auto_skip_mission_intro)) {
      REXLOG_ERROR("--auto_skip_mission_intro requires --auto_start_campaign");
    }
    if (REXCVAR_GET(friendly_order_trace)) {
      REXLOG_ERROR("--friendly_order_trace requires --auto_start_campaign");
    }
    if (REXCVAR_GET(friendly_position_trace)) {
      REXLOG_ERROR("--friendly_position_trace requires --auto_start_campaign");
    }
    if (REXCVAR_GET(gameplay_gpu_trace_after_intro_ms)) {
      REXLOG_ERROR("--gameplay_gpu_trace_after_intro_ms requires --auto_start_campaign");
    }
    return;
  }
  if (!runtime || !thread) {
    REXLOG_ERROR(
        "--auto_start_campaign cannot start without a runtime and main "
        "guest thread");
    return;
  }
  if (REXCVAR_GET(gameplay_gpu_trace_after_intro_ms) &&
      (!REXCVAR_GET(auto_skip_mission_intro) || REXCVAR_GET(trace_gpu_prefix).empty())) {
    REXLOG_ERROR(
        "--gameplay_gpu_trace_after_intro_ms requires --auto_skip_mission_intro and "
        "a --trace_gpu_prefix directory");
    return;
  }

  bool expected = false;
  if (!started_.compare_exchange_strong(expected, true)) {
    return;
  }

  stop_requested_.store(false);
  auto main_thread = rex::system::retain_object(thread);
  monitor_thread_ = std::thread([this, runtime, thread = std::move(main_thread)]() {
    auto wait_or_stop = [this](std::chrono::milliseconds duration) {
      std::unique_lock lock(monitor_mutex_);
      return monitor_condition_.wait_for(lock, duration,
                                         [this]() { return stop_requested_.load(); });
    };

    auto* dispatcher = runtime->function_dispatcher();
    while (!stop_requested_.load()) {
      if (dispatcher->GetFunction(kStartLoadingSingleplayerAddress)) {
        if ((REXCVAR_GET(gameplay_intro_trace) || REXCVAR_GET(auto_skip_mission_intro)) &&
            !InstallCutsceneTrace(dispatcher)) {
          REXLOG_ERROR("Gameplay intro hooks could not be installed");
          return;
        }
        if (REXCVAR_GET(friendly_order_trace) &&
            !InstallFriendlyOrderTrace(dispatcher)) {
          REXLOG_ERROR(
              "--friendly_order_trace could not install the friendly order hooks");
          return;
        }
        if (!REXCVAR_GET(friendly_order_trace) && REXCVAR_GET(friendly_position_trace) &&
            !InstallFriendlyPositionTrace(dispatcher)) {
          REXLOG_ERROR(
              "--friendly_position_trace could not install the position hook");
          return;
        }
        if (REXCVAR_GET(friendly_gpu_write_trace) &&
            !g_friendly_gpu_trace_active.load(std::memory_order_relaxed)) {
          if (!REXCVAR_GET(friendly_order_trace)) {
            REXLOG_ERROR("--friendly_gpu_write_trace requires --friendly_order_trace");
            return;
          }
          if (!InstallFriendlyGpuWriteTrace(runtime)) {
            return;
          }
        }

        ApplyCampaignLevel(runtime);
        for (const PendingGameFunction& mapping : kPendingGameFunctions) {
          if (!dispatcher->GetFunction(mapping.address) &&
              !dispatcher->SetFunction(mapping.address, mapping.function)) {
            REXLOG_ERROR("--auto_start_campaign could not register pending Game function 0x{:08X}",
                         mapping.address);
            return;
          }
        }

        const auto* ui_singleton =
            runtime->memory()->TranslateVirtual<rex::be<uint32_t>*>(kGameUiSingletonAddress);
        if (static_cast<uint32_t>(*ui_singleton) != 0) {
          break;
        }
      }

      if (wait_or_stop(std::chrono::milliseconds(50))) {
        return;
      }
    }

    if (wait_or_stop(std::chrono::seconds(4))) {
      return;
    }

    const auto* ui_singleton =
        runtime->memory()->TranslateVirtual<rex::be<uint32_t>*>(kGameUiSingletonAddress);
    if (!dispatcher->GetFunction(kStartLoadingSingleplayerAddress) ||
        static_cast<uint32_t>(*ui_singleton) == 0) {
      REXLOG_ERROR(
          "--auto_start_campaign could not find the initialized Game "
          "frontend");
      return;
    }

    if (REXCVAR_GET(auto_skip_mission_intro)) {
      ArmIntroSkip();
    }
    if (!REXCVAR_GET(gameplay_dump_game_image).empty()) {
      DumpGameImage(runtime, REXCVAR_GET(gameplay_dump_game_image));
    }

    thread->EnqueueGuestThreadCallback([dispatcher, runtime]() {
      if (!dispatcher->GetFunction(kStartLoadingSingleplayerAddress)) {
        REXLOG_ERROR(
            "--auto_start_campaign lost the Game single-player startup "
            "function");
        return;
      }

      const auto hold_ms = REXCVAR_GET(auto_start_campaign_hold_ms);
      if (hold_ms > 0) {
        REXLOG_INFO("--auto_start_campaign holding the guest main thread for {} ms", hold_ms);
        std::this_thread::sleep_for(std::chrono::milliseconds(hold_ms));
      }

      {
        // Diagnostic: what does the level-name global used by the startup routine hold?
        const uint32_t global_ptr = static_cast<uint32_t>(
            *runtime->memory()->TranslateVirtual<rex::be<uint32_t>*>(0x83652F1C));
        std::string text;
        if (global_ptr >= 0x82000000u && global_ptr < 0xA0000000u) {
          const char* c = runtime->memory()->TranslateVirtual<const char*>(global_ptr);
          for (int i = 0; i < 96 && c[i]; ++i) {
            text += (c[i] >= 32 && c[i] < 127) ? c[i] : '.';
          }
        }
        REXLOG_INFO("[Level] global 0x83652F1C -> 0x{:08X} '{}'", global_ptr, text);
      }

      if (REXCVAR_GET(auto_start_campaign_storage_user) &&
          CreateStorageManager(runtime, dispatcher,
                               *runtime->memory()->TranslateVirtual<rex::be<uint32_t>*>(
                                   kGameUiSingletonAddress))) {
        SetStorageUser(runtime, dispatcher, 0);
      }

      uint64_t arguments[] = {0, 1, 0};
      auto* current_thread = rex::system::XThread::GetCurrentThread();
      dispatcher->Execute(current_thread->thread_state(), kStartLoadingSingleplayerAddress,
                          arguments, 3);
      REXLOG_INFO(
          "--auto_start_campaign executed the stock single-player "
          "startup path");
    });
    REXLOG_INFO(
        "--auto_start_campaign scheduled the stock single-player startup "
        "path");
    if (REXCVAR_GET(auto_skip_mission_intro)) {
      while (!UpdateIntroSkip(stop_requested_.load())) {
        if (wait_or_stop(std::chrono::milliseconds(100))) {
          UpdateIntroSkip(true);
          break;
        }
      }
    }
    if (!REXCVAR_GET(gameplay_stick_script).empty() && !RunStickScript(wait_or_stop)) {
      return;
    }
    if (REXCVAR_GET(gameplay_gpu_trace_after_intro_ms)) {
      bool intro_confirmed;
      {
        std::lock_guard lock(g_intro_skip_mutex);
        intro_confirmed = g_intro_skip_gate.phase() == IntroSkipGate::Phase::kConfirmed;
      }
      if (!intro_confirmed) {
        REXLOG_ERROR("[GpuTrace] cannot capture: the opening skip was not confirmed");
        return;
      }
      if (wait_or_stop(std::chrono::milliseconds(REXCVAR_GET(gameplay_gpu_trace_after_intro_ms)))) {
        return;
      }
      auto* graphics =
          dynamic_cast<rex::graphics::GraphicsSystem*>(runtime->graphics_system());
      auto* command_processor = graphics ? graphics->command_processor() : nullptr;
      if (!command_processor) {
        REXLOG_ERROR("[GpuTrace] cannot capture: graphics command processor is unavailable");
        return;
      }
      command_processor->CallInThread([graphics]() {
        REXLOG_INFO("[GpuTrace] requesting one frame after the opening skip");
        graphics->RequestFrameTrace();
      });
    }
    if (REXCVAR_GET(friendly_order_trace) || REXCVAR_GET(friendly_position_trace)) {
      bool observed_positions = false;
      for (uint32_t sample = 0; sample < 90; ++sample) {
        if (wait_or_stop(std::chrono::seconds(2))) {
          return;
        }
        observed_positions |= SampleFormationPositions(runtime) != 0;
      }
      if (!observed_positions) {
        REXLOG_WARN("[FriendlyOrder] position sampler observed no formation members");
      }
    }
  });
}

void GameplayTest::Shutdown() {
  stop_requested_.store(true);
  g_stick_script_allowed.store(false, std::memory_order_relaxed);
  monitor_condition_.notify_all();
  if (monitor_thread_.joinable()) {
    monitor_thread_.join();
  }
  if (sampler_thread_.joinable()) {
    sampler_thread_.join();
  }
  if (memcard_thread_.joinable()) {
    memcard_thread_.join();
  }
  if (memory_sampler_thread_.joinable()) {
    memory_sampler_thread_.join();
  }
  ShutdownFriendlyGpuWriteTrace();
}

}  // namespace bfbc2
