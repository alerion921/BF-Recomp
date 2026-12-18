#include "bfbc2_measurement_digest.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>

namespace {

bool Check(bool condition, const char* expression, int line) {
  if (!condition) {
    std::fprintf(stderr, "line %d: %s\n", line, expression);
  }
  return condition;
}

#define CHECK(expression)                             \
  do {                                                \
    if (!Check((expression), #expression, __LINE__)) \
      return 1;                                       \
  } while (false)

}  // namespace

int main() {
  const std::array<double, 5> timing_samples = {1.0, 2.0, 3.0, 4.0, 5.0};
  const auto percentiles =
      bfbc2::CalculateMeasurementPercentiles(timing_samples);
  CHECK(percentiles.has_value());
  CHECK(std::abs(percentiles->mean - 3.0) < 0.000001);
  CHECK(std::abs(percentiles->median - 3.0) < 0.000001);
  CHECK(std::abs(percentiles->p95 - 4.8) < 0.000001);
  CHECK(std::abs(percentiles->p99 - 4.96) < 0.000001);
  CHECK(std::abs(percentiles->maximum - 5.0) < 0.000001);
  CHECK(!bfbc2::CalculateMeasurementPercentiles({}));
  const std::array<double, 1> invalid_timing = {
      std::numeric_limits<double>::quiet_NaN()};
  CHECK(!bfbc2::CalculateMeasurementPercentiles(invalid_timing));

  CHECK(bfbc2::ClassifyMeasurementThreadName("GPU Commands") ==
        bfbc2::MeasurementThreadRole::kCommandProcessor);
  CHECK(bfbc2::ClassifyMeasurementThreadName(
            "GPU Commands (F8000018)") ==
        bfbc2::MeasurementThreadRole::kCommandProcessor);
  CHECK(bfbc2::ClassifyMeasurementThreadName("gpu command processor") ==
        bfbc2::MeasurementThreadRole::kCommandProcessor);
  CHECK(bfbc2::ClassifyMeasurementThreadName("gpu draw worker 3") ==
        bfbc2::MeasurementThreadRole::kCommandProcessorWorker);
  CHECK(bfbc2::ClassifyMeasurementThreadName("Main XThread") ==
        bfbc2::MeasurementThreadRole::kGameThread);
  CHECK(bfbc2::ClassifyMeasurementThreadName(
            "Main XThread (F8000030)") ==
        bfbc2::MeasurementThreadRole::kGameThread);
  CHECK(bfbc2::ClassifyMeasurementThreadName("D3D12 Pipelines") ==
        bfbc2::MeasurementThreadRole::kOther);

  std::string error;
  auto checkpoints =
      bfbc2::ParseMeasurementDigestCheckpoints("3000,6000,9000", error);
  CHECK(checkpoints.has_value());
  CHECK(error.empty());
  CHECK(checkpoints->size() == 3);
  CHECK((*checkpoints)[0] == 3000);
  CHECK((*checkpoints)[2] == 9000);
  CHECK(bfbc2::IsMeasurementDigestCheckpoint(*checkpoints, 6000));
  CHECK(!bfbc2::IsMeasurementDigestCheckpoint(*checkpoints, 6001));

  CHECK(!bfbc2::ParseMeasurementDigestCheckpoints("", error));
  CHECK(!bfbc2::ParseMeasurementDigestCheckpoints("0", error));
  CHECK(!bfbc2::ParseMeasurementDigestCheckpoints("3,3", error));
  CHECK(!bfbc2::ParseMeasurementDigestCheckpoints("3,2", error));
  CHECK(!bfbc2::ParseMeasurementDigestCheckpoints("3,", error));
  CHECK(!bfbc2::ParseMeasurementDigestCheckpoints("three", error));

  const auto frame_size =
      bfbc2::MeasurementPresentedFrameByteLength(1280, 720, 6);
  CHECK(frame_size == 1280u * 720u * 4u);
  CHECK(!bfbc2::MeasurementPresentedFrameByteLength(0, 720, 6));
  CHECK(!bfbc2::MeasurementPresentedFrameByteLength(1280, 720, 7));
  CHECK(!bfbc2::MeasurementPresentedFrameByteLength(4096, 4096, 6));

  bfbc2::MeasurementGuestState state;
  state.swap_index = 3000;
  state.command_buffer_address = 0x1000;
  state.fetch_address = 0x2000;
  state.frontbuffer_address = 0x3000;
  state.frontbuffer_width = 1280;
  state.frontbuffer_height = 720;
  state.frontbuffer_format = 6;
  state.campaign_level[0] = 'S';
  state.campaign_level[1] = 'P';
  state.game_ui_address = 0x4000;
  state.simulation_clock_address = 0x5000;
  state.swap_packet[0] = 0xAA;
  state.frontbuffer_fetch[0] = 0xBB;

  const std::string serialized =
      bfbc2::SerializeMeasurementGuestState(state);
  CHECK(serialized.size() == 32 + 8 + 6 * 4 + 16 + 4 + 128 + 4 + 128 +
                                 256 + 24);
  const std::string same = bfbc2::SerializeMeasurementGuestState(state);
  CHECK(serialized == same);
  const auto changes_serialization = [&](auto mutate) {
    auto changed = state;
    mutate(changed);
    return serialized != bfbc2::SerializeMeasurementGuestState(changed);
  };
  CHECK(changes_serialization(
      [](auto& value) { ++value.swap_index; }));
  CHECK(changes_serialization(
      [](auto& value) { ++value.command_buffer_address; }));
  CHECK(changes_serialization(
      [](auto& value) { ++value.fetch_address; }));
  CHECK(changes_serialization(
      [](auto& value) { ++value.frontbuffer_address; }));
  CHECK(changes_serialization(
      [](auto& value) { ++value.frontbuffer_width; }));
  CHECK(changes_serialization(
      [](auto& value) { ++value.frontbuffer_height; }));
  CHECK(changes_serialization(
      [](auto& value) { ++value.frontbuffer_format; }));
  CHECK(changes_serialization(
      [](auto& value) { ++value.campaign_level[15]; }));
  CHECK(changes_serialization(
      [](auto& value) { ++value.game_ui_address; }));
  CHECK(changes_serialization(
      [](auto& value) { ++value.game_ui[127]; }));
  CHECK(changes_serialization(
      [](auto& value) { ++value.simulation_clock_address; }));
  CHECK(changes_serialization(
      [](auto& value) { ++value.simulation_clock[127]; }));
  CHECK(changes_serialization(
      [](auto& value) { ++value.swap_packet[255]; }));
  CHECK(changes_serialization(
      [](auto& value) { ++value.frontbuffer_fetch[23]; }));

  std::puts("bfbc2_measurement_digest_test passed");
  return 0;
}
