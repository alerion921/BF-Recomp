#pragma once

// The kits of a match: a bundle laid over every level's own, so that any map can be played with the soldiers and
// weapons of Bad Company 2, Bad Company, Battlefield 1943, Vietnam, Battlefield 3, or all of them together. Each DLC brings
// its own; all of them together is made here from the DLCs that are installed (bfbc2_armory.cpp).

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

// Whether what is installed can give these kits. "all": Bad Company 2's, Vietnam's and those of every DLC that is there.
bool Available(std::string_view id);

// What a set is made of on this PC, told to those who join: "<DLCs>.<their documents>". Empty: every game has it.
std::string Contents(std::string_view id);
// Why this PC cannot play with the host's set, in words for the player; empty: it can. contents: the host's, if he said.
std::string WhyNot(std::string_view id, std::string_view contents);
// "all" has the DLCs of the host whose match is joined, and no more, even if more are installed here. Empty: all of them.
void Limit(std::string_view contents);

// Preparation can run in the background; only Select changes what the game reads.
std::optional<Selection> Prepare(std::string_view id, std::string_view level);
bool Select(const Selection& selection);

// Whose kits the next level load gets: "maps", "bc2", "bc1", "bf1943", "bf3", "all" or "vietnam". The level is the map
// folder that will be loaded, so the overlay can follow what that map hides and what its converted assets already contain.
void Select(std::string_view id, std::string_view level = {});
// The one that is selected now.
std::string Current();

}  // namespace armory
}  // namespace bfbc2
