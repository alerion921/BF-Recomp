// bfbc2_recomp - ReXGlue Recompiled Project

#ifndef BFBC2_MESH_DATA_H_
#define BFBC2_MESH_DATA_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace bfbc2 {

struct MeshDataLimits {
  size_t maximum_subsets = 255;
  size_t maximum_subset_name_size = 1024;
  uint64_t maximum_vertices = 16 * 1024 * 1024;
  uint64_t maximum_indices = 48 * 1024 * 1024;
};

struct MeshDataSubset {
  std::string name;
  uint32_t primitive_count = 0;
  uint32_t vertex_count = 0;
  uint32_t index_offset = 0;
  uint32_t vertex_offset = 0;
  uint8_t vertex_stride = 0;
  uint8_t primitive_type = 0;
  uint8_t bones_per_vertex = 0;
  uint8_t bone_count = 0;
  uint16_t secondary_count = 0;
  std::vector<uint16_t> bone_ids;
  std::vector<uint8_t> extra_bytes;
  size_t vertex_data_offset = 0;
  size_t index_data_offset = 0;
};

struct MeshDataDocument {
  uint32_t mesh_type = 0;
  uint16_t unknown = 0;
  size_t subset_extra_size = 0;
  std::array<uint8_t, 28> unknown_block{};
  size_t data_offset = 0;
  size_t vertex_data_size = 0;
  size_t index_data_size = 0;
  size_t trailing_padding_size = 0;
  std::vector<MeshDataSubset> subsets;
};

enum class MeshDataParseStatus {
  kSuccess,
  kMalformed,
  kUnsupported,
};

struct StaticMeshVertex {
  std::array<float, 3> position{};
  // The last FLOAT16_2 of the vertex: BFBC2's tiling texture coordinates.
  std::array<float, 2> texcoord{};
  // The FLOAT16_2 at offset 20 of the 32-byte rigid layout (TEXCOORD usage
  // index 4), which BuildingBlocks materials sample their occlusion map
  // with. Zero in other layouts.
  std::array<float, 2> texcoord1{};
};

// Vertex stride and offset of StaticMeshVertex::texcoord1.
inline constexpr uint8_t kStaticMeshTexcoord1Stride = 32;
inline constexpr uint8_t kStaticMeshTexcoord1Offset = 20;

struct StaticMeshSubset {
  std::string name;
  bool has_texcoords = false;
  bool has_texcoord1 = false;
  std::vector<StaticMeshVertex> vertices;
  std::vector<uint16_t> indices;
};

struct StaticMesh {
  std::vector<StaticMeshSubset> subsets;
};

struct MeshCoordinatePolicy {
  std::array<uint8_t, 3> source_axis{0, 1, 2};
  std::array<float, 3> axis_sign{1.0f, 1.0f, 1.0f};
  bool reverse_winding = false;
  bool flip_texture_v = false;
};

enum class StaticMeshDecodeStatus {
  kSuccess,
  kMalformed,
  kUnsupported,
};

bool ParseXenonMeshData(std::span<const uint8_t> input,
                        MeshDataDocument &document, std::string &error,
                        const MeshDataLimits &limits = {},
                        MeshDataParseStatus *status = nullptr);
bool DecodeXenonStaticMesh(std::span<const uint8_t> input,
                           const MeshDataDocument &document,
                           StaticMesh &mesh, std::string &error,
                           StaticMeshDecodeStatus *status = nullptr,
                           const MeshCoordinatePolicy &coordinate_policy = {});

} // namespace bfbc2

#endif // BFBC2_MESH_DATA_H_
