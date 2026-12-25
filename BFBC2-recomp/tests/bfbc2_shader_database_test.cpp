#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "bfbc2_shader_database.h"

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

void AppendU16(std::vector<uint8_t> &bytes, uint16_t value) {
  bytes.push_back(static_cast<uint8_t>(value >> 8));
  bytes.push_back(static_cast<uint8_t>(value));
}

void AppendU32(std::vector<uint8_t> &bytes, uint32_t value) {
  bytes.push_back(static_cast<uint8_t>(value >> 24));
  bytes.push_back(static_cast<uint8_t>(value >> 16));
  bytes.push_back(static_cast<uint8_t>(value >> 8));
  bytes.push_back(static_cast<uint8_t>(value));
}

void AppendGuid(std::vector<uint8_t> &bytes, uint8_t seed) {
  for (uint8_t index = 0; index < 16; ++index) {
    bytes.push_back(seed + index);
  }
}

void AppendString(std::vector<uint8_t> &bytes, std::string_view value) {
  bytes.insert(bytes.end(), value.begin(), value.end());
  bytes.push_back(0);
}

struct DatabaseFixture {
  std::vector<uint8_t> bytes;
  size_t vertex_parameter_block_offset = 0;
  size_t program_vertex_shader_offset = 0;
};

DatabaseFixture MakeDatabase(
    std::string_view entry = "Objects/Test/Test_Mesh/Objects/Test/Shaders/Opaque",
    uint8_t group = 0x40, std::span<const uint8_t> block = {}) {
  constexpr std::string_view texture =
      "Objects/Test/Textures/Test_Diffuse_C";
  DatabaseFixture fixture;
  std::vector<uint8_t> &bytes = fixture.bytes;
  AppendU32(bytes, 120);
  bytes.push_back(0);

  AppendU32(bytes, 1);
  if (block.empty()) {
    AppendU32(bytes, static_cast<uint32_t>(4 + texture.size() + 1 + 8));
    AppendString(bytes, texture);
    bytes.insert(bytes.end(), 8, 0);
  } else {
    bytes.insert(bytes.end(), block.begin(), block.end());
  }

  AppendU32(bytes, 1);
  AppendU16(bytes, 0);
  AppendU16(bytes, 0);

  AppendU32(bytes, 1);
  AppendU32(bytes, 0);

  AppendU32(bytes, 1);
  AppendGuid(bytes, 0x10);
  AppendU32(bytes, 4);
  bytes.insert(bytes.end(), {1, 2, 3, 4});
  fixture.vertex_parameter_block_offset = bytes.size();
  AppendU32(bytes, 0);
  AppendU32(bytes, 0);
  AppendU32(bytes, 0);
  AppendU32(bytes, 1);
  bytes.insert(bytes.end(), 12, 0xA5);
  bytes.insert(bytes.end(), 16, 0x5A);

  AppendU32(bytes, 1);
  AppendGuid(bytes, 0x20);
  AppendU32(bytes, 4);
  bytes.insert(bytes.end(), {5, 6, 7, 8});
  AppendU32(bytes, 0);
  AppendU32(bytes, 0);
  AppendU32(bytes, 0);

  AppendU32(bytes, 1);
  bytes.insert(bytes.end(), 0x20, 0);
  fixture.program_vertex_shader_offset = bytes.size();
  AppendU32(bytes, 0);
  AppendU32(bytes, 0);
  AppendU32(bytes, 0);
  AppendU32(bytes, 0);

  AppendU32(bytes, 1);
  bytes.insert(bytes.end(), 0x58, 0);

  AppendU32(bytes, 1);
  bytes.insert(bytes.end(), 0x59, 0);

  AppendU32(bytes, 1);
  AppendString(bytes, entry);
  AppendGuid(bytes, group);

  AppendU32(bytes, 1);
  AppendString(bytes, "fragment");
  AppendGuid(bytes, 0x50);

  AppendU32(bytes, 1);
  AppendString(bytes, "mesh-part");
  AppendGuid(bytes, 0x60);

  AppendU32(bytes, 1);
  AppendGuid(bytes, group);
  AppendU32(bytes, 1);
  AppendU16(bytes, 0);
  return fixture;
}

