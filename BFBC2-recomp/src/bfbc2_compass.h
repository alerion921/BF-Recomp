#pragma once

// The compass around Vietnam's small map is a picture of 256 x 256 (nam_MinimapCompass), shown at nearly twice that. It is
// taken from the player's own files, made larger with clean edges, and drawn in the place of the game's.
#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace bfbc2::compass {

inline constexpr int kSize = 256;

// The console's DXT5 blocks as pixels: red, green, blue, alpha. Empty when there are too few.
std::vector<uint8_t> Decode(std::span<const uint8_t> blocks);
// `scale` times as large, its lines and letters sharp; blue, green, red, alpha (native_x_renderer::ReplaceTexture).
std::vector<uint8_t> Sharpen(const std::vector<uint8_t>& pixels, int scale);
// folders: the ones with "levels" in them, the disc's and the packs'. Works on a thread of its own.
void Install(std::vector<std::filesystem::path> folders);

}  // namespace bfbc2::compass
