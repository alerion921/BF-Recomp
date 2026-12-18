// bfbc2_recomp - ReXGlue Recompiled Project

#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace bfbc2 {

inline constexpr uint32_t kFbrbVersion = 2;
inline constexpr uint32_t kFbrbActiveEntry = 0x00010000;

struct FbrbEntry {
  std::string path;
  uint32_t active = 0;
  uint32_t payload_offset = 0;
  uint32_t payload_size = 0;
  uint32_t alternate_size = 0;
  std::string resource_type;
  uint32_t payload_base = 0;
};

struct FbrbArchive {
  std::filesystem::path path;
  std::vector<FbrbEntry> entries;
  bool payload_compressed = true;
  uint32_t uncompressed_payload_size = 0;
  uint64_t stored_payload_offset = 0;
  uint64_t stored_payload_size = 0;
  uint64_t file_size = 0;
  int64_t last_write_time = 0;
};

bool ReadFbrbArchiveIndex(const std::filesystem::path &path, FbrbArchive &archive,
                          std::string &error);
bool ReadFbrbPayload(const FbrbArchive &archive, size_t maximum_output_size,
                     std::vector<uint8_t> &payload, std::string &error);

} // namespace bfbc2
