#pragma once

#include <filesystem>

namespace bfbc2::pc_ui {

// Writes the PC button prompt atlas and registers it with NativeXRenderer.
void Install(std::filesystem::path cache_root);

// Dialogs and scripted campaign prompts share the gameplay button atlas.
enum class Prompts { Gameplay, Campaign, Menu };
void SetPrompts(Prompts prompts);

// Redraws the atlas if any of the displayed key bindings changed.
void OnBindingsChanged();

}  // namespace bfbc2::pc_ui
