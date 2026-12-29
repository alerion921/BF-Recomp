// The game draws its menus from glyph atlases (Output/xenon/Fonts/us/<name>_texture.res, 8 bit, tiled) and tables of each
// glyph's place, offset and advance (<name>_meta.dbx): font3 is Eurostile Demi, its menus' text; font2 is Eurostile Bold
// in large capitals, its headings. BF1943 Reborn's bf_font.cpp reads the same files. Here they become fonts of ImGui's
// (1.92's ImFontLoader): a size asked for is made from the atlas by enlarging each glyph smoothly and bringing its edge
// back to about a pixel, as bfbc2_sharp_text.cpp does for the game's own text.
#include "bfbc2_game_font.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>
#include <rex/logging.h>

#include "bfbc2_dbx_tree.h"
#include "bfbc2_fbrb.h"

namespace bfbc2::game_font {
namespace {

constexpr float kCapital = 0.72f, kAbove = 0.14f;  // of a size: a capital's height, the room over it

struct Glyph {
  int x = 0, y = 0, w = 0, h = 0, left = 0, top = 0, advance = 0;
};
struct Face {
  int w = 0, h = 0, capital = 1, capital_top = 0;
  std::map<uint32_t, Glyph> glyphs;
  std::vector<uint8_t> ink;
  const Face* other = nullptr;  // has the letters this one lacks
};
Face g_text, g_title;
std::atomic<int> g_state{0};  // 1 read, 2 not found, 3 added
ImFont* g_text_font = nullptr;
ImFont* g_title_font = nullptr;

uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

// XGAddress2DTiledOffset for one byte a texel (bfbc2_sharp_text.cpp).
uint32_t Tiled8(uint32_t x, uint32_t y, uint32_t width) {
  const uint32_t aligned = (width + 31) & ~31u;
  const uint32_t macro = ((x >> 5) + (y >> 5) * (aligned >> 5)) << 7;
  const uint32_t micro = (x & 7) + ((y & 6) << 2);
  const uint32_t off = macro + ((micro & ~15u) << 1) + (micro & 15) + ((y & 8) << 3) + ((y & 1) << 4);
  return ((off & ~511u) << 3) + ((off & 448) << 2) + (off & 63) + ((y & 16) << 7) +
         (((((y & 8) >> 2) + (x >> 3)) & 3) << 6);
}

bool Read(const std::vector<uint8_t>& meta, const std::vector<uint8_t>& texture, Face& face) {
  std::vector<dbx_tree::Node> roots;
  if (!dbx_tree::Parse(meta, roots)) return false;
  const auto number = [](const dbx_tree::Node* node, const char* name) {
    const dbx_tree::Node* field = node->Field(name);
    int32_t value = 0;
    if (field) (void)field->Int(value);
    return int(value);
  };
  int border = 1;  // the ink starts this far into a glyph's place
  for (const dbx_tree::Node* data : dbx_tree::Instances(roots, "UI.UIFontData")) border = number(data, "BorderSize");
  for (const dbx_tree::Node* node : dbx_tree::Instances(roots, "UI.UIFontGlyph")) {
    Glyph glyph;
    glyph.x = number(node, "X") + border;
    glyph.y = number(node, "Y") + border;
    glyph.w = number(node, "Width");
    glyph.h = number(node, "Rows");
    glyph.left = number(node, "MinX");
    glyph.top = number(node, "YOffset");
    glyph.advance = number(node, "Advance");
    if (const int code = number(node, "Glyph"); code > 0) face.glyphs[uint32_t(code)] = glyph;
  }
  const auto capital = face.glyphs.find('H');
  if (capital == face.glyphs.end() || capital->second.h < 4) return false;
  face.capital = capital->second.h;
  face.capital_top = capital->second.top;

  const size_t at = texture.size() >= 3 && std::memcmp(texture.data(), "RES", 3) == 0 ? 0x40 : 0;
  if (texture.size() < at + 0x5C) return false;
  const uint8_t* header = texture.data() + at;
  const uint32_t format = Be32(header + 8), w = Be32(header + 16), h = Be32(header + 20);
  if (format != 10 || !w || !h || w > 4096 || h > 4096 || texture.size() < at + 0x5C + size_t(w) * h) return false;
  face.w = int(w);
  face.h = int(h);
  face.ink.resize(size_t(w) * h);
  const uint8_t* texels = header + 0x5C;
  for (uint32_t y = 0; y < h; ++y) {
    for (uint32_t x = 0; x < w; ++x) {
      const uint32_t from = Tiled8(x, y, w);
      face.ink[size_t(y) * w + x] = from < w * h ? texels[from] : 0;
    }
  }
  return true;
}

void Load(const std::filesystem::path& game_root) {
  FbrbArchive archive;
  std::vector<uint8_t> payload;
  std::string error;
  const auto path = game_root / "dist" / "xenon" / "build_overlay-00.fbrb";
  bool ok = ReadFbrbArchiveIndex(path, archive, error) && ReadFbrbPayload(archive, size_t(256) << 20, payload, error);
  if (ok) {
    const auto file = [&](std::string_view name) {
      const std::string full = "Output/xenon/Fonts/us/" + std::string(name);
      for (const FbrbEntry& entry : archive.entries) {
        if (!entry.active || entry.path != full || uint64_t(entry.payload_offset) + entry.payload_size > payload.size()) continue;
        const auto from = payload.begin() + entry.payload_offset;
        return std::vector<uint8_t>(from, from + entry.payload_size);
      }
      return std::vector<uint8_t>();
    };
    ok = Read(file("font3_meta.dbx"), file("font3_texture.res"), g_text) &&
         Read(file("font2_meta.dbx"), file("font2_texture.res"), g_title);
    if (!ok) error = "a font has an unknown layout";
    g_title.other = &g_text;
  }
  if (ok) REXLOG_INFO("[GameFont] the game's menu lettering is ready ({} and {} glyphs)", g_text.glyphs.size(), g_title.glyphs.size());
  else REXLOG_WARN("[GameFont] the game's fonts could not be read: {}", error);
  g_state.store(ok ? 1 : 2, std::memory_order_release);
}

// A texel of one glyph; nothing of its neighbours.
float Ink(const Face& face, const Glyph& glyph, int x, int y) {
  if (x < 0 || y < 0 || x >= glyph.w || y >= glyph.h) return 0;
  const int ax = glyph.x + x, ay = glyph.y + y;
  return ax < face.w && ay < face.h ? face.ink[size_t(ay) * size_t(face.w) + size_t(ax)] / 255.0f : 0;
}

// Catmull-Rom between the texels.
float Sample(const Face& face, const Glyph& glyph, float x, float y) {
  const int ix = int(std::floor(x)), iy = int(std::floor(y));
  const auto weights = [](float t, float (&w)[4]) {
    const float t2 = t * t, t3 = t2 * t;
    w[0] = 0.5f * (-t3 + 2 * t2 - t);
    w[1] = 0.5f * (3 * t3 - 5 * t2 + 2);
    w[2] = 0.5f * (-3 * t3 + 4 * t2 + t);
    w[3] = 0.5f * (t3 - t2);
  };
  float wx[4], wy[4], sum = 0;
  weights(x - ix, wx);
  weights(y - iy, wy);
  for (int j = 0; j < 4; ++j) {
    float row = 0;
    for (int i = 0; i < 4; ++i) row += wx[i] * Ink(face, glyph, ix - 1 + i, iy - 1 + j);
    sum += wy[j] * row;
  }
  return sum;
}

const Face* FaceOf(const ImFontConfig* source) { return static_cast<const Face*>(source->FontData); }

// The face that has the letter: this one, or the text's.
const Face* Find(const Face* face, uint32_t code, const Glyph*& glyph) {
  for (; face; face = face->other) {
    if (const auto it = face->glyphs.find(code); it != face->glyphs.end()) {
      glyph = &it->second;
      return face;
    }
  }
  return nullptr;
}

bool HasGlyph(ImFontAtlas*, ImFontConfig* source, ImWchar code) {
  const Glyph* glyph = nullptr;
  return Find(FaceOf(source), code, glyph) != nullptr;
}

bool InitSize(ImFontAtlas*, ImFontConfig* source, ImFontBaked* baked, void*) {
  if (!source->MergeMode) {
    baked->Ascent = std::ceil(baked->Size * (kAbove + kCapital));
    baked->Descent = -std::floor(baked->Size * kAbove);
  }
  return true;
}

bool LoadGlyph(ImFontAtlas* atlas, ImFontConfig* source, ImFontBaked* baked, void*, ImWchar code, ImFontGlyph* out,
               float* out_advance) {
  const Glyph* glyph = nullptr;
  const Face* face = Find(FaceOf(source), code, glyph);
  if (!face) return false;
  const float scale = kCapital * baked->Size / float(face->capital);
  if (out_advance) {
    *out_advance = glyph->advance * scale;
    return true;
  }
  out->Codepoint = code;
  out->AdvanceX = glyph->advance * scale;
  if (glyph->w <= 0 || glyph->h <= 0) return true;

  const float density = std::max(0.25f, source->RasterizerDensity * baked->RasterizerDensity);
  const float raster = scale * density;
  // The glyph's corner from the text's, in the texture's pixels, and the whole pixels around it.
  const float left = glyph->left * raster;
  const float top = kAbove * baked->Size * density + float(glyph->top - face->capital_top) * raster;
  const int x0 = int(std::floor(left)) - 1, y0 = int(std::floor(top)) - 1;
  const int w = int(std::ceil(left + glyph->w * raster)) + 1 - x0, h = int(std::ceil(top + glyph->h * raster)) + 1 - y0;
  const ImFontAtlasRectId id = ImFontAtlasPackAddRect(atlas, w, h);
  if (id == ImFontAtlasRectId_Invalid) return false;
  ImTextureRect* rect = ImFontAtlasPackGetRect(atlas, id);

  std::vector<uint8_t> pixels(size_t(w) * size_t(h));
  const int parts = raster < 0.9f ? 3 : 1;  // smaller than the atlas: the mean of a few places
  const float edge = 1.0f + std::max(0.0f, raster - 1.0f) * 0.5f;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      float sum = 0;
      for (int j = 0; j < parts; ++j) {
        for (int i = 0; i < parts; ++i) {
          const float px = (x0 + x + (i + 0.5f) / parts - left) / raster - 0.5f;
          const float py = (y0 + y + (j + 0.5f) / parts - top) / raster - 0.5f;
          sum += Sample(*face, *glyph, px, py);
        }
      }
      const float ink = std::clamp((sum / float(parts * parts) - 0.5f) * edge + 0.5f, 0.0f, 1.0f);
      pixels[size_t(y) * size_t(w) + size_t(x)] = uint8_t(std::lround(ink * 255.0f));
    }
  }
  out->X0 = x0 / density;
  out->Y0 = y0 / density;
  out->X1 = (x0 + int(rect->w)) / density;
  out->Y1 = (y0 + int(rect->h)) / density;
  out->Visible = true;
  out->PackId = id;
  ImFontAtlasBakedSetFontGlyphBitmap(atlas, baked, source, out, rect, pixels.data(), ImTextureFormat_Alpha8, w);
  return true;
}

