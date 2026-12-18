// bfbc2_recomp - ReXGlue Recompiled Project

#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rex::graphics {
struct GuestFrameBoundaryObservation;
}
namespace rex {
class Runtime;
}

namespace bfbc2 {

struct MeasurementPercentiles {
  double mean = 0.0;
  double median = 0.0;
  double p95 = 0.0;
  double p99 = 0.0;
  double maximum = 0.0;
};

std::optional<MeasurementPercentiles> CalculateMeasurementPercentiles(
    std::span<const double> samples);

enum class MeasurementThreadRole {
  kOther,
  kCommandProcessor,
  kCommandProcessorWorker,
  kGameThread,
};

MeasurementThreadRole ClassifyMeasurementThreadName(std::string_view name);
const char* MeasurementThreadRoleName(MeasurementThreadRole role);

class MeasurementReport final {
 public:
  MeasurementReport() = default;
  ~MeasurementReport();

  MeasurementReport(const MeasurementReport&) = delete;
  MeasurementReport& operator=(const MeasurementReport&) = delete;

  bool Start(rex::Runtime& runtime, std::string backend,
             bool has_command_swap_observer,
             std::span<const uint64_t> checkpoints);
  void OnGuestFrame(
      uint64_t swap_index,
      const rex::graphics::GuestFrameBoundaryObservation& observation,
      bool checkpoint);
  void OnGuestCheckpoint(uint64_t swap_index);
  void OnCommandSwap(uint64_t swap_index, bool checkpoint);
  void Shutdown(uint64_t guest_swap_count);

 private:
  using Clock = std::chrono::steady_clock;

  struct ThreadRecord {
    uint32_t id = 0;
    uint64_t creation_time_100ns = 0;
    uint64_t last_cpu_time_100ns = 0;
    uint64_t measured_cpu_time_100ns = 0;
    std::string name;
    MeasurementThreadRole role = MeasurementThreadRole::kOther;
  };

  struct AdapterInfo {
    std::string name;
    std::string driver;
  };

  void BeginMeasurementWindow();
  bool MeasurementDurationReached() const;
  void SampleThreadCpu(bool baseline);
  void SampleGpuMemory();
  bool WriteReport(uint64_t swap_index, bool complete);
  std::string BuildReportJson(uint64_t swap_index, bool complete) const;
  void Reset();

  std::string backend_;
  std::filesystem::path report_path_;
  rex::Runtime* runtime_ = nullptr;
  bool has_command_swap_observer_ = false;
  bool counter_metrics_available_ = false;
  bool thread_cpu_supported_ = false;
  bool started_ = false;
  bool completed_ = false;
  bool measurement_window_active_ = false;
  bool duration_completion_pending_ = false;
  uint64_t final_swap_ = 0;
  uint64_t measurement_start_swap_ = 0;
  uint64_t measured_frame_count_ = 0;
  double measurement_duration_seconds_ = 0.0;
  int32_t requested_resolution_scale_ = 1;
  uint32_t output_width_ = 0;
  uint32_t output_height_ = 0;
  Clock::time_point start_time_{};
  std::optional<Clock::time_point> last_frame_time_;
  std::vector<double> frame_times_ms_;
  std::vector<ThreadRecord> thread_records_;
  uint64_t draw_count_ = 0;
  uint64_t resolve_count_ = 0;
  uint64_t texture_upload_bytes_ = 0;
  uint64_t deferred_buffer_copy_bytes_ = 0;
  uint64_t gpu_time_us_ = 0;
  uint64_t gpu_time_samples_ = 0;
  bool dedicated_memory_available_ = false;
  bool shared_memory_available_ = false;
  uint64_t peak_dedicated_memory_bytes_ = 0;
  uint64_t peak_shared_memory_bytes_ = 0;
  std::string gpu_memory_missing_reason_;
  std::vector<AdapterInfo> adapters_;
};

}  // namespace bfbc2
