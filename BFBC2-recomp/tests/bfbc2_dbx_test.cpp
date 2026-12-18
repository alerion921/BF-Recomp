#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "bfbc2_dbx.h"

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

void AppendUleb128(std::vector<uint8_t> &output, uint64_t value) {
  do {
    uint8_t byte = static_cast<uint8_t>(value & 0x7F);
    value >>= 7;
    if (value != 0) {
      byte |= 0x80;
    }
    output.push_back(byte);
  } while (value != 0);
}

std::vector<uint8_t>
MakeDbx(const std::vector<std::string> &strings,
        const std::vector<uint8_t> &payload,
        uint32_t advertised_payload_offset_override = UINT32_MAX) {
  std::vector<uint8_t> string_blob;
  std::vector<uint32_t> string_offsets;
  for (const std::string &value : strings) {
    string_offsets.push_back(static_cast<uint32_t>(string_blob.size()));
    string_blob.insert(string_blob.end(), value.begin(), value.end());
    string_blob.push_back(0);
  }

  const uint32_t string_area_size =
      static_cast<uint32_t>(string_offsets.size() * 4 + string_blob.size());
  const uint32_t payload_offset = 24 + string_area_size;

  std::vector<uint8_t> output{'{', 'b', 'i', 'n', 'a', 'r', 'y', '}'};
  AppendU32BigEndian(
      output, advertised_payload_offset_override == UINT32_MAX
                  ? payload_offset
                  : advertised_payload_offset_override);
  AppendU32BigEndian(output, 0);
  AppendU32BigEndian(output, string_area_size);
  AppendU32BigEndian(output, static_cast<uint32_t>(strings.size()));
  for (uint32_t offset : string_offsets) {
    AppendU32BigEndian(output, offset);
  }
  output.insert(output.end(), string_blob.begin(), string_blob.end());
  output.insert(output.end(), payload.begin(), payload.end());
  return output;
}

std::vector<uint8_t> NestedFixture() {
  std::vector<uint8_t> payload;
  AppendUleb128(payload, 1);
  payload.push_back(0xA0);
  payload.push_back(0);
  AppendUleb128(payload, 2);
  payload.push_back(0xA0);
  payload.push_back(0);
  AppendUleb128(payload, 3);
  payload.push_back(0x21);
  AppendUleb128(payload, 4);
  AppendUleb128(payload, 5);
  AppendUleb128(payload, 0);
  AppendUleb128(payload, 0);
  AppendUleb128(payload, 0);
  return MakeDbx({"", "partition", "array", "item", "ref", "target"},
                 payload);
}

