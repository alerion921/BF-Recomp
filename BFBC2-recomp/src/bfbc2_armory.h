#pragma once

// The kits of a match: a bundle laid over every level's own, so that any map can be played with the soldiers and
// weapons of Bad Company 2, Bad Company, Battlefield 1943, or all of them together (bfbc2_armory.cpp).

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace rex::filesystem {
class IFileSystem;
}

namespace bfbc2 {

struct EffectivePackageView;

namespace armory {

// Before the game reads its package manifest: mounts the armory and points it at the levels.
void Install(rex::filesystem::IFileSystem& files, const std::filesystem::path& cache,
             const std::filesystem::path& maps_store, const EffectivePackageView& packages,
             const std::filesystem::path& game_root);

struct Selection {
  std::string id, level;
  std::filesystem::path overlay;
};

// Whether an installed map pack has these kits ("bc2", "maps" and "vietnam" need none).
bool Available(std::string_view id);

// Preparation can run in the background; only Select changes what the game reads.
std::optional<Selection> Prepare(std::string_view id, std::string_view level);
bool Select(const Selection& selection);

// Whose kits the next level load gets: "maps", "bc2", "bc1", "bf1943", "all" or "vietnam". The level is the map
// folder that will be loaded, so the overlay can follow what that map hides and what its converted assets already contain.
void Select(std::string_view id, std::string_view level = {});
// The one that is selected now.
std::string Current();

}  // namespace armory
}  // namespace bfbc2
