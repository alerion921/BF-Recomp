#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cstring>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "bfbc2_dbx.h"
#include "bfbc2_fbrb.h"
#include "bfbc2_gzip.h"
#include "bfbc2_mesh_data.h"
#include "bfbc2_xenon_texture.h"

namespace {

bool Check(bool condition, const char *expression, int line) {
  if (!condition) {
    std::fprintf(stderr, "line %d: %s\n", line, expression);
  }
  return condition;
}

#define CHECK(expression)                                                      \
  do {                                                                         \
    if (!Check((expression), #expression, __LINE__))                            \
      return false;                                                            \
  } while (false)

void AppendU32BigEndian(std::vector<uint8_t> &output, uint32_t value) {
  output.push_back(static_cast<uint8_t>(value >> 24));
  output.push_back(static_cast<uint8_t>(value >> 16));
  output.push_back(static_cast<uint8_t>(value >> 8));
  output.push_back(static_cast<uint8_t>(value));
}

void PutU32BigEndian(std::vector<uint8_t> &output, size_t offset,
                     uint32_t value) {
  output[offset] = static_cast<uint8_t>(value >> 24);
  output[offset + 1] = static_cast<uint8_t>(value >> 16);
  output[offset + 2] = static_cast<uint8_t>(value >> 8);
  output[offset + 3] = static_cast<uint8_t>(value);
}

struct TestDirectory {
  std::filesystem::path path;

  TestDirectory() {
    path = std::filesystem::temp_directory_path() /
           ("bfbc2-fbrb-test-" +
            std::to_string(std::chrono::steady_clock::now()
                               .time_since_epoch()
                               .count()));
    std::filesystem::create_directory(path);
  }

  ~TestDirectory() {
    std::error_code error;
    for (const auto &entry : std::filesystem::directory_iterator(path, error)) {
      std::filesystem::remove(entry.path(), error);
    }
    std::filesystem::remove(path, error);
  }
};

std::vector<uint8_t> MakeMetadata(uint32_t active = bfbc2::kFbrbActiveEntry,
                                  uint32_t payload_offset = 4,
                                  uint32_t payload_size = 8,
                                  bool payload_compressed = true) {
  constexpr std::string_view path = "objects/test.meshdata";
  constexpr std::string_view type = "MeshData";

  std::vector<uint8_t> strings;
  strings.insert(strings.end(), path.begin(), path.end());
  strings.push_back(0);
  const uint32_t type_offset = static_cast<uint32_t>(strings.size());
  strings.insert(strings.end(), type.begin(), type.end());
  strings.push_back(0);

  std::vector<uint8_t> metadata;
  AppendU32BigEndian(metadata, bfbc2::kFbrbVersion);
  AppendU32BigEndian(metadata, static_cast<uint32_t>(strings.size()));
  metadata.insert(metadata.end(), strings.begin(), strings.end());
  AppendU32BigEndian(metadata, 2);

  AppendU32BigEndian(metadata, 0);
  AppendU32BigEndian(metadata, active);
  AppendU32BigEndian(metadata, payload_offset);
  AppendU32BigEndian(metadata, payload_size);
  AppendU32BigEndian(metadata, 12);
  AppendU32BigEndian(metadata, type_offset);

  AppendU32BigEndian(metadata, 0);
  AppendU32BigEndian(metadata, 0);
  AppendU32BigEndian(metadata, 0);
  AppendU32BigEndian(metadata, 0);
  AppendU32BigEndian(metadata, 0);
  AppendU32BigEndian(metadata, type_offset);

  metadata.push_back(payload_compressed ? 1 : 0);
  AppendU32BigEndian(metadata, 32);
  return metadata;
}

bool WriteArchive(const std::filesystem::path &path,
                  std::span<const uint8_t> metadata,
                  std::span<const uint8_t> payload = {},
                  size_t metadata_padding = 0) {
  std::vector<uint8_t> compressed;
  std::string error;
  if (!bfbc2::CompressGzip(metadata, compressed, error)) {
    return false;
  }
  compressed.resize(compressed.size() + metadata_padding, 0);

  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  const std::array<uint8_t, 4> magic{'F', 'b', 'R', 'B'};
  output.write(reinterpret_cast<const char *>(magic.data()), magic.size());
  std::array<uint8_t, 4> size{
      static_cast<uint8_t>(compressed.size() >> 24),
      static_cast<uint8_t>(compressed.size() >> 16),
      static_cast<uint8_t>(compressed.size() >> 8),
      static_cast<uint8_t>(compressed.size())};
  output.write(reinterpret_cast<const char *>(size.data()), size.size());
  output.write(reinterpret_cast<const char *>(compressed.data()),
               static_cast<std::streamsize>(compressed.size()));
  output.write(reinterpret_cast<const char *>(payload.data()),
               static_cast<std::streamsize>(payload.size()));
  return bool(output);
}

uint32_t LoadU32BigEndian(std::span<const uint8_t> bytes, size_t offset) {
  return (static_cast<uint32_t>(bytes[offset]) << 24) |
         (static_cast<uint32_t>(bytes[offset + 1]) << 16) |
         (static_cast<uint32_t>(bytes[offset + 2]) << 8) |
         static_cast<uint32_t>(bytes[offset + 3]);
}

bool ValidateArchiveCorpus(const std::filesystem::path &path,
                           bool list_entries, bool print_mesh_stats,
                           bool print_texture_stats) {
  static_assert(sizeof(size_t) >= sizeof(uint32_t));
  bfbc2::FbrbArchive archive;
  std::string error;
  if (!bfbc2::ReadFbrbArchiveIndex(path, archive, error)) {
    std::fprintf(stderr, "%s\n", error.c_str());
    return false;
  }
  std::vector<uint8_t> payload;
  if (!bfbc2::ReadFbrbPayload(
          archive, static_cast<size_t>(archive.uncompressed_payload_size),
          payload, error)) {
    std::fprintf(stderr, "%s\n", error.c_str());
    return false;
  }

  if (list_entries) {
    for (const auto &entry : archive.entries) {
      std::fprintf(stdout, "%c %10llu %-24s %s\n",
                   entry.active == bfbc2::kFbrbActiveEntry ? '+' : '-',
                   static_cast<unsigned long long>(entry.payload_size),
                   entry.resource_type.c_str(), entry.path.c_str());
    }
  }

  constexpr std::string_view kDbxMagic = "{binary}";
  size_t dbx_count = 0;
  size_t mesh_data_count = 0;
  size_t unsupported_mesh_data_count = 0;
  size_t static_mesh_count = 0;
  size_t texture_count = 0;
  size_t unsupported_texture_count = 0;
  std::map<std::string, size_t> mesh_layout_counts;
  std::map<std::string, std::string> mesh_layout_samples;
  std::map<std::string, size_t> texture_layout_counts;
  std::map<std::string, std::string> texture_layout_samples;
  for (const auto &entry : archive.entries) {
    if (entry.active != bfbc2::kFbrbActiveEntry) {
      continue;
    }
    const auto bytes =
        std::span(payload).subspan(static_cast<size_t>(entry.payload_offset),
                                   static_cast<size_t>(entry.payload_size));
    if (entry.resource_type == "XenonTexture" && bytes.size() >= 32) {
      const std::string key =
          "kind=" + std::to_string(LoadU32BigEndian(bytes, 0)) +
          " format=" + std::to_string(LoadU32BigEndian(bytes, 8)) +
          " dimensions=" + std::to_string(LoadU32BigEndian(bytes, 16)) +
          "x" + std::to_string(LoadU32BigEndian(bytes, 20)) +
          " mips=" + std::to_string(LoadU32BigEndian(bytes, 28));
      ++texture_layout_counts[key];
      if (!texture_layout_samples.contains(key)) {
        std::string sample =
            entry.path + " bytes=" + std::to_string(bytes.size()) + " words=";
        const size_t word_count = std::min<size_t>(12, bytes.size() / 4);
        for (size_t i = 0; i < word_count; ++i) {
          if (i != 0) {
            sample.push_back(',');
          }
          bfbc2::XenonTextureHeader texture_header;
          bfbc2::XenonTextureStatus texture_status;
          if (!bfbc2::ParseXenonTextureHeader(bytes, texture_header, error,
                                               &texture_status)) {
            if (texture_status == bfbc2::XenonTextureStatus::kUnsupported) {
              ++unsupported_texture_count;
            } else {
              std::fprintf(stderr, "XenonTexture parse failed for %s: %s\n",
                           entry.path.c_str(), error.c_str());
              return false;
            }
          } else {
            bfbc2::DecodedTexture decoded_texture;
            if (!bfbc2::DecodeXenonTexture(bytes, texture_header,
                                           decoded_texture, error)) {
              if (texture_status == bfbc2::XenonTextureStatus::kUnsupported) {
                ++unsupported_texture_count;
              } else {
                std::fprintf(stderr, "XenonTexture decode failed for %s: %s\n",
                             entry.path.c_str(), error.c_str());
                return false;
              }
            } else {
              ++texture_count;
            }
          }
          sample += std::to_string(LoadU32BigEndian(bytes, i * 4));
        }
        texture_layout_samples.emplace(key, std::move(sample));
      }
    }
    if (entry.resource_type == "MeshData") {
      bfbc2::MeshDataDocument mesh;
      bfbc2::MeshDataParseStatus status;
      if (!bfbc2::ParseXenonMeshData(bytes, mesh, error, {}, &status)) {
        if (status == bfbc2::MeshDataParseStatus::kUnsupported) {
          ++unsupported_mesh_data_count;
          continue;
        }
        std::fprintf(stderr, "MeshData parse failed for %s: %s\n",
                     entry.path.c_str(), error.c_str());
        return false;
      }
      ++mesh_data_count;
      if (mesh.mesh_type == 0 && mesh.unknown == 0) {
        bfbc2::StaticMesh decoded;
        bfbc2::StaticMeshDecodeStatus decode_status;
        if (!bfbc2::DecodeXenonStaticMesh(bytes, mesh, decoded, error,
                                          &decode_status)) {
          std::fprintf(stderr, "static MeshData decode failed for %s: %s\n",
                       entry.path.c_str(), error.c_str());
          return false;
        }
        ++static_mesh_count;
        if (print_mesh_stats) {
          std::fprintf(stdout, "rigid %s\n", entry.path.c_str());
        }
      }
      for (const auto &subset : mesh.subsets) {
        const std::string key =
            "type=" + std::to_string(mesh.mesh_type) +
            " unknown=" + std::to_string(mesh.unknown) +
            " stride=" + std::to_string(subset.vertex_stride) +
            " primitive=" + std::to_string(subset.primitive_type) +
            " bones=" + std::to_string(subset.bones_per_vertex) +
            " extra=" + std::to_string(mesh.subset_extra_size);
        ++mesh_layout_counts[key];
        if (!mesh_layout_samples.contains(key)) {
          std::string sample;
          const size_t sample_size =
              std::min<size_t>(16, bytes.size() - subset.vertex_data_offset);
          char encoded[4];
          for (size_t i = 0; i < sample_size; ++i) {
            std::snprintf(encoded, sizeof(encoded), "%02X",
                          bytes[subset.vertex_data_offset + i]);
            if (!sample.empty()) {
              sample.push_back(' ');
            }
            sample += encoded;
          }
          mesh_layout_samples.emplace(key, std::move(sample));
        }
      }
    }
    if (bytes.size() >= kDbxMagic.size() &&
        std::equal(kDbxMagic.begin(), kDbxMagic.end(), bytes.begin())) {
      bfbc2::DbxDocument document;
      if (!bfbc2::ParseDbx(bytes, document, error)) {
        std::fprintf(stderr, "DBX parse failed for %s: %s\n",
                     entry.path.c_str(), error.c_str());
        return false;
      }
      ++dbx_count;
    }
  }

  std::fprintf(stdout,
               "validated %zu entries, %zu DBX documents, %zu supported "
               "MeshData resources (%zu rigid static), and %zu unsupported "
               "MeshData resources; %zu supported and %zu unsupported "
               "XenonTexture resources in %s\n",
               archive.entries.size(), dbx_count, mesh_data_count,
               static_mesh_count,
               unsupported_mesh_data_count,
               texture_count, unsupported_texture_count,
               path.string().c_str());
  if (print_mesh_stats) {
    for (const auto &[layout, count] : mesh_layout_counts) {
      std::fprintf(stdout, "%6zu %s sample=%s\n", count, layout.c_str(),
                   mesh_layout_samples.at(layout).c_str());
    }
  }
  if (print_texture_stats) {
    for (const auto &[layout, count] : texture_layout_counts) {
      std::fprintf(stdout, "%6zu %s sample=%s\n", count, layout.c_str(),
                   texture_layout_samples.at(layout).c_str());
    }
  }
  return true;
}

void DumpDbxNode(const bfbc2::DbxDocument &document, uint32_t node_index,
                 size_t depth) {
  const bfbc2::DbxNode &node = document.nodes[node_index];
  std::fprintf(stdout, "%*s%s", static_cast<int>(depth * 2), "",
               std::string(document.String(node.tag_index)).c_str());
  for (const bfbc2::DbxAttribute &attribute : node.attributes) {
    std::fprintf(
        stdout, " %s=\"%s\"",
        std::string(document.String(attribute.name_index)).c_str(),
        std::string(document.String(attribute.value_index)).c_str());
  }

  if (const auto *text = std::get_if<bfbc2::DbxTextValue>(&node.value)) {
    std::fprintf(stdout, " = \"%s\"",
                 std::string(document.String(text->string_index)).c_str());
  } else if (const auto *byte =
                 std::get_if<bfbc2::DbxByteValue>(&node.value)) {
    std::fprintf(stdout, " = byte(marker=%u,value=%u)", byte->marker,
                 byte->value);
  } else if (const auto *numeric =
                 std::get_if<bfbc2::DbxNumericArrayValue>(&node.value)) {
    std::fprintf(stdout, " = numeric(count=%llu,width=%llu)",
                 static_cast<unsigned long long>(numeric->count),
                 static_cast<unsigned long long>(numeric->element_width));
    const size_t shown = std::min<size_t>(numeric->bytes.size(), 64);
    std::fprintf(stdout, " [");
    for (size_t index = 0; index < shown; ++index) {
      std::fprintf(stdout, "%s%02X", index == 0 ? "" : " ",
                   numeric->bytes[index]);
    }
    if (shown != numeric->bytes.size()) {
      std::fprintf(stdout, " ...");
    }
    std::fprintf(stdout, "]");
    if (numeric->element_width == 4 && numeric->count <= 16) {
      std::fprintf(stdout, " floats=[");
      for (uint64_t index = 0; index < numeric->count; ++index) {
        const size_t offset = static_cast<size_t>(index) * 4;
        const uint32_t bits = LoadU32BigEndian(numeric->bytes, offset);
        float value = 0.0f;
        std::memcpy(&value, &bits, sizeof(value));
        std::fprintf(stdout, "%s%.9g", index == 0 ? "" : ",", value);
      }
      std::fprintf(stdout, "]");
    }
  }
  std::fprintf(stdout, "\n");

  if (const auto *container =
          std::get_if<bfbc2::DbxContainerValue>(&node.value)) {
    for (uint32_t child : container->children) {
      DumpDbxNode(document, child, depth + 1);
    }
  }
}

bool DumpDbxResource(const std::filesystem::path &archive_path,
                     std::string_view resource_path) {
  bfbc2::FbrbArchive archive;
  std::string error;
  if (!bfbc2::ReadFbrbArchiveIndex(archive_path, archive, error)) {
    std::fprintf(stderr, "%s\n", error.c_str());
    return false;
  }
  std::vector<uint8_t> payload;
  if (!bfbc2::ReadFbrbPayload(
          archive, static_cast<size_t>(archive.uncompressed_payload_size),
          payload, error)) {
    std::fprintf(stderr, "%s\n", error.c_str());
    return false;
  }
  const auto entry = std::find_if(
      archive.entries.begin(), archive.entries.end(),
      [&](const bfbc2::FbrbEntry &value) {
        return value.active == bfbc2::kFbrbActiveEntry &&
               value.path == resource_path;
      });
  if (entry == archive.entries.end()) {
    std::fprintf(stderr, "resource not found: %s\n",
                 std::string(resource_path).c_str());
    return false;
  }
  bfbc2::DbxDocument document;
  const auto bytes =
      std::span(payload).subspan(entry->payload_offset, entry->payload_size);
  if (!bfbc2::ParseDbx(bytes, document, error)) {
    std::fprintf(stderr, "%s\n", error.c_str());
    return false;
  }
  for (uint32_t root : document.roots) {
    DumpDbxNode(document, root, 0);
  }
  return true;
}

bool Run() {
  TestDirectory test;
  const std::array<uint8_t, 16> payload{
      0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 0, 0xFF, 0, 0, 0, 0, 0, 0};
  const auto metadata = MakeMetadata();
  const auto archive_path = test.path / "valid.fbrb";
  CHECK(WriteArchive(archive_path, metadata, payload));

  bfbc2::FbrbArchive archive;
  std::string error = "stale";
  if (!bfbc2::ReadFbrbArchiveIndex(archive_path, archive, error)) {
    std::fprintf(stderr, "archive parse failed: %s\n", error.c_str());
    return false;
  }
  CHECK(error.empty());
  CHECK(archive.path == archive_path);
  CHECK(archive.entries.size() == 2);
  CHECK(archive.entries[0].path == "objects/test.meshdata");
  CHECK(archive.entries[0].resource_type == "MeshData");

  const auto padded_path = test.path / "padded-metadata.fbrb";
  CHECK(WriteArchive(padded_path, metadata, payload, 64));
  CHECK(bfbc2::ReadFbrbArchiveIndex(padded_path, archive, error));
  CHECK(archive.entries.size() == 2);

  std::vector<uint8_t> stored_payload(96, 0);
  std::fill_n(stored_payload.begin(), 32, 0xA7);
  const auto stored_path = test.path / "stored-payload.fbrb";
  CHECK(WriteArchive(stored_path,
                     MakeMetadata(bfbc2::kFbrbActiveEntry, 4, 8, false),
                     stored_payload, 64));
  CHECK(bfbc2::ReadFbrbArchiveIndex(stored_path, archive, error));
  CHECK(!archive.payload_compressed);
  std::vector<uint8_t> decoded_stored_payload;
  CHECK(bfbc2::ReadFbrbPayload(archive, 32, decoded_stored_payload,
                               error));
  CHECK(decoded_stored_payload ==
        std::vector<uint8_t>(32, 0xA7));

  std::vector<uint8_t> corrected_stored_payload(96, 0x5C);
  const auto corrected_stored_path =
      test.path / "stored-payload-size-correction.fbrb";
  CHECK(WriteArchive(
      corrected_stored_path,
      MakeMetadata(bfbc2::kFbrbActiveEntry, 4, 92, false),
      corrected_stored_payload));
  CHECK(bfbc2::ReadFbrbArchiveIndex(corrected_stored_path, archive,
                                    error));
  CHECK(!archive.payload_compressed);
  CHECK(archive.uncompressed_payload_size == 96);
  CHECK(bfbc2::ReadFbrbPayload(archive, 96, decoded_stored_payload,
                               error));
  CHECK(decoded_stored_payload == corrected_stored_payload);

  CHECK(bfbc2::ReadFbrbArchiveIndex(archive_path, archive, error));
  CHECK(archive.entries[0].active == bfbc2::kFbrbActiveEntry);
  CHECK(archive.entries[0].payload_offset == 4);
  CHECK(archive.entries[0].payload_size == 8);
  CHECK(archive.entries[0].alternate_size == 12);
  CHECK(archive.entries[1].active == 0);
  CHECK(archive.uncompressed_payload_size == 32);
  CHECK(archive.stored_payload_size == payload.size());
  CHECK(archive.file_size ==
        archive.stored_payload_offset + archive.stored_payload_size);

  std::vector<uint8_t> first_member(12, 0x31);
  std::vector<uint8_t> second_member(20, 0x72);
  std::vector<uint8_t> compressed_first;
  std::vector<uint8_t> compressed_second;
  CHECK(bfbc2::CompressGzip(first_member, compressed_first, error));
  CHECK(bfbc2::CompressGzip(second_member, compressed_second, error));
  compressed_first.insert(compressed_first.end(), compressed_second.begin(),
                          compressed_second.end());
  const auto concatenated_path = test.path / "concatenated.fbrb";
  CHECK(WriteArchive(concatenated_path, metadata, compressed_first));
  CHECK(bfbc2::ReadFbrbArchiveIndex(concatenated_path, archive, error));
  std::vector<uint8_t> decoded_payload;
  CHECK(bfbc2::ReadFbrbPayload(archive, 32, decoded_payload, error));
  CHECK(decoded_payload.size() == 32);
  CHECK(std::all_of(decoded_payload.begin(), decoded_payload.begin() + 12,
                    [](uint8_t value) { return value == 0x31; }));
  CHECK(std::all_of(decoded_payload.begin() + 12, decoded_payload.end(),
                    [](uint8_t value) { return value == 0x72; }));
  CHECK(!bfbc2::ReadFbrbPayload(archive, 31, decoded_payload, error));
  CHECK(error.find("exceeds the supported size") != std::string::npos);

  compressed_first[compressed_first.size() - 8] ^= 1;
  CHECK(WriteArchive(test.path / "payload-crc.fbrb", metadata,
                     compressed_first));
  CHECK(bfbc2::ReadFbrbArchiveIndex(test.path / "payload-crc.fbrb", archive,
                                    error));
  CHECK(!bfbc2::ReadFbrbPayload(archive, 32, decoded_payload, error));
  CHECK(error.find("CRC") != std::string::npos);

  auto invalid_active = MakeMetadata(1);
  CHECK(WriteArchive(test.path / "active.fbrb", invalid_active, payload));
  CHECK(!bfbc2::ReadFbrbArchiveIndex(test.path / "active.fbrb", archive,
                                     error));
  CHECK(error.find("active flag") != std::string::npos);

  auto invalid_bounds = MakeMetadata(bfbc2::kFbrbActiveEntry, 28, 8);
  CHECK(WriteArchive(test.path / "bounds.fbrb", invalid_bounds, payload));
  CHECK(!bfbc2::ReadFbrbArchiveIndex(test.path / "bounds.fbrb", archive,
                                     error));
  CHECK(error.find("exceeds declared payload size") != std::string::npos);

  auto invalid_version = metadata;
  PutU32BigEndian(invalid_version, 0, 3);
  CHECK(WriteArchive(test.path / "version.fbrb", invalid_version, payload));
  CHECK(!bfbc2::ReadFbrbArchiveIndex(test.path / "version.fbrb", archive,
                                     error));
  CHECK(error.find("metadata header") != std::string::npos);

  auto invalid_encoding = metadata;
  invalid_encoding[invalid_encoding.size() - 5] = 2;
  CHECK(WriteArchive(test.path / "encoding.fbrb", invalid_encoding, payload));
  CHECK(!bfbc2::ReadFbrbArchiveIndex(test.path / "encoding.fbrb", archive,
                                     error));
  CHECK(error.find("encoding") != std::string::npos);

  auto invalid_string = metadata;
  const uint32_t string_table_size =
      static_cast<uint32_t>(std::string_view("objects/test.meshdata").size() +
                            1 + std::string_view("MeshData").size() + 1);
  invalid_string[8 + string_table_size - 1] = 'x';
  CHECK(WriteArchive(test.path / "string.fbrb", invalid_string, payload));
  CHECK(!bfbc2::ReadFbrbArchiveIndex(test.path / "string.fbrb", archive,
                                     error));
  CHECK(error.find("not terminated") != std::string::npos);

  std::ofstream bad_magic(test.path / "magic.fbrb",
                          std::ios::binary | std::ios::trunc);
  bad_magic << "Bad!";
  bad_magic.close();
  CHECK(!bfbc2::ReadFbrbArchiveIndex(test.path / "magic.fbrb", archive,
                                     error));
  CHECK(error.find("outside the supported range") != std::string::npos ||
        error.find("invalid header") != std::string::npos);
  return true;
}

bool FindArchiveEntries(const std::filesystem::path &root,
                        std::string needle) {
  std::replace(needle.begin(), needle.end(), '\\', '/');
  std::transform(needle.begin(), needle.end(), needle.begin(),
                 [](unsigned char value) {
                   return static_cast<char>(std::tolower(value));
                 });
  size_t match_count = 0;
  size_t failure_count = 0;
  std::error_code filesystem_error;
  for (const auto &file :
       std::filesystem::recursive_directory_iterator(root,
                                                     filesystem_error)) {
    if (filesystem_error) {
      std::fprintf(stderr, "%s\n",
                   filesystem_error.message().c_str());
      return false;
    }
    if (!file.is_regular_file() ||
        file.path().extension() != ".fbrb") {
      continue;
    }
    bfbc2::FbrbArchive archive;
    std::string error;
    if (!bfbc2::ReadFbrbArchiveIndex(file.path(), archive, error)) {
      ++failure_count;
      std::fprintf(stderr, "unreadable archive %s: %s\n",
                   file.path().string().c_str(), error.c_str());
      continue;
    }
    for (const bfbc2::FbrbEntry &entry : archive.entries) {
      std::string folded = entry.path;
      std::replace(folded.begin(), folded.end(), '\\', '/');
      std::transform(folded.begin(), folded.end(), folded.begin(),
                     [](unsigned char value) {
                       return static_cast<char>(std::tolower(value));
                     });
      if (folded.find(needle) == std::string::npos) {
        continue;
      }
      std::fprintf(stdout, "%s\t%s\t%s\n",
                   file.path().string().c_str(),
                   entry.resource_type.c_str(), entry.path.c_str());
      ++match_count;
    }
  }
  std::fprintf(stdout, "found %zu matching entries (%zu unreadable archives)\n",
               match_count, failure_count);
  return true;
}

bool ExtractArchiveEntry(const std::filesystem::path &archive_path,
                         std::string resource_path,
                         const std::filesystem::path &output_path) {
  bfbc2::FbrbArchive archive;
  std::string error;
  if (!bfbc2::ReadFbrbArchiveIndex(archive_path, archive, error)) {
    std::fprintf(stderr, "%s\n", error.c_str());
    return false;
  }
  std::replace(resource_path.begin(), resource_path.end(), '\\', '/');
  std::transform(resource_path.begin(), resource_path.end(),
                 resource_path.begin(), [](unsigned char value) {
                   return static_cast<char>(std::tolower(value));
                 });
  const auto entry = std::find_if(
      archive.entries.begin(), archive.entries.end(),
      [&](const bfbc2::FbrbEntry &candidate) {
        std::string folded = candidate.path;
        std::replace(folded.begin(), folded.end(), '\\', '/');
        std::transform(folded.begin(), folded.end(), folded.begin(),
                       [](unsigned char value) {
                         return static_cast<char>(std::tolower(value));
                       });
        return candidate.active == bfbc2::kFbrbActiveEntry &&
               folded == resource_path;
      });
  if (entry == archive.entries.end()) {
    std::fprintf(stderr, "resource not found: %s\n",
                 resource_path.c_str());
    return false;
  }
  std::vector<uint8_t> payload;
  if (!bfbc2::ReadFbrbPayload(archive,
                              archive.uncompressed_payload_size,
                              payload, error)) {
    std::fprintf(stderr, "%s\n", error.c_str());
    return false;
  }
  std::ofstream output(output_path,
                       std::ios::binary | std::ios::trunc);
  output.write(
      reinterpret_cast<const char *>(payload.data() +
                                      entry->payload_offset),
      static_cast<std::streamsize>(entry->payload_size));
  if (!output) {
    std::fprintf(stderr, "cannot write: %s\n",
                 output_path.string().c_str());
    return false;
  }
  return true;
}

} // namespace

int main(int argc, char **argv) {
  if (argc == 2) {
    return ValidateArchiveCorpus(argv[1], false, false, false) ? 0 : 1;
  }
  if (argc == 3 && std::string_view(argv[2]) == "--list") {
    return ValidateArchiveCorpus(argv[1], true, false, false) ? 0 : 1;
  }
  if (argc == 3 && std::string_view(argv[2]) == "--mesh-stats") {
    return ValidateArchiveCorpus(argv[1], false, true, false) ? 0 : 1;
  }
  if (argc == 3 && std::string_view(argv[2]) == "--texture-stats") {
    return ValidateArchiveCorpus(argv[1], false, false, true) ? 0 : 1;
  }
  if (argc == 4 && std::string_view(argv[2]) == "--dbx-dump") {
    return DumpDbxResource(argv[1], argv[3]) ? 0 : 1;
  }
  if (argc == 4 && std::string_view(argv[2]) == "--find-entry") {
    return FindArchiveEntries(argv[1], argv[3]) ? 0 : 1;
  }
  if (argc == 5 && std::string_view(argv[2]) == "--extract-entry") {
    return ExtractArchiveEntry(argv[1], argv[3], argv[4]) ? 0 : 1;
  }
  if (argc != 1) {
    std::fprintf(stderr,
                 "usage: bfbc2_fbrb_test [archive.fbrb "
                 "[--list|--mesh-stats|--texture-stats|--dbx-dump path|"
                 "--find-entry substring|--extract-entry path output]]\n");
    return 2;
  }
  return Run() ? 0 : 1;
}
