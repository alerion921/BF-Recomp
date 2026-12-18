// bfbc2_recomp - ReXGlue Recompiled Project

#ifndef BFBC2_PASS_CENSUS_H_
#define BFBC2_PASS_CENSUS_H_

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include "bfbc2_xenos_camera.h"

namespace bfbc2 {

// Identifies a group of draws within one command-processor frame that share
// render targets, viewport, and camera constants c188-c195. Raw register
// values are kept so census output can be correlated with GPU traces.
struct PassKey {
  uint32_t surface_info = 0;
  uint32_t color_info0 = 0;
  uint32_t depth_info = 0;
  uint32_t color_mask = 0;
  uint32_t depth_control = 0;
  uint32_t viewport_x_scale = 0;
  uint32_t viewport_y_scale = 0;
  // FNV-1a over c188-c195; 0 is never produced for real constants.
  uint64_t camera_hash = 0;

  uint32_t surface_pitch() const { return surface_info & 0x3FFF; }
  bool writes_color0() const { return (color_mask & 0xF) != 0; }
  bool depth_test() const { return (depth_control & 0x2) != 0; }
  bool depth_write() const { return (depth_control & 0x4) != 0; }

  bool operator==(const PassKey &other) const = default;
};

struct PassDrawSample {
  PassKey key;
  uint32_t index_count = 0;
  uint64_t vertex_shader_hash = 0;
  bool has_pixel_shader = false;
};

struct PassGroupStats {
  PassKey key;
  uint32_t first_draw = 0;
  uint32_t last_draw = 0;
  uint32_t draw_count = 0;
  uint32_t pixel_shader_draws = 0;
  uint64_t index_total = 0;
  uint64_t first_vertex_shader_hash = 0;
  uint32_t other_vertex_shader_draws = 0;
  std::optional<XenosCameraCandidate> camera;
};

enum class MainPassBasis : uint8_t {
  kNone,
  // A camera pass whose surface pitch equals the frontbuffer width.
  kFrontbufferPitch,
  // No camera pass matched the frontbuffer width; the largest camera pass
  // with color writes and depth testing was chosen instead.
  kAnyPitch,
};

std::string_view MainPassBasisName(MainPassBasis basis);

struct PassCensusFrame {
  std::vector<PassGroupStats> groups;
  uint32_t draw_count = 0;
  uint32_t overflow_draws = 0;
  std::optional<size_t> main_pass;
  MainPassBasis main_pass_basis = MainPassBasis::kNone;
};

uint64_t HashCameraConstants(const uint32_t *constants, size_t word_count);

// Provisional main-scene rule pending census evidence: consider groups with a
// decoded camera, color writes to RT0, and depth testing; prefer groups whose
// surface pitch equals the frontbuffer width; choose the one with the most
// indices, breaking ties by the earliest draw.
std::optional<size_t> SelectMainScenePass(
    const std::vector<PassGroupStats> &groups, uint32_t frontbuffer_width,
    MainPassBasis &basis);

class PassCensus final {
public:
  explicit PassCensus(size_t maximum_groups = 64);

  // Returns the draw's group index in this frame, or nothing on overflow.
  std::optional<size_t> AddDraw(
      const PassDrawSample &sample,
      const std::optional<XenosCameraCandidate> &camera);
  PassCensusFrame EndFrame(uint32_t frontbuffer_width);
  void Reset();

private:
  const size_t maximum_groups_;
  std::vector<PassGroupStats> groups_;
  uint32_t draw_count_ = 0;
  uint32_t overflow_draws_ = 0;
};

} // namespace bfbc2

#endif // BFBC2_PASS_CENSUS_H_
