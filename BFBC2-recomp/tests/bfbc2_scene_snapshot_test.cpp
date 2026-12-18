#include <array>
#include <cstdio>
#include <initializer_list>
#include <memory>
#include <string_view>
#include <vector>

#include "bfbc2_scene_snapshot.h"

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

bool Run() {
  bfbc2::SceneCollector collector(1);
  CHECK(!collector.latest());

  auto first = collector.Publish(7);
  CHECK(first->frame_token == 7);
  CHECK(first->state == bfbc2::SceneSnapshotState::kMissingCamera);

  bfbc2::SceneCamera camera;
  camera.view[0] = 1.0f;
  collector.SetContentRevision(42);
  collector.RecordCamera(camera);
  auto camera_only = collector.Publish(8);
  CHECK(camera_only->content_revision == 42);
  CHECK(camera_only->camera.has_value());
  CHECK(camera_only->state ==
        bfbc2::SceneSnapshotState::kMissingStaticInstances);

  bfbc2::StaticSceneInstance instance;
  instance.mesh.package_path = "game:levels/sp_02/level-00.fbrb";
  instance.mesh.resource_path = "objects/test.res";
  instance.mesh.resource_type = "MeshData";
  instance.transform[0] = 1.0f;
  collector.RecordCamera(camera);
  CHECK(collector.RecordStaticInstance(instance));
  auto complete = collector.Publish(9);
  CHECK(complete->complete());
  CHECK(complete->static_instances->size() == 1);
  CHECK(collector.latest() == complete);

  collector.RecordCamera(camera);
  CHECK(collector.RecordStaticInstance(instance));
  CHECK(!collector.RecordStaticInstance(instance));
  auto overflow = collector.Publish(10);
  CHECK(overflow->state == bfbc2::SceneSnapshotState::kCaptureOverflow);

  auto reset_frame = collector.Publish(11);
  CHECK(!reset_frame->static_instances);
  CHECK(reset_frame->state == bfbc2::SceneSnapshotState::kMissingCamera);

  std::vector<bfbc2::StaticSceneInstance> persistent(1);
  CHECK(collector.SetStaticInstances(std::move(persistent)));
  collector.RecordCamera(camera);
  auto persistent_frame = collector.Publish(12);
  CHECK(persistent_frame->static_instances->size() == 1);
  collector.RecordCamera(camera);
  auto reused_frame = collector.Publish(13);
  CHECK(reused_frame->static_instances ==
        persistent_frame->static_instances);
  collector.Reset();
  CHECK(!collector.latest());
  return true;
}

