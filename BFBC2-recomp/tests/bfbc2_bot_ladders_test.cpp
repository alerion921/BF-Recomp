// Standalone test. Link third_party/phoenix/nav.c as C. Optionally supply
// a surveyed BF2_SHARQI_PENINSULA .nav to exercise real pool geometry.
#include "../src/bfbc2_bot_ladders.h"
#include "../src/bfbc2_bot_detour.h"
#include "../src/bfbc2_bot_objectives.h"
#include "../src/bfbc2_bot_traffic.h"
#include "../src/bfbc2_capacity.h"
#include <cassert>
#include <cstdio>

using namespace bfbc2::bot_navigation;

static void CheckLeadership() {
  SquadGroup bots;
  bots.Add({11, 1, false, true, true, 0}, {}, 0);
  assert(!bots.Elect({}) && bots.leader == 11);
  SquadGroup first;
  first.Add({11, 1, false, true, true, 0}, bots, 1);
  first.Add({22, 1, true, false, false, 1}, bots, 1);
  assert(first.Elect(bots) && first.leader == 22 && first.locked);
  SquadGroup joined;
  joined.Add({33, 1, true, true, false, 2}, first, 2);
  joined.Add({22, 1, true, false, false, 1}, first, 2);
  joined.Add({11, 1, false, false, false, 0}, first, 2);
  assert(joined.Elect(first) && joined.leader == 22 && joined.locked);
  SquadGroup left;
  left.Add({11, 1, false, true, false, 0}, joined, 3);
  left.Add({33, 1, true, false, false, 2}, joined, 3);
  assert(left.Elect(joined) && left.leader == 33 && left.locked);
  SquadGroup reused;
  reused.Add({44, 1, true, false, false, 4}, left, 4);
  assert(reused.Elect(left) && reused.leader == 44 && !reused.locked);
}

static void CheckFlagOrders() {
  const Vec flag{0, 0, 8};
  std::vector<Goal> goals{Goal::Flag(10, flag, 2, true), Goal::Flag(20, {50, 0, 0}, 0, false)};
  const auto unassigned = [](const Goal&) { return 0; };
  assert(CaptureTarget(goals, 2, {}, unassigned) == &goals[1]);
  assert(CaptureTarget(goals, 1, {}, unassigned) == &goals[0]);
  assert(CaptureTarget(goals, 1, {20, 0, 0}, unassigned) == &goals[1]);
  assert(CaptureTarget(goals, 1, {}, [](const Goal& g) { return g.entity == 10 ? 3 : 0; }) == &goals[1]);
  // A spot is an order only for the leader, including when aiming at the icon.
  assert(!PingTarget(goals, {}, 0, .2f, false));
  assert(PingTarget(goals, {}, 0, .2f, true) == &goals[0]);
  assert(PingTarget(goals, {}, -1.57f, 0, true) == &goals[1]);
  assert(!PingTarget(goals, {}, .5f, 0, true));
  const SquadOrder attack{SquadOrder::kCapture, 1, 10, 1, 45};
  const SquadOrder follow{SquadOrder::kFollow, 2, 10, 1, 65};
  assert(attack.Active(goals, 1));
  // Neutralization switches the raising team before the flag is theirs.
  goals[0] = Goal::Flag(10, flag, 1, false);
  assert(attack.Active(goals, 60) && follow.Active(goals, 60));
  assert(CaptureTarget(goals, 1, {}, unassigned) == &goals[0]);
  goals[0] = Goal::Flag(10, flag, 1, true);
  assert(!attack.Active(goals, 61) && !follow.Active(goals, 61));
  assert(CaptureTarget(goals, 1, {}, unassigned) == &goals[1]);
  const SquadOrder defend{SquadOrder::kDefend, 1, 10, 1, 70};
  assert(defend.Active(goals, 61) && !defend.Active(goals, 70));
  goals[1] = Goal::Flag(20, {50, 0, 0}, 1, true);
  assert(!CaptureAvailable(goals, 1) && CaptureAvailable(goals, 2));
  assert(!CaptureTarget(goals, 1, {}, unassigned));
  assert(CaptureTarget(goals, 2, {}, unassigned) == &goals[0]);
  goals = {{Goal::kArm, 30, flag}};
  assert(!CaptureTarget(goals, 2, {}, unassigned));
  assert(!attack.Active(goals, 1) && !CaptureAvailable(goals, 1));
  assert(!PingTarget(goals, {}, 0, 0, false) && PingTarget(goals, {}, 0, 0, true));
  const SquadOrder station{SquadOrder::kStation, 1, 30, 1, 45};
  assert(station.Active(goals, 44) && !station.Active(goals, 45));
  goals = {{Goal::kDisarm, 40, flag}};
  assert(!station.Active(goals, 1) && !CaptureAvailable(goals, 2));
}

static void CheckConquestPush() {
  std::vector<Goal> goals{Goal::Flag(10, {}, 0, false), Goal::Flag(20, {180, 0, 0}, 2, true)};
  auto& first = goals[0];
  const auto busy = [](const Goal& g) { return g.entity == 20 ? 8 : 0; };
  first.group.Arrive(11, 1);
  first.group.Arrive(11, 1);
  first.group.Arrive(14, 1, false);  // crossing on another assignment
  assert(!MoveOn(goals, first, 1, 13));
  first.group.Arrive(12, 1);
  first.group.Arrive(13, 1);
  assert(!MoveOn(goals, first, 1, 11) && !MoveOn(goals, first, 1, 12));
  assert(MoveOn(goals, first, 1, 13) && MoveOn(goals, first, 1, 64));
  assert(CaptureTarget(goals, 1, {}, busy) == &goals[1]);
  first.group.Arrive(21, 2);
  assert(!MoveOn(goals, first, 1, 13));  // contested, stay and fight
  assert(CaptureTarget(goals, 1, {}, busy) == &first);

  first = Goal::Flag(10, {}, 1, true);
  first.group.Arrive(21, 2);
  first.group.Arrive(22, 2);
  assert(!first.Covered(2));
  first.group.Arrive(23, 2);
  assert(first.Covered(2) && first.Capturing(2, 23));
  assert(!MoveOn(goals, first, 2, 24));  // no other flag to take
  assert(CaptureTarget(goals, 2, {}, busy) == &first);

  // A loss starts at neutralization, not only when the other team finishes.
  first = Goal::Flag(10, {}, 2, false, &first);
  assert(first.lost_by == 1 && !first.Covered(2));
  first = Goal::Flag(10, {}, 2, true, &first);
  first = Goal::Flag(10, {}, 2, true, &first);
  const auto empty = [](const Goal&) { return 0; };
  assert(CaptureTarget(goals, 1, {120, 0, 0}, empty) == &first);
  assert(CaptureTarget(goals, 1, {120, 0, 0}, [](const Goal& g) { return g.entity == 10 ? 3 : 0; }) == &goals[1]);
  first = Goal::Flag(10, {}, 1, true, &first);
  assert(first.lost_by == 2 && !first.CaptureFor(1));

  assert(FlagSpawnCost(35, 30) < FlagSpawnCost(140, 30));
  assert(FlagSpawnCost(35, 30) < FlagSpawnCost(15, 2));
  GroundCrew crew{32, 0, 0};
  for (int i = 0; i < crew.alive && crew.CanRide(); ++i) ++crew.mounted;
  assert(crew.CanDrive());  // passengers cannot consume every driver slot
  for (int i = 0; i < crew.alive && crew.CanDrive(); ++i) ++crew.mounted, ++crew.drivers;
  assert(crew.drivers > 0 && crew.mounted <= crew.alive / 2);
  const GroundCrew lone{1, 0, 0};
  assert(lone.CanDrive() && !lone.CanRide());
}

