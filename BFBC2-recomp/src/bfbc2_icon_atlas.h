#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace bfbc2::icons {

struct Rgb {
  uint8_t r = 255, g = 255, b = 255;
  bool operator==(const Rgb&) const = default;
};

// The colours of what the match marks, on the small map and in the world.
struct Palette {
  Rgb friendly{96, 190, 255}, squad{150, 214, 120}, enemy{236, 84, 58};
  Rgb plane_friendly{96, 190, 255}, plane_squad{150, 214, 120}, plane_enemy{236, 84, 58}, plane_free{242, 242, 238};
  Rgb flag_own{96, 190, 255}, flag_enemy{236, 84, 58}, flag_free{226, 226, 222};
  Rgb bomb_attack{240, 150, 30}, bomb_defend{96, 190, 255};
  bool operator==(const Palette&) const = default;
};

// The game's three icon atlases (menu/minimap/icons0 of the disc and of Update 3, and Vietnam's icons_nam0).
enum class Atlas { kUpdate3, kDisc, kVietnam };
struct Cell {
  std::string_view name;
  int frame, x, y, w, h;
};
struct Picture {
  uint32_t width = 0, height = 0;
  std::vector<uint8_t> pixels;  // blue, green, red, alpha: as the game's texture reaches its shaders
};
// Where `name` sits in that atlas, first frame. False when the atlas has no such icon.
bool FindCell(Atlas atlas, std::string_view name, Cell& cell);
uint64_t Hash(Atlas atlas);  // XXH3 of the texture's data in the game's memory

// The atlas with every icon drawn anew, `scale` times as large. conquest: the marks that conquest and rush share have
// the flags' colours, else the bombs'.
Picture Draw(Atlas atlas, int scale, const Palette& palette, bool conquest, bool fighter_map = false);

}  // namespace bfbc2::icons
