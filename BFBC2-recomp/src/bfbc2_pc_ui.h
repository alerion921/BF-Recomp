#pragma once

#include <filesystem>

namespace bfbc2::pc_ui {

// Writes the PC button prompt atlas and registers it with NativeXRenderer.
void Install(std::filesystem::path cache_root);

// Original game dialogs share the same atlas as gameplay.
void SetMenuPrompts(bool menu);

// Redraws the atlas if any of the displayed key bindings changed.
void OnBindingsChanged();

}  // namespace bfbc2::pc_ui
