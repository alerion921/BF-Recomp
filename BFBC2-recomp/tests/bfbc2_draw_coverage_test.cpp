#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <vector>

#include "bfbc2_draw_coverage.h"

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

using bfbc2::CoverageWorldCandidate;
using bfbc2::DrawCoverageCollector;
using bfbc2::GuestClipRows;
using bfbc2::StaticCoverage;
using bfbc2::StaticCoverageIndex;
using bfbc2::StaticDrawSignature;
using bfbc2::StaticSceneInstance;
using bfbc2::StaticUnplacedDraw;
using Matrix = std::array<float, 16>;
using Translation = std::array<float, 3>;

constexpr std::array<uint8_t, 6> kStoneIndices = {0, 0, 0, 1, 0, 2};
constexpr std::array<uint8_t, 6> kBlockIndices = {0, 2, 0, 1, 0, 0};
constexpr std::array<uint8_t, 8> kBlockLod1Indices = {0, 0, 0, 1,
                                                      0, 2, 0, 3};
// Row-vector view-projection with a perspective w = -z.
constexpr Matrix kViewProjection = {2.0f, 0.0f, 0.0f,  0.0f,  //
                                    0.0f, 3.0f, 0.0f,  0.0f,  //
                                    0.0f, 0.0f, -1.0f, -1.0f, //
                                    0.5f, 0.0f, -0.1f, 0.0f};

std::shared_ptr<const std::vector<StaticDrawSignature>>
MakeSignatures(std::vector<std::vector<uint8_t>> subsets) {
  auto signatures = std::make_shared<std::vector<StaticDrawSignature>>();
  uint8_t lod = 0;
  for (const std::vector<uint8_t> &indices : subsets) {
    signatures->push_back({uint32_t(indices.size() / 2),
                           bfbc2::HashIndexData(indices), lod++});
  }
  return signatures;
}

// Row-vector DBX transform, optionally yawed 90 degrees about Y.
Matrix MakeTransform(const Translation &translation, bool yawed = false) {
  Matrix transform{};
  if (yawed) {
    transform[2] = -1.0f;
    transform[5] = 1.0f;
    transform[8] = 1.0f;
  } else {
    transform[0] = 1.0f;
    transform[5] = 1.0f;
    transform[10] = 1.0f;
  }
  transform[12] = translation[0];
  transform[13] = translation[1];
  transform[14] = translation[2];
  transform[15] = 1.0f;
  return transform;
}

StaticSceneInstance MakeInstance(
    std::shared_ptr<const std::vector<StaticDrawSignature>> signatures,
    const Translation &translation, bool yawed = false) {
  StaticSceneInstance instance;
  instance.draw_signatures = std::move(signatures);
  instance.transform = MakeTransform(translation, yawed);
  return instance;
}

// The guest uploads column-vector rows: the transpose of the DBX matrix.
CoverageWorldCandidate GuestWorld(const Matrix &transform) {
  CoverageWorldCandidate candidate;
  for (size_t row = 0; row < 3; ++row) {
    for (size_t column = 0; column < 4; ++column) {
      candidate.world[row * 4 + column] = transform[column * 4 + row];
    }
  }
  return candidate;
}

GuestClipRows GuestClip(const Matrix &transform) {
  GuestClipRows clip{};
  for (size_t row = 0; row < 4; ++row) {
    for (size_t column = 0; column < 4; ++column) {
      float value = 0.0f;
      for (size_t k = 0; k < 4; ++k) {
        value += transform[column * 4 + k] * kViewProjection[k * 4 + row];
      }
      clip[row * 4 + column] = value;
    }
  }
  return clip;
}

uint64_t Hash(std::span<const uint8_t> bytes) {
  return bfbc2::HashIndexData(bytes);
}

std::optional<uint32_t>
Find(const StaticCoverageIndex &index, uint32_t index_count, uint64_t hash,
     std::vector<CoverageWorldCandidate> candidates) {
  const auto match = index.FindInstance(index_count, hash, candidates);
  return match ? std::optional(match->instance) : std::nullopt;
}

std::vector<StaticSceneInstance> MakeScene() {
  const auto stone = MakeSignatures(
      {{kStoneIndices.begin(), kStoneIndices.end()}});
  const auto block = MakeSignatures(
      {{kBlockIndices.begin(), kBlockIndices.end()},
       {kBlockLod1Indices.begin(), kBlockLod1Indices.end()}});
  return {MakeInstance(stone, {10.0f, 0.0f, 5.0f}),
          MakeInstance(stone, {-20.0f, 1.0f, 3.0f}),
          MakeInstance(block, {10.0f, 0.0f, 5.0f}),
          MakeInstance(nullptr, {0.0f, 0.0f, 0.0f}),
          MakeInstance(stone, {10.0f, 0.0f, 5.0f}, true)};
}

