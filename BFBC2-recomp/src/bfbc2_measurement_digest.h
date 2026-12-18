// bfbc2_recomp - ReXGlue Recompiled Project

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "bfbc2_measurement_report.h"

namespace rex {
class Runtime;
}

namespace rex::graphics {
struct GuestCommandSwapObservation;
struct GuestFrameBoundaryObservation;
}

namespace bfbc2 {

std::optional<std::vector<uint64_t>> ParseMeasurementDigestCheckpoints(
    std::string_view text, std::string& error);
bool IsMeasurementDigestCheckpoint(std::span<const uint64_t> checkpoints,
                                   uint64_t swap_index);
std::optional<size_t> MeasurementPresentedFrameByteLength(
    uint32_t width, uint32_t height, uint32_t format);

struct MeasurementGuestState {
  uint64_t swap_index = 0;
  uint32_t command_buffer_address = 0;
  uint32_t fetch_address = 0;
  uint32_t frontbuffer_address = 0;
  uint32_t frontbuffer_width = 0;
  uint32_t frontbuffer_height = 0;
  uint32_t frontbuffer_format = 0;
  std::array<uint8_t, 16> campaign_level{};
  uint32_t game_ui_address = 0;
  std::array<uint8_t, 128> game_ui{};
  uint32_t simulation_clock_address = 0;
  std::array<uint8_t, 128> simulation_clock{};
  std::array<uint8_t, 256> swap_packet{};
  std::array<uint8_t, 24> frontbuffer_fetch{};
};

std::string SerializeMeasurementGuestState(
    const MeasurementGuestState& state);

class MeasurementDigest final {
 public:
  MeasurementDigest() = default;
  ~MeasurementDigest();

  MeasurementDigest(const MeasurementDigest&) = delete;
  MeasurementDigest& operator=(const MeasurementDigest&) = delete;

  static bool Enabled();
  bool Start(rex::Runtime& runtime, bool has_command_swap_observer);
  void Shutdown();

 private:
  struct GuestCheckpoint {
    uint32_t frontbuffer_address = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t format = 0;
  };

  static void GuestFrameThunk(
      const rex::graphics::GuestFrameBoundaryObservation& observation,
      void* user_data);
  static void CommandSwapThunk(
      const rex::graphics::GuestCommandSwapObservation& observation,
      void* user_data);
  void OnGuestFrame(
      const rex::graphics::GuestFrameBoundaryObservation& observation);
  void OnCommandSwap(
      const rex::graphics::GuestCommandSwapObservation& observation);
  bool CaptureGuestState(
      const rex::graphics::GuestFrameBoundaryObservation& observation,
      MeasurementGuestState& state, std::string& error) const;
  void ResetForcedReadback();

  rex::Runtime* runtime_ = nullptr;
  std::vector<uint64_t> checkpoints_;
  uint64_t guest_swaps_ = 0;
  uint64_t command_swaps_ = 0;
  uint64_t forced_readback_swap_ = 0;
  bool has_command_swap_observer_ = false;
  bool started_ = false;
  std::map<uint64_t, GuestCheckpoint> guest_checkpoints_;
  MeasurementReport report_;
  std::mutex mutex_;
};

}  // namespace bfbc2
