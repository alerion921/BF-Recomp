// bfbc2_recomp - ReXGlue Recompiled Project

#include "bfbc2_native_content.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <exception>
#include <fstream>
#include <iomanip>
#include <limits>
#include <mutex>
#include <optional>
#include <sstream>
#include <span>
#include <stop_token>
#include <string_view>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>

#include "bfbc2_fbrb.h"

namespace bfbc2 {
namespace {

constexpr std::array<uint8_t, 8> kCacheMagic{'B', 'F', 'N', 'R',
                                              'C', '0', '0', '1'};
// Version 2 added StaticMeshVertex::texcoord1 and its subset flag.
constexpr uint32_t kCacheVersion = 2;
constexpr size_t kCachedVertexFloats = 7;
constexpr size_t kCacheHeaderSize = 56;
constexpr size_t kMaximumCacheSubresources = 1024;
constexpr size_t kMaximumCacheSubsets = 4096;

enum class AssetKind : uint32_t {
  kMesh = 1,
  kTexture = 2,
};

std::string FoldPath(std::string_view value) {
  std::string result(value);
  std::replace(result.begin(), result.end(), '\\', '/');
  std::transform(result.begin(), result.end(), result.begin(),
                 [](unsigned char character) {
                   if (character >= 'A' && character <= 'Z') {
                     return static_cast<char>(character - 'A' + 'a');
                   }
                   return static_cast<char>(character);
                 });
  while (!result.empty() && result.front() == '/') {
    result.erase(result.begin());
  }
  return result;
}

std::string FoldPackagePath(std::string_view value) {
  std::string result = FoldPath(value);
  constexpr std::string_view kGamePrefix = "game:";
  constexpr std::string_view kDistributionPrefix = "dist/xenon/";
  if (result.starts_with(kGamePrefix)) {
    result.erase(0, kGamePrefix.size());
  }
  while (!result.empty() && result.front() == '/') {
    result.erase(result.begin());
  }
  if (result.starts_with(kDistributionPrefix)) {
    result.erase(0, kDistributionPrefix.size());
  }
  return result;
}

uint64_t HashBytes(std::span<const uint8_t> bytes,
                   uint64_t hash = 14695981039346656037ULL) {
  constexpr uint64_t kFnvPrime = 1099511628211ULL;
  for (const uint8_t byte : bytes) {
    hash ^= byte;
    hash *= kFnvPrime;
  }
  return hash;
}

void HashString(uint64_t &hash, std::string_view value) {
  hash = HashBytes(
      std::span(reinterpret_cast<const uint8_t *>(value.data()), value.size()),
      hash);
}

void HashU64(uint64_t &hash, uint64_t value) {
  std::array<uint8_t, 8> bytes{};
  for (size_t index = 0; index < bytes.size(); ++index) {
    bytes[index] = static_cast<uint8_t>(value >> (index * 8));
  }
  hash = HashBytes(bytes, hash);
}

void AppendU16(std::vector<uint8_t> &output, uint16_t value) {
  output.push_back(static_cast<uint8_t>(value));
  output.push_back(static_cast<uint8_t>(value >> 8));
}

void AppendU32(std::vector<uint8_t> &output, uint32_t value) {
  for (size_t index = 0; index < 4; ++index) {
    output.push_back(static_cast<uint8_t>(value >> (index * 8)));
  }
}

void AppendU64(std::vector<uint8_t> &output, uint64_t value) {
  for (size_t index = 0; index < 8; ++index) {
    output.push_back(static_cast<uint8_t>(value >> (index * 8)));
  }
}

void AppendFloat(std::vector<uint8_t> &output, float value) {
  AppendU32(output, std::bit_cast<uint32_t>(value));
}

class ByteReader {
public:
  explicit ByteReader(std::span<const uint8_t> input) : input_(input) {}

  bool U8(uint8_t &value) {
    if (cursor_ >= input_.size()) {
      return false;
    }
    value = input_[cursor_++];
    return true;
  }

  bool U16(uint16_t &value) {
    if (Remaining() < 2) {
      return false;
    }
    value = uint16_t(input_[cursor_]) |
            (uint16_t(input_[cursor_ + 1]) << 8);
    cursor_ += 2;
    return true;
  }

  bool U32(uint32_t &value) {
    if (Remaining() < 4) {
      return false;
    }
    value = 0;
    for (size_t index = 0; index < 4; ++index) {
      value |= uint32_t(input_[cursor_ + index]) << (index * 8);
    }
    cursor_ += 4;
    return true;
  }

  bool U64(uint64_t &value) {
    if (Remaining() < 8) {
      return false;
    }
    value = 0;
    for (size_t index = 0; index < 8; ++index) {
      value |= uint64_t(input_[cursor_ + index]) << (index * 8);
    }
    cursor_ += 8;
    return true;
  }

  bool Float(float &value) {
    uint32_t bits = 0;
    if (!U32(bits)) {
      return false;
    }
    value = std::bit_cast<float>(bits);
    return true;
  }

  bool Bytes(size_t size, std::span<const uint8_t> &bytes) {
    if (size > Remaining()) {
      return false;
    }
    bytes = input_.subspan(cursor_, size);
    cursor_ += size;
    return true;
  }