static void CheckObjectiveDuties() {
  auto flag = Goal::Flag(10, {}, 0, false);
  assert(NeedsWorker(flag, 1, 11, false, 0, 2));
  assert(!NeedsWorker(flag, 1, 14, false, 0, 3));
  flag.group.Arrive(11, 1);
  flag.group.Arrive(12, 1);
  assert(NeedsWorker(flag, 1, 11, false, 0, 3));
  assert(!NeedsWorker(flag, 1, 13, false, 0, 0));
  assert(NeedsWorker(flag, 1, 13, true, 0, 3));  // explicit squad order
  flag = Goal::Flag(10, {}, 1, true);
  assert(!NeedsWorker(flag, 1, 11, false, 0, 0));
  assert(NeedsWorker(flag, 2, 21, false, 0, 0));

  const Goal arm{Goal::kArm, 20, {}, 0, 2};
  assert(NeedsWorker(arm, 2, 21, false, 0, 1));
  assert(!NeedsWorker(arm, 2, 23, false, 0, 2));
  assert(!NeedsWorker(arm, 1, 11, false, 0, 0));
  const Goal defuse{Goal::kDisarm, 30, {}, 0, 1};
  assert(NeedsWorker(defuse, 1, 11, false, 11, 3));
  assert(!NeedsWorker(defuse, 1, 12, false, 11, 0));
  assert(!NeedsWorker(defuse, 2, 21, false, 0, 0));
  assert(SupportDuty(.2f, false, false) == Duty::kHunt);
  assert(SupportDuty(.2f, true, false) == Duty::kPatrol);
  assert(SupportDuty(.9f, true, false) == Duty::kAmbush);
  assert(SupportDuty(.9f, false, true) == Duty::kPatrol);
}

static void CheckWalkingRoutes() {
  NavGrid* grid = nav_create("flag", 0, 0, 42, 3, 3);
  assert(grid && grid->w == 14);
  unsigned char drive[14 * NAV_LAYERS]{};
  for (int i = 0; i < grid->w; ++i) {
    const int node = i * NAV_LAYERS;
    grid->flags[node] = NAV_WALKABLE;
    grid->edges[node] = (i ? 1 << 4 : 0) | (i + 1 < grid->w ? 1 : 0);
    drive[node] = 1;
  }
  const Vec from{1.5f, 0, 1.5f}, flag{40.5f, 0, 1.5f};
  const auto wall = [](const float*, const float* to, float*, float*) -> int { return to[0] >= 15; };
  const auto step = WalkStride(grid, wall, from, flag);
  assert(step && step->x > from.x && step->x < 15);
  grid->edges[NAV_LAYERS] = 1 << 4;
  const auto short_step = WalkStride(grid, nullptr, from, flag);
  assert(short_step && short_step->x == 4.5f);  // take the last connected cell, not the gap
  assert(!WalkStride(grid, nullptr, *short_step, flag));
  grid->edges[NAV_LAYERS] |= 1;

  // No straight exit. Only the side opposite the first choice has a floor.
  const auto opening = [](Vec at, Vec& p) {
    if (p.z <= at.z + .5f) return false;
    p.y = .25f;
    return true;
  };
  assert(!WalkOut(from, flag, 0, opening));
  const auto exit = WalkOut(from, flag, 1, opening);
  assert(exit && exit->x > from.x && exit->z > from.z && exit->y == .25f);
  const auto along_wall = WalkOut(from, flag, -1, [](Vec at, Vec& p) { return p.x <= at.x; });
  assert(along_wall && along_wall->z > from.z + .9f);
  assert(!WalkOut(from, flag, -1, [](Vec, Vec&) { return false; }));
  assert(!WalkOut(from, *short_step, 1, [](Vec, Vec&) { return true; }));

  // Record the order in which the planner actually checks the routes.
  static std::vector<int> order;
  const auto clear = [](const float*, const float*, float*, float*) {
    const int owner = nav_active_path_owner();
    if (order.empty() || order.back() != owner) order.push_back(owner);
    return 0;
  };
  for (bool balanced : {false, true}) {
    nav_cancel_paths();
    order.clear();
    for (int owner : {0, 1, 64, 65}) {
      nav_set_path_owner(owner);
      nav_set_path_mask(owner >= 64 ? drive : nullptr);
      float points[12];
      nav_find_path(grid, clear, from.x, from.y, from.z, 10.5f, 0, 1.5f, points, 4);
      assert(nav_last_deferred());
    }
    nav_set_path_owner(-1);
    nav_set_path_mask(nullptr);
    for (int i = 0; i < 100 && nav_pending_paths(); ++i) {
      if (balanced) nav_process_paths_balanced(2);
      else nav_process_paths(2);
    }
    assert(!nav_pending_paths());
    if (balanced) assert((order == std::vector<int>{64, 0, 65, 1}));
    else assert((order == std::vector<int>{64, 65, 0, 1}));
  }

  // A disconnected driving start yields for a rescue scan. The walker
  // must get a turn first, without overwriting the driver's visited nodes.
  drive[2 * NAV_LAYERS] = 0;
  static float walker_start;
  const auto probe = [](const float* a, const float*, float*, float*) {
    const int owner = nav_active_path_owner();
    if (order.empty() || order.back() != owner) order.push_back(owner);
    if (owner == 0 && !walker_start) walker_start = a[0];
    return 0;
  };
  float points[12];
  const auto poll = [&](int owner, float x) {
    nav_set_path_owner(owner);
    nav_set_path_mask(owner == 64 ? drive : nullptr);
    const int n = nav_find_path(grid, probe, x, 0, from.z, owner == 64 ? flag.x : 4.5f, 0, flag.z, points, 4);
    nav_set_path_mask(nullptr);
    nav_set_path_owner(-1);
    return n;
  };
  for (bool cancel : {false, true}) {
    nav_cancel_paths();
    order.clear();
    walker_start = 0;
    poll(64, from.x);
    poll(0, 13.5f);
    assert(nav_path_waiting(64) && nav_path_waiting(0));
    nav_process_paths_balanced(8);
    assert(!nav_path_waiting(64) && nav_path_waiting(0) && nav_pending_paths() == 2);
    if (cancel) nav_cancel_path(64);
    poll(0, 10.5f);
    for (int i = 0; i < 100 && nav_pending_paths(); ++i) nav_process_paths_balanced(8);
    assert(!nav_pending_paths() && !order.empty() && order.front() == 0 && walker_start == 10.5f);
    assert(poll(0, 10.5f) == 1 && points[0] == 4.5f);
    if (cancel) {
      assert(order.size() == 1);
    } else {
      assert(order.back() == 64 && poll(64, from.x) == 2);
      assert(points[0] == 10.5f && points[3] == flag.x);
    }
  }
  nav_free(grid);
}

