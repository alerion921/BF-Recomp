// bfbc2_recomp - ReXGlue Recompiled Project

#include "bfbc2_dbx.h"

#include <algorithm>
#include <iomanip>
#include <limits>
#include <sstream>
#include <utility>

namespace bfbc2 {
namespace {

constexpr std::string_view kBinaryMagic = "{binary}";
constexpr size_t kHeaderSize = 24;

uint32_t LoadU32BigEndian(std::span<const uint8_t> input, size_t offset) {
  return (uint32_t(input[offset]) << 24) |
         (uint32_t(input[offset + 1]) << 16) |
         (uint32_t(input[offset + 2]) << 8) | uint32_t(input[offset + 3]);
}

class Parser {
public:
  Parser(std::span<const uint8_t> input, const DbxParseLimits &limits,
         DbxDocument &document, std::string &error)
      : input_(input), limits_(limits), document_(document), error_(error) {}

  bool Parse() {
    if (!ParseHeaderAndStrings()) {
      return false;
    }

    cursor_ = payload_offset_;
    while (cursor_ < input_.size()) {
      uint32_t root = 0;
      bool closed = false;
      if (!ParseNode(0, root, closed)) {
        return false;
      }
      if (closed) {
        return Fail("unexpected-close", cursor_,
                    "top-level closing tag has no open container");
      }
      document_.roots.push_back(root);
    }
    if (document_.roots.empty()) {
      return Fail("missing-root", payload_offset_,
                  "token payload contains no root element");
    }
    return true;
  }

private:
  bool ParseHeaderAndStrings() {
    if (input_.size() < kHeaderSize) {
      return Fail("truncated-header", input_.size(),
                  "binary DBX header requires 24 bytes");
    }
    if (!std::equal(kBinaryMagic.begin(), kBinaryMagic.end(), input_.begin())) {
      return Fail("invalid-magic", 0, "expected {binary}");
    }

    document_.advertised_payload_offset = LoadU32BigEndian(input_, 8);
    document_.opaque_header_word = LoadU32BigEndian(input_, 12);
    document_.string_area_size = LoadU32BigEndian(input_, 16);
    const uint32_t string_count = LoadU32BigEndian(input_, 20);
    if (string_count > limits_.maximum_strings) {
      return Fail("limit", 20, "string count exceeds configured maximum");
    }

    const uint64_t offset_table_size = uint64_t(string_count) * 4;
    if (offset_table_size > document_.string_area_size) {
      return Fail("invalid-string-area", 16,
                  "offset table is larger than the string area");
    }
    const uint64_t payload_offset =
        uint64_t(kHeaderSize) + document_.string_area_size;
    if (payload_offset > input_.size()) {
      return Fail("truncated-string-area", 16,
                  "string area extends beyond the input");
    }
    if (limits_.require_advertised_payload_offset &&
        document_.advertised_payload_offset != payload_offset) {
      return Fail("payload-offset", 8,
                  "advertised payload offset does not match the string area");
    }
    payload_offset_ = static_cast<size_t>(payload_offset);

    const size_t string_blob_offset =
        kHeaderSize + static_cast<size_t>(offset_table_size);
    const size_t string_blob_size =
        document_.string_area_size - static_cast<size_t>(offset_table_size);
    const std::span<const uint8_t> string_blob(
        input_.data() + string_blob_offset, string_blob_size);

    document_.strings.reserve(string_count);
    for (uint32_t index = 0; index < string_count; ++index) {
      const uint32_t offset =
          LoadU32BigEndian(input_, kHeaderSize + size_t(index) * 4);
      if (offset >= string_blob.size()) {
        return Fail("string-offset", kHeaderSize + size_t(index) * 4,
                    "string offset is outside the string blob");
      }
      const auto terminator =
          std::find(string_blob.begin() + offset, string_blob.end(), uint8_t{0});
      if (terminator == string_blob.end()) {
        return Fail("unterminated-string", string_blob_offset + offset,
                    "string has no terminator inside the string blob");
      }
      document_.strings.emplace_back(
          reinterpret_cast<const char *>(string_blob.data() + offset),
          static_cast<size_t>(terminator - string_blob.begin() - offset));
    }

    if (limits_.require_empty_string_zero &&
        (document_.strings.empty() || !document_.strings.front().empty())) {
      return Fail("string-zero", kHeaderSize,
                  "string index zero is not empty");
    }
    return true;
  }

