// The new icons on the small map and in the world (bfbc2_icon_atlas.cpp) put in the place of the game's atlases, which
// NativeXRenderer knows by their data, and the colours of them all.
#include "bfbc2_icons.h"

#include <algorithm>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

#include <rex/cvar.h>

#include "bfbc2_sight_atlas.h"
#include "bfbc2_ui_bridge.h"

#if defined(_WIN32) && defined(BFBC2_HAS_NATIVE_X_RENDERER)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <native_x_renderer/native_x_renderer.h>
#endif

REXCVAR_DEFINE_STRING(bfbc2_color_friendly, "60BEFF", "BFBC2", "Colour of your team's players and vehicles (RRGGBB)");
REXCVAR_DEFINE_STRING(bfbc2_color_squad, "96D678", "BFBC2", "Colour of your squad (RRGGBB)");
REXCVAR_DEFINE_STRING(bfbc2_color_enemy, "EC543A", "BFBC2", "Colour of spotted enemies, their vehicles and grenades (RRGGBB)");
REXCVAR_DEFINE_BOOL(bfbc2_plane_own_colors, false, "BFBC2", "Use separate airplane icon colours");
REXCVAR_DEFINE_STRING(bfbc2_color_plane_friendly, "60BEFF", "BFBC2", "Friendly airplanes (RRGGBB)");
REXCVAR_DEFINE_STRING(bfbc2_color_plane_squad, "96D678", "BFBC2", "Squad airplanes (RRGGBB)");
REXCVAR_DEFINE_STRING(bfbc2_color_plane_enemy, "EC543A", "BFBC2", "Spotted enemy airplanes (RRGGBB)");
REXCVAR_DEFINE_STRING(bfbc2_color_plane_free, "F2F2EE", "BFBC2", "Empty airplanes (RRGGBB)");
REXCVAR_DEFINE_STRING(bfbc2_color_flag_own, "60BEFF", "BFBC2", "Colour of your team's flags (RRGGBB)");
REXCVAR_DEFINE_STRING(bfbc2_color_flag_enemy, "EC543A", "BFBC2", "Colour of the enemy's flags (RRGGBB)");
REXCVAR_DEFINE_STRING(bfbc2_color_flag_free, "E2E2DE", "BFBC2", "Colour of flags that nobody has (RRGGBB)");
REXCVAR_DEFINE_STRING(bfbc2_color_bomb_attack, "F0961E", "BFBC2", "Colour of the bombs and objectives to attack (RRGGBB)");
REXCVAR_DEFINE_STRING(bfbc2_color_bomb_defend, "60BEFF", "BFBC2", "Colour of the bombs and objectives to defend (RRGGBB)");
REXCVAR_DEFINE_DOUBLE(bfbc2_icon_size, 1.0, "BFBC2", "Size of the icons on the small map and in the world; 1 is the game's own");
REXCVAR_DEFINE_DOUBLE(bfbc2_name_size, 1.0, "BFBC2", "Size of the players' names and bars of health in the world; 1 is the game's own");

namespace bfbc2::icons {

namespace {
void SetSizes(UiBridge& bridge) {
  bridge.icon_size = float(std::clamp(REXCVAR_GET(bfbc2_icon_size), 0.2, 2.5));
  bridge.name_size = float(std::clamp(REXCVAR_GET(bfbc2_name_size), 0.2, 2.5));
}
}  // namespace

Rgb ColorOf(const std::string& text, Rgb fallback) {
  const size_t at = text.starts_with('#') ? 1 : 0;
  if (text.size() != at + 6) return fallback;
  char* end = nullptr;
  const unsigned long value = std::strtoul(text.c_str() + at, &end, 16);
  if (*end) return fallback;
  return {uint8_t(value >> 16), uint8_t(value >> 8), uint8_t(value)};
}

Palette Colors() {
  Palette p;
  p.friendly = ColorOf(REXCVAR_GET(bfbc2_color_friendly), p.friendly);
  p.squad = ColorOf(REXCVAR_GET(bfbc2_color_squad), p.squad);
  p.enemy = ColorOf(REXCVAR_GET(bfbc2_color_enemy), p.enemy);
  p.plane_friendly = p.friendly;
  p.plane_squad = p.squad;
  p.plane_enemy = p.enemy;
  if (REXCVAR_GET(bfbc2_plane_own_colors)) {
    p.plane_friendly = ColorOf(REXCVAR_GET(bfbc2_color_plane_friendly), p.friendly);
    p.plane_squad = ColorOf(REXCVAR_GET(bfbc2_color_plane_squad), p.squad);
    p.plane_enemy = ColorOf(REXCVAR_GET(bfbc2_color_plane_enemy), p.enemy);
    p.plane_free = ColorOf(REXCVAR_GET(bfbc2_color_plane_free), p.plane_free);
  }
  p.flag_own = ColorOf(REXCVAR_GET(bfbc2_color_flag_own), p.flag_own);
  p.flag_enemy = ColorOf(REXCVAR_GET(bfbc2_color_flag_enemy), p.flag_enemy);
  p.flag_free = ColorOf(REXCVAR_GET(bfbc2_color_flag_free), p.flag_free);
  p.bomb_attack = ColorOf(REXCVAR_GET(bfbc2_color_bomb_attack), p.bomb_attack);
  p.bomb_defend = ColorOf(REXCVAR_GET(bfbc2_color_bomb_defend), p.bomb_defend);
  return p;
}

#if defined(_WIN32) && defined(BFBC2_HAS_NATIVE_X_RENDERER)

namespace {

struct Look {
  Palette palette;
  bool on = false, conquest = false;
  uint32_t sights = 0;
  bool fighter_map = false;
  bool operator==(const Look&) const = default;
};

// Twice the game's size at 1080 and 1440 lines, three times at 2160: about a pixel of the screen each.
int Scale() {
  const int lines = GetSystemMetrics(SM_CYSCREEN);
  return std::clamp(((lines > 0 ? lines : 1440) + 719) / 720, 2, 4);
}

struct Worker {
  std::mutex mutex;
  std::condition_variable wake;
  std::optional<Look> next;