static void CheckShortLedges() {
  const auto level = [](float) { return std::optional<float>{10.f}; };
  const auto curb = [](float) { return std::optional<float>{9.5f}; };
  const auto lower = [](float) { return std::optional<float>{6.f}; };
  assert(VaultAttempt::LandingDrop(10, 1, true, false, level) == 0.f);
  assert(!VaultAttempt::LandingDrop(10, .7f, false, true, level));
  assert(VaultAttempt::LandingDrop(10, .7f, false, false, curb) == .5f);
  assert(VaultAttempt::LandingDrop(10, 1, true, false, lower) == 4.f);

  // Sharqi terrace: the first ray can hit the top of the low wall;
  // the street beyond it is six metres below the soldier.
  const auto terrace = [](float d) { return std::optional<float>{d < 2 ? 147.7f : 141.1f}; };
  assert(!VaultAttempt::LandingDrop(147.1f, 1, true, false, terrace));
  const auto drop = VaultAttempt::LandingDrop(147.1f, 1, true, true, terrace);
  assert(drop && std::abs(*drop - 6.f) < .01f);
  const auto narrow = [](float d) -> std::optional<float> {
    if (d > 2) return std::nullopt;
    return 9.f;
  };
  const auto cliff = [](float d) { return std::optional<float>{d < 2 ? 10.f : 3.f}; };
  assert(!VaultAttempt::LandingDrop(10, 1, true, true, narrow));
  assert(!VaultAttempt::LandingDrop(10, 1, true, true, cliff));

  const VaultAttempt jump{{1, 1, 1}, 4, 0, .65};
  assert(jump.Following(.4, 0));
  assert(jump.Following(1, -6));
  assert(!jump.Following(1, 0));
  assert(!jump.Following(2, -6));
}

static void CheckParapet() {
  // Sharqi: facing along the pavement, against the wall. The objective
  // is higher than the pavement, but the intervening street is lower.
  const Vec at{214.4f, 147.1f, -80.2f}, goal{103.2f, 152.3f, -85.4f};
  const Vec hit{214.f, 147.75f, -79.4f};
  Parapet p;
  assert(!p.Aim(at, {240, 147, -80}, hit, {1, 0, 0}));
  assert(p.Aim(at, goal, hit, {-1, 0, 0}));
  assert(std::sin(p.Heading()) < -.99f && p.face.hit.z == at.z);
  const auto street = [](Vec point) -> std::optional<float> {
    if (point.x > 212.f) return std::nullopt;  // facade, not the landing
    return 141.1f;
  };
  assert(p.CanLand(at.y, 141.1f, street));
  assert(!p.CanLand(at.y, 141.1f, [](Vec point) -> std::optional<float> {
    if (point.x < 211.f) return std::nullopt;
    return 141.1f;
  }));
  assert(!p.CanLand(at.y, 141.1f, [](Vec) { return std::optional<float>{140.4f}; }));

  p.Begin(0, true);
  assert(p.Step(at, 0, false) == Parapet::kBack);
  assert(p.Step({215.6f, 147, at.z}, .35, false) == Parapet::kTurn);
  assert(p.Step({215.6f, 147, at.z}, .5, true) == Parapet::kRun);
  assert(p.Step({215, 147, at.z}, .65, true) == Parapet::kJump);
  // Crowded against the wall: don't wait indefinitely for a clear run-up.
  p.Begin(1, true);
  assert(p.Step(at, 1.5, true) == Parapet::kRun);
  assert(p.Step(at, 1.6, true) == Parapet::kJump);
  p.Begin(2, false);
  assert(p.Step({215, 147, at.z + 1}, 2.2, true) == Parapet::kIdle);
}

static void CheckRoofExit() {
  const Vec roof{278, 178.4f, -78}, flag{103, 152.3f, -85};
  const auto clear = [](Vec, Vec) { return true; };
  const auto blocked = [](Vec, Vec) { return false; };
  const auto no_lip = [](Vec, Vec) { return false; };
  const auto street = [](Vec) { return std::optional<float>{146.9f}; };
  const auto edge = [](Vec p) { return std::optional<float>{p.z < -75 ? 178.4f : 152.6f}; };
  assert(RoofExit::Probe({278, 178.4f, -81}, flag, 0, edge, clear, no_lip, clear) == RoofExit::kApproach);
  assert(RoofExit::Probe(roof, flag, 0, edge, clear, no_lip, clear) == RoofExit::kApproach);
  // A thick parapet starts before the drop. Walk up to it, not through it.
  const auto before_wall = [](Vec, Vec to) { return to.z < -76.1f; };
  assert(RoofExit::Probe(roof, flag, 0, edge, clear, no_lip, before_wall) == RoofExit::kApproach);
  assert(RoofExit::Probe({278, 178.4f, -77}, flag, 0, edge, clear, no_lip, before_wall) == RoofExit::kJump);
  assert(RoofExit::Probe(roof, flag, 0, edge, clear, no_lip, blocked) == RoofExit::kNone);
  assert(RoofExit::Probe({278, 178.4f, -77}, flag, 0, edge, clear, no_lip, blocked) == RoofExit::kJump);
  // Sharqi: the sloping facade obscures the ground directly beyond the
  // low wall. The bot cannot walk any closer, but can jump out over it.
  const Vec corner{278.2f, 178.4f, -79.7f};
  const auto facade = [](Vec p) -> std::optional<float> {
    if (p.x > 274.f) return std::nullopt;
    return 146.9f;
  };
  const auto parapet = [](Vec from, Vec to) { return to.x < from.x - 1.f; };
  const float west = std::atan2(flag.x - corner.x, flag.z - corner.z);
  assert(RoofExit::Probe(corner, flag, west, facade, clear, parapet, blocked) == RoofExit::kJump);
  assert(RoofExit::Probe(corner, flag, west, facade, clear, no_lip, blocked) == RoofExit::kNone);
  assert(RoofExit::Probe(corner, flag, west, facade, blocked, parapet, blocked) == RoofExit::kNone);
  assert(RoofExit::Probe({280, 178.4f, -78}, flag, west, facade, clear, parapet, blocked) == RoofExit::kJump);
  assert(RoofExit::Probe(roof, flag, 0, street, blocked, no_lip, clear) == RoofExit::kNone);
  assert(RoofExit::Probe(roof, {274, 178.4f, -70}, 0, street, clear, no_lip, clear) == RoofExit::kNone);
  const auto ledge = [](Vec) { return std::optional<float>{170.f}; };
  const auto missing = [](Vec) { return std::optional<float>{}; };
  assert(RoofExit::Probe(corner, flag, west, ledge, clear, parapet, clear) == RoofExit::kNone);
  assert(RoofExit::Probe(corner, flag, west, missing, clear, parapet, clear) == RoofExit::kNone);
}

static void CheckStalledTravel() {
  StalledTravel travel;
  const Vec roof{278, 178.4f, -78};
  assert(!travel.Due(roof, 0, true));
  assert(!travel.NextProbe(roof, 1));
  assert(travel.NextProbe(roof, 1.5) == 0.f);
  assert(!travel.NextProbe(roof, 1.6));
  const auto left = travel.NextProbe(roof, 2), right = travel.NextProbe(roof, 2.5);
  assert(left && right && *left * *right < 0);
  assert(!travel.Stranded(2.5) && travel.Stranded(5));
  assert(!travel.NextProbe({278, 172.4f, -78}, 6));
  assert(!travel.Due({279, 179.3f, -78}, 30, true));
  assert(!travel.NextProbe(roof, 30));
  assert(travel.Due(roof, 30.1, true));
  assert(!travel.Due(roof, 31, false));
  assert(!travel.NextProbe(roof, 40) && !travel.Stranded(40));
  assert(!travel.Due(roof, 55, true));
  assert(!travel.Due({281, 178.4f, -78}, 84, true));
  assert(!travel.Due({281, 178.4f, -78}, 86, true));
  assert(!travel.Due({281, 152.6f, -78}, 115, true));
  assert(StalledTravel::SameSpawn(roof, {290, 179, -75}));
  assert(!StalledTravel::SameSpawn(roof, {278, 147, -78}));
  assert(!StalledTravel::SameSpawn(roof, {230, 179, -78}));
}

