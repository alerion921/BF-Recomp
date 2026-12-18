// bfbc2_recomp - ReXGlue Recompiled Project

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "bfbc2_mesh_data.h"
#include "bfbc2_package_manifest.h"
#include "bfbc2_scene_snapshot.h"
#include "bfbc2_xenon_texture.h"

namespace bfbc2 {

enum class NativeContentStatus {
  kQueued,
  kDecoding,
  kReady,
  kUnsupported,
  kFailed,
  kQueueFull,
  kStopped,
};

struct NativeContentConfig {
  size_t worker_count = 2;
  size_t maximum_queued_requests = 256;
  size_t maximum_asset_bytes = 256ull * 1024 * 1024;
  size_t maximum_archive_payload_bytes = 512ull * 1024 * 1024;
  size_t maximum_resident_archive_bytes = 768ull * 1024 * 1024;
  size_t maximum_resident_decoded_bytes = 1024ull * 1024 * 1024;
};

struct NativeMeshRequest {
  NativeContentStatus status = NativeContentStatus::kStopped;
  std::shared_ptr<const StaticMesh> mesh;
  uint64_t payload_identity = 0;
  std::string error;
};

struct NativeTextureRequest {
  NativeContentStatus status = NativeContentStatus::kStopped;
  std::shared_ptr<const DecodedTexture> texture;
  uint64_t payload_identity = 0;
  std::string error;
};

struct NativeContentStats {
  size_t queued = 0;
  size_t decoding = 0;
  size_t ready = 0;
  size_t unsupported = 0;
  size_t failed = 0;
  size_t queue_rejections = 0;
  size_t cache_hits = 0;
  size_t cache_misses = 0;
  size_t cache_corruptions = 0;
  size_t resident_archive_bytes = 0;
  size_t resident_decoded_bytes = 0;
};

class NativeContentStore final {
public:
  NativeContentStore();
  ~NativeContentStore();

  NativeContentStore(const NativeContentStore &) = delete;
  NativeContentStore &operator=(const NativeContentStore &) = delete;

  bool Start(EffectivePackageView package_view,
             const std::filesystem::path &cache_root, std::string &error,
             const NativeContentConfig &config = {});
  void Shutdown();

  NativeMeshRequest RequestMesh(const SceneAssetIdentity &identity);
  NativeTextureRequest RequestTexture(const SceneAssetIdentity &identity);
  NativeContentStats stats() const;
  std::vector<std::string> DrainDiagnostics();

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace bfbc2
