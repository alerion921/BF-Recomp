// bfbc2_recomp - ReXGlue Recompiled Project

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace rex {
class Runtime;
}

namespace bfbc2 {

struct EffectivePackageSource {
  std::string logical_path;
  std::filesystem::path host_path;
  uint64_t file_size = 0;
  int64_t last_write_time = 0;
  uint64_t revision = 0;
  bool materialized_overlay = false;
};

struct EffectivePackageView {
  uint64_t revision = 0;
  std::vector<EffectivePackageSource> sources;
  // Manifest version of the active downloadable content package; 0 for the disc.
  uint32_t dlc_version = 0;

  const EffectivePackageSource *Find(std::string_view logical_path) const;
};

bool RegisterPackageManifestAliases(rex::Runtime &runtime,
                                    EffectivePackageView *effective_view = nullptr);

} // namespace bfbc2