static void CheckFenceRoute() {
  assert(FenceResponse(true, true, false, true, false) == FenceAction::kFire);
  assert(FenceResponse(true, true, false, true, true) == FenceAction::kFire);
  assert(FenceResponse(true, false, false, true, true) == FenceAction::kFire);
  assert(FenceResponse(true, false, true, true, false) == FenceAction::kMelee);
  assert(FenceResponse(true, false, false, true, false) == FenceAction::kAvoid);
  assert(FenceResponse(true, true, true, false, true) == FenceAction::kAvoid);
  assert(FenceResponse(false, true, true, true, true) == FenceAction::kAvoid);
  assert(SamePanel({1, 1, 1}, {1.05f, 1.1f, 1}));
  assert(!SamePanel({1, 1, 1}, {1, 1, .5f}));
  const VaultAttempt vault{{1, 1, 1}, 5};
  assert(vault.FailedHere({1.4f, .65f, 1}, 4));
  assert(!vault.FailedHere({1, 3, 1}, 4));
  assert(!vault.FailedHere({1, 1, 1}, 5));
  // The front row has a fence. The back row is a longer, open detour.
  NavGrid* grid = nav_create("fence", 0, 0, 6, 6, 3);
  assert(grid);
  constexpr int a = 0, b = NAV_LAYERS, c = 2 * NAV_LAYERS, d = 3 * NAV_LAYERS;
  for (int node : {a, b, c, d}) grid->flags[node] = NAV_WALKABLE;
  grid->edges[a] = grid->edges[b] = 1 << 2;
  grid->edges[c] = (1 << 6) | (1 << 0);
  grid->edges[d] = (1 << 6) | (1 << 4);
  grid->fences[a] = 1 << 1;
  grid->fences[b] = 1 << 5;
  assert(!MarkedFence(*grid, a, b));  // offset doorway
  grid->fences[a] = 1 << 0;
  assert(!MarkedFence(*grid, a, b));  // no matching return crossing
  grid->fences[b] = 1 << 4;
  assert(MarkedFence(*grid, a, b) && MarkedFence(*grid, b, a));
  grid->flags[b + 1] = NAV_WALKABLE;
  grid->height[b + 1] = 4;
  grid->fences[b + 1] = 1 << 4;
  assert(!MarkedFence(*grid, a, b + 1));  // wrong floor
  assert(!MarkedFence(*grid, a, d));

  const auto wall = [](const float* from, const float* to, float*, float*) -> int {
    return (from[0] < 3) != (to[0] < 3) && std::min(from[2], to[2]) < 3;
  };
  unsigned char danger[4 * NAV_LAYERS]{};
  danger[c] = danger[d] = 255;
  for (int owner : {-1, 0}) {
    nav_set_path_owner(owner);
    // Prefer the short walk. When that route is costly, use the crossing
    // unless a live failure or server rule vetoes it.
    for (int scenario : {0, 1, 2}) {
      if (scenario > 0) nav_set_danger(grid, danger);
      if (scenario == 2) nav_set_fence_filter([](int, int) { return 0; });
      float points[3 * 8];
      int n = 0;
      for (int i = 0; i < 100; ++i) {
        n = nav_find_path(grid, wall, 1.5f, 0, 1.5f, 4.5f, 0, 1.5f, points, 8);
        if (!nav_last_deferred()) break;
        nav_process_paths(2);
      }
      assert(n > 0 && points[3 * n - 3] == 4.5f && points[3 * n - 1] == 1.5f);
      bool went_around = false;
      for (int i = 0; i < n; ++i) went_around |= points[3 * i + 2] > 3;
      assert(went_around == (scenario != 1));
      nav_set_fence_filter(nullptr);
      nav_set_danger(nullptr, nullptr);
    }
  }
  nav_free(grid);
}

static void CheckBlockedSpawn() {
  // The spawn snaps across the wall into the row leading straight to
  // the objective. Back up to the west cell and leave via the back row.
  NavGrid* grid = nav_create("spawn", 0, 0, 9, 6, 3);
  assert(grid);
  constexpr int a = 0, b = NAV_LAYERS, goal = 2 * NAV_LAYERS, c = 3 * NAV_LAYERS, d = 4 * NAV_LAYERS;
  for (int node : {a, b, goal, c, d}) grid->flags[node] = NAV_WALKABLE;
  grid->edges[a] = 1 << 2;
  grid->edges[b] = (1 << 2) | (1 << 0);
  grid->edges[goal] = 1 << 4;
  grid->edges[c] = (1 << 6) | (1 << 0);
  grid->edges[d] = (1 << 6) | (1 << 4);
  const auto wall = [](const float* from, const float* to, float*, float*) -> int {
    if ((from[0] < 3.75f) == (to[0] < 3.75f)) return 0;
    const float t = (3.75f - from[0]) / (to[0] - from[0]);
    return from[2] + t * (to[2] - from[2]) < 3;
  };
  const float spawn[]{3.1f, 0, 1.5f};
  for (bool sealed : {false, true}) {
    if (sealed) grid->flags[a] = grid->flags[c] = 0;
    for (int owner : {-1, 2}) {
      nav_set_path_owner(owner);
      float points[24];
      int n = 0;
      for (int i = 0; i < 100; ++i) {
        n = nav_find_path(grid, wall, spawn[0], spawn[1], spawn[2], 7.5f, 0, 1.5f, points, 8);
        if (!nav_last_deferred()) break;
        nav_process_paths(2);
      }
      assert(!nav_last_deferred());
      if (sealed) {
        assert(n == 0);
        continue;
      }
      assert(n > 0 && points[0] < spawn[0]);
      const float* previous = spawn;
      for (int i = 0; i < n; ++i) {
        assert(nav_segment_clear(wall, previous, points + 3 * i));
        previous = points + 3 * i;
      }
      assert(previous[0] == 7.5f && previous[2] == 1.5f);
    }
  }
  nav_set_path_owner(-1);
  nav_free(grid);

  // The closest road centre is on the other side of a fence. The real
  // vehicle can join the cell to its west and drive around the back.
  grid = nav_create("garage", 0, 0, 15, 10, 5);
  assert(grid);
  constexpr int e = 5 * NAV_LAYERS;
  unsigned char drive[6 * NAV_LAYERS]{};
  for (int node : {a, b, goal, c, d, e}) {
    grid->flags[node] = NAV_WALKABLE;
    drive[node] = 1;
  }
  grid->edges[a] = 1 << 2;
  grid->edges[b] = (1 << 4) | 1;
  grid->edges[c] = grid->edges[d] = 1;
  grid->edges[e] = 1 << 6;
  grid->edges[goal] = 1 << 4;
  const auto fence = [](const float* from, const float* to, float*, float*) -> int {
    return (from[0] < 6) != (to[0] < 6) && std::min(from[2], to[2]) < 5;
  };
  nav_set_path_mask(drive);
  nav_set_path_owner(64);
  nav_set_vehicle_width(Footprint(true).width);
  float out[24];
  int count = 0;
  for (int i = 0; i < 100; ++i) {
    count = nav_find_path(grid, fence, 5.1f, 0, 2.5f, 12.5f, 0, 2.5f, out, 8);
    if (!nav_last_deferred()) break;
    nav_process_paths_balanced(2);
  }
  assert(count >= 3 && out[0] == 2.5f && out[3 * count - 3] == 12.5f && out[3 * count - 1] == 2.5f);
  nav_set_vehicle_width(1.5f);
  nav_set_path_owner(-1);
  nav_set_path_mask(nullptr);
  nav_free(grid);
}

