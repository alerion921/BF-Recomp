#pragma once

#include <filesystem>

struct ImFont;
struct ImFontAtlas;

namespace bfbc2::game_font {

// Bad Company 2's own menu lettering (Eurostile, from the player's game files) as ImGui fonts, for the options screen.
// The files are read on a worker; nothing is stored or shipped.
void Install(const std::filesystem::path& game_root);

// Adds the fonts once they are read. On the UI thread, before the first text of a frame.
void Update(ImFontAtlas& atlas);

// Null until then. Title has the capitals and digits only, made for large sizes; other letters come from Text's.
// A font's capitals are 0.72 of its size high.
ImFont* Text();
ImFont* Title();

}  // namespace bfbc2::game_font
