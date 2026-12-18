#include <array>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <vector>

#include "bfbc2_mesh_data.h"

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

// One triangle. Stride 8 is position only; stride 32 is the BuildingBlocks
// layout, whose FLOAT16_2 at offset 20 is 0.5 and at offset 28 is 2.0.
std::vector<uint8_t> MakeMesh(bool with_extra, uint8_t stride = 8) {
  std::vector<uint8_t> bytes;
  AppendU32(bytes, 0);
  AppendU16(bytes, 0);
  bytes.push_back(1);
  const std::string name = "opaque";
  bytes.insert(bytes.end(), name.begin(), name.end());
  bytes.push_back(0);
  AppendU32(bytes, 1);
  AppendU32(bytes, 3);
  AppendU32(bytes, 0);
  AppendU32(bytes, 0);
  bytes.push_back(stride);
  bytes.push_back(3);
  bytes.push_back(0);
  bytes.push_back(0);
  AppendU16(bytes, 0);
  if (with_extra) {
    bytes.push_back(0xA5);
  }
  bytes.insert(bytes.end(), 28, 0xCC);
  const std::array<uint16_t, 12> vertices{
      0x3C00, 0x0000, 0x0000, 0x3C00,
      0x0000, 0x3C00, 0x0000, 0x3C00,
      0x0000, 0x0000, 0x3C00, 0x3C00,
  };
  for (size_t vertex = 0; vertex < 3; ++vertex) {
    for (size_t component = 0; component < 4; ++component) {
      AppendU16(bytes, vertices[vertex * 4 + component]);
    }
    for (size_t offset = 8; offset < stride; offset += 4) {
      const uint16_t value =
          offset == 20 ? 0x3800 : offset == 28 ? 0x4000 : 0x0000;
      AppendU16(bytes, value);
      AppendU16(bytes, value);
    }
  }
  AppendU16(bytes, 0);
  AppendU16(bytes, 1);
  AppendU16(bytes, 2);
  return bytes;
}

bool Run() {
  std::string error = "stale";
  bfbc2::MeshDataDocument mesh;
  const auto with_extra = MakeMesh(true);
  CHECK(bfbc2::ParseXenonMeshData(with_extra, mesh, error));
  CHECK(error.empty());
  CHECK(mesh.mesh_type == 0);
  CHECK(mesh.subset_extra_size == 1);
  CHECK(mesh.subsets.size() == 1);
  CHECK(mesh.subsets[0].name == "opaque");
  CHECK(mesh.subsets[0].primitive_count == 1);
  CHECK(mesh.subsets[0].vertex_count == 3);
  CHECK(mesh.subsets[0].vertex_stride == 8);
  CHECK(mesh.subsets[0].primitive_type == 3);
  CHECK(mesh.subsets[0].bone_ids.empty());
  CHECK(mesh.subsets[0].extra_bytes == std::vector<uint8_t>{0xA5});
  CHECK(mesh.vertex_data_size == 24);
  CHECK(mesh.index_data_size == 6);
  CHECK(mesh.trailing_padding_size == 0);
  CHECK(mesh.subsets[0].vertex_data_offset == mesh.data_offset);
  CHECK(mesh.subsets[0].index_data_offset == mesh.data_offset + 24);

  bfbc2::StaticMesh decoded;
  bfbc2::StaticMeshDecodeStatus decode_status;
  CHECK(bfbc2::DecodeXenonStaticMesh(with_extra, mesh, decoded, error,
                                     &decode_status));
  CHECK(decode_status == bfbc2::StaticMeshDecodeStatus::kSuccess);
  CHECK(decoded.subsets.size() == 1);
  CHECK(decoded.subsets[0].vertices.size() == 3);
  CHECK(!decoded.subsets[0].has_texcoords);
  CHECK(!decoded.subsets[0].has_texcoord1);
  CHECK(decoded.subsets[0].vertices[0].position[0] == 1.0f);
  CHECK(decoded.subsets[0].vertices[1].position[1] == 1.0f);
  CHECK(decoded.subsets[0].vertices[2].position[2] == 1.0f);
  CHECK(decoded.subsets[0].indices == std::vector<uint16_t>({0, 1, 2}));

  bfbc2::MeshCoordinatePolicy coordinate_policy;
  coordinate_policy.source_axis = {0, 2, 1};
  coordinate_policy.axis_sign = {1.0f, -1.0f, 1.0f};
  coordinate_policy.reverse_winding = true;
  CHECK(bfbc2::DecodeXenonStaticMesh(with_extra, mesh, decoded, error,
                                     &decode_status, coordinate_policy));
  const std::array<float, 3> transformed_y{0.0f, 0.0f, 1.0f};
  const std::array<float, 3> transformed_z{0.0f, -1.0f, 0.0f};
  CHECK(decoded.subsets[0].vertices[1].position == transformed_y);
  CHECK(decoded.subsets[0].vertices[2].position == transformed_z);
  CHECK(decoded.subsets[0].indices == std::vector<uint16_t>({0, 2, 1}));

  auto invalid_index = with_extra;
  invalid_index[invalid_index.size() - 1] = 3;
  CHECK(!bfbc2::DecodeXenonStaticMesh(invalid_index, mesh, decoded, error,
                                      &decode_status));
  CHECK(decode_status == bfbc2::StaticMeshDecodeStatus::kMalformed);
  CHECK(error.find("index") != std::string::npos);

  const auto building_block = MakeMesh(false, 32);
  CHECK(bfbc2::ParseXenonMeshData(building_block, mesh, error));
  CHECK(bfbc2::DecodeXenonStaticMesh(building_block, mesh, decoded, error));
  CHECK(decoded.subsets[0].has_texcoords);
  CHECK(decoded.subsets[0].has_texcoord1);
  const std::array<float, 2> tiling{2.0f, 2.0f};
  const std::array<float, 2> occlusion{0.5f, 0.5f};
  CHECK(decoded.subsets[0].vertices[2].texcoord == tiling);
  CHECK(decoded.subsets[0].vertices[2].texcoord1 == occlusion);
  CHECK(decoded.subsets[0].vertices[2].position[2] == 1.0f);

  const auto without_extra = MakeMesh(false);
  CHECK(bfbc2::ParseXenonMeshData(without_extra, mesh, error));
  CHECK(mesh.subset_extra_size == 0);
  CHECK(mesh.subsets[0].extra_bytes.empty());

  auto truncated_name = with_extra;
  truncated_name.resize(10);
  CHECK(!bfbc2::ParseXenonMeshData(truncated_name, mesh, error));
  CHECK(error.find("name") != std::string::npos);

  auto bad_size = with_extra;
  bad_size.pop_back();
  bad_size.pop_back();
  CHECK(!bfbc2::ParseXenonMeshData(bad_size, mesh, error));
  CHECK(error.find("layout") != std::string::npos);

  bfbc2::MeshDataLimits limits;
  limits.maximum_vertices = 2;
  CHECK(!bfbc2::ParseXenonMeshData(with_extra, mesh, error, limits));
  CHECK(error.find("vertex count") != std::string::npos);
  return true;
}

} // namespace

int main() { return Run() ? 0 : 1; }