static void CheckCrossingWaypoints() {
  // Even with clear rays right now, smoothing must retain the actual
  // approach and landing of a crossing in the middle of a straight route.
  NavGrid* grid = nav_create("crossing", 0, 0, 12, 3, 3);
  assert(grid && grid->w == 4);
  for (int i = 0; i < 4; ++i) {
    const int node = i * NAV_LAYERS;
    grid->flags[node] = NAV_WALKABLE;
    grid->edges[node] = 1 << (i % 2 ? 4 : 0);
  }
  constexpr int a = NAV_LAYERS, b = 2 * NAV_LAYERS;
  const float start[]{1.5f, 0, 1.5f}, end[]{10.5f, 0, 1.5f};
  float points[24];
  const auto plan = [&](int owner, NavRayFn ray) {
    nav_set_path_owner(owner);
    for (int i = 0; i < 100; ++i) {
      const int n = nav_find_path(grid, ray, start[0], start[1], start[2], end[0], end[1], end[2], points, 8);
      if (!nav_last_deferred()) return n;
      nav_process_paths(2);
    }
    return -1;
  };
  grid->fences[a] = 1;
  grid->fences[b] = 1 << 4;
  for (int owner : {-1, 1}) {
    assert(plan(owner, nullptr) == 3);
    assert(points[0] == 4.5f && points[3] == 7.5f && points[6] == 10.5f);
  }
  grid->edges[a] |= 1;
  grid->edges[b] |= 1 << 4;
  grid->fences[a] = 1 << 1;
  grid->fences[b] = 1 << 5;
  nav_set_fence_filter([](int, int) { return 0; });
  assert(!nav_direct_route(grid, nullptr, start, end));
  for (int owner : {-1, 1}) {
    assert(plan(owner, [](const float* from, const float* to, float*, float*) -> int {
      return (from[0] < 6) != (to[0] < 6) && std::abs(from[2] - 1.5f) < .25f;
    }) == 4);
    assert(points[0] == 4.5f && points[3] == 6.f && std::abs(points[5] - 1.5f) == .5f && points[6] == 7.5f);
  }
  nav_set_fence_filter(nullptr);

  // A parked driver's first few metres are not a collision-free bubble.
  grid->fences[a] = grid->fences[b] = 0;
  unsigned char drive[4 * NAV_LAYERS]{};
  for (int i = 0; i < 4; ++i) drive[i * NAV_LAYERS] = 1;
  nav_set_path_mask(drive);
  for (int owner : {-1, 64}) {
    assert(plan(owner, [](const float* from, const float* to, float*, float*) -> int {
      return (from[0] < 5.5f) != (to[0] < 5.5f);
    }) == 0);
  }
  nav_set_path_mask(nullptr);
  nav_set_path_owner(-1);
  nav_free(grid);
}

static void CheckApproach() {
  // Walk west through the door before turning north and then east again.
  std::vector<ApproachNode> nodes{
      {{0, 0, 0}, 0, 0, 1}, {{-.6f, 0, 0}, -1, 0, 2}, {{-1.2f, 0, 0}, -2, 0, 3},
      {{-1.2f, 0, .6f}, -2, 1, 4}, {{-.6f, 0, .6f}, -1, 1, -1}};
  const auto clear = [](Vec, Vec) { return true; };
  assert(FollowApproach(nodes, 0, {}, clear) == 2);
  assert(FollowApproach(nodes, 0, {}, [](Vec, Vec) { return false; }) == 1);
  assert(FollowApproach(nodes, 2, {-.6f, 0, .35f}, clear) == 2);
  assert(FollowApproach(nodes, 2, {-1.2f, 2, 0}, clear) == 2);
  assert(FollowApproach(nodes, 2, nodes[2].at, clear) == 3);
  const Vec through{-1.2f, 0, .32f};
  assert(FollowApproach(nodes, 2, through, clear) == 3);
  assert(FollowApproach(nodes, 2, through, [](Vec, Vec) { return false; }) == 2);
  assert(FollowApproach(nodes, 2, {-1.2f, 2, .32f}, clear) == 2);
  nodes[2].jump = true;
  assert(FollowApproach(nodes, 2, through, clear) == 2);
  nodes[1].climb = 0;
  assert(FollowApproach(nodes, 0, {}, clear) == 1);
  assert(FollowApproach(nodes, 1, nodes[1].at, clear) == 1);
}

static void CheckTraffic() {
  const Hull tank = Footprint(true), car = Footprint(false);
  assert(TrafficAhead(tank, tank, 12, 8, 0, 0, 0, 1).limit == 0);
  // A stopped leader used to draw the follower inside its own pass threshold.
  const auto queue = TrafficAhead(car, tank, 0, 10, 0, 0, 0, 1);
  assert(queue.limit == 0 && queue.gap > 1.5f);
  assert(TrafficAhead(car, tank, 0, 11.5f, 0, 0, 0, 1, true).limit >= 3);
  assert(TrafficAhead(car, tank, 0, 10, 0, 4, 0, 1).limit >= 4);
  const auto convoy = TrafficAhead(car, car, 15, 16, 0, 7, 0, 1);
  assert(convoy.limit > 7 && convoy.limit < 15);
  const auto pulling_away = TrafficAhead(car, car, 6, 10, 0, 9, 0, 1);
  assert(pulling_away.gap > 0 && pulling_away.limit >= 9);
  assert(TrafficAhead(car, car, 15, 16, 4, 7, 0, 1).limit > 22);
  const auto opposing = TrafficAhead(tank, tank, 12, 30, 0, -12, 0, -1);
  assert(opposing.oncoming && opposing.limit < 12);
  assert(TrafficAhead(car, car, 10, 12, -12, 0, 10, 0).crossing);
  assert(!TrafficAhead(car, car, 10, 12, 12, 0, 10, 0).crossing);
  assert(TrafficAhead(car, tank, 8, -5, 0, 0, 0, -1).limit > 22);
  const float open = CruiseSpeed(false, false, .05f, 0, 0, 150);
  assert(open > 15 && CruiseSpeed(true, false, 0, 0, 0, 150) > 11);
  assert(CruiseSpeed(false, false, 0, 1.5f, 8, 150) < open / 2);
  assert(CruiseSpeed(false, true, 0, 0, 0, 150) < open);
  assert(!ApproachesGoal(100, 3.1f - .65f, 9));
  assert(!ApproachesGoal(10, 1.4f, 9));
  assert(ApproachesGoal(100, 1.4f, 9));
  assert(InPivotSweep(tank, car, -6, 0));
  assert(!InPivotSweep(tank, car, -6, 6));
  assert(TankExit(.2f, 1, [](float angle) { return angle < -3; }) < -3);
  assert(TankExit(-2.4f, 1, [](float) { return true; }) == -2.4f);
  assert(!TankExit(.2f, 1, [](float) { return false; }));

  RoadReports roads;
  const Vec end{0, 0, 40};
  roads.Report({0, 0, 25}, 1);
  roads.Report({1, 0, 12}, 2);
  roads.Report({0, 6, 6}, 3);  // overpass
  roads.Report({0, 0, -4}, 4);
  const auto* block = roads.Ahead({}, end, tank.width, 5);
  assert(block && block->z == 12);
  assert(!roads.Ahead({}, {20, 0, 20}, car.width, 5));
  assert(!roads.Ahead({}, {0, 0, 10}, car.width, 5));
  assert(!roads.Ahead({}, end, tank.width, 21));
  assert(BypassTurn(1, 12, [](float turn) { return turn < 0; }) == -.4f);
  assert(BypassTurn(-1, 3, [](float) { return true; }) < -.9f);
  assert(!BypassTurn(1, 12, [](float) { return false; }));
}

