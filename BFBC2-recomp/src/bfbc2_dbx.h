// bfbc2_recomp - ReXGlue Recompiled Project

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace bfbc2 {

struct DbxParseLimits {
  uint32_t maximum_strings = 1024 * 1024;
  uint32_t maximum_nodes = 1024 * 1024;
  uint32_t maximum_attributes = 4 * 1024 * 1024;
  uint32_t maximum_depth = 256;
  size_t maximum_numeric_bytes = 64 * 1024 * 1024;
  bool require_advertised_payload_offset = false;
  bool require_empty_string_zero = false;
};

struct DbxAttribute {
  uint32_t name_index = 0;
  uint32_t value_index = 0;
};

struct DbxContainerValue {
  uint8_t marker = 0;
  std::vector<uint32_t> children;
};

struct DbxTextValue {
  uint32_t string_index = 0;
};

struct DbxNumericArrayValue {
  uint64_t count = 0;
  uint64_t element_width = 0;
  std::vector<uint8_t> bytes;
};

struct DbxByteValue {
  uint8_t marker = 0;
  uint8_t value = 0;
};

using DbxValue =
    std::variant<DbxContainerValue, DbxTextValue, DbxNumericArrayValue,
                 DbxByteValue>;

struct DbxNode {
  size_t source_offset = 0;
  uint32_t tag_index = 0;
  uint8_t descriptor = 0;
  std::vector<DbxAttribute> attributes;
  DbxValue value;
};

struct DbxDocument {
  uint32_t advertised_payload_offset = 0;
  uint32_t opaque_header_word = 0;
  uint32_t string_area_size = 0;
  std::vector<std::string> strings;
  std::vector<DbxNode> nodes;
  std::vector<uint32_t> roots;

  std::string_view String(uint32_t index) const;
  const DbxAttribute *FindAttribute(const DbxNode &node,
                                    std::string_view name) const;
};

bool ParseDbx(std::span<const uint8_t> input, DbxDocument &document,
              std::string &error,
              const DbxParseLimits &limits = DbxParseLimits{});
bool WriteDbx(const DbxDocument &document, std::vector<uint8_t> &output,
              std::string &error);

} // namespace bfbc2
