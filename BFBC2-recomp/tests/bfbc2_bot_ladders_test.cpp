// Standalone test. Link third_party/phoenix/nav.c as C. Optionally supply
// a surveyed BF2_SHARQI_PENINSULA .nav to exercise real pool geometry.
#include "../src/bfbc2_bot_ladders.h"
#include "../src/bfbc2_bot_detour.h"
#include "../src/bfbc2_capacity.h"
#include <cassert>
#include <cstdio>

using namespace bfbc2::bot_navigation;

static void CheckFenceRoute() {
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
  for (int owner : {-1, 0}) {
    nav_set_path_owner(owner);
    for (bool blocked : {false, true}) {
      if (blocked) nav_set_fence_filter([](int, int) { return 0; });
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
      assert(went_around == blocked);
      nav_set_fence_filter(nullptr);
    }
  }
  nav_free(grid);
}

static void CheckDetour() {
  // The objective is east. The only doorway is in the west wall.
  const auto floor = [](Vec, Vec& p) {
    if (p.x == -2 && p.z == 0) return true;
    return std::max(std::abs(p.x), std::abs(p.z)) != 2;
  };
  const auto reached = [](Vec p) { return p.x == 3 && p.z == 0; };
  const auto noFallback = [](Vec) { return -std::numeric_limits<float>::infinity(); };
  Detour route;
  route.Begin({}, {3, 0, 0});
  while (!route.open.empty()) route.Advance(floor, reached, noFallback);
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

  // Closing that door must not turn a reachable corner into a complete route.
  route.Begin({}, {3, 0, 0});
  const auto sealed = [](Vec, Vec& p) { return std::max(std::abs(p.x), std::abs(p.z)) < 2; };
  while (!route.open.empty()) route.Advance(sealed, reached, [](Vec p) { return p.z; });
  assert(!route.connected && !route.path.empty() && route.path.back().z == 1.5f);
}

int main(int argc, char** argv) {
  CheckFenceRoute();
  CheckDetour();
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