std::vector<uint8_t> MakeShaderCode() {
  // Header, constant-table size field, constant table, info, literals, and
  // one microcode instruction.
  constexpr uint32_t kTableField = 28;
  constexpr uint32_t kTable = kTableField + 4;
  constexpr uint32_t kTableSize = 0x1C + 2 * 20 + 11 + 16;
  constexpr uint32_t kInfo = kTable + kTableSize;
  constexpr uint32_t kData = kInfo + 8;
  std::vector<uint8_t> bytes;
  AppendU32(bytes, 0x102A1100);
  AppendU32(bytes, kData);
  AppendU32(bytes, 16 + 12);
  AppendU32(bytes, 0);
  AppendU32(bytes, kTableField);
  AppendU32(bytes, 0);
  AppendU32(bytes, kInfo);
  AppendU32(bytes, kTableSize);
  AppendU32(bytes, 0x1C);
  AppendU32(bytes, 0);
  AppendU32(bytes, 0xFFFF0300);
  AppendU32(bytes, 2);
  AppendU32(bytes, 0x1C);
  AppendU32(bytes, 0);
  AppendU32(bytes, 0);
  const uint32_t names = 0x1C + 2 * 20;
  AppendU32(bytes, names);
  AppendU16(bytes, 2);
  AppendU16(bytes, 0);
  AppendU16(bytes, 1);
  AppendU16(bytes, 0);
  AppendU32(bytes, 0);
  AppendU32(bytes, 0);
  AppendU32(bytes, names + 11);
  AppendU16(bytes, 3);
  AppendU16(bytes, 3);
  AppendU16(bytes, 1);
  AppendU16(bytes, 0);
  AppendU32(bytes, 0);
  AppendU32(bytes, 0);
  AppendString(bytes, "colorScale");
  AppendString(bytes, "sampler_Texture");
  AppendU32(bytes, 16);
  AppendU32(bytes, 12);
  AppendU32(bytes, 0x3F000000);
  AppendU32(bytes, 0x3F800000);
  AppendU32(bytes, 0x40000000);
  AppendU32(bytes, 0);
  AppendU32(bytes, 0x11223344);
  AppendU32(bytes, 0x55667788);
  AppendU32(bytes, 0x99AABBCC);
  return bytes;
}

std::vector<uint8_t> MakeParameterBlock() {
  constexpr std::string_view path = "Objects/Test/Textures/Test_OcRGB";
  std::vector<uint8_t> bytes;
  AppendU32(bytes, 0x20 + 140 + 8);
  AppendU32(bytes, 0x20);
  AppendU32(bytes, 0x20);
  AppendU32(bytes, 0x20 + 140);
  AppendU32(bytes, 0x20 + 140);
  AppendU32(bytes, 0x20 + 140);
  bytes.push_back(8);
  bytes.push_back(8);
  AppendU16(bytes, 1);
  AppendU32(bytes, 0x400);
  bytes.insert(bytes.end(), {3, 0, 0, 0});
  AppendString(bytes, path);
  bytes.insert(bytes.end(), 128 - path.size() - 1, 0);
  bytes.insert(bytes.end(), 8, 0);
  bytes.insert(bytes.end(), 8, 0);
  return bytes;
}

bool RunMeshMerge() {
  const auto base = MakeDatabase();
  const auto weapon = MakeDatabase("Objects/Rifle/Mesh/Shaders/Steel", 0x41, MakeParameterBlock());
  const auto scenery = MakeDatabase("Objects/Rifle/MeshStand/Shaders/Wood", 0x42);
  const std::vector<std::span<const uint8_t>> donors{scenery.bytes, weapon.bytes, weapon.bytes};
  std::vector<uint8_t> output;
  std::unordered_set<std::string> textures;
  std::string error;
  CHECK(bfbc2::MergeXenonShaderDatabases(base.bytes, donors, {"objects/rifle/mesh"}, output, textures, error));
  CHECK(textures.size() == 1 && textures.contains("objects/test/textures/test_ocrgb"));
  bfbc2::XenonShaderDatabase merged;
  CHECK(bfbc2::ParseXenonShaderDatabase(output, merged, error));
  CHECK(merged.entries.size() == 2 && merged.groups.size() == 2);
  CHECK(merged.entries[0].name == "Objects/Test/Test_Mesh/Objects/Test/Shaders/Opaque");
  CHECK(merged.entries[1].name == "Objects/Rifle/Mesh/Shaders/Steel");
  CHECK(merged.groups[1].programs == std::vector<uint16_t>{1});
  CHECK(merged.programs.size() == 2 && merged.programs[1].pixel_shader == 1);
  CHECK(merged.programs[1].pixel_parameter_block == 1);
  CHECK(bfbc2::MergeXenonShaderDatabases(base.bytes, donors, {"objects/unrelated"}, output, textures, error));
  CHECK(output.empty() && textures.empty());

  const auto shared = MakeDatabase("Characters/US/Body/Shaders/Cloth", 0x41, MakeParameterBlock());
  const auto streamed = MakeDatabase("Objects/Weapons/Handheld/Scope/Mesh/Shaders/Steel", 0x41);
  CHECK(bfbc2::MergeXenonShaderDatabases(shared.bytes, {streamed.bytes, scenery.bytes},
            {"objects/weapons/handheld"}, output, textures, error));
  CHECK(bfbc2::ParseXenonShaderDatabase(output, merged, error));
  CHECK(merged.entries.size() == 2 && merged.groups.size() == 1 && merged.programs.size() == 1);
  CHECK(textures.size() == 1 && textures.contains("objects/test/textures/test_ocrgb"));
  CHECK(bfbc2::MergeXenonShaderDatabases(shared.bytes, {}, {"characters/us/body"}, output, textures, error));
  CHECK(output.empty() && textures.size() == 1 && textures.contains("objects/test/textures/test_ocrgb"));
  return true;
}

