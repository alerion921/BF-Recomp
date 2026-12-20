#pragma once

#include <filesystem>
#include <string>

#include <rex/filesystem/file_system.h>

namespace bfbc2::pc_text {

// Mounts a patched copy of the localized UI overlay so button names in hints and
// on the splash screen follow the current PC keybindings.
bool Install(rex::filesystem::IFileSystem& files, const std::filesystem::path& game_root,
             std::string& error);
void OnBindingsChanged();

}  // namespace bfbc2::pc_text
