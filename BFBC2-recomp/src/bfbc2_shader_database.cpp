// bfbc2_recomp - ReXGlue Recompiled Project

#include "bfbc2_shader_database.h"

#include <algorithm>
#include <bit>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace bfbc2 {
namespace {

constexpr uint32_t kSupportedVersion = 120;
constexpr size_t kProgramSize = 0x30;
constexpr size_t kProgramReferenceOffset = 0x20;
constexpr size_t kProgramKeySize = 0x58;
constexpr size_t kVertexLayoutSize = 0x59;
constexpr size_t kTextureFieldSize = 0x80;
constexpr size_t kVertexElementSize = 12;
constexpr uint16_t kVertexElementEndStream = 0xFF;
// Parameter-block texture table: offset at 0x04, count at 0x1A, and one
// record per texture of a slot word, the path field, and 8 reserved bytes.
constexpr size_t kParameterTextureOffsetField = 0x04;
constexpr size_t kParameterTextureCountField = 0x1A;
constexpr size_t kParameterTextureRecordSize = 4 + kTextureFieldSize + 8;
// Xbox 360 shader container header words.
constexpr uint32_t kShaderContainerMagicMask = 0xFFFFFF00;
constexpr uint32_t kShaderContainerMagic = 0x102A1100;
constexpr size_t kShaderContainerHeaderSize = 7 * 4;
constexpr uint32_t kConstantTableHeaderSize = 0x1C;
constexpr size_t kConstantInfoSize = 20;

uint16_t LoadU16(std::span<const uint8_t> bytes, size_t offset) {
  return static_cast<uint16_t>((uint16_t(bytes[offset]) << 8) |
                               uint16_t(bytes[offset + 1]));
}

uint32_t LoadU32(std::span<const uint8_t> bytes, size_t offset) {
  return (uint32_t(bytes[offset]) << 24) |
         (uint32_t(bytes[offset + 1]) << 16) |
         (uint32_t(bytes[offset + 2]) << 8) | uint32_t(bytes[offset + 3]);
}

class Reader {
public:
  explicit Reader(std::span<const uint8_t> input) : input_(input) {}

  bool U8(uint8_t &value) {
    if (Remaining() < 1) {
      return false;
    }
    value = input_[cursor_++];
    return true;
  }

  bool U16(uint16_t &value) {
    if (Remaining() < 2) {
      return false;
    }
    value = (uint16_t(input_[cursor_]) << 8) |
            uint16_t(input_[cursor_ + 1]);
    cursor_ += 2;
    return true;
  }

  bool U32(uint32_t &value) {
    if (Remaining() < 4) {
      return false;
    }
    value = (uint32_t(input_[cursor_]) << 24) |
            (uint32_t(input_[cursor_ + 1]) << 16) |
            (uint32_t(input_[cursor_ + 2]) << 8) |
            uint32_t(input_[cursor_ + 3]);
    cursor_ += 4;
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

  bool Skip(size_t size) {
    std::span<const uint8_t> unused;
    return Bytes(size, unused);
  }

  bool CString(size_t maximum_size, std::string &value) {
    const size_t limit = std::min(Remaining(), maximum_size + 1);
    size_t length = 0;
    while (length < limit && input_[cursor_ + length] != 0) {
      ++length;
    }
    if (length == limit) {
      return false;
    }
    value.assign(
        reinterpret_cast<const char *>(input_.data() + cursor_), length);
    cursor_ += length + 1;
    return true;
  }

  size_t cursor() const { return cursor_; }
  size_t Remaining() const { return input_.size() - cursor_; }
  bool AtEnd() const { return cursor_ == input_.size(); }

private:
  std::span<const uint8_t> input_;
  size_t cursor_ = 0;
};

bool ProductFits(size_t count, size_t stride, size_t extra,
                 size_t &result) {
  if (count > (std::numeric_limits<size_t>::max() - extra) / stride) {
    return false;
  }
  result = count * stride + extra;
  return true;
}

bool AddFits(size_t left, size_t right, size_t &result) {
  if (right > std::numeric_limits<size_t>::max() - left) {
    return false;
  }
  result = left + right;
  return true;
}

bool ReadCount(Reader &reader, uint32_t maximum, std::string_view section,
               uint32_t &count, std::string &error) {
  if (!reader.U32(count)) {
    error = std::string(section) + " count is truncated at offset " +
            std::to_string(reader.cursor());
    return false;
  }
  if (count > maximum) {
    error = std::string(section) + " count exceeds the configured limit";
    return false;
  }
  return true;
}

bool ReadShader(Reader &reader, bool vertex,
                const ShaderDatabaseLimits &limits,
                size_t &total_shader_code_bytes,
                ShaderDatabaseShader &shader, std::string &error) {
  std::span<const uint8_t> unused;
  uint32_t code_size = 0;
  if (!reader.Bytes(16, unused) || !reader.U32(code_size)) {
    error = "shader header is truncated at offset " +
            std::to_string(reader.cursor());
    return false;
  }
  if (!AddFits(total_shader_code_bytes, code_size,
               total_shader_code_bytes) ||
      total_shader_code_bytes > limits.maximum_shader_code_bytes) {
    error = "shader code exceeds the configured byte limit";
    return false;
  }
  std::span<const uint8_t> code;
  if (!reader.Bytes(code_size, code) || !reader.U32(shader.parameter_block) ||
      !reader.U32(shader.binding) ||
      !reader.U32(shader.register_table)) {
    error = "shader record is truncated at offset " +
            std::to_string(reader.cursor());
    return false;
  }
  shader.code.assign(code.begin(), code.end());
  if (!vertex) {
    return true;
  }

  uint32_t element_count = 0;
  if (!reader.U32(element_count)) {
    error = "vertex shader element count is truncated";
    return false;
  }
  if (element_count > limits.maximum_vertex_elements) {
    error = "vertex shader element count exceeds the configured limit";
    return false;
  }
  size_t tail_size = 0;
  std::span<const uint8_t> tail;
  if (!ProductFits(element_count, kVertexElementSize, 16, tail_size) ||
      !reader.Bytes(tail_size, tail)) {
    error = "Xbox vertex shader declaration tail is truncated";
    return false;
  }
  shader.vertex_elements.reserve(element_count);
  for (uint32_t index = 0; index < element_count; ++index) {
    const size_t offset = index * kVertexElementSize;
    XenonVertexElement element;
    element.stream = LoadU16(tail, offset);
    if (element.stream == kVertexElementEndStream) {
      break;
    }
    element.offset = LoadU16(tail, offset + 2);
    element.type = LoadU32(tail, offset + 4);
    element.method = tail[offset + 8];
    element.usage = tail[offset + 9];
    element.usage_index = tail[offset + 10];
    shader.vertex_elements.push_back(element);
  }
  return true;
}

bool ReadNamedRecords(Reader &reader, uint32_t maximum_count,
                      size_t maximum_string_size, bool keep_entries,
                      std::vector<ShaderDatabaseEntry> &entries,
                      std::string_view section, std::string &error) {
  uint32_t count = 0;
  if (!ReadCount(reader, maximum_count, section, count, error)) {
    return false;
  }
  if (keep_entries) {
    entries.reserve(count);
  }
  for (uint32_t index = 0; index < count; ++index) {
    std::string name;
    std::span<const uint8_t> guid_bytes;
    if (!reader.CString(maximum_string_size, name) ||
        !reader.Bytes(16, guid_bytes)) {
      error = std::string(section) + " record is truncated or has an "
              "unterminated name at offset " +
              std::to_string(reader.cursor());
      return false;
    }
    if (keep_entries) {
      ShaderDatabaseEntry entry;
      entry.name = std::move(name);
      std::copy(guid_bytes.begin(), guid_bytes.end(), entry.group.begin());
      entries.push_back(std::move(entry));
    }
  }
  return true;
}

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
  return result;
}

bool IsPathCharacter(uint8_t value) {
  return (value >= 'A' && value <= 'Z') ||
         (value >= 'a' && value <= 'z') ||
         (value >= '0' && value <= '9') || value == '_' || value == '-' ||
         value == '.' || value == '/' || value == '\\';
}

bool IsTexturePath(std::string_view path) {
  if (path.empty() || path.size() >= kTextureFieldSize ||
      path.front() == '/' || path.find(':') != std::string_view::npos) {
    return false;
  }
  const std::string folded = FoldPath(path);
  if (!(folded.starts_with("textures/") ||
        folded.find("/textures/") != std::string::npos)) {
    return false;
  }
  size_t segment_start = 0;
  while (segment_start <= folded.size()) {
    const size_t separator = folded.find('/', segment_start);
    const size_t segment_end =
        separator == std::string::npos ? folded.size() : separator;
    const std::string_view segment =
        std::string_view(folded).substr(segment_start,
                                        segment_end - segment_start);
    if (segment.empty() || segment == "." || segment == "..") {
      return false;
    }
    if (separator == std::string::npos) {
      break;
    }
    segment_start = separator + 1;
  }
  return true;
}

void AppendTexturePaths(std::span<const uint8_t> block,
                        std::unordered_set<std::string> &seen,
                        std::vector<std::string> &paths) {
  size_t cursor = 0;
  while (cursor < block.size()) {
    while (cursor < block.size() && !IsPathCharacter(block[cursor])) {
      ++cursor;
    }
    const size_t start = cursor;
    while (cursor < block.size() && IsPathCharacter(block[cursor])) {
      ++cursor;
    }
    if (start == cursor || cursor >= block.size() || block[cursor] != 0) {
      continue;
    }
    std::string path(
        reinterpret_cast<const char *>(block.data() + start),
        cursor - start);
    if (!IsTexturePath(path)) {
      continue;
    }
    std::replace(path.begin(), path.end(), '\\', '/');
    if (seen.insert(FoldPath(path)).second) {
      paths.push_back(std::move(path));
    }
  }
}

} // namespace

