// bfbc2_recomp - ReXGlue Recompiled Project

#ifndef BFBC2_SCENE_SNAPSHOT_H_
#define BFBC2_SCENE_SNAPSHOT_H_

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace bfbc2 {

struct SceneCamera {
  std::array<float, 16> view{};
  std::array<float, 16> projection{};
  std::array<float, 16> view_projection{};
};

struct SceneAssetIdentity {
  std::string package_path;
  std::string resource_path;
  std::string resource_type;
  uint64_t payload_identity = 0;
};

enum class StaticMaterialFallbackReason : uint8_t {
  kNone,
  kDepthOnlySubset,
  kNoTextureCoordinates,
  kMaterialDocumentMissing,
  kMaterialDocumentMalformed,
  kShaderDatabaseMissing,
  kShaderSetMissing,
  kShaderSetAmbiguous,
  kSurfaceShaderMissing,
  kShaderEntryMissing,
  kShaderEntryAmbiguous,
  kDiffuseTextureMissing,
  kDiffuseTextureAmbiguous,
  kTextureResourceMissing,
  kTextureResourceAmbiguous,
  kCount,
};

// How the native shader computes a subset's albedo. The layered models are
// hand-decoded guest pixel shaders, recognized by their microcode hash; see
// "Layered material decode" in docs/Implementation/NativeRenderingPlan.md.
enum class StaticMaterialModel : uint8_t {
  // The diffuse texture on the mesh's tiling texture coordinates.
  kDiffuse,
  // BuildingBlocks_Walkway_SnowStones: world-space triplanar stone with
  // snow on upward faces.
  kWalkwaySnowStones,
  // BuildingBlocks_Stones_SnowStones: inverted stone with a masked snow
  // overlay.
  kStonesSnowStones,
  kCount,
};

// Guest sampler slots 1-4 of a layered model, in slot order.
inline constexpr size_t kStaticMaterialLayerCount = 4;

struct StaticSubsetMaterial {
  std::string subset_name;
  SceneAssetIdentity diffuse_texture;
  StaticMaterialFallbackReason fallback_reason =
      StaticMaterialFallbackReason::kMaterialDocumentMissing;
  // The shader blends several color layers through masks; the diffuse
  // texture, if any, is only the base layer.
  bool layered = false;
  // Set only for a textured subset whose shader is a decoded layered model
  // and whose layer textures all resolved.
  StaticMaterialModel model = StaticMaterialModel::kDiffuse;
  // Layer textures by guest sampler slot minus one; slots the model does
  // not sample are empty.
  std::array<SceneAssetIdentity, kStaticMaterialLayerCount> layer_textures;

  bool textured() const {
    return fallback_reason == StaticMaterialFallbackReason::kNone;
  }
  bool decoded_layers() const {
    return textured() && model != StaticMaterialModel::kDiffuse;
  }
  // The native draw would not reproduce the guest's material: an untextured
  // subset is drawn with the diagnostic material, and a layered one without
  // a decoded model with its base layer only. Depth-only subsets are
  // skipped, not substituted.
  bool substitute() const {
    if (fallback_reason == StaticMaterialFallbackReason::kDepthOnlySubset) {
      return false;
    }
    return !textured() || (layered && !decoded_layers());
  }
};

// Identifies a guest draw of one MeshData subset by its index data.
struct StaticDrawSignature {
  uint32_t index_count = 0;
  uint64_t index_hash = 0;
  uint8_t lod = 0;
  // Another mesh in the level, placed or not, has a subset with the same
  // index data. A guest draw with this signature cannot name the mesh.
  bool shared = false;
};

struct StaticSceneInstance {
  SceneAssetIdentity mesh;
  SceneAssetIdentity material;
  std::shared_ptr<const std::vector<StaticSubsetMaterial>> subset_materials;
  // Signatures of every subset in every LOD of the placed mesh, so guest
  // draws of any LOD can be matched to this placement.
  std::shared_ptr<const std::vector<StaticDrawSignature>> draw_signatures;
  std::array<float, 16> transform{};
};

// Matched draws in one pass census group.
struct StaticPassCoverage {
  uint32_t pass_group = 0;
  uint32_t matched_draws = 0;
  uint32_t placed_draws = 0;
};

// A main-pass draw whose index data matched a placed mesh but whose world
// transform matched none of that mesh's placements.
struct StaticUnplacedDraw {
  uint32_t pass_group = 0;
  uint32_t index_count = 0;
  // Distinct placed meshes sharing the draw's signature; above one, the
  // index data alone cannot name the mesh.
  uint32_t signature_meshes = 0;
  // Some mesh in the level, placed or not, shares the signature, so the draw
  // may be of a mesh without a static placement.
  bool shared_signature = false;
  // Nearest placement of a mesh with this signature, by translation, when
  // the draw had a usable world transform.
  std::optional<uint32_t> nearest_instance;
  std::array<float, 3> translation{};
  float nearest_distance = 0.0f;
  // Angle of the rotation between the draw's world and that placement.
  float nearest_rotation_degrees = 0.0f;
};

// Which placements the guest drew in one command frame, from index-data
// signatures. Draws of meshes without a native placement are not visible
// here.
struct StaticCoverage {
  // Draws whose index count matched a signature and were hashed.
  uint32_t candidate_draws = 0;
  // Draws whose index data matched a placed mesh, in any pass.
  uint32_t matched_draws = 0;
  // Matched draws that also mapped to one placement by world translation.
  uint32_t placed_draws = 0;
  uint32_t main_matched_draws = 0;
  uint32_t main_placed_draws = 0;
  // Unplaced main-pass matches of shared signatures. They cannot name a
  // mesh, so they do not count against resolution.
  uint32_t main_ambiguous_draws = 0;
  // Placed main-pass draws whose guest object-to-clip rows were compared
  // with the native placement and camera, and how many agreed.
  uint32_t clip_checked_draws = 0;
  uint32_t clip_agreeing_draws = 0;
  float max_clip_error = 0.0f;
  bool has_main_pass = false;
  // Sorted, unique placement indices into SceneSnapshot::static_instances.
  std::vector<uint32_t> main_instances;
  std::vector<uint32_t> all_instances;
  // Per census group, in group order; draws past the census group limit are
  // counted only in the totals.
  std::vector<StaticPassCoverage> passes;
  // Main-pass matches that mapped to no placement, in draw order.
  std::vector<StaticUnplacedDraw> main_unplaced;

  // Every main-pass draw of a placed mesh mapped to a placement, apart
  // from ambiguous ones.
  bool main_pass_resolved() const {
    return has_main_pass &&
           main_matched_draws == main_placed_draws + main_ambiguous_draws;
  }
};

enum class SceneSnapshotState {
  kComplete,
  kMissingCamera,
  kMissingStaticInstances,
  kCaptureOverflow,
};

struct SceneSnapshot {
  // Command-processor swap ordinal that published this snapshot.
  uint64_t frame_token = 0;
  // Guest VdSwap count observed at publication; the guest runs ahead of
  // the command processor, so this is at least frame_token when both
  // counters start together.
  uint64_t guest_frame_token = 0;
  uint64_t content_revision = 0;
  std::chrono::steady_clock::time_point published_at{};
  std::optional<SceneCamera> camera;
  std::shared_ptr<const std::vector<StaticSceneInstance>> static_instances;
  // Present only when draw coverage was collected for this frame.
  std::shared_ptr<const StaticCoverage> coverage;
  SceneSnapshotState state = SceneSnapshotState::kMissingCamera;

  bool complete() const { return state == SceneSnapshotState::kComplete; }
};

// The strict static mode's decision for one presented frame: render the
// native scene, or yield the whole frame to emulation for one stable reason.
enum class StaticFrameDecision : uint8_t {
  kNative,
  // No snapshot was published for the command frame being presented.
  kNoSnapshot,
  // The snapshot has no main-pass camera or no static instances.
  kIncomplete,
  // Draw coverage was not collected for this frame.
  kNoCoverage,
  // A main-pass draw of a placed mesh with an unshared signature mapped to
  // no placement, so a required instance would be omitted.
  kUnresolvedCoverage,
  // The main pass drew no static placement. Placed draws whose guest clip
  // rows agree with the level data are the only evidence that the guest is
  // showing this level, so such a frame is not the supported scene.
  kNoPlacements,
  // A placed main-pass draw disagreed with the native placement and camera.
  kClipDisagreement,
  // A main-pass placement has a drawn subset that the native draw would not
  // reproduce: no resolved diffuse texture, a layered material, or, decided
  // by the renderer, a texture that failed to decode or upload.
  kSubstituteMaterial,
  // Decided by the renderer: static assets are not resident yet.
  kAssetsNotReady,
  // Decided by the renderer: invalid context, unsupported backend, or a
  // failed pipeline or asset.
  kRendererError,
  kCount,
};

const char *StaticFrameDecisionName(StaticFrameDecision decision);

// Classifies the snapshot for the command frame being presented. Only the
// snapshot, its coverage, and the covered placements' material tables are
// checked; asset residency and texture upload are the caller's.
StaticFrameDecision ClassifyStaticFrame(const SceneSnapshot *snapshot,
                                        uint64_t command_frame_token);

class SceneCollector final {
public:
  explicit SceneCollector(size_t maximum_static_instances = 100000);

  void SetContentRevision(uint64_t revision);
  bool SetStaticInstances(std::vector<StaticSceneInstance> instances);
  void RecordCamera(const SceneCamera &camera);
  void RecordCoverage(StaticCoverage coverage);
  bool RecordStaticInstance(const StaticSceneInstance &instance);
  std::shared_ptr<const SceneSnapshot> Publish(uint64_t frame_token,
                                                uint64_t guest_frame_token = 0);
  std::shared_ptr<const SceneSnapshot> latest() const;
  void Reset();

private:
  const size_t maximum_static_instances_;
  mutable std::mutex pending_mutex_;
  uint64_t content_revision_ = 0;
  std::shared_ptr<const std::vector<StaticSceneInstance>>
      persistent_instances_;
  std::optional<SceneCamera> pending_camera_;
  std::shared_ptr<const StaticCoverage> pending_coverage_;
  std::vector<StaticSceneInstance> pending_instances_;
  bool pending_overflow_ = false;
  std::atomic<std::shared_ptr<const SceneSnapshot>> latest_;
};

} // namespace bfbc2

#endif // BFBC2_SCENE_SNAPSHOT_H_
