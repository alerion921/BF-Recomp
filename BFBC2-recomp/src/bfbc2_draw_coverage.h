// bfbc2_recomp - ReXGlue Recompiled Project

#ifndef BFBC2_DRAW_COVERAGE_H_
#define BFBC2_DRAW_COVERAGE_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "bfbc2_scene_snapshot.h"

namespace bfbc2 {

// FNV-1a over index data exactly as stored in MeshData and guest memory
// (big-endian 16-bit words), so both sides hash the same bytes.
inline uint64_t HashIndexData(std::span<const uint8_t> bytes) {
  uint64_t hash = 0xCBF29CE484222325ull;
  for (const uint8_t byte : bytes) {
    hash ^= byte;
    hash *= 0x100000001B3ull;
  }
  return hash;
}

// One key per (index count, index hash) signature.
inline uint64_t SignatureKey(uint32_t index_count, uint64_t index_hash) {
  return index_hash ^ (uint64_t(index_count) * 0x9E3779B97F4A7C15ull);
}

// Three rows of a column-vector object-to-world matrix, as the guest uploads
// them in consecutive float4 constants.
using GuestWorldRows = std::array<float, 12>;
// Four rows of a column-vector object-to-clip matrix.
using GuestClipRows = std::array<float, 16>;

// A world transform found in one draw's constants, with the object-to-clip
// rows that the same constant layout uploads beside it.
struct CoverageWorldCandidate {
  GuestWorldRows world{};
  GuestClipRows clip{};
};

struct CoverageInstanceMatch {
  uint32_t instance = 0;
  // Index of the candidate that matched.
  size_t candidate = 0;
};

// Relative clip error below which native and guest geometry are treated as
// landing on the same pixels.
constexpr float kClipAgreementTolerance = 1.0e-3f;

// Maps guest draws to static placements. A draw matches a placed mesh when
// its index count and index-data hash equal one of the mesh's subset
// signatures (any LOD). It maps to a placement when one of the draw's
// candidate worlds has that placement's translation and rotation. Rotation
// separates different pieces placed at one origin. Signatures marked
// StaticDrawSignature::shared also occur in other level meshes; unplaced
// draws of them are reported as ambiguous.
class StaticCoverageIndex final {
public:
  explicit StaticCoverageIndex(
      const std::vector<StaticSceneInstance> &instances,
      float translation_tolerance = 0.05f,
      float rotation_tolerance = 0.01f);

  bool empty() const { return signatures_.empty(); }
  size_t signature_count() const { return signatures_.size(); }
  size_t instance_count() const { return transforms_.size(); }

  // Cheap pre-filter: whether any signature has this index count. Only these
  // draws need their index data hashed.
  bool IsCandidateIndexCount(uint32_t index_count) const {
    return index_counts_.contains(index_count);
  }
  bool HasSignature(uint32_t index_count, uint64_t index_hash) const;
  // The nearest matching placement of a mesh that has this signature.
  std::optional<CoverageInstanceMatch> FindInstance(
      uint32_t index_count, uint64_t index_hash,
      std::span<const CoverageWorldCandidate> candidates) const;
  // Explains a signature match that FindInstance could not place: how many
  // meshes share the signature and the nearest of their placements,
  // ignoring the tolerances. pass_group is left for the caller.
  StaticUnplacedDraw DescribeUnplaced(
      uint32_t index_count, uint64_t index_hash,
      std::span<const CoverageWorldCandidate> candidates) const;
  // Largest difference between the guest's object-to-clip x, y, and w rows
  // and the native placement times a row-vector view-projection, relative
  // to the largest native element. Depth is excluded because the native
  // projection uses its own depth mapping.
  float ClipError(uint32_t instance,
                  const std::array<float, 16> &view_projection,
                  const GuestClipRows &guest) const;

private:
  float translation_tolerance_squared_;
  float rotation_tolerance_;
  std::unordered_set<uint32_t> index_counts_;
  std::unordered_set<uint64_t> shared_signatures_;
  // Signature key to every placement of a mesh with that signature.
  std::unordered_map<uint64_t, std::vector<uint32_t>> signatures_;
  // Row-vector DBX transforms, translation in the last row.
  std::vector<std::array<float, 16>> transforms_;
  // Per placement, the mesh's shared signature list; equal pointers mean
  // the same mesh.
  std::vector<const void *> meshes_;
};

// Accumulates one command frame of signature matches, tagged with the pass
// census group of each draw, and resolves the main-pass set at the swap.
class DrawCoverageCollector final {
public:
  void AddMatch(std::optional<size_t> pass_group,
                std::optional<uint32_t> instance,
                std::optional<GuestClipRows> clip = std::nullopt);
  // A matched draw that mapped to no placement, with its description. It is
  // reported in StaticCoverage::main_unplaced when it is in the main pass.
  void AddUnplacedMatch(std::optional<size_t> pass_group,
                        const StaticUnplacedDraw &unplaced);
  void AddCandidate() { ++candidate_draws_; }
  // main_groups lists every census group that draws into the main scene's
  // color target. The main pass is split across groups because draws without
  // a decodable camera get their own group. With an index and the frame's
  // native view-projection, placed main-pass draws are checked for clip
  // agreement.
  StaticCoverage EndFrame(
      std::span<const size_t> main_groups,
      const StaticCoverageIndex *index = nullptr,
      const std::array<float, 16> *view_projection = nullptr);
  void Reset();

private:
  struct Match {
    std::optional<size_t> pass_group;
    std::optional<uint32_t> instance;
    std::optional<GuestClipRows> clip;
    std::optional<StaticUnplacedDraw> unplaced;
  };

  uint32_t candidate_draws_ = 0;
  std::vector<Match> matches_;
};

} // namespace bfbc2

#endif // BFBC2_DRAW_COVERAGE_H_