bool ParseXenonShaderDatabase(std::span<const uint8_t> input,
                              XenonShaderDatabase &database,
                              std::string &error,
                              const ShaderDatabaseLimits &limits) {
  database = {};
  error.clear();
  Reader reader(input);

  uint8_t flag = 0;
  if (!reader.U32(database.version) || !reader.U8(flag)) {
    error = "shader database header is truncated";
    return false;
  }
  if (database.version != kSupportedVersion || flag != 0) {
    error = "shader database header is not the supported Xbox version";
    return false;
  }

  uint32_t parameter_count = 0;
  if (!ReadCount(reader, limits.maximum_parameter_blocks,
                 "parameter-block", parameter_count, error)) {
    return false;
  }
  database.parameter_blocks.reserve(parameter_count);
  size_t total_parameter_bytes = 0;
  for (uint32_t index = 0; index < parameter_count; ++index) {
    uint32_t record_size = 0;
    if (!reader.U32(record_size) || record_size < 4) {
      error = "parameter block has an invalid inclusive size";
      return false;
    }
    if (!AddFits(total_parameter_bytes, record_size,
                 total_parameter_bytes) ||
        total_parameter_bytes > limits.maximum_parameter_bytes) {
      error = "parameter blocks exceed the configured byte limit";
      return false;
    }
    std::span<const uint8_t> body;
    if (!reader.Bytes(record_size - 4, body)) {
      error = "parameter block is truncated";
      return false;
    }
    std::vector<uint8_t> block;
    block.reserve(record_size);
    block.push_back(static_cast<uint8_t>(record_size >> 24));
    block.push_back(static_cast<uint8_t>(record_size >> 16));
    block.push_back(static_cast<uint8_t>(record_size >> 8));
    block.push_back(static_cast<uint8_t>(record_size));
    block.insert(block.end(), body.begin(), body.end());
    database.parameter_blocks.push_back(std::move(block));
  }

  uint32_t binding_count = 0;
  if (!ReadCount(reader, limits.maximum_bindings, "binding", binding_count,
                 error)) {
    return false;
  }
  for (uint32_t index = 0; index < binding_count; ++index) {
    uint16_t item_count = 0;
    size_t record_size = 0;
    if (!reader.U16(item_count) ||
        !ProductFits(item_count, 4, 2, record_size) ||
        !reader.Skip(record_size)) {
      error = "binding record is truncated";
      return false;
    }
  }

  uint32_t register_table_count = 0;
  if (!ReadCount(reader, limits.maximum_register_tables, "register-table",
                 register_table_count, error)) {
    return false;
  }
  for (uint32_t index = 0; index < register_table_count; ++index) {
    uint32_t item_count = 0;
    size_t record_size = 0;
    if (!reader.U32(item_count) ||
        !ProductFits(item_count, 4, 0, record_size) ||
        !reader.Skip(record_size)) {
      error = "register-table record is truncated";
      return false;
    }
  }

  size_t total_shader_code_bytes = 0;
  uint32_t vertex_shader_count = 0;
  if (!ReadCount(reader, limits.maximum_vertex_shaders, "vertex-shader",
                 vertex_shader_count, error)) {
    return false;
  }
  database.vertex_shaders.reserve(vertex_shader_count);
  for (uint32_t index = 0; index < vertex_shader_count; ++index) {
    ShaderDatabaseShader shader;
    if (!ReadShader(reader, true, limits, total_shader_code_bytes, shader,
                    error)) {
      error = "vertex shader " + std::to_string(index) + ": " + error;
      return false;
    }
    database.vertex_shaders.push_back(shader);
  }

  uint32_t pixel_shader_count = 0;
  if (!ReadCount(reader, limits.maximum_pixel_shaders, "pixel-shader",
                 pixel_shader_count, error)) {
    return false;
  }
  database.pixel_shaders.reserve(pixel_shader_count);
  for (uint32_t index = 0; index < pixel_shader_count; ++index) {
    ShaderDatabaseShader shader;
    if (!ReadShader(reader, false, limits, total_shader_code_bytes, shader,
                    error)) {
      error = "pixel shader " + std::to_string(index) + ": " + error;
      return false;
    }
    database.pixel_shaders.push_back(shader);
  }

  uint32_t program_count = 0;
  if (!ReadCount(reader, limits.maximum_programs, "program", program_count,
                 error)) {
    return false;
  }
  database.programs.reserve(program_count);
  for (uint32_t index = 0; index < program_count; ++index) {
    std::span<const uint8_t> prefix;
    if (!reader.Bytes(kProgramReferenceOffset, prefix)) {
      error = "program record is truncated";
      return false;
    }
    ShaderDatabaseProgram program;
    if (!reader.U32(program.vertex_shader) ||
        !reader.U32(program.pixel_shader) ||
        !reader.U32(program.vertex_parameter_block) ||
        !reader.U32(program.pixel_parameter_block)) {
      error = "program references are truncated";
      return false;
    }
    database.programs.push_back(program);
  }

  uint32_t key_count = 0;
  size_t section_size = 0;
  if (!ReadCount(reader, limits.maximum_programs, "program-key", key_count,
                 error) ||
      key_count != program_count ||
      !ProductFits(key_count, kProgramKeySize, 0, section_size) ||
      !reader.Skip(section_size)) {
    error = key_count != program_count
                ? "program-key count does not match program count"
                : "program-key section is truncated";
    return false;
  }

  uint32_t layout_count = 0;
  if (!ReadCount(reader, limits.maximum_named_records, "vertex-layout",
                 layout_count, error) ||
      !ProductFits(layout_count, kVertexLayoutSize, 0, section_size) ||
      !reader.Skip(section_size)) {
    error = "vertex-layout section is truncated";
    return false;
  }

  if (!ReadNamedRecords(reader, limits.maximum_entries,
                        limits.maximum_string_size, true, database.entries,
                        "entry", error) ||
      !ReadNamedRecords(reader, limits.maximum_named_records,
                        limits.maximum_string_size, false, database.entries,
                        "fragment", error) ||
      !ReadNamedRecords(reader, limits.maximum_named_records,
                        limits.maximum_string_size, false, database.entries,
                        "mesh-part", error)) {
    return false;
  }

  uint32_t group_count = 0;
  if (!ReadCount(reader, limits.maximum_groups, "group", group_count,
                 error)) {
    return false;
  }
  database.groups.reserve(group_count);
  size_t total_group_programs = 0;
  for (uint32_t index = 0; index < group_count; ++index) {
    std::span<const uint8_t> guid_bytes;
    uint32_t group_program_count = 0;
    if (!reader.Bytes(16, guid_bytes) ||
        !reader.U32(group_program_count)) {
      error = "group header is truncated";
      return false;
    }
    if (group_program_count > limits.maximum_group_programs ||
        !AddFits(total_group_programs, group_program_count,
                 total_group_programs) ||
        total_group_programs > limits.maximum_group_program_indices) {
      error = "group program count exceeds the configured limit";
      return false;
    }
    ShaderDatabaseGroup group;
    std::copy(guid_bytes.begin(), guid_bytes.end(), group.guid.begin());
    group.programs.reserve(group_program_count);
    for (uint32_t program_index = 0;
         program_index < group_program_count; ++program_index) {
      uint16_t value = 0;
      if (!reader.U16(value)) {
        error = "group program index list is truncated";
        return false;
      }
      group.programs.push_back(value);
    }
    database.groups.push_back(std::move(group));
  }

  if (!reader.AtEnd()) {
    error = "shader database has trailing bytes at offset " +
            std::to_string(reader.cursor());
    return false;
  }

  const auto valid_shader = [&](const ShaderDatabaseShader &shader) {
    return shader.parameter_block < database.parameter_blocks.size() &&
           shader.binding < binding_count &&
           shader.register_table < register_table_count;
  };
  if (!std::all_of(database.vertex_shaders.begin(),
                   database.vertex_shaders.end(), valid_shader) ||
      !std::all_of(database.pixel_shaders.begin(),
                   database.pixel_shaders.end(), valid_shader)) {
    error = "shader record references a table index outside its section";
    return false;
  }
  for (const ShaderDatabaseProgram &program : database.programs) {
    if (program.vertex_shader >= database.vertex_shaders.size() ||
        program.pixel_shader >= database.pixel_shaders.size() ||
        program.vertex_parameter_block >=
            database.parameter_blocks.size() ||
        program.pixel_parameter_block >=
            database.parameter_blocks.size()) {
      error = "program references a table index outside its section";
      return false;
    }
  }
  for (size_t group_index = 0; group_index < database.groups.size();
       ++group_index) {
    const ShaderDatabaseGroup &group = database.groups[group_index];
    if (!std::all_of(group.programs.begin(), group.programs.end(),
                     [&](uint16_t program) {
                       return program < database.programs.size();
                     })) {
      error = "group references a program outside the program section";
      return false;
    }
    if (std::find_if(database.groups.begin() + group_index + 1,
                     database.groups.end(),
                     [&](const ShaderDatabaseGroup &candidate) {
                       return candidate.guid == group.guid;
                     }) != database.groups.end()) {
      error = "shader database contains a duplicate group GUID";
      return false;
    }
  }
  for (const ShaderDatabaseEntry &entry : database.entries) {
    if (std::none_of(database.groups.begin(), database.groups.end(),
                     [&](const ShaderDatabaseGroup &group) {
                       return group.guid == entry.group;
                     })) {
      error = "shader database entry has no program group";
      return false;
    }
  }
  return true;
}