  size_t Remaining() const { return input_.size() - cursor_; }
  bool AtEnd() const { return cursor_ == input_.size(); }

private:
  std::span<const uint8_t> input_;
  size_t cursor_ = 0;
};

struct AssetKey {
  AssetKind kind = AssetKind::kMesh;
  std::string package_path;
  std::string resource_path;
  std::string resource_type;
  uint64_t expected_payload_identity = 0;

  bool operator==(const AssetKey &) const = default;
};

uint64_t HashAssetKey(const AssetKey &key, uint64_t source_revision) {
  uint64_t hash = 14695981039346656037ULL;
  HashString(hash, "bfbc2-native-content-key-v1");
  HashU64(hash, static_cast<uint32_t>(key.kind));
  HashString(hash, key.package_path);
  HashString(hash, key.resource_path);
  HashString(hash, key.resource_type);
  HashU64(hash, key.expected_payload_identity);
  HashU64(hash, source_revision);
  return hash;
}

struct AssetKeyHasher {
  size_t operator()(const AssetKey &key) const {
    return static_cast<size_t>(HashAssetKey(key, 0));
  }
};

struct AssetEntry {
  AssetKey key;
  EffectivePackageSource source;
  NativeContentStatus status = NativeContentStatus::kQueued;
  std::shared_ptr<const StaticMesh> mesh;
  std::shared_ptr<const DecodedTexture> texture;
  uint64_t actual_payload_identity = 0;
  uint64_t last_use = 0;
  size_t resident_size = 0;
  std::string error;
};

struct ArchiveState {
  EffectivePackageSource source;
  FbrbArchive archive;
  std::unordered_map<std::string, size_t> entry_indices;
  std::shared_ptr<std::vector<uint8_t>> payload;
  uint64_t last_use = 0;
  bool indexed = false;
};

struct DecodedResult {
  NativeContentStatus status = NativeContentStatus::kFailed;
  std::shared_ptr<const StaticMesh> mesh;
  std::shared_ptr<const DecodedTexture> texture;
  uint64_t payload_identity = 0;
  size_t resident_size = 0;
  std::string error;
};

bool SerializeMesh(const StaticMesh &mesh, std::vector<uint8_t> &body,
                   std::string &error) {
  if (mesh.subsets.size() > std::numeric_limits<uint32_t>::max()) {
    error = "decoded mesh has too many subsets";
    return false;
  }
  AppendU32(body, static_cast<uint32_t>(mesh.subsets.size()));
  for (const StaticMeshSubset &subset : mesh.subsets) {
    if (subset.name.size() > std::numeric_limits<uint32_t>::max()) {
      error = "decoded mesh subset name is too long";
      return false;
    }
    AppendU32(body, static_cast<uint32_t>(subset.name.size()));
    body.insert(body.end(), subset.name.begin(), subset.name.end());
    body.push_back(subset.has_texcoords ? 1 : 0);
    body.push_back(subset.has_texcoord1 ? 1 : 0);
    body.insert(body.end(), 2, 0);
    AppendU64(body, subset.vertices.size());
    AppendU64(body, subset.indices.size());
    for (const StaticMeshVertex &vertex : subset.vertices) {
      for (float component : vertex.position) {
        AppendFloat(body, component);
      }
      for (float component : vertex.texcoord) {
        AppendFloat(body, component);
      }
      for (float component : vertex.texcoord1) {
        AppendFloat(body, component);
      }
    }
    for (uint16_t index : subset.indices) {
      AppendU16(body, index);
    }
  }
  return true;
}

bool DeserializeMesh(std::span<const uint8_t> body, StaticMesh &mesh,
                     std::string &error) {
  ByteReader reader(body);
  uint32_t subset_count = 0;
  if (!reader.U32(subset_count) || subset_count > kMaximumCacheSubsets) {
    error = "native mesh cache subset count is invalid";
    return false;
  }
  StaticMesh parsed;
  parsed.subsets.reserve(subset_count);
  for (uint32_t subset_index = 0; subset_index < subset_count;
       ++subset_index) {
    uint32_t name_size = 0;
    std::span<const uint8_t> name;
    uint8_t has_texcoords = 0;
    uint8_t has_texcoord1 = 0;
    std::span<const uint8_t> padding;
    uint64_t vertex_count = 0;
    uint64_t index_count = 0;
    if (!reader.U32(name_size) || !reader.Bytes(name_size, name) ||
        !reader.U8(has_texcoords) || has_texcoords > 1 ||
        !reader.U8(has_texcoord1) || has_texcoord1 > 1 ||
        !reader.Bytes(2, padding) || !reader.U64(vertex_count) ||
        !reader.U64(index_count) ||
        vertex_count >
            reader.Remaining() / (sizeof(float) * kCachedVertexFloats) ||
        index_count > std::numeric_limits<size_t>::max()) {
      error = "native mesh cache subset is truncated";
      return false;
    }
    const uint64_t vertex_bytes =
        vertex_count * sizeof(float) * kCachedVertexFloats;
    const uint64_t index_bytes = index_count * sizeof(uint16_t);
    if (vertex_bytes > reader.Remaining() ||
        index_bytes > reader.Remaining() - vertex_bytes) {
      error = "native mesh cache geometry size is invalid";
      return false;
    }

    StaticMeshSubset subset;
    subset.name.assign(reinterpret_cast<const char *>(name.data()),
                       name.size());
    subset.has_texcoords = has_texcoords != 0;
    subset.has_texcoord1 = has_texcoord1 != 0;
    subset.vertices.resize(static_cast<size_t>(vertex_count));
    for (StaticMeshVertex &vertex : subset.vertices) {
      for (float &component : vertex.position) {
        if (!reader.Float(component)) {
          error = "native mesh cache vertex is truncated";
          return false;
        }
      }
      for (float &component : vertex.texcoord) {
        if (!reader.Float(component)) {
          error = "native mesh cache texture coordinate is truncated";
          return false;
        }
      }
      for (float &component : vertex.texcoord1) {
        if (!reader.Float(component)) {
          error = "native mesh cache texture coordinate is truncated";
          return false;
        }
      }
    }
    subset.indices.resize(static_cast<size_t>(index_count));
    for (uint16_t &index : subset.indices) {
      if (!reader.U16(index)) {
        error = "native mesh cache index is truncated";
        return false;
      }
    }
    parsed.subsets.push_back(std::move(subset));
  }
  if (!reader.AtEnd()) {
    error = "native mesh cache has trailing bytes";
    return false;
  }
  mesh = std::move(parsed);
  return true;
}

bool SerializeTexture(const DecodedTexture &texture,
                      std::vector<uint8_t> &body, std::string &error) {
  if (texture.subresources.size() > std::numeric_limits<uint32_t>::max()) {
    error = "decoded texture has too many subresources";
    return false;
  }
  AppendU32(body, static_cast<uint32_t>(texture.format));
  AppendU32(body, texture.width);
  AppendU32(body, texture.height);
  AppendU32(body, texture.mip_count);
  AppendU32(body, texture.array_size);
  AppendU32(body, static_cast<uint32_t>(texture.subresources.size()));
  for (const DecodedTextureSubresource &subresource : texture.subresources) {
    AppendU32(body, subresource.array_slice);
    AppendU32(body, subresource.mip_level);
    AppendU32(body, subresource.width);
    AppendU32(body, subresource.height);
    AppendU32(body, subresource.row_pitch);
    AppendU64(body, subresource.blocks.size());
    body.insert(body.end(), subresource.blocks.begin(),
                subresource.blocks.end());
  }
  return true;
}

bool DeserializeTexture(std::span<const uint8_t> body,
                        DecodedTexture &texture, std::string &error) {
  ByteReader reader(body);
  uint32_t format = 0;
  uint32_t subresource_count = 0;
  DecodedTexture parsed;
  if (!reader.U32(format) ||
      format > static_cast<uint32_t>(BlockTextureFormat::kBC5) ||
      !reader.U32(parsed.width) || !reader.U32(parsed.height) ||
      !reader.U32(parsed.mip_count) || !reader.U32(parsed.array_size) ||
      !reader.U32(subresource_count) ||
      subresource_count > kMaximumCacheSubresources) {
    error = "native texture cache header is invalid";
    return false;
  }
  parsed.format = static_cast<BlockTextureFormat>(format);
  parsed.subresources.reserve(subresource_count);
  for (uint32_t index = 0; index < subresource_count; ++index) {
    DecodedTextureSubresource subresource;
    uint64_t block_size = 0;
    std::span<const uint8_t> blocks;
    if (!reader.U32(subresource.array_slice) ||
        !reader.U32(subresource.mip_level) ||
        !reader.U32(subresource.width) ||
        !reader.U32(subresource.height) ||
        !reader.U32(subresource.row_pitch) || !reader.U64(block_size) ||
        block_size > std::numeric_limits<size_t>::max() ||
        !reader.Bytes(static_cast<size_t>(block_size), blocks)) {
      error = "native texture cache subresource is truncated";
      return false;
    }
    subresource.blocks.assign(blocks.begin(), blocks.end());
    parsed.subresources.push_back(std::move(subresource));
  }
  if (!reader.AtEnd()) {
    error = "native texture cache has trailing bytes";
    return false;
  }
  texture = std::move(parsed);
  return true;
}

size_t EstimateMeshSize(const StaticMesh &mesh) {
  size_t size = sizeof(StaticMesh);
  for (const StaticMeshSubset &subset : mesh.subsets) {
    if (subset.vertices.size() >
            (std::numeric_limits<size_t>::max() - size) /
                sizeof(StaticMeshVertex) ||
        subset.indices.size() >
            (std::numeric_limits<size_t>::max() - size) / sizeof(uint16_t)) {
      return std::numeric_limits<size_t>::max();
    }
    size += subset.name.size();
    size += subset.vertices.size() * sizeof(StaticMeshVertex);
    size += subset.indices.size() * sizeof(uint16_t);
  }
  return size;
}

size_t EstimateTextureSize(const DecodedTexture &texture) {
  size_t size = sizeof(DecodedTexture);
  for (const DecodedTextureSubresource &subresource : texture.subresources) {
    if (subresource.blocks.size() >
        std::numeric_limits<size_t>::max() - size) {
      return std::numeric_limits<size_t>::max();
    }
    size += subresource.blocks.size();
  }
  return size;
}

} // namespace

struct NativeContentStore::Impl {
  NativeContentConfig config;
  std::filesystem::path cache_directory;
  std::unordered_map<std::string, EffectivePackageSource> sources;

