// bfbc2_recomp - ReXGlue Recompiled Project

#include "bfbc2_fbrb.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <limits>
#include <span>
#include <string_view>
#include <vector>

#include "bfbc2_gzip.h"

namespace bfbc2 {
namespace {

constexpr size_t kMaximumCompressedMetadataSize = 16 * 1024 * 1024;
constexpr size_t kMaximumMetadataSize = 64 * 1024 * 1024;
constexpr uint32_t kMaximumEntryCount = 1024 * 1024;

uint32_t LoadU32BigEndian(std::span<const uint8_t> input, size_t offset) {
  return (uint32_t(input[offset]) << 24) |
         (uint32_t(input[offset + 1]) << 16) |
         (uint32_t(input[offset + 2]) << 8) | uint32_t(input[offset + 3]);
}

bool ReadString(std::span<const uint8_t> table, uint32_t offset,
                std::string &result, std::string &error) {
  if (offset >= table.size()) {
    error = "FbRB string offset is outside the string table";
    return false;
  }
  const auto terminator =
      std::find(table.begin() + offset, table.end(), uint8_t{0});
  if (terminator == table.end()) {
    error = "FbRB string is not terminated";
    return false;
  }
  result.assign(reinterpret_cast<const char *>(table.data() + offset),
                static_cast<size_t>(terminator - table.begin() - offset));
  return true;
}

} // namespace

bool ReadFbrbArchiveIndex(const std::filesystem::path &path,
                          FbrbArchive &archive, std::string &error) {
  error.clear();

  std::error_code filesystem_error;
  const uintmax_t file_size =
      std::filesystem::file_size(path, filesystem_error);
  if (filesystem_error) {
    error = "cannot inspect FbRB archive '" + path.string() +
            "': " + filesystem_error.message();
    return false;
  }
  if (file_size < 12 || file_size > std::numeric_limits<uint64_t>::max()) {
    error = "FbRB archive size is outside the supported range: " +
            path.string();
    return false;
  }

  std::ifstream input(path, std::ios::binary);
  if (!input) {
    error = "cannot open FbRB archive: " + path.string();
    return false;
  }

  std::array<uint8_t, 8> header{};
  input.read(reinterpret_cast<char *>(header.data()), header.size());
  if (!input ||
      std::string_view(reinterpret_cast<const char *>(header.data()), 4) !=
          "FbRB") {
    error = "FbRB archive has an invalid header: " + path.string();
    return false;
  }

  const uint32_t compressed_metadata_size = LoadU32BigEndian(header, 4);
  if (compressed_metadata_size == 0 ||
      compressed_metadata_size > kMaximumCompressedMetadataSize ||
      uint64_t(compressed_metadata_size) + header.size() >= file_size) {
    error = "FbRB compressed metadata size is invalid: " + path.string();
    return false;
  }

  std::vector<uint8_t> compressed_metadata(compressed_metadata_size);
  input.read(reinterpret_cast<char *>(compressed_metadata.data()),
             compressed_metadata.size());
  if (!input) {
    error = "FbRB compressed metadata is truncated: " + path.string();
    return false;
  }

  std::vector<uint8_t> metadata;
  std::string gzip_error;
  if (!DecompressZeroPaddedGzip(compressed_metadata,
                               kMaximumMetadataSize, metadata,
                               gzip_error)) {
    error = "cannot decompress FbRB metadata in '" + path.string() +
            "': " + gzip_error;
    return false;
  }

  size_t cursor = 0;
  auto read_u32 = [&](uint32_t &value) {
    if (cursor > metadata.size() || metadata.size() - cursor < 4) {
      return false;
    }
    value = LoadU32BigEndian(metadata, cursor);
    cursor += 4;
    return true;
  };

  uint32_t version = 0;
  uint32_t string_table_size = 0;
  if (!read_u32(version) || version != kFbrbVersion ||
      !read_u32(string_table_size) ||
      string_table_size > metadata.size() - cursor) {
    error = "FbRB metadata header is invalid: " + path.string();
    return false;
  }

  const std::span<const uint8_t> string_table(metadata.data() + cursor,
                                               string_table_size);
  cursor += string_table_size;

  uint32_t entry_count = 0;
  if (!read_u32(entry_count) || entry_count > kMaximumEntryCount ||
      uint64_t(entry_count) * 24 > metadata.size() - cursor) {
    error = "FbRB entry table is invalid: " + path.string();
    return false;
  }

  FbrbArchive parsed;
  parsed.path = path;
  parsed.entries.reserve(entry_count);
  for (uint32_t index = 0; index < entry_count; ++index) {
    const uint32_t path_offset = LoadU32BigEndian(metadata, cursor);
    const uint32_t active = LoadU32BigEndian(metadata, cursor + 4);
    const uint32_t payload_offset = LoadU32BigEndian(metadata, cursor + 8);
    const uint32_t payload_size = LoadU32BigEndian(metadata, cursor + 12);
    const uint32_t alternate_size = LoadU32BigEndian(metadata, cursor + 16);
    const uint32_t resource_type_offset =
        LoadU32BigEndian(metadata, cursor + 20);
    cursor += 24;

    if (active != 0 && active != kFbrbActiveEntry) {
      error = "FbRB entry has an unsupported active flag: " + path.string();
      return false;
    }

    FbrbEntry entry;
    entry.active = active;
    entry.payload_offset = payload_offset;
    entry.payload_size = payload_size;
    entry.alternate_size = alternate_size;
    if (!ReadString(string_table, path_offset, entry.path, error) ||
        !ReadString(string_table, resource_type_offset, entry.resource_type,
                    error)) {
      error += ": " + path.string();
      return false;
    }
    parsed.entries.push_back(std::move(entry));
  }

  if (metadata.size() - cursor != 5 || metadata[cursor] > 1) {
    error = "FbRB payload encoding is unsupported: " + path.string();
    return false;
  }
  parsed.payload_compressed = metadata[cursor] != 0;
  parsed.uncompressed_payload_size =
      LoadU32BigEndian(metadata, cursor + 1);
  parsed.stored_payload_offset =
      uint64_t(header.size()) + compressed_metadata_size;
  parsed.stored_payload_size =
      uint64_t(file_size) - parsed.stored_payload_offset;
  parsed.file_size = static_cast<uint64_t>(file_size);

  uint64_t maximum_entry_end = 0;
  size_t first_exceeding_entry = parsed.entries.size();
  for (size_t index = 0; index < parsed.entries.size(); ++index) {
    const FbrbEntry &entry = parsed.entries[index];
    if (!entry.active) {
      continue;
    }
    const uint64_t entry_end =
        uint64_t(entry.payload_offset) + entry.payload_size;
    maximum_entry_end = std::max(maximum_entry_end, entry_end);
    if (entry_end > parsed.uncompressed_payload_size &&
        first_exceeding_entry == parsed.entries.size()) {
      first_exceeding_entry = index;
    }
  }
  if (first_exceeding_entry != parsed.entries.size()) {
    constexpr uint64_t kRetailStoredPayloadCorrection = 64;
    const bool recognized_stored_size_bug =
        !parsed.payload_compressed &&
        maximum_entry_end == parsed.stored_payload_size &&
        maximum_entry_end <= std::numeric_limits<uint32_t>::max() &&
        maximum_entry_end - parsed.uncompressed_payload_size ==
            kRetailStoredPayloadCorrection;
    if (recognized_stored_size_bug) {
      // Two retail on-demand archives under-report their stored payload by
      // exactly one 64-byte block while the entry table and file agree.
      parsed.uncompressed_payload_size =
          static_cast<uint32_t>(maximum_entry_end);
    } else {
      const FbrbEntry &entry =
          parsed.entries[first_exceeding_entry];
      error =
          "FbRB entry " + std::to_string(first_exceeding_entry) + " '" +
          entry.path + "' range [" +
          std::to_string(entry.payload_offset) + ", " +
          std::to_string(uint64_t(entry.payload_offset) +
                         entry.payload_size) +
          ") exceeds declared payload size " +
          std::to_string(parsed.uncompressed_payload_size) + ": " +
          path.string();
      return false;
    }
  }

  const auto write_time =
      std::filesystem::last_write_time(path, filesystem_error);
  if (filesystem_error) {
    error = "cannot inspect FbRB modification time '" + path.string() +
            "': " + filesystem_error.message();
    return false;
  }
  parsed.last_write_time =
      static_cast<int64_t>(write_time.time_since_epoch().count());

  archive = std::move(parsed);
  return true;
}

bool ReadFbrbPayload(const FbrbArchive &archive, size_t maximum_output_size,
                     std::vector<uint8_t> &payload, std::string &error) {
  payload.clear();
  if (archive.uncompressed_payload_size > maximum_output_size) {
    error = "FbRB payload exceeds the supported size: " +
            archive.path.string();
    return false;
  }
  if (archive.stored_payload_size >
          static_cast<uint64_t>(std::numeric_limits<size_t>::max()) ||
      archive.stored_payload_size >
          static_cast<uint64_t>(
              std::numeric_limits<std::streamsize>::max()) ||
      archive.stored_payload_offset >
          static_cast<uint64_t>(std::numeric_limits<std::streamoff>::max())) {
    error = "FbRB stored payload exceeds host stream limits: " +
            archive.path.string();
    return false;
  }

  std::ifstream input(archive.path, std::ios::binary);
  if (!input) {
    error = "cannot open FbRB archive: " + archive.path.string();
    return false;
  }
  input.seekg(static_cast<std::streamoff>(archive.stored_payload_offset));
  if (!input) {
    error = "cannot seek to FbRB payload: " + archive.path.string();
    return false;
  }

  std::vector<uint8_t> stored(static_cast<size_t>(archive.stored_payload_size));
  input.read(reinterpret_cast<char *>(stored.data()),
             static_cast<std::streamsize>(stored.size()));
  if (!input) {
    error = "FbRB stored payload is truncated: " + archive.path.string();
    return false;
  }

  if (!archive.payload_compressed) {
    if (stored.size() < archive.uncompressed_payload_size) {
      error = "FbRB stored payload is shorter than metadata: " +
              archive.path.string();
      return false;
    }
    if (!std::all_of(
            stored.begin() + archive.uncompressed_payload_size,
            stored.end(), [](uint8_t value) { return value == 0; })) {
      error = "FbRB stored payload has nonzero trailing data: " +
              archive.path.string();
      return false;
    }
    payload.assign(
        stored.begin(),
        stored.begin() + archive.uncompressed_payload_size);
    return true;
  }

  std::string gzip_error;
  if (!DecompressConcatenatedGzip(stored, maximum_output_size, payload,
                                  gzip_error)) {
    error = "cannot decompress FbRB payload in '" + archive.path.string() +
            "': " + gzip_error;
    return false;
  }
  if (payload.size() != archive.uncompressed_payload_size) {
    payload.clear();
    error = "FbRB payload size does not match metadata: " +
            archive.path.string();
    return false;
  }
  return true;
}

} // namespace bfbc2
