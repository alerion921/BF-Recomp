// bfbc2_recomp - ReXGlue Recompiled Project

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace bfbc2 {

using ShaderDatabaseGuid = std::array<uint8_t, 16>;

struct ShaderDatabaseLimits {
  uint32_t maximum_parameter_blocks = 64 * 1024;
  uint32_t maximum_bindings = 64 * 1024;
  uint32_t maximum_register_tables = 64 * 1024;
  uint32_t maximum_vertex_shaders = 64 * 1024;
  uint32_t maximum_pixel_shaders = 64 * 1024;
  uint32_t maximum_programs = 64 * 1024;
  uint32_t maximum_entries = 64 * 1024;
  uint32_t maximum_named_records = 64 * 1024;
  uint32_t maximum_groups = 64 * 1024;
  uint32_t maximum_vertex_elements = 1024;
  uint32_t maximum_group_programs = 64 * 1024;
  size_t maximum_string_size = 4096;
  size_t maximum_parameter_bytes = 64 * 1024 * 1024;
  size_t maximum_shader_code_bytes = 256 * 1024 * 1024;
  size_t maximum_group_program_indices = 4 * 1024 * 1024;
};

// One D3DVERTEXELEMENT9 of a vertex shader's declaration. BFBC2 tags every
// element TEXCOORD with a distinct usage index; the vertex shader's input
// table names the indices it reads.
// D3DDECLTYPE_FLOAT16_2 on Xenos.
inline constexpr uint32_t kXenonDeclTypeFloat16x2 = 0x2C235F;

struct XenonVertexElement {
  uint16_t stream = 0;
  uint16_t offset = 0;
  uint32_t type = 0;
  uint8_t method = 0;
  uint8_t usage = 0;
  uint8_t usage_index = 0;
};

struct ShaderDatabaseShader {
  uint32_t parameter_block = 0;
  uint32_t binding = 0;
  uint32_t register_table = 0;
  // The Xbox 360 shader container; see ParseXenonShaderCode.
  std::vector<uint8_t> code;
  // Vertex shaders only, without the terminating element.
  std::vector<XenonVertexElement> vertex_elements;
};

struct ShaderDatabaseProgram {
  uint32_t vertex_shader = 0;
  uint32_t pixel_shader = 0;
  uint32_t vertex_parameter_block = 0;
  uint32_t pixel_parameter_block = 0;
};

struct ShaderDatabaseEntry {
  std::string name;
  ShaderDatabaseGuid group{};
};

struct ShaderDatabaseGroup {
  ShaderDatabaseGuid guid{};
  std::vector<uint16_t> programs;
};

struct XenonShaderDatabase {
  uint32_t version = 0;
  std::vector<std::vector<uint8_t>> parameter_blocks;
  std::vector<ShaderDatabaseShader> vertex_shaders;
  std::vector<ShaderDatabaseShader> pixel_shaders;
  std::vector<ShaderDatabaseProgram> programs;
  std::vector<ShaderDatabaseEntry> entries;
  std::vector<ShaderDatabaseGroup> groups;
};

enum class ShaderDatabaseEntryStatus {
  kSuccess,
  kNotFound,
  kAmbiguous,
};

enum class XenonShaderRegisterSet : uint16_t {
  kBool = 0,
  kInt4 = 1,
  kFloat4 = 2,
  kSampler = 3,
};

// A D3DXSHADER_CONSTANTINFO record of the container's constant table.
// Sampler registers equal the texture fetch constants of the microcode.
struct XenonShaderConstant {
  std::string name;
  XenonShaderRegisterSet register_set = XenonShaderRegisterSet::kFloat4;
  uint16_t register_index = 0;
  uint16_t register_count = 0;
};

// An Xbox 360 shader container (magic 0x102A11xx) split into its parts.
struct XenonShaderCode {
  uint32_t magic = 0;
  std::vector<XenonShaderConstant> constants;
  // The literal block before the microcode. In pixel shaders it holds the
  // compiler's literal float constants, four per register.
  std::vector<float> literals;
  // Xenos microcode as host-order dwords, three per instruction.
  std::vector<uint32_t> ucode;
};

// A texture record of a program's pixel parameter block. The slot is the
// pixel shader's sampler register.
struct ShaderDatabaseTexture {
  uint32_t slot = 0;
  std::string path;
};

bool ParseXenonShaderDatabase(
    std::span<const uint8_t> input, XenonShaderDatabase &database,
    std::string &error,
    const ShaderDatabaseLimits &limits = ShaderDatabaseLimits{});

// Mesh selectors match whole path components; texture paths also cover reused base programs.
bool MergeXenonShaderDatabases(
    std::span<const uint8_t> base,
    const std::vector<std::span<const uint8_t>> &donors,
    const std::unordered_set<std::string> &meshes,
    std::vector<uint8_t> &output, std::unordered_set<std::string> &texture_paths,
    std::string &error);

ShaderDatabaseEntryStatus FindShaderDatabaseEntryTexturePaths(
    const XenonShaderDatabase &database, std::string_view entry_name,
    std::vector<std::string> &texture_paths);

// Finds the program group of an entry, compared case-insensitively.
ShaderDatabaseEntryStatus
FindShaderDatabaseEntryGroup(const XenonShaderDatabase &database,
                             std::string_view entry_name,
                             const ShaderDatabaseGroup *&group);

bool ParseShaderParameterTextures(std::span<const uint8_t> block,
                                  std::vector<ShaderDatabaseTexture> &textures,
                                  std::string &error);

bool ParseXenonShaderCode(std::span<const uint8_t> code,
                          XenonShaderCode &result, std::string &error);

// FNV-1a of the microcode dwords and literal float bits, in host order.
// Names a shader's computation independently of its database index.
uint64_t HashXenonShaderCode(const XenonShaderCode &code);

} // namespace bfbc2
