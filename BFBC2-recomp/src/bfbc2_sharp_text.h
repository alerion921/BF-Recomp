#pragma once

#include <filesystem>

namespace bfbc2::sharp_text {

// Sharper copies of the game's glyph atlases (bfbc2_sharp_text.cpp): reads the font textures from the game's
// build_overlay-00.fbrb on a worker and registers NativeXRenderer's texture upscaler. Nothing without NativeXRenderer.
void Install(const std::filesystem::path& game_root);

}  // namespace bfbc2::sharp_text