bool RunShaderCode() {
  const std::vector<uint8_t> valid = MakeShaderCode();
  bfbc2::XenonShaderCode code;
  std::string error;
  CHECK(bfbc2::ParseXenonShaderCode(valid, code, error));
  CHECK(code.constants.size() == 2);
  CHECK(code.constants[0].name == "colorScale");
  CHECK(code.constants[0].register_set ==
        bfbc2::XenonShaderRegisterSet::kFloat4);
  CHECK(code.constants[1].name == "sampler_Texture");
  CHECK(code.constants[1].register_set ==
        bfbc2::XenonShaderRegisterSet::kSampler);
  CHECK(code.constants[1].register_index == 3);
  CHECK((code.literals == std::vector<float>{0.5f, 1.0f, 2.0f, 0.0f}));
  CHECK((code.ucode ==
         std::vector<uint32_t>{0x11223344, 0x55667788, 0x99AABBCC}));
  // The hash covers the microcode and the literals, not the constant table.
  const uint64_t hash = bfbc2::HashXenonShaderCode(code);
  bfbc2::XenonShaderCode changed = code;
  changed.constants.clear();
  CHECK(bfbc2::HashXenonShaderCode(changed) == hash);
  changed.literals[0] = 0.25f;
  CHECK(bfbc2::HashXenonShaderCode(changed) != hash);
  changed = code;
  changed.ucode[2] ^= 1;
  CHECK(bfbc2::HashXenonShaderCode(changed) != hash);

  auto wrong_magic = valid;
  wrong_magic[0] = 0x11;
  CHECK(!bfbc2::ParseXenonShaderCode(wrong_magic, code, error));
  CHECK(error.find("magic") != std::string::npos);
  auto truncated = valid;
  truncated.pop_back();
  CHECK(!bfbc2::ParseXenonShaderCode(truncated, code, error));
  // The microcode size word follows the literal size in the info section.
  auto bad_microcode = valid;
  bad_microcode[valid.size() - 28 - 1] = 13;
  CHECK(!bfbc2::ParseXenonShaderCode(bad_microcode, code, error));
  CHECK(error.find("microcode") != std::string::npos);

  const std::vector<uint8_t> block = MakeParameterBlock();
  std::vector<bfbc2::ShaderDatabaseTexture> textures;
  CHECK(bfbc2::ParseShaderParameterTextures(block, textures, error));
  CHECK(textures.size() == 1);
  CHECK(textures[0].slot == 3);
  CHECK(textures[0].path == "Objects/Test/Textures/Test_OcRGB");
  auto overflowing = block;
  overflowing[0x1B] = 2;
  CHECK(!bfbc2::ParseShaderParameterTextures(overflowing, textures, error));
  CHECK(error.find("exceeds") != std::string::npos);
  return true;
}

