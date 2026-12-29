// Sharper text in the game's HUD and menus, ported from Battlefield 1943 Reborn's sharp_text.cpp (its D200).
//
// Bad Company 2 draws its text from glyph atlases made for 720p (Output/xenon/Fonts/<language>/<name>_texture.res in
// dist/xenon/build_overlay-00.fbrb: format 10, one byte a texel, tiled; the same system as Battlefield 1943's). At a
// higher resolution every letter is a 720p glyph stretched: soft edges. NativeXRenderer hands each tiled 8 bit texture
// the game loads to Upscale below (native_x_renderer::SetTextureUpscaler); a font atlas (its data the same as one of
// the font textures in the player's own game files, read once at the start on a worker) gets a copy `scale` times as
// large: each glyph's coverage enlarged smoothly (Catmull-Rom, a row pass then a column pass) and its edge brought back
// to about one screen pixel (the coverage around one half stretched by the scale), so the letters keep their shapes
// and lose the blur. The scale follows the screen's height (720 lines a step: 2 at 1080 and 1440, 3 at 2160, 4 at
// most). Nothing of the game's is shipped or stored: the copy is made from the atlas in memory, each start.
// bfbc2_sharp_text (default true) turns it off; read at the start.
#include "bfbc2_sharp_text.h"

#if defined(_WIN32) && defined(BFBC2_HAS_NATIVE_X_RENDERER)

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <native_x_renderer/native_x_renderer.h>
#include <rex/cvar.h>
#include <rex/logging.h>

#include "bfbc2_fbrb.h"

REXCVAR_DEFINE_BOOL(bfbc2_sharp_text, true, "BFBC2",
                    "The game's text drawn from sharper copies of its own glyph atlases, built at the start from the "
                    "game's files at the screen's resolution (made for 720p, they are soft at 1440p). Read at the start");
REXCVAR_DEFINE_DOUBLE(bfbc2_sharp_text_strength, 0.45, "BFBC2",
                      "How hard the sharper text's edges are: 0 the glyphs only enlarged smoothly, 1 BF1943 Reborn's "
                      "edge of about 1.2 screen pixels (crisp, can look rough on small text). Read at the start");