static void CheckRoadDeparture() {
  // The cheap street goes east out of spawn and then north. The straight
  // diagonal is drivable but would miss the exit through the perimeter.
  NavGrid* grid = nav_create("departure", 0, 0, 27, 27, 3);
  assert(grid && grid->w == 9 && grid->h == 9);
  unsigned char drive[9 * 9 * NAV_LAYERS]{};
  for (int z = 0; z < 9; ++z) {
    for (int x = 0; x < 9; ++x) {
      const int node = (z * 9 + x) * NAV_LAYERS;
      grid->flags[node] = NAV_WALKABLE;
      grid->edges[node] = 0xff;
      drive[node] = DriveClass(4, z == 0 || x == 8 ? 3 : 0);
    }
  }
  const Vec spawn{1.5f, 0, 1.5f}, goal{25.5f, 0, 25.5f};
  const auto clear = [](const float*, const float*, float*, float*) { return 0; };
  nav_set_path_mask(drive);
  for (int owner : {64, 65, 66}) {
    // Only 36 cells can be reached before this gap. Keep the road to
    // the gap instead of looking for a new start on the other side.
    const bool gap = owner == 66;
    if (gap) {
      for (int x = 0; x < 9; ++x) drive[(4 * 9 + x) * NAV_LAYERS] = 0;
    }
    nav_set_path_owner(owner);
    nav_set_vehicle_width(Footprint(owner != 64).width);
    float points[24];
    int n = 0;
    for (int i = 0; i < 100; ++i) {
      n = nav_find_path(grid, clear, spawn.x, 0, spawn.z, goal.x, 0, goal.z, points, 8);
      if (!nav_last_deferred()) break;
      nav_process_paths_balanced(2);
    }
    assert(n >= 2 && nav_last_partial() == gap);
    assert(points[0] >= 22.5f && points[2] == spawn.z);
    assert(points[3 * n - 3] == goal.x && points[3 * n - 1] == (gap ? 10.5f : goal.z));
  }
  nav_set_vehicle_width(1.5f);
  nav_set_path_owner(-1);
  nav_set_path_mask(nullptr);
  nav_free(grid);

  const Vec bend{25.5f, 0, 1.5f};
  assert(!ReachedBend(spawn, spawn, bend, goal));
  assert(!ReachedBend(spawn, {15, 0, 2}, bend, goal));
  assert(ReachedBend(spawn, {24, 0, 1.5f}, bend, goal));
  assert(ReachedBend(spawn, {26, 0, 10}, bend, goal));
  assert(!ReachedBend(spawn, {15, 0, 1.5f}, bend, {12, 0, 10}));
  assert(TurningAway(0, 1.57f, 8, 10));   // the wall is beyond the turn
  assert(!TurningAway(0, 1.57f, 16, 5));  // the lane itself is blocked
}

static void CheckDriveProgress() {
  DriveProgress drive;
  const Vec start{-164, 142.5f, -258};
  assert(!drive.Track(start, 10));
  assert(!drive.Due(13.9, 0));
  // A short reverse, braking and a different route back to the same spot
  // must not postpone recovery. Don't interrupt a car pulling away.
  assert(!drive.Track({-164, 142.5f, -260.5f}, 13));
  assert(!drive.Track(start, 14));
  assert(!drive.Due(14, 3) && drive.Due(14, 0));
  assert(!drive.Due(14, 0, true, false));
  assert(drive.Due(14, 0, true, true));  // a stopped queue still needs recovery
  drive.Retry(start, 14);
  assert(!drive.Due(15, 0) && drive.Due(18, 0));
  drive.Retry(start, 18);
  assert(!drive.Track({-160, 142.5f, -252}, 19));
  assert(!drive.Track(start, 20) && drive.attempts == 2);
  assert(drive.Track({-150, 142.5f, -252}, 21));
  assert(!drive.Due(22, 0));
  drive = {};  // Boarding or holding the point is not a stalled drive.
  assert(!drive.Due(60, 0));
  assert(!drive.Track(start, 60) && !drive.Due(60, 0));
}

static void CheckTankRun() {
  // Sharqi: the tank crossed the old four-metre threshold repeatedly,
  // but each turnaround was still beside the same spawn fence.
  DriveProgress drive;
  const Vec spawn{246.2f, 147, -29.1f};
  drive.Track(spawn, 0);
  drive.Retry(spawn, 4);
  assert(!drive.Track({244.2f, 147, -34.4f}, 19));
  assert(drive.Due(19, 0));
  drive.Retry({244.2f, 147, -34.4f}, 19);
  assert(!drive.Track({249, 147, -34}, 29));
  assert(!drive.Track({245.2f, 146.9f, -32}, 44));
  assert(drive.Track({234, 147, -40}, 50));

  const auto straight = TankRunHeading(0, 0, 1, {}, [](float angle) { return angle == 0; });
  assert(straight && *straight == 0);
  const auto bend = TankRunHeading(0, 0, 1, {}, [](float angle) { return angle < -.3f && angle > -.5f; });
  assert(bend && *bend == -.35f);
  const auto alternate = TankRunHeading(0, -3.1f, 1, 3.1f, [](float) { return true; });
  assert(alternate && std::cos(*alternate - 3.1f) < .85f);
  assert(!TankRunHeading(1, 2, 1, {}, [](float) { return false; }));
}

static void CheckDetour() {
  assert(!PassedThrough({}, {2, 0, 0}, {.1f, 0, 0}));
  assert(PassedThrough({}, {2, 0, 0}, {2, 0, 2}));
  assert(RouteScore(8, 1) == 8 && RouteScore(3, 1) == 3);
  assert(RouteScore(-6, 1) < 0 && RouteScore(-6, 3) > 0);
  // The objective is east. The only doorway is in the west wall.
  const auto floor = [](Vec, Vec& p) {
    if (p.x == -2 && p.z == 0) return true;
    return std::max(std::abs(p.x), std::abs(p.z)) != 2;
  };
  const auto reached = [](Vec p) { return p.x == 3 && p.z == 0; };
  const auto noFallback = [](Vec) { return -std::numeric_limits<float>::infinity(); };
  const auto normal = [](Vec) { return 1.f; };
  Detour route;
  route.Begin({}, {3, 0, 0});
  while (!route.open.empty()) route.Advance(floor, reached, noFallback, normal);
  assert(route.connected && !route.path.empty() && reached(route.path.back()));
  bool outside = false;
  Vec previous{};
  for (Vec p : route.path) {
    assert(floor(previous, p));
    assert(std::hypot(p.x - previous.x, p.z - previous.z) < .71f);
    if (p.x < -2) outside = true;
    previous = p;
  }
  assert(outside);

  const auto trail = route.path;
  route.Begin({}, {3, 0, 0});
  route.trail = trail;
  while (!route.open.empty()) route.Advance(floor, reached, noFallback, normal);
  assert(route.connected && route.expanded == 0 && reached(route.path.back()));

  // Closing that door must not turn a reachable corner into a complete route.
  route.Begin({}, {3, 0, 0});
  route.trail = trail;
  const auto sealed = [](Vec, Vec& p) { return std::max(std::abs(p.x), std::abs(p.z)) < 2; };
  while (!route.open.empty()) route.Advance(sealed, reached, [](Vec p) { return p.z; }, normal);
  assert(!route.connected && !route.path.empty() && route.path.back().z == 1.5f);
}