bool Run() {
  const DatabaseFixture fixture = MakeDatabase();
  const std::vector<uint8_t> &valid = fixture.bytes;
  bfbc2::XenonShaderDatabase database;
  std::string error;
  CHECK(bfbc2::ParseXenonShaderDatabase(valid, database, error));
  CHECK(error.empty());
  CHECK(database.version == 120);
  CHECK(database.parameter_blocks.size() == 1);
  CHECK(database.vertex_shaders.size() == 1);
  CHECK(database.pixel_shaders.size() == 1);
  CHECK(database.programs.size() == 1);
  CHECK(database.entries.size() == 1);
  CHECK(database.groups.size() == 1);

  std::vector<std::string> textures;
  CHECK(bfbc2::FindShaderDatabaseEntryTexturePaths(
            database,
            "objects\\test\\test_mesh/objects/test/shaders/opaque",
            textures) == bfbc2::ShaderDatabaseEntryStatus::kSuccess);
  CHECK(textures.size() == 1);
  if (textures[0] != "Objects/Test/Textures/Test_Diffuse_C") {
    std::fprintf(stderr, "unexpected texture path: '%s'\n",
                 textures[0].c_str());
  }
  CHECK(textures[0] == "Objects/Test/Textures/Test_Diffuse_C");
  CHECK(bfbc2::FindShaderDatabaseEntryTexturePaths(
            database, "missing", textures) ==
        bfbc2::ShaderDatabaseEntryStatus::kNotFound);

  auto truncated = valid;
  truncated.pop_back();
  CHECK(!bfbc2::ParseXenonShaderDatabase(truncated, database, error));
  CHECK(error.find("truncated") != std::string::npos);

  auto trailing = valid;
  trailing.push_back(0);
  CHECK(!bfbc2::ParseXenonShaderDatabase(trailing, database, error));
  CHECK(error.find("trailing") != std::string::npos);

  auto wrong_version = valid;
  wrong_version[3] = 119;
  CHECK(!bfbc2::ParseXenonShaderDatabase(wrong_version, database, error));
  CHECK(error.find("supported Xbox version") != std::string::npos);

  auto oversized_parameter = valid;
  oversized_parameter[9] = 0x7F;
  CHECK(!bfbc2::ParseXenonShaderDatabase(oversized_parameter, database,
                                         error));
  CHECK(error.find("parameter block") != std::string::npos);

  auto invalid_shader_table = valid;
  invalid_shader_table[fixture.vertex_parameter_block_offset + 3] = 1;
  CHECK(!bfbc2::ParseXenonShaderDatabase(invalid_shader_table, database,
                                         error));
  CHECK(error.find("shader record references") != std::string::npos);

  auto invalid_program_shader = valid;
  invalid_program_shader[fixture.program_vertex_shader_offset + 3] = 1;
  CHECK(!bfbc2::ParseXenonShaderDatabase(invalid_program_shader, database,
                                         error));
  CHECK(error.find("program references") != std::string::npos);

  bfbc2::ShaderDatabaseLimits limits;
  limits.maximum_parameter_blocks = 0;
  CHECK(!bfbc2::ParseXenonShaderDatabase(valid, database, error, limits));
  CHECK(error.find("configured limit") != std::string::npos);
  return true;
}