ImFont* Add(ImFontAtlas& atlas, Face& face, const char* name) {
  static const ImFontLoader loader = [] {
    ImFontLoader l;
    l.Name = "bfbc2_game_font";
    l.FontSrcContainsGlyph = HasGlyph;
    l.FontBakedInit = InitSize;
    l.FontBakedLoadGlyph = LoadGlyph;
    return l;
  }();
  ImFontConfig config;
  std::snprintf(config.Name, sizeof(config.Name), "%s", name);
  config.FontData = &face;
  config.FontDataSize = int(sizeof(face));
  config.FontDataOwnedByAtlas = false;
  config.SizePixels = 24.0f;
  config.FontLoader = &loader;
  return atlas.AddFont(&config);
}

}  // namespace

void Install(const std::filesystem::path& game_root) {
  static std::atomic<bool> started{false};
  if (!started.exchange(true)) std::thread([game_root] { Load(game_root); }).detach();
}

void Update(ImFontAtlas& atlas) {
  if (g_state.load(std::memory_order_acquire) != 1) return;
  g_state.store(3, std::memory_order_relaxed);
  g_text_font = Add(atlas, g_text, "BC2 Eurostile Demi");
  g_title_font = Add(atlas, g_title, "BC2 Eurostile Bold");
}

ImFont* Text() { return g_text_font; }
ImFont* Title() { return g_title_font ? g_title_font : g_text_font; }

}  // namespace bfbc2::game_font
