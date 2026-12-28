#include "flicker.h"
#include "sdk.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <rex/logging/log_category.h>

namespace native_x_renderer::flicker {
namespace {

struct Pass {
  uint32_t surface = 0, color = 0, depth = 0, depth_control = 0, mask = 0, width = 0, height = 0;
  uint32_t draws = 0;
  uint64_t indices = 0, programs = 0;  // the vertex programs of its draws, added up
  std::array<float, 8> constants{};    // the first two vertex constants of its first draw
  bool Same(const Pass& o) const {
    return surface == o.surface && color == o.color && depth == o.depth && depth_control == o.depth_control &&
           mask == o.mask && width == o.width && height == o.height;
  }
};
struct Frame {
  uint64_t number = 0;
  FrameFacts facts;
  std::vector<Pass> passes;
  bool measured = false;
  std::array<float, 4> brightness{};
};

constexpr size_t kKept = 16;   // the brightness comes one to three frames late
constexpr size_t kWidest = 3;  // frames that one flicker lasts at most
constexpr float kJump = 0.04f, kBack = 0.3f;
constexpr uint32_t kMostReports = 40;

std::mutex g_mutex;  // the brightness comes from the record thread
std::array<Frame, kKept> g_frames;
uint64_t g_number = 1;
uint32_t g_reports = 0;
uint64_t g_last_reported = 0;

float Half(uint16_t h) {
  const uint32_t sign = uint32_t(h & 0x8000) << 16, exponent = (h >> 10) & 31, fraction = h & 1023;
  if (!exponent) return (sign ? -1.0f : 1.0f) * std::ldexp(float(fraction), -24);
  uint32_t bits = sign | (exponent == 31 ? 0x7F800000u : (exponent + 112) << 23) | fraction << 13;
  float value;
  std::memcpy(&value, &bits, 4);
  return value;
}

Frame& At(uint64_t number) { return g_frames[number % kKept]; }

std::string Text(const Pass& p) {
  return std::format("{}x{} color {:x} depth {:x} control {:x} mask {:x}: {} draws, {} indices, programs {:x}, constants "
                     "{:.3f} {:.3f} {:.3f} {:.3f} | {:.3f} {:.3f} {:.3f} {:.3f}",
                     p.width, p.height, p.color, p.depth, p.depth_control, p.mask, p.draws, p.indices, p.programs,
                     p.constants[0], p.constants[1], p.constants[2], p.constants[3], p.constants[4], p.constants[5],
                     p.constants[6], p.constants[7]);
}

std::string Text(const Frame& f) {
  const FrameFacts& a = f.facts;
  return std::format("brightness {:.4f} {:.4f} {:.4f} {:.4f}, {} draws, {} drawn, {} without targets, {} failed, {} waiting, "
                     "{} clears, {} resolves, textures {} resolved {} guest {} placeholders, {} loads so far, {} passes",
                     f.brightness[0], f.brightness[1], f.brightness[2], f.brightness[3], a.draws, a.drawn, a.no_targets,
                     a.failed, a.compiling, a.clears, a.resolves, a.resolved, a.guest, a.placeholders, a.loads,
                     f.passes.size());
}

void Report(uint64_t first, size_t width) {
  ++g_reports;
  g_last_reported = first + width;
  const Frame& before = At(first - 1);
  REXLOG_INFO("[nxr-flicker] {} frame(s) from {} on are not like the ones around them", width, first);
  for (uint64_t n = first - 1; n <= first + width; ++n) REXLOG_INFO("[nxr-flicker]   frame {}: {}", n, Text(At(n)));
  // The passes that differ, in the order they were drawn.
  uint32_t lines = 0;
  const Frame& odd = At(first);
  for (size_t i = 0; i < std::max(before.passes.size(), odd.passes.size()) && lines < 12; ++i) {
    const Pass* a = i < before.passes.size() ? &before.passes[i] : nullptr;
    const Pass* b = i < odd.passes.size() ? &odd.passes[i] : nullptr;
    if (a && b && a->Same(*b) && a->draws * 10 <= b->draws * 11 + 20 && b->draws * 10 <= a->draws * 11 + 20) {
      // As many draws: only the main ones, whose constants say what they were seen from.
      if (a->draws < 200) continue;
    }
    ++lines;
    if (a) REXLOG_INFO("[nxr-flicker]   pass {} before: {}", i, Text(*a));
    if (b) REXLOG_INFO("[nxr-flicker]   pass {} in it:  {}", i, Text(*b));
  }
}

// Whether the frames from `first` on, `width` of them, are a flicker; all have their brightness.
bool Odd(uint64_t first, size_t width) {
  for (int c = 0; c < 3; ++c) {
    const float before = At(first - 1).brightness[c], after = At(first + width).brightness[c];
    float least = 1.0e9f;
    for (uint64_t n = first; n < first + width; ++n) {
      const float value = At(n).brightness[c];
      if (!std::isfinite(value)) return std::isfinite(before);
      least = std::min({least, std::abs(value - before), std::abs(value - after)});
    }
    if (least > kJump && std::abs(before - after) < kBack * least) return true;
  }
  return false;
}

}  // namespace

void NoteDraw(const uint32_t* registers, uint32_t width, uint32_t height, uint64_t vs) {
  // By the registers' own names: sdk.h has old ones only for some.
  const auto reg = [registers](rex::xenos::Register r) { return registers[std::to_underlying(r)]; };
  Pass p;
  p.surface = reg(rex::xenos::Register::RB_SURFACE_INFO);
  p.color = reg(rex::xenos::Register::RB_COLOR_INFO);
  p.depth = reg(rex::xenos::Register::RB_DEPTH_INFO);
  p.depth_control = reg(rex::xenos::Register::RB_DEPTHCONTROL) & 0x7F;
  p.mask = reg(rex::xenos::Register::RB_COLOR_MASK) & 0xF;
  p.width = width;
  p.height = height;
  // Only this thread writes the passes; the mutex guards the brightness.
  std::vector<Pass>& passes = At(g_number).passes;
  if (passes.empty() || !passes.back().Same(p)) {
    if (passes.size() >= 400) return;
    std::memcpy(p.constants.data(), &registers[rg::XE_GPU_REG_SHADER_CONSTANT_000_X], sizeof(p.constants));
    passes.push_back(p);
  }
  Pass& pass = passes.back();
  ++pass.draws;
  pass.indices += registers[rg::XE_GPU_REG_VGT_DRAW_INITIATOR] >> 16;
  pass.programs += vs;
}

uint64_t CurrentFrame() { return g_number; }

void NoteBrightness(uint64_t frame, const std::array<uint16_t, 4>& texel) {
  std::lock_guard lock(g_mutex);
  Frame& f = At(frame);
  if (f.number != frame && frame != g_number) return;
  for (size_t i = 0; i < 4; ++i) f.brightness[i] = Half(texel[i]);
  f.measured = true;
}

void EndFrame(const FrameFacts& facts) {
  std::lock_guard lock(g_mutex);
  Frame& done = At(g_number);
  done.number = g_number;
  done.facts = facts;
  // The newest frame whose brightness has come, with all that this needs before it.
  if (g_reports < kMostReports && g_number > kKept) {
    const uint64_t last = g_number - 6;
    for (size_t width = 1; width <= kWidest; ++width) {
      const uint64_t first = last - width;
      if (first <= g_last_reported) continue;
      bool all = true;
      for (uint64_t n = first - 1; n <= last; ++n) all &= At(n).number == n && At(n).measured;
      if (all && Odd(first, width)) {
        Report(first, width);
        break;
      }
    }
  }
  ++g_number;
  Frame& next = At(g_number);
  next.number = g_number;
  next.passes.clear();
  next.measured = false;
}

}  // namespace native_x_renderer::flicker
