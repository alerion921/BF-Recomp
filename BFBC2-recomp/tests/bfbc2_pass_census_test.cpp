#include <array>
#include <cstdio>
#include <optional>

#include "bfbc2_pass_census.h"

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

using bfbc2::MainPassBasis;
using bfbc2::PassCensus;
using bfbc2::PassCensusFrame;
using bfbc2::PassDrawSample;
using bfbc2::PassKey;
using bfbc2::XenosCameraCandidate;

constexpr uint32_t kFrontbufferWidth = 1280;
constexpr uint32_t kColorWrite = 0xF;
constexpr uint32_t kDepthTestWrite = 0x6;

PassKey MakeKey(uint32_t pitch, uint32_t color_mask, uint32_t depth_control,
                uint64_t camera_hash, uint32_t color_info0 = 0) {
  PassKey key;
  key.surface_info = pitch;
  key.color_info0 = color_info0;
  key.color_mask = color_mask;
  key.depth_control = depth_control;
  key.camera_hash = camera_hash;
  return key;
}

PassDrawSample MakeDraw(const PassKey &key, uint32_t index_count,
                        uint64_t vertex_shader_hash = 1) {
  PassDrawSample sample;
  sample.key = key;
  sample.index_count = index_count;
  sample.vertex_shader_hash = vertex_shader_hash;
  sample.has_pixel_shader = key.writes_color0();
  return sample;
}

const std::optional<XenosCameraCandidate> kCamera = XenosCameraCandidate{};
const std::optional<XenosCameraCandidate> kNoCamera;

bool TestGroupsAndStats() {
  PassCensus census;
  const PassKey main = MakeKey(kFrontbufferWidth, kColorWrite,
                               kDepthTestWrite, 10);
  census.AddDraw(MakeDraw(main, 300, 1), kCamera);
  census.AddDraw(MakeDraw(main, 200, 2), kCamera);
  census.AddDraw(MakeDraw(main, 100, 1), kCamera);
  const PassCensusFrame frame = census.EndFrame(kFrontbufferWidth);
  CHECK(frame.draw_count == 3);
  CHECK(frame.overflow_draws == 0);
  CHECK(frame.groups.size() == 1);
  CHECK(frame.groups[0].first_draw == 0);
  CHECK(frame.groups[0].last_draw == 2);
  CHECK(frame.groups[0].draw_count == 3);
  CHECK(frame.groups[0].index_total == 600);
  CHECK(frame.groups[0].pixel_shader_draws == 3);
  CHECK(frame.groups[0].first_vertex_shader_hash == 1);
  CHECK(frame.groups[0].other_vertex_shader_draws == 1);
  CHECK(frame.main_pass == 0u);
  CHECK(frame.main_pass_basis == MainPassBasis::kFrontbufferPitch);

  const PassCensusFrame empty = census.EndFrame(kFrontbufferWidth);
  CHECK(empty.draw_count == 0);
  CHECK(empty.groups.empty());
  CHECK(!empty.main_pass);
  CHECK(empty.main_pass_basis == MainPassBasis::kNone);
  return true;
}

bool TestRejectsShadowWeaponAndReflectionPasses() {
  PassCensus census;
  // Depth-only shadow cascade with more geometry than the main pass.
  const PassKey shadow = MakeKey(1024, 0, kDepthTestWrite, 20, 0x100);
  // Half-resolution reflection pass, also larger than the main pass.
  const PassKey reflection =
      MakeKey(kFrontbufferWidth / 2, kColorWrite, kDepthTestWrite, 30, 0x200);
  const PassKey main =
      MakeKey(kFrontbufferWidth, kColorWrite, kDepthTestWrite, 40);
  // First-person weapon: same target, different camera, less geometry.
  const PassKey weapon =
      MakeKey(kFrontbufferWidth, kColorWrite, kDepthTestWrite, 50);
  // Full-screen post pass without depth testing.
  const PassKey post = MakeKey(kFrontbufferWidth, kColorWrite, 0, 60);
  census.AddDraw(MakeDraw(shadow, 90000), kCamera);
  census.AddDraw(MakeDraw(reflection, 80000), kCamera);
  census.AddDraw(MakeDraw(main, 30000), kCamera);
  census.AddDraw(MakeDraw(main, 30000), kCamera);
  census.AddDraw(MakeDraw(weapon, 20000), kCamera);
  census.AddDraw(MakeDraw(post, 99999), kCamera);
  const PassCensusFrame frame = census.EndFrame(kFrontbufferWidth);
  CHECK(frame.groups.size() == 5);
  CHECK(frame.main_pass == 2u);
  CHECK(frame.groups[2].key == main);
  CHECK(frame.groups[2].index_total == 60000);
  CHECK(frame.main_pass_basis == MainPassBasis::kFrontbufferPitch);
  return true;
}

