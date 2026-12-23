// Blood on hits, deaths and knife kills (bfbc2.bfbc2_blood: "game", "more", "off").
//
// The game has it on every map and in the campaign: FX/Impacts/Character, called from the soldiers' materials. It is
// nearly black (0.063, 0.011, 0.011), small and gone after half a second, so on the PC's picture it is hardly seen.
// "more" is the same effects redder, larger and longer; nothing is added, and the server knows nothing of it.
//
// sub_82F5EE28(template) runs once for each effect when it is first wanted (sub_82F70088, kept by the hash of its
// name): it goes through the effect's settings, a list, and files them by their type. So they are changed right before
// it. The places are the game's own field tables (0x83D55AB8, 0x83D56070): template +4 the EmitterTemplateData, with the
// first setting at +0xB4 and its name at +0xB8; a setting has the next one at +0x20, its type at +0x28 and its value at
// +0x30.
#include "bfbc2_recomp_init.h"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>

#include <rex/logging/log_category.h>
#include <rex/ppc/recompiled_code.h>

#include "bfbc2_settings_access.h"

namespace {

constexpr uint32_t kSpawnSize = 0x07, kUpdateAge = 0x0D, kUpdateColor = 0x17;

struct Value {
  uint32_t was = 0, now = 0;
};
// What was changed: the same settings can come again for a new template, and must not grow twice.
std::mutex g_mutex;
std::unordered_map<uint32_t, Value> g_changed;

}  // namespace

REX_EXTERN(__imp__sub_82F5EE28);
REX_HOOK_RAW(sub_82F5EE28) {
  const auto load = [&](uint32_t at) { return uint32_t(REX_LOAD_U32(at)); };
  const auto original = [&](uint32_t at) {
    const uint32_t bits = load(at);
    const auto it = g_changed.find(at);
    return std::bit_cast<float>(it != g_changed.end() && it->second.now == bits ? it->second.was : bits);
  };
  const auto change = [&](uint32_t at, float from, float to) {
    const uint32_t bits = std::bit_cast<uint32_t>(to);
    if (from == to) g_changed.erase(at);
    else g_changed[at] = {std::bit_cast<uint32_t>(from), bits};
    REX_STORE_U32(at, bits);
  };

  const uint32_t data = ctx.r3.u32 ? load(ctx.r3.u32 + 4) : 0;
  const uint32_t name_at = data ? load(data + 0xB8) : 0;
  std::string name;
  for (uint32_t i = 0; name_at && i < 160; ++i) {
    const char ch = char(REX_LOAD_U8(name_at + i));
    if (!ch) break;
    name += char(std::tolower(static_cast<unsigned char>(ch)));
  }
  if (name.find("impact_character") != std::string::npos || name.find("blood") != std::string::npos) {
    const std::string blood = bfbc2::ReadSetting<std::string>("bfbc2.bfbc2_blood", "game");
    std::lock_guard lock(g_mutex);
    uint32_t color = 0, size = 0, age = 0;
    int left = 64;
    for (uint32_t at = load(data + 0xB4); at && left; at = load(at + 0x20), --left) {
      const uint32_t type = load(at + 0x28);
      if (type == kUpdateColor) color = at + 0x30;
      else if (type == kSpawnSize) size = at + 0x30;
      else if (type == kUpdateAge) age = at + 0x30;
    }
    if (color) {
      const float red = original(color), green = original(color + 4);
      // The dust from the clothes is one of these effects too.
      if (red > 0.0f && red <= 1.0f && red > green * 3.0f) {
        const bool more = blood == "more", off = blood == "off";
        change(color, red, more ? std::min(red * 1.6f + 0.1f, 0.6f) : red);
        // A size of 0 is how the game itself switches one of them off.
        if (size) {
          const float was = original(size);
          change(size, was, off ? 0.0f : more ? was * (was < 0.1f ? 2.0f : 1.5f) : was);
        }
        if (age) {
          const float was = original(age);
          change(age, was, more ? was * 1.7f : was);
        }
        static bool told = false;
        if (!std::exchange(told, true)) REXLOG_INFO("[Blood] {}", blood);
      }
    }
  }
  __imp__sub_82F5EE28(ctx, base);
}