bool ClassifiesStaticFrames() {
  using bfbc2::ClassifyStaticFrame;
  using bfbc2::StaticFrameDecision;

  CHECK(ClassifyStaticFrame(nullptr, 5) == StaticFrameDecision::kNoSnapshot);
  bfbc2::SceneSnapshot snapshot;
  snapshot.frame_token = 5;
  snapshot.state = bfbc2::SceneSnapshotState::kComplete;
  CHECK(ClassifyStaticFrame(&snapshot, 6) == StaticFrameDecision::kNoSnapshot);
  CHECK(ClassifyStaticFrame(&snapshot, 5) == StaticFrameDecision::kNoCoverage);
  snapshot.state = bfbc2::SceneSnapshotState::kMissingCamera;
  CHECK(ClassifyStaticFrame(&snapshot, 5) == StaticFrameDecision::kIncomplete);
  snapshot.state = bfbc2::SceneSnapshotState::kComplete;

  using bfbc2::StaticMaterialFallbackReason;
  const auto material_table =
      [](std::initializer_list<StaticMaterialFallbackReason> reasons) {
        auto table =
            std::make_shared<std::vector<bfbc2::StaticSubsetMaterial>>();
        for (StaticMaterialFallbackReason reason : reasons) {
          bfbc2::StaticSubsetMaterial material;
          material.fallback_reason = reason;
          table->push_back(material);
        }
        return std::shared_ptr<const std::vector<bfbc2::StaticSubsetMaterial>>(
            std::move(table));
      };
  auto instances = std::make_shared<std::vector<bfbc2::StaticSceneInstance>>(4);
  // Depth-only subsets are skipped by the renderer, not substituted.
  for (bfbc2::StaticSceneInstance &instance : *instances) {
    instance.subset_materials =
        material_table({StaticMaterialFallbackReason::kNone,
                        StaticMaterialFallbackReason::kDepthOnlySubset});
  }
  (*instances)[1].subset_materials = material_table(
      {StaticMaterialFallbackReason::kNone,
       StaticMaterialFallbackReason::kDiffuseTextureAmbiguous});
  (*instances)[2].subset_materials = material_table(
      {StaticMaterialFallbackReason::kNoTextureCoordinates});
  snapshot.static_instances = instances;

  bfbc2::StaticCoverage coverage;
  const auto classify = [&](const bfbc2::StaticCoverage &value) {
    snapshot.coverage = std::make_shared<const bfbc2::StaticCoverage>(value);
    return ClassifyStaticFrame(&snapshot, 5);
  };
  // No main pass.
  CHECK(classify(coverage) == StaticFrameDecision::kUnresolvedCoverage);
  coverage.has_main_pass = true;
  CHECK(classify(coverage) == StaticFrameDecision::kNoPlacements);
  coverage.main_matched_draws = 4;
  coverage.main_placed_draws = 2;
  coverage.main_ambiguous_draws = 1;
  coverage.main_instances = {3};
  coverage.clip_checked_draws = 2;
  coverage.clip_agreeing_draws = 2;
  CHECK(classify(coverage) == StaticFrameDecision::kUnresolvedCoverage);
  // Ambiguous matches do not block a frame.
  coverage.main_ambiguous_draws = 2;
  CHECK(classify(coverage) == StaticFrameDecision::kNative);
  coverage.clip_agreeing_draws = 1;
  CHECK(classify(coverage) == StaticFrameDecision::kClipDisagreement);
  coverage.clip_agreeing_draws = 2;
  // Every placed draw must have been checked.
  coverage.main_placed_draws = 3;
  coverage.main_ambiguous_draws = 1;
  CHECK(classify(coverage) == StaticFrameDecision::kClipDisagreement);
  coverage.main_placed_draws = 2;
  coverage.main_ambiguous_draws = 2;
  CHECK(classify(coverage) == StaticFrameDecision::kNative);

  // A covered placement with a drawn untextured subset is a substitute.
  coverage.main_instances = {0, 1};
  CHECK(classify(coverage) == StaticFrameDecision::kSubstituteMaterial);
  coverage.main_instances = {2};
  CHECK(classify(coverage) == StaticFrameDecision::kSubstituteMaterial);
  // Placements the guest did not draw do not block the frame.
  coverage.main_instances = {0, 3};
  CHECK(classify(coverage) == StaticFrameDecision::kNative);
  // A layered subset is a substitute unless its model was decoded.
  {
    auto layered = std::make_shared<std::vector<bfbc2::StaticSubsetMaterial>>(
        *(*instances)[3].subset_materials);
    (*layered)[0].layered = true;
    (*instances)[3].subset_materials = layered;
    CHECK(classify(coverage) == StaticFrameDecision::kSubstituteMaterial);
    (*layered)[0].model = bfbc2::StaticMaterialModel::kStonesSnowStones;
    CHECK((*layered)[0].decoded_layers());
    CHECK(classify(coverage) == StaticFrameDecision::kNative);
  }
  (*instances)[3].subset_materials = nullptr;
  CHECK(classify(coverage) == StaticFrameDecision::kSubstituteMaterial);
  coverage.main_instances = {4};
  CHECK(classify(coverage) == StaticFrameDecision::kUnresolvedCoverage);

  CHECK(std::string_view(bfbc2::StaticFrameDecisionName(
            StaticFrameDecision::kSubstituteMaterial)) ==
        "substitute-material");
  CHECK(std::string_view(bfbc2::StaticFrameDecisionName(
            StaticFrameDecision::kNoPlacements)) == "no-placements");
  CHECK(std::string_view(bfbc2::StaticFrameDecisionName(
            StaticFrameDecision::kRendererError)) == "renderer-error");
  return true;
}

} // namespace

int main() { return Run() && ClassifiesStaticFrames() ? 0 : 1; }