  mutable std::mutex state_mutex;
  std::condition_variable_any request_ready;
  std::unordered_map<AssetKey, std::shared_ptr<AssetEntry>, AssetKeyHasher>
      assets;
  std::deque<std::shared_ptr<AssetEntry>> requests;
  std::vector<std::jthread> workers;
  std::vector<std::string> diagnostics;
  uint64_t use_clock = 0;
  size_t resident_decoded_bytes = 0;
  size_t queue_rejections = 0;
  size_t cache_hits = 0;
  size_t cache_misses = 0;
  size_t cache_corruptions = 0;
  bool started = false;

  mutable std::mutex archive_mutex;
  std::unordered_map<std::string, ArchiveState> archives;
  uint64_t archive_use_clock = 0;
  size_t resident_archive_bytes = 0;

  void AddDiagnostic(std::string message) {
    std::lock_guard lock(state_mutex);
    diagnostics.push_back(std::move(message));
  }

  bool ValidateSource(const EffectivePackageSource &source,
                      std::string &error) const {
    std::error_code filesystem_error;
    const uintmax_t file_size =
        std::filesystem::file_size(source.host_path, filesystem_error);
    if (filesystem_error) {
      error = "cannot inspect native source '" + source.host_path.string() +
              "': " + filesystem_error.message();
      return false;
    }
    const auto write_time =
        std::filesystem::last_write_time(source.host_path, filesystem_error);
    if (filesystem_error) {
      error = "cannot inspect native source time '" +
              source.host_path.string() + "': " + filesystem_error.message();
      return false;
    }
    if (file_size != source.file_size ||
        static_cast<int64_t>(write_time.time_since_epoch().count()) !=
            source.last_write_time) {
      error = "native package changed after startup: " +
              source.host_path.string();
      return false;
    }
    return true;
  }