ShaderDatabaseEntryStatus FindShaderDatabaseEntryTexturePaths(
    const XenonShaderDatabase &database, std::string_view entry_name,
    std::vector<std::string> &texture_paths) {
  texture_paths.clear();
  const ShaderDatabaseGroup *group = nullptr;
  const ShaderDatabaseEntryStatus status =
      FindShaderDatabaseEntryGroup(database, entry_name, group);
  if (status != ShaderDatabaseEntryStatus::kSuccess) {
    return status;
  }

  std::unordered_set<std::string> seen;
  for (uint16_t program_index : group->programs) {
    const ShaderDatabaseProgram &program = database.programs[program_index];
    const ShaderDatabaseShader &vertex_shader =
        database.vertex_shaders[program.vertex_shader];
    const ShaderDatabaseShader &pixel_shader =
        database.pixel_shaders[program.pixel_shader];
    const std::array<uint32_t, 4> parameter_indices{
        program.vertex_parameter_block,
        program.pixel_parameter_block,
        vertex_shader.parameter_block,
        pixel_shader.parameter_block};
    for (uint32_t parameter_index : parameter_indices) {
      const std::vector<uint8_t> &block =
          database.parameter_blocks[parameter_index];
      AppendTexturePaths(std::span(block).subspan(4), seen, texture_paths);
    }
  }
  return ShaderDatabaseEntryStatus::kSuccess;
}