  bool ParseNode(uint32_t depth, uint32_t &node_index, bool &closed) {
    const size_t source_offset = cursor_;
    uint64_t tag_index = 0;
    if (!ReadUleb128(tag_index, "tag-index")) {
      return false;
    }
    if (tag_index == 0) {
      closed = true;
      return true;
    }
    closed = false;
    if (tag_index >= document_.strings.size()) {
      return Fail("string-index", source_offset,
                  "tag index is outside the string table");
    }
    if (document_.nodes.size() >= limits_.maximum_nodes) {
      return Fail("limit", source_offset,
                  "node count exceeds configured maximum");
    }
    if (cursor_ >= input_.size()) {
      return Fail("truncated-descriptor", cursor_,
                  "element descriptor is missing");
    }

    DbxNode node;
    node.source_offset = source_offset;
    node.tag_index = static_cast<uint32_t>(tag_index);
    node.descriptor = input_[cursor_++];
    const uint8_t kind = node.descriptor >> 4;
    const uint8_t attribute_count = node.descriptor & 0xF;

    if (attribute_count >
        limits_.maximum_attributes - total_attributes_) {
      return Fail("limit", source_offset,
                  "attribute count exceeds configured maximum");
    }
    total_attributes_ += attribute_count;
    node.attributes.reserve(attribute_count);
    for (uint8_t index = 0; index < attribute_count; ++index) {
      uint64_t name_index = 0;
      uint64_t value_index = 0;
      if (!ReadUleb128(name_index, "attribute-name") ||
          !ReadUleb128(value_index, "attribute-value")) {
        return false;
      }
      if (name_index >= document_.strings.size() ||
          value_index >= document_.strings.size()) {
        return Fail("string-index", source_offset,
                    "attribute index is outside the string table");
      }
      node.attributes.push_back(
          {static_cast<uint32_t>(name_index),
           static_cast<uint32_t>(value_index)});
    }

    node_index = static_cast<uint32_t>(document_.nodes.size());
    document_.nodes.push_back(std::move(node));

    switch (kind) {
    case 0xA: {
      if (depth >= limits_.maximum_depth) {
        return Fail("limit", source_offset,
                    "container depth exceeds configured maximum");
      }
      if (cursor_ >= input_.size()) {
        return Fail("truncated-container", cursor_,
                    "container marker is missing");
      }
      DbxContainerValue container;
      container.marker = input_[cursor_++];
      document_.nodes[node_index].value = std::move(container);

      while (cursor_ < input_.size()) {
        uint32_t child_index = 0;
        bool child_closed = false;
        if (!ParseNode(depth + 1, child_index, child_closed)) {
          return false;
        }
        if (child_closed) {
          return true;
        }
        std::get<DbxContainerValue>(document_.nodes[node_index].value)
            .children.push_back(child_index);
      }
      return Fail("unterminated-container", source_offset,
                  "input ended before the container closing tag");
    }
    case 0x2: {
      uint64_t string_index = 0;
      if (!ReadUleb128(string_index, "text-index")) {
        return false;
      }
      if (string_index >= document_.strings.size()) {
        return Fail("string-index", source_offset,
                    "text index is outside the string table");
      }
      document_.nodes[node_index].value =
          DbxTextValue{static_cast<uint32_t>(string_index)};
      return true;
    }
    case 0x7: {
      uint64_t count = 0;
      uint64_t width = 0;
      if (!ReadUleb128(count, "numeric-count") ||
          !ReadUleb128(width, "numeric-width")) {
        return false;
      }
      if (count != 0 && width == 0) {
        return Fail("numeric-width", source_offset,
                    "nonempty numeric array has zero-width elements");
      }
      const size_t remaining = input_.size() - cursor_;
      if (width != 0 && count > remaining / width) {
        return Fail("truncated-numeric", cursor_,
                    "numeric array extends beyond the input");
      }
      const uint64_t byte_count = count * width;
      if (byte_count > limits_.maximum_numeric_bytes ||
          total_numeric_bytes_ >
              limits_.maximum_numeric_bytes -
                  static_cast<size_t>(byte_count)) {
        return Fail("limit", source_offset,
                    "numeric bytes exceed configured maximum");
      }
      total_numeric_bytes_ += static_cast<size_t>(byte_count);
      DbxNumericArrayValue numeric;
      numeric.count = count;
      numeric.element_width = width;
      numeric.bytes.assign(input_.begin() + cursor_,
                           input_.begin() + cursor_ + byte_count);
      cursor_ += static_cast<size_t>(byte_count);
      document_.nodes[node_index].value = std::move(numeric);
      return true;
    }
    case 0x6: {
      if (input_.size() - cursor_ < 2) {
        return Fail("truncated-byte", cursor_,
                    "byte value requires marker and value bytes");
      }
      document_.nodes[node_index].value =
          DbxByteValue{input_[cursor_], input_[cursor_ + 1]};
      cursor_ += 2;
      return true;
    }
    default:
      return Fail("unsupported-kind", source_offset,
                  "element kind 0x" + HexByte(kind) + " is not supported");
    }
  }

