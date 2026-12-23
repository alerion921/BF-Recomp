#include "bfbc2_compass.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

#ifndef BFBC2_COMPASS_TEST
#include <rex/logging.h>

#include "bfbc2_fbrb.h"
#if defined(_WIN32) && defined(BFBC2_HAS_NATIVE_X_RENDERER)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <native_x_renderer/native_x_renderer.h>
#endif
#endif

namespace bfbc2::compass {
namespace {

// Where a block of 16 bytes is in the console's tiled order.
uint32_t Tiled(uint32_t x, uint32_t y, uint32_t width) {
  constexpr uint32_t kLog = 4;
  const uint32_t aligned = (width + 31) & ~31u;
  const uint32_t macro = ((x >> 5) + (y >> 5) * (aligned >> 5)) << (kLog + 7);
  const uint32_t micro = ((x & 7) + ((y & 6) << 2)) << kLog;
  const uint32_t o = macro + ((micro & ~15u) << 1) + (micro & 15) + ((y & 8) << (3 + kLog)) + ((y & 1) << 4);
  return ((o & ~511u) << 3) + ((o & 448) << 2) + (o & 63) + ((y & 16) << 7) + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6);
}

using Plane = std::vector<float>;

// A plane, `scale` times as large (Catmull-Rom).
Plane Larger(const Plane& from, int size, int scale) {
  const int to = size * scale;
  const auto weights = [](float t) {
    return std::array<float, 4>{t * (-0.5f + t * (1 - 0.5f * t)), 1 + t * t * (-2.5f + 1.5f * t), t * (0.5f + t * (2 - 1.5f * t)), t * t * (-0.5f + 0.5f * t)};
  };
  const auto pass = [&](const Plane& in, int w, int h, bool across) {
    const int ow = across ? to : w, oh = across ? h : to;
    Plane out(size_t(ow) * oh);
    for (int y = 0; y < oh; ++y) {
      for (int x = 0; x < ow; ++x) {
        const float at = (float(across ? x : y) + 0.5f) / float(scale) - 0.5f;
        const int first = int(std::floor(at));
        const auto k = weights(at - float(first));
        float sum = 0;
        for (int i = 0; i < 4; ++i) {
          const int p = std::clamp(first - 1 + i, 0, size - 1);
          sum += k[size_t(i)] * (across ? in[size_t(y) * w + p] : in[size_t(p) * w + x]);
        }
        out[size_t(y) * ow + x] = sum;
      }
    }
    return out;
  };
  return pass(pass(from, size, size, true), to, size, false);
}

Plane Blurred(const Plane& from, int size, float sigma) {
  const int reach = std::max(1, int(std::ceil(sigma * 3)));
  std::vector<float> k(size_t(reach) * 2 + 1);
  float all = 0;
  for (int i = -reach; i <= reach; ++i) all += k[size_t(i + reach)] = std::exp(-0.5f * float(i * i) / (sigma * sigma));
  Plane half(from.size()), out(from.size());
  for (int y = 0; y < size; ++y) {
    for (int x = 0; x < size; ++x) {
      float sum = 0;
      for (int i = -reach; i <= reach; ++i) sum += k[size_t(i + reach)] * from[size_t(y) * size + std::clamp(x + i, 0, size - 1)];
      half[size_t(y) * size + x] = sum / all;
    }
  }
  for (int y = 0; y < size; ++y) {
    for (int x = 0; x < size; ++x) {
      float sum = 0;
      for (int i = -reach; i <= reach; ++i) sum += k[size_t(i + reach)] * half[size_t(std::clamp(y + i, 0, size - 1)) * size + x];
      out[size_t(y) * size + x] = sum / all;
    }
  }
  return out;
}

// The brightest within a circle.
Plane Brightest(const Plane& from, int size, int reach) {
  std::vector<std::pair<int, int>> around;
  for (int y = -reach; y <= reach; ++y) {
    for (int x = -reach; x <= reach; ++x) {
      if (x * x + y * y <= reach * reach + reach) around.emplace_back(x, y);
    }
  }
  Plane out(from.size());
  for (int y = 0; y < size; ++y) {
    for (int x = 0; x < size; ++x) {
      float most = 0;
      for (const auto& [dx, dy] : around) most = std::max(most, from[size_t(std::clamp(y + dy, 0, size - 1)) * size + std::clamp(x + dx, 0, size - 1)]);
      out[size_t(y) * size + x] = most;
    }
  }
  return out;
}

}  // namespace

