// bfbc2_recomp - ReXGlue Recompiled Project

#include "bfbc2_package_manifest.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <rex/cvar.h>
#include <rex/filesystem/file_system.h>
#include <rex/filesystem/mount.h>
#include <rex/logging.h>


#include "bfbc2_fbrb.h"
#include "bfbc2_gzip.h"

REXCVAR_DEFINE_STRING(package_overlay_level, "levels/sp_01", "BFBC2/Debug",
                      "Logical level directory whose package deltas are merged with common data");
REXCVAR_DECLARE(uint32_t, user_language);

namespace bfbc2 {
namespace {

constexpr std::string_view kManifestAuthority = "Authorative";
constexpr std::string_view kSourcePrefix = "BundleSource ";
constexpr std::string_view kTargetPrefix = "BundleTarget ";
constexpr std::string_view kVersionPrefix = "Version ";
constexpr std::string_view kExecutablePrefix = "Executable ";
constexpr uintmax_t kMaximumManifestSize = 1024 * 1024;
constexpr size_t kMaximumMetadataSize = 64 * 1024 * 1024;
constexpr std::string_view kPackageCacheDirectory = "bfbc2_package_overlays_v1";
constexpr std::string_view kPackageCacheDevice = "\\Device\\Bfbc2PackageCache";
constexpr std::string_view kDlcDevice = "\\Device\\Bfbc2Dlc";
// Title Update 6, where Xenia and the launcher keep title updates (content type 000B0000).
constexpr std::string_view kTitleUpdateContentPath = "0000000000000000/454108A8/000B0000";
constexpr std::string_view kTitleUpdateDevice = "\\Device\\Bfbc2TitleUpdate";
// Its multiplayer program: version 0.0.6.7, entry point 0x83201AC8. The updated Default.xex runs
// it in place of Multiplayer Update 3's game.xex, and PS Restored's plugin is made for it.
constexpr std::string_view kTitleUpdateProgram = "game_03.xex";
constexpr uint32_t kTitleUpdateEntryPoint = 0x83201AC8;
constexpr uint32_t kTitleUpdateDlcVersion = 3;
// Marketplace content: <user_data_root>/<xuid>/<title id>/<content type>/<package>/.
constexpr std::string_view kDlcContentPath = "0000000000000000/454108A8/00000002";

struct KnownManifest {
  std::string_view signature;
  uint32_t version;
  size_t sources;
  size_t targets;
  // Entry point of the package's game.xex; the recompiled variant is registered as
  // "game.xex#<entry point>".
  uint32_t entry_point;
};

constexpr std::array<KnownManifest, 4> kKnownManifests = {{
    {"Signature 29027138e34e0c8752d198bf245a99e7d9fd0c41", 0, 330, 429, 0x82F8B6B8},
    {"Signature fbb6cba76e17a2ec52a63a77457e9137234ef82d", 1, 472, 923, 0x82F45718},
    {"Signature d3cc0aee84aa0d9726dcc98b85992051cef5a733", 2, 539, 1066, 0x82F89048},
    {"Signature 946b35712fd34bc01ce6ae201966936981f0a942", 3, 929, 1730, 0x83200E28},
}};

struct PackagePath {
  std::string manifest_path;
  std::string relative_path;
  // True for "package:" paths, which live in the DLC package rather than on the disc.
  bool dlc = false;
};

struct PackageRoots {
  std::filesystem::path game_data_root;
  std::filesystem::path dlc_root;
};

struct BundleGroup {
  PackagePath source;
  std::vector<PackagePath> targets;
};

struct PackageAlias {
  std::string source;
  std::string target;
};

struct PackageOverlay {
  std::vector<uint8_t> compressed_metadata;
  std::vector<FbrbArchive> archives;
  std::vector<uint32_t> padding_before;
  std::string cache_filename;
};

std::string FoldAsciiCase(std::string_view value) {
  std::string result(value);
  std::transform(result.begin(), result.end(), result.begin(), [](unsigned char character) {
    return static_cast<char>(std::tolower(character));
  });
  return result;
}

bool ParsePackagePath(std::string_view value, PackagePath& result, std::string& error,
                      bool allow_dlc = false) {
  constexpr std::string_view kGamePrefix = "game:";
  constexpr std::string_view kDlcPrefix = "package:";
  std::string_view relative;
  bool dlc = false;
  if (value.starts_with(kGamePrefix)) {
    relative = value.substr(kGamePrefix.size());
  } else if (allow_dlc && value.starts_with(kDlcPrefix)) {
    relative = value.substr(kDlcPrefix.size());
    dlc = true;
  } else {
    error = allow_dlc ? "package path does not start with 'game:' or 'package:'"
                      : "package path does not start with 'game:'";
    return false;
  }

  if (relative.empty() || relative.front() == '/' || relative.front() == '\\') {
    error = "package path is not relative to its root";
    return false;
  }

  std::string normalized;
  size_t segment_start = 0;
  while (segment_start < relative.size()) {
    const size_t separator = relative.find_first_of("/\\", segment_start);
    const size_t segment_end = separator == std::string_view::npos ? relative.size() : separator;
    const std::string_view segment = relative.substr(segment_start, segment_end - segment_start);
    if (segment.empty() || segment == "." || segment == ".." ||
        segment.find(':') != std::string_view::npos) {
      error = "package path contains an invalid segment";
      return false;
    }

    if (!normalized.empty()) {
      normalized.push_back('/');
    }
    normalized.append(segment);

    if (separator == std::string_view::npos) {
      break;
    }
    segment_start = separator + 1;
  }

  result.manifest_path = std::string(value);
  result.relative_path = std::move(normalized);
  result.dlc = dlc;
  return true;
}

bool ReadManifestLine(std::ifstream& input, std::string& line) {
  if (!std::getline(input, line)) {
    return false;
  }
  if (!line.empty() && line.back() == '\r') {
    line.pop_back();
  }
  return true;
}

bool ParseManifest(const std::filesystem::path& manifest_path, bool dlc,
                   std::vector<BundleGroup>& groups, std::string& error) {
  std::error_code filesystem_error;
  const uintmax_t manifest_size = std::filesystem::file_size(manifest_path, filesystem_error);
  if (filesystem_error) {
    error = "cannot inspect package manifest: " + filesystem_error.message();
    return false;
  }
  if (manifest_size == 0 || manifest_size > kMaximumManifestSize) {
    error = "package manifest size is outside the supported range";
    return false;
  }

  std::ifstream input(manifest_path, std::ios::binary);
  if (!input) {
    error = "cannot open package manifest";
    return false;
  }

  size_t line_number = 1;
  std::string line;
  if (!ReadManifestLine(input, line)) {
    error = "package manifest is empty";
    return false;
  }
  const auto known = std::find_if(kKnownManifests.begin(), kKnownManifests.end(),
                                  [&](const KnownManifest& value) {
                                    return value.signature == line && (value.version != 0) == dlc;
                                  });
  if (known == kKnownManifests.end()) {
    error = "line 1 does not contain a supported package signature";
    return false;
  }
  ++line_number;
  if (!ReadManifestLine(input, line) || line != kManifestAuthority) {
    error = "line 2 does not contain the supported authority marker";
    return false;
  }

  std::unordered_set<std::string> sources;
  BundleGroup* current_group = nullptr;
  size_t target_count = 0;
  uint32_t version = 0;
  while (ReadManifestLine(input, line)) {
    ++line_number;
    if (line.empty()) {
      continue;
    }

    if (dlc && groups.empty() && line.starts_with(kVersionPrefix)) {
      version = static_cast<uint32_t>(
          std::strtoul(line.c_str() + kVersionPrefix.size(), nullptr, 10));
      continue;
    }
    if (dlc && groups.empty() && line.starts_with(kExecutablePrefix)) {
      continue;
    }

    if (line.starts_with(kSourcePrefix)) {
      if (current_group && current_group->targets.empty()) {
        error = "line " + std::to_string(line_number) +
                " starts a new bundle before the prior source has a target";
        return false;
      }

      PackagePath source;
      std::string path_error;
      if (!ParsePackagePath(std::string_view(line).substr(kSourcePrefix.size()), source,
                            path_error)) {
        error = "line " + std::to_string(line_number) + ": " + path_error;
        return false;
      }
      if (!sources.insert(FoldAsciiCase(source.manifest_path)).second) {
        error = "line " + std::to_string(line_number) + " repeats a bundle source";
        return false;
      }

      groups.push_back({std::move(source), {}});
      current_group = &groups.back();
      continue;
    }

    if (line.starts_with(kTargetPrefix)) {
      if (!current_group) {
        error = "line " + std::to_string(line_number) + " declares a target before a source";
        return false;
      }

      PackagePath target;
      std::string path_error;
      if (!ParsePackagePath(std::string_view(line).substr(kTargetPrefix.size()), target,
                            path_error, dlc)) {
        error = "line " + std::to_string(line_number) + ": " + path_error;
        return false;
      }
      const std::string target_key = FoldAsciiCase(target.manifest_path);
      if (std::any_of(current_group->targets.begin(), current_group->targets.end(),
                      [&](const PackagePath& existing) {
                        return FoldAsciiCase(existing.manifest_path) == target_key;
                      })) {
        error = "line " + std::to_string(line_number) + " repeats a target for the current source";
        return false;
      }

      current_group->targets.push_back(std::move(target));
      ++target_count;
      continue;
    }

    error = "line " + std::to_string(line_number) + " contains an unsupported manifest record";
    return false;
  }

  if (!input.eof()) {
    error = "failed while reading package manifest";
    return false;
  }
  if (current_group && current_group->targets.empty()) {
    error = "the final bundle source does not have a target";
    return false;
  }
  if (version != known->version) {
    error = "package manifest declares version " + std::to_string(version) + "; expected " +
            std::to_string(known->version);
    return false;
  }
  if (groups.size() != known->sources || target_count != known->targets) {
    error = "package manifest contains " + std::to_string(groups.size()) + " sources and " +
            std::to_string(target_count) + " targets; expected " +
            std::to_string(known->sources) + " and " + std::to_string(known->targets);
    return false;
  }

  return true;
}

std::filesystem::path HostPackagePath(const PackageRoots& roots, const PackagePath& path) {
  std::filesystem::path result =
      path.dlc ? roots.dlc_root : roots.game_data_root / "dist" / "xenon";
  const std::string_view relative_path = path.relative_path;
  size_t segment_start = 0;
  while (segment_start < relative_path.size()) {
    const size_t separator = relative_path.find('/', segment_start);
    const size_t segment_end =
        separator == std::string_view::npos ? relative_path.size() : separator;
    result /= std::string(relative_path.substr(segment_start, segment_end - segment_start));
    if (separator == std::string_view::npos) {
      break;
    }
    segment_start = separator + 1;
  }
  return result;
}

std::string GuestPackagePath(const PackagePath& path) {
  std::string result = path.dlc ? std::string(kDlcDevice) + "\\" : "game:\\dist\\xenon\\";
  result.append(path.relative_path);
  std::replace(result.begin(), result.end(), '/', '\\');
  return result;
}

bool IsRegularFile(const std::filesystem::path& path, bool& is_regular, std::string& error) {
  std::error_code filesystem_error;
  const bool exists = std::filesystem::exists(path, filesystem_error);
  if (filesystem_error) {
    error = "cannot inspect '" + path.string() + "': " + filesystem_error.message();
    return false;
  }
  if (!exists) {
    is_regular = false;
    return true;
  }

  is_regular = std::filesystem::is_regular_file(path, filesystem_error);
  if (filesystem_error) {
    error = "cannot inspect '" + path.string() + "': " + filesystem_error.message();
    return false;
  }
  if (!is_regular) {
    error = "package path exists but is not a file: " + path.string();
    return false;
  }
  return true;
}

std::string NormalizeLogicalPackagePath(std::string_view value) {
  std::string normalized = FoldAsciiCase(value);
  std::replace(normalized.begin(), normalized.end(), '\\', '/');
  constexpr std::string_view kGamePrefix = "game:";
  constexpr std::string_view kDistributionPrefix = "dist/xenon/";
  if (normalized.starts_with(kGamePrefix)) {
    normalized.erase(0, kGamePrefix.size());
  }
  while (!normalized.empty() && normalized.front() == '/') {
    normalized.erase(normalized.begin());
  }
  if (normalized.starts_with(kDistributionPrefix)) {
    normalized.erase(0, kDistributionPrefix.size());
  }
  return normalized;
}

uint32_t LoadU32BigEndian(std::span<const uint8_t> input, size_t offset) {
  return (uint32_t(input[offset]) << 24) | (uint32_t(input[offset + 1]) << 16) |
         (uint32_t(input[offset + 2]) << 8) | uint32_t(input[offset + 3]);
}

void AppendU32BigEndian(std::vector<uint8_t>& output, uint32_t value) {
  output.push_back(static_cast<uint8_t>(value >> 24));
  output.push_back(static_cast<uint8_t>(value >> 16));
  output.push_back(static_cast<uint8_t>(value >> 8));
  output.push_back(static_cast<uint8_t>(value));
}

void HashBytes(uint64_t& hash, std::span<const uint8_t> bytes) {
  constexpr uint64_t kFnvPrime = 1099511628211ULL;
  for (const uint8_t byte : bytes) {
    hash ^= byte;
    hash *= kFnvPrime;
  }
}

void HashString(uint64_t& hash, std::string_view value) {
  HashBytes(hash, std::span(reinterpret_cast<const uint8_t*>(value.data()), value.size()));
}

void HashU64(uint64_t& hash, uint64_t value) {
  std::array<uint8_t, 8> bytes{};
  for (size_t index = 0; index < bytes.size(); ++index) {
    bytes[index] = static_cast<uint8_t>(value >> (index * 8));
  }
  HashBytes(hash, bytes);
}

bool DescribeEffectiveSource(std::string_view logical_path,
                             const std::filesystem::path& host_path,
                             bool materialized_overlay,
                             EffectivePackageSource& source,
                             std::string& error) {
  std::error_code filesystem_error;
  const uintmax_t file_size =
      std::filesystem::file_size(host_path, filesystem_error);
  if (filesystem_error ||
      file_size > std::numeric_limits<uint64_t>::max()) {
    error = "cannot inspect effective package '" + host_path.string() +
            "': " + (filesystem_error ? filesystem_error.message()
                                      : "file size is unsupported");
    return false;
  }
  const auto write_time =
      std::filesystem::last_write_time(host_path, filesystem_error);
  if (filesystem_error) {
    error = "cannot inspect effective package time '" + host_path.string() +
            "': " + filesystem_error.message();
    return false;
  }

  source = {};
  source.logical_path = NormalizeLogicalPackagePath(logical_path);
  source.host_path = host_path;
  source.file_size = static_cast<uint64_t>(file_size);
  source.last_write_time =
      static_cast<int64_t>(write_time.time_since_epoch().count());
  source.materialized_overlay = materialized_overlay;

  uint64_t revision = 14695981039346656037ULL;
  HashString(revision, "bfbc2-effective-package-v1");
  HashString(revision, source.logical_path);
  HashU64(revision, source.file_size);
  HashU64(revision, static_cast<uint64_t>(source.last_write_time));
  HashU64(revision, materialized_overlay ? 1 : 0);
  source.revision = revision;
  return true;
}

bool BuildOverlayPlan(const PackageRoots& roots, const BundleGroup& group,
                      PackageOverlay& overlay, std::string& error) {
  if (group.targets.size() < 2) {
    error = "package overlay '" + group.source.manifest_path + "' has fewer than two targets";
    return false;
  }

  overlay = {};
  std::vector<FbrbEntry> merged_entries;
  std::unordered_map<std::string, size_t> merged_entry_indices;
  // The kit portraits in ondemand_awards are read directly from the file.
  // Preserve the retail layout (raw data, 4 KiB-aligned header and entries).
  // The last portrait/resource can end partway through a page, so each DLC
  // needs its own padding. Keep the streamed audio and level layouts separate.
  constexpr uint32_t page = 4096;
  bool direct = true;
  overlay.archives.reserve(group.targets.size());
  for (auto target = group.targets.rbegin(); target != group.targets.rend(); ++target) {
    auto& archive = overlay.archives.emplace_back();
    if (!ReadFbrbArchiveIndex(HostPackagePath(roots, *target), archive, error)) {
      return false;
    }
    direct = direct && !archive.payload_compressed && archive.stored_payload_offset % page == 0 &&
             !archive.entries.empty() &&
             std::all_of(archive.entries.begin(), archive.entries.end(), [](const FbrbEntry& entry) {
               return !entry.active || (entry.resource_type == "XenonTexture" && entry.payload_offset % page == 0);
             });
  }
  uint64_t payload_base = 0;
  for (const auto& archive : overlay.archives) {
    if (direct && archive.stored_payload_size < archive.uncompressed_payload_size) {
      error = "truncated on-demand texture payload: " + archive.path.string();
      return false;
    }
    const uint32_t padding = direct ? uint32_t((page - payload_base % page) % page) : 0;
    overlay.padding_before.push_back(padding);
    payload_base += padding;
    const uint64_t span = direct ? archive.stored_payload_size : archive.uncompressed_payload_size;
    if (span > std::numeric_limits<uint32_t>::max() || payload_base + span > std::numeric_limits<uint32_t>::max()) {
      error = "package overlay payload exceeds 4 GiB: " + group.source.manifest_path;
      return false;
    }

    for (FbrbEntry entry : archive.entries) {
      const std::string key = FoldAsciiCase(entry.path);
      const auto existing = merged_entry_indices.find(key);
      if (!entry.active) {
        if (existing != merged_entry_indices.end()) {
          merged_entries[existing->second].active = 0;
          merged_entry_indices.erase(existing);
        }
        continue;
      }
      entry.payload_base = static_cast<uint32_t>(payload_base);
      if (existing != merged_entry_indices.end()) {
        merged_entries[existing->second] = std::move(entry);
      } else {
        merged_entry_indices.emplace(key, merged_entries.size());
        merged_entries.push_back(std::move(entry));
      }
    }

    payload_base += span;
  }

  std::vector<uint8_t> string_table;
  std::unordered_map<std::string, uint32_t> string_offsets;
  auto add_string = [&](const std::string& value, uint32_t& offset) {
    const auto existing = string_offsets.find(value);
    if (existing != string_offsets.end()) {
      offset = existing->second;
      return true;
    }
    if (string_table.size() + value.size() + 1 > std::numeric_limits<uint32_t>::max()) {
      return false;
    }
    offset = static_cast<uint32_t>(string_table.size());
    string_table.insert(string_table.end(), value.begin(), value.end());
    string_table.push_back(0);
    string_offsets.emplace(value, offset);
    return true;
  };

  struct EncodedEntry {
    uint32_t path_offset;
    uint32_t active;
    uint32_t payload_offset;
    uint32_t payload_size;
    uint32_t alternate_size;
    uint32_t resource_type_offset;
  };
  std::vector<EncodedEntry> encoded_entries;
  encoded_entries.reserve(merged_entry_indices.size());
  for (const FbrbEntry& entry : merged_entries) {
    if (!entry.active) {
      continue;
    }
    EncodedEntry encoded{};
    if (!add_string(entry.path, encoded.path_offset) ||
        !add_string(entry.resource_type, encoded.resource_type_offset)) {
      error = "package overlay string table exceeds 4 GiB: " + group.source.manifest_path;
      return false;
    }
    if (uint64_t(entry.payload_base) + entry.payload_offset >
        std::numeric_limits<uint32_t>::max()) {
      error = "package overlay entry offset exceeds 4 GiB: " + group.source.manifest_path;
      return false;
    }
    encoded.active = entry.active;
    encoded.payload_offset = entry.payload_base + entry.payload_offset;
    encoded.payload_size = entry.payload_size;
    encoded.alternate_size = entry.alternate_size;
    encoded_entries.push_back(encoded);
  }

  if (encoded_entries.size() > std::numeric_limits<uint32_t>::max()) {
    error = "package overlay has too many entries: " + group.source.manifest_path;
    return false;
  }

  std::vector<uint8_t> metadata;
  const uint64_t metadata_size = 8 + string_table.size() + 4 + encoded_entries.size() * 24 + 5;
  if (metadata_size > kMaximumMetadataSize) {
    error = "package overlay metadata exceeds the supported size: " + group.source.manifest_path;
    return false;
  }
  metadata.reserve(static_cast<size_t>(metadata_size));
  AppendU32BigEndian(metadata, kFbrbVersion);
  AppendU32BigEndian(metadata, static_cast<uint32_t>(string_table.size()));
  metadata.insert(metadata.end(), string_table.begin(), string_table.end());
  AppendU32BigEndian(metadata, static_cast<uint32_t>(encoded_entries.size()));
  for (const EncodedEntry& entry : encoded_entries) {
    AppendU32BigEndian(metadata, entry.path_offset);
    AppendU32BigEndian(metadata, entry.active);
    AppendU32BigEndian(metadata, entry.payload_offset);
    AppendU32BigEndian(metadata, entry.payload_size);
    AppendU32BigEndian(metadata, entry.alternate_size);
    AppendU32BigEndian(metadata, entry.resource_type_offset);
  }
  metadata.push_back(direct ? 0 : 1);
  AppendU32BigEndian(metadata, static_cast<uint32_t>(payload_base));

  std::string gzip_error;
  if (!CompressGzip(metadata, overlay.compressed_metadata, gzip_error)) {
    error = "cannot compress package overlay metadata for '" + group.source.manifest_path +
            "': " + gzip_error;
    return false;
  }

  if (direct) {
    auto& header = overlay.compressed_metadata;
    header.resize(header.size() + (page - (8 + header.size()) % page) % page, 0);
    REXLOG_INFO("[BC2 packages] {}: {} raw texture entries, aligned payload at {:#x}",
                group.source.relative_path, encoded_entries.size(), 8 + header.size());
  }
  uint64_t fingerprint = 14695981039346656037ULL;
  HashString(fingerprint, "bfbc2-package-overlay-v1");
  HashString(fingerprint, FoldAsciiCase(group.source.relative_path));
  HashBytes(fingerprint, overlay.compressed_metadata);
  for (const FbrbArchive& archive : overlay.archives) {
    HashString(fingerprint, FoldAsciiCase(archive.path.generic_string()));
    HashU64(fingerprint, archive.file_size);
    HashU64(fingerprint, static_cast<uint64_t>(archive.last_write_time));
  }
  std::ostringstream filename;
  filename << "overlay-" << std::hex << std::setw(16) << std::setfill('0') << fingerprint
           << ".fbrb";
  overlay.cache_filename = filename.str();
  return true;
}

bool CacheMatches(const std::filesystem::path& path, const PackageOverlay& overlay, bool& matches,
                  std::string& error) {
  matches = false;
  bool is_regular = false;
  if (!IsRegularFile(path, is_regular, error) || !is_regular) {
    return error.empty();
  }

  uint64_t expected_size = 8 + overlay.compressed_metadata.size();
  for (uint32_t padding : overlay.padding_before) expected_size += padding;
  for (const FbrbArchive& archive : overlay.archives) {
    if (archive.stored_payload_size > std::numeric_limits<uint64_t>::max() - expected_size) {
      error = "package overlay cache size overflows";
      return false;
    }
    expected_size += archive.stored_payload_size;
  }

  std::error_code filesystem_error;
  const uintmax_t actual_size = std::filesystem::file_size(path, filesystem_error);
  if (filesystem_error) {
    error = "cannot inspect package overlay cache '" + path.string() +
            "': " + filesystem_error.message();
    return false;
  }
  if (actual_size != expected_size) {
    return true;
  }

  std::ifstream input(path, std::ios::binary);
  if (!input) {
    error = "cannot open package overlay cache: " + path.string();
    return false;
  }
  std::vector<uint8_t> prefix(8 + overlay.compressed_metadata.size());
  input.read(reinterpret_cast<char*>(prefix.data()), prefix.size());
  if (!input || std::string_view(reinterpret_cast<const char*>(prefix.data()), 4) != "FbRB" ||
      LoadU32BigEndian(prefix, 4) != overlay.compressed_metadata.size() ||
      !std::equal(overlay.compressed_metadata.begin(), overlay.compressed_metadata.end(),
                  prefix.begin() + 8)) {
    return true;
  }

  matches = true;
  return true;
}

bool CopyStoredPayload(std::ofstream& output, const FbrbArchive& archive, std::string& error) {
  std::ifstream input(archive.path, std::ios::binary);
  if (!input) {
    error = "cannot reopen FbRB archive: " + archive.path.string();
    return false;
  }
  if (archive.stored_payload_offset >
      static_cast<uint64_t>(std::numeric_limits<std::streamoff>::max())) {
    error = "FbRB payload offset exceeds host stream limits: " + archive.path.string();
    return false;
  }
  input.seekg(static_cast<std::streamoff>(archive.stored_payload_offset));
  if (!input) {
    error = "cannot seek to FbRB payload: " + archive.path.string();
    return false;
  }

  std::vector<char> buffer(1024 * 1024);
  uint64_t remaining = archive.stored_payload_size;
  while (remaining != 0) {
    const size_t chunk = static_cast<size_t>(std::min<uint64_t>(remaining, buffer.size()));
    input.read(buffer.data(), chunk);
    if (input.gcount() != static_cast<std::streamsize>(chunk)) {
      error = "FbRB payload is truncated while copying: " + archive.path.string();
      return false;
    }
    output.write(buffer.data(), chunk);
    if (!output) {
      error = "cannot write package overlay payload";
      return false;
    }
    remaining -= chunk;
  }
  return true;
}

bool MaterializeOverlay(const std::filesystem::path& cache_directory, const PackageOverlay& overlay,
                        std::string& error) {
  std::error_code filesystem_error;
  std::filesystem::create_directories(cache_directory, filesystem_error);
  if (filesystem_error) {
    error = "cannot create package overlay cache '" + cache_directory.string() +
            "': " + filesystem_error.message();
    return false;
  }

  const std::filesystem::path output_path = cache_directory / overlay.cache_filename;
  bool cache_matches = false;
  if (!CacheMatches(output_path, overlay, cache_matches, error)) {
    return false;
  }
  if (cache_matches) {
    return true;
  }

  const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
  const std::filesystem::path temporary_path =
      output_path.string() + ".tmp-" + std::to_string(nonce);
  std::ofstream output(temporary_path, std::ios::binary | std::ios::trunc);
  if (!output) {
    error = "cannot create package overlay cache: " + temporary_path.string();
    return false;
  }

  const std::array<uint8_t, 4> magic = {'F', 'b', 'R', 'B'};
  output.write(reinterpret_cast<const char*>(magic.data()), magic.size());
  std::array<uint8_t, 4> metadata_size = {
      static_cast<uint8_t>(overlay.compressed_metadata.size() >> 24),
      static_cast<uint8_t>(overlay.compressed_metadata.size() >> 16),
      static_cast<uint8_t>(overlay.compressed_metadata.size() >> 8),
      static_cast<uint8_t>(overlay.compressed_metadata.size())};
  output.write(reinterpret_cast<const char*>(metadata_size.data()), metadata_size.size());
  output.write(reinterpret_cast<const char*>(overlay.compressed_metadata.data()),
               overlay.compressed_metadata.size());
  if (!output) {
    error = "cannot write package overlay metadata";
  }
  static constexpr std::array<char, 4096> zeros{};
  for (size_t i = 0; i < overlay.archives.size(); ++i) {
    if (overlay.padding_before[i]) output.write(zeros.data(), overlay.padding_before[i]);
    if (!error.empty() || !CopyStoredPayload(output, overlay.archives[i], error)) {
      break;
    }
  }
  output.close();
  if (!error.empty() || !output) {
    std::error_code cleanup_error;
    std::filesystem::remove(temporary_path, cleanup_error);
    if (error.empty()) {
      error = "cannot finalize package overlay cache: " + temporary_path.string();
    }
    return false;
  }

  std::filesystem::rename(temporary_path, output_path, filesystem_error);
  if (!filesystem_error) {
    return true;
  }

  if (!CacheMatches(output_path, overlay, cache_matches, error)) {
    std::error_code cleanup_error;
    std::filesystem::remove(temporary_path, cleanup_error);
    return false;
  }
  if (cache_matches) {
    filesystem_error.clear();
    std::filesystem::remove(temporary_path, filesystem_error);
    if (filesystem_error) {
      error = "cannot remove redundant temporary package overlay '" + temporary_path.string() +
              "': " + filesystem_error.message();
      return false;
    }
    return true;
  }

  std::filesystem::remove(output_path, filesystem_error);
  if (filesystem_error) {
    std::error_code cleanup_error;
    std::filesystem::remove(temporary_path, cleanup_error);
    error = "cannot replace package overlay cache '" + output_path.string() +
            "': " + filesystem_error.message();
    return false;
  }
  std::filesystem::rename(temporary_path, output_path, filesystem_error);
  if (filesystem_error) {
    std::error_code cleanup_error;
    std::filesystem::remove(temporary_path, cleanup_error);
    error = "cannot install package overlay cache '" + output_path.string() +
            "': " + filesystem_error.message();
    return false;
  }
  return true;
}

std::string DlcVoiceOverArchive() {
  // Xbox 360 XC_LANGUAGE identifiers for the languages the packages ship voice-over for.
  std::string_view language = "en";
  switch (REXCVAR_GET(user_language)) {
    case 3: language = "de"; break;
    case 4: language = "fr"; break;
    case 5: language = "es"; break;
    case 6: language = "it"; break;
    case 11: language = "pl"; break;
    case 12: language = "ru"; break;
    default: break;
  }
  return "streaming_vo_" + std::string(language) + "-00.fbrb";
}

// Disc archives that a DLC package extends outside level directories (menus, weapons, sounds and
// the user's voice-over) are merged at startup. Levels follow --package_overlay_level.
bool IsDlcGlobalDelta(const BundleGroup& group, const std::string& voice_over_archive) {
  if (group.targets.size() < 2 || !group.targets.front().dlc) {
    return false;
  }
  const std::string source_key = FoldAsciiCase(group.source.relative_path);
  if (source_key.starts_with("levels/")) {
    return false;
  }
  if (source_key.starts_with("streaming_vo_")) {
    return source_key == voice_over_archive;
  }
  return true;
}

bool PlanAliases(const PackageRoots& roots, const std::vector<BundleGroup>& groups, bool dlc,
                 std::vector<PackageAlias>& aliases,
                 std::vector<EffectivePackageSource>& effective_sources,
                 const std::filesystem::path& cache_directory,
                 size_t& physical_source_count, size_t& overlay_count,
                 size_t& partial_source_count, std::string& error) {
  physical_source_count = 0;
  overlay_count = 0;
  partial_source_count = 0;

  std::string selected_level = REXCVAR_GET(package_overlay_level);
  std::replace(selected_level.begin(), selected_level.end(), '\\', '/');
  while (!selected_level.empty() && selected_level.back() == '/') {
    selected_level.pop_back();
  }
  PackagePath selected_level_path;
  if (selected_level.empty() ||
      !ParsePackagePath("game:" + selected_level, selected_level_path, error)) {
    error = "invalid --package_overlay_level: " + error;
    return false;
  }
  const std::string overlay_prefix = FoldAsciiCase(selected_level_path.relative_path) + "/";
  const std::string voice_over_archive = DlcVoiceOverArchive();

  for (const BundleGroup& group : groups) {
    bool source_exists = false;
    if (!IsRegularFile(HostPackagePath(roots, group.source), source_exists, error)) {
      return false;
    }

    for (const PackagePath& target : group.targets) {
      bool target_exists = false;
      const std::filesystem::path target_path = HostPackagePath(roots, target);
      if (!IsRegularFile(target_path, target_exists, error)) {
        return false;
      }
      if (!target_exists) {
        error = "package target is missing: " + target_path.string();
        return false;
      }
    }

    const std::string source_key = FoldAsciiCase(group.source.relative_path);
    const bool merge =
        group.targets.size() > 1 &&
        (source_key.starts_with(overlay_prefix) ||
         (dlc && IsDlcGlobalDelta(group, voice_over_archive)));
    if (merge && (source_exists || dlc)) {
      PackageOverlay overlay;
      if (!BuildOverlayPlan(roots, group, overlay, error) ||
          !MaterializeOverlay(cache_directory, overlay, error)) {
        return false;
      }
      EffectivePackageSource effective_source;
      if (!DescribeEffectiveSource(
              group.source.relative_path,
              cache_directory / overlay.cache_filename, true,
              effective_source, error)) {
        return false;
      }
      effective_sources.push_back(std::move(effective_source));
      aliases.push_back({GuestPackagePath(group.source),
                         std::string(kPackageCacheDevice) + "\\" + overlay.cache_filename});
      ++overlay_count;
      continue;
    }

    // A disc file replaced outright by a single package file must be redirected to the package.
    const bool replaced_by_package = group.targets.size() == 1 && group.targets.front().dlc;
    if (source_exists && !replaced_by_package) {
      EffectivePackageSource effective_source;
      if (!DescribeEffectiveSource(
              group.source.relative_path, HostPackagePath(roots, group.source),
              false, effective_source, error)) {
        return false;
      }
      effective_sources.push_back(std::move(effective_source));
      ++physical_source_count;
      continue;
    }
    if (group.targets.size() != 1) {
      if (!dlc) {
        error = "absent package source '" + group.source.manifest_path + "' has " +
                std::to_string(group.targets.size()) +
                " physical targets and cannot be represented by a file alias";
        return false;
      }
      // Unselected DLC levels expose their own delta so the guest can enumerate them; selecting
      // one with --package_overlay_level merges it with its common archives.
      ++partial_source_count;
    }

    const PackagePath& target = group.targets.front();
    EffectivePackageSource effective_source;
    if (!DescribeEffectiveSource(
            group.source.relative_path, HostPackagePath(roots, target), false,
            effective_source, error)) {
      return false;
    }
    effective_sources.push_back(std::move(effective_source));
    aliases.push_back({GuestPackagePath(group.source), GuestPackagePath(target)});
  }
  return true;
}

bool ReadDlcManifestVersion(const std::filesystem::path& manifest_path, uint32_t& version) {
  std::ifstream input(manifest_path, std::ios::binary);
  if (!input) {
    return false;
  }
  version = 0;
  bool executable = false;
  std::string line;
  for (int line_index = 0; line_index < 8 && ReadManifestLine(input, line); ++line_index) {
    if (line.starts_with(kVersionPrefix)) {
      version = static_cast<uint32_t>(
          std::strtoul(line.c_str() + kVersionPrefix.size(), nullptr, 10));
    } else if (line.starts_with(kExecutablePrefix)) {
      executable = true;
    } else if (line.starts_with(kSourcePrefix)) {
      break;
    }
  }
  // License-only packages carry a manifest without a version or executable.
  return executable && version != 0;
}

// The entry point in an XEX2 file's headers, 0 for none.
uint32_t ReadXexEntryPoint(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  unsigned char header[0x400] = {};
  if (!input.read(reinterpret_cast<char*>(header), sizeof(header))) return 0;
  auto word = [&header](size_t at) {
    return uint32_t(header[at]) << 24 | uint32_t(header[at + 1]) << 16 | uint32_t(header[at + 2]) << 8 |
           header[at + 3];
  };
  if (std::memcmp(header, "XEX2", 4) != 0) return 0;
  const uint32_t count = word(0x14);
  for (uint32_t i = 0; i < count && 0x18 + i * 8 + 8 <= sizeof(header); ++i) {
    if (word(0x18 + i * 8) == 0x00010100) return word(0x18 + i * 8 + 4);
  }
  return 0;
}

// The folder of an installed Title Update 6 that holds its multiplayer program.
bool FindTitleUpdateProgram(const std::filesystem::path& user_data_root, std::filesystem::path& folder) {
  std::error_code filesystem_error;
  std::filesystem::directory_iterator entries(user_data_root / kTitleUpdateContentPath, filesystem_error);
  if (filesystem_error) return false;
  for (const auto& entry : entries) {
    if (!entry.is_directory(filesystem_error)) continue;
    if (ReadXexEntryPoint(entry.path() / kTitleUpdateProgram) == kTitleUpdateEntryPoint) {
      folder = entry.path();
      return true;
    }
  }
  return false;
}

// Default.xex mounts every installed package and runs the executable of the one whose manifest has
// the highest version; that manifest then describes all game data.
bool FindNewestDlcPackage(const std::filesystem::path& user_data_root,
                          std::filesystem::path& package_root, uint32_t& package_version) {
  package_version = 0;
  std::error_code filesystem_error;
  const std::filesystem::path content_directory = user_data_root / kDlcContentPath;
  std::filesystem::directory_iterator entries(content_directory, filesystem_error);
  if (filesystem_error) {
    return false;
  }
  for (const auto& entry : entries) {
    if (!entry.is_directory(filesystem_error)) {
      continue;
    }
    uint32_t version = 0;
    if (ReadDlcManifestVersion(entry.path() / "package.mft", version) &&
        version > package_version) {
      package_version = version;
      package_root = entry.path();
    }
  }
  return package_version != 0;
}

}  // namespace

const EffectivePackageSource *
EffectivePackageView::Find(std::string_view logical_path) const {
  const std::string key = NormalizeLogicalPackagePath(logical_path);
  const auto source = std::find_if(
      sources.begin(), sources.end(), [&](const EffectivePackageSource& value) {
        return value.logical_path == key;
      });
  return source == sources.end() ? nullptr : &*source;
}

bool RegisterPackageManifestAliases(rex::filesystem::IFileSystem& file_system,
                                    const std::filesystem::path& game_root,
                                    const std::filesystem::path& user_root,
                                    const std::filesystem::path& cache_root,
                                    const std::function<bool(std::string_view)>& has_module,
                                    EffectivePackageView *effective_view) {
  PackageRoots roots{game_root, {}};
  std::filesystem::path manifest_path = roots.game_data_root / "package.mft";
  bool dlc = false;
  uint32_t dlc_version = 0;
  bool title_update = false;
  std::filesystem::path title_update_root;
  // Default.xex runs the executable of any installed package, so its data must be used too.
  if (FindNewestDlcPackage(user_root, roots.dlc_root, dlc_version)) {
    dlc = true;
    manifest_path = roots.dlc_root / "package.mft";
    const auto known = std::find_if(
        kKnownManifests.begin(), kKnownManifests.end(),
        [&](const KnownManifest& value) { return value.version == dlc_version; });
    if (known == kKnownManifests.end()) {
      REXLOG_ERROR("Unsupported BFBC2 downloadable content package version {} at '{}'",
                   dlc_version, roots.dlc_root.string());
      return false;
    }
    char variant[32];
    std::snprintf(variant, sizeof(variant), "game.xex#%08x", known->entry_point);
    // With Title Update 6 the game runs its program instead, if this build translated it.
    if (dlc_version == kTitleUpdateDlcVersion &&
        FindTitleUpdateProgram(user_root, title_update_root)) {
      char updated[32];
      std::snprintf(updated, sizeof(updated), "game.xex#%08x", kTitleUpdateEntryPoint);
      if (has_module && has_module(updated)) {
        std::memcpy(variant, updated, sizeof(variant));
        title_update = true;
      } else {
        REXLOG_WARN("Title Update 6 is installed at '{}', but this build translated Update "
                    "3's own game.xex: running that one. Build DLC support again to use the update.",
                    title_update_root.string());
      }
    }
    if (!has_module || !has_module(variant)) {
      REXLOG_ERROR(
          "Downloadable content package version {} at '{}' runs its own game.xex, but this "
          "build has no recompiled '{}'. Build DLC support in the launcher, or disable the "
          "package.",
          dlc_version, roots.dlc_root.string(), variant);
      return false;
    }
    REXLOG_INFO("Using BFBC2 downloadable content package version {} at '{}' ({})", dlc_version,
                roots.dlc_root.string(), variant);
  }

  std::vector<BundleGroup> groups;
  std::string error;
  if (!ParseManifest(manifest_path, dlc, groups, error)) {
    REXLOG_ERROR("Cannot use BFBC2 package manifest '{}': {}", manifest_path.string(), error);
    return false;
  }

  std::vector<PackageAlias> aliases;
  std::vector<EffectivePackageSource> effective_sources;
  effective_sources.reserve(groups.size());
  size_t physical_source_count = 0;
  size_t overlay_count = 0;
  size_t partial_source_count = 0;
  const std::filesystem::path cache_directory = cache_root / kPackageCacheDirectory;
  if (!PlanAliases(roots, groups, dlc, aliases, effective_sources, cache_directory,
                   physical_source_count, overlay_count, partial_source_count, error)) {
    REXLOG_ERROR("Cannot use BFBC2 package manifest '{}': {}", manifest_path.string(), error);
    return false;
  }

  auto mount_host = [&](std::string_view path, const std::filesystem::path& source) {
    rex::filesystem::MountEntry entry;
    entry.path = path;
    entry.source = source;
    entry.type = rex::filesystem::ProviderType::kHostDirectory;
    auto result = file_system.Mount(entry);
    if (!result) REXLOG_ERROR("Cannot mount '{}': {}", source.string(), result.error().GetDescription());
    return result.has_value();
  };
  if (overlay_count != 0 && !mount_host(kPackageCacheDevice, cache_directory)) return false;
  if (dlc && !mount_host(kDlcDevice, roots.dlc_root)) return false;
  if (title_update) {
    if (!mount_host(kTitleUpdateDevice, title_update_root)) return false;
    // Default.xex loads the package's program from its content drive, DLC%08X:. Links win over the
    // drive, longest first, so only that one file comes from the update.
    const std::string program = std::string(kTitleUpdateDevice) + "\\" + std::string(kTitleUpdateProgram);
    for (uint32_t drive = 0; drive < 16; ++drive) {
      char link[32];
      std::snprintf(link, sizeof(link), "DLC%08X:\\game.xex", drive);
      auto result = file_system.Link(link, program);
      if (!result) {
        REXLOG_ERROR("Cannot send '{}' to Title Update 6: {}", link, result.error().GetDescription());
        return false;
      }
    }
    REXLOG_INFO("Title Update 6: the multiplayer program is '{}' (game_03.xex, version 0.0.6.7)",
                (title_update_root / kTitleUpdateProgram).string());
  }
  for (const PackageAlias& alias : aliases) {
    auto result = file_system.Link(alias.source, alias.target);
    if (!result) {
      REXLOG_ERROR("Cannot register BFBC2 package alias '{}' -> '{}': {}", alias.source, alias.target, result.error().GetDescription());
      return false;
    }
  }

  if (effective_sources.size() != groups.size()) {
    REXLOG_ERROR(
        "BFBC2 effective package view contains {} sources; expected {}",
        effective_sources.size(), groups.size());
    return false;
  }
  uint64_t effective_revision = 14695981039346656037ULL;
  HashString(effective_revision, "bfbc2-effective-package-view-v1");
  for (const EffectivePackageSource& source : effective_sources) {
    HashString(effective_revision, source.logical_path);
    HashU64(effective_revision, source.revision);
  }
  if (effective_view) {
    for (size_t i = 0; i < groups.size(); ++i) {
      if (!FoldAsciiCase(groups[i].source.relative_path).ends_with("/level-00.fbrb")) continue;
      for (const PackagePath& target : groups[i].targets) {
        effective_sources[i].level_targets.push_back(HostPackagePath(roots, target));
      }
    }
    effective_view->revision = effective_revision;
    effective_view->sources = std::move(effective_sources);
    effective_view->dlc_version = dlc_version;
    effective_view->title_update = title_update;
    effective_view->manifest_path = manifest_path;
    effective_view->manifest_dlc = dlc;
  }

  REXLOG_INFO(
      "Registered {} BFBC2 package aliases from {} sources "
      "({} cached overlays for '{}', {} sources already physical, {} unmerged DLC levels)",
      aliases.size(), groups.size(), overlay_count, REXCVAR_GET(package_overlay_level),
      physical_source_count, partial_source_count);
  return true;
}

}  // namespace bfbc2
