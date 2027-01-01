#include "bfbc2_match_hud.h"

#include <cstdio>

#define CHECK(expression)                                           \
  do {                                                              \
    if (!(expression)) {                                            \
      std::fprintf(stderr, "line %d: %s\n", __LINE__, #expression); \
      return 1;                                                     \
    }                                                               \
  } while (false)

int main() {
  using namespace bfbc2::hud;
  using namespace std::chrono_literals;
  RoleIntro intro;
  const auto start = RoleIntro::Clock::time_point{};
  intro.Interrupt();  // deployment menu, before play
  CHECK(!intro.Show(start, true, 1));
  CHECK(intro.Show(start + 100ms, true, 3));
  CHECK(intro.Show(start + 1s, true, 30));
  CHECK(!intro.Show(start + 2s, true, 2));
  CHECK(!intro.Show(start + 3s, true, 32));
  intro = {};
  CHECK(intro.Show(start, true, 10));
  intro.Interrupt();  // death or opening a menu during the intro
  CHECK(!intro.Show(start + 1s, true, 40));
  intro = {};
  CHECK(!intro.Show(start, true, 1));
  CHECK(!intro.Show(start + 30s, true, 4));
  intro = {};
  CHECK(!intro.Show(start, false, 20));

  ScoreLives lives;
  lives.own_team = 2;
  lives.players[0] = {"", 2, true, true};
  lives.players[1] = {"Echo", 2, false, false};
  lives.players[2] = {"Echo", 1, false, true};
  lives.players[3] = {"Bravo", 4, false, true};
  CHECK(lives.Dead("Profile", 2, true));
  lives.players[0] = {"Host", 2, true, false};
  CHECK(lives.Find("[FOX] Host", 2) == &lives.players[0]);
  CHECK(!lives.Find("Host", 1));
  CHECK(!lives.Dead("Echo", 2));
  CHECK(lives.Dead("[FOX] Echo", 1));
  CHECK(ScorePlayerName("  [FOX] Echo ") == "Echo");
  CHECK(ScorePlayerName("[FOX]Echo") == "Echo");
  CHECK(ScorePlayerName("[FOX]  ").empty());
  CHECK(ScorePlayerName("Player One") == "Player One");
  CHECK(lives.Dead("Bravo", 4));
  CHECK(!lives.Dead("Missing", 1));
  lives.players[2].dead = false;
  CHECK(!lives.Dead("Echo", 1));
  lives.players[4] = {"Echo", 1, false, true};
  CHECK(!lives.Dead("Echo", 1));
  return 0;
}
