#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "bfbc2_fbrb.h"
#include "bfbc2_gzip.h"
#include "bfbc2_native_content.h"

namespace {

bool Check(bool condition, const char *expression, int line) {
  if (!condition) {
    std::fprintf(stderr, "line %d: %s\n", line, expression);
  }
  return condition;
}

#define CHECK(expression)                                                      \
  do {                                                                         \
    if (!Check(bool(expression), #expression, __LINE__)) {                     \
      return false;                                                            \
    }                                                                          \
  } while (false)

void AppendU16BigEndian(std::vector<uint8_t> &bytes, uint16_t value) {
  bytes.push_back(static_cast<uint8_t>(value >> 8));
  bytes.push_back(static_cast<uint8_t>(value));
}

void AppendU32BigEndian(std::vector<uint8_t> &bytes, uint32_t value) {
  bytes.push_back(static_cast<uint8_t>(value >> 24));
  bytes.push_back(static_cast<uint8_t>(value >> 16));
  bytes.push_back(static_cast<uint8_t>(value >> 8));
  bytes.push_back(static_cast<uint8_t>(value));
}

std::vector<uint8_t> MakeMesh() {
  std::vector<uint8_t> bytes;
  AppendU32BigEndian(bytes, 0);
  AppendU16BigEndian(bytes, 0);
  bytes.push_back(1);
  const std::string name = "opaque";
  bytes.insert(bytes.end(), name.begin(), name.end());
  bytes.push_back(0);
  AppendU32BigEndian(bytes, 1);
  AppendU32BigEndian(bytes, 3);
  AppendU32BigEndian(bytes, 0);
  AppendU32BigEndian(bytes, 0);
  bytes.push_back(8);
  bytes.push_back(3);
  bytes.push_back(0);
  bytes.push_back(0);
  AppendU16BigEndian(bytes, 0);
  bytes.push_back(0xA5);
  bytes.insert(bytes.end(), 28, 0xCC);
  const std::array<uint16_t, 12> vertices{
      0x3C00, 0x0000, 0x0000, 0x3C00, 0x0000, 0x3C00,
      0x0000, 0x3C00, 0x0000, 0x0000, 0x3C00, 0x3C00};
  for (uint16_t value : vertices) {
    AppendU16BigEndian(bytes, value);
  }
  AppendU16BigEndian(bytes, 0);
  AppendU16BigEndian(bytes, 1);
  AppendU16BigEndian(bytes, 2);
  return bytes;
}

std::vector<uint8_t> MakeMetadata(std::string_view resource_path,
                                  uint32_t payload_size) {
  constexpr std::string_view resource_type = "MeshData";
  std::vector<uint8_t> strings;
  strings.insert(strings.end(), resource_path.begin(), resource_path.end());
  strings.push_back(0);
  const uint32_t type_offset = static_cast<uint32_t>(strings.size());
  strings.insert(strings.end(), resource_type.begin(), resource_type.end());
  strings.push_back(0);

  std::vector<uint8_t> metadata;
  AppendU32BigEndian(metadata, bfbc2::kFbrbVersion);
  AppendU32BigEndian(metadata, static_cast<uint32_t>(strings.size()));
  metadata.insert(metadata.end(), strings.begin(), strings.end());
  AppendU32BigEndian(metadata, 1);
  AppendU32BigEndian(metadata, 0);
  AppendU32BigEndian(metadata, bfbc2::kFbrbActiveEntry);
  AppendU32BigEndian(metadata, 0);
  AppendU32BigEndian(metadata, payload_size);
  AppendU32BigEndian(metadata, payload_size);
  AppendU32BigEndian(metadata, type_offset);
  metadata.push_back(1);
  AppendU32BigEndian(metadata, payload_size);
  return metadata;
}

bool WriteArchive(const std::filesystem::path &path,
                  std::span<const uint8_t> resource,
                  std::string_view resource_path) {
  std::vector<uint8_t> compressed_metadata;
  std::vector<uint8_t> compressed_payload;
  std::string error;
  const std::vector<uint8_t> metadata =
      MakeMetadata(resource_path, static_cast<uint32_t>(resource.size()));
  if (!bfbc2::CompressGzip(metadata, compressed_metadata, error) ||
      !bfbc2::CompressGzip(resource, compressed_payload, error)) {
    return false;
  }

  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  const std::array<uint8_t, 4> magic{'F', 'b', 'R', 'B'};
  output.write(reinterpret_cast<const char *>(magic.data()), magic.size());
  std::array<uint8_t, 4> metadata_size{
      static_cast<uint8_t>(compressed_metadata.size() >> 24),
      static_cast<uint8_t>(compressed_metadata.size() >> 16),
      static_cast<uint8_t>(compressed_metadata.size() >> 8),
      static_cast<uint8_t>(compressed_metadata.size())};
  output.write(reinterpret_cast<const char *>(metadata_size.data()),
               metadata_size.size());
  output.write(reinterpret_cast<const char *>(compressed_metadata.data()),
               static_cast<std::streamsize>(compressed_metadata.size()));
  output.write(reinterpret_cast<const char *>(compressed_payload.data()),
               static_cast<std::streamsize>(compressed_payload.size()));
  return bool(output);
}

struct TestDirectory {
  std::filesystem::path root;
  std::filesystem::path cache;

  TestDirectory() {
    root = std::filesystem::temp_directory_path() /
           ("bfbc2-native-content-test-" +
            std::to_string(std::chrono::steady_clock::now()
                               .time_since_epoch()
                               .count()));
    cache = root / "cache";
    std::filesystem::create_directories(cache);
  }

  ~TestDirectory() {
    std::error_code error;
    for (const auto &entry : std::filesystem::directory_iterator(cache, error)) {
      std::filesystem::remove(entry.path(), error);
    }
    std::filesystem::remove(cache, error);
    for (const auto &entry : std::filesystem::directory_iterator(root, error)) {
      std::filesystem::remove(entry.path(), error);
    }
    std::filesystem::remove(root, error);
  }
};

bfbc2::EffectivePackageView
MakePackageView(const std::filesystem::path &archive_path) {
  std::error_code error;
  bfbc2::EffectivePackageSource source;
  source.logical_path = "test/scene.fbrb";
  source.host_path = archive_path;
  source.file_size = std::filesystem::file_size(archive_path, error);
  source.last_write_time = static_cast<int64_t>(
      std::filesystem::last_write_time(archive_path, error)
          .time_since_epoch()
          .count());
  source.revision = 0x123456789ABCDEF0ULL;
  bfbc2::EffectivePackageView view;
  view.revision = 1;
  view.sources.push_back(std::move(source));
  return view;
}

bfbc2::NativeMeshRequest
WaitForMesh(bfbc2::NativeContentStore &store,
            const bfbc2::SceneAssetIdentity &identity) {
  bfbc2::NativeMeshRequest result;
  for (size_t attempt = 0; attempt < 500; ++attempt) {
    result = store.RequestMesh(identity);
    if (result.status != bfbc2::NativeContentStatus::kQueued &&
        result.status != bfbc2::NativeContentStatus::kDecoding) {
      return result;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return result;
}

bool Run() {
  TestDirectory directory;
  const std::filesystem::path archive = directory.root / "scene.fbrb";
  constexpr std::string_view resource_path =
      "Objects/Test/Test_Mesh_lod0_data.res";
  const std::vector<uint8_t> mesh = MakeMesh();
  CHECK(WriteArchive(archive, mesh, resource_path));

  bfbc2::SceneAssetIdentity identity;
  identity.package_path = "GAME:\\dist\\xenon\\TEST\\SCENE.FBRB";
  identity.resource_path = "objects\\test\\test_mesh_lod0_data.res";
  identity.resource_type = "MeshData";

  bfbc2::NativeContentConfig config;
  config.worker_count = 1;
  config.maximum_queued_requests = 4;
  config.maximum_asset_bytes = 1024 * 1024;
  config.maximum_archive_payload_bytes = 1024 * 1024;
  config.maximum_resident_archive_bytes = 1024 * 1024;
  config.maximum_resident_decoded_bytes = 1024 * 1024;

  std::string error;
  bfbc2::NativeContentStore store;
  CHECK(store.Start(MakePackageView(archive), directory.cache, error, config));
  CHECK(error.empty());
  const bfbc2::NativeMeshRequest decoded = WaitForMesh(store, identity);
  CHECK(decoded.status == bfbc2::NativeContentStatus::kReady);
  CHECK(decoded.mesh != nullptr);
  CHECK(decoded.mesh->subsets.size() == 1);
  CHECK(decoded.mesh->subsets[0].vertices.size() == 3);
  CHECK(decoded.mesh->subsets[0].indices ==
        std::vector<uint16_t>({0, 1, 2}));
  CHECK(decoded.payload_identity != 0);
  const bfbc2::NativeContentStats first_stats = store.stats();
  CHECK(first_stats.ready == 1);
  CHECK(first_stats.cache_misses == 1);
  CHECK(first_stats.cache_hits == 0);
  CHECK(first_stats.resident_archive_bytes == mesh.size());
  store.Shutdown();

  CHECK(store.Start(MakePackageView(archive), directory.cache, error, config));
  const bfbc2::NativeMeshRequest cached = WaitForMesh(store, identity);
  CHECK(cached.status == bfbc2::NativeContentStatus::kReady);
  CHECK(cached.mesh != nullptr);
  CHECK(cached.payload_identity == decoded.payload_identity);
  const bfbc2::NativeContentStats cached_stats = store.stats();
  CHECK(cached_stats.cache_hits == 1);
  CHECK(cached_stats.cache_misses == 0);
  CHECK(cached_stats.resident_archive_bytes == 0);
  store.Shutdown();

  std::filesystem::path cache_file;
  for (const auto &entry : std::filesystem::directory_iterator(directory.cache)) {
    if (entry.path().extension() == ".bin") {
      cache_file = entry.path();
      break;
    }
  }
  CHECK(!cache_file.empty());
  {
    std::ofstream corrupt(cache_file, std::ios::binary | std::ios::trunc);
    corrupt << "bad";
  }

  CHECK(store.Start(MakePackageView(archive), directory.cache, error, config));
  const bfbc2::NativeMeshRequest recovered = WaitForMesh(store, identity);
  CHECK(recovered.status == bfbc2::NativeContentStatus::kReady);
  CHECK(store.stats().cache_corruptions == 1);
  CHECK(!store.DrainDiagnostics().empty());

  bfbc2::SceneAssetIdentity missing = identity;
  missing.package_path = "missing.fbrb";
  const auto missing_result = store.RequestMesh(missing);
  CHECK(missing_result.status == bfbc2::NativeContentStatus::kFailed);
  CHECK(missing_result.error.find("not present") != std::string::npos);
  store.Shutdown();
  return true;
}

} // namespace

int main() { return Run() ? 0 : 1; }
