// The parts that the scopes' and vehicles' sights are put together from (lines, marks, numbers), drawn anew from their
// measures, so that they are sharp on a screen with more lines than the game's 720. Each stays at its place in the atlas:
// what a sight looks like, where it aims and how it moves is the game's.
#include "bfbc2_sight_atlas.h"

#include <algorithm>
#include <cmath>
#include <span>

namespace bfbc2::sights {
namespace {

using icons::Rgb;
constexpr Rgb kWhite{255, 255, 255}, kBlack{0, 0, 0}, kPale{232, 255, 236}, kGreen{60, 214, 90}, kLight{255, 214, 150}, kOrange{255, 96, 30};

struct Mark {
  char kind;
  float v[8];
};
struct Part {
  int number, x, y, w, h, first, count;
  float solid, glow, reach, fall;
  Rgb color, glow_color;
};
#include "bfbc2_sight_atlas.inl"

float Segment(float x, float y, float ax, float ay, float bx, float by) {
  const float dx = bx - ax, dy = by - ay;
  const float t = std::clamp(((x - ax) * dx + (y - ay) * dy) / std::max(dx * dx + dy * dy, 1e-9f), 0.f, 1.f);
  return std::hypot(x - ax - t * dx, y - ay - t * dy);
}

// How far a place is from a mark, below zero in it.
float Distance(const Mark& m, float x, float y) {
  const float* v = m.v;
  if (m.kind == 'B') {
    const float dx = std::abs(x - v[0] - v[2] / 2) - v[2] / 2, dy = std::abs(y - v[1] - v[3] / 2) - v[3] / 2;
    return std::hypot(std::max(dx, 0.f), std::max(dy, 0.f)) + std::min(std::max(dx, dy), 0.f);
  }
  if (m.kind == 'C') return Segment(x, y, v[0], v[1], v[2], v[3]) - v[4];
  if (m.kind == 'A') {
    constexpr float kTurn = 57.29578f;
    const float middle = (v[4] + v[5]) / 2, half = (v[5] - v[4]) / 2;
    const float off = std::remainder(std::atan2(y - v[1], x - v[0]) * kTurn - middle, 360.f);
    if (std::abs(off) <= half) return std::abs(std::hypot(x - v[0], y - v[1]) - v[2]) - v[3];
    const float end = (middle + std::clamp(off, -half, half)) / kTurn;
    return std::hypot(x - v[0] - v[2] * std::cos(end), y - v[1] - v[2] * std::sin(end)) - v[3];
  }
  const int points = v[6] == 0 && v[7] == 0 ? 3 : 4;
  float d = 1e9f;
  bool in = false;
  for (int i = 0, j = points - 1; i < points; j = i++) {
    const float ax = v[2 * i], ay = v[2 * i + 1], bx = v[2 * j], by = v[2 * j + 1];
    d = std::min(d, Segment(x, y, ax, ay, bx, by));
    if ((ay > y) != (by > y) && x < (bx - ax) * (y - ay) / (by - ay) + ax) in = !in;
  }
  return in ? -d : d;
}

struct Shade {
  float alpha, r, g, b;
};

template <class At>
void Fill(icons::Picture& to, int x0, int y0, int w, int h, int scale, At at) {
  for (int y = 0; y < h * scale; ++y) {
    for (int x = 0; x < w * scale; ++x) {
      const Shade c = at((float(x) + 0.5f) / float(scale), (float(y) + 0.5f) / float(scale));
      uint8_t* out = &to.pixels[(size_t(y0 * scale + y) * to.width + size_t(x0 * scale + x)) * 4];
      const float values[] = {c.b, c.g, c.r, c.alpha * 255};
      for (int i = 0; i < 4; ++i) out[i] = uint8_t(std::clamp(values[i], 0.f, 255.f) + 0.5f);
    }
  }
}

}  // namespace

icons::Picture Draw(int scale, const Rgb* color) {
  icons::Picture picture;
  picture.width = picture.height = uint32_t(512 * scale);
  picture.pixels.assign(size_t(picture.width) * picture.height * 4, 0);
  const auto covered = [scale](float distance) { return std::clamp(0.5f - distance * float(scale), 0.f, 1.f); };
  const auto mix = [](Rgb a, Rgb b, float part, float alpha) {
    return Shade{alpha, float(a.r) * part + float(b.r) * (1 - part), float(a.g) * part + float(b.g) * (1 - part), float(a.b) * part + float(b.b) * (1 - part)};
  };
  for (const Part& part : kParts) {
    const std::span marks(kMarks + part.first, size_t(part.count));
    const Rgb glow_color = color && part.glow_color == kGreen ? *color : part.glow_color;
    const Rgb own = color && part.color == kPale ? Rgb{uint8_t(215 + color->r * 40 / 255), uint8_t(215 + color->g * 40 / 255), uint8_t(215 + color->b * 40 / 255)} : part.color;
    Fill(picture, part.x, part.y, part.w, part.h, scale, [&](float x, float y) {
      float d = 1e9f;
      for (const Mark& mark : marks) d = std::min(d, Distance(mark, x, y));
      const float solid = covered(d) * part.solid;
      const float glow = part.glow > 0 ? part.glow * std::exp(-std::pow(std::max(d, 0.f) / part.reach, part.fall)) : 0.f;
      if (part.number == 5 || part.number == 133) return mix(own, kBlack, solid, std::max(solid, covered(d - 1) * 0.8f));  // with a dark edge
      if (part.number == 127) return mix(own, kBlack, solid, std::max(solid, covered(Distance({'A', {28, -1.2f, 19.75f, 3.9f, 8, 172}}, x, y)) * 0.5f));
      return mix(own, glow_color, solid, std::max(solid, glow));
    });
  }
  // The dot of a red dot sight, and the compass' frame with its pointer.
  Fill(picture, 243, 161, 64, 64, scale, [&](float x, float y) {
    const float r = std::hypot(x - 32, y - 32), glow = std::exp(-std::pow(r / 13, 1.35f)), heart = std::exp(-(r / 5.2f) * (r / 5.2f));
    return Shade{std::min(glow * 0.85f + heart * 0.5f, 1.f), 255, 60 + 195 * heart, 70 + 185 * heart};
  });
  Fill(picture, 0, 399, 155, 19, scale, [&](float x, float y) {
    const float frame = std::abs(Distance({'B', {2.5f, 6.5f, 150, 10}}, x, y));
    const float pointer = std::min(Distance({'P', {74.6f, 1, 81.4f, 1, 81.4f, 2.6f, 74.6f, 2.6f}}, x, y), Distance({'P', {74.6f, 2.6f, 81.4f, 2.6f, 78, 5.8f}}, x, y));
    const float line = covered(frame - 0.5f) * 0.6f, dark = covered(frame - 2) * 0.3f, edge = covered(pointer - 1), solid = covered(pointer);
    if (edge > 0.5f) return mix(kWhite, kBlack, solid, edge);
    const float alpha = std::max({line, dark, edge});
    return mix(kWhite, kBlack, alpha > 0 ? line / alpha : 0, alpha);
  });
  return picture;
}

}  // namespace bfbc2::sights