bool TestHashesBytesInOrder() {
  CHECK(Hash(kStoneIndices) == Hash(kStoneIndices));
  CHECK(Hash(kStoneIndices) != Hash(kBlockIndices));
  CHECK(Hash({}) == 0xCBF29CE484222325ull);
  return true;
}

bool TestIndexesSignatures() {
  const StaticCoverageIndex index(MakeScene());
  CHECK(index.instance_count() == 5);
  CHECK(index.signature_count() == 3);
  CHECK(index.IsCandidateIndexCount(3));
  CHECK(index.IsCandidateIndexCount(4));
  CHECK(!index.IsCandidateIndexCount(6));
  CHECK(index.HasSignature(3, Hash(kStoneIndices)));
  CHECK(index.HasSignature(4, Hash(kBlockLod1Indices)));
  // The same bytes with another count are a different signature.
  CHECK(!index.HasSignature(4, Hash(kStoneIndices)));
  return true;
}

bool TestFindsPlacementByMeshAndWorld() {
  const StaticCoverageIndex index(MakeScene());
  const CoverageWorldCandidate near_first =
      GuestWorld(MakeTransform({10.02f, 0.0f, 4.99f}));
  // The stone and the block share a position; the signature decides.
  CHECK(Find(index, 3, Hash(kStoneIndices), {near_first}) == 0u);
  CHECK(Find(index, 3, Hash(kBlockIndices), {near_first}) == 2u);
  CHECK(Find(index, 4, Hash(kBlockLod1Indices), {near_first}) == 2u);
  // Two stones share a position; the rotation decides.
  const CoverageWorldCandidate yawed =
      GuestWorld(MakeTransform({10.0f, 0.0f, 5.0f}, true));
  CHECK(Find(index, 3, Hash(kStoneIndices), {yawed}) == 4u);
  CHECK(!Find(index, 3, Hash(kBlockIndices), {yawed}));
  const CoverageWorldCandidate second =
      GuestWorld(MakeTransform({-20.0f, 1.0f, 3.0f}));
  CHECK(Find(index, 3, Hash(kStoneIndices), {second}) == 1u);
  CHECK(!Find(index, 3, Hash(kBlockIndices), {second}));
  const CoverageWorldCandidate outside =
      GuestWorld(MakeTransform({10.1f, 0.0f, 5.0f}));
  CHECK(!Find(index, 3, Hash(kStoneIndices), {outside}));
  // Any candidate layout may match; the match reports which one.
  const CoverageWorldCandidate far =
      GuestWorld(MakeTransform({100.0f, 0.0f, 0.0f}));
  const std::array<CoverageWorldCandidate, 2> candidates = {far, second};
  const auto match = index.FindInstance(3, Hash(kStoneIndices), candidates);
  CHECK(match && match->instance == 1u && match->candidate == 1u);
  CHECK(!Find(index, 3, Hash(kStoneIndices), {}));
  CHECK(!Find(index, 9, Hash(kStoneIndices), {near_first}));
  return true;
}

bool TestClipError() {
  const std::vector<StaticSceneInstance> scene = MakeScene();
  const StaticCoverageIndex index(scene);
  GuestClipRows clip = GuestClip(scene[4].transform);
  CHECK(index.ClipError(4, kViewProjection, clip) < 1.0e-6f);
  // The guest's depth row is ignored.
  clip[2 * 4 + 3] += 5.0f;
  CHECK(index.ClipError(4, kViewProjection, clip) < 1.0e-6f);
  // Another placement projects elsewhere.
  CHECK(index.ClipError(1, kViewProjection, clip) >
        bfbc2::kClipAgreementTolerance);
  clip[0 * 4 + 3] += 0.5f;
  CHECK(index.ClipError(4, kViewProjection, clip) >
        bfbc2::kClipAgreementTolerance);
  return true;
}