static void CheckRoomEscape() {
  FootTrail shortLaps;
  for (int i = 0; i < 5; ++i)
    assert(shortLaps.Record({i % 2 ? 1.25f : 0.f, 0, 0}, i + 1) == (i == 4));
  FootTrail trail;
  double now = 0;
  // Enter from the west, then pace between the two ends of the room.
  for (int x : {-5, -4, -3, -2, -1, 0, 1, 0, -1, 0, 1, 0}) {
    now += .25;
    assert(!trail.Record({float(x), 0, 0}, now));
  }
  const Vec inside{-1, 0, 0}, outside{-4, 0, 0};
  assert(trail.Record(inside, now + .25));
  assert(!trail.Reenters(inside, outside));
  assert(trail.Reenters(outside, {5, 0, 0}));
  assert(!trail.Reenters({-4, 3, 0}, {5, 3, 0}));

  const auto normal = [](Vec) { return 1.f; };
  const auto noFallback = [](Vec) { return -std::numeric_limits<float>::infinity(); };
  Detour route;
  route.Begin(inside, {30, 0, 0});
  route.trail = trail.WayOut();
  while (!route.open.empty()) {
    route.Advance([](Vec, Vec& p) { return p.z == 0; }, [](Vec) { return false; }, noFallback, normal, true);
  }
  // No through route yet: leave via the entrance, without replaying the
  // laps or recording this retreat as a successful shortcut.
  assert(!route.connected && !route.path.empty() && AtStep(route.path.back(), outside));
  for (Vec p : route.path) assert(p.x <= inside.x);

  // A newly blocked entrance invalidates the trail. Search the other way.
  route.Begin(inside, {30, 0, 0});
  route.trail = trail.WayOut();
  const auto floor = [](Vec, Vec& p) { return p.x == -1 && p.z >= 0; };
  while (!route.open.empty()) {
    route.Advance(floor, [](Vec p) { return p.z >= 3; }, noFallback, normal, true);
  }
  assert(route.connected && !route.path.empty() && route.path.back().z == 3);
  route.continuation = Vec{-1, 0, 7.9f};
  size_t on = 0;
  const auto clear = [](Vec, Vec) { return true; };
  for (Vec p : route.path) {
    const Vec* next = route.Next(p, on, clear);
    assert(next && next->z > p.z);
  }
  assert(route.Next({-1, 0, 5}, on, clear) && !route.Next(*route.continuation, on, clear));
  on = route.path.size() - 1;
  const Vec past_exit{-1, 0, 3.4f};
  assert(route.Next(past_exit, on, [](Vec, Vec) { return false; }) == &route.path.back());
  assert(route.Next(past_exit, on, clear) == &*route.continuation);
  route.path = {{-1, 0, 2.75f}, {-1, 0, 3}};
  on = 0;
  assert(route.Next({-1, 0, 3.1f}, on, clear) == &*route.continuation);
  assert(route.Next({-1, 0, 7.6f}, on, clear) == &*route.continuation);
  assert(!route.Next({-1, 0, 8.2f}, on, clear));
  assert(route.Next({-1, 0, 7.6f}, on, [](Vec, Vec) { return false; }) == &*route.continuation);
  assert(route.Next({-1, 0, 9.f}, on, clear) == &*route.continuation);
  assert(!trail.Record(outside, now + 15));
  assert(!trail.Reenters(outside, inside));
}

static void CheckWallEscape() {
  // A long continuation stalled at the wall. Reject both search spacings
  // through that contact, but leave the side exit and the return leg open.
  const Vec blocked{4, 0, 0};
  assert(RepeatsBlockedStep({}, blocked, {}, {.25f, 0, 0}));
  assert(RepeatsBlockedStep({}, blocked, {}, {.7f, 0, 0}));
  assert(!RepeatsBlockedStep({}, blocked, {}, {0, 0, .7f}));
  assert(!RepeatsBlockedStep({}, blocked, {1, 0, 0}, {}));
  assert(!RepeatsBlockedStep({}, blocked, {0, 3, 0}, {1, 3, 0}));
  assert(!RepeatsBlockedStep({}, blocked, {0, 0, .7f}, {1, 0, .7f}));

  // The only end of this wall is beyond the local flood. A return wall
  // forces the soldier west first, away from the objective to the east.
  float opening = 18;
  const auto floor = [&](Vec, Vec& p) {
    if (p.x > .5f && p.x < 1.8f && p.z < opening) return false;
    return !(p.x > -3 && p.x <= .5f && p.z > 2 && p.z < 3);
  };
  const WallFace face{{1, 1.15f, 0}, {-1, 0, 0}};
  const auto search = [&](Detour& route) {
    const auto connect = [&](Vec p) {
      assert(face.Across(p));
      return p.x >= 2;
    };
    const auto normal = [](Vec) { return 1.f; };
    while (!route.open.empty()) route.Advance(floor, connect, normal, normal);
    assert(route.connected && !route.path.empty() && !route.expanded);
    Vec from = route.origin;
    for (Vec p : route.path) {
      assert(floor(from, p) && std::hypot(p.x - from.x, p.z - from.z) <= .71f);
      from = p;
    }
    assert(from.x >= 2 && from.z >= opening);
  };
  Detour first;
  first.Begin({}, {6, 0, 0});
  first.wall.emplace().face = face;
  search(first);
  assert(std::any_of(first.path.begin(), first.path.end(), [](Vec p) { return p.x <= -3; }));

  // Another spawn, a different objective, but the same wall. Recheck
  // the connector and the old route, then find a new exit if it closed.
  const Vec spawn{-.75f, 0, 7};
  const WallFace nearby{{1, 1.15f, 7}, {-1, 0, 0}};
  for (bool closed : {false, true}) {
    if (closed) opening = 21;
    Detour next;
    next.Begin(spawn, {10, 0, 4});
    next.wall.emplace().face = nearby;
    next.trail = nearby.Join(spawn, face, first.path);
    assert(!next.trail.empty());
    search(next);
    assert((next.wall->turns > 0) == closed);
  }
  assert(nearby.Join(spawn, {face.hit, {1, 0, 0}}, first.path).empty());
}

static void CheckLongWall() {
  // The exit comes out past a turn. Take the clear onward leg rather
  // than returning to the doorway, but never skip a ladder's foot.
  const std::vector<Vec> way{{0, 0, 0}, {0, 0, 3}, {2, 0, 3}, {6, 0, 3}};
  const auto ahead = [](Vec p) { return p.x == 2; };
  assert(Detour::Rejoin(way, 1, -1, ahead) == 2);
  assert(!Detour::Rejoin(way, 1, 2, ahead));
  assert(Detour::Rejoin(way, 1, 2, [](Vec) { return true; }) == 1);
  assert(!Detour::Rejoin(way, 3, -1, ahead));

  // A single lane leads along the wall, then turns beyond the first grid.
  const auto floor = [](Vec, Vec& p) {
    return (p.x == 0 && p.z >= 0 && p.z <= 16) || (p.z == 16 && p.x >= 0 && p.x <= 3);
  };
  const auto reached = [](Vec p) { return p.x == 3 && p.z == 16; };
  const auto normal = [](Vec) { return 1.f; };
  const auto along = [](Vec p) { return p.z; };
  Detour route;
  // The best-scoring cell is right beside the soldier. Release a lower
  // scoring stride only if its endpoint is outside the previous loop.
  route.Begin({}, {3, 0, 0});
  for (int i = 0; i < 7; ++i)
    route.Advance(floor, reached, [](Vec p) { return -p.z; }, normal);
  FootTrail loop;
  loop.until = 12;
  loop.points.push_back({0, 0, 3});
  assert(!route.TakeProgress(&loop));
  loop.points.front() = {};
  assert(route.TakeProgress(&loop) && !route.connected && route.path.back().z == 3);

  // A busy search can release a checked stretch, but not report it as
  // a completed escape. Continue from the walked end, not the old origin.
  for (bool wall : {false, true}) {
    route.Begin({}, {3, 0, 0});
    if (wall) route.wall.emplace().face = {{1, 1, 0}, {-1, 0, 0}};
    assert(!route.TakeProgress());
    for (int i = 0; i < 16 && !route.open.empty(); ++i) {
      route.Advance(floor, reached, along, normal);
      if (route.TakeProgress()) break;
    }
    assert(!route.connected && route.open.empty() && !route.path.empty());
    const Vec end = route.path.back();
    assert(end.x == 0 && end.z >= 3 && end.z < 6);
    assert(route.Extend(end) && route.origin.z == end.z && route.DoublesBack(end, {}));
    if (wall) assert(route.wall && !route.wall->turns && route.wall->face.hit.x == 1);
  }
  route.Begin({}, {3, 0, 0});
  while (!route.open.empty()) route.Advance(floor, reached, along, normal);
  assert(!route.connected && !route.path.empty());
  const Vec corner = route.path.back();
  const bool extended = route.Extend(corner);
  assert(extended && route.DoublesBack(corner, {0, 0, -5}));
  assert(!route.DoublesBack({0, 3, 5}, {0, 3, -5}));
  while (!route.open.empty()) route.Advance(floor, reached, along, normal);
  assert(route.connected && reached(route.path.back()) && !route.Extend(route.path.back()));

  // The only opening in the jamb lies between coarse samples.
  const auto doorway = [](Vec, Vec& p) {
    return p.x >= 0 && p.x <= 2 && std::abs(p.z) <= .5f && (p.x != 1 || p.z == .25f);
  };
  const auto through = [](Vec p) { return p.x == 2; };
  for (bool fine : {false, true}) {
    route.Begin({}, {2, 0, 0}, fine);
    while (!route.open.empty()) route.Advance(doorway, through, along, normal);
    assert(route.connected == fine);
  }
}