bool RunCorpus(const std::filesystem::path &path) {
  std::error_code filesystem_error;
  const uintmax_t size = std::filesystem::file_size(path, filesystem_error);
  CHECK(!filesystem_error);
  CHECK(size != 0 && size <= 256 * 1024 * 1024);
  std::ifstream input(path, std::ios::binary);
  CHECK(bool(input));
  std::vector<uint8_t> bytes(static_cast<size_t>(size));
  input.read(reinterpret_cast<char *>(bytes.data()),
             static_cast<std::streamsize>(bytes.size()));
  CHECK(bool(input));

  bfbc2::XenonShaderDatabase database;
  std::string error;
  if (!bfbc2::ParseXenonShaderDatabase(bytes, database, error)) {
    std::fprintf(stderr, "%s\n", error.c_str());
    return false;
  }
  std::vector<std::string> textures;
  CHECK(bfbc2::FindShaderDatabaseEntryTexturePaths(
            database,
            "Objects/Objects/BarrierSandbag_1/BarrierSandbag_1_Mesh/"
            "Objects/Objects/BarrierSandbag_1/Shaders/Sandbags_Side",
            textures) == bfbc2::ShaderDatabaseEntryStatus::kSuccess);
  CHECK(std::find(textures.begin(), textures.end(),
                  "Objects/Objects/BarrierSandbag_1/Textures/"
                  "Sandbags_OcRGB") != textures.end());

  // Every container parses, and almost every program texture slot names a
  // sampler register of the program's pixel shader.
  size_t vertex_elements = 0;
  for (const auto *shaders :
       {&database.vertex_shaders, &database.pixel_shaders}) {
    for (const bfbc2::ShaderDatabaseShader &shader : *shaders) {
      bfbc2::XenonShaderCode code;
      if (!bfbc2::ParseXenonShaderCode(shader.code, code, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return false;
      }
      CHECK(!code.ucode.empty());
      vertex_elements += shader.vertex_elements.size();
    }
  }
  for (const bfbc2::ShaderDatabaseShader &shader : database.vertex_shaders) {
    CHECK(!shader.vertex_elements.empty());
  }
  size_t sampled_slots = 0;
  size_t unsampled_slots = 0;
  for (const bfbc2::ShaderDatabaseProgram &program : database.programs) {
    std::vector<bfbc2::ShaderDatabaseTexture> program_textures;
    if (!bfbc2::ParseShaderParameterTextures(
            database.parameter_blocks[program.pixel_parameter_block],
            program_textures, error)) {
      std::fprintf(stderr, "%s\n", error.c_str());
      return false;
    }
    bfbc2::XenonShaderCode code;
    CHECK(bfbc2::ParseXenonShaderCode(
        database.pixel_shaders[program.pixel_shader].code, code, error));
    for (const bfbc2::ShaderDatabaseTexture &texture : program_textures) {
      const bool sampled = std::any_of(
          code.constants.begin(), code.constants.end(),
          [&](const bfbc2::XenonShaderConstant &constant) {
            return constant.register_set ==
                       bfbc2::XenonShaderRegisterSet::kSampler &&
                   constant.register_index == texture.slot;
          });
      ++(sampled ? sampled_slots : unsampled_slots);
    }
  }
  const bfbc2::ShaderDatabaseGroup *group = nullptr;
  CHECK(bfbc2::FindShaderDatabaseEntryGroup(
            database,
            "Objects/Objects/BuildingBlocks/BuildingBlocks_Straight_Mesh/"
            "Objects/Objects/BuildingBlocks/Shaders/"
            "BuildingBlocks_Walkway_SnowStones",
            group) == bfbc2::ShaderDatabaseEntryStatus::kSuccess);
  bool found_occlusion_slot = false;
  for (uint16_t program_index : group->programs) {
    const bfbc2::ShaderDatabaseProgram &program =
        database.programs[program_index];
    std::vector<bfbc2::ShaderDatabaseTexture> program_textures;
    CHECK(bfbc2::ParseShaderParameterTextures(
        database.parameter_blocks[program.pixel_parameter_block],
        program_textures, error));
    for (const bfbc2::ShaderDatabaseTexture &texture : program_textures) {
      found_occlusion_slot |=
          texture.slot == 3 &&
          texture.path ==
              "Objects/Objects/BuildingBlocks/Textures/BuildingBlocks_OcRGB";
    }
  }
  CHECK(found_occlusion_slot);
  // The lit programs' pixel shaders hash to the values that
  // FindLayeredPixelShaderModel recognizes; the depth-only program samples
  // nothing.
  std::vector<uint64_t> lit_hashes;
  for (uint16_t program_index : group->programs) {
    bfbc2::XenonShaderCode code;
    CHECK(bfbc2::ParseXenonShaderCode(
        database.pixel_shaders[database.programs[program_index].pixel_shader]
            .code,
        code, error));
    if (std::any_of(code.constants.begin(), code.constants.end(),
                    [](const bfbc2::XenonShaderConstant &constant) {
                      return constant.register_set ==
                             bfbc2::XenonShaderRegisterSet::kSampler;
                    })) {
      lit_hashes.push_back(bfbc2::HashXenonShaderCode(code));
    }
  }
  std::sort(lit_hashes.begin(), lit_hashes.end());
  CHECK((lit_hashes ==
         std::vector<uint64_t>{0xd5051113766ad344ULL, 0xdf1c7f553809eb9bULL}));
  std::fprintf(stdout,
               "parsed %zu shader containers and %zu vertex elements; %zu "
               "program texture slots are sampler registers, %zu are not "
               "sampled\n",
               database.vertex_shaders.size() + database.pixel_shaders.size(),
               vertex_elements, sampled_slots, unsampled_slots);
  CHECK(sampled_slots > 10 * unsampled_slots);
  std::fprintf(stdout,
               "parsed %zu shader entries, %zu programs, and %zu parameter "
               "blocks\n",
               database.entries.size(), database.programs.size(),
               database.parameter_blocks.size());
  return true;
}

} // namespace

int main(int argc, char **argv) {
  if (argc > 2) {
    std::fprintf(stderr,
                 "usage: bfbc2_shader_database_test [Single.res]\n");
    return 2;
  }
  return Run() && RunMeshMerge() && RunShaderCode() && (argc == 1 || RunCorpus(argv[1])) ? 0 : 1;
}
