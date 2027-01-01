#include "bfbc2_game_tips.h"

#include <cstdio>

#define CHECK(expression)                                           \
  do {                                                              \
    if (!(expression)) {                                            \
      std::fprintf(stderr, "line %d: %s\n", __LINE__, #expression); \
      return 1;                                                     \
    }                                                               \
  } while (false)

int main() {
  using namespace bfbc2::game_tips;
  CHECK(Placeholder(""));
  CHECK(Placeholder("@MP_GAMETIP_01"));
  CHECK(Placeholder("Generic MP GameTip"));
  CHECK(Placeholder("MP GAME TIP 01"));
  CHECK(!Placeholder("Stay close to your squad."));
  CHECK(Matches("conquest", -1, "Vehicles", "@MP_GAMETIP_01"));
  CHECK(!Matches("conquest", -1, "Squad Rush", "Watch both approaches."));
  CHECK(!Matches("goldrush", 1, "Objectives", "@MP_GAMETIP_CONQUEST_01"));
  CHECK(!Matches("goldrush", 0, "Rush", "@MP_LOADING_OBJECTIVE_GR_1"));

  const auto lookup = [](std::string_view key) -> std::string {
    if (key == "MP_LOADING_OBJECTIVE_CQ") return "Flags";
    if (key == "MP_LOADING_OBJECTIVE_GR_1") return "Attack";
    if (key == "MP_LOADING_OBJECTIVE_GR_2") return "Defend";
    if (key == "MP_GAMEMODE_DESCRIPTION_SQUADRUSH") return "Squad Rush rules";
    if (key == "MP_LOADING_OBJECTIVE_TDM") return "Kills";
    if (key == "MP_GAMEMODE_DESCRIPTION_TDM") return "MP GAMETIP 05";
    if (key == "MP_LOADING_JOIN_SQUAD_TIP") return "Join a squad";
    return {};
  };
  CHECK(Fallback("goldrush", 1, 0, lookup).words == "Attack");
  CHECK(Fallback("squadrush", 0, 0, lookup).words == "Defend");
  CHECK(Fallback("squadrush", -1, 0, lookup).words == "Squad Rush rules");
  CHECK(Fallback("conquest", -1, 0, lookup).words == "Flags");
  CHECK(Fallback("conquest", -1, 1, lookup).words == "Join a squad");
  CHECK(Fallback("conquest", -1, 2, lookup).words == "Flags");
  CHECK(Fallback("tdm", -1, 1, lookup).words == "Kills");
  const auto neutral = Fallback("", -1, 0, lookup);
  CHECK(!Placeholder(neutral.words));
  CHECK(Fallback("goldrush", 0, 0, [](std::string_view) { return std::string{}; }).words == neutral.words);
  return 0;
}