bool Run() {
  bfbc2::DbxDocument document;
  std::string error;
  const auto nested = NestedFixture();
  CHECK(bfbc2::ParseDbx(nested, document, error));
  CHECK(error.empty());
  CHECK(document.roots.size() == 1);
  CHECK(document.nodes.size() == 3);
  CHECK(document.String(document.nodes[0].tag_index) == "partition");
  const auto &root =
      std::get<bfbc2::DbxContainerValue>(document.nodes[0].value);
  CHECK(root.marker == 0);
  CHECK(root.children.size() == 1);
  const auto &array =
      std::get<bfbc2::DbxContainerValue>(document.nodes[root.children[0]].value);
  CHECK(array.children.size() == 1);
  const auto &item = document.nodes[array.children[0]];
  CHECK(document.String(item.tag_index) == "item");
  const auto *reference = document.FindAttribute(item, "ref");
  CHECK(reference != nullptr);
  CHECK(document.String(reference->value_index) == "target");
  CHECK(std::get<bfbc2::DbxTextValue>(item.value).string_index == 0);

  std::vector<uint8_t> values_payload;
  AppendUleb128(values_payload, 1);
  values_payload.push_back(0xA0);
  values_payload.push_back(0);
  AppendUleb128(values_payload, 2);
  values_payload.push_back(0x70);
  AppendUleb128(values_payload, 2);
  AppendUleb128(values_payload, 4);
  values_payload.insert(values_payload.end(),
                        {0x3F, 0xC0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFE});
  AppendUleb128(values_payload, 3);
  values_payload.push_back(0x60);
  values_payload.push_back(1);
  values_payload.push_back(6);
  AppendUleb128(values_payload, 4);
  values_payload.push_back(0x20);
  AppendUleb128(values_payload, 5);
  AppendUleb128(values_payload, 0);
  CHECK(bfbc2::ParseDbx(
      MakeDbx({"", "partition", "numbers", "flag", "name", "value"},
              values_payload),
      document, error));
  CHECK(document.nodes.size() == 4);
  const auto &numeric =
      std::get<bfbc2::DbxNumericArrayValue>(document.nodes[1].value);
  CHECK(numeric.count == 2);
  CHECK(numeric.element_width == 4);
  CHECK(numeric.bytes.size() == 8);
  const auto byte_value =
      std::get<bfbc2::DbxByteValue>(document.nodes[2].value);
  CHECK(byte_value.marker == 1 && byte_value.value == 6);
  CHECK(document.String(
            std::get<bfbc2::DbxTextValue>(document.nodes[3].value)
                .string_index) == "value");

  std::vector<std::string> many_strings{"", "partition"};
  for (uint32_t index = 0; index < 10; ++index) {
    many_strings.push_back("k" + std::to_string(index));
  }
  while (many_strings.size() < 128) {
    many_strings.emplace_back();
  }
  many_strings.push_back("leaf");
  many_strings.push_back("value");
  std::vector<uint8_t> many_payload;
  AppendUleb128(many_payload, 1);
  many_payload.push_back(0xA0);
  many_payload.push_back(0);
  AppendUleb128(many_payload, 128);
  many_payload.push_back(0x2A);
  for (uint32_t index = 0; index < 10; ++index) {
    AppendUleb128(many_payload, 2 + index);
    AppendUleb128(many_payload, 129);
  }
  AppendUleb128(many_payload, 0);
  AppendUleb128(many_payload, 0);
  CHECK(bfbc2::ParseDbx(MakeDbx(many_strings, many_payload), document,
                        error));
  CHECK(document.nodes.size() == 2);
  CHECK(document.nodes[1].attributes.size() == 10);
  CHECK(document.String(document.nodes[1].tag_index) == "leaf");

  auto invalid = nested;
  invalid[0] = 'x';
  CHECK(!bfbc2::ParseDbx(invalid, document, error));
  CHECK(error.find("invalid-magic") != std::string::npos);

  bfbc2::DbxParseLimits strict;
  strict.require_advertised_payload_offset = true;
  CHECK(!bfbc2::ParseDbx(
      MakeDbx({"", "partition"}, {1, 0xA0, 0, 0}, 0), document,
      error, strict));
  CHECK(error.find("payload-offset") != std::string::npos);

  auto truncated_varint =
      MakeDbx({"", "partition"}, {1, 0xA0, 0, 0x80});
  CHECK(!bfbc2::ParseDbx(truncated_varint, document, error));
  CHECK(error.find("truncated-varint") != std::string::npos);

  auto invalid_index =
      MakeDbx({"", "partition"}, {2, 0x20, 0});
  CHECK(!bfbc2::ParseDbx(invalid_index, document, error));
  CHECK(error.find("string-index") != std::string::npos);

  auto unknown_kind =
      MakeDbx({"", "partition"}, {1, 0x90});
  CHECK(!bfbc2::ParseDbx(unknown_kind, document, error));
  CHECK(error.find("unsupported-kind") != std::string::npos);

  auto truncated_numeric =
      MakeDbx({"", "numbers"}, {1, 0x70, 2, 8, 0});
  CHECK(!bfbc2::ParseDbx(truncated_numeric, document, error));
  CHECK(error.find("truncated-numeric") != std::string::npos);

  bfbc2::DbxParseLimits shallow;
  shallow.maximum_depth = 0;
  CHECK(!bfbc2::ParseDbx(nested, document, error, shallow));
  CHECK(error.find("container depth") != std::string::npos);
  return true;
}

} // namespace

int main() { return Run() ? 0 : 1; }
