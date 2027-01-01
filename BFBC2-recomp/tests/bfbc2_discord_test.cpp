#include "bfbc2_discord.h"

#include <cstdio>

#define CHECK(expression)                                           \
  do {                                                              \
    if (!(expression)) {                                            \
      std::fprintf(stderr, "line %d: %s\n", __LINE__, #expression); \
      return 1;                                                     \
    }                                                               \
  } while (false)

int main() {
  using namespace bfbc2::discord;
  const bfbc2::PrivateLevel levels[] = {{"MP_006CQ", "Conquest - Arica Harbor"},
                                        {"ONS_MP_005", "Onslaught - Atacama Desert"},
                                        {"PACK_1", "Rush - \"West\""}};
  const auto match = GameActivity(2, true, false, "mp_006cq", levels, 100);
  const auto request = SetActivity(42, 1, match);
  bfbc2::JsonReader reader{request};
  const auto command = reader.Read();
  CHECK(!reader.bad && command["cmd"].text == "SET_ACTIVITY" && command["nonce"].text == "1");
  CHECK(command["args"]["pid"].Int() == 42);
  const auto& activity = command["args"]["activity"];
  CHECK(activity["state"].text == "Conquest - Arica Harbor");
  CHECK(activity["timestamps"]["start"].Int() == 100);
  CHECK(GameActivity(2, true, false, "ons_mp_005", levels, 100).find("Playing co-op") != std::string::npos);
  CHECK(GameActivity(2, true, false, "pack_1", levels, 100).find(R"(\"West\")") != std::string::npos);
  CHECK(GameActivity(2, true, false, "unlisted", levels, 100) == Activity("Multiplayer", {}, 100));

  // A previous match's level can still be in the bridge during transitions.
  CHECK(GameActivity(1, true, false, "mp_006cq", levels, 100) == Activity("In the main menu", {}, 100));
  CHECK(GameActivity(2, false, true, "mp_006cq", levels, 100) == Activity("Loading", {}, 100));
  CHECK(GameActivity(2, true, true, "mp_006cq", levels, 100) == Activity("Playing the campaign", {}, 100));
  CHECK(SetActivity(42, 2, {}) == R"({"cmd":"SET_ACTIVITY","args":{"pid":42,"activity":null},"nonce":"2"})");

  const auto ping = Frame(kPing, "abc");
  CHECK(ping == std::string("\x03\0\0\0\x03\0\0\0abc", 11));
  std::string buffer = ping.substr(0, 6), payload;
  uint32_t opcode = 0;
  CHECK(ReadFrame(buffer, opcode, payload) == ReadResult::kIncomplete);
  buffer += ping.substr(6, 3);
  CHECK(ReadFrame(buffer, opcode, payload) == ReadResult::kIncomplete);
  buffer += ping.substr(9) + Frame(kFrame, request);
  CHECK(ReadFrame(buffer, opcode, payload) == ReadResult::kComplete && opcode == kPing && payload == "abc");
  CHECK(ReadFrame(buffer, opcode, payload) == ReadResult::kComplete && opcode == kFrame && payload == request);
  CHECK(buffer.empty());
  buffer.assign("\x01\0\0\0\xff\xff\xff\xff", 8);
  CHECK(ReadFrame(buffer, opcode, payload) == ReadResult::kInvalid);
  return 0;
}
