// bfbc2_recomp - ReXGlue Recompiled Project

#include "bfbc2_measurement_report.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <locale>
#include <numeric>
#include <sstream>
#include <system_error>

#include <rex/cvar.h>
#include <rex/graphics/native_guest_renderer.h>
#include <rex/logging.h>
#include <rex/perf/counter.h>
#include <rex/platform.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>
#include <rex/system/util/object_table.h>
#include <rex/system/xthread.h>

#if REX_PLATFORM_WIN32
#include <windows.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include "bfbc2_host_diagnostics.h"
#endif

REXCVAR_DEFINE_STRING(
    bfbc2_measurement_report_path, "", "BFBC2/Measurement",
    "Path for the atomic JSON report written at measurement checkpoints")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(
    bfbc2_measurement_report_start_swap, 0, "BFBC2/Measurement",
    "Start collecting report metrics after this guest swap (0 = process start)")
    .range(0, 1000000)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(bfbc2_measurement_report_duration_seconds, 0,
                     "BFBC2/Measurement",
                     "Complete the report after this many measured wall-clock "
                     "seconds (0 = final checkpoint)")
    .range(0, 3600)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace bfbc2 {
namespace {

constexpr uint64_t kThreadAndMemorySampleInterval = 120;
constexpr double kFileTimeTicksPerSecond = 10000000.0;

double Percentile(const std::vector<double>& sorted, double quantile) {
  const double position = double(sorted.size() - 1) * quantile;
  const size_t lower = size_t(std::floor(position));
  const size_t upper = size_t(std::ceil(position));
  if (lower == upper) {
    return sorted[lower];
  }
  const double fraction = position - double(lower);
  return sorted[lower] + (sorted[upper] - sorted[lower]) * fraction;
}

std::string JsonString(std::string_view text) {
  std::string escaped;
  escaped.reserve(text.size() + 2);
  escaped.push_back('"');
  constexpr char kHex[] = "0123456789ABCDEF";
  for (const unsigned char value : text) {
    switch (value) {
      case '"':
        escaped += "\\\"";
        break;
      case '\\':
        escaped += "\\\\";
        break;
      case '\b':
        escaped += "\\b";
        break;
      case '\f':
        escaped += "\\f";
        break;
      case '\n':
        escaped += "\\n";
        break;
      case '\r':
        escaped += "\\r";
        break;
      case '\t':
        escaped += "\\t";
        break;
      default:
        if (value < 0x20) {
          escaped += "\\u00";
          escaped.push_back(kHex[value >> 4]);
          escaped.push_back(kHex[value & 0x0F]);
        } else {
          escaped.push_back(char(value));
        }
        break;
    }
  }
  escaped.push_back('"');
  return escaped;
}

void WriteMissingMetric(std::ostringstream& output, std::string_view reason) {
  output << "{\"status\":\"missing\",\"reason\":" << JsonString(reason)
         << '}';
}

void WriteIntegerMetric(std::ostringstream& output, uint64_t value) {
  output << "{\"status\":\"ok\",\"value\":" << value << '}';
}

#if REX_PLATFORM_WIN32
std::string Utf8FromWide(const wchar_t* text) {
  if (!text || !*text) {
    return {};
  }
  const int bytes =
      WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
  if (bytes <= 1) {
    return {};
  }
  std::string result(size_t(bytes), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text, -1, result.data(), bytes, nullptr,
                      nullptr);
  result.resize(size_t(bytes - 1));
  return result;
}

std::string DriverVersion(IDXGIAdapter1& adapter) {
  LARGE_INTEGER version{};
  if (FAILED(
          adapter.CheckInterfaceSupport(__uuidof(IDXGIDevice), &version))) {
    return "unknown";
  }
  const uint64_t value = uint64_t(version.QuadPart);
  return std::to_string(value >> 48) + "." +
         std::to_string((value >> 32) & 0xFFFF) + "." +
         std::to_string((value >> 16) & 0xFFFF) + "." +
         std::to_string(value & 0xFFFF);
}

bool ReplaceFileAtomically(const std::filesystem::path& source,
                           const std::filesystem::path& destination,
                           std::error_code& error) {
  if (MoveFileExW(source.c_str(), destination.c_str(),
                  MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    error.clear();
    return true;
  }
  error = std::error_code(int(GetLastError()), std::system_category());
  return false;
}
#else
bool ReplaceFileAtomically(const std::filesystem::path& source,
                           const std::filesystem::path& destination,
                           std::error_code& error) {
  std::filesystem::remove(destination, error);
  error.clear();
  std::filesystem::rename(source, destination, error);
  return !error;
}
#endif

}  // namespace

std::optional<MeasurementPercentiles> CalculateMeasurementPercentiles(
    std::span<const double> samples) {
  if (samples.empty()) {
    return std::nullopt;
  }
  std::vector<double> sorted;
  sorted.reserve(samples.size());
  for (double sample : samples) {
    if (!std::isfinite(sample) || sample < 0.0) {
      return std::nullopt;
    }
    sorted.push_back(sample);
  }
  std::sort(sorted.begin(), sorted.end());
  const double mean = std::accumulate(sorted.begin(), sorted.end(), 0.0) /
                      double(sorted.size());
  return MeasurementPercentiles{
      mean,
      Percentile(sorted, 0.5),
      Percentile(sorted, 0.95),
      Percentile(sorted, 0.99),
      sorted.back(),
  };
}

MeasurementThreadRole ClassifyMeasurementThreadName(std::string_view name) {
  std::string normalized(name);
  std::transform(normalized.begin(), normalized.end(), normalized.begin(),
                 [](unsigned char value) { return char(std::tolower(value)); });
  if (normalized.starts_with("gpu commands") ||
      normalized.starts_with("gpu command processor")) {
    return MeasurementThreadRole::kCommandProcessor;
  }
  if (normalized.starts_with("gpu draw worker")) {
    return MeasurementThreadRole::kCommandProcessorWorker;
  }
  if (normalized.starts_with("main xthread")) {
    return MeasurementThreadRole::kGameThread;
  }
  return MeasurementThreadRole::kOther;
}

const char* MeasurementThreadRoleName(MeasurementThreadRole role) {
  switch (role) {
    case MeasurementThreadRole::kCommandProcessor:
      return "command_processor";
    case MeasurementThreadRole::kCommandProcessorWorker:
      return "command_processor_workers";
    case MeasurementThreadRole::kGameThread:
      return "game_thread";
    default:
      return "other";
  }
}

MeasurementReport::~MeasurementReport() { Shutdown(0); }

bool MeasurementReport::Start(rex::Runtime& runtime, std::string backend,
                              bool has_command_swap_observer,
                              std::span<const uint64_t> checkpoints) {
  if (started_) {
    return false;
  }
  if (checkpoints.empty()) {
    REXLOG_ERROR("[Measurement] report needs at least one checkpoint");
    return false;
  }

  runtime_ = &runtime;
  backend_ = std::move(backend);
  report_path_ = REXCVAR_GET(bfbc2_measurement_report_path);
  has_command_swap_observer_ = has_command_swap_observer;
#ifdef REXGLUE_ENABLE_PERF_COUNTERS
  counter_metrics_available_ = has_command_swap_observer_;
#endif
#if REX_PLATFORM_WIN32
  thread_cpu_supported_ = true;
#endif
  final_swap_ = checkpoints.back();
  measurement_start_swap_ =
      uint64_t(REXCVAR_GET(bfbc2_measurement_report_start_swap));
  measurement_duration_seconds_ =
      double(REXCVAR_GET(bfbc2_measurement_report_duration_seconds));
  requested_resolution_scale_ =
      std::clamp(rex::cvar::Query<int32_t>("resolution_scale"), 1, 7);
  if (measurement_start_swap_ >= final_swap_) {
    REXLOG_ERROR(
        "[Measurement] report start swap {} must be before final checkpoint {}",
        measurement_start_swap_, final_swap_);
    Reset();
    return false;
  }
  started_ = true;
  if (!measurement_start_swap_) {
    BeginMeasurementWindow();
  }

  if (!report_path_.empty() && !WriteReport(0, false)) {
    Reset();
    return false;
  }
  REXLOG_INFO(
      "[Measurement] report initialized for backend '{}' at '{}' "
      "(start after swap {}, duration {} seconds, final checkpoint {}; "
      "ReGPU-only counters are reported missing)",
      backend_, report_path_.empty() ? "<log only>" : report_path_.string(),
      measurement_start_swap_, measurement_duration_seconds_, final_swap_);
  return true;
}

void MeasurementReport::OnGuestFrame(
    uint64_t swap_index,
    const rex::graphics::GuestFrameBoundaryObservation& observation,
    bool checkpoint) {
  if (!started_ || completed_) {
    return;
  }

  output_width_ = observation.frontbuffer_width;
  output_height_ = observation.frontbuffer_height;
  if (!measurement_window_active_) {
    if (swap_index <= measurement_start_swap_) {
      return;
    }
    BeginMeasurementWindow();
  }

  const Clock::time_point now = Clock::now();
  ++measured_frame_count_;
  if (last_frame_time_) {
    frame_times_ms_.push_back(
        std::chrono::duration<double, std::milli>(now - *last_frame_time_)
            .count());
  }
  last_frame_time_ = now;

  if (swap_index == 1 ||
      swap_index % kThreadAndMemorySampleInterval == 0 || checkpoint) {
    SampleThreadCpu(false);
    SampleGpuMemory();
  }

  if (MeasurementDurationReached()) {
    if (has_command_swap_observer_) {
      duration_completion_pending_ = true;
    } else {
      SampleThreadCpu(false);
      SampleGpuMemory();
      WriteReport(swap_index, true);
    }
  }
}

void MeasurementReport::OnGuestCheckpoint(uint64_t swap_index) {
  if (!started_ || completed_ || has_command_swap_observer_) {
    return;
  }
  WriteReport(swap_index,
              !measurement_duration_seconds_ && swap_index == final_swap_);
}

void MeasurementReport::OnCommandSwap(uint64_t swap_index, bool checkpoint) {
  if (!started_ || completed_ || !measurement_window_active_) {
    return;
  }
#ifdef REXGLUE_ENABLE_PERF_COUNTERS
  if (counter_metrics_available_) {
    const auto read_counter = [](rex::perf::CounterId id) -> uint64_t {
      return uint64_t(std::max<int64_t>(
          rex::perf::GetSnapshotCounter(id), 0));
    };
    draw_count_ += read_counter(rex::perf::CounterId::kDrawCalls);
    resolve_count_ += read_counter(rex::perf::CounterId::kRtResolveCalls);
    texture_upload_bytes_ +=
        read_counter(rex::perf::CounterId::kTextureLoadBytes);
    deferred_buffer_copy_bytes_ +=
        read_counter(rex::perf::CounterId::kDeferredCopyBufferBytes);
    const uint64_t timed_frames =
        read_counter(rex::perf::CounterId::kGpuTimestampedFrames);
    const uint64_t gpu_time =
        read_counter(rex::perf::CounterId::kGpuCommandProcessorFrameUs);
    if (timed_frames && gpu_time) {
      gpu_time_samples_ += timed_frames;
      gpu_time_us_ += gpu_time;
    }
  }
#endif

  if (checkpoint || duration_completion_pending_) {
    SampleThreadCpu(false);
    SampleGpuMemory();
    const bool complete =
        duration_completion_pending_ ||
        (!measurement_duration_seconds_ && swap_index == final_swap_);
    WriteReport(swap_index, complete);
    duration_completion_pending_ = false;
  }
}

void MeasurementReport::Shutdown(uint64_t guest_swap_count) {
  if (!started_) {
    return;
  }
  if (!completed_ && guest_swap_count && measurement_window_active_) {
    SampleThreadCpu(false);
    SampleGpuMemory();
    WriteReport(guest_swap_count, false);
  }
  Reset();
}

void MeasurementReport::BeginMeasurementWindow() {
  measurement_window_active_ = true;
  duration_completion_pending_ = false;
  measured_frame_count_ = 0;
  last_frame_time_.reset();
  frame_times_ms_.clear();
  thread_records_.clear();
  draw_count_ = 0;
  resolve_count_ = 0;
  texture_upload_bytes_ = 0;
  deferred_buffer_copy_bytes_ = 0;
  gpu_time_us_ = 0;
  gpu_time_samples_ = 0;
  dedicated_memory_available_ = false;
  shared_memory_available_ = false;
  peak_dedicated_memory_bytes_ = 0;
  peak_shared_memory_bytes_ = 0;
  gpu_memory_missing_reason_.clear();
  SampleThreadCpu(true);
  SampleGpuMemory();
  start_time_ = Clock::now();
  REXLOG_INFO(
      "[Measurement] report window started after swap {} for {} seconds",
      measurement_start_swap_, measurement_duration_seconds_);
}

bool MeasurementReport::MeasurementDurationReached() const {
  return measurement_window_active_ && measurement_duration_seconds_ > 0.0 &&
         std::chrono::duration<double>(Clock::now() - start_time_).count() >=
             measurement_duration_seconds_;
}

void MeasurementReport::SampleThreadCpu(bool baseline) {
#if REX_PLATFORM_WIN32
  std::vector<uint32_t> main_thread_ids;
  if (runtime_ && runtime_->kernel_state()) {
    const auto threads =
        runtime_->kernel_state()
            ->object_table()
            ->GetObjectsByType<rex::system::XThread>();
    for (const auto& thread : threads) {
      if (thread && thread->main_thread() && thread->thread()) {
        main_thread_ids.push_back(thread->thread()->system_id());
      }
    }
  }
  for (const HostThreadCpuSample& sample : QueryHostThreadCpuSamples()) {
    const MeasurementThreadRole role =
        std::find(main_thread_ids.begin(), main_thread_ids.end(), sample.id) !=
                main_thread_ids.end()
            ? MeasurementThreadRole::kGameThread
            : ClassifyMeasurementThreadName(sample.name);
    auto existing = std::find_if(
        thread_records_.begin(), thread_records_.end(),
        [&](const ThreadRecord& record) {
          return record.id == sample.id &&
                 record.creation_time_100ns == sample.creation_time_100ns;
        });
    if (existing == thread_records_.end()) {
      ThreadRecord record;
      record.id = sample.id;
      record.creation_time_100ns = sample.creation_time_100ns;
      record.last_cpu_time_100ns = sample.cpu_time_100ns;
      record.measured_cpu_time_100ns =
          baseline ? 0 : sample.cpu_time_100ns;
      record.name = sample.name;
      record.role = role;
      thread_records_.push_back(std::move(record));
      continue;
    }
    if (sample.cpu_time_100ns >= existing->last_cpu_time_100ns) {
      existing->measured_cpu_time_100ns +=
          sample.cpu_time_100ns - existing->last_cpu_time_100ns;
    }
    existing->last_cpu_time_100ns = sample.cpu_time_100ns;
    if (!sample.name.empty()) {
      existing->name = sample.name;
    }
    existing->role = role;
  }
#else
  (void)baseline;
#endif
}

void MeasurementReport::SampleGpuMemory() {
#if REX_PLATFORM_WIN32
  Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
    gpu_memory_missing_reason_ = "CreateDXGIFactory1 failed";
    return;
  }

  uint64_t dedicated = 0;
  uint64_t shared = 0;
  bool found_dedicated = false;
  bool found_shared = false;
  std::vector<AdapterInfo> adapters;
  for (UINT index = 0;; ++index) {
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
    const HRESULT enumerate_result = factory->EnumAdapters1(index, &adapter);
    if (enumerate_result == DXGI_ERROR_NOT_FOUND) {
      break;
    }
    if (FAILED(enumerate_result)) {
      gpu_memory_missing_reason_ = "DXGI adapter enumeration failed";
      break;
    }

    DXGI_ADAPTER_DESC1 description{};
    if (SUCCEEDED(adapter->GetDesc1(&description))) {
      adapters.push_back(
          {Utf8FromWide(description.Description),
           DriverVersion(*adapter.Get())});
    }

    Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter3;
    if (FAILED(adapter.As(&adapter3))) {
      continue;
    }
    DXGI_QUERY_VIDEO_MEMORY_INFO local{};
    if (SUCCEEDED(adapter3->QueryVideoMemoryInfo(
            0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local))) {
      found_dedicated = true;
      if (dedicated <=
          std::numeric_limits<uint64_t>::max() - local.CurrentUsage) {
        dedicated += local.CurrentUsage;
      }
    }
    DXGI_QUERY_VIDEO_MEMORY_INFO nonlocal{};
    if (SUCCEEDED(adapter3->QueryVideoMemoryInfo(
            0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &nonlocal))) {
      found_shared = true;
      if (shared <=
          std::numeric_limits<uint64_t>::max() - nonlocal.CurrentUsage) {
        shared += nonlocal.CurrentUsage;
      }
    }
  }

  if (adapters_.empty()) {
    adapters_ = std::move(adapters);
  }
  if (found_dedicated) {
    dedicated_memory_available_ = true;
    peak_dedicated_memory_bytes_ =
        std::max(peak_dedicated_memory_bytes_, dedicated);
  }
  if (found_shared) {
    shared_memory_available_ = true;
    peak_shared_memory_bytes_ = std::max(peak_shared_memory_bytes_, shared);
  }
  if (found_dedicated || found_shared) {
    gpu_memory_missing_reason_.clear();
  } else if (gpu_memory_missing_reason_.empty()) {
    gpu_memory_missing_reason_ =
        "no adapter exposed per-process DXGI memory information";
  }
#else
  gpu_memory_missing_reason_ =
      "DXGI per-process memory information is unavailable on this platform";
#endif
}

bool MeasurementReport::WriteReport(uint64_t swap_index, bool complete) {
  const std::string json = BuildReportJson(swap_index, complete);
  if (!report_path_.empty()) {
    std::error_code error;
    const std::filesystem::path parent = report_path_.parent_path();
    if (!parent.empty()) {
      std::filesystem::create_directories(parent, error);
      if (error) {
        REXLOG_ERROR(
            "[Measurement] cannot create report directory '{}': {}",
            parent.string(), error.message());
        return false;
      }
    }
    std::filesystem::path temporary = report_path_;
    temporary += ".tmp";
    {
      std::ofstream output(temporary, std::ios::out | std::ios::trunc);
      if (!output) {
        REXLOG_ERROR("[Measurement] cannot open temporary report '{}'",
                     temporary.string());
        return false;
      }
      output << json;
      output.flush();
      if (!output) {
        REXLOG_ERROR("[Measurement] cannot write temporary report '{}'",
                     temporary.string());
        return false;
      }
    }
    if (!ReplaceFileAtomically(temporary, report_path_, error)) {
      REXLOG_ERROR(
          "[Measurement] cannot replace report '{}' with '{}': {}",
          report_path_.string(), temporary.string(), error.message());
      return false;
    }
  }

  const auto frame_percentiles =
      CalculateMeasurementPercentiles(frame_times_ms_);
  REXLOG_INFO(
      "[Measurement] report swap={} complete={} frame_samples={} "
      "average_fps={} median_ms={} p95_ms={} p99_ms={} gpu_mean_ms={} "
      "draws={} resolves={} path='{}'",
      swap_index, complete, frame_times_ms_.size(),
      frame_percentiles && frame_percentiles->mean > 0.0
          ? std::to_string(1000.0 / frame_percentiles->mean)
          : "missing",
      frame_percentiles ? std::to_string(frame_percentiles->median) : "missing",
      frame_percentiles ? std::to_string(frame_percentiles->p95) : "missing",
      frame_percentiles ? std::to_string(frame_percentiles->p99) : "missing",
      gpu_time_samples_ ? std::to_string(double(gpu_time_us_) /
                                         double(gpu_time_samples_) / 1000.0)
                        : "missing",
      counter_metrics_available_ ? std::to_string(draw_count_) : "missing",
      counter_metrics_available_ ? std::to_string(resolve_count_) : "missing",
      report_path_.empty() ? "<log only>" : report_path_.string());
  completed_ = complete;
  return true;
}

std::string MeasurementReport::BuildReportJson(uint64_t swap_index,
                                               bool complete) const {
  std::ostringstream output;
  output.imbue(std::locale::classic());
  output << std::setprecision(9);
  const double wall_seconds =
      measurement_window_active_
          ? std::chrono::duration<double>(Clock::now() - start_time_).count()
          : 0.0;
  const auto frame_percentiles =
      CalculateMeasurementPercentiles(frame_times_ms_);

  output << "{\n"
         << "  \"schema\":\"bfbc2-measurement-report-v1\",\n"
         << "  \"complete\":" << (complete ? "true" : "false") << ",\n"
         << "  \"backend\":" << JsonString(backend_) << ",\n"
         << "  \"final_swap\":" << final_swap_ << ",\n"
         << "  \"frame_count\":" << swap_index << ",\n"
         << "  \"measurement_window\":{\"start_after_swap\":"
         << measurement_start_swap_
         << ",\"target_duration_seconds\":" << measurement_duration_seconds_
         << ",\"started\":" << (measurement_window_active_ ? "true" : "false")
         << ",\"measured_frame_count\":" << measured_frame_count_ << "},\n"
         << "  \"wall_time_seconds\":" << wall_seconds << ",\n"
         << "  \"output\":";
  if (output_width_ && output_height_) {
    output << "{\"status\":\"ok\",\"width\":" << output_width_
           << ",\"height\":" << output_height_ << '}';
  } else {
    WriteMissingMetric(output, "no guest frame dimensions were observed");
  }
  output << ",\n  \"requested_render_resolution\":";
  if (output_width_ && output_height_) {
    output << "{\"status\":\"ok\",\"scale\":" << requested_resolution_scale_
           << ",\"width\":"
           << uint64_t(output_width_) * uint64_t(requested_resolution_scale_)
           << ",\"height\":"
           << uint64_t(output_height_) * uint64_t(requested_resolution_scale_)
           << '}';
  } else {
    WriteMissingMetric(output, "no guest frame dimensions were observed");
  }
  output << ",\n  \"frame_time_ms\":";
  if (frame_percentiles) {
    output << "{\"status\":\"ok\",\"samples\":" << frame_times_ms_.size()
           << ",\"mean\":" << frame_percentiles->mean
           << ",\"median\":" << frame_percentiles->median
           << ",\"p95\":" << frame_percentiles->p95
           << ",\"p99\":" << frame_percentiles->p99
           << ",\"maximum\":" << frame_percentiles->maximum << '}';
  } else {
    WriteMissingMetric(output, frame_times_ms_.empty()
                                   ? "fewer than two guest frames were observed"
                                   : "a frame-time sample was invalid");
  }
  output << ",\n  \"fps\":";
  if (frame_percentiles && frame_percentiles->mean > 0.0 &&
      frame_percentiles->median > 0.0 && frame_percentiles->p95 > 0.0 &&
      frame_percentiles->p99 > 0.0 && frame_percentiles->maximum > 0.0) {
    output << "{\"status\":\"ok\",\"average\":"
           << 1000.0 / frame_percentiles->mean
           << ",\"median_frame_time_equivalent\":"
           << 1000.0 / frame_percentiles->median
           << ",\"p95_frame_time_equivalent\":"
           << 1000.0 / frame_percentiles->p95
           << ",\"p99_frame_time_equivalent\":"
           << 1000.0 / frame_percentiles->p99
           << ",\"maximum_frame_time_equivalent\":"
           << 1000.0 / frame_percentiles->maximum << '}';
  } else {
    WriteMissingMetric(output, frame_times_ms_.empty()
                                   ? "fewer than two guest frames were observed"
                                   : "a frame-time sample was zero or invalid");
  }

  output << ",\n  \"thread_cpu\":{\n";
  constexpr MeasurementThreadRole kRoles[] = {
      MeasurementThreadRole::kCommandProcessor,
      MeasurementThreadRole::kCommandProcessorWorker,
      MeasurementThreadRole::kGameThread,
  };
  for (size_t role_index = 0; role_index < std::size(kRoles);
       ++role_index) {
    const MeasurementThreadRole role = kRoles[role_index];
    output << "    " << JsonString(MeasurementThreadRoleName(role)) << ':';
    std::vector<const ThreadRecord*> matches;
    uint64_t aggregate_cpu = 0;
    for (const ThreadRecord& record : thread_records_) {
      if (record.role == role) {
        matches.push_back(&record);
        aggregate_cpu += record.measured_cpu_time_100ns;
      }
    }
    if (!thread_cpu_supported_) {
      WriteMissingMetric(output,
                         "thread CPU sampling is unavailable on this platform");
    } else if (matches.empty()) {
      WriteMissingMetric(
          output, "no thread with a matching description was observed");
    } else {
      output << "{\"status\":\"ok\",\"aggregate_cpu_seconds\":"
             << double(aggregate_cpu) / kFileTimeTicksPerSecond
             << ",\"aggregate_average_percent\":"
             << (wall_seconds > 0.0
                     ? double(aggregate_cpu) /
                           (wall_seconds * kFileTimeTicksPerSecond) * 100.0
                     : 0.0)
             << ",\"aggregate_cpu_ms_per_frame\":"
             << (measured_frame_count_
                     ? double(aggregate_cpu) / kFileTimeTicksPerSecond *
                           1000.0 / double(measured_frame_count_)
                     : 0.0)
             << ",\"threads\":[";
      for (size_t thread_index = 0; thread_index < matches.size();
           ++thread_index) {
        if (thread_index) {
          output << ',';
        }
        const ThreadRecord& record = *matches[thread_index];
        output << "{\"id\":" << record.id
               << ",\"name\":" << JsonString(record.name) << ",\"cpu_seconds\":"
               << double(record.measured_cpu_time_100ns) /
                      kFileTimeTicksPerSecond
               << ",\"average_percent\":"
               << (wall_seconds > 0.0
                       ? double(record.measured_cpu_time_100ns) /
                             (wall_seconds * kFileTimeTicksPerSecond) * 100.0
                       : 0.0)
               << ",\"cpu_ms_per_frame\":"
               << (measured_frame_count_
                       ? double(record.measured_cpu_time_100ns) /
                             kFileTimeTicksPerSecond * 1000.0 /
                             double(measured_frame_count_)
                       : 0.0)
               << '}';
      }
      output << "]}";
    }
    output << (role_index + 1 == std::size(kRoles) ? "\n" : ",\n");
  }
  output << "  },\n  \"gpu_time_ms\":";
  if (!has_command_swap_observer_) {
    WriteMissingMetric(
        output,
        "this graphics system exposes no host GPU timing counters");
  } else if (!counter_metrics_available_) {
    WriteMissingMetric(output,
                       "ReXGlue performance counters were compiled out");
  } else if (!gpu_time_samples_) {
    WriteMissingMetric(
        output,
        "the backend produced no GPU timestamp samples");
  } else {
    output << "{\"status\":\"ok\",\"samples\":" << gpu_time_samples_
           << ",\"mean\":"
           << double(gpu_time_us_) / double(gpu_time_samples_) / 1000.0
           << '}';
  }

  output << ",\n  \"draw_count\":";
  if (counter_metrics_available_) {
    WriteIntegerMetric(output, draw_count_);
  } else {
    WriteMissingMetric(
        output, has_command_swap_observer_
                    ? "ReXGlue performance counters were compiled out"
                    : "this graphics system exposes no host draw counter");
  }
  output << ",\n  \"resolve_count\":";
  if (counter_metrics_available_) {
    WriteIntegerMetric(output, resolve_count_);
  } else {
    WriteMissingMetric(
        output, has_command_swap_observer_
                    ? "ReXGlue performance counters were compiled out"
                    : "this graphics system exposes no host resolve counter");
  }

  output << ",\n  \"upload_traffic_bytes\":";
  if (counter_metrics_available_) {
    output
        << "{\"status\":\"missing\",\"reason\":"
        << JsonString(
               "complete upload traffic is unavailable because shared-memory "
               "upload bytes are not counted")
        << ",\"texture_bytes_observed\":" << texture_upload_bytes_
        << ",\"deferred_buffer_copy_bytes_observed\":"
        << deferred_buffer_copy_bytes_ << '}';
  } else {
    WriteMissingMetric(
        output, has_command_swap_observer_
                    ? "ReXGlue performance counters were compiled out"
                    : "this graphics system exposes no host upload counters");
  }

  output << ",\n  \"peak_gpu_memory_bytes\":{\n"
         << "    \"scope\":"
         << JsonString(
                "sum of per-process DXGI local/non-local usage over adapters")
         << ",\n    \"dedicated\":";
  if (dedicated_memory_available_) {
    WriteIntegerMetric(output, peak_dedicated_memory_bytes_);
  } else {
    WriteMissingMetric(
        output, gpu_memory_missing_reason_.empty()
                    ? "DXGI local memory usage was not reported"
                    : gpu_memory_missing_reason_);
  }
  output << ",\n    \"shared\":";
  if (shared_memory_available_) {
    WriteIntegerMetric(output, peak_shared_memory_bytes_);
  } else {
    WriteMissingMetric(
        output, gpu_memory_missing_reason_.empty()
                    ? "DXGI non-local memory usage was not reported"
                    : gpu_memory_missing_reason_);
  }
  output << "\n  },\n  \"adapters\":[";
  for (size_t i = 0; i < adapters_.size(); ++i) {
    if (i) {
      output << ',';
    }
    output << "{\"name\":" << JsonString(adapters_[i].name)
           << ",\"driver\":" << JsonString(adapters_[i].driver) << '}';
  }
  output << "]\n}\n";
  return output.str();
}

void MeasurementReport::Reset() {
  backend_.clear();
  report_path_.clear();
  runtime_ = nullptr;
  has_command_swap_observer_ = false;
  counter_metrics_available_ = false;
  thread_cpu_supported_ = false;
  started_ = false;
  completed_ = false;
  measurement_window_active_ = false;
  duration_completion_pending_ = false;
  final_swap_ = 0;
  measurement_start_swap_ = 0;
  measured_frame_count_ = 0;
  measurement_duration_seconds_ = 0.0;
  requested_resolution_scale_ = 1;
  output_width_ = 0;
  output_height_ = 0;
  start_time_ = {};
  last_frame_time_.reset();
  frame_times_ms_.clear();
  thread_records_.clear();
  draw_count_ = 0;
  resolve_count_ = 0;
  texture_upload_bytes_ = 0;
  deferred_buffer_copy_bytes_ = 0;
  gpu_time_us_ = 0;
  gpu_time_samples_ = 0;
  dedicated_memory_available_ = false;
  shared_memory_available_ = false;
  peak_dedicated_memory_bytes_ = 0;
  peak_shared_memory_bytes_ = 0;
  gpu_memory_missing_reason_.clear();
  adapters_.clear();
}

}  // namespace bfbc2