bool TestCollectsMainAndAllPasses() {
  DrawCoverageCollector collector;
  collector.AddCandidate();
  collector.AddMatch(0, 2u);
  collector.AddMatch(0, 2u);
  collector.AddMatch(1, 1u);
  collector.AddMatch(1, 0u);
  collector.AddMatch(std::nullopt, 3u);
  const std::array<size_t, 1> main_group = {1};
  StaticCoverage coverage = collector.EndFrame(main_group);
  CHECK(coverage.candidate_draws == 6);
  CHECK(coverage.matched_draws == 5);
  CHECK(coverage.placed_draws == 5);
  CHECK(coverage.main_matched_draws == 2);
  CHECK(coverage.main_placed_draws == 2);
  CHECK((coverage.main_instances == std::vector<uint32_t>{0, 1}));
  CHECK((coverage.all_instances == std::vector<uint32_t>{0, 1, 2, 3}));
  CHECK(coverage.main_pass_resolved());
  CHECK(coverage.passes.size() == 2);
  CHECK(coverage.passes[0].pass_group == 0);
  CHECK(coverage.passes[0].matched_draws == 2);
  CHECK(coverage.passes[1].pass_group == 1);
  CHECK(coverage.passes[1].placed_draws == 2);
  // Without an index and camera, nothing is clip-checked.
  CHECK(coverage.clip_checked_draws == 0);

  collector.AddMatch(1, std::nullopt);
  collector.AddMatch(1, 0u);
  coverage = collector.EndFrame(main_group);
  CHECK(coverage.candidate_draws == 2);
  CHECK(coverage.main_matched_draws == 2);
  CHECK(coverage.main_placed_draws == 1);
  CHECK(!coverage.main_pass_resolved());
  CHECK(coverage.passes.size() == 1);
  CHECK(coverage.passes[0].matched_draws == 2);
  CHECK(coverage.passes[0].placed_draws == 1);

  collector.AddMatch(0, 0u);
  coverage = collector.EndFrame({});
  CHECK(!coverage.has_main_pass);
  CHECK(coverage.main_instances.empty());
  CHECK(coverage.all_instances.size() == 1);
  CHECK(!coverage.main_pass_resolved());
  return true;
}

bool TestMainPassSpansGroups() {
  // Main-target draws with and without a decoded camera land in separate
  // census groups; both count as the main pass.
  DrawCoverageCollector collector;
  collector.AddMatch(2, 4u);
  collector.AddMatch(5, 1u);
  collector.AddMatch(3, 0u);
  const std::array<size_t, 2> main_groups = {2, 5};
  const StaticCoverage coverage = collector.EndFrame(main_groups);
  CHECK(coverage.main_matched_draws == 2);
  CHECK((coverage.main_instances == std::vector<uint32_t>{1, 4}));
  CHECK((coverage.all_instances == std::vector<uint32_t>{0, 1, 4}));
  return true;
}

bool TestChecksMainPassClipAgreement() {
  const std::vector<StaticSceneInstance> scene = MakeScene();
  const StaticCoverageIndex index(scene);
  DrawCoverageCollector collector;
  collector.AddMatch(1, 4u, GuestClip(scene[4].transform));
  collector.AddMatch(1, 1u, GuestClip(scene[4].transform));
  collector.AddMatch(1, 0u);
  // Shadow-pass clip rows use another camera and are not checked.
  collector.AddMatch(0, 2u, GuestClip(scene[1].transform));
  const std::array<size_t, 1> main_group = {1};
  const StaticCoverage coverage =
      collector.EndFrame(main_group, &index, &kViewProjection);
  CHECK(coverage.main_placed_draws == 3);
  CHECK(coverage.clip_checked_draws == 2);
  CHECK(coverage.clip_agreeing_draws == 1);
  CHECK(coverage.max_clip_error > bfbc2::kClipAgreementTolerance);
  return true;
}