  void Run() {
    const int scale = Scale();
    bool sights_on = false;
    uint32_t sights_color = 0;
    for (;;) {
      Look look;
      {
        std::unique_lock lock(mutex);
        wake.wait(lock, [this] { return next.has_value(); });
        look = *next;
        next.reset();
      }
      for (const Atlas atlas : {Atlas::kUpdate3, Atlas::kDisc, Atlas::kVietnam}) {
        if (!look.on) {
          native_x_renderer::ReplaceTexture(Hash(atlas), std::filesystem::path(), 1.0f);
          continue;
        }
        Picture picture = Draw(atlas, scale, look.palette, look.conquest, look.fighter_map);
        native_x_renderer::ReplaceTexture(Hash(atlas), std::string("the match's icons"), picture.width, picture.height,
                                          std::move(picture.pixels));
      }
      if (look.on == sights_on && (!look.on || look.sights == sights_color)) continue;
      sights_on = look.on;
      sights_color = look.sights;
      if (!look.on) {
        for (const uint64_t hash : sights::kHashes) native_x_renderer::ReplaceTexture(hash, std::filesystem::path(), 1.0f);
        continue;
      }
      const Rgb color{uint8_t(look.sights >> 16), uint8_t(look.sights >> 8), uint8_t(look.sights)};
      // Their lines are one pixel of the atlas wide.
      Picture picture = sights::Draw(4, look.sights ? &color : nullptr);
      for (const uint64_t hash : sights::kHashes) {
        native_x_renderer::ReplaceTexture(hash, std::string("the sights"), picture.width, picture.height, picture.pixels);
      }
    }
  }
};

}  // namespace

void Update(bool on, bool conquest, uint32_t sights) {
  static double last = 0;
  UiBridge& bridge = GetUiBridge();
  SetSizes(bridge);
  static Look shown;  // at the start: the game's own
  // The settings are texts: read ten times a second.
  const double now = double(GetTickCount64());
  if (now - last < 100 && on == shown.on && (on && conquest) == shown.conquest && sights == shown.sights) return;
  last = now;
  native_x_renderer::HoldPipelineCache(rex::cvar::Query<int32_t>("client_phase") == 2);
  // Only these four converted levels put Corsairs and Zeros in the
  // helicopter slots. Weapon selection is independent of the map.
  bool fighter_map = false;
  if (on) {
    while (bridge.loading_lock.test_and_set(std::memory_order_acquire)) {}
    const std::string_view level(bridge.loading_level);
    fighter_map = level == "bf1943_coral_sea" || level == "bf1943_guadal_canal" ||
                  level == "bf1943_iwo_jima_s" || level == "bf1943_wake_island_s";
    bridge.loading_lock.clear(std::memory_order_release);
  }
  const Look look{on ? Colors() : Palette{}, on, on && conquest, sights, fighter_map};
  if (look == shown) return;
  shown = look;
  static Worker* const worker = [] {
    auto* made = new Worker;  // for as long as the program runs
    std::thread([made] {
      SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
      made->Run();
    }).detach();
    return made;
  }();
  {
    std::lock_guard lock(worker->mutex);
    worker->next = look;
  }
  worker->wake.notify_one();
}

#else

void Update(bool, bool, uint32_t) { SetSizes(GetUiBridge()); }

#endif

}  // namespace bfbc2::icons
