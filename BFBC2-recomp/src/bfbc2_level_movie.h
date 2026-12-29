#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include <imgui.h>

namespace bfbc2::level_movie {

// The flight to a level that the game shows while it loads: a Bink movie in the level's own loader-00.fbrb, from the
// player's game files. It plays once and stays on its last picture, the map with its targets. Decoded on a thread.
enum class State { kNone, kComing, kShown };

// The folders with "levels" in them; the first one that has the movie is used.
void Install(std::vector<std::filesystem::path> folders);

// Map defaults from the installed level data. Returns an empty string until known.
std::string FriendlyFire(const std::string& level, bool hardcore);

// Over the whole screen. level: as its folder is called ("mp_006cq"). kNone: it has no movie. On the UI thread.
State Draw(ImDrawList* list, ImVec2 size, const std::string& level);

}  // namespace bfbc2::level_movie