int main(int argc, char** argv) {
  CheckLeadership();
  CheckFlagOrders();
  CheckConquestPush();
  CheckObjectiveDuties();
  CheckWalkingRoutes();
  CheckShortLedges();
  CheckParapet();
  CheckRoofExit();
  CheckStalledTravel();
  CheckFenceRoute();
  CheckBlockedSpawn();
  CheckCrossingWaypoints();
  CheckApproach();
  CheckTraffic();
  CheckRoadDeparture();
  CheckDriveProgress();
  CheckTankRun();
  CheckDetour();
  CheckRoomEscape();
  CheckWallEscape();
  CheckLongWall();
  Crossing c{{{0, 0, 0}, 0, 1, 3.6f}};
  assert(!c.Measure([](Vec&, float, float) { return false; }));
  assert(c.Measure([](Vec& p, float, float) {
    p.y = p.z > 0 ? -0.15f : 2.85f;
    return true;
  }));
  assert(c.ReachableFrom({4, 0, 6}));
  assert(!c.ReachableFrom({4, 3, 6}));
  assert(!c.ReachableFrom({0, 0, -3}));
  Climb climb;
  climb.Begin(c, 0, false);
  for (int i = 0; i < 8; ++i) assert(climb.Step({0, 0, 16.f - i * 2}, i) == Climb::kApproach);
  assert(climb.Step(c.foot, 8) == Climb::kMount);
  assert(climb.Step({0, 1, 0.4f}, 9) == Climb::kUp);
  assert(climb.Step({0, 2.82f, -0.2f}, 10) == Climb::kOff);
  assert(climb.Step(c.exit, 11) == Climb::kDone);
  climb.Begin(c, 12, false);
  assert(climb.Step(c.foot, 12) == Climb::kMount);
  assert(climb.Step(c.foot, 16) == Climb::kFailed);
  climb.Begin(c, 17, true);
  assert(climb.Step({1, 0, 1}, 17) == Climb::kApproach);
  assert(climb.Step({1, 0, 1}, 20) == Climb::kFailed);
  if (argc == 1) return 0;
  NavGrid* grid = nav_load(argv[1]);
  assert(grid);
  const Vec pavement{214.4f, 147.1f, -80.2f};
  const auto street = Parapet::Street(*grid, pavement, -1.5708f);
  assert(street && std::abs(*street - 141.1f) < .2f);
  assert(!Parapet::Street(*grid, pavement, 1.5708f));
  // Actual ladder placements, in pairs at opposite ends. Probe heights
  // from the user's survey instead of assuming that both ends are level.
  const Ladder ladders[] = {
    {{42.85f,142.46f,-249.23f},0,1,146.06f}, {{55.13f,142.46f,-241.94f},0,-1,146.06f},
    {{108.62f,126.24f,22.93f},-1,0,129.84f}, {{101.34f,126.24f,35.21f},1,0,129.84f},
    {{174.48f,126.28f,81.49f},0,-1,129.88f}, {{149.72f,126.26f,68.26f},0,1,129.86f}
  };
  const Vec starts[] = {{49,142.32f,-245.6f},{105,126.1f,29.08f},{162,125.6f,75}};
  Crossing routes[6];
  for (int i = 0; i < 6; ++i) {
    nav_clear_links();
    Crossing route{ladders[i]};
    route.foot = route.ladder.Point(0.9f, starts[i/2].y + (i == 4 ? 0.45f : i == 5 ? -0.45f : 0.f));
    route.exit = route.ladder.Point(-1.25f, route.ladder.top - 0.75f);
    float point[3];
    assert(route.Endpoint(grid, route.foot, 1, point, route.foot.y));
    assert(route.Endpoint(grid, route.exit, -1, point, route.exit.y));
    const Vec from = starts[i/2], to = route.ladder.Point(-2.4f, route.exit.y);
    assert(route.ReachableFrom(from));
    const int id = route.Connect(grid);
    assert(id >= 0);
    routes[i] = route;
    float pts[96*3];
    nav_set_path_owner(i);
    int n = 0;
    for (int step = 0; step < 100 && !n; ++step) {
      n = nav_find_path(grid, nullptr, from.x, from.y, from.z, to.x, to.y, to.z, pts, 96);
      if (!nav_last_deferred()) break;
      nav_process_paths(2);
    }
    int exit = -1;
    for (int j = 0; j < n; ++j) if (nav_path_link(j) == id) exit = j;
    std::printf("pool %d ladder %d, %.2f -> %.2f, waypoints %d, exit %d\n",
                i/2, i%2, route.foot.y, route.exit.y, n, exit);
    assert(exit > 0);
    assert(pts[3*exit+1] > pts[3*exit-2] + 2);
  }
  // Queue one route per slot before processing any of them. Each bot must
  // get back a crossing for its own pool, even with both exits available.
  nav_cancel_paths();
  nav_clear_links();
  for (int i = 0; i < 6; ++i) assert(routes[i].Connect(grid) == i);
  constexpr int slots = bfbc2::host::kMaxSlots;
  bool done[slots]{};
  int pending = slots;
  for (int step = 0; step < 500 && pending; ++step) {
    for (int owner = 0; owner < slots; ++owner) {
      if (done[owner]) continue;
      const int i = owner % 6;
      const Vec from = starts[i/2], to = routes[i].ladder.Point(-2.4f, routes[i].exit.y);
      float pts[96*3];
      nav_set_path_owner(owner);
      const int n = nav_find_path(grid, nullptr, from.x, from.y, from.z, to.x, to.y, to.z, pts, 96);
      if (nav_last_deferred()) continue;
      bool crossed = false;
      for (int j = 1; j < n; ++j) {
        const int link = nav_path_link(j);
        if (link >= 0 && link / 2 == i / 2) crossed = true;
      }
      assert(crossed);
      done[owner] = true;
      --pending;
    }
    nav_set_path_owner(-1);
    nav_process_paths(1.2);
  }
  assert(!pending);
  std::printf("%d queued pool escape routes passed\n", slots);
  nav_cancel_paths();
  nav_clear_links();
  nav_free(grid);
}
