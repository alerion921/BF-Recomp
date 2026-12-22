#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace bfbc2::game_text {

// Bad Company 2's own English texts by their keys ("MENU_TITLE_RESUME"), as UTF-8, for the PC menus. They are read from
// the player's game files (build_overlay-00.fbrb) on a worker; later archives go over earlier ones.
void Install(std::vector<std::filesystem::path> archives);

// Empty while they are read and for a key that is not there.
std::string Find(std::string_view key);
// The text, or the words themselves where the game gives a text and no key.
std::string Text(std::string_view key_or_text);

}  // namespace bfbc2::game_text
