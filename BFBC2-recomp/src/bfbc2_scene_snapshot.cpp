// bfbc2_recomp - ReXGlue Recompiled Project

#include "bfbc2_scene_snapshot.h"

#include <algorithm>
#include <utility>

namespace bfbc2 {

const char *StaticFrameDecisionName(StaticFrameDecision decision) {
  switch (decision) {
  case StaticFrameDecision::kNative:
    return "native";
  case StaticFrameDecision::kNoSnapshot:
    return "no-snapshot";
  case StaticFrameDecision::kIncomplete:
    return "incomplete";
  case StaticFrameDecision::kNoCoverage:
    return "no-coverage";
  case StaticFrameDecision::kUnresolvedCoverage:
    return "unresolved-coverage";
  case StaticFrameDecision::kNoPlacements:
    return "no-placements";
  case StaticFrameDecision::kClipDisagreement:
    return "clip-disagreement";
  case StaticFrameDecision::kSubstituteMaterial:
    return "substitute-material";
  case StaticFrameDecision::kAssetsNotReady:
    return "assets-not-ready";
  case StaticFrameDecision::kRendererError:
    return "renderer-error";
  case StaticFrameDecision::kCount:
    break;
  }
  return "unknown";
}

StaticFrameDecision ClassifyStaticFrame(const SceneSnapshot *snapshot,
                                        uint64_t command_frame_token) {
  if (!snapshot || snapshot->frame_token != command_frame_token) {
    return StaticFrameDecision::kNoSnapshot;
  }
  if (!snapshot->complete()) {
    return StaticFrameDecision::kIncomplete;
  }
  const StaticCoverage *coverage = snapshot->coverage.get();
  if (!coverage) {
    return StaticFrameDecision::kNoCoverage;
  }
  if (!coverage->main_pass_resolved()) {
    return StaticFrameDecision::kUnresolvedCoverage;
  }
  if (coverage->main_instances.empty()) {
    return StaticFrameDecision::kNoPlacements;
  }
  if (coverage->clip_checked_draws != coverage->main_placed_draws ||
      coverage->clip_agreeing_draws != coverage->clip_checked_draws) {
    return StaticFrameDecision::kClipDisagreement;
  }
  const auto *instances = snapshot->static_instances.get();
  for (uint32_t index : coverage->main_instances) {
    if (!instances || index >= instances->size()) {
      return StaticFrameDecision::kUnresolvedCoverage;
    }
    const auto &materials = (*instances)[index].subset_materials;
    if (!materials ||
        std::any_of(materials->begin(), materials->end(),
                    [](const StaticSubsetMaterial &material) {
                      return material.substitute();
                    })) {
      return StaticFrameDecision::kSubstituteMaterial;
    }
  }
  return StaticFrameDecision::kNative;
}

SceneCollector::SceneCollector(size_t maximum_static_instances)
    : maximum_static_instances_(maximum_static_instances), latest_(nullptr) {}

void SceneCollector::SetContentRevision(uint64_t revision) {
  std::lock_guard lock(pending_mutex_);
  content_revision_ = revision;
}

bool SceneCollector::SetStaticInstances(
    std::vector<StaticSceneInstance> instances) {
  if (instances.size() > maximum_static_instances_) {
    return false;
  }
  auto immutable = std::make_shared<const std::vector<StaticSceneInstance>>(
      std::move(instances));
  std::lock_guard lock(pending_mutex_);
  persistent_instances_ = std::move(immutable);
  return true;
}

void SceneCollector::RecordCamera(const SceneCamera &camera) {
  std::lock_guard lock(pending_mutex_);
  pending_camera_ = camera;
}

void SceneCollector::RecordCoverage(StaticCoverage coverage) {
  auto immutable =
      std::make_shared<const StaticCoverage>(std::move(coverage));
  std::lock_guard lock(pending_mutex_);
  pending_coverage_ = std::move(immutable);
}

bool SceneCollector::RecordStaticInstance(
    const StaticSceneInstance &instance) {
  std::lock_guard lock(pending_mutex_);
  if (pending_instances_.size() >= maximum_static_instances_) {
    pending_overflow_ = true;
    return false;
  }
  pending_instances_.push_back(instance);
  return true;
}

std::shared_ptr<const SceneSnapshot>
SceneCollector::Publish(uint64_t frame_token, uint64_t guest_frame_token) {
  auto snapshot = std::make_shared<SceneSnapshot>();
  {
    std::lock_guard lock(pending_mutex_);
    snapshot->frame_token = frame_token;
    snapshot->guest_frame_token = guest_frame_token;
    snapshot->content_revision = content_revision_;
    snapshot->camera = std::move(pending_camera_);
    snapshot->coverage = std::move(pending_coverage_);
    if (pending_instances_.empty()) {
      snapshot->static_instances = persistent_instances_;
    } else {
      snapshot->static_instances =
          std::make_shared<const std::vector<StaticSceneInstance>>(
              std::move(pending_instances_));
    }
    if (pending_overflow_) {
      snapshot->state = SceneSnapshotState::kCaptureOverflow;
    } else if (!snapshot->camera) {
      snapshot->state = SceneSnapshotState::kMissingCamera;
    } else if (!snapshot->static_instances ||
               snapshot->static_instances->empty()) {
      snapshot->state = SceneSnapshotState::kMissingStaticInstances;
    } else {
      snapshot->state = SceneSnapshotState::kComplete;
    }
    pending_camera_.reset();
    pending_coverage_.reset();
    pending_instances_.clear();
    pending_overflow_ = false;
  }
  snapshot->published_at = std::chrono::steady_clock::now();
  latest_.store(snapshot, std::memory_order_release);
  return snapshot;
}

std::shared_ptr<const SceneSnapshot> SceneCollector::latest() const {
  return latest_.load(std::memory_order_acquire);
}

void SceneCollector::Reset() {
  {
    std::lock_guard lock(pending_mutex_);
    content_revision_ = 0;
    persistent_instances_.reset();
    pending_camera_.reset();
    pending_coverage_.reset();
    pending_instances_.clear();
    pending_overflow_ = false;
  }
  latest_.store(nullptr, std::memory_order_release);
}

} // namespace bfbc2
