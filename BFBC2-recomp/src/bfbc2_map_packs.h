#pragma once

// Maps that the game never had, as downloadable content: packs that the Battlefield Map Conversion Tool makes, put in
// place by the Game files page (bfbc2_install.cpp) or the launcher (Launcher/lib/dlc.js). Each has a folder of its own:
//   Games\bfbc2\maps\<pack>\pack.json
//   Games\bfbc2\maps\<pack>\levels\<MAP>\level-00.fbrb, loader-00.fbrb, terrain-00.fbrb, ingame-00.fbrb
//   Games\bfbc2\maps\<pack>\streaming_sounds-00.fbrb   the maps' ambience and music, read while they play (or none)
//   Games\bfbc2\maps\<pack>\streaming_vo_<lang>-00.fbrb   the games' streamed voice over (or none)
//   Games\bfbc2\maps\<pack>\vo-00.fbrb   the voice over tree that picks those streams (or none)
//   Games\bfbc2\maps\<pack>\levels\<MAP>\vo\<lang>-00.fbrb   the map's own voice over stubs (or none)
//   Games\bfbc2\maps\<pack>\levels\mp2_common\vo\<lang>-00.fbrb   the pack's shared voice over stubs (or none)
//   Games\bfbc2\maps\<pack>\async\weapon\bf1943_<weapon>-00.fbrb   what the game loads with one of the pack's own weapons
//                                                                    when somebody carries it (or none)
// A file named "off" in the folder switches the pack off. Nothing of the game's own files is changed, and none of this is
// among what the game takes for its own content (dlc): PS Restored and the store's packs know nothing of it.
//
// The game finds a level by the list of bundles that Default.xex reads from the running package's package.mft: a
// BundleSource (what it asks for) and its BundleTargets (the files that make it, the first one wins). Our maps get a list
// of the same kind, kept beside the overlays, which Default.xex reads right after the package's own (main.cpp,
// sub_82011400).

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace rex::filesystem {
class IFileSystem;
}

namespace bfbc2 {
struct EffectivePackageView;
}

namespace bfbc2::map_packs {

struct VoiceFile {
  std::string language;     // en, de, es, fr, it, pl, ru, jp
  std::filesystem::path file;
};
struct Map {
  std::string id;                 // the level's folder, BF1943_WAKE_ISLAND_S
  std::string name;               // Wake Island
  std::string mode;               // Conquest, Rush, Squad Rush or Squad Deathmatch, as the host page has them
  std::filesystem::path folder;   // its bundles
  std::vector<VoiceFile> voices;  // levels/<map>/vo/<lang>-00.fbrb
  // The game's common multiplayer bundles lie under the map's own, as for its own levels: what the map does not have
  // itself (soldiers, weapons, vehicles, effects) comes from there. "base": "none" in pack.json: only its own.
  bool common = true;
};
struct Pack {
  std::string id, name;
  std::filesystem::path folder;
  std::filesystem::path sounds;   // streaming_sounds-00.fbrb, or empty
  std::filesystem::path vo;       // vo-00.fbrb, or empty
  std::vector<VoiceFile> voice_streams;   // streaming_vo_<lang>-00.fbrb
  std::vector<VoiceFile> common_voices;   // levels/mp2_common/vo/<lang>-00.fbrb
  std::vector<std::filesystem::path> weapons;   // async/weapon/bf1943_..-00.fbrb, bf3_..
  std::vector<std::filesystem::path> pictures;   // async/weapon/{bf1943,bf3}_pictures-00.fbrb: those weapons for the PC menus
  std::vector<std::filesystem::path> armory;   // armory/{bc2,bc1,bf1943,bf3,all}-00.fbrb
  std::vector<Map> maps;
};

// A folder that holds such a pack, as the tool writes it (dist/xenon/levels or levels, with its install.json) or as it
// is installed. Without maps: it is none.
Pack Look(const std::filesystem::path& folder);
// The packs that are installed, by name. all: those that are switched off too.
std::vector<Pack> Installed(const std::filesystem::path& store, bool all = false);
// What is written beside an installed pack's levels.
std::string Note(const Pack& pack);

// At the game's start: the maps' files under the names that the game asks for, and their list. Needs Update 3.
void Register(rex::filesystem::IFileSystem& files, const std::filesystem::path& store, const std::filesystem::path& cache,
              const std::filesystem::path& game_root, const EffectivePackageView& packages);
// Whether the maps unmask the common levels' content that their own bundles tombstone and the armory's kits name, so
// that another game's kits (bfbc2_armory.cpp) find the soldiers and weapons that they reference.
void ShowBaseContent(bool on);
// The maps of this run.
const std::vector<Map>& Maps();
const Map* Find(const std::string& id);
// The list's name for the game, empty without any maps.
const std::string& List();
// Inserts the pack's sound and voice targets ahead of the stock ones, since the first target wins.
std::string WithPackTargets(const std::string& manifest);

}  // namespace bfbc2::map_packs
