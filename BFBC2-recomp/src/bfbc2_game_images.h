#pragma once

#include <filesystem>
#include <string_view>
#include <vector>

#include <imgui.h>

namespace bfbc2::game_images {

// Bad Company 2's own menu pictures (weapons, gadgets, kits, vehicles, awards, ranks, maps) for the PC menus, from the
// player's game files (async/ondemand_awards-00.fbrb). Later archives go over earlier ones. Only what a page shows is
// read, on a worker; nothing is stored or shipped.
// Level folders use the loading movie's search order (highest priority first).
void Install(std::vector<std::filesystem::path> archives, std::vector<std::filesystem::path> level_roots);

struct Picture {
  ImTextureData* texture = nullptr;
  float width = 0, height = 0;
};

// The picture by the name the game's scripts have ("/Awards/images/weapons/size2/m16"); large: the better one of its
// sizes. Null until it is read, and for one that is not there. On the UI thread.
const Picture* Find(std::string_view name, bool large);

}  // namespace bfbc2::game_images
