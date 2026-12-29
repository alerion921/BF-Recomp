// bfbc2_recomp - ReXGlue Recompiled Project

#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace rex::filesystem {
class IFileSystem;
}

namespace bfbc2 {

struct EffectivePackageSource {
  std::string logical_path;
  std::filesystem::path host_path;
  uint64_t file_size = 0;
  int64_t last_write_time = 0;
  uint64_t revision = 0;
  bool materialized_overlay = false;
  std::vector<std::filesystem::path> level_targets;
};

struct EffectivePackageView {
  uint64_t revision = 0;
  std::vector<EffectivePackageSource> sources;
  // Manifest version of the active downloadable content package; 0 for the disc.
  uint32_t dlc_version = 0;
  // Title Update 6's game_03.xex runs in place of the package's game.xex.
  bool title_update = false;
  // The package manifest that describes the active game data, on this PC.
  std::filesystem::path manifest_path;
  bool manifest_dlc = false;

  const EffectivePackageSource *Find(std::string_view logical_path) const;
};

bool RegisterPackageManifestAliases(rex::filesystem::IFileSystem& file_system,
                                    const std::filesystem::path& game_root,
                                    const std::filesystem::path& user_root,
                                    const std::filesystem::path& cache_root,
                                    const std::function<bool(std::string_view)>& has_module,
                                    EffectivePackageView *effective_view = nullptr);

} // namespace bfbc2