  bool ReadUleb128(uint64_t &value, std::string_view field) {
    const size_t start = cursor_;
    value = 0;
    for (uint32_t byte_index = 0; byte_index < 10; ++byte_index) {
      if (cursor_ >= input_.size()) {
        return Fail("truncated-varint", start,
                    std::string(field) + " is not terminated");
      }
      const uint8_t byte = input_[cursor_++];
      const uint8_t payload = byte & 0x7F;
      if (byte_index == 9 &&
          ((byte & 0x80) != 0 || payload > 1)) {
        return Fail("overflow-varint", start,
                    std::string(field) + " exceeds uint64");
      }
      value |= uint64_t(payload) << (byte_index * 7);
      if ((byte & 0x80) == 0) {
        return true;
      }
    }
    return Fail("overflow-varint", start,
                std::string(field) + " exceeds uint64");
  }

  bool Fail(std::string_view category, size_t offset,
            std::string_view detail) {
    std::ostringstream message;
    message << "DBX " << category << " at offset 0x" << std::hex << offset
            << ": " << detail;
    error_ = message.str();
    return false;
  }

  static std::string HexByte(uint8_t value) {
    std::ostringstream text;
    text << std::hex << std::setw(1) << unsigned(value);
    return text.str();
  }

  std::span<const uint8_t> input_;
  const DbxParseLimits &limits_;
  DbxDocument &document_;
  std::string &error_;
  size_t payload_offset_ = 0;
  size_t cursor_ = 0;
  uint32_t total_attributes_ = 0;
  size_t total_numeric_bytes_ = 0;
};

} // namespace

std::string_view DbxDocument::String(uint32_t index) const {
  return index < strings.size() ? std::string_view(strings[index])
                                : std::string_view{};
}

const DbxAttribute *
DbxDocument::FindAttribute(const DbxNode &node, std::string_view name) const {
  const auto match = std::find_if(
      node.attributes.begin(), node.attributes.end(),
      [&](const DbxAttribute &attribute) {
        return String(attribute.name_index) == name;
      });
  return match == node.attributes.end() ? nullptr : &*match;
}

bool ParseDbx(std::span<const uint8_t> input, DbxDocument &document,
              std::string &error, const DbxParseLimits &limits) {
  error.clear();
  DbxDocument parsed;
  Parser parser(input, limits, parsed, error);
  if (!parser.Parse()) {
    return false;
  }
  document = std::move(parsed);
  return true;
}

namespace {

void PutU32BigEndian(std::vector<uint8_t> &out, uint32_t value) {
  out.push_back(static_cast<uint8_t>(value >> 24));
  out.push_back(static_cast<uint8_t>(value >> 16));
  out.push_back(static_cast<uint8_t>(value >> 8));
  out.push_back(static_cast<uint8_t>(value));
}

void PutUleb128(std::vector<uint8_t> &out, uint64_t value) {
  do {
    uint8_t byte = static_cast<uint8_t>(value & 0x7F);
    value >>= 7;
    if (value != 0) byte |= 0x80;
    out.push_back(byte);
  } while (value != 0);
}

}  // namespace

bool WriteDbx(const DbxDocument &document, std::vector<uint8_t> &output,
              std::string &error) {
  error.clear();
  std::vector<uint8_t> blob;
  std::vector<uint8_t> offsets;
  for (const std::string &text : document.strings) {
    if (blob.size() > std::numeric_limits<uint32_t>::max() ||
        offsets.size() / 4 > std::numeric_limits<uint32_t>::max()) {
      error = "DBX string table is too large";
      return false;
    }
    PutU32BigEndian(offsets, static_cast<uint32_t>(blob.size()));
    blob.insert(blob.end(), text.begin(), text.end());
    blob.push_back(0);
  }
  const uint64_t area_size = uint64_t(offsets.size()) + blob.size();
  if (area_size > std::numeric_limits<uint32_t>::max() ||
      document.strings.size() > std::numeric_limits<uint32_t>::max()) {
    error = "DBX string table is too large";
    return false;
  }

  std::vector<uint8_t> body;
  const auto write_node = [&](const auto &self, uint32_t index, uint32_t depth) -> bool {
    if (index >= document.nodes.size()) {
      error = "DBX node index is outside the document";
      return false;
    }
    if (depth > 256) {
      error = "DBX container depth is too deep";
      return false;
    }
    const DbxNode &node = document.nodes[index];
    PutUleb128(body, node.tag_index);
    if (node.tag_index == 0) {
      error = "DBX node has closing tag zero";
      return false;
    }
    const uint8_t kind = node.descriptor >> 4;
    if (node.attributes.size() > 15) {
      error = "DBX node has more than 15 attributes";
      return false;
    }
    body.push_back(static_cast<uint8_t>((kind << 4) | node.attributes.size()));
    for (const DbxAttribute &attribute : node.attributes) {
      PutUleb128(body, attribute.name_index);
      PutUleb128(body, attribute.value_index);
    }
    switch (kind) {
      case 0xA: {
        const auto *container = std::get_if<DbxContainerValue>(&node.value);
        if (!container) {
          error = "DBX container node has another value";
          return false;
        }
        body.push_back(container->marker);
        for (uint32_t child : container->children) {
          if (!self(self, child, depth + 1)) return false;
        }
        body.push_back(0);
        return true;
      }
      case 0x2: {
        const auto *text = std::get_if<DbxTextValue>(&node.value);
        if (!text) {
          error = "DBX text node has another value";
          return false;
        }
        PutUleb128(body, text->string_index);
        return true;
      }
      case 0x7: {
        const auto *numeric = std::get_if<DbxNumericArrayValue>(&node.value);
        if (!numeric) {
          error = "DBX numeric node has another value";
          return false;
        }
        if (numeric->bytes.size() != numeric->count * numeric->element_width) {
          error = "DBX numeric array has inconsistent length";
          return false;
        }
        PutUleb128(body, numeric->count);
        PutUleb128(body, numeric->element_width);
        body.insert(body.end(), numeric->bytes.begin(), numeric->bytes.end());
        return true;
      }
      case 0x6: {
        const auto *byte = std::get_if<DbxByteValue>(&node.value);
        if (!byte) {
          error = "DBX byte node has another value";
          return false;
        }
        body.push_back(byte->marker);
        body.push_back(byte->value);
        return true;
      }
      default:
        error = "DBX node kind cannot be written";
        return false;
    }
  };
  for (uint32_t root : document.roots) {
    if (!write_node(write_node, root, 0)) return false;
  }

  std::vector<uint8_t> made;
  made.reserve(24 + static_cast<size_t>(area_size) + body.size());
  made.insert(made.end(), {0x7B, 0x62, 0x69, 0x6E, 0x61, 0x72, 0x79, 0x7D});
  PutU32BigEndian(made, static_cast<uint32_t>(24 + area_size));
  PutU32BigEndian(made, document.opaque_header_word);
  PutU32BigEndian(made, static_cast<uint32_t>(area_size));
  PutU32BigEndian(made, static_cast<uint32_t>(document.strings.size()));
  made.insert(made.end(), offsets.begin(), offsets.end());
  made.insert(made.end(), blob.begin(), blob.end());
  made.insert(made.end(), body.begin(), body.end());
  output = std::move(made);
  return true;
}

} // namespace bfbc2