std::vector<uint8_t> Decode(std::span<const uint8_t> blocks) {
  constexpr int kBlocks = kSize / 4;
  if (blocks.size() < size_t(kBlocks) * kBlocks * 16) return {};
  std::vector<uint8_t> out(size_t(kSize) * kSize * 4);
  for (int by = 0; by < kBlocks; ++by) {
    for (int bx = 0; bx < kBlocks; ++bx) {
      const uint32_t from = Tiled(uint32_t(bx), uint32_t(by), kBlocks);
      uint8_t b[16];
      for (uint32_t i = 0; i < 16; ++i) b[i] = blocks[from + (i ^ 1)];  // 16-bit words, the console's way round
      int alpha[8] = {b[0], b[1]};
      for (int i = 2; i < 8; ++i) {
        alpha[i] = b[0] > b[1] ? ((8 - i) * b[0] + (i - 1) * b[1]) / 7 : i == 6 ? 0 : i == 7 ? 255 : ((6 - i) * b[0] + (i - 1) * b[1]) / 5;
      }
      uint64_t bits = 0;
      for (int i = 0; i < 6; ++i) bits |= uint64_t(b[2 + i]) << (8 * i);
      int color[4][3];
      const int c[2] = {b[8] | b[9] << 8, b[10] | b[11] << 8};
      for (int i = 0; i < 2; ++i) {
        color[i][0] = (c[i] >> 11) * 255 / 31;
        color[i][1] = (c[i] >> 5 & 63) * 255 / 63;
        color[i][2] = (c[i] & 31) * 255 / 31;
      }
      for (int k = 0; k < 3; ++k) {
        color[2][k] = (2 * color[0][k] + color[1][k]) / 3;
        color[3][k] = (color[0][k] + 2 * color[1][k]) / 3;
      }
      const uint32_t picks = uint32_t(b[12]) | uint32_t(b[13]) << 8 | uint32_t(b[14]) << 16 | uint32_t(b[15]) << 24;
      for (int i = 0; i < 16; ++i) {
        uint8_t* to = &out[(size_t(by * 4 + i / 4) * kSize + size_t(bx * 4 + i % 4)) * 4];
        for (int k = 0; k < 3; ++k) to[k] = uint8_t(color[picks >> (2 * i) & 3][k]);
        to[3] = uint8_t(alpha[bits >> (3 * i) & 7]);
      }
    }
  }
  return out;
}