bool TestDescribesUnplacedMatches() {
  const std::vector<StaticSceneInstance> scene = MakeScene();
  const StaticCoverageIndex index(scene);
  // The block's first LOD has one placement. A draw at its origin, yawed
  // 90 degrees, has the translation but not the rotation.
  const CoverageWorldCandidate yawed_block =
      GuestWorld(MakeTransform({10.0f, 0.0f, 5.0f}, true));
  CHECK(!Find(index, 3, Hash(kBlockIndices), {yawed_block}));
  StaticUnplacedDraw unplaced =
      index.DescribeUnplaced(3, Hash(kBlockIndices), {&yawed_block, 1});
  CHECK(unplaced.index_count == 3);
  CHECK(unplaced.signature_meshes == 1);
  CHECK(unplaced.nearest_instance == 2u);
  CHECK(unplaced.nearest_distance < 1.0e-6f);
  CHECK(std::abs(unplaced.nearest_rotation_degrees - 90.0f) < 0.01f);
  CHECK(unplaced.translation[0] == 10.0f && unplaced.translation[2] == 5.0f);

  const CoverageWorldCandidate far =
      GuestWorld(MakeTransform({-19.0f, 1.0f, 3.0f}));
  unplaced = index.DescribeUnplaced(3, Hash(kStoneIndices), {&far, 1});
  CHECK(unplaced.nearest_instance == 1u);
  CHECK(std::abs(unplaced.nearest_distance - 1.0f) < 1.0e-5f);
  CHECK(unplaced.nearest_rotation_degrees < 0.1f);
  // Without a usable world, only the signature is described.
  unplaced = index.DescribeUnplaced(3, Hash(kStoneIndices), {});
  CHECK(!unplaced.nearest_instance);
  CHECK(unplaced.signature_meshes == 1);
  CHECK(index.DescribeUnplaced(9, 0, {&far, 1}).signature_meshes == 0);

  // Only main-pass unplaced matches are listed, tagged with their group.
  DrawCoverageCollector collector;
  StaticUnplacedDraw detail;
  detail.index_count = 3;
  collector.AddUnplacedMatch(0, detail);
  collector.AddUnplacedMatch(1, detail);
  collector.AddMatch(1, 0u);
  const std::array<size_t, 1> main_group = {1};
  const StaticCoverage coverage = collector.EndFrame(main_group);
  CHECK(coverage.candidate_draws == 3);
  CHECK(coverage.main_matched_draws == 2);
  CHECK(coverage.main_placed_draws == 1);
  CHECK(coverage.main_unplaced.size() == 1);
  CHECK(coverage.main_unplaced[0].pass_group == 1);
  CHECK(coverage.main_unplaced[0].index_count == 3);
  return true;
}

bool TestSharedSignaturesAreAmbiguous() {
  // The stone's index data also occurs in another level mesh; the block's
  // does not.
  const auto shared_stone =
      std::make_shared<const std::vector<StaticDrawSignature>>(
          std::vector<StaticDrawSignature>{
              {3, Hash(kStoneIndices), 0, true}});
  const auto block =
      MakeSignatures({{kBlockIndices.begin(), kBlockIndices.end()}});
  const StaticCoverageIndex index(
      std::vector<StaticSceneInstance>{
          MakeInstance(shared_stone, {0.0f, 0.0f, 0.0f}),
          MakeInstance(block, {5.0f, 0.0f, 0.0f})});
  const CoverageWorldCandidate elsewhere =
      GuestWorld(MakeTransform({50.0f, 0.0f, 0.0f}));
  const StaticUnplacedDraw stone =
      index.DescribeUnplaced(3, Hash(kStoneIndices), {&elsewhere, 1});
  const StaticUnplacedDraw unique_block =
      index.DescribeUnplaced(3, Hash(kBlockIndices), {&elsewhere, 1});
  CHECK(stone.shared_signature);
  CHECK(!unique_block.shared_signature);

  DrawCoverageCollector collector;
  const std::array<size_t, 1> main_group = {1};
  collector.AddMatch(1, 0u);
  collector.AddUnplacedMatch(1, stone);
  // Outside the main pass, ambiguity is not counted.
  collector.AddUnplacedMatch(0, stone);
  StaticCoverage coverage = collector.EndFrame(main_group);
  CHECK(coverage.main_matched_draws == 2);
  CHECK(coverage.main_ambiguous_draws == 1);
  CHECK(coverage.main_pass_resolved());

  collector.AddUnplacedMatch(1, stone);
  collector.AddUnplacedMatch(1, unique_block);
  coverage = collector.EndFrame(main_group);
  CHECK(coverage.main_ambiguous_draws == 1);
  CHECK(coverage.main_unplaced.size() == 2);
  CHECK(!coverage.main_pass_resolved());
  return true;
}

} // namespace

int main() {
  const bool passed =
      TestHashesBytesInOrder() && TestIndexesSignatures() &&
      TestFindsPlacementByMeshAndWorld() && TestClipError() &&
      TestCollectsMainAndAllPasses() && TestMainPassSpansGroups() &&
      TestChecksMainPassClipAgreement() && TestDescribesUnplacedMatches() &&
      TestSharedSignaturesAreAmbiguous();
  if (!passed) {
    return 1;
  }
  std::puts("bfbc2_draw_coverage_test passed");
  return 0;
}
