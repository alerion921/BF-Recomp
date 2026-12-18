// bfbc2_recomp - ReXGlue Recompiled Project

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "bfbc2_package_manifest.h"
#include "bfbc2_scene_snapshot.h"

namespace bfbc2 {

struct StaticSceneLoadStats {
  size_t group_count = 0;
  size_t source_instance_count = 0;
  size_t loaded_instance_count = 0;
  size_t unresolved_blueprint_count = 0;
  size_t unsupported_mesh_count = 0;
  size_t unique_mesh_count = 0;
  // MeshData resources in the level archive scanned for index data that
  // placed meshes share with other meshes, and the shared signatures found.
  size_t scanned_mesh_count = 0;
  size_t unparsed_mesh_count = 0;
  size_t shared_signature_count = 0;
  // Static-group spawn enumerations whose placement names a shader set.
  size_t spawn_shader_set_count = 0;
  size_t material_binding_count = 0;
  size_t textured_material_count = 0;
  // Textured subsets whose material blends several layers, so the selected
  // base layer approximates it.
  size_t layered_material_count = 0;
  // Layered subsets whose shader is a decoded model with resolved layers.
  size_t decoded_layered_material_count = 0;
  std::array<size_t, static_cast<size_t>(
                         StaticMaterialFallbackReason::kCount)>
      material_fallback_counts{};
  std::vector<std::string> material_diagnostics;
  std::string package_path;
};

const char *StaticMaterialFallbackReasonName(
    StaticMaterialFallbackReason reason);

// The decoded model of a lit pixel shader, by HashXenonShaderCode, or
// kDiffuse when it has not been decoded.
StaticMaterialModel FindLayeredPixelShaderModel(uint64_t pixel_shader_hash);
// Whether a layered model samples a layer texture at guest sampler slot
// `slot` (1-4).
bool StaticMaterialModelSamplesSlot(StaticMaterialModel model, uint32_t slot);
const char *StaticMaterialModelName(StaticMaterialModel model);

bool LoadStaticScene(const EffectivePackageView &package_view,
                     std::vector<StaticSceneInstance> &instances,
                     StaticSceneLoadStats &stats, std::string &error);

} // namespace bfbc2