ShaderDatabaseEntryStatus
FindShaderDatabaseEntryGroup(const XenonShaderDatabase &database,
                             std::string_view entry_name,
                             const ShaderDatabaseGroup *&group) {
  group = nullptr;
  const std::string folded_name = FoldPath(entry_name);
  const ShaderDatabaseEntry *entry = nullptr;
  for (const ShaderDatabaseEntry &candidate : database.entries) {
    if (FoldPath(candidate.name) != folded_name) {
      continue;
    }
    if (entry) {
      return ShaderDatabaseEntryStatus::kAmbiguous;
    }
    entry = &candidate;
  }
  if (!entry) {
    return ShaderDatabaseEntryStatus::kNotFound;
  }
  const auto found =
      std::find_if(database.groups.begin(), database.groups.end(),
                   [&](const ShaderDatabaseGroup &candidate) {
                     return candidate.guid == entry->group;
                   });
  if (found == database.groups.end()) {
    return ShaderDatabaseEntryStatus::kNotFound;
  }
  group = &*found;
  return ShaderDatabaseEntryStatus::kSuccess;
}

bool ParseShaderParameterTextures(std::span<const uint8_t> block,
                                  std::vector<ShaderDatabaseTexture> &textures,
                                  std::string &error) {
  textures.clear();
  error.clear();
  if (block.size() < kParameterTextureCountField + 2 ||
      LoadU32(block, 0) != block.size()) {
    error = "parameter block header is truncated or has a wrong size";
    return false;
  }
  const size_t offset = LoadU32(block, kParameterTextureOffsetField);
  const size_t count = LoadU16(block, kParameterTextureCountField);
  if (offset > block.size() ||
      count > (block.size() - offset) / kParameterTextureRecordSize) {
    error = "parameter block texture table exceeds the block";
    return false;
  }
  textures.reserve(count);
  for (size_t index = 0; index < count; ++index) {
    const size_t record = offset + index * kParameterTextureRecordSize;
    const std::span<const uint8_t> field =
        block.subspan(record + 4, kTextureFieldSize);
    const auto terminator = std::find(field.begin(), field.end(), 0);
    if (terminator == field.begin() || terminator == field.end()) {
      error = "parameter block texture " + std::to_string(index) +
              " has an empty or unterminated path";
      return false;
    }
    ShaderDatabaseTexture texture;
    // The slot is the record's first byte; the second is sometimes 1.
    texture.slot = block[record];
    texture.path.assign(reinterpret_cast<const char *>(field.data()),
                        static_cast<size_t>(terminator - field.begin()));
    std::replace(texture.path.begin(), texture.path.end(), '\\', '/');
    textures.push_back(std::move(texture));
  }
  return true;
}

bool ParseXenonShaderCode(std::span<const uint8_t> code,
                          XenonShaderCode &result, std::string &error) {
  result = {};
  error.clear();
  if (code.size() < kShaderContainerHeaderSize) {
    error = "shader container header is truncated";
    return false;
  }
  result.magic = LoadU32(code, 0);
  if ((result.magic & kShaderContainerMagicMask) != kShaderContainerMagic) {
    error = "shader container has an unknown magic";
    return false;
  }
  // Header words: 1 data offset, 2 data size, 4 constant table size field,
  // 6 shader info; the info starts with the literal and microcode sizes.
  const size_t data_offset = LoadU32(code, 4);
  const size_t data_size = LoadU32(code, 8);
  const size_t table_field = LoadU32(code, 16);
  const size_t info_offset = LoadU32(code, 24);
  if (data_offset > code.size() || data_size != code.size() - data_offset ||
      info_offset > data_offset || data_offset - info_offset < 8 ||
      table_field > info_offset || info_offset - table_field < 4) {
    error = "shader container section offsets are inconsistent";
    return false;
  }
  const size_t literal_size = LoadU32(code, info_offset);
  const size_t ucode_size = LoadU32(code, info_offset + 4);
  if (literal_size % 16 != 0 || ucode_size % 12 != 0 ||
      literal_size > data_size || ucode_size != data_size - literal_size) {
    error = "shader container literal or microcode size is inconsistent";
    return false;
  }

  const size_t table_size = LoadU32(code, table_field);
  const size_t table = table_field + 4;
  if (table_size > info_offset - table ||
      table_size < kConstantTableHeaderSize ||
      LoadU32(code, table) != kConstantTableHeaderSize) {
    error = "shader constant table header is invalid";
    return false;
  }
  const std::span<const uint8_t> constants = code.subspan(table, table_size);
  const size_t constant_count = LoadU32(constants, 12);
  const size_t info = LoadU32(constants, 16);
  if (info > table_size ||
      constant_count > (table_size - info) / kConstantInfoSize) {
    error = "shader constant table exceeds its section";
    return false;
  }
  result.constants.reserve(constant_count);
  for (size_t index = 0; index < constant_count; ++index) {
    const size_t record = info + index * kConstantInfoSize;
    const size_t name = LoadU32(constants, record);
    const uint16_t register_set = LoadU16(constants, record + 4);
    if (name >= table_size ||
        register_set > static_cast<uint16_t>(XenonShaderRegisterSet::kSampler)) {
      error = "shader constant " + std::to_string(index) + " is invalid";
      return false;
    }
    const auto name_begin = constants.begin() + name;
    const auto name_end = std::find(name_begin, constants.end(), 0);
    if (name_end == constants.end()) {
      error = "shader constant name is unterminated";
      return false;
    }
    XenonShaderConstant constant;
    constant.name.assign(name_begin, name_end);
    constant.register_set = static_cast<XenonShaderRegisterSet>(register_set);
    constant.register_index = LoadU16(constants, record + 6);
    constant.register_count = LoadU16(constants, record + 8);
    result.constants.push_back(std::move(constant));
  }

  result.literals.reserve(literal_size / 4);
  for (size_t offset = 0; offset < literal_size; offset += 4) {
    result.literals.push_back(
        std::bit_cast<float>(LoadU32(code, data_offset + offset)));
  }
  result.ucode.reserve(ucode_size / 4);
  for (size_t offset = 0; offset < ucode_size; offset += 4) {
    result.ucode.push_back(LoadU32(code, data_offset + literal_size + offset));
  }
  return true;
}