bool TestFallsBackToAnyPitch() {
  PassCensus census;
  const PassKey small = MakeKey(1024, kColorWrite, kDepthTestWrite, 1);
  const PassKey large = MakeKey(1152, kColorWrite, kDepthTestWrite, 2);
  census.AddDraw(MakeDraw(small, 10), kCamera);
  census.AddDraw(MakeDraw(large, 20), kCamera);
  const PassCensusFrame frame = census.EndFrame(kFrontbufferWidth);
  CHECK(frame.main_pass == 1u);
  CHECK(frame.main_pass_basis == MainPassBasis::kAnyPitch);
  return true;
}

bool TestTiesPreferEarliestPass() {
  PassCensus census;
  const PassKey first =
      MakeKey(kFrontbufferWidth, kColorWrite, kDepthTestWrite, 1);
  const PassKey second =
      MakeKey(kFrontbufferWidth, kColorWrite, kDepthTestWrite, 2);
  census.AddDraw(MakeDraw(first, 50), kCamera);
  census.AddDraw(MakeDraw(second, 50), kCamera);
  const PassCensusFrame frame = census.EndFrame(kFrontbufferWidth);
  CHECK(frame.main_pass == 0u);
  return true;
}

bool TestRequiresDecodedCamera() {
  PassCensus census;
  const PassKey menu =
      MakeKey(kFrontbufferWidth, kColorWrite, kDepthTestWrite, 7);
  census.AddDraw(MakeDraw(menu, 1000), kNoCamera);
  const PassCensusFrame frame = census.EndFrame(kFrontbufferWidth);
  CHECK(frame.groups.size() == 1);
  CHECK(!frame.groups[0].camera);
  CHECK(!frame.main_pass);
  CHECK(frame.main_pass_basis == MainPassBasis::kNone);
  return true;
}

bool TestBoundsGroups() {
  PassCensus census(2);
  std::array<std::optional<size_t>, 3> groups;
  for (uint64_t camera = 1; camera <= 3; ++camera) {
    groups[camera - 1] = census.AddDraw(
        MakeDraw(MakeKey(kFrontbufferWidth, kColorWrite, kDepthTestWrite,
                         camera),
                 10 * uint32_t(camera)),
        kCamera);
  }
  CHECK(groups[0] == 0u);
  CHECK(groups[1] == 1u);
  CHECK(!groups[2]);
  CHECK(census.AddDraw(MakeDraw(MakeKey(kFrontbufferWidth, kColorWrite,
                                        kDepthTestWrite, 1),
                                5),
                       kCamera) == 0u);
  const PassCensusFrame frame = census.EndFrame(kFrontbufferWidth);
  CHECK(frame.groups.size() == 2);
  CHECK(frame.draw_count == 4);
  CHECK(frame.overflow_draws == 1);
  CHECK(frame.main_pass == 1u);
  return true;
}

bool TestCameraHash() {
  std::array<uint32_t, 32> constants{};
  const uint64_t zero_hash =
      bfbc2::HashCameraConstants(constants.data(), constants.size());
  constants[5] = 0x3F800000;
  const uint64_t changed_hash =
      bfbc2::HashCameraConstants(constants.data(), constants.size());
  CHECK(zero_hash != 0);
  CHECK(changed_hash != 0);
  CHECK(zero_hash != changed_hash);
  CHECK(changed_hash ==
        bfbc2::HashCameraConstants(constants.data(), constants.size()));
  return true;
}

} // namespace

int main() {
  const bool passed = TestGroupsAndStats() &&
                      TestRejectsShadowWeaponAndReflectionPasses() &&
                      TestFallsBackToAnyPitch() &&
                      TestTiesPreferEarliestPass() &&
                      TestRequiresDecodedCamera() && TestBoundsGroups() &&
                      TestCameraHash();
  if (!passed) {
    return 1;
  }
  std::puts("bfbc2_pass_census_test passed");
  return 0;
}