std::vector<uint8_t> Sharpen(const std::vector<uint8_t>& pixels, int scale) {
  if (pixels.size() != size_t(kSize) * kSize * 4 || scale < 1) return {};
  // What is seen of the lines and letters: their light with their cover. The dark ring behind them is in the cover alone.
  Plane light(size_t(kSize) * kSize), cover(light.size());
  for (size_t i = 0; i < light.size(); ++i) {
    const uint8_t* p = &pixels[i * 4];
    cover[i] = float(p[3]) / 255;
    light[i] = float(std::max({p[0], p[1], p[2]})) / 205 * cover[i];
  }
  // Some pixels of the picture have lost their cover: what most of their neighbours have.
  const Plane given = cover;
  for (int y = 1; y + 1 < kSize; ++y) {
    for (int x = 1; x + 1 < kSize; ++x) {
      const size_t at = size_t(y) * kSize + x;
      if (given[at] > 0.03f) continue;
      std::array<float, 9> n;
      for (int i = 0; i < 9; ++i) n[size_t(i)] = given[at + size_t((i / 3 - 1) * kSize + i % 3 - 1)];
      std::ranges::nth_element(n, n.begin() + 4);
      if (n[4] > 0.2f) cover[at] = n[4];
    }
  }
  const int size = kSize * scale;
  Plane shape = Larger(Blurred(light, kSize, 0.5f), kSize, scale), dark = Larger(cover, kSize, scale);
  for (float& v : shape) v = std::max(v, 0.0f);
  // Against the brightest near it: a thin grey line gets as clear an edge as a letter.
  const Plane bright = Blurred(Brightest(shape, size, int(std::lround(1.6f * float(scale)))), size, 0.8f * float(scale));
  std::vector<uint8_t> out(size_t(size) * size * 4);
  for (size_t i = 0; i < shape.size(); ++i) {
    float edge = std::clamp((shape[i] / std::max(bright[i], 0.22f) - 0.5f) * 1.1f * float(scale) + 0.5f, 0.0f, 1.0f);
    edge = edge * edge * (3 - 2 * edge) * std::clamp((bright[i] - 0.06f) / 0.34f, 0.0f, 1.0f);
    const float a = std::clamp(std::max(dark[i], edge), 0.0f, 1.0f), part = a > 0.001f ? edge / a : 0;
    constexpr float kColor[] = {186, 216, 222};
    for (int k = 0; k < 3; ++k) out[i * 4 + size_t(k)] = uint8_t(std::lround(kColor[k] * part));
    out[i * 4 + 3] = uint8_t(std::lround(a * 255));
  }
  return out;
}

#ifndef BFBC2_COMPASS_TEST
void Install([[maybe_unused]] std::vector<std::filesystem::path> folders) {
#if defined(_WIN32) && defined(BFBC2_HAS_NATIVE_X_RENDERER)
  static std::atomic<bool> started{false};
  if (started.exchange(true)) return;
  std::thread([folders = std::move(folders)] {
    // The renderer knows the game's picture by its data (XXH3), so another one is never replaced.
    constexpr uint64_t kHash = 0xBD849D2598F8282Dull;
    constexpr size_t kHead = 0x5C;
    for (const auto& folder : folders) {
      const auto file = folder / "levels" / "nam_common" / "ingame-00.fbrb";
      std::error_code none;
      if (!std::filesystem::is_regular_file(file, none)) continue;
      FbrbArchive archive;
      std::vector<uint8_t> payload;
      std::string error;
      if (!ReadFbrbArchiveIndex(file, archive, error) || !ReadFbrbPayload(archive, size_t(256) << 20, payload, error)) {
        REXLOG_WARN("[Compass] Vietnam's map ring could not be read: {}", error);
        continue;
      }
      for (const FbrbEntry& entry : archive.entries) {
        constexpr std::string_view kName = "nam_minimapcompass.res";
        std::string name = entry.path;
        std::ranges::transform(name, name.begin(), [](unsigned char c) { return char(c >= 'A' && c <= 'Z' ? c + 32 : c); });
        if (!name.ends_with(kName) || entry.payload_size < kHead + kSize * kSize ||
            uint64_t(entry.payload_offset) + entry.payload_size > payload.size()) {
          continue;
        }
        const int lines = GetSystemMetrics(SM_CYSCREEN), scale = std::clamp(((lines > 0 ? lines : 1440) + 719) / 720, 2, 4);
        std::vector<uint8_t> made = Sharpen(Decode(std::span(payload).subspan(entry.payload_offset + kHead)), scale);
        if (made.empty()) continue;
        native_x_renderer::ReplaceTexture(kHash, std::string("Vietnam's map ring"), kSize * uint32_t(scale), kSize * uint32_t(scale), std::move(made));
        REXLOG_INFO("[Compass] the ring of Vietnam's map is {} times as fine", scale);
        return;
      }
    }
  }).detach();
#endif
}
#endif

}  // namespace bfbc2::compass
