#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <unordered_set>
#include <vector>

#include "bfbc2_static_scene.h"

namespace {

// The decoded pixel shader table and slot sets, without level data.
bool CheckDecodedModels() {
  using bfbc2::StaticMaterialModel;
  const bool ok =
      bfbc2::FindLayeredPixelShaderModel(0xdf1c7f553809eb9bULL) ==
          StaticMaterialModel::kWalkwaySnowStones &&
      bfbc2::FindLayeredPixelShaderModel(0xd5051113766ad344ULL) ==
          StaticMaterialModel::kWalkwaySnowStones &&
      bfbc2::FindLayeredPixelShaderModel(0x4fa71422f985ee30ULL) ==
          StaticMaterialModel::kStonesSnowStones &&
      bfbc2::FindLayeredPixelShaderModel(0xcf7ced2126fcf22aULL) ==
          StaticMaterialModel::kStonesSnowStones &&
      // The depth-only program and BuildingBlocks_Main_SnowStones.
      bfbc2::FindLayeredPixelShaderModel(0x89a84bc6eb18bab0ULL) ==
          StaticMaterialModel::kDiffuse &&
      bfbc2::FindLayeredPixelShaderModel(0xe8f84d49b89a1951ULL) ==
          StaticMaterialModel::kDiffuse &&
      !bfbc2::StaticMaterialModelSamplesSlot(
          StaticMaterialModel::kWalkwaySnowStones, 0) &&
      bfbc2::StaticMaterialModelSamplesSlot(
          StaticMaterialModel::kWalkwaySnowStones, 3) &&
      !bfbc2::StaticMaterialModelSamplesSlot(
          StaticMaterialModel::kWalkwaySnowStones, 4) &&
      bfbc2::StaticMaterialModelSamplesSlot(
          StaticMaterialModel::kStonesSnowStones, 4) &&
      !bfbc2::StaticMaterialModelSamplesSlot(StaticMaterialModel::kDiffuse,
                                             1);
  if (!ok) {
    std::fprintf(stderr, "decoded material model table is wrong\n");
  }
  return ok;
}

bool CompleteTexture(const bfbc2::SceneAssetIdentity &identity) {
  return !identity.package_path.empty() && !identity.resource_path.empty() &&
         identity.resource_type == "XenonTexture";
}

} // namespace

