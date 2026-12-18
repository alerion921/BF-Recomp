// bfbc2_recomp - ReXGlue Recompiled Project

#include "bfbc2_measurement_digest.h"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <limits>

#include <fmt/format.h>

#include <rex/crypto/sha256.h>
#include <rex/cvar.h>
#include <rex/graphics/native_guest_renderer.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/system/xmemory.h>

REXCVAR_DEFINE_BOOL(
    bfbc2_measurement_digest, false, "BFBC2/Measurement",
    "Hash named guest state and the presented-frame source at fixed swap checkpoints")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_STRING(
    bfbc2_measurement_digest_checkpoints, "3000,6000,9000",
    "BFBC2/Measurement",
    "Strictly increasing VdSwap indices for measurement digests")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace bfbc2 {
namespace {

constexpr char kGameSha256[] =
    "d42a913aeb1ae6ff1251d7b4913c8bba046426912a8a9c058f43bd0ec8d27b31";
constexpr uint32_t kCampaignLevelStringAddress = 0x82A1D66C;
constexpr uint32_t kGameUiSingletonAddress = 0x83CA2298;
constexpr uint32_t kSimulationClockSingletonAddress = 0x836E0574;
constexpr uint32_t kFrontbufferFormat8888 = 6;
constexpr uint32_t kForcedReadbackBytes = 4 * 1024 * 1024;
constexpr size_t kMaximumCheckpointCount = 32;

void AppendU32(std::string& output, uint32_t value) {
  for (uint32_t shift = 0; shift < 32; shift += 8) {
    output.push_back(char((value >> shift) & 0xFF));
  }
}

void AppendU64(std::string& output, uint64_t value) {
  for (uint32_t shift = 0; shift < 64; shift += 8) {
    output.push_back(char((value >> shift) & 0xFF));
  }
}

template <size_t Size>
void AppendBytes(std::string& output,
                 const std::array<uint8_t, Size>& bytes) {
  output.append(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

uint32_t LoadBigEndianU32(const std::array<uint8_t, 4>& bytes) {
  return (uint32_t(bytes[0]) << 24) | (uint32_t(bytes[1]) << 16) |
         (uint32_t(bytes[2]) << 8) | uint32_t(bytes[3]);
}

template <size_t Size>
bool CopyVirtualRange(rex::memory::Memory& memory, uint32_t address,
                      std::array<uint8_t, Size>& output,
                      std::string_view name, std::string& error) {
  if (address > std::numeric_limits<uint32_t>::max() - uint32_t(Size - 1)) {
    error = std::string(name) + " is not readable at " +
            fmt::format("0x{:08X}", address);
    return false;
  }

  const uint32_t high_address = address + uint32_t(Size - 1);
  auto* heap = memory.LookupHeap(address);
  if (!heap || memory.LookupHeap(high_address) != heap ||
      heap->QueryRangeAccess(address, high_address) ==
          rex::memory::PageAccess::kNoAccess) {
    error = std::string(name) + " is not readable at " +
            fmt::format("0x{:08X}", address);
    return false;
  }

  std::memcpy(output.data(), memory.TranslateVirtual(address), Size);
  return true;
}

bool ReadGuestPointer(rex::memory::Memory& memory, uint32_t global_address,
                      std::string_view name, uint32_t& value,
                      std::string& error) {
  std::array<uint8_t, 4> bytes{};
  if (!CopyVirtualRange(memory, global_address, bytes, name, error)) {
    return false;
  }
  value = LoadBigEndianU32(bytes);
  if (!value) {
    error = std::string(name) + " is null";
    return false;
  }
  return true;
}

std::string CampaignLevelText(
    const std::array<uint8_t, 16>& campaign_level) {
  const auto end =
      std::find(campaign_level.begin(), campaign_level.end(), uint8_t(0));
  return std::string(campaign_level.begin(), end);
}

}  // namespace

std::optional<std::vector<uint64_t>> ParseMeasurementDigestCheckpoints(
    std::string_view text, std::string& error) {
  std::vector<uint64_t> checkpoints;
  size_t offset = 0;
  while (offset <= text.size()) {
    const size_t comma = text.find(',', offset);
    const size_t end = comma == std::string_view::npos ? text.size() : comma;
    const std::string_view item = text.substr(offset, end - offset);
    uint64_t value = 0;
    const auto parsed =
        std::from_chars(item.data(), item.data() + item.size(), value);
    if (item.empty() || parsed.ec != std::errc() ||
        parsed.ptr != item.data() + item.size() || value == 0) {
      error = "measurement digest checkpoints must be positive comma-separated integers";
      return std::nullopt;
    }
    if (!checkpoints.empty() && value <= checkpoints.back()) {
      error = "measurement digest checkpoints must be strictly increasing";
      return std::nullopt;
    }
    checkpoints.push_back(value);
    if (checkpoints.size() > kMaximumCheckpointCount) {
      error = "measurement digest checkpoint count exceeds 32";
      return std::nullopt;
    }
    if (comma == std::string_view::npos) {
      break;
    }
    offset = comma + 1;
  }
  if (checkpoints.empty()) {
    error = "measurement digest checkpoints cannot be empty";
    return std::nullopt;
  }
  error.clear();
  return checkpoints;
}

bool IsMeasurementDigestCheckpoint(std::span<const uint64_t> checkpoints,
                                   uint64_t swap_index) {
  return std::binary_search(checkpoints.begin(), checkpoints.end(),
                            swap_index);
}

std::optional<size_t> MeasurementPresentedFrameByteLength(
    uint32_t width, uint32_t height, uint32_t format) {
  if (!width || !height || format != kFrontbufferFormat8888) {
    return std::nullopt;
  }
  const uint64_t size = uint64_t(width) * height * 4;
  if (size > kForcedReadbackBytes ||
      size > std::numeric_limits<size_t>::max()) {
    return std::nullopt;
  }
  return size_t(size);
}

std::string SerializeMeasurementGuestState(
    const MeasurementGuestState& state) {
  constexpr std::string_view kSerializationTag =
      "BFBC2_MEASUREMENT_GUEST_STATE_V1";
  std::string output(kSerializationTag);
  AppendU64(output, state.swap_index);
  AppendU32(output, state.command_buffer_address);
  AppendU32(output, state.fetch_address);
  AppendU32(output, state.frontbuffer_address);
  AppendU32(output, state.frontbuffer_width);
  AppendU32(output, state.frontbuffer_height);
  AppendU32(output, state.frontbuffer_format);
  AppendBytes(output, state.campaign_level);
  AppendU32(output, state.game_ui_address);
  AppendBytes(output, state.game_ui);
  AppendU32(output, state.simulation_clock_address);
  AppendBytes(output, state.simulation_clock);
  AppendBytes(output, state.swap_packet);
  AppendBytes(output, state.frontbuffer_fetch);
  return output;
}

MeasurementDigest::~MeasurementDigest() { Shutdown(); }

bool MeasurementDigest::Enabled() {
  return REXCVAR_GET(bfbc2_measurement_digest);
}

bool MeasurementDigest::Start(rex::Runtime& runtime,
                              bool has_command_swap_observer) {
  if (!Enabled()) {
    return true;
  }
  std::lock_guard lock(mutex_);
  if (started_) {
    return runtime_ == &runtime;
  }
  const std::string game_hash =
      rex::crypto::sha256_file(runtime.game_data_root() / "Game.xex");
  if (game_hash != kGameSha256) {
    REXLOG_ERROR(
        "[Measurement] digest does not support Game.xex SHA-256 '{}'",
        game_hash.empty() ? "unavailable" : game_hash);
    return false;
  }
  std::string error;
  auto checkpoints = ParseMeasurementDigestCheckpoints(
      REXCVAR_GET(bfbc2_measurement_digest_checkpoints), error);
  if (!checkpoints) {
    REXLOG_ERROR("[Measurement] {}", error);
    return false;
  }
  if (rex::cvar::Query<int32_t>(
          "native_render_force_resolve_readback_max_length") != 0) {
    REXLOG_ERROR(
        "[Measurement] native_render_force_resolve_readback_max_length must "
        "start at 0");
    return false;
  }

  runtime_ = &runtime;
  checkpoints_ = std::move(*checkpoints);
  has_command_swap_observer_ = has_command_swap_observer;
  if (!report_.Start(
          runtime,
          has_command_swap_observer_
              ? rex::cvar::Query<std::string>("gpu_backend")
              : "regpu",
          has_command_swap_observer_, checkpoints_)) {
    runtime_ = nullptr;
    checkpoints_.clear();
    has_command_swap_observer_ = false;
    return false;
  }
  rex::graphics::SetGuestFrameBoundaryObserver(
      &MeasurementDigest::GuestFrameThunk, this);
  if (has_command_swap_observer_) {
    rex::graphics::SetGuestCommandSwapObserver(
        &MeasurementDigest::CommandSwapThunk, this);
  }
  started_ = true;
  REXLOG_INFO(
      "[Measurement] digest checkpoints registered at swaps {} "
      "(guest-state v1; presented 8888 source{})",
      REXCVAR_GET(bfbc2_measurement_digest_checkpoints),
      has_command_swap_observer_ ? "" : " unavailable on this graphics system");
  return true;
}

void MeasurementDigest::Shutdown() {
  if (!started_) {
    return;
  }
  rex::graphics::SetGuestFrameBoundaryObserver(nullptr, nullptr);
  if (has_command_swap_observer_) {
    rex::graphics::SetGuestCommandSwapObserver(nullptr, nullptr);
  }
  std::lock_guard lock(mutex_);
  ResetForcedReadback();
  report_.Shutdown(guest_swaps_);
  runtime_ = nullptr;
  checkpoints_.clear();
  guest_checkpoints_.clear();
  guest_swaps_ = 0;
  command_swaps_ = 0;
  has_command_swap_observer_ = false;
  started_ = false;
}

void MeasurementDigest::GuestFrameThunk(
    const rex::graphics::GuestFrameBoundaryObservation& observation,
    void* user_data) {
  auto* digest = static_cast<MeasurementDigest*>(user_data);
  if (digest) {
    digest->OnGuestFrame(observation);
  }
}

void MeasurementDigest::CommandSwapThunk(
    const rex::graphics::GuestCommandSwapObservation& observation,
    void* user_data) {
  auto* digest = static_cast<MeasurementDigest*>(user_data);
  if (digest) {
    digest->OnCommandSwap(observation);
  }
}

bool MeasurementDigest::CaptureGuestState(
    const rex::graphics::GuestFrameBoundaryObservation& observation,
    MeasurementGuestState& state, std::string& error) const {
  auto* memory = runtime_ ? runtime_->memory() : nullptr;
  if (!memory) {
    error = "runtime memory is unavailable";
    return false;
  }
  state.swap_index = guest_swaps_;
  state.command_buffer_address = observation.command_buffer_address;
  state.fetch_address = observation.fetch_address;
  state.frontbuffer_address = observation.frontbuffer_address;
  state.frontbuffer_width = observation.frontbuffer_width;
  state.frontbuffer_height = observation.frontbuffer_height;
  state.frontbuffer_format = observation.frontbuffer_format;
  if (!CopyVirtualRange(*memory, kCampaignLevelStringAddress,
                        state.campaign_level, "campaign level", error) ||
      !ReadGuestPointer(*memory, kGameUiSingletonAddress, "game UI singleton",
                        state.game_ui_address, error) ||
      !CopyVirtualRange(*memory, state.game_ui_address, state.game_ui,
                        "game UI object", error) ||
      !ReadGuestPointer(*memory, kSimulationClockSingletonAddress,
                        "simulation clock singleton",
                        state.simulation_clock_address, error) ||
      !CopyVirtualRange(*memory, state.simulation_clock_address,
                        state.simulation_clock, "simulation clock object",
                        error) ||
      !CopyVirtualRange(*memory, observation.command_buffer_address,
                        state.swap_packet, "VdSwap packet", error) ||
      !CopyVirtualRange(*memory, observation.fetch_address,
                        state.frontbuffer_fetch, "frontbuffer fetch", error)) {
    return false;
  }
  return true;
}

void MeasurementDigest::OnGuestFrame(
    const rex::graphics::GuestFrameBoundaryObservation& observation) {
  std::lock_guard lock(mutex_);
  if (!started_) {
    return;
  }
  ++guest_swaps_;
  const bool checkpoint =
      IsMeasurementDigestCheckpoint(checkpoints_, guest_swaps_);
  report_.OnGuestFrame(guest_swaps_, observation, checkpoint);
  if (!checkpoint) {
    return;
  }

  MeasurementGuestState state;
  std::string error;
  if (!CaptureGuestState(observation, state, error)) {
    REXLOG_ERROR(
        "[Measurement] checkpoint swap={} guest_state_sha256=missing reason='{}'",
        guest_swaps_, error);
  } else {
    const std::string hash =
        rex::crypto::sha256(SerializeMeasurementGuestState(state));
    REXLOG_INFO(
        "[Measurement] checkpoint swap={} guest_state_sha256={} level='{}' "
        "ui=0x{:08X} clock=0x{:08X} frontbuffer=0x{:08X} {}x{} format={}",
        guest_swaps_, hash, CampaignLevelText(state.campaign_level),
        state.game_ui_address, state.simulation_clock_address,
        state.frontbuffer_address, state.frontbuffer_width,
        state.frontbuffer_height, state.frontbuffer_format);
  }

  guest_checkpoints_[guest_swaps_] = {
      observation.frontbuffer_address, observation.frontbuffer_width,
      observation.frontbuffer_height, observation.frontbuffer_format};
  if (!has_command_swap_observer_) {
    REXLOG_WARN(
        "[Measurement] checkpoint swap={} presented_frame_sha256=missing "
        "reason='post-resolve observer unavailable on this graphics system'",
        guest_swaps_);
    report_.OnGuestCheckpoint(guest_swaps_);
  }
}

void MeasurementDigest::OnCommandSwap(
    const rex::graphics::GuestCommandSwapObservation& observation) {
  std::lock_guard lock(mutex_);
  if (!started_) {
    return;
  }
  ++command_swaps_;
  const bool checkpoint =
      IsMeasurementDigestCheckpoint(checkpoints_, command_swaps_);

  if (forced_readback_swap_ == command_swaps_) {
    const auto checkpoint = guest_checkpoints_.find(command_swaps_);
    if (checkpoint == guest_checkpoints_.end()) {
      REXLOG_ERROR(
          "[Measurement] checkpoint swap={} presented_frame_sha256=missing "
          "reason='guest checkpoint metadata unavailable'",
          command_swaps_);
    } else if (checkpoint->second.frontbuffer_address !=
                   observation.frontbuffer_address ||
               checkpoint->second.width != observation.frontbuffer_width ||
               checkpoint->second.height != observation.frontbuffer_height) {
      REXLOG_ERROR(
          "[Measurement] checkpoint swap={} presented_frame_sha256=missing "
          "reason='guest and command swap frontbuffers differ'",
          command_swaps_);
    } else {
      const auto length = MeasurementPresentedFrameByteLength(
          checkpoint->second.width, checkpoint->second.height,
          checkpoint->second.format);
      if (!length) {
        REXLOG_ERROR(
            "[Measurement] checkpoint swap={} presented_frame_sha256=missing "
            "reason='unsupported frontbuffer {}x{} format {}'",
            command_swaps_, checkpoint->second.width,
            checkpoint->second.height, checkpoint->second.format);
      } else {
        const uint8_t* bytes =
            runtime_->memory()->TranslatePhysical<const uint8_t*>(
                checkpoint->second.frontbuffer_address);
        const std::string hash = rex::crypto::sha256(std::string_view(
            reinterpret_cast<const char*>(bytes), *length));
        REXLOG_INFO(
            "[Measurement] checkpoint swap={} presented_frame_sha256={} "
            "frontbuffer=0x{:08X} bytes={}",
            command_swaps_, hash, checkpoint->second.frontbuffer_address,
            *length);
      }
    }
    guest_checkpoints_.erase(command_swaps_);
    ResetForcedReadback();
  } else if (checkpoint) {
    REXLOG_ERROR(
        "[Measurement] checkpoint swap={} presented_frame_sha256=missing "
        "reason='synchronous resolve readback was not armed'",
        command_swaps_);
    guest_checkpoints_.erase(command_swaps_);
  }

  if (IsMeasurementDigestCheckpoint(checkpoints_, command_swaps_ + 1)) {
    if (!rex::cvar::SetFlagByName(
            "native_render_force_resolve_readback_max_length",
            std::to_string(kForcedReadbackBytes))) {
      REXLOG_ERROR(
          "[Measurement] cannot arm synchronous resolve readback for swap {}",
          command_swaps_ + 1);
    } else {
      forced_readback_swap_ = command_swaps_ + 1;
    }
  }
  report_.OnCommandSwap(command_swaps_, checkpoint);
}

void MeasurementDigest::ResetForcedReadback() {
  if (!forced_readback_swap_) {
    return;
  }
  if (!rex::cvar::SetFlagByName(
          "native_render_force_resolve_readback_max_length", "0")) {
    REXLOG_ERROR("[Measurement] cannot disarm synchronous resolve readback");
  }
  forced_readback_swap_ = 0;
}

}  // namespace bfbc2