uint64_t HashXenonShaderCode(const XenonShaderCode &code) {
  uint64_t hash = 14695981039346656037ULL;
  const auto append = [&](uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
      hash ^= (value >> shift) & 0xFF;
      hash *= 1099511628211ULL;
    }
  };
  for (uint32_t dword : code.ucode) {
    append(dword);
  }
  for (float literal : code.literals) {
    append(std::bit_cast<uint32_t>(literal));
  }
  return hash;
}


namespace {

void AppendU32BigEndian(std::vector<uint8_t> &output, uint32_t value) {
  output.push_back(static_cast<uint8_t>(value >> 24));
  output.push_back(static_cast<uint8_t>(value >> 16));
  output.push_back(static_cast<uint8_t>(value >> 8));
  output.push_back(static_cast<uint8_t>(value));
}

std::string GuidKey(const ShaderDatabaseGuid &guid) {
  return std::string(reinterpret_cast<const char *>(guid.data()), guid.size());
}

struct RawShaderRecord {
  std::array<uint8_t, 16> header{};
  std::vector<uint8_t> code;
  uint32_t parameter_block = 0;
  uint32_t binding = 0;
  uint32_t register_table = 0;
  uint32_t element_count = 0;
  std::vector<uint8_t> tail;
};

struct RawProgramRecord {
  std::array<uint8_t, 0x20> prefix{};
  uint32_t vertex_shader = 0;
  uint32_t pixel_shader = 0;
  uint32_t vertex_parameter_block = 0;
  uint32_t pixel_parameter_block = 0;
};

struct RawNamedRecord {
  std::string name;
  ShaderDatabaseGuid guid{};
};

struct RawShaderDatabase {
  uint32_t version = 0;
  uint8_t flag = 0;
  std::vector<std::vector<uint8_t>> parameter_blocks;
  std::vector<std::vector<uint8_t>> bindings;
  std::vector<std::vector<uint8_t>> register_tables;
  std::vector<RawShaderRecord> vertex_shaders;
  std::vector<RawShaderRecord> pixel_shaders;
  std::vector<RawProgramRecord> programs;
  std::vector<std::array<uint8_t, kProgramKeySize>> program_keys;
  std::vector<std::array<uint8_t, kVertexLayoutSize>> vertex_layouts;
  std::vector<RawNamedRecord> entries;
  std::vector<RawNamedRecord> fragments;
  std::vector<RawNamedRecord> mesh_parts;
  std::vector<ShaderDatabaseGroup> groups;
};

template <size_t N>
bool ReadRawArray(Reader &reader, std::array<uint8_t, N> &output) {
  std::span<const uint8_t> bytes;
  if (!reader.Bytes(N, bytes)) return false;
  std::copy(bytes.begin(), bytes.end(), output.begin());
  return true;
}

bool ReadRawShader(Reader &reader, bool vertex,
                   const ShaderDatabaseLimits &limits,
                   RawShaderRecord &shader, std::string &error) {
  if (!ReadRawArray(reader, shader.header)) {
    error = "shader record header is truncated";
    return false;
  }
  uint32_t code_size = 0;
  if (!reader.U32(code_size)) {
    error = "shader code size is truncated";
    return false;
  }
  if (code_size > limits.maximum_shader_code_bytes) {
    error = "shader code exceeds the configured byte limit";
    return false;
  }
  std::span<const uint8_t> code;
  if (!reader.Bytes(code_size, code)) {
    error = "shader code is truncated";
    return false;
  }
  shader.code.assign(code.begin(), code.end());
  if (!reader.U32(shader.parameter_block) ||
      !reader.U32(shader.binding) ||
      !reader.U32(shader.register_table)) {
    error = "shader record references are truncated";
    return false;
  }
  if (!vertex) return true;
  if (!reader.U32(shader.element_count)) {
    error = "vertex shader element count is truncated";
    return false;
  }
  if (shader.element_count > limits.maximum_vertex_elements) {
    error = "vertex shader element count exceeds the configured limit";
    return false;
  }
  size_t tail_size = 0;
  if (!ProductFits(shader.element_count, kVertexElementSize, 16, tail_size)) {
    error = "vertex shader declaration size is invalid";
    return false;
  }
  std::span<const uint8_t> tail;
  if (!reader.Bytes(tail_size, tail)) {
    error = "vertex shader declaration tail is truncated";
    return false;
  }
  shader.tail.assign(tail.begin(), tail.end());
  return true;
}

bool ReadRawNamed(Reader &reader, uint32_t maximum_count,
                  size_t maximum_string_size, std::string_view section,
                  std::vector<RawNamedRecord> &records, std::string &error) {
  uint32_t count = 0;
  if (!ReadCount(reader, maximum_count, section, count, error)) return false;
  records.reserve(count);
  for (uint32_t index = 0; index < count; ++index) {
    RawNamedRecord record;
    if (!reader.CString(maximum_string_size, record.name) ||
        !ReadRawArray(reader, record.guid)) {
      error = std::string(section) + " record is truncated at offset " +
              std::to_string(reader.cursor());
      return false;
    }
    records.push_back(std::move(record));
  }
  return true;
}

bool ParseRawShaderDatabase(std::span<const uint8_t> input,
                            RawShaderDatabase &database, std::string &error,
                            const ShaderDatabaseLimits &limits) {
  Reader reader(input);
  uint8_t flag = 0;
  if (!reader.U32(database.version) || !reader.U8(flag)) {
    error = "shader database header is truncated";
    return false;
  }
  database.flag = flag;
  if (database.version != kSupportedVersion || database.flag != 0) {
    error = "shader database header is not the supported Xbox version";
    return false;
  }
  uint32_t count = 0;
  if (!ReadCount(reader, limits.maximum_parameter_blocks,
                 "parameter-block", count, error)) {
    return false;
  }
  database.parameter_blocks.reserve(count);
  for (uint32_t index = 0; index < count; ++index) {
    const size_t start = reader.cursor();
    uint32_t record_size = 0;
    if (!reader.U32(record_size) || record_size < 4) {
      error = "parameter block has an invalid inclusive size";
      return false;
    }
    if (!reader.Skip(record_size - 4)) {
      error = "parameter block is truncated";
      return false;
    }
    const auto bytes = input.subspan(start, reader.cursor() - start);
    database.parameter_blocks.emplace_back(bytes.begin(), bytes.end());
  }
  if (!ReadCount(reader, limits.maximum_bindings, "binding", count, error)) {
    return false;
  }
  database.bindings.reserve(count);
  for (uint32_t index = 0; index < count; ++index) {
    const size_t start = reader.cursor();
    uint16_t item_count = 0;
    size_t record_size = 0;
    if (!reader.U16(item_count) ||
        !ProductFits(item_count, 4, 2, record_size) ||
        !reader.Skip(record_size)) {
      error = "binding record is truncated";
      return false;
    }
    const auto bytes = input.subspan(start, reader.cursor() - start);
    database.bindings.emplace_back(bytes.begin(), bytes.end());
  }
  if (!ReadCount(reader, limits.maximum_register_tables, "register-table",
                 count, error)) {
    return false;
  }
  database.register_tables.reserve(count);
  for (uint32_t index = 0; index < count; ++index) {
    const size_t start = reader.cursor();
    uint32_t item_count = 0;
    size_t record_size = 0;
    if (!reader.U32(item_count) ||
        !ProductFits(item_count, 4, 0, record_size) ||
        !reader.Skip(record_size)) {
      error = "register-table record is truncated";
      return false;
    }
    const auto bytes = input.subspan(start, reader.cursor() - start);
    database.register_tables.emplace_back(bytes.begin(), bytes.end());
  }
  if (!ReadCount(reader, limits.maximum_vertex_shaders, "vertex-shader",
                 count, error)) {
    return false;
  }
  database.vertex_shaders.reserve(count);
  for (uint32_t index = 0; index < count; ++index) {
    RawShaderRecord shader;
    if (!ReadRawShader(reader, true, limits, shader, error)) return false;
    database.vertex_shaders.push_back(std::move(shader));
  }
  if (!ReadCount(reader, limits.maximum_pixel_shaders, "pixel-shader",
                 count, error)) {
    return false;
  }
  database.pixel_shaders.reserve(count);
  for (uint32_t index = 0; index < count; ++index) {
    RawShaderRecord shader;
    if (!ReadRawShader(reader, false, limits, shader, error)) return false;
    database.pixel_shaders.push_back(std::move(shader));
  }
  if (!ReadCount(reader, limits.maximum_programs, "program", count, error)) {
    return false;
  }
  database.programs.reserve(count);
  for (uint32_t index = 0; index < count; ++index) {
    RawProgramRecord program;
    if (!ReadRawArray(reader, program.prefix) ||
        !reader.U32(program.vertex_shader) ||
        !reader.U32(program.pixel_shader) ||
        !reader.U32(program.vertex_parameter_block) ||
        !reader.U32(program.pixel_parameter_block)) {
      error = "program record is truncated";
      return false;
    }
    database.programs.push_back(program);
  }
  uint32_t key_count = 0;
  if (!ReadCount(reader, limits.maximum_programs, "program-key", key_count,
                 error) ||
      key_count != database.programs.size()) {
    error = "program-key count does not match program count";
    return false;
  }
  database.program_keys.reserve(key_count);
  for (uint32_t index = 0; index < key_count; ++index) {
    std::array<uint8_t, kProgramKeySize> key{};
    if (!ReadRawArray(reader, key)) {
      error = "program-key section is truncated";
      return false;
    }
    database.program_keys.push_back(key);
  }
  uint32_t layout_count = 0;
  if (!ReadCount(reader, limits.maximum_named_records, "vertex-layout",
                 layout_count, error)) {
    return false;
  }
  database.vertex_layouts.reserve(layout_count);
  for (uint32_t index = 0; index < layout_count; ++index) {
    std::array<uint8_t, kVertexLayoutSize> layout{};
    if (!ReadRawArray(reader, layout)) {
      error = "vertex-layout section is truncated";
      return false;
    }
    database.vertex_layouts.push_back(layout);
  }
  if (!ReadRawNamed(reader, limits.maximum_entries, limits.maximum_string_size,
                    "entry", database.entries, error) ||
      !ReadRawNamed(reader, limits.maximum_named_records,
                    limits.maximum_string_size, "fragment",
                    database.fragments, error) ||
      !ReadRawNamed(reader, limits.maximum_named_records,
                    limits.maximum_string_size, "mesh-part",
                    database.mesh_parts, error)) {
    return false;
  }
  if (!ReadCount(reader, limits.maximum_groups, "group", count, error)) {
    return false;
  }
  database.groups.reserve(count);
  size_t total_group_programs = 0;
  for (uint32_t index = 0; index < count; ++index) {
    ShaderDatabaseGroup group;
    uint32_t program_count = 0;
    if (!ReadRawArray(reader, group.guid) ||
        !reader.U32(program_count)) {
      error = "group header is truncated";
      return false;
    }
    if (program_count > limits.maximum_group_programs ||
        !AddFits(total_group_programs, program_count,
                 total_group_programs) ||
        total_group_programs > limits.maximum_group_program_indices) {
      error = "group program count exceeds the configured limit";
      return false;
    }
    group.programs.reserve(program_count);
    for (uint32_t program_index = 0; program_index < program_count;
         ++program_index) {
      uint16_t value = 0;
      if (!reader.U16(value)) {
        error = "group program index list is truncated";
        return false;
      }
      group.programs.push_back(value);
    }
    database.groups.push_back(std::move(group));
  }
  if (!reader.AtEnd()) {
    error = "shader database has trailing bytes at offset " +
            std::to_string(reader.cursor());
    return false;
  }
  return true;
}

void WriteRawShader(std::vector<uint8_t> &output, const RawShaderRecord &shader,
                    bool vertex) {
  output.insert(output.end(), shader.header.begin(), shader.header.end());
  AppendU32BigEndian(output, static_cast<uint32_t>(shader.code.size()));
  output.insert(output.end(), shader.code.begin(), shader.code.end());
  AppendU32BigEndian(output, shader.parameter_block);
  AppendU32BigEndian(output, shader.binding);
  AppendU32BigEndian(output, shader.register_table);
  if (vertex) {
    AppendU32BigEndian(output, shader.element_count);
    output.insert(output.end(), shader.tail.begin(), shader.tail.end());
  }
}

void WriteRawNamed(std::vector<uint8_t> &output,
                   const std::vector<RawNamedRecord> &records) {
  AppendU32BigEndian(output, static_cast<uint32_t>(records.size()));
  for (const RawNamedRecord &record : records) {
    output.insert(output.end(), record.name.begin(), record.name.end());
    output.push_back(0);
    output.insert(output.end(), record.guid.begin(), record.guid.end());
  }
}

void WriteRawShaderDatabase(const RawShaderDatabase &database,
                            std::vector<uint8_t> &output) {
  output.clear();
  AppendU32BigEndian(output, database.version);
  output.push_back(database.flag);
  const auto write_vector_list = [&](const auto &records) {
    AppendU32BigEndian(output, static_cast<uint32_t>(records.size()));
    for (const auto &record : records) {
      output.insert(output.end(), record.begin(), record.end());
    }
  };
  write_vector_list(database.parameter_blocks);
  write_vector_list(database.bindings);
  write_vector_list(database.register_tables);
  AppendU32BigEndian(output, static_cast<uint32_t>(database.vertex_shaders.size()));
  for (const RawShaderRecord &shader : database.vertex_shaders) WriteRawShader(output, shader, true);
  AppendU32BigEndian(output, static_cast<uint32_t>(database.pixel_shaders.size()));
  for (const RawShaderRecord &shader : database.pixel_shaders) WriteRawShader(output, shader, false);
  AppendU32BigEndian(output, static_cast<uint32_t>(database.programs.size()));
  for (const RawProgramRecord &program : database.programs) {
    output.insert(output.end(), program.prefix.begin(), program.prefix.end());
    AppendU32BigEndian(output, program.vertex_shader);
    AppendU32BigEndian(output, program.pixel_shader);
    AppendU32BigEndian(output, program.vertex_parameter_block);
    AppendU32BigEndian(output, program.pixel_parameter_block);
  }
  write_vector_list(database.program_keys);
  write_vector_list(database.vertex_layouts);
  WriteRawNamed(output, database.entries);
  WriteRawNamed(output, database.fragments);
  WriteRawNamed(output, database.mesh_parts);
  AppendU32BigEndian(output, static_cast<uint32_t>(database.groups.size()));
  for (const ShaderDatabaseGroup &group : database.groups) {
    output.insert(output.end(), group.guid.begin(), group.guid.end());
    AppendU32BigEndian(output, static_cast<uint32_t>(group.programs.size()));
    for (const uint16_t program : group.programs) {
      output.push_back(static_cast<uint8_t>(program >> 8));
      output.push_back(static_cast<uint8_t>(program));
    }
  }
}

}  // namespace

