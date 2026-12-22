#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <vector>

namespace bfbc2 {

// Where the player's levels are: the disc's folder and the newest downloadable content's.
void SetShaderArchiveRoots(std::vector<std::filesystem::path> roots);

// The game's compiled shaders for NativeXRenderer's pipeline list (Profile::read_shader_archives): each level keeps
// its own in level-00.fbrb, the menus theirs in startup-00.fbrb. Read on several threads; `add` is called by one at a
// time. game_data_root is used when no roots were set.
void ReadShaderArchives(const std::filesystem::path& game_data_root,
                        const std::function<void(const uint8_t* data, size_t size)>& add);

}  // namespace bfbc2