namespace bfbc2::sharp_text {
namespace {

std::mutex g_mutex;
std::condition_variable g_ready_cv;
bool g_ready = false;
std::map<uint64_t, std::string> g_fonts;  // a font texture's data as the game holds it (FNV-1a 64, its size) -> name

uint64_t Fnv(const uint8_t* p, size_t n) {
  uint64_t h = 1469598103934665603ull;
  for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
  return h;
}
uint64_t Key(const uint8_t* tiled, uint32_t w, uint32_t h) { return Fnv(tiled, size_t(w) * h) ^ (uint64_t(w) << 32) ^ h; }
uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

// XGAddress2DTiledOffset for one byte a texel.
uint32_t Tiled8(uint32_t x, uint32_t y, uint32_t width) {
  const uint32_t aligned = (width + 31) & ~31u;
  const uint32_t macro = ((x >> 5) + (y >> 5) * (aligned >> 5)) << 7;
  const uint32_t micro = (x & 7) + ((y & 6) << 2);
  const uint32_t off = macro + ((micro & ~15u) << 1) + (micro & 15) + ((y & 8) << 3) + ((y & 1) << 4);
  return ((off & ~511u) << 3) + ((off & 448) << 2) + (off & 63) + ((y & 16) << 7) +
         (((((y & 8) >> 2) + (x >> 3)) & 3) << 6);
}

// The game's font textures: an optional 0x40 byte "RES" wrapper, then a 0x5C byte header with the format (10 for
// these 8 bit ones) at +8, the width at +16 and the height at +20; the texels after it, tiled (checked on BC2's
// us/font2_texture.res: 512 x 256, 131072 bytes of glyphs).
void LoadFonts(std::filesystem::path game_root) {
  std::map<uint64_t, std::string> fonts;
  const std::filesystem::path archive_path = game_root / "dist" / "xenon" / "build_overlay-00.fbrb";
  bfbc2::FbrbArchive archive;
  std::vector<uint8_t> payload;
  std::string error;
  if (!bfbc2::ReadFbrbArchiveIndex(archive_path, archive, error) ||
      !bfbc2::ReadFbrbPayload(archive, size_t(256) << 20, payload, error)) {
    REXLOG_WARN("BC2 sharp text: the game's font archive could not be read: {}", error);
  } else {
    static constexpr std::string_view kPrefix = "Output/xenon/Fonts/", kSuffix = "_texture.res";
    for (const bfbc2::FbrbEntry& entry : archive.entries) {
      const std::string& name = entry.path;
      if (!entry.active || name.size() < kPrefix.size() + kSuffix.size() || name.compare(0, kPrefix.size(), kPrefix) ||
          name.compare(name.size() - kSuffix.size(), kSuffix.size(), kSuffix) ||
          uint64_t(entry.payload_offset) + entry.payload_size > payload.size()) {
        continue;
      }
      const uint8_t* tex = payload.data() + entry.payload_offset;
      const size_t size = entry.payload_size;
      const size_t at = size >= 3 && std::memcmp(tex, "RES", 3) == 0 ? 0x40 : 0;
      if (size < at + 0x5C) continue;
      const uint8_t* hd = tex + at;
      const uint32_t fmt = Be32(hd + 8), w = Be32(hd + 16), h = Be32(hd + 20);
      if (fmt != 10 || !w || !h || w > 4096 || h > 4096 || size < at + 0x5C + size_t(w) * h) continue;
      fonts[Key(hd + 0x5C, w, h)] = name.substr(kPrefix.size(), name.size() - kPrefix.size() - kSuffix.size());
    }
  }
  REXLOG_INFO("BC2 sharp text: {} of the game's font textures known", fonts.size());
  std::lock_guard lock(g_mutex);
  g_fonts = std::move(fonts);
  g_ready = true;
  g_ready_cv.notify_all();
}

int ScreenScale() {
  int lines = 1440;
  if (const int h = GetSystemMetrics(SM_CYSCREEN); h > 0) lines = h;
  return std::clamp((lines + 719) / 720, 2, 4);
}

// Catmull-Rom weights for the fraction t.
void Weights(float t, float (&w)[4]) {
  const float t2 = t * t, t3 = t2 * t;
  w[0] = 0.5f * (-t3 + 2 * t2 - t);
  w[1] = 0.5f * (3 * t3 - 5 * t2 + 2);
  w[2] = 0.5f * (-3 * t3 + 4 * t2 + t);
  w[3] = 0.5f * (t3 - t2);
}

// `src` (w x h, 0..1) `s` times as large along x (rows) into `dst` (w*s x h).
void Rows(const std::vector<float>& src, uint32_t w, uint32_t h, int s, std::vector<float>& dst) {
  const uint32_t ow = w * s;
  dst.assign(size_t(ow) * h, 0.0f);
  for (uint32_t x = 0; x < ow; ++x) {
    const float at = (x + 0.5f) / s - 0.5f;
    const int i = int(std::floor(at));
    float wt[4];
    Weights(at - i, wt);
    int idx[4];
    for (int k = 0; k < 4; ++k) idx[k] = std::clamp(i - 1 + k, 0, int(w) - 1);
    for (uint32_t y = 0; y < h; ++y) {
      const float* row = &src[size_t(y) * w];
      dst[size_t(y) * ow + x] = row[idx[0]] * wt[0] + row[idx[1]] * wt[1] + row[idx[2]] * wt[2] + row[idx[3]] * wt[3];
    }
  }
}

// The same along y (columns): `src` (w x h) into `dst` (w x h*s).
void Columns(const std::vector<float>& src, uint32_t w, uint32_t h, int s, std::vector<float>& dst) {
  const uint32_t oh = h * s;
  dst.assign(size_t(w) * oh, 0.0f);
  for (uint32_t y = 0; y < oh; ++y) {
    const float at = (y + 0.5f) / s - 0.5f;
    const int i = int(std::floor(at));
    float wt[4];
    Weights(at - i, wt);
    const float* r[4];
    for (int k = 0; k < 4; ++k) r[k] = &src[size_t(std::clamp(i - 1 + k, 0, int(h) - 1)) * w];
    float* out = &dst[size_t(y) * w];
    for (uint32_t x = 0; x < w; ++x) out[x] = r[0][x] * wt[0] + r[1][x] * wt[1] + r[2][x] * wt[2] + r[3][x] * wt[3];
  }
}

bool Upscale(uint32_t width, uint32_t height, const uint8_t* guest, std::vector<uint8_t>& out, uint32_t& scale) {
  if (!guest || width > 4096 || height > 4096) return false;
  const uint64_t key = Key(guest, width, height);
  std::string name;
  {
    // The fonts are read on a worker from the start; the game's first fonts may come before that is done (once).
    std::unique_lock lock(g_mutex);
    g_ready_cv.wait_for(lock, std::chrono::seconds(5), [] { return g_ready; });
    const auto it = g_fonts.find(key);
    if (it == g_fonts.end()) return false;
    name = it->second;
  }
  std::vector<float> a(size_t(width) * height), wide, tall;
  for (uint32_t y = 0; y < height; ++y)
    for (uint32_t x = 0; x < width; ++x) a[size_t(y) * width + x] = guest[Tiled8(x, y, width)] / 255.0f;
  const int s = ScreenScale();
  Rows(a, width, height, s, wide);
  Columns(wide, width * s, height, s, tall);
  // The edge: the enlarged coverage around one half stretched, so a letter's outline is where the game's coverage is
  // half. Reborn's stretch is 0.85 times the scale (an edge about 1.2 pixels wide at the screen's size), which looked
  // rough on BC2's small HUD text (21 Dec 2026); bfbc2_sharp_text_strength goes from 1 (no stretch: the smooth
  // enlargement alone) to Reborn's, 0.45 by default (1.3 at a scale of 2, an edge about 1.6 pixels wide).
  const float strength = float(std::clamp(REXCVAR_GET(bfbc2_sharp_text_strength), 0.0, 1.0));
  const float gain = 1.0f + (0.85f * float(s) - 1.0f) * strength;
  out.resize(tall.size());
  for (size_t i = 0; i < tall.size(); ++i)
    out[i] = uint8_t(std::clamp((tall[i] - 0.5f) * gain + 0.5f, 0.0f, 1.0f) * 255.0f + 0.5f);
  scale = uint32_t(s);
  REXLOG_INFO("BC2 sharp text: the game's {} font ({}x{}) drawn from a copy {} times as large", name, width, height, s);
  return true;
}

}  // namespace

void Install(const std::filesystem::path& game_root) {
  if (!REXCVAR_GET(bfbc2_sharp_text)) {
    REXLOG_INFO("BC2 sharp text: off (bfbc2_sharp_text)");
    return;
  }
  std::thread([game_root] { LoadFonts(game_root); }).detach();
  native_x_renderer::SetTextureUpscaler(&Upscale);
}

}  // namespace bfbc2::sharp_text

#else

namespace bfbc2::sharp_text {
void Install(const std::filesystem::path&) {}
}  // namespace bfbc2::sharp_text

#endif
