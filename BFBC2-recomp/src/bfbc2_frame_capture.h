// bfbc2_recomp - ReXGlue Recompiled Project

#ifndef BFBC2_FRAME_CAPTURE_H_
#define BFBC2_FRAME_CAPTURE_H_

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "bfbc2_draw_coverage.h"
#include "bfbc2_pass_census.h"
#include "bfbc2_scene_snapshot.h"
#include "bfbc2_xenos_camera.h"

namespace rex::graphics {
struct GuestCommandSwapObservation;
struct GuestDrawObservation;
struct GuestFrameBoundaryObservation;
}

namespace rex {
class Runtime;
}

namespace bfbc2 {

// The main-pass camera of one command frame: eye position and the camera
// z axis (view forward is -camera_z).
struct MainPassCamera {
  uint64_t token = 0;
  std::array<float, 3> eye{};
  std::array<float, 3> camera_z{};
};

// Publishes one scene snapshot per command-processor swap. Draw observations
// and the command swap both run on the command-processor thread, so the camera
// in a snapshot comes from the same frame that the native renderer replaces
// immediately afterwards. The guest VdSwap boundary is tracked separately as
// a guest-state token.
class FrameCapture final {
public:
  FrameCapture() = default;
  ~FrameCapture();

  FrameCapture(const FrameCapture &) = delete;
  FrameCapture &operator=(const FrameCapture &) = delete;

  bool Start(rex::Runtime &runtime);
  bool OnPostLaunchModule();
  void Shutdown();

  SceneCollector &collector() { return collector_; }
  // Enables per-draw coverage against these placements. The index must
  // describe the instances given to the collector.
  void SetCoverageIndex(std::shared_ptr<const StaticCoverageIndex> index);
  std::shared_ptr<const SceneSnapshot> latest() const {
    return collector_.latest();
  }
  // Camera of the latest command frame that had a main pass.
  std::optional<MainPassCamera> latest_camera() const;
  // Dumps the next command frame's per-draw constants to path, in the
  // bfbc2_native_render_constant_dump_frame format. Returns false while a
  // dump is pending.
  bool RequestConstantDump(std::string path);
  // Token of the most recent command swap. A snapshot whose frame_token
  // differs was not published for the frame being presented.
  uint64_t command_frame_token() const {
    return command_frame_token_.load(std::memory_order_acquire);
  }

private:
  static void FrameBoundaryThunk(
      const rex::graphics::GuestFrameBoundaryObservation &observation,
      void *user_data);
  static void DrawThunk(
      const rex::graphics::GuestDrawObservation &observation,
      void *user_data);
  static void CommandSwapThunk(
      const rex::graphics::GuestCommandSwapObservation &observation,
      void *user_data);
  void OnFrameBoundary(
      const rex::graphics::GuestFrameBoundaryObservation &observation);
  void OnGuestDraw(
      const rex::graphics::GuestDrawObservation &observation);
  void OnCommandSwap(
      const rex::graphics::GuestCommandSwapObservation &observation);
  bool ShouldLogCensus(const PassCensusFrame &frame, uint64_t token);
  void ObserveCoverage(
      const rex::graphics::GuestDrawObservation &observation,
      std::optional<size_t> pass_group);
  void WriteConstantDump(uint64_t token);

  rex::Runtime *runtime_ = nullptr;
  std::atomic<uint64_t> guest_frame_token_{0};
  std::atomic<uint64_t> command_frame_token_{0};
  bool started_ = false;
  bool revision_verified_ = false;
  bool first_frame_logged_ = false;
  bool first_command_frame_logged_ = false;
  bool first_complete_frame_logged_ = false;
  bool first_draw_logged_ = false;
  bool first_object_camera_logged_ = false;
  bool first_view_projection_camera_logged_ = false;
  bool first_block_camera_logged_ = false;
  uint32_t census_interval_ = 0;
  uint32_t census_change_logs_ = 0;
  std::optional<PassKey> last_main_pass_target_;
  // Last decode of the c188-c195 block, cached while those words are
  // unchanged. Used only for draws without the per-object layout.
  std::optional<XenosCameraCandidate> block_camera_;
  std::array<uint32_t, 32> cached_camera_constants_{};
  uint64_t cached_camera_hash_ = 0;
  bool has_cached_camera_constants_ = false;
  PassCensus census_;
  std::shared_ptr<const StaticCoverageIndex> coverage_index_;
  DrawCoverageCollector coverage_;
  bool first_main_coverage_logged_ = false;
  // Opt-in raw per-draw register dump for one command frame.
  uint64_t constant_dump_token_ = 0;
  std::string constant_dump_path_;
  std::vector<uint32_t> constant_dump_;
  uint32_t constant_dump_draws_ = 0;
  bool constant_dump_written_ = false;
  mutable std::mutex camera_mutex_;
  std::optional<MainPassCamera> latest_camera_;
  std::mutex dump_request_mutex_;
  std::string requested_dump_path_;
  SceneCollector collector_;
};

} // namespace bfbc2

#endif // BFBC2_FRAME_CAPTURE_H_