int main(int argc, char **argv) {
  if (!CheckDecodedModels()) {
    return 1;
  }
  if (argc < 2 || argc > 4) {
    std::fprintf(stderr,
                 "usage: bfbc2_static_scene_test <merged-level-00.fbrb> "
                 "[instances.csv] [level, default sp_02]\n");
    return 2;
  }

  const std::filesystem::path archive_path = argv[1];
  std::error_code filesystem_error;
  bfbc2::EffectivePackageSource source;
  const std::string level = argc == 4 ? argv[3] : "sp_02";
  source.logical_path = "levels/" + level + "/level-00.fbrb";
  source.host_path = archive_path;
  source.file_size =
      std::filesystem::file_size(archive_path, filesystem_error);
  if (filesystem_error) {
    std::fprintf(stderr, "%s\n", filesystem_error.message().c_str());
    return 1;
  }
  source.last_write_time = static_cast<int64_t>(
      std::filesystem::last_write_time(archive_path, filesystem_error)
          .time_since_epoch()
          .count());
  if (filesystem_error) {
    std::fprintf(stderr, "%s\n", filesystem_error.message().c_str());
    return 1;
  }
  source.revision = 1;
  source.materialized_overlay = true;

  bfbc2::EffectivePackageView view;
  view.revision = 1;
  view.sources.push_back(std::move(source));
  std::vector<bfbc2::StaticSceneInstance> instances;
  bfbc2::StaticSceneLoadStats stats;
  std::string error;
  if (!bfbc2::LoadStaticScene(view, instances, stats, error)) {
    std::fprintf(stderr, "%s\n", error.c_str());
    return 1;
  }
  std::fprintf(stdout,
               "loaded %zu/%zu static instances from %zu groups using %zu "
               "rigid meshes (%zu unresolved, %zu unsupported); resolved "
               "%zu/%zu unique subset materials (%zu layered, %zu "
               "decoded)\n",
               stats.loaded_instance_count, stats.source_instance_count,
               stats.group_count, stats.unique_mesh_count,
               stats.unresolved_blueprint_count,
               stats.unsupported_mesh_count, stats.textured_material_count,
               stats.material_binding_count, stats.layered_material_count,
               stats.decoded_layered_material_count);
  std::fprintf(stdout,
               "scanned %zu MeshData resources (%zu unparsed); %zu draw "
               "signatures are shared with another mesh\n",
               stats.scanned_mesh_count, stats.unparsed_mesh_count,
               stats.shared_signature_count);
  std::fprintf(stdout, "%zu spawn enumerations name a shader set\n",
               stats.spawn_shader_set_count);
  std::unordered_set<std::string> reported_meshes;
  for (const bfbc2::StaticSceneInstance &instance : instances) {
    if (!instance.draw_signatures ||
        !reported_meshes.insert(instance.mesh.resource_path).second) {
      continue;
    }
    for (const bfbc2::StaticDrawSignature &signature :
         *instance.draw_signatures) {
      if (signature.shared) {
        std::fprintf(stdout, "  shared: %s lod %u, %u indices\n",
                     instance.mesh.resource_path.c_str(),
                     unsigned(signature.lod), signature.index_count);
      }
    }
  }
  for (size_t reason = 1;
       reason < static_cast<size_t>(
                    bfbc2::StaticMaterialFallbackReason::kCount);
       ++reason) {
    if (stats.material_fallback_counts[reason] == 0) {
      continue;
    }
    std::fprintf(
        stdout, "  %s: %zu\n",
        bfbc2::StaticMaterialFallbackReasonName(
            static_cast<bfbc2::StaticMaterialFallbackReason>(reason)),
        stats.material_fallback_counts[reason]);
  }
  for (const std::string &diagnostic : stats.material_diagnostics) {
    std::fprintf(stdout, "  diagnostic: %s\n", diagnostic.c_str());
  }
  if (argc >= 3) {
    // One row per loaded instance: mesh path, then the 16 transform floats
    // in the order stored in StaticSceneInstance::transform.
    std::FILE *csv = std::fopen(argv[2], "w");
    if (!csv) {
      std::fprintf(stderr, "cannot write %s\n", argv[2]);
      return 1;
    }
    for (const bfbc2::StaticSceneInstance &instance : instances) {
      std::fprintf(csv, "%s", instance.mesh.resource_path.c_str());
      for (float value : instance.transform) {
        std::fprintf(csv, ",%.6g", value);
      }
      std::fprintf(csv, "\n");
    }
    std::fclose(csv);
    // Same row order: each subset's material status, for checking which
    // placements draw decoded or fallback materials.
    const std::string materials_path = std::string(argv[2]) + ".materials";
    std::FILE *materials = std::fopen(materials_path.c_str(), "w");
    if (!materials) {
      std::fprintf(stderr, "cannot write %s\n", materials_path.c_str());
      return 1;
    }
    for (const bfbc2::StaticSceneInstance &instance : instances) {
      std::fprintf(materials, "%s", instance.mesh.resource_path.c_str());
      if (instance.subset_materials) {
        for (const bfbc2::StaticSubsetMaterial &material :
             *instance.subset_materials) {
          std::fprintf(materials, ",%s=%s", material.subset_name.c_str(),
                       material.decoded_layers()
                           ? bfbc2::StaticMaterialModelName(material.model)
                           : bfbc2::StaticMaterialFallbackReasonName(
                                 material.fallback_reason));
        }
      }
      std::fprintf(materials, "\n");
    }
    std::fclose(materials);
  }
  std::unordered_set<std::string> reported_subsets;
  for (const bfbc2::StaticSceneInstance &instance : instances) {
    if (!instance.subset_materials ||
        instance.subset_materials->empty()) {
      std::fprintf(stderr, "instance has no classified subset materials\n");
      return 1;
    }
    for (const bfbc2::StaticSubsetMaterial &material :
         *instance.subset_materials) {
      const std::string subset_key =
          instance.mesh.resource_path + "|" + material.subset_name;
      if (reported_subsets.insert(subset_key).second) {
        std::fprintf(
            stdout, "  subset %s: '%s' -> %s%s%s%s%s%s\n",
            instance.mesh.resource_path.c_str(),
            material.subset_name.c_str(),
            bfbc2::StaticMaterialFallbackReasonName(
                material.fallback_reason),
            material.textured() ? " " : "",
            material.diffuse_texture.resource_path.c_str(),
            material.layered ? " (layered)" : "",
            material.decoded_layers() ? " model " : "",
            material.decoded_layers()
                ? bfbc2::StaticMaterialModelName(material.model)
                : "");
        if (material.decoded_layers()) {
          for (size_t slot = 1; slot <= material.layer_textures.size();
               ++slot) {
            if (!material.layer_textures[slot - 1].resource_path.empty()) {
              std::fprintf(
                  stdout, "    slot %zu: %s\n", slot,
                  material.layer_textures[slot - 1].resource_path.c_str());
            }
          }
        }
      }
      if (material.decoded_layers()) {
        for (size_t slot = 1; slot <= material.layer_textures.size();
             ++slot) {
          if (bfbc2::StaticMaterialModelSamplesSlot(material.model,
                                                    uint32_t(slot)) !=
              CompleteTexture(material.layer_textures[slot - 1])) {
            std::fprintf(stderr,
                         "decoded subset has a wrong layer texture set\n");
            return 1;
          }
        }
      }
      if (material.textured() &&
          !CompleteTexture(material.diffuse_texture)) {
        std::fprintf(stderr,
                     "textured subset has an incomplete texture identity\n");
        return 1;
      }
    }
  }
  return (level != "sp_02" || stats.group_count == 3) &&
                 stats.loaded_instance_count != 0 &&
                 stats.loaded_instance_count == instances.size() &&
                 stats.material_binding_count != 0 &&
                 stats.textured_material_count != 0
             ? 0
             : 1;
}
