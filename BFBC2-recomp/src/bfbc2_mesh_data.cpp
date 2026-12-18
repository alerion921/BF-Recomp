// bfbc2_recomp - ReXGlue Recompiled Project

#include "bfbc2_mesh_data.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <string_view>

namespace bfbc2 {
namespace {

uint16_t LoadU16BigEndian(std::span<const uint8_t> input, size_t offset) {
  return static_cast<uint16_t>(
      (static_cast<uint16_t>(input[offset]) << 8) |
      static_cast<uint16_t>(input[offset + 1]));
}

uint32_t LoadU32BigEndian(std::span<const uint8_t> input, size_t offset) {
  return (static_cast<uint32_t>(input[offset]) << 24) |
         (static_cast<uint32_t>(input[offset + 1]) << 16) |
         (static_cast<uint32_t>(input[offset + 2]) << 8) |
         static_cast<uint32_t>(input[offset + 3]);
}

bool AddProduct(uint64_t base, uint64_t count, uint64_t stride,
                uint64_t &result) {
  if (count != 0 &&
      stride > (std::numeric_limits<uint64_t>::max() - base) / count) {
    return false;
  }
  result = base + count * stride;
  return true;
}

float DecodeHalf(uint16_t value) {
  const uint32_t sign = static_cast<uint32_t>(value & 0x8000) << 16;
  uint32_t exponent = (value >> 10) & 0x1F;
  uint32_t mantissa = value & 0x03FF;
  uint32_t bits = 0;
  if (exponent == 0) {
    if (mantissa == 0) {
      bits = sign;
    } else {
      uint32_t shift = 0;
      while ((mantissa & 0x0400) == 0) {
        mantissa <<= 1;
        ++shift;
      }
      mantissa &= 0x03FF;
      bits = sign | ((113 - shift) << 23) | (mantissa << 13);
    }
  } else if (exponent == 0x1F) {
    bits = sign | 0x7F800000 | (mantissa << 13);
  } else {
    bits = sign | ((exponent + 112) << 23) | (mantissa << 13);
  }
  return std::bit_cast<float>(bits);
}

} // namespace

bool ParseXenonMeshData(std::span<const uint8_t> input,
                        MeshDataDocument &document, std::string &error,
                        const MeshDataLimits &limits,
                        MeshDataParseStatus *status) {
  document = {};
  error.clear();
  if (status) {
    *status = MeshDataParseStatus::kMalformed;
  }
  if (input.size() < 7) {
    error = "MeshData header is truncated";
    return false;
  }

  document.mesh_type = LoadU32BigEndian(input, 0);
  document.unknown = LoadU16BigEndian(input, 4);
  const size_t subset_count = input[6];
  if (subset_count > limits.maximum_subsets) {
    error = "MeshData subset count exceeds the configured limit";
    return false;
  }

  document.subsets.reserve(subset_count);
  size_t cursor = 7;
  uint64_t vertex_data_size = 0;
  uint64_t index_data_size = 0;
  uint64_t total_vertices = 0;
  uint64_t total_indices = 0;
  for (size_t subset_index = 0; subset_index < subset_count;
       ++subset_index) {
    const size_t name_start = cursor;
    const size_t name_limit =
        std::min(input.size(), name_start + limits.maximum_subset_name_size + 1);
    while (cursor < name_limit && input[cursor] != 0) {
      ++cursor;
    }
    if (cursor == name_limit) {
      error = cursor == input.size()
                  ? "MeshData subset name is unterminated"
                  : "MeshData subset name exceeds the configured limit";
      return false;
    }

    MeshDataSubset subset;
    subset.name.assign(
        reinterpret_cast<const char *>(input.data() + name_start),
        cursor - name_start);
    ++cursor;
    if (input.size() - cursor < 22) {
      error = "MeshData subset header is truncated";
      return false;
    }

    subset.primitive_count = LoadU32BigEndian(input, cursor);
    subset.vertex_count = LoadU32BigEndian(input, cursor + 4);
    subset.index_offset = LoadU32BigEndian(input, cursor + 8);
    subset.vertex_offset = LoadU32BigEndian(input, cursor + 12);
    subset.vertex_stride = input[cursor + 16];
    subset.primitive_type = input[cursor + 17];
    subset.bones_per_vertex = input[cursor + 18];
    subset.bone_count = input[cursor + 19];
    subset.secondary_count = LoadU16BigEndian(input, cursor + 20);
    cursor += 22;

    const size_t bone_bytes = static_cast<size_t>(subset.bone_count) * 2;
    if (bone_bytes > input.size() - cursor) {
      error = "MeshData bone table is truncated";
      return false;
    }
    subset.bone_ids.reserve(subset.bone_count);
    for (size_t bone_index = 0; bone_index < subset.bone_count;
         ++bone_index) {
      subset.bone_ids.push_back(LoadU16BigEndian(input, cursor));
      cursor += 2;
    }

    uint64_t subset_vertex_end = 0;
    if (!AddProduct(subset.vertex_offset, subset.vertex_count,
                    subset.vertex_stride, subset_vertex_end)) {
      error = "MeshData vertex range overflows";
      return false;
    }
    uint64_t subset_index_count = 0;
    switch (subset.primitive_type) {
    case 3:
      subset_index_count =
          static_cast<uint64_t>(subset.primitive_count) * 3;
      break;
    case 5:
      subset_index_count =
          subset.primitive_count == 0
              ? 0
              : static_cast<uint64_t>(subset.primitive_count) + 2;
      break;
    default:
      if (status) {
        *status = MeshDataParseStatus::kUnsupported;
      }
      error = "MeshData uses unsupported primitive type " +
              std::to_string(subset.primitive_type);
      return false;
    }
    uint64_t subset_index_end = 0;
    if (!AddProduct(subset.index_offset, subset_index_count, 1,
                    subset_index_end) ||
        !AddProduct(0, subset_index_end, 2, subset_index_end)) {
      error = "MeshData index range overflows";
      return false;
    }
    if (subset.vertex_count > limits.maximum_vertices - total_vertices) {
      error = "MeshData vertex count exceeds the configured limit";
      return false;
    }
    total_vertices += subset.vertex_count;
    if (subset_index_count > limits.maximum_indices - total_indices) {
      error = "MeshData index count exceeds the configured limit";
      return false;
    }
    total_indices += subset_index_count;
    vertex_data_size = std::max(vertex_data_size, subset_vertex_end);
    index_data_size = std::max(index_data_size, subset_index_end);
    document.subsets.push_back(std::move(subset));
  }

  const uint64_t data_size = vertex_data_size + index_data_size;
  if (data_size > input.size()) {
    error = "MeshData vertex and index regions exceed the resource "
            "(header=" +
            std::to_string(cursor) + ", subsets=" +
            std::to_string(subset_count) + ", vertices=" +
            std::to_string(vertex_data_size) + ", indices=" +
            std::to_string(index_data_size) + ", resource=" +
            std::to_string(input.size()) + ", primitives=";
    for (size_t i = 0; i < document.subsets.size(); ++i) {
      if (i != 0) {
        error += ",";
      }
      error += std::to_string(document.subsets[i].primitive_type) + ":" +
               std::to_string(document.subsets[i].primitive_count) + "@" +
               std::to_string(document.subsets[i].index_offset);
    }
    error += ")";
    return false;
  }
  const auto layout_matches = [&](size_t subset_extra_size,
                                  size_t &data_offset,
                                  size_t &trailing_padding_size) {
    const size_t extras_size = subset_extra_size * subset_count;
    if (extras_size > input.size() - cursor ||
        28 > input.size() - cursor - extras_size) {
      return false;
    }
    data_offset = cursor + extras_size + 28;
    if (data_size > input.size() - data_offset) {
      return false;
    }
    trailing_padding_size =
        input.size() - data_offset - static_cast<size_t>(data_size);
    if (trailing_padding_size > 15) {
      return false;
    }
    return std::all_of(input.end() - trailing_padding_size, input.end(),
                       [](uint8_t value) { return value == 0; });
  };

  size_t selected_extra_size = 0;
  size_t selected_data_offset = 0;
  size_t selected_padding_size = 0;
  bool found_layout = false;
  bool ambiguous_layout = false;
  for (size_t extra_size = 0; extra_size <= 2; ++extra_size) {
    size_t candidate_data_offset = 0;
    size_t candidate_padding_size = 0;
    if (!layout_matches(extra_size, candidate_data_offset,
                        candidate_padding_size)) {
      continue;
    }
    if (!found_layout || candidate_padding_size < selected_padding_size) {
      selected_extra_size = extra_size;
      selected_data_offset = candidate_data_offset;
      selected_padding_size = candidate_padding_size;
      found_layout = true;
      ambiguous_layout = false;
    } else if (candidate_padding_size == selected_padding_size &&
               candidate_data_offset != selected_data_offset) {
      ambiguous_layout = true;
    }
  }
  if (!found_layout) {
    if (status) {
      *status = MeshDataParseStatus::kUnsupported;
    }
    error = "MeshData header layout does not match the resource size "
            "(mesh_type=" +
            std::to_string(document.mesh_type) + ", unknown=" +
            std::to_string(document.unknown) + ", header=" +
            std::to_string(cursor) + ", subsets=" +
            std::to_string(subset_count) + ", vertices=" +
            std::to_string(vertex_data_size) + ", indices=" +
            std::to_string(index_data_size) + ", resource=" +
            std::to_string(input.size()) + ", strides=";
    for (size_t i = 0; i < document.subsets.size(); ++i) {
      if (i != 0) {
        error += ",";
      }
      error += std::to_string(document.subsets[i].vertex_stride);
    }
    error += ")";
    return false;
  }
  if (ambiguous_layout) {
    if (status) {
      *status = MeshDataParseStatus::kUnsupported;
    }
    error = "MeshData subset-extra layout is ambiguous";
    return false;
  }

  document.subset_extra_size = selected_extra_size;
  document.data_offset = selected_data_offset;
  document.trailing_padding_size = selected_padding_size;
  if (selected_extra_size != 0) {
    for (auto &subset : document.subsets) {
      subset.extra_bytes.assign(input.begin() + cursor,
                                input.begin() + cursor + selected_extra_size);
      cursor += selected_extra_size;
    }
  }
  std::copy_n(input.begin() + cursor, document.unknown_block.size(),
              document.unknown_block.begin());
  document.vertex_data_size = static_cast<size_t>(vertex_data_size);
  document.index_data_size = static_cast<size_t>(index_data_size);

  for (auto &subset : document.subsets) {
    subset.vertex_data_offset =
        document.data_offset + static_cast<size_t>(subset.vertex_offset);
    subset.index_data_offset =
        document.data_offset + document.vertex_data_size +
        static_cast<size_t>(subset.index_offset) * 2;
  }
  if (status) {
    *status = MeshDataParseStatus::kSuccess;
  }
  return true;
}

bool DecodeXenonStaticMesh(std::span<const uint8_t> input,
                           const MeshDataDocument &document,
                           StaticMesh &mesh, std::string &error,
                           StaticMeshDecodeStatus *status,
                           const MeshCoordinatePolicy &coordinate_policy) {
  mesh = {};
  error.clear();
  if (status) {
    *status = StaticMeshDecodeStatus::kMalformed;
  }
  if (document.mesh_type != 0 || document.unknown != 0) {
    if (status) {
      *status = StaticMeshDecodeStatus::kUnsupported;
    }
    error = "MeshData is not an observed rigid static mesh";
    return false;
  }
  std::array<bool, 3> used_axes{};
  for (size_t axis = 0; axis < coordinate_policy.source_axis.size(); ++axis) {
    const uint8_t source_axis = coordinate_policy.source_axis[axis];
    if (source_axis >= used_axes.size() || used_axes[source_axis] ||
        (coordinate_policy.axis_sign[axis] != 1.0f &&
         coordinate_policy.axis_sign[axis] != -1.0f)) {
      error = "MeshData coordinate policy is invalid";
      return false;
    }
    used_axes[source_axis] = true;
  }

  mesh.subsets.reserve(document.subsets.size());
  for (const auto &source : document.subsets) {
    if (source.primitive_type != 3 || source.bones_per_vertex != 0 ||
        source.bone_count != 0) {
      if (status) {
        *status = StaticMeshDecodeStatus::kUnsupported;
      }
      error = "MeshData subset is not an observed rigid triangle list";
      return false;
    }
    if (source.vertex_stride < 8) {
      if (status) {
        *status = StaticMeshDecodeStatus::kUnsupported;
      }
      error = "MeshData rigid vertex stride is unsupported";
      return false;
    }

    const uint64_t vertex_bytes =
        static_cast<uint64_t>(source.vertex_count) * source.vertex_stride;
    const uint64_t index_count =
        static_cast<uint64_t>(source.primitive_count) * 3;
    const uint64_t index_bytes = index_count * 2;
    if (source.vertex_data_offset > input.size() ||
        vertex_bytes > input.size() - source.vertex_data_offset ||
        source.index_data_offset > input.size() ||
        index_bytes > input.size() - source.index_data_offset) {
      error = "MeshData decoded subset range exceeds the resource";
      return false;
    }

    StaticMeshSubset subset;
    subset.name = source.name;
    subset.has_texcoords = source.vertex_stride >= 12;
    subset.has_texcoord1 =
        source.vertex_stride == kStaticMeshTexcoord1Stride;
    subset.vertices.reserve(source.vertex_count);
    for (size_t vertex_index = 0; vertex_index < source.vertex_count;
         ++vertex_index) {
      const size_t offset =
          source.vertex_data_offset + vertex_index * source.vertex_stride;
      StaticMeshVertex vertex;
      std::array<float, 3> source_position{};
      for (size_t component = 0; component < vertex.position.size();
           ++component) {
        source_position[component] =
            DecodeHalf(LoadU16BigEndian(input, offset + component * 2));
        if (!std::isfinite(source_position[component])) {
          error = "MeshData contains a non-finite rigid position";
          return false;
        }
      }
      for (size_t component = 0; component < vertex.position.size();
           ++component) {
        vertex.position[component] =
            source_position[coordinate_policy.source_axis[component]] *
            coordinate_policy.axis_sign[component];
      }
      if (subset.has_texcoords) {
        const size_t texcoord_offset = offset + source.vertex_stride - 4;
        vertex.texcoord[0] =
            DecodeHalf(LoadU16BigEndian(input, texcoord_offset));
        vertex.texcoord[1] =
            DecodeHalf(LoadU16BigEndian(input, texcoord_offset + 2));
        if (!std::isfinite(vertex.texcoord[0]) ||
            !std::isfinite(vertex.texcoord[1])) {
          error = "MeshData contains a non-finite rigid texture coordinate";
          return false;
        }
        if (coordinate_policy.flip_texture_v) {
          vertex.texcoord[1] = 1.0f - vertex.texcoord[1];
        }
      }
      if (subset.has_texcoord1) {
        const size_t texcoord_offset = offset + kStaticMeshTexcoord1Offset;
        vertex.texcoord1[0] =
            DecodeHalf(LoadU16BigEndian(input, texcoord_offset));
        vertex.texcoord1[1] =
            DecodeHalf(LoadU16BigEndian(input, texcoord_offset + 2));
        if (!std::isfinite(vertex.texcoord1[0]) ||
            !std::isfinite(vertex.texcoord1[1])) {
          error = "MeshData contains a non-finite rigid texture coordinate";
          return false;
        }
        if (coordinate_policy.flip_texture_v) {
          vertex.texcoord1[1] = 1.0f - vertex.texcoord1[1];
        }
      }
      subset.vertices.push_back(vertex);
    }

    subset.indices.reserve(static_cast<size_t>(index_count));
    for (size_t index = 0; index < index_count; ++index) {
      const uint16_t value = LoadU16BigEndian(
          input, source.index_data_offset + index * 2);
      if (value >= source.vertex_count) {
        error = "MeshData rigid index exceeds its subset vertex count";
        return false;
      }
      subset.indices.push_back(value);
    }
    if (coordinate_policy.reverse_winding) {
      for (size_t index = 0; index < subset.indices.size(); index += 3) {
        std::swap(subset.indices[index + 1], subset.indices[index + 2]);
      }
    }
    mesh.subsets.push_back(std::move(subset));
  }

  if (status) {
    *status = StaticMeshDecodeStatus::kSuccess;
  }
  return true;
}

} // namespace bfbc2