bool MergeXenonShaderDatabases(
    std::span<const uint8_t> base,
    const std::vector<std::span<const uint8_t>> &donors,
    const std::unordered_set<std::string> &meshes,
    std::vector<uint8_t> &output, std::unordered_set<std::string> &texture_paths,
    std::string &error) {
  output.clear();
  texture_paths.clear();
  error.clear();
  const ShaderDatabaseLimits limits;
  RawShaderDatabase merged;
  merged.version = kSupportedVersion;
  if (!base.empty() && !ParseRawShaderDatabase(base, merged, error, limits)) return false;
  const size_t base_parts = merged.mesh_parts.size();
  const size_t base_entries = merged.entries.size();
  const auto for_mesh = [&](const std::string &name) {
    for (size_t slash = name.find('/'); slash != std::string::npos; slash = name.find('/', slash + 1)) {
      if (meshes.contains(name.substr(0, slash))) return true;
    }
    return false;
  };

  std::unordered_set<std::string> entry_names;
  std::unordered_set<std::string> group_guids;
  std::unordered_set<std::string> layout_guids;
  std::unordered_set<std::string> fragment_names;
  std::unordered_set<std::string> mesh_part_names;
  entry_names.reserve(merged.entries.size());
  for (const RawNamedRecord &entry : merged.entries) entry_names.insert(FoldPath(entry.name));
  for (const ShaderDatabaseGroup &group : merged.groups) group_guids.insert(GuidKey(group.guid));
  for (const auto &layout : merged.vertex_layouts) {
    layout_guids.emplace(reinterpret_cast<const char *>(layout.data()), 16);
  }
  for (const RawNamedRecord &record : merged.fragments) fragment_names.insert(FoldPath(record.name));
  for (const RawNamedRecord &record : merged.mesh_parts) mesh_part_names.insert(FoldPath(record.name));

  for (const auto bytes : donors) {
    RawShaderDatabase donor;
    if (!ParseRawShaderDatabase(bytes, donor, error, limits)) return false;
    std::unordered_map<std::string, size_t> donor_group_by_guid;
    donor_group_by_guid.reserve(donor.groups.size());
    for (size_t index = 0; index < donor.groups.size(); ++index) {
      donor_group_by_guid.emplace(GuidKey(donor.groups[index].guid), index);
    }
    std::vector<RawNamedRecord> new_entries;
    std::unordered_set<std::string> needed_groups;
    for (const RawNamedRecord &entry : donor.entries) {
      const std::string name_key = FoldPath(entry.name);
      if (entry_names.contains(name_key) || !for_mesh(name_key)) continue;
      const std::string group_key = GuidKey(entry.guid);
      if (!group_guids.contains(group_key)) {
        if (!donor_group_by_guid.contains(group_key)) {
          error = "shader database entry references a missing program group";
          return false;
        }
        needed_groups.insert(group_key);
      }
      new_entries.push_back(entry);
      entry_names.insert(name_key);
    }
    if (merged.entries.size() + new_entries.size() > limits.maximum_entries) {
      error = "merged shader database has too many entries";
      return false;
    }
    std::unordered_map<uint32_t, uint32_t> vertex_map, pixel_map, parameter_map,
        binding_map, register_map, program_map;
    const auto map_parameter = [&](uint32_t old_index, uint32_t &new_index) {
      const auto found = parameter_map.find(old_index);
      if (found != parameter_map.end()) {
        new_index = found->second;
        return true;
      }
      if (old_index >= donor.parameter_blocks.size()) {
        error = "shader program references a parameter block outside its database";
        return false;
      }
      if (merged.parameter_blocks.size() >= limits.maximum_parameter_blocks) {
        error = "merged shader database has too many parameter blocks";
        return false;
      }
      new_index = static_cast<uint32_t>(merged.parameter_blocks.size());
      merged.parameter_blocks.push_back(donor.parameter_blocks[old_index]);
      parameter_map.emplace(old_index, new_index);
      return true;
    };
    const auto map_binding = [&](uint32_t old_index, uint32_t &new_index) {
      const auto found = binding_map.find(old_index);
      if (found != binding_map.end()) {
        new_index = found->second;
        return true;
      }
      if (old_index >= donor.bindings.size()) {
        error = "shader record references a binding outside its database";
        return false;
      }
      if (merged.bindings.size() >= limits.maximum_bindings) {
        error = "merged shader database has too many bindings";
        return false;
      }
      new_index = static_cast<uint32_t>(merged.bindings.size());
      merged.bindings.push_back(donor.bindings[old_index]);
      binding_map.emplace(old_index, new_index);
      return true;
    };
    const auto map_register = [&](uint32_t old_index, uint32_t &new_index) {
      const auto found = register_map.find(old_index);
      if (found != register_map.end()) {
        new_index = found->second;
        return true;
      }
      if (old_index >= donor.register_tables.size()) {
        error = "shader record references a register table outside its database";
        return false;
      }
      if (merged.register_tables.size() >= limits.maximum_register_tables) {
        error = "merged shader database has too many register tables";
        return false;
      }
      new_index = static_cast<uint32_t>(merged.register_tables.size());
      merged.register_tables.push_back(donor.register_tables[old_index]);
      register_map.emplace(old_index, new_index);
      return true;
    };
    const auto map_shaders = [&](bool vertex, uint32_t old_index, uint32_t &new_index) {
      auto &index_map = vertex ? vertex_map : pixel_map;
      const auto found = index_map.find(old_index);
      if (found != index_map.end()) {
        new_index = found->second;
        return true;
      }
      const auto &source = vertex ? donor.vertex_shaders : donor.pixel_shaders;
      auto &target = vertex ? merged.vertex_shaders : merged.pixel_shaders;
      if (old_index >= source.size()) {
        error = "shader program references a shader outside its database";
        return false;
      }
      if (target.size() >= (vertex ? limits.maximum_vertex_shaders : limits.maximum_pixel_shaders)) {
        error = "merged shader database has too many shaders";
        return false;
      }
      RawShaderRecord record = source[old_index];
      uint32_t parameter = 0, binding = 0, registers = 0;
      if (!map_parameter(record.parameter_block, parameter) ||
          !map_binding(record.binding, binding) ||
          !map_register(record.register_table, registers)) {
        return false;
      }
      record.parameter_block = parameter;
      record.binding = binding;
      record.register_table = registers;
      new_index = static_cast<uint32_t>(target.size());
      target.push_back(std::move(record));
      index_map.emplace(old_index, new_index);
      return true;
    };
    const auto map_program = [&](uint32_t old_index, uint16_t &new_index) {
      const auto found = program_map.find(old_index);
      if (found != program_map.end()) {
        new_index = static_cast<uint16_t>(found->second);
        return true;
      }
      if (old_index >= donor.programs.size() || old_index >= donor.program_keys.size()) {
        error = "group references a program outside its database";
        return false;
      }
      if (merged.programs.size() >= 0x10000) {
        error = "merged shader database has too many programs";
        return false;
      }
      RawProgramRecord program = donor.programs[old_index];
      uint32_t vertex = 0, pixel = 0, vertex_parameter = 0, pixel_parameter = 0;
      if (!map_shaders(true, program.vertex_shader, vertex) ||
          !map_shaders(false, program.pixel_shader, pixel) ||
          !map_parameter(program.vertex_parameter_block, vertex_parameter) ||
          !map_parameter(program.pixel_parameter_block, pixel_parameter)) {
        return false;
      }
      program.vertex_shader = vertex;
      program.pixel_shader = pixel;
      program.vertex_parameter_block = vertex_parameter;
      program.pixel_parameter_block = pixel_parameter;
      const uint32_t index = static_cast<uint32_t>(merged.programs.size());
      merged.programs.push_back(program);
      merged.program_keys.push_back(donor.program_keys[old_index]);
      program_map.emplace(old_index, index);
      new_index = static_cast<uint16_t>(index);
      return true;
    };
    for (const ShaderDatabaseGroup &group : donor.groups) {
      const std::string group_key = GuidKey(group.guid);
      if (!needed_groups.contains(group_key) || group_guids.contains(group_key)) continue;
      if (merged.groups.size() >= limits.maximum_groups) {
        error = "merged shader database has too many program groups";
        return false;
      }
      ShaderDatabaseGroup added;
      added.guid = group.guid;
      added.programs.reserve(group.programs.size());
      for (const uint16_t program : group.programs) {
        uint16_t mapped = 0;
        if (!map_program(program, mapped)) return false;
        added.programs.push_back(mapped);
      }
      merged.groups.push_back(std::move(added));
      group_guids.insert(group_key);
    }
    for (RawNamedRecord &entry : new_entries) merged.entries.push_back(std::move(entry));
    for (const auto &layout : donor.vertex_layouts) {
      const std::string key(reinterpret_cast<const char *>(layout.data()), 16);
      if (layout_guids.contains(key)) continue;
      if (merged.vertex_layouts.size() >= limits.maximum_named_records) {
        error = "merged shader database has too many vertex layouts";
        return false;
      }
      merged.vertex_layouts.push_back(layout);
      layout_guids.insert(key);
    }
    for (const RawNamedRecord &record : donor.fragments) {
      const std::string key = FoldPath(record.name);
      if (fragment_names.contains(key)) continue;
      if (merged.fragments.size() >= limits.maximum_named_records) {
        error = "merged shader database has too many fragments";
        return false;
      }
      merged.fragments.push_back(record);
      fragment_names.insert(key);
    }
    for (const RawNamedRecord &record : donor.mesh_parts) {
      const std::string key = FoldPath(record.name);
      if (mesh_part_names.contains(key)) continue;
      const size_t lod = key.find("_lod");
      if (!for_mesh(key) && (lod == std::string::npos || !meshes.contains(key.substr(0, lod)))) continue;
      if (merged.mesh_parts.size() >= limits.maximum_named_records) {
        error = "merged shader database has too many mesh parts";
        return false;
      }
      merged.mesh_parts.push_back(record);
      mesh_part_names.insert(key);
    }
  }
  std::span<const uint8_t> database = base;
  if (merged.entries.size() != base_entries || merged.mesh_parts.size() != base_parts) {
    WriteRawShaderDatabase(merged, output);
    database = output;
  }
  if (database.empty()) return true;
  XenonShaderDatabase check;
  if (!ParseXenonShaderDatabase(database, check, error)) {
    output.clear();
    return false;
  }
  // A new mesh can reuse a level program, even when its textures are hidden by a higher bundle.
  std::unordered_set<std::string> selected_groups;
  for (const auto &entry : check.entries) {
    if (for_mesh(FoldPath(entry.name))) selected_groups.insert(GuidKey(entry.group));
  }
  std::unordered_set<uint32_t> parameters;
  for (const auto &group : check.groups) {
    if (!selected_groups.contains(GuidKey(group.guid))) continue;
    for (const uint16_t index : group.programs) {
      const auto &program = check.programs[index];
      parameters.insert(program.vertex_parameter_block);
      parameters.insert(program.pixel_parameter_block);
      parameters.insert(check.vertex_shaders[program.vertex_shader].parameter_block);
      parameters.insert(check.pixel_shaders[program.pixel_shader].parameter_block);
    }
  }
  std::vector<ShaderDatabaseTexture> textures;
  for (uint32_t i : parameters) {
    if (!ParseShaderParameterTextures(check.parameter_blocks[i], textures, error)) {
      output.clear();
      texture_paths.clear();
      return false;
    }
    for (const auto &texture : textures) texture_paths.insert(FoldPath(texture.path));
  }
  return true;
}

} // namespace bfbc2
