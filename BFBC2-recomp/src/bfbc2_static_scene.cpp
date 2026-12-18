// bfbc2_recomp - ReXGlue Recompiled Project

#include "bfbc2_static_scene.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "bfbc2_dbx.h"
#include "bfbc2_draw_coverage.h"
#include "bfbc2_fbrb.h"
#include "bfbc2_mesh_data.h"
#include "bfbc2_shader_database.h"

namespace bfbc2 {
namespace {

struct VisualMesh {
  std::string resource_path;
  std::string material_path;
  uint64_t payload_identity = 0;
  std::shared_ptr<const std::vector<StaticSubsetMaterial>> subset_materials;
  std::shared_ptr<const std::vector<StaticDrawSignature>> draw_signatures;
};

// Signatures of every subset's raw index data, for matching guest draws.
void AppendDrawSignatures(std::span<const uint8_t> mesh_bytes,
                          const MeshDataDocument &document, uint8_t lod,
                          std::vector<StaticDrawSignature> &signatures) {
  for (const MeshDataSubset &subset : document.subsets) {
    uint64_t index_count = 0;
    if (subset.primitive_type == 3) {
      index_count = uint64_t(subset.primitive_count) * 3;
    } else if (subset.primitive_type == 5 && subset.primitive_count != 0) {
      index_count = uint64_t(subset.primitive_count) + 2;
    }
    // ParseXenonMeshData validated the index range against the resource.
    if (index_count == 0 || index_count > UINT32_MAX) {
      continue;
    }
    StaticDrawSignature signature;
    signature.index_count = uint32_t(index_count);
    signature.index_hash = HashIndexData(mesh_bytes.subspan(
        subset.index_data_offset, size_t(index_count) * 2));
    signature.lod = lod;
    signatures.push_back(signature);
  }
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

bool EndsWith(std::string_view value, std::string_view suffix) {
  return value.size() >= suffix.size() &&
         value.substr(value.size() - suffix.size()) == suffix;
}

uint32_t LoadU32BigEndian(std::span<const uint8_t> bytes, size_t offset) {
  return (uint32_t(bytes[offset]) << 24) |
         (uint32_t(bytes[offset + 1]) << 16) |
         (uint32_t(bytes[offset + 2]) << 8) |
         uint32_t(bytes[offset + 3]);
}

float LoadFloatBigEndian(std::span<const uint8_t> bytes, size_t offset) {
  return std::bit_cast<float>(LoadU32BigEndian(bytes, offset));
}

uint64_t HashBytes(std::span<const uint8_t> bytes) {
  uint64_t hash = 14695981039346656037ULL;
  constexpr uint64_t kFnvPrime = 1099511628211ULL;
  for (const uint8_t byte : bytes) {
    hash ^= byte;
    hash *= kFnvPrime;
  }
  return hash;
}

std::string_view Attribute(const DbxDocument &document, const DbxNode &node,
                           std::string_view name) {
  const DbxAttribute *attribute = document.FindAttribute(node, name);
  return attribute ? document.String(attribute->value_index)
                   : std::string_view{};
}

const DbxNode *FindInstance(const DbxDocument &document,
                            std::string_view type) {
  const auto match = std::find_if(
      document.nodes.begin(), document.nodes.end(), [&](const DbxNode &node) {
        return document.String(node.tag_index) == "instance" &&
               Attribute(document, node, "type") == type;
      });
  return match == document.nodes.end() ? nullptr : &*match;
}

const DbxNode *FindNamedChild(const DbxDocument &document,
                              const DbxNode &parent,
                              std::string_view tag,
                              std::string_view name) {
  const auto *container = std::get_if<DbxContainerValue>(&parent.value);
  if (!container) {
    return nullptr;
  }
  for (uint32_t child_index : container->children) {
    const DbxNode &child = document.nodes[child_index];
    if (document.String(child.tag_index) == tag &&
        Attribute(document, child, "name") == name) {
      return &child;
    }
  }
  return nullptr;
}

std::string_view TextValue(const DbxDocument &document,
                           const DbxNode &node) {
  const auto *text = std::get_if<DbxTextValue>(&node.value);
  return text ? document.String(text->string_index) : std::string_view{};
}

const FbrbEntry *FindEntry(
    const FbrbArchive &archive,
    const std::unordered_map<std::string, size_t> &entry_indices,
    std::string_view path) {
  const auto entry = entry_indices.find(FoldPath(path));
  return entry == entry_indices.end() ? nullptr
                                      : &archive.entries[entry->second];
}

std::span<const uint8_t> EntryBytes(std::span<const uint8_t> payload,
                                    const FbrbEntry &entry) {
  return payload.subspan(entry.payload_offset, entry.payload_size);
}

bool ParseEntryDbx(std::span<const uint8_t> payload, const FbrbEntry &entry,
                   DbxDocument &document, std::string &error) {
  if (!ParseDbx(EntryBytes(payload, entry), document, error)) {
    error = "cannot parse DBX '" + entry.path + "': " + error;
    return false;
  }
  return true;
}

struct IndexedPackage {
  bool attempted = false;
  bool readable = false;
  FbrbArchive archive;
  std::unordered_map<std::string, size_t> entries;
};

class StaticMaterialResolver {
public:
  StaticMaterialResolver(
      const EffectivePackageView &package_view,
      const EffectivePackageSource &selected_source,
      const FbrbArchive &selected_archive,
      std::span<const uint8_t> selected_payload,
      const std::unordered_map<std::string, size_t> &selected_entries,
      StaticSceneLoadStats &stats)
      : package_view_(package_view), selected_source_(selected_source),
        selected_archive_(selected_archive),
        selected_payload_(selected_payload),
        selected_entries_(selected_entries), stats_(stats),
        package_indices_(package_view.sources.size()) {}

  bool Initialize(std::string &error) {
    const std::string level_directory =
        std::filesystem::path(selected_source_.logical_path)
            .parent_path()
            .generic_string();
    const FbrbEntry *shader_database_entry =
        FindEntry(selected_archive_, selected_entries_,
                  level_directory + "/shaders/Single.res");
    if (!shader_database_entry) {
      stats_.material_diagnostics.push_back(
          "selected level package has no shaders/Single.res; all static "
          "materials use diagnostic fallback");
      return true;
    }
    if (FoldPath(shader_database_entry->resource_type) !=
        "dx9shaderdatabase") {
      error = "selected level shader database has resource type '" +
              shader_database_entry->resource_type + "'";
      return false;
    }
    const std::span<const uint8_t> bytes =
        EntryBytes(selected_payload_, *shader_database_entry);
    if (!ParseXenonShaderDatabase(bytes, shader_database_, error)) {
      error = "cannot parse shader database '" +
              shader_database_entry->path + "': " + error;
      return false;
    }
    shader_database_available_ = true;
    return true;
  }

  std::shared_ptr<const std::vector<StaticSubsetMaterial>>
  Resolve(std::string_view mesh_partition,
          const FbrbEntry *material_entry,
          const MeshDataDocument &mesh_document,
          std::string_view shader_set_partition = {}) {
    // A placement may name its shader set (StaticModelGroupMemberData
    // SpawnDatas MeshShaderSet); otherwise the best resolvable set is used.
    const std::string cache_key =
        FoldPath(std::string(mesh_partition) + "|" +
                 (material_entry ? material_entry->path : std::string{}) +
                 "|" + std::string(shader_set_partition));
    const auto cached = material_cache_.find(cache_key);
    if (cached != material_cache_.end()) {
      return cached->second;
    }

    auto materials =
        std::make_shared<std::vector<StaticSubsetMaterial>>();
    materials->reserve(mesh_document.subsets.size());
    for (const MeshDataSubset &subset : mesh_document.subsets) {
      StaticSubsetMaterial material;
      material.subset_name = subset.name;
      if (EndsWith(FoldPath(subset.name), "_zonly")) {
        material.fallback_reason =
            StaticMaterialFallbackReason::kDepthOnlySubset;
      } else {
        material.fallback_reason =
            subset.vertex_stride >= 12
                ? StaticMaterialFallbackReason::kMaterialDocumentMissing
                : StaticMaterialFallbackReason::kNoTextureCoordinates;
      }
      materials->push_back(std::move(material));
    }

    if (!material_entry) {
      Count(*materials);
      material_cache_.emplace(cache_key, materials);
      return materials;
    }

    DbxDocument document;
    std::string parse_error;
    if (!ParseDbx(EntryBytes(selected_payload_, *material_entry), document,
                  parse_error)) {
      for (StaticSubsetMaterial &material : *materials) {
        if (material.fallback_reason !=
                StaticMaterialFallbackReason::kNoTextureCoordinates &&
            material.fallback_reason !=
                StaticMaterialFallbackReason::kDepthOnlySubset) {
          material.fallback_reason =
              StaticMaterialFallbackReason::kMaterialDocumentMalformed;
        }
      }
      stats_.material_diagnostics.push_back(
          "cannot parse static material DBX '" + material_entry->path +
          "': " + parse_error);
      Count(*materials);
      material_cache_.emplace(cache_key, materials);
      return materials;
    }

    if (!shader_database_available_) {
      for (StaticSubsetMaterial &material : *materials) {
        if (material.fallback_reason !=
                StaticMaterialFallbackReason::kNoTextureCoordinates &&
            material.fallback_reason !=
                StaticMaterialFallbackReason::kDepthOnlySubset) {
          material.fallback_reason =
              StaticMaterialFallbackReason::kShaderDatabaseMissing;
        }
      }
      Count(*materials);
      material_cache_.emplace(cache_key, materials);
      return materials;
    }

    struct Surface {
      std::string name;
      std::string shader_partition;
      bool ambiguous = false;
    };
    using SurfaceMap = std::unordered_map<std::string, Surface>;
    std::vector<SurfaceMap> shader_sets;
    std::vector<std::string> shader_set_partitions;
    const auto append_shader_sets =
        [&](const DbxDocument &source_document,
            std::string_view source_partition) {
          for (const DbxNode &shader_set : source_document.nodes) {
            if (source_document.String(shader_set.tag_index) != "instance" ||
                Attribute(source_document, shader_set, "type") !=
                    "Render.MeshShaderSetAsset") {
              continue;
            }
            const DbxNode *surface_array =
                FindNamedChild(source_document, shader_set, "array",
                               "SurfaceShaders");
            const auto *surface_values =
                surface_array
                    ? std::get_if<DbxContainerValue>(&surface_array->value)
                    : nullptr;
            if (!surface_values) {
              continue;
            }
            SurfaceMap surfaces;
            for (uint32_t child_index : surface_values->children) {
              const DbxNode &surface =
                  source_document.nodes[child_index];
              const DbxNode *name =
                  FindNamedChild(source_document, surface, "field", "Name");
              const DbxNode *shader =
                  FindNamedChild(source_document, surface, "field", "Shader");
              const std::string_view name_value =
                  name ? TextValue(source_document, *name)
                       : std::string_view{};
              const std::string_view shader_reference =
                  shader ? Attribute(source_document, *shader, "ref")
                         : std::string_view{};
              const size_t guid_separator = shader_reference.rfind('/');
              if (name_value.empty() ||
                  guid_separator == std::string_view::npos ||
                  shader_reference == "null") {
                continue;
              }
              const std::string key = FoldPath(name_value);
              auto [entry, inserted] = surfaces.emplace(
                  key,
                  Surface{std::string(name_value),
                          std::string(shader_reference.substr(
                              0, guid_separator))});
              if (!inserted &&
                  FoldPath(entry->second.shader_partition) !=
                      FoldPath(shader_reference.substr(0, guid_separator))) {
                entry->second.ambiguous = true;
              }
            }
            if (!surfaces.empty()) {
              shader_sets.push_back(std::move(surfaces));
              shader_set_partitions.push_back(FoldPath(source_partition));
            }
          }
        };
    append_shader_sets(document, mesh_partition);

    const DbxNode *rigid_mesh =
        FindInstance(document, "Render.RigidMeshAsset");
    const DbxNode *shader_set_array =
        rigid_mesh
            ? FindNamedChild(document, *rigid_mesh, "array", "ShaderSets")
            : nullptr;
    const auto *shader_set_references =
        shader_set_array
            ? std::get_if<DbxContainerValue>(&shader_set_array->value)
            : nullptr;
    std::unordered_set<std::string> external_shader_sets;
    const auto append_external_shader_set = [&](const std::string &partition) {
      if (!external_shader_sets.insert(FoldPath(partition)).second) {
        return;
      }
      const FbrbEntry *entry =
          FindEntry(selected_archive_, selected_entries_, partition + ".dbx");
      if (!entry || entry == material_entry) {
        return;
      }
      DbxDocument external_document;
      std::string external_error;
      if (!ParseEntryDbx(selected_payload_, *entry, external_document,
                         external_error)) {
        if (stats_.material_diagnostics.size() < 64) {
          stats_.material_diagnostics.push_back(std::move(external_error));
        }
        return;
      }
      append_shader_sets(external_document, partition);
    };
    if (shader_set_references) {
      for (uint32_t child_index : shader_set_references->children) {
        const DbxNode &item = document.nodes[child_index];
        const std::string_view reference =
            Attribute(document, item, "ref");
        const size_t guid_separator = reference.rfind('/');
        if (guid_separator == std::string_view::npos ||
            reference == "null") {
          continue;
        }
        append_external_shader_set(
            std::string(reference.substr(0, guid_separator)));
      }
    }
    const std::string requested_set = FoldPath(shader_set_partition);
    if (!requested_set.empty() && requested_set != FoldPath(mesh_partition)) {
      append_external_shader_set(std::string(shader_set_partition));
    }

    const auto find_surface =
        [](const SurfaceMap &surfaces,
           std::string_view subset_name,
           bool &ambiguous) -> const Surface * {
          const std::string folded_subset = FoldPath(subset_name);
          const Surface *matched_surface = nullptr;
          size_t matched_length = 0;
          ambiguous = false;
          for (const auto &[surface_name, candidate] : surfaces) {
            const bool matches =
                folded_subset == surface_name ||
                (folded_subset.size() > surface_name.size() &&
                 folded_subset.ends_with("_" + surface_name));
            if (!matches || surface_name.size() < matched_length) {
              continue;
            }
            if (surface_name.size() == matched_length &&
                matched_surface) {
              ambiguous = true;
              continue;
            }
            matched_surface = &candidate;
            matched_length = surface_name.size();
            ambiguous = false;
          }
          return matched_surface;
        };

    const SurfaceMap *surfaces = nullptr;
    size_t best_resolvable = 0;
    size_t best_matched = 0;
    std::string best_signature;
    bool shader_set_ambiguous = false;
    for (size_t set_index = 0; set_index < shader_sets.size(); ++set_index) {
      if (!requested_set.empty() &&
          shader_set_partitions[set_index] != requested_set) {
        continue;
      }
      const SurfaceMap &candidate = shader_sets[set_index];
      size_t resolvable = 0;
      size_t matched = 0;
      std::string signature;
      for (const StaticSubsetMaterial &material : *materials) {
        if (material.fallback_reason ==
                StaticMaterialFallbackReason::kNoTextureCoordinates ||
            material.fallback_reason ==
                StaticMaterialFallbackReason::kDepthOnlySubset) {
          continue;
        }
        bool ambiguous = false;
        const Surface *surface =
            find_surface(candidate, material.subset_name, ambiguous);
        if (!surface || surface->ambiguous || ambiguous) {
          signature += "-;";
          continue;
        }
        ++matched;
        signature += FoldPath(surface->shader_partition) + ";";
        std::vector<std::string> unused_paths;
        if (FindShaderDatabaseEntryTexturePaths(
                shader_database_,
                std::string(mesh_partition) + "/" +
                    surface->shader_partition,
                unused_paths) ==
            ShaderDatabaseEntryStatus::kSuccess) {
          ++resolvable;
        }
      }
      if (!surfaces || resolvable > best_resolvable ||
          (resolvable == best_resolvable && matched > best_matched)) {
        surfaces = &candidate;
        best_resolvable = resolvable;
        best_matched = matched;
        best_signature = std::move(signature);
        shader_set_ambiguous = false;
      } else if (resolvable == best_resolvable &&
                 matched == best_matched &&
                 signature != best_signature) {
        shader_set_ambiguous = true;
      }
    }

    if (!surfaces || shader_set_ambiguous) {
      const StaticMaterialFallbackReason reason =
          shader_set_ambiguous
              ? StaticMaterialFallbackReason::kShaderSetAmbiguous
              : StaticMaterialFallbackReason::kShaderSetMissing;
      for (StaticSubsetMaterial &material : *materials) {
        if (material.fallback_reason !=
                StaticMaterialFallbackReason::kNoTextureCoordinates &&
            material.fallback_reason !=
                StaticMaterialFallbackReason::kDepthOnlySubset) {
          material.fallback_reason = reason;
        }
      }
      Count(*materials);
      material_cache_.emplace(cache_key, materials);
      return materials;
    }

    std::string mesh_directory(mesh_partition);
    const size_t mesh_separator = mesh_directory.rfind('/');
    if (mesh_separator != std::string::npos) {
      mesh_directory.resize(mesh_separator + 1);
    } else {
      mesh_directory.clear();
    }
    for (StaticSubsetMaterial &material : *materials) {
      if (material.fallback_reason ==
              StaticMaterialFallbackReason::kNoTextureCoordinates ||
          material.fallback_reason ==
              StaticMaterialFallbackReason::kDepthOnlySubset) {
        continue;
      }
      bool ambiguous_surface = false;
      const Surface *matched_surface =
          find_surface(*surfaces, material.subset_name,
                       ambiguous_surface);
      if (!matched_surface || matched_surface->ambiguous ||
          ambiguous_surface) {
        material.fallback_reason =
            StaticMaterialFallbackReason::kSurfaceShaderMissing;
        continue;
      }

      const std::string shader_entry_name =
          std::string(mesh_partition) + "/" +
          matched_surface->shader_partition;
      std::vector<std::string> texture_paths;
      const ShaderDatabaseEntryStatus shader_status =
          FindShaderDatabaseEntryTexturePaths(
              shader_database_, shader_entry_name, texture_paths);
      if (shader_status == ShaderDatabaseEntryStatus::kNotFound) {
        material.fallback_reason =
            StaticMaterialFallbackReason::kShaderEntryMissing;
        continue;
      }
      if (shader_status == ShaderDatabaseEntryStatus::kAmbiguous) {
        material.fallback_reason =
            StaticMaterialFallbackReason::kShaderEntryAmbiguous;
        continue;
      }

      const std::optional<std::string> diffuse =
          SelectDiffuseTexture(texture_paths, mesh_directory,
                               material.fallback_reason, material.layered);
      if (!diffuse) {
        if (stats_.material_diagnostics.size() < 64) {
          std::string candidates;
          for (const std::string &path : texture_paths) {
            candidates += (candidates.empty() ? "" : ", ") + path;
          }
          stats_.material_diagnostics.push_back(
              "subset '" + material.subset_name + "' of '" +
              std::string(mesh_partition) + "' has no unique diffuse " +
              "texture among [" + candidates + "]");
        }
        continue;
      }
      material.fallback_reason =
          ResolveTexture(*diffuse, material.diffuse_texture);
      if (material.textured() && material.layered) {
        const size_t subset_index = size_t(&material - materials->data());
        ResolveLayeredModel(shader_entry_name,
                            mesh_document.subsets[subset_index], material);
      }
    }

    Count(*materials);
    material_cache_.emplace(cache_key, materials);
    return materials;
  }

private:
  static bool EndsWithToken(std::string_view value,
                            std::string_view suffix) {
    return value.size() >= suffix.size() &&
           value.substr(value.size() - suffix.size()) == suffix;
  }

  enum class TextureRole { kColor, kLayerMask, kOther };

  struct TextureCandidate {
    TextureRole role = TextureRole::kOther;
    int score = 0;
  };

  // Scores a shader-database texture as a diffuse candidate. Masks select
  // between color layers: OcRGB textures hold occlusion and layer weights
  // (BuildingBlocks_OcRGB averages (155, 0, 53) and Sandbags_OcRGB
  // (155, 0, 0)), Msk_ and *Mask* textures gate overlays, and decal atlases
  // are overlays. A material with one is drawn from several layers.
  static TextureCandidate ClassifyTexture(
      std::string_view texture_path, std::string_view mesh_directory) {
    const std::string path = FoldPath(texture_path);
    const size_t separator = path.rfind('/');
    std::string_view basename =
        separator == std::string::npos
            ? std::string_view(path)
            : std::string_view(path).substr(separator + 1);
    if (EndsWithToken(basename, ".res")) {
      basename.remove_suffix(4);
    }
    if (basename.starts_with("msk_") ||
        path.find("/_mask/") != std::string::npos ||
        basename.find("mask") != std::string::npos ||
        basename.find("decal") != std::string::npos ||
        EndsWithToken(basename, "_ocrgb") ||
        EndsWithToken(basename, "_oc_rgb") ||
        EndsWithToken(basename, "_oc")) {
      return {TextureRole::kLayerMask};
    }
    if (basename.starts_with("nm_") ||
        basename.find("normal") != std::string::npos ||
        basename.find("alpha") != std::string::npos ||
        EndsWithToken(basename, "_nm") ||
        EndsWithToken(basename, "_n") ||
        EndsWithToken(basename, "_s") ||
        EndsWithToken(basename, "_spec") ||
        EndsWithToken(basename, "_specular") ||
        EndsWithToken(basename, "_occ") ||
        EndsWithToken(basename, "_occlusion") ||
        EndsWithToken(basename, "_height")) {
      return {TextureRole::kOther};
    }

    int score = 10;
    if (EndsWithToken(basename, "_c") ||
        EndsWithToken(basename, "_d") ||
        EndsWithToken(basename, "_color") ||
        EndsWithToken(basename, "_diffuse") ||
        EndsWithToken(basename, "_albedo") ||
        EndsWithToken(basename, "_rgb")) {
      score += 100;
    } else if (basename.find("rgb") != std::string_view::npos) {
      score += 80;
    }
    if (!mesh_directory.empty() &&
        path.starts_with(FoldPath(mesh_directory))) {
      score += 40;
    }
    if (path.starts_with("textures/_general/") ||
        path.starts_with("textures/_atlas/")) {
      score -= 20;
    }
    // Dt_ library textures are the only color source in some materials
    // (Dt_RazorWire alone, Dt_Stonewall_006 beside a normal map), but they
    // can be a tiled layer beside a mesh color map, so a mesh color map
    // outranks them.
    if (basename.starts_with("dt_")) {
      score -= 200;
    }
    // _TRASH textures, such as Snow_Trash_01_C beside Snow_TrashMask_01,
    // are masked overlays on a base layer, so they rank last.
    if (path.starts_with("textures/_trash/")) {
      score -= 400;
    }
    return {TextureRole::kColor, score};
  }

  // Picks the base color layer. Sets `layered` when the material has a
  // layer mask or more than one color layer, so the selected texture alone
  // does not reproduce it.
  static std::optional<std::string> SelectDiffuseTexture(
      const std::vector<std::string> &texture_paths,
      std::string_view mesh_directory,
      StaticMaterialFallbackReason &fallback_reason, bool &layered) {
    const std::string *selected = nullptr;
    int selected_score = std::numeric_limits<int>::min();
    bool ambiguous = false;
    size_t color_layers = 0;
    layered = false;
    for (const std::string &path : texture_paths) {
      const TextureCandidate candidate =
          ClassifyTexture(path, mesh_directory);
      if (candidate.role == TextureRole::kLayerMask) {
        layered = true;
      }
      if (candidate.role != TextureRole::kColor) {
        continue;
      }
      ++color_layers;
      if (!selected || candidate.score > selected_score) {
        selected = &path;
        selected_score = candidate.score;
        ambiguous = false;
      } else if (candidate.score == selected_score &&
                 FoldPath(*selected) != FoldPath(path)) {
        ambiguous = true;
      }
    }
    layered = layered || color_layers > 1;
    if (!selected) {
      fallback_reason =
          StaticMaterialFallbackReason::kDiffuseTextureMissing;
      return std::nullopt;
    }
    if (ambiguous) {
      fallback_reason =
          StaticMaterialFallbackReason::kDiffuseTextureAmbiguous;
      return std::nullopt;
    }
    return *selected;
  }

  const FbrbEntry *FindTextureEntry(
      const FbrbArchive &archive,
      const std::unordered_map<std::string, size_t> &entries,
      std::string_view path) const {
    const FbrbEntry *entry = FindEntry(archive, entries, path);
    return entry && entry->active == kFbrbActiveEntry &&
                   FoldPath(entry->resource_type) == "xenontexture"
               ? entry
               : nullptr;
  }

  bool IndexPackage(size_t source_index) {
    IndexedPackage &index = package_indices_[source_index];
    if (index.attempted) {
      return index.readable;
    }
    index.attempted = true;
    const EffectivePackageSource &source =
        package_view_.sources[source_index];
    std::string index_error;
    if (!ReadFbrbArchiveIndex(source.host_path, index.archive,
                              index_error)) {
      stats_.material_diagnostics.push_back(
          "cannot index material-search package '" +
          source.logical_path + "': " + index_error);
      return false;
    }
    index.entries.reserve(index.archive.entries.size());
    for (size_t entry_index = 0;
         entry_index < index.archive.entries.size(); ++entry_index) {
      const FbrbEntry &entry = index.archive.entries[entry_index];
      if (entry.active == kFbrbActiveEntry) {
        index.entries.insert_or_assign(FoldPath(entry.path), entry_index);
      }
    }
    index.readable = true;
    return true;
  }

  StaticMaterialFallbackReason ResolveTexture(
      std::string texture_path, SceneAssetIdentity &identity) {
    if (!EndsWith(FoldPath(texture_path), ".res")) {
      texture_path += ".res";
    }
    if (const FbrbEntry *entry =
            FindTextureEntry(selected_archive_, selected_entries_,
                             texture_path)) {
      identity.package_path = selected_source_.logical_path;
      identity.resource_path = entry->path;
      identity.resource_type = entry->resource_type;
      return StaticMaterialFallbackReason::kNone;
    }

    std::vector<std::pair<const EffectivePackageSource *,
                          const FbrbEntry *>>
        matches;
    for (size_t source_index = 0;
         source_index < package_view_.sources.size(); ++source_index) {
      const EffectivePackageSource &source =
          package_view_.sources[source_index];
      if (&source == &selected_source_ || !IndexPackage(source_index)) {
        continue;
      }
      const IndexedPackage &index = package_indices_[source_index];
      if (const FbrbEntry *entry =
              FindTextureEntry(index.archive, index.entries,
                               texture_path)) {
        matches.emplace_back(&source, entry);
      }
    }
    if (matches.empty()) {
      return StaticMaterialFallbackReason::kTextureResourceMissing;
    }
    if (matches.size() != 1) {
      return StaticMaterialFallbackReason::kTextureResourceAmbiguous;
    }
    identity.package_path = matches.front().first->logical_path;
    identity.resource_path = matches.front().second->path;
    identity.resource_type = matches.front().second->resource_type;
    return StaticMaterialFallbackReason::kNone;
  }

  void AddDiagnostic(std::string message) {
    if (stats_.material_diagnostics.size() < 64) {
      stats_.material_diagnostics.push_back(std::move(message));
    }
  }

  // The hash of a pixel shader's code, or nullopt for a shader that samples
  // no texture (a depth-only program) or does not parse.
  std::optional<uint64_t> SampledPixelShaderHash(uint32_t pixel_shader) {
    const auto cached = pixel_shader_hashes_.find(pixel_shader);
    if (cached != pixel_shader_hashes_.end()) {
      return cached->second;
    }
    std::optional<uint64_t> hash;
    XenonShaderCode code;
    std::string error;
    if (ParseXenonShaderCode(shader_database_.pixel_shaders[pixel_shader].code,
                             code, error) &&
        std::any_of(code.constants.begin(), code.constants.end(),
                    [](const XenonShaderConstant &constant) {
                      return constant.register_set ==
                             XenonShaderRegisterSet::kSampler;
                    })) {
      hash = HashXenonShaderCode(code);
    }
    pixel_shader_hashes_.emplace(pixel_shader, hash);
    return hash;
  }

  // Sets the material's model when every textured program of its shader
  // entry is one decoded family, the subset has that family's vertex layout,
  // and every layer texture the family samples resolves. Otherwise the
  // material stays a layered substitute.
  void ResolveLayeredModel(const std::string &shader_entry_name,
                           const MeshDataSubset &subset,
                           StaticSubsetMaterial &material) {
    const ShaderDatabaseGroup *group = nullptr;
    if (FindShaderDatabaseEntryGroup(shader_database_, shader_entry_name,
                                     group) !=
        ShaderDatabaseEntryStatus::kSuccess) {
      return;
    }
    std::optional<StaticMaterialModel> model;
    std::array<std::string, kStaticMaterialLayerCount> layer_paths;
    for (uint16_t program_index : group->programs) {
      const ShaderDatabaseProgram &program =
          shader_database_.programs[program_index];
      const std::optional<uint64_t> hash =
          SampledPixelShaderHash(program.pixel_shader);
      if (!hash) {
        continue;
      }
      const StaticMaterialModel program_model =
          FindLayeredPixelShaderModel(*hash);
      if (program_model == StaticMaterialModel::kDiffuse ||
          (model && *model != program_model)) {
        return;
      }
      model = program_model;

      // The occlusion map is sampled with TEXCOORD usage index 4, which the
      // decoder reads as texcoord1, and the tiling layers with index 6,
      // which it reads as texcoord.
      const auto &elements =
          shader_database_.vertex_shaders[program.vertex_shader]
              .vertex_elements;
      const auto has_element = [&](uint8_t usage_index, uint16_t offset) {
        return std::any_of(
            elements.begin(), elements.end(),
            [&](const XenonVertexElement &element) {
              return element.stream == 0 &&
                     element.usage_index == usage_index &&
                     element.offset == offset &&
                     element.type == kXenonDeclTypeFloat16x2;
            });
      };
      if (subset.vertex_stride != kStaticMeshTexcoord1Stride ||
          !has_element(4, kStaticMeshTexcoord1Offset) ||
          !has_element(6, kStaticMeshTexcoord1Stride - 4)) {
        AddDiagnostic("subset '" + material.subset_name + "' of '" +
                      shader_entry_name +
                      "' does not have the decoded layered vertex layout");
        return;
      }

      std::vector<ShaderDatabaseTexture> textures;
      std::string error;
      if (!ParseShaderParameterTextures(
              shader_database_.parameter_blocks[program.pixel_parameter_block],
              textures, error)) {
        AddDiagnostic("cannot read the layer textures of '" +
                      shader_entry_name + "': " + error);
        return;
      }
      for (const ShaderDatabaseTexture &texture : textures) {
        if (texture.slot == 0 || texture.slot > kStaticMaterialLayerCount) {
          continue;
        }
        std::string &path = layer_paths[texture.slot - 1];
        if (!path.empty() && FoldPath(path) != FoldPath(texture.path)) {
          AddDiagnostic("programs of '" + shader_entry_name +
                        "' bind different textures to slot " +
                        std::to_string(texture.slot));
          return;
        }
        path = texture.path;
      }
    }
    if (!model) {
      return;
    }

    std::array<SceneAssetIdentity, kStaticMaterialLayerCount> layers;
    for (size_t slot = 1; slot <= kStaticMaterialLayerCount; ++slot) {
      if (!StaticMaterialModelSamplesSlot(*model, uint32_t(slot))) {
        continue;
      }
      const std::string &path = layer_paths[slot - 1];
      const StaticMaterialFallbackReason reason =
          path.empty() ? StaticMaterialFallbackReason::kTextureResourceMissing
                       : ResolveTexture(path, layers[slot - 1]);
      if (reason != StaticMaterialFallbackReason::kNone) {
        AddDiagnostic("layer slot " + std::to_string(slot) + " ('" + path +
                      "') of '" + shader_entry_name + "' is " +
                      StaticMaterialFallbackReasonName(reason));
        return;
      }
    }
    material.model = *model;
    material.layer_textures = std::move(layers);
  }

  void Count(const std::vector<StaticSubsetMaterial> &materials) {
    for (const StaticSubsetMaterial &material : materials) {
      ++stats_.material_binding_count;
      if (material.textured()) {
        ++stats_.textured_material_count;
        if (material.layered) {
          ++stats_.layered_material_count;
        }
        if (material.decoded_layers()) {
          ++stats_.decoded_layered_material_count;
        }
      } else {
        ++stats_.material_fallback_counts[static_cast<size_t>(
            material.fallback_reason)];
      }
    }
  }

  const EffectivePackageView &package_view_;
  const EffectivePackageSource &selected_source_;
  const FbrbArchive &selected_archive_;
  std::span<const uint8_t> selected_payload_;
  const std::unordered_map<std::string, size_t> &selected_entries_;
  StaticSceneLoadStats &stats_;
  XenonShaderDatabase shader_database_;
  bool shader_database_available_ = false;
  std::vector<IndexedPackage> package_indices_;
  std::unordered_map<
      std::string,
      std::shared_ptr<const std::vector<StaticSubsetMaterial>>>
      material_cache_;
  std::unordered_map<uint32_t, std::optional<uint64_t>> pixel_shader_hashes_;
};

std::optional<VisualMesh> ResolveVisualMesh(
    std::string_view asset_reference, const FbrbArchive &archive,
    std::span<const uint8_t> payload,
    const std::unordered_map<std::string, size_t> &entry_indices,
    StaticMaterialResolver &material_resolver,
    std::string_view shader_set_partition, size_t &unsupported_mesh_count,
    std::string &error) {
  const size_t guid_separator = asset_reference.rfind('/');
  if (guid_separator == std::string_view::npos) {
    return std::nullopt;
  }
  std::string havok_partition(asset_reference.substr(0, guid_separator));
  constexpr std::string_view kHavokSuffix = "_havok";
  if (!EndsWith(FoldPath(havok_partition), kHavokSuffix)) {
    return std::nullopt;
  }
  havok_partition.erase(havok_partition.size() - kHavokSuffix.size());
  const FbrbEntry *blueprint_entry =
      FindEntry(archive, entry_indices, havok_partition + ".dbx");
  if (!blueprint_entry) {
    return std::nullopt;
  }

  DbxDocument blueprint;
  if (!ParseEntryDbx(payload, *blueprint_entry, blueprint, error)) {
    return std::nullopt;
  }
  const DbxNode *static_model =
      FindInstance(blueprint, "GameSharedResources.StaticModelEntityData");
  if (!static_model) {
    return std::nullopt;
  }
  const DbxNode *mesh_field =
      FindNamedChild(blueprint, *static_model, "field", "Mesh");
  if (!mesh_field) {
    return std::nullopt;
  }
  const std::string_view mesh_reference =
      Attribute(blueprint, *mesh_field, "ref");
  const size_t mesh_guid_separator = mesh_reference.rfind('/');
  if (mesh_guid_separator == std::string_view::npos ||
      mesh_reference == "null") {
    return std::nullopt;
  }
  const std::string mesh_partition(
      mesh_reference.substr(0, mesh_guid_separator));
  const FbrbEntry *material_entry =
      FindEntry(archive, entry_indices, mesh_partition + ".dbx");

  constexpr std::array<std::string_view, 3> kLods{
      "_lod0_data.res", "_lod1_data.res", "_lod2_data.res"};
  std::optional<VisualMesh> result;
  auto signatures = std::make_shared<std::vector<StaticDrawSignature>>();
  for (size_t lod = 0; lod < kLods.size(); ++lod) {
    const FbrbEntry *mesh_entry = FindEntry(
        archive, entry_indices, mesh_partition + std::string(kLods[lod]));
    if (!mesh_entry || mesh_entry->resource_type != "MeshData") {
      continue;
    }
    const std::span<const uint8_t> mesh_bytes =
        EntryBytes(payload, *mesh_entry);
    MeshDataDocument mesh_document;
    MeshDataParseStatus parse_status = MeshDataParseStatus::kMalformed;
    std::string mesh_error;
    if (!ParseXenonMeshData(mesh_bytes, mesh_document, mesh_error, {},
                            &parse_status)) {
      // A LOD after the rendered one only adds signatures, so it must not
      // fail a mesh that loaded before signatures existed.
      if (parse_status == MeshDataParseStatus::kUnsupported || result) {
        continue;
      }
      error = "cannot parse static MeshData '" + mesh_entry->path +
              "': " + mesh_error;
      return std::nullopt;
    }
    if (mesh_document.mesh_type != 0 || mesh_document.unknown != 0) {
      continue;
    }
    AppendDrawSignatures(mesh_bytes, mesh_document, uint8_t(lod),
                         *signatures);
    if (result) {
      continue;
    }

    // The first supported LOD is rendered; later LODs only contribute
    // signatures for draw coverage.
    result.emplace();
    result->resource_path = mesh_entry->path;
    result->material_path =
        material_entry ? material_entry->path : mesh_partition + ".dbx";
    result->payload_identity = HashBytes(mesh_bytes);
    result->subset_materials = material_resolver.Resolve(
        mesh_partition, material_entry, mesh_document, shader_set_partition);
  }

  if (!result) {
    ++unsupported_mesh_count;
    return std::nullopt;
  }
  result->draw_signatures = std::move(signatures);
  return result;
}

// The mesh a MeshData resource belongs to: its folded path without the
// _lod<N>_data.res suffix, so the LODs of one mesh are one identity.
std::string MeshIdentity(std::string_view path) {
  std::string folded = FoldPath(path);
  constexpr std::string_view kSuffix = "_data.res";
  const size_t lod = folded.rfind("_lod");
  if (EndsWith(folded, kSuffix) && lod != std::string::npos &&
      lod + 4 + kSuffix.size() < folded.size()) {
    folded.resize(lod);
  }
  return folded;
}

// Marks placed-mesh signatures whose index data also occurs in another
// MeshData resource of the level archive, placed or not. Short index
// buffers, such as one quad, are byte-identical across many meshes, and
// the guest draws meshes that have no static placement.
void MarkSharedSignatures(const FbrbArchive &archive,
                          std::span<const uint8_t> payload,
                          std::vector<StaticSceneInstance> &instances,
                          StaticSceneLoadStats &stats) {
  const auto key = [](const StaticDrawSignature &signature) {
    return SignatureKey(signature.index_count, signature.index_hash);
  };
  // Signature key to the meshes containing it, for placed keys only.
  std::unordered_map<uint64_t, std::vector<std::string>> owners;
  for (const StaticSceneInstance &instance : instances) {
    if (instance.draw_signatures) {
      for (const StaticDrawSignature &signature : *instance.draw_signatures) {
        owners.try_emplace(key(signature));
      }
    }
  }
  std::vector<StaticDrawSignature> signatures;
  for (const FbrbEntry &entry : archive.entries) {
    if (entry.active != kFbrbActiveEntry ||
        entry.resource_type != "MeshData") {
      continue;
    }
    ++stats.scanned_mesh_count;
    const std::span<const uint8_t> bytes = EntryBytes(payload, entry);
    MeshDataDocument document;
    std::string error;
    if (!ParseXenonMeshData(bytes, document, error)) {
      ++stats.unparsed_mesh_count;
      continue;
    }
    signatures.clear();
    AppendDrawSignatures(bytes, document, 0, signatures);
    const std::string identity = MeshIdentity(entry.path);
    for (const StaticDrawSignature &signature : signatures) {
      const auto found = owners.find(key(signature));
      if (found != owners.end() &&
          std::find(found->second.begin(), found->second.end(),
                    identity) == found->second.end()) {
        found->second.push_back(identity);
      }
    }
  }
  // Signature lists are shared by every placement of a mesh; replace each
  // once so that equal pointers still mean the same mesh.
  std::unordered_map<const std::vector<StaticDrawSignature> *,
                     std::shared_ptr<const std::vector<StaticDrawSignature>>>
      marked;
  std::unordered_set<uint64_t> shared_keys;
  for (StaticSceneInstance &instance : instances) {
    if (!instance.draw_signatures) {
      continue;
    }
    auto [replacement, inserted] =
        marked.try_emplace(instance.draw_signatures.get());
    if (inserted) {
      auto copy = std::make_shared<std::vector<StaticDrawSignature>>(
          *instance.draw_signatures);
      for (StaticDrawSignature &signature : *copy) {
        signature.shared = owners[key(signature)].size() > 1;
        if (signature.shared) {
          shared_keys.insert(key(signature));
        }
      }
      replacement->second = std::move(copy);
    }
    instance.draw_signatures = replacement->second;
  }
  stats.shared_signature_count = shared_keys.size();
}

// Maps each static-group spawn enumeration to the MeshShaderSet partition
// its StaticModelGroupMemberData SpawnDatas entry names. The group havok
// asset lists one enumeration per placement in its Enums array.
std::unordered_map<uint32_t, std::string>
ReadSpawnShaderSets(const DbxDocument &level) {
  std::unordered_map<uint32_t, std::string> shader_sets;
  for (const DbxNode &member : level.nodes) {
    if (level.String(member.tag_index) != "instance" ||
        Attribute(level, member, "type") !=
            "GameSharedResources.StaticModelGroupMemberData") {
      continue;
    }
    const DbxNode *spawn_array =
        FindNamedChild(level, member, "array", "SpawnDatas");
    const auto *spawns =
        spawn_array ? std::get_if<DbxContainerValue>(&spawn_array->value)
                    : nullptr;
    if (!spawns) {
      continue;
    }
    for (uint32_t child_index : spawns->children) {
      const DbxNode &spawn = level.nodes[child_index];
      const DbxNode *enumeration =
          FindNamedChild(level, spawn, "field", "Enumeration");
      const DbxNode *shader_set =
          FindNamedChild(level, spawn, "field", "MeshShaderSet");
      const auto *value =
          enumeration ? std::get_if<DbxNumericArrayValue>(&enumeration->value)
                      : nullptr;
      if (!value || !shader_set || value->element_width != 4 ||
          value->bytes.size() != 4) {
        continue;
      }
      const std::string_view reference = Attribute(level, *shader_set, "ref");
      const size_t guid_separator = reference.rfind('/');
      if (reference == "null" || guid_separator == std::string_view::npos) {
        continue;
      }
      shader_sets.emplace(LoadU32BigEndian(value->bytes, 0),
                          std::string(reference.substr(0, guid_separator)));
    }
  }
  return shader_sets;
}

bool AppendGroupInstances(
    const DbxDocument &group, const EffectivePackageSource &source,
    const FbrbArchive &archive, std::span<const uint8_t> payload,
    const std::unordered_map<std::string, size_t> &entry_indices,
    StaticMaterialResolver &material_resolver,
    const std::unordered_map<uint32_t, std::string> &spawn_shader_sets,
    std::unordered_map<std::string, std::optional<VisualMesh>> &visual_cache,
    std::unordered_set<std::string> &unique_meshes,
    std::vector<StaticSceneInstance> &instances, StaticSceneLoadStats &stats,
    std::string &error) {
  const DbxNode *asset =
      FindInstance(group, "Physics.CompositeHavokAsset");
  if (!asset) {
    error = "static model group does not contain a CompositeHavokAsset";
    return false;
  }
  const DbxNode *transforms =
      FindNamedChild(group, *asset, "array", "Transforms");
  const DbxNode *assets = FindNamedChild(group, *asset, "array", "Assets");
  const DbxNode *enums = FindNamedChild(group, *asset, "array", "Enums");
  const auto *enum_values =
      enums ? std::get_if<DbxNumericArrayValue>(&enums->value) : nullptr;
  const auto *transform_values =
      transforms ? std::get_if<DbxNumericArrayValue>(&transforms->value)
                 : nullptr;
  const auto *asset_values =
      assets ? std::get_if<DbxContainerValue>(&assets->value) : nullptr;
  if (!transform_values || !asset_values ||
      transform_values->element_width != 4 ||
      transform_values->count != asset_values->children.size() * 16ull ||
      transform_values->bytes.size() != transform_values->count * 4ull) {
    error = "static model group Assets and Transforms are inconsistent";
    return false;
  }

  if (enum_values && (enum_values->element_width != 4 ||
                      enum_values->count != asset_values->children.size() ||
                      enum_values->bytes.size() != enum_values->count * 4ull)) {
    enum_values = nullptr;
  }
  stats.source_instance_count += asset_values->children.size();
  for (size_t index = 0; index < asset_values->children.size(); ++index) {
    const DbxNode &item = group.nodes[asset_values->children[index]];
    const std::string_view reference = Attribute(group, item, "ref");
    if (reference.empty() || reference == "null") {
      ++stats.unresolved_blueprint_count;
      continue;
    }

    std::string_view shader_set;
    if (enum_values) {
      const auto spawn = spawn_shader_sets.find(
          LoadU32BigEndian(enum_values->bytes, index * 4));
      if (spawn != spawn_shader_sets.end()) {
        shader_set = spawn->second;
      }
    }
    const std::string reference_key =
        FoldPath(std::string(reference) + "|" + std::string(shader_set));
    auto visual = visual_cache.find(reference_key);
    if (visual == visual_cache.end()) {
      std::string resolve_error;
      std::optional<VisualMesh> resolved = ResolveVisualMesh(
          reference, archive, payload, entry_indices, material_resolver,
          shader_set, stats.unsupported_mesh_count, resolve_error);
      if (!resolve_error.empty()) {
        error = std::move(resolve_error);
        return false;
      }
      visual =
          visual_cache.emplace(reference_key, std::move(resolved)).first;
    }
    if (!visual->second) {
      ++stats.unresolved_blueprint_count;
      continue;
    }

    StaticSceneInstance instance;
    instance.mesh.package_path = source.logical_path;
    instance.mesh.resource_path = visual->second->resource_path;
    instance.mesh.resource_type = "MeshData";
    instance.mesh.payload_identity = visual->second->payload_identity;
    instance.material.package_path = source.logical_path;
    instance.material.resource_path = visual->second->material_path;
    instance.material.resource_type = "DbxMaterialGraph";
    instance.subset_materials = visual->second->subset_materials;
    instance.draw_signatures = visual->second->draw_signatures;
    const size_t transform_offset = index * 16 * 4;
    for (size_t component = 0; component < 16; ++component) {
      const float value = LoadFloatBigEndian(
          transform_values->bytes, transform_offset + component * 4);
      if (!std::isfinite(value)) {
        error = "static model group contains a non-finite transform";
        return false;
      }
      instance.transform[component] = value;
    }
    instance.transform[15] = 1.0f;
    unique_meshes.insert(FoldPath(instance.mesh.resource_path));
    instances.push_back(std::move(instance));
  }
  return true;
}

} // namespace

StaticMaterialModel FindLayeredPixelShaderModel(uint64_t pixel_shader_hash) {
  // HashXenonShaderCode of the decoded lit pixel shaders. Each family has a
  // second program that only adds a point light (SP_02 database indices in
  // the comments).
  struct DecodedPixelShader {
    uint64_t hash;
    StaticMaterialModel model;
  };
  static constexpr DecodedPixelShader kDecodedPixelShaders[] = {
      {0xdf1c7f553809eb9bULL, StaticMaterialModel::kWalkwaySnowStones}, // 492
      {0xd5051113766ad344ULL, StaticMaterialModel::kWalkwaySnowStones}, // 739
      {0x4fa71422f985ee30ULL, StaticMaterialModel::kStonesSnowStones},  // 68
      {0xcf7ced2126fcf22aULL, StaticMaterialModel::kStonesSnowStones},  // 1004
  };
  for (const DecodedPixelShader &shader : kDecodedPixelShaders) {
    if (shader.hash == pixel_shader_hash) {
      return shader.model;
    }
  }
  return StaticMaterialModel::kDiffuse;
}

bool StaticMaterialModelSamplesSlot(StaticMaterialModel model,
                                    uint32_t slot) {
  switch (model) {
  case StaticMaterialModel::kWalkwaySnowStones:
    // Stone, snow, and the occlusion map.
    return slot >= 1 && slot <= 3;
  case StaticMaterialModel::kStonesSnowStones:
    // Stone, snow, the occlusion map, and the snow mask.
    return slot >= 1 && slot <= 4;
  case StaticMaterialModel::kDiffuse:
  case StaticMaterialModel::kCount:
    break;
  }
  return false;
}

const char *StaticMaterialModelName(StaticMaterialModel model) {
  switch (model) {
  case StaticMaterialModel::kDiffuse:
    return "diffuse";
  case StaticMaterialModel::kWalkwaySnowStones:
    return "walkway-snow-stones";
  case StaticMaterialModel::kStonesSnowStones:
    return "stones-snow-stones";
  case StaticMaterialModel::kCount:
    break;
  }
  return "unknown";
}

const char *StaticMaterialFallbackReasonName(
    StaticMaterialFallbackReason reason) {
  switch (reason) {
  case StaticMaterialFallbackReason::kNone:
    return "textured";
  case StaticMaterialFallbackReason::kDepthOnlySubset:
    return "depth-only-subset";
  case StaticMaterialFallbackReason::kNoTextureCoordinates:
    return "no-texture-coordinates";
  case StaticMaterialFallbackReason::kMaterialDocumentMissing:
    return "material-document-missing";
  case StaticMaterialFallbackReason::kMaterialDocumentMalformed:
    return "material-document-malformed";
  case StaticMaterialFallbackReason::kShaderDatabaseMissing:
    return "shader-database-missing";
  case StaticMaterialFallbackReason::kShaderSetMissing:
    return "shader-set-missing";
  case StaticMaterialFallbackReason::kShaderSetAmbiguous:
    return "shader-set-ambiguous";
  case StaticMaterialFallbackReason::kSurfaceShaderMissing:
    return "surface-shader-missing";
  case StaticMaterialFallbackReason::kShaderEntryMissing:
    return "shader-entry-missing";
  case StaticMaterialFallbackReason::kShaderEntryAmbiguous:
    return "shader-entry-ambiguous";
  case StaticMaterialFallbackReason::kDiffuseTextureMissing:
    return "diffuse-texture-missing";
  case StaticMaterialFallbackReason::kDiffuseTextureAmbiguous:
    return "diffuse-texture-ambiguous";
  case StaticMaterialFallbackReason::kTextureResourceMissing:
    return "texture-resource-missing";
  case StaticMaterialFallbackReason::kTextureResourceAmbiguous:
    return "texture-resource-ambiguous";
  case StaticMaterialFallbackReason::kCount:
    break;
  }
  return "unknown";
}

bool LoadStaticScene(const EffectivePackageView &package_view,
                     std::vector<StaticSceneInstance> &instances,
                     StaticSceneLoadStats &stats, std::string &error) {
  instances.clear();
  stats = {};
  error.clear();

  const EffectivePackageSource *source = nullptr;
  for (const EffectivePackageSource &candidate : package_view.sources) {
    if (!candidate.materialized_overlay ||
        !EndsWith(FoldPath(candidate.logical_path), "/level-00.fbrb")) {
      continue;
    }
    if (source) {
      error = "effective package view contains multiple selected level archives";
      return false;
    }
    source = &candidate;
  }
  if (!source) {
    error = "effective package view does not contain a selected level overlay";
    return false;
  }

  FbrbArchive archive;
  if (!ReadFbrbArchiveIndex(source->host_path, archive, error)) {
    return false;
  }
  std::vector<uint8_t> payload;
  if (!ReadFbrbPayload(archive, archive.uncompressed_payload_size, payload,
                       error)) {
    return false;
  }
  const std::string level_prefix =
      FoldPath(std::filesystem::path(source->logical_path)
                   .parent_path()
                   .generic_string()) +
      "/staticmodelgroupentity_";
  constexpr std::string_view kGroupSuffix = "_havokasset.dbx";

  std::unordered_map<std::string, size_t> entry_indices;
  entry_indices.reserve(archive.entries.size());
  std::vector<const FbrbEntry *> group_entries;
  for (size_t index = 0; index < archive.entries.size(); ++index) {
    const FbrbEntry &entry = archive.entries[index];
    if (entry.active != kFbrbActiveEntry) {
      continue;
    }
    const std::string key = FoldPath(entry.path);
    entry_indices.insert_or_assign(key, index);
    if (key.starts_with(level_prefix) && EndsWith(key, kGroupSuffix)) {
      group_entries.push_back(&entry);
    }
  }
  if (group_entries.empty()) {
    error = "selected level archive contains no static model groups";
    return false;
  }

  StaticMaterialResolver material_resolver(
      package_view, *source, archive, payload, entry_indices, stats);
  if (!material_resolver.Initialize(error)) {
    return false;
  }

  std::sort(group_entries.begin(), group_entries.end(),
            [](const FbrbEntry *left, const FbrbEntry *right) {
              return left->path < right->path;
            });
  std::unordered_map<uint32_t, std::string> spawn_shader_sets;
  const FbrbEntry *level_entry = FindEntry(
      archive, entry_indices,
      std::filesystem::path(source->logical_path).parent_path().generic_string() +
          ".dbx");
  if (level_entry) {
    DbxDocument level;
    std::string level_error;
    if (ParseEntryDbx(payload, *level_entry, level, level_error)) {
      spawn_shader_sets = ReadSpawnShaderSets(level);
    } else if (stats.material_diagnostics.size() < 64) {
      stats.material_diagnostics.push_back(std::move(level_error));
    }
  }
  stats.spawn_shader_set_count = spawn_shader_sets.size();
  std::unordered_map<std::string, std::optional<VisualMesh>> visual_cache;
  std::unordered_set<std::string> unique_meshes;
  for (const FbrbEntry *group_entry : group_entries) {
    DbxDocument group;
    if (!ParseEntryDbx(payload, *group_entry, group, error) ||
        !AppendGroupInstances(
            group, *source, archive, payload, entry_indices,
            material_resolver, spawn_shader_sets, visual_cache,
            unique_meshes, instances, stats, error)) {
      return false;
    }
    ++stats.group_count;
  }

  if (instances.empty()) {
    error = "selected level static groups contain no supported rigid meshes";
    return false;
  }
  MarkSharedSignatures(archive, payload, instances, stats);
  stats.loaded_instance_count = instances.size();
  stats.unique_mesh_count = unique_meshes.size();
  stats.package_path = source->logical_path;
  return true;
}

} // namespace bfbc2
