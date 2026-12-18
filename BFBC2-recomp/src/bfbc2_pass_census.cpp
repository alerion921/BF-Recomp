// bfbc2_recomp - ReXGlue Recompiled Project

#include "bfbc2_pass_census.h"

#include <algorithm>

namespace bfbc2 {

std::string_view MainPassBasisName(MainPassBasis basis) {
  switch (basis) {
  case MainPassBasis::kFrontbufferPitch:
    return "frontbuffer-pitch";
  case MainPassBasis::kAnyPitch:
    return "any-pitch";
  case MainPassBasis::kNone:
  default:
    return "none";
  }
}

uint64_t HashCameraConstants(const uint32_t *constants, size_t word_count) {
  uint64_t hash = 0xCBF29CE484222325ull;
  for (size_t i = 0; i < word_count; ++i) {
    for (uint32_t shift = 0; shift < 32; shift += 8) {
      hash ^= (constants[i] >> shift) & 0xFF;
      hash *= 0x100000001B3ull;
    }
  }
  return hash == 0 ? 1 : hash;
}

std::optional<size_t> SelectMainScenePass(
    const std::vector<PassGroupStats> &groups, uint32_t frontbuffer_width,
    MainPassBasis &basis) {
  basis = MainPassBasis::kNone;
  const auto eligible = [](const PassGroupStats &group) {
    return group.camera && group.key.writes_color0() &&
           group.key.depth_test();
  };
  const auto better = [&](size_t candidate, std::optional<size_t> best) {
    if (!best) {
      return true;
    }
    const PassGroupStats &a = groups[candidate];
    const PassGroupStats &b = groups[*best];
    if (a.index_total != b.index_total) {
      return a.index_total > b.index_total;
    }
    return a.first_draw < b.first_draw;
  };

  std::optional<size_t> pitch_match;
  std::optional<size_t> any_pitch;
  for (size_t i = 0; i < groups.size(); ++i) {
    if (!eligible(groups[i])) {
      continue;
    }
    if (better(i, any_pitch)) {
      any_pitch = i;
    }
    if (frontbuffer_width != 0 &&
        groups[i].key.surface_pitch() == frontbuffer_width &&
        better(i, pitch_match)) {
      pitch_match = i;
    }
  }
  if (pitch_match) {
    basis = MainPassBasis::kFrontbufferPitch;
    return pitch_match;
  }
  if (any_pitch) {
    basis = MainPassBasis::kAnyPitch;
  }
  return any_pitch;
}

PassCensus::PassCensus(size_t maximum_groups)
    : maximum_groups_(maximum_groups) {
  groups_.reserve(maximum_groups_);
}

std::optional<size_t> PassCensus::AddDraw(
    const PassDrawSample &sample,
    const std::optional<XenosCameraCandidate> &camera) {
  const uint32_t draw_index = draw_count_++;
  // Draws usually arrive in long runs of the same pass, so check the most
  // recent group first.
  auto group = std::find_if(groups_.rbegin(), groups_.rend(),
                            [&](const PassGroupStats &candidate) {
                              return candidate.key == sample.key;
                            });
  PassGroupStats *stats = nullptr;
  if (group != groups_.rend()) {
    stats = &*group;
  } else if (groups_.size() < maximum_groups_) {
    stats = &groups_.emplace_back();
    stats->key = sample.key;
    stats->first_draw = draw_index;
    stats->first_vertex_shader_hash = sample.vertex_shader_hash;
    stats->camera = camera;
  } else {
    ++overflow_draws_;
    return std::nullopt;
  }
  if (stats->draw_count != 0 &&
      sample.vertex_shader_hash != stats->first_vertex_shader_hash) {
    ++stats->other_vertex_shader_draws;
  }
  stats->last_draw = draw_index;
  ++stats->draw_count;
  stats->index_total += sample.index_count;
  if (sample.has_pixel_shader) {
    ++stats->pixel_shader_draws;
  }
  return size_t(stats - groups_.data());
}

PassCensusFrame PassCensus::EndFrame(uint32_t frontbuffer_width) {
  PassCensusFrame frame;
  frame.groups = std::move(groups_);
  frame.draw_count = draw_count_;
  frame.overflow_draws = overflow_draws_;
  frame.main_pass = SelectMainScenePass(frame.groups, frontbuffer_width,
                                        frame.main_pass_basis);
  Reset();
  return frame;
}

void PassCensus::Reset() {
  groups_.clear();
  groups_.reserve(maximum_groups_);
  draw_count_ = 0;
  overflow_draws_ = 0;
}

} // namespace bfbc2