  std::filesystem::path CachePath(const AssetEntry &entry) const {
    const uint64_t key_hash = HashAssetKey(entry.key, entry.source.revision);
    std::ostringstream filename;
    filename << (entry.key.kind == AssetKind::kMesh ? "mesh-" : "texture-")
             << std::hex << std::setw(16) << std::setfill('0') << key_hash
             << ".bin";
    return cache_directory / filename.str();
  }

  enum class CacheLoadStatus {
    kMissing,
    kHit,
    kInvalid,
  };

  CacheLoadStatus LoadCache(const AssetEntry &entry, DecodedResult &result,
                            std::string &invalid_reason) {
    const std::filesystem::path path = CachePath(entry);
    std::error_code filesystem_error;
    if (!std::filesystem::exists(path, filesystem_error)) {
      if (filesystem_error) {
        invalid_reason = "cannot inspect cache file: " +
                         filesystem_error.message();
        return CacheLoadStatus::kInvalid;
      }
      return CacheLoadStatus::kMissing;
    }

    const uintmax_t file_size =
        std::filesystem::file_size(path, filesystem_error);
    if (filesystem_error || file_size < kCacheHeaderSize ||
        file_size > config.maximum_asset_bytes + kCacheHeaderSize) {
      invalid_reason = filesystem_error
                           ? "cannot inspect cache size: " +
                                 filesystem_error.message()
                           : "cache size is outside the supported range";
      return CacheLoadStatus::kInvalid;
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
      invalid_reason = "cannot open cache file";
      return CacheLoadStatus::kInvalid;
    }
    std::vector<uint8_t> bytes(static_cast<size_t>(file_size));
    input.read(reinterpret_cast<char *>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    if (!input) {
      invalid_reason = "cache file is truncated";
      return CacheLoadStatus::kInvalid;
    }

    if (!std::equal(kCacheMagic.begin(), kCacheMagic.end(), bytes.begin())) {
      invalid_reason = "cache magic is invalid";
      return CacheLoadStatus::kInvalid;
    }
    ByteReader header(
        std::span(bytes).subspan(kCacheMagic.size(),
                                 kCacheHeaderSize - kCacheMagic.size()));
    uint32_t version = 0;
    uint32_t kind = 0;
    uint64_t key_hash = 0;
    uint64_t source_revision = 0;
    uint64_t payload_identity = 0;
    uint64_t body_size = 0;
    uint64_t body_hash = 0;
    if (!header.U32(version) || !header.U32(kind) ||
        !header.U64(key_hash) || !header.U64(source_revision) ||
        !header.U64(payload_identity) || !header.U64(body_size) ||
        !header.U64(body_hash) || !header.AtEnd() ||
        version != kCacheVersion ||
        kind != static_cast<uint32_t>(entry.key.kind) ||
        key_hash != HashAssetKey(entry.key, entry.source.revision) ||
        source_revision != entry.source.revision ||
        body_size != bytes.size() - kCacheHeaderSize ||
        body_size > config.maximum_asset_bytes ||
        (entry.key.expected_payload_identity != 0 &&
         payload_identity != entry.key.expected_payload_identity)) {
      invalid_reason = "cache header does not match the request";
      return CacheLoadStatus::kInvalid;
    }

    const std::span<const uint8_t> body =
        std::span(bytes).subspan(kCacheHeaderSize);
    if (HashBytes(body) != body_hash) {
      invalid_reason = "cache body checksum does not match";
      return CacheLoadStatus::kInvalid;
    }

    result.payload_identity = payload_identity;
    result.status = NativeContentStatus::kReady;
    std::string decode_error;
    if (entry.key.kind == AssetKind::kMesh) {
      auto mesh = std::make_shared<StaticMesh>();
      if (!DeserializeMesh(body, *mesh, decode_error)) {
        invalid_reason = decode_error;
        return CacheLoadStatus::kInvalid;
      }
      result.resident_size = EstimateMeshSize(*mesh);
      result.mesh = std::move(mesh);
    } else {
      auto texture = std::make_shared<DecodedTexture>();
      if (!DeserializeTexture(body, *texture, decode_error)) {
        invalid_reason = decode_error;
        return CacheLoadStatus::kInvalid;
      }
      result.resident_size = EstimateTextureSize(*texture);
      result.texture = std::move(texture);
    }
    if (result.resident_size > config.maximum_resident_decoded_bytes) {
      invalid_reason = "cached asset exceeds the decoded residency limit";
      return CacheLoadStatus::kInvalid;
    }
    return CacheLoadStatus::kHit;
  }

  void RemoveInvalidCache(const AssetEntry &entry,
                          std::string_view invalid_reason) {
    const std::filesystem::path path = CachePath(entry);
    std::error_code filesystem_error;
    std::filesystem::remove(path, filesystem_error);
    std::string diagnostic = "Removed invalid native content cache '" +
                             path.string() + "': " +
                             std::string(invalid_reason);
    if (filesystem_error) {
      diagnostic += " (removal failed: " + filesystem_error.message() + ")";
    }
    AddDiagnostic(std::move(diagnostic));
  }

  bool SaveCache(const AssetEntry &entry, const DecodedResult &result,
                 std::string &error) {
    std::vector<uint8_t> body;
    bool serialized = false;
    if (entry.key.kind == AssetKind::kMesh && result.mesh) {
      serialized = SerializeMesh(*result.mesh, body, error);
    } else if (entry.key.kind == AssetKind::kTexture && result.texture) {
      serialized = SerializeTexture(*result.texture, body, error);
    }
    if (!serialized) {
      if (error.empty()) {
        error = "decoded asset type does not match its request";
      }
      return false;
    }
    if (body.size() > config.maximum_asset_bytes) {
      error = "derived native content cache exceeds the asset-size limit";
      return false;
    }

    std::vector<uint8_t> output;
    output.reserve(kCacheHeaderSize + body.size());
    output.insert(output.end(), kCacheMagic.begin(), kCacheMagic.end());
    AppendU32(output, kCacheVersion);
    AppendU32(output, static_cast<uint32_t>(entry.key.kind));
    AppendU64(output, HashAssetKey(entry.key, entry.source.revision));
    AppendU64(output, entry.source.revision);
    AppendU64(output, result.payload_identity);
    AppendU64(output, body.size());
    AppendU64(output, HashBytes(body));
    output.insert(output.end(), body.begin(), body.end());

    const std::filesystem::path path = CachePath(entry);
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path temporary =
        path.string() + ".tmp-" + std::to_string(nonce);
    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    if (!file) {
      error = "cannot create native content cache '" + temporary.string() +
              "'";
      return false;
    }
    file.write(reinterpret_cast<const char *>(output.data()),
               static_cast<std::streamsize>(output.size()));
    file.close();
    if (!file) {
      std::error_code cleanup_error;
      std::filesystem::remove(temporary, cleanup_error);
      error = "cannot write native content cache '" + temporary.string() +
              "'";
      return false;
    }

    std::error_code filesystem_error;
    std::filesystem::rename(temporary, path, filesystem_error);
    if (!filesystem_error) {
      return true;
    }
    std::filesystem::remove(path, filesystem_error);
    if (filesystem_error) {
      std::error_code cleanup_error;
      std::filesystem::remove(temporary, cleanup_error);
      error = "cannot replace native content cache '" + path.string() +
              "': " + filesystem_error.message();
      return false;
    }
    std::filesystem::rename(temporary, path, filesystem_error);
    if (filesystem_error) {
      std::error_code cleanup_error;
      std::filesystem::remove(temporary, cleanup_error);
      error = "cannot install native content cache '" + path.string() +
              "': " + filesystem_error.message();
      return false;
    }
    return true;
  }

  bool EvictArchivePayloads(size_t required_bytes,
                            std::string &error) {
    if (required_bytes > config.maximum_resident_archive_bytes) {
      error = "archive payload exceeds the archive residency limit";
      return false;
    }
    while (resident_archive_bytes >
           config.maximum_resident_archive_bytes - required_bytes) {
      auto candidate = archives.end();
      for (auto archive = archives.begin(); archive != archives.end();
           ++archive) {
        if (!archive->second.payload ||
            archive->second.payload.use_count() != 1) {
          continue;
        }
        if (candidate == archives.end() ||
            archive->second.last_use < candidate->second.last_use) {
          candidate = archive;
        }
      }
      if (candidate == archives.end()) {
        error = "archive residency is pinned above its byte limit";
        return false;
      }
      resident_archive_bytes -= candidate->second.payload->size();
      candidate->second.payload.reset();
    }
    return true;
  }

  bool ReadAssetBytes(const AssetEntry &entry, std::vector<uint8_t> &bytes,
                      uint64_t &payload_identity, std::string &error) {
    std::lock_guard lock(archive_mutex);
    auto archive_iterator =
        archives
            .try_emplace(entry.key.package_path,
                         ArchiveState{entry.source})
            .first;
    ArchiveState &state = archive_iterator->second;
    state.last_use = ++archive_use_clock;
    if (!state.indexed) {
      if (!ReadFbrbArchiveIndex(state.source.host_path, state.archive, error)) {
        return false;
      }
      state.entry_indices.reserve(state.archive.entries.size());
      for (size_t index = 0; index < state.archive.entries.size(); ++index) {
        const FbrbEntry &archive_entry = state.archive.entries[index];
        if (archive_entry.active == kFbrbActiveEntry) {
          state.entry_indices.insert_or_assign(FoldPath(archive_entry.path),
                                               index);
        }
      }
      state.indexed = true;
    }

    const auto entry_iterator =
        state.entry_indices.find(entry.key.resource_path);
    if (entry_iterator == state.entry_indices.end()) {
      error = "resource is not present in package '" +
              entry.key.package_path + "': " + entry.key.resource_path;
      return false;
    }
    const FbrbEntry &archive_entry =
        state.archive.entries[entry_iterator->second];
    if (FoldPath(archive_entry.resource_type) != entry.key.resource_type) {
      error = "resource type mismatch for '" + entry.key.resource_path +
              "': archive contains '" + archive_entry.resource_type + "'";
      return false;
    }
    if (archive_entry.payload_size > config.maximum_asset_bytes) {
      error = "resource exceeds the native asset-size limit: " +
              entry.key.resource_path;
      return false;
    }

    if (!state.payload) {
      if (state.archive.uncompressed_payload_size >
          config.maximum_archive_payload_bytes) {
        error = "package payload exceeds the per-archive decode limit: " +
                state.source.host_path.string();
        return false;
      }
      if (!EvictArchivePayloads(state.archive.uncompressed_payload_size,
                                error)) {
        return false;
      }
      auto payload = std::make_shared<std::vector<uint8_t>>();
      if (!ReadFbrbPayload(state.archive,
                           config.maximum_archive_payload_bytes, *payload,
                           error)) {
        return false;
      }
      resident_archive_bytes += payload->size();
      state.payload = std::move(payload);
    }

    const uint64_t end = uint64_t(archive_entry.payload_offset) +
                         archive_entry.payload_size;
    if (end > state.payload->size()) {
      error = "resource exceeds the decoded package payload";
      return false;
    }
    const auto resource = std::span(*state.payload)
                              .subspan(archive_entry.payload_offset,
                                       archive_entry.payload_size);
    payload_identity = HashBytes(resource);
    if (entry.key.expected_payload_identity != 0 &&
        payload_identity != entry.key.expected_payload_identity) {
      error = "resource payload identity changed for '" +
              entry.key.resource_path + "'";
      return false;
    }
    bytes.assign(resource.begin(), resource.end());
    return true;
  }

  DecodedResult DecodeSource(const AssetEntry &entry) {
    DecodedResult result;
    std::vector<uint8_t> bytes;
    if (!ReadAssetBytes(entry, bytes, result.payload_identity, result.error)) {
      return result;
    }

    if (entry.key.kind == AssetKind::kMesh) {
      MeshDataDocument document;
      MeshDataParseStatus parse_status = MeshDataParseStatus::kMalformed;
      if (!ParseXenonMeshData(bytes, document, result.error, {},
                              &parse_status)) {
        result.status = parse_status == MeshDataParseStatus::kUnsupported
                            ? NativeContentStatus::kUnsupported
                            : NativeContentStatus::kFailed;
        return result;
      }
      auto mesh = std::make_shared<StaticMesh>();
      StaticMeshDecodeStatus decode_status =
          StaticMeshDecodeStatus::kMalformed;
      if (!DecodeXenonStaticMesh(bytes, document, *mesh, result.error,
                                 &decode_status)) {
        result.status = decode_status == StaticMeshDecodeStatus::kUnsupported
                            ? NativeContentStatus::kUnsupported
                            : NativeContentStatus::kFailed;
        return result;
      }
      result.resident_size = EstimateMeshSize(*mesh);
      result.mesh = std::move(mesh);
    } else {
      XenonTextureHeader header;
      XenonTextureStatus texture_status = XenonTextureStatus::kMalformed;
      if (!ParseXenonTextureHeader(bytes, header, result.error,
                                   &texture_status)) {
        result.status = texture_status == XenonTextureStatus::kUnsupported
                            ? NativeContentStatus::kUnsupported
                            : NativeContentStatus::kFailed;
        return result;
      }
      auto texture = std::make_shared<DecodedTexture>();
      if (!DecodeXenonTexture(bytes, header, *texture, result.error,
                              config.maximum_asset_bytes, &texture_status)) {
        result.status = texture_status == XenonTextureStatus::kUnsupported
                            ? NativeContentStatus::kUnsupported
                            : NativeContentStatus::kFailed;
        return result;
      }
      result.resident_size = EstimateTextureSize(*texture);
      result.texture = std::move(texture);
    }

    if (result.resident_size == std::numeric_limits<size_t>::max() ||
        result.resident_size > config.maximum_resident_decoded_bytes) {
      result.status = NativeContentStatus::kFailed;
      result.mesh.reset();
      result.texture.reset();
      result.error = "decoded asset exceeds the residency limit";
      return result;
    }
    result.status = NativeContentStatus::kReady;
    return result;
  }

  bool EvictDecoded(size_t required_bytes,
                    const std::shared_ptr<AssetEntry> &current,
                    std::string &error) {
    if (required_bytes > config.maximum_resident_decoded_bytes) {
      error = "decoded asset exceeds the decoded residency limit";
      return false;
    }
    while (resident_decoded_bytes >
           config.maximum_resident_decoded_bytes - required_bytes) {
      auto candidate = assets.end();
      for (auto asset = assets.begin(); asset != assets.end(); ++asset) {
        const std::shared_ptr<AssetEntry> &entry = asset->second;
        if (entry == current || entry->status != NativeContentStatus::kReady) {
          continue;
        }
        const bool pinned =
            (entry->mesh && entry->mesh.use_count() != 1) ||
            (entry->texture && entry->texture.use_count() != 1);
        if (pinned) {
          continue;
        }
        if (candidate == assets.end() ||
            entry->last_use < candidate->second->last_use) {
          candidate = asset;
        }
      }
      if (candidate == assets.end()) {
        error = "decoded residency is pinned above its byte limit";
        return false;
      }
      resident_decoded_bytes -= candidate->second->resident_size;
      assets.erase(candidate);
    }
    return true;
  }

  void Process(const std::shared_ptr<AssetEntry> &entry) {
    DecodedResult result;
    bool cache_hit = false;
    if (!ValidateSource(entry->source, result.error)) {
      result.status = NativeContentStatus::kFailed;
    } else {
      std::string invalid_reason;
      const CacheLoadStatus cache_status =
          LoadCache(*entry, result, invalid_reason);
      {
        std::lock_guard lock(state_mutex);
        if (cache_status == CacheLoadStatus::kHit) {
          ++cache_hits;
        } else {
          ++cache_misses;
          if (cache_status == CacheLoadStatus::kInvalid) {
            ++cache_corruptions;
          }
        }
      }
      if (cache_status == CacheLoadStatus::kInvalid) {
        RemoveInvalidCache(*entry, invalid_reason);
      }
      cache_hit = cache_status == CacheLoadStatus::kHit;
      if (cache_status != CacheLoadStatus::kHit) {
        result = DecodeSource(*entry);
      }
    }

    bool save_cache = false;
    {
      std::lock_guard lock(state_mutex);
      if (!started) {
        return;
      }
      if (result.status == NativeContentStatus::kReady &&
          !EvictDecoded(result.resident_size, entry, result.error)) {
        result.status = NativeContentStatus::kFailed;
        result.mesh.reset();
        result.texture.reset();
        result.resident_size = 0;
      }
      entry->status = result.status;
      entry->mesh = result.mesh;
      entry->texture = result.texture;
      entry->actual_payload_identity = result.payload_identity;
      entry->resident_size = result.resident_size;
      entry->error = result.error;
      entry->last_use = ++use_clock;
      resident_decoded_bytes += result.resident_size;
      save_cache =
          result.status == NativeContentStatus::kReady && !cache_hit;
    }

    if (save_cache) {
      std::string cache_error;
      if (!SaveCache(*entry, result, cache_error)) {
        AddDiagnostic("Cannot persist native content cache for '" +
                      entry->key.resource_path + "': " + cache_error);
      }
    }
  }

  void Worker(std::stop_token stop_token) {
    while (!stop_token.stop_requested()) {
      std::shared_ptr<AssetEntry> entry;
      {
        std::unique_lock lock(state_mutex);
        request_ready.wait(lock, stop_token, [&] {
          return !requests.empty() || !started;
        });
        if (stop_token.stop_requested() || !started) {
          return;
        }
        entry = requests.front();
        requests.pop_front();
        entry->status = NativeContentStatus::kDecoding;
      }
      Process(entry);
    }
  }

  template <typename Request>
  Request MakeRequest(const SceneAssetIdentity &identity, AssetKind kind) {
    Request result;
    AssetKey key;
    key.kind = kind;
    key.package_path = FoldPackagePath(identity.package_path);
    key.resource_path = FoldPath(identity.resource_path);
    key.resource_type = FoldPath(identity.resource_type);
    key.expected_payload_identity = identity.payload_identity;

    const std::string expected_type =
        kind == AssetKind::kMesh ? "meshdata" : "xenontexture";
    if (key.package_path.empty() || key.resource_path.empty()) {
      result.status = NativeContentStatus::kFailed;
      result.error = "native content identity has an empty package or resource path";
      return result;
    }
    if (key.resource_type.empty()) {
      key.resource_type = expected_type;
    }
    if (key.resource_type != expected_type) {
      result.status = NativeContentStatus::kFailed;
      result.error = "native content identity has the wrong resource type";
      return result;
    }

    std::lock_guard lock(state_mutex);
    if (!started) {
      result.status = NativeContentStatus::kStopped;
      result.error = "native content store is not running";
      return result;
    }
    const auto source = sources.find(key.package_path);
    if (source == sources.end()) {
      result.status = NativeContentStatus::kFailed;
      result.error = "native package is not present in the effective package view: " +
                     key.package_path;
      return result;
    }
    const auto existing = assets.find(key);
    if (existing != assets.end()) {
      const std::shared_ptr<AssetEntry> &entry = existing->second;
      entry->last_use = ++use_clock;
      result.status = entry->status;
      result.payload_identity = entry->actual_payload_identity;
      result.error = entry->error;
      if constexpr (std::is_same_v<Request, NativeMeshRequest>) {
        result.mesh = entry->mesh;
      } else {
        result.texture = entry->texture;
      }
      return result;
    }
    if (requests.size() >= config.maximum_queued_requests) {
      ++queue_rejections;
      result.status = NativeContentStatus::kQueueFull;
      result.error = "native content request queue is full";
      return result;
    }

    auto entry = std::make_shared<AssetEntry>();
    entry->key = std::move(key);
    entry->source = source->second;
    entry->last_use = ++use_clock;
    assets.emplace(entry->key, entry);
    requests.push_back(entry);
    result.status = NativeContentStatus::kQueued;
    request_ready.notify_one();
    return result;
  }
};

NativeContentStore::NativeContentStore() : impl_(std::make_unique<Impl>()) {}

NativeContentStore::~NativeContentStore() { Shutdown(); }

bool NativeContentStore::Start(EffectivePackageView package_view,
                               const std::filesystem::path &cache_root,
                               std::string &error,
                               const NativeContentConfig &config) {
  Shutdown();
  error.clear();
  if (config.worker_count == 0 || config.worker_count > 16 ||
      config.maximum_queued_requests == 0 ||
      config.maximum_asset_bytes == 0 ||
      config.maximum_archive_payload_bytes == 0 ||
      config.maximum_resident_archive_bytes == 0 ||
      config.maximum_resident_decoded_bytes == 0) {
    error = "native content limits are invalid";
    return false;
  }
  if (package_view.sources.empty()) {
    error = "effective package view is empty";
    return false;
  }

  std::error_code filesystem_error;
  std::filesystem::create_directories(cache_root, filesystem_error);
  if (filesystem_error) {
    error = "cannot create native content cache '" + cache_root.string() +
            "': " + filesystem_error.message();
    return false;
  }

  impl_->config = config;
  impl_->cache_directory = cache_root;
  for (EffectivePackageSource &source : package_view.sources) {
    source.logical_path = FoldPackagePath(source.logical_path);
    if (source.logical_path.empty()) {
      error = "effective package view contains an empty logical path";
      impl_->sources.clear();
      return false;
    }
    if (!impl_->sources.emplace(source.logical_path, std::move(source)).second) {
      error = "effective package view contains a duplicate source";
      impl_->sources.clear();
      return false;
    }
  }

  {
    std::lock_guard lock(impl_->state_mutex);
    impl_->started = true;
  }
  try {
    impl_->workers.reserve(config.worker_count);
    for (size_t index = 0; index < config.worker_count; ++index) {
      impl_->workers.emplace_back(
          [implementation = impl_.get()](std::stop_token stop_token) {
            implementation->Worker(stop_token);
          });
    }
  } catch (const std::exception &exception) {
    error = "cannot start native content workers: " +
            std::string(exception.what());
    Shutdown();
    return false;
  }
  return true;
}

void NativeContentStore::Shutdown() {
  if (!impl_) {
    return;
  }
  {
    std::lock_guard lock(impl_->state_mutex);
    impl_->started = false;
    impl_->requests.clear();
  }
  for (std::jthread &worker : impl_->workers) {
    worker.request_stop();
  }
  impl_->request_ready.notify_all();
  impl_->workers.clear();

  {
    std::lock_guard lock(impl_->state_mutex);
    impl_->assets.clear();
    impl_->sources.clear();
    impl_->diagnostics.clear();
    impl_->resident_decoded_bytes = 0;
    impl_->queue_rejections = 0;
    impl_->cache_hits = 0;
    impl_->cache_misses = 0;
    impl_->cache_corruptions = 0;
    impl_->use_clock = 0;
  }
  {
    std::lock_guard lock(impl_->archive_mutex);
    impl_->archives.clear();
    impl_->resident_archive_bytes = 0;
    impl_->archive_use_clock = 0;
  }
}

NativeMeshRequest
NativeContentStore::RequestMesh(const SceneAssetIdentity &identity) {
  return impl_->MakeRequest<NativeMeshRequest>(identity, AssetKind::kMesh);
}

NativeTextureRequest
NativeContentStore::RequestTexture(const SceneAssetIdentity &identity) {
  return impl_->MakeRequest<NativeTextureRequest>(identity,
                                                  AssetKind::kTexture);
}

NativeContentStats NativeContentStore::stats() const {
  NativeContentStats result;
  {
    std::lock_guard lock(impl_->state_mutex);
    for (const auto &[key, entry] : impl_->assets) {
      switch (entry->status) {
      case NativeContentStatus::kQueued:
        ++result.queued;
        break;
      case NativeContentStatus::kDecoding:
        ++result.decoding;
        break;
      case NativeContentStatus::kReady:
        ++result.ready;
        break;
      case NativeContentStatus::kUnsupported:
        ++result.unsupported;
        break;
      case NativeContentStatus::kFailed:
        ++result.failed;
        break;
      default:
        break;
      }
    }
    result.queue_rejections = impl_->queue_rejections;
    result.cache_hits = impl_->cache_hits;
    result.cache_misses = impl_->cache_misses;
    result.cache_corruptions = impl_->cache_corruptions;
    result.resident_decoded_bytes = impl_->resident_decoded_bytes;
  }
  {
    std::lock_guard lock(impl_->archive_mutex);
    result.resident_archive_bytes = impl_->resident_archive_bytes;
  }
  return result;
}

std::vector<std::string> NativeContentStore::DrainDiagnostics() {
  std::lock_guard lock(impl_->state_mutex);
  std::vector<std::string> result;
  result.swap(impl_->diagnostics);
  return result;
}

} // namespace bfbc2
