#include "bfbc2_game_images.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#endif

#include <imgui_internal.h>
#include <rex/logging.h>

#include "bfbc2_fbrb.h"
#include "bfbc2_xenon_texture.h"

namespace bfbc2::game_images {
namespace {

struct Source {
  std::filesystem::path file;
  uint64_t offset = 0;
  uint32_t size = 0;
};
struct Pixels {
  int width = 0, height = 0;
  std::vector<uint8_t> rgba;
};

std::unordered_map<std::string, Source> g_sources;  // written before g_ready
std::unordered_map<std::string, Pixels> g_portraits;  // image worker only
std::atomic<bool> g_ready{false};

std::mutex g_mutex;
std::condition_variable g_wake;
std::deque<std::string> g_wanted;                             // to the worker
std::vector<std::pair<std::string, Pixels>> g_done;           // from it

std::string Lower(std::string_view name) {
  while (!name.empty() && name.front() == '/') name.remove_prefix(1);
  std::string out(name);
  for (char& c : out) c = c >= 'A' && c <= 'Z' ? char(c + 32) : c;
  return out;
}

uint16_t Le16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }

// BC1 to BC3 to RGBA.
bool Unpack(const DecodedTexture& texture, Pixels& out) {
  if (texture.subresources.empty()) return false;
  const auto& top = texture.subresources.front();
  const bool alpha_block = texture.format != BlockTextureFormat::kBC1;
  if (texture.format == BlockTextureFormat::kBC5) return false;
  const uint32_t step = alpha_block ? 16 : 8, across = (top.width + 3) / 4, down = (top.height + 3) / 4;
  const uint32_t pitch = top.row_pitch ? top.row_pitch : across * step;
  if (!across || !down || top.blocks.size() < size_t(pitch) * (down - 1) + size_t(across) * step) return false;
  out.width = int(top.width);
  out.height = int(top.height);
  out.rgba.assign(size_t(out.width) * size_t(out.height) * 4, 0);
  for (uint32_t by = 0; by < down; ++by) {
    for (uint32_t bx = 0; bx < across; ++bx) {
      const uint8_t* block = top.blocks.data() + size_t(by) * pitch + size_t(bx) * step;
      std::array<uint8_t, 16> alpha;
      alpha.fill(255);
      if (texture.format == BlockTextureFormat::kBC3) {
        std::array<int, 8> a{block[0], block[1]};
        for (int i = 1; i < 7; ++i) {
          a[size_t(i + 1)] = a[0] > a[1] ? ((7 - i) * a[0] + i * a[1]) / 7 : i < 5 ? ((5 - i) * a[0] + i * a[1]) / 5 : i == 5 ? 0 : 255;
        }
        uint64_t bits = 0;
        for (int i = 0; i < 6; ++i) bits |= uint64_t(block[2 + i]) << (8 * i);
        for (int i = 0; i < 16; ++i) alpha[size_t(i)] = uint8_t(a[size_t(bits >> (3 * i) & 7)]);
      } else if (texture.format == BlockTextureFormat::kBC2) {
        for (int i = 0; i < 16; ++i) alpha[size_t(i)] = uint8_t((block[i / 2] >> (i % 2 * 4) & 15) * 17);
      }
      const uint8_t* color = block + (alpha_block ? 8 : 0);
      const uint16_t c0 = Le16(color), c1 = Le16(color + 2);
      std::array<std::array<int, 4>, 4> c{};
      const auto open = [](uint16_t v) { return std::array<int, 4>{(v >> 11) * 255 / 31, (v >> 5 & 63) * 255 / 63, (v & 31) * 255 / 31, 255}; };
      c[0] = open(c0);
      c[1] = open(c1);
      const bool four = alpha_block || c0 > c1;
      for (size_t k = 0; k < 3; ++k) {
        c[2][k] = four ? (2 * c[0][k] + c[1][k]) / 3 : (c[0][k] + c[1][k]) / 2;
        c[3][k] = four ? (c[0][k] + 2 * c[1][k]) / 3 : 0;
      }
      c[2][3] = 255;
      c[3][3] = four ? 255 : 0;
      const uint32_t which = uint32_t(Le16(color + 4)) | uint32_t(Le16(color + 6)) << 16;
      for (uint32_t i = 0; i < 16; ++i) {
        const uint32_t x = bx * 4 + i % 4, y = by * 4 + i / 4;
        if (x >= top.width || y >= top.height) continue;
        const auto& from = c[which >> (2 * i) & 3];
        uint8_t* to = out.rgba.data() + (size_t(y) * top.width + x) * 4;
        for (size_t k = 0; k < 3; ++k) to[k] = uint8_t(from[k]);
        to[3] = uint8_t(std::min<int>(from[3], alpha[i]));
      }
    }
  }
  return true;
}

// The part that is not see-through. The maps' and the kits' pictures fill only a corner of theirs.
void Crop(Pixels& p) {
  int x0 = p.width, y0 = p.height, x1 = -1, y1 = -1;
  for (int y = 0; y < p.height; ++y) {
    for (int x = 0; x < p.width; ++x) {
      if (p.rgba[(size_t(y) * size_t(p.width) + size_t(x)) * 4 + 3] < 16) continue;
      x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
    }
  }
  if (x1 < x0 || y1 < y0 || (x0 == 0 && y0 == 0 && x1 == p.width - 1 && y1 == p.height - 1)) return;
  const int w = x1 - x0 + 1, h = y1 - y0 + 1;
  std::vector<uint8_t> part(size_t(w) * size_t(h) * 4);
  for (int y = 0; y < h; ++y) {
    std::memcpy(part.data() + size_t(y) * size_t(w) * 4,
                p.rgba.data() + (size_t(y + y0) * size_t(p.width) + size_t(x0)) * 4, size_t(w) * 4);
  }
  p = {w, h, std::move(part)};
}

// Half the size, each four weighed by how solid they are.
void Halve(Pixels& p) {
  const int w = p.width / 2, h = p.height / 2;
  if (w < 1 || h < 1) return;
  std::vector<uint8_t> half(size_t(w) * size_t(h) * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      int sum[3] = {}, alpha = 0;
      for (int k = 0; k < 4; ++k) {
        const uint8_t* from = p.rgba.data() + (size_t(y * 2 + k / 2) * size_t(p.width) + size_t(x * 2 + k % 2)) * 4;
        for (int c = 0; c < 3; ++c) sum[c] += from[c] * from[3];
        alpha += from[3];
      }
      uint8_t* to = half.data() + (size_t(y) * size_t(w) + size_t(x)) * 4;
      for (int c = 0; c < 3; ++c) to[c] = alpha ? uint8_t(sum[c] / alpha) : 0;
      to[3] = uint8_t(alpha / 4);
    }
  }
  p = {w, h, std::move(half)};
}

#ifdef _WIN32
// The converted games have no kitselection pictures in ondemand_awards.
// Decode the original portrait sheets on the image worker and use the
// normal texture upload queue. Rows are factions, columns are classes.
void Portraits(int resource, const char* family, int columns) {
  using Microsoft::WRL::ComPtr;
  const auto module = GetModuleHandleW(nullptr);
  const auto info = FindResourceW(module, MAKEINTRESOURCEW(resource), MAKEINTRESOURCEW(10));
  if (!info) return;
  auto* bytes = static_cast<BYTE*>(LockResource(LoadResource(module, info)));
  ComPtr<IWICImagingFactory> factory;
  ComPtr<IWICStream> stream;
  ComPtr<IWICBitmapDecoder> decoder;
  ComPtr<IWICBitmapFrameDecode> frame;
  ComPtr<IWICFormatConverter> rgba;
  UINT width = 0, height = 0;
  if (!bytes || FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
      FAILED(factory->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory(bytes, SizeofResource(module, info))) ||
      FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) ||
      FAILED(decoder->GetFrame(0, &frame)) || FAILED(factory->CreateFormatConverter(&rgba)) ||
      FAILED(rgba->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0,
                              WICBitmapPaletteTypeCustom)) || FAILED(rgba->GetSize(&width, &height))) {
    REXLOG_WARN("[GameImages] cannot decode {} portraits", family);
    return;
  }
  // The BC1 columns have different widths. Cut in the transparent gutters
  // shared by both factions so Support's elbow stays out of Specialist.
  const auto edge = [&](int col) {
    static constexpr int bc1[] = {0, 308, 592, 919, 1188, 1536};
    return columns == 5 ? int(width) * bc1[col] / 1536 : int(width) * col / columns;
  };
  for (int i = 0; i < columns * 2; ++i) {
    const int col = i % columns, left = edge(col);
    WICRect cell{left, int(height / 2) * (i / columns), edge(col + 1) - left, int(height / 2)};
    Pixels p{cell.Width, cell.Height, {}};
    p.rgba.resize(size_t(p.width) * p.height * 4);
    if (FAILED(rgba->CopyPixels(&cell, UINT(p.width * 4), UINT(p.rgba.size()), p.rgba.data()))) continue;
    Crop(p);
    const std::string key = std::string("hostkits/") + family + "/" + std::to_string(i);
    g_sources.emplace(key, Source{});
    g_portraits.emplace(key, std::move(p));
  }
}
#endif

std::vector<uint8_t> ReadMinimap(const std::string& name, const std::vector<std::filesystem::path>& roots) {
  constexpr std::string_view prefix = "levels/";
  const auto level = name.substr(prefix.size(), name.find('/', prefix.size()) - prefix.size());
  if (level.empty() || level.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") != std::string::npos)
    return {};
  const auto wanted = name + ".res";
  for (const auto& root : roots) {
    for (const char* bundle : {"ingame-00.fbrb", "level-00.fbrb", "loader-00.fbrb"}) {
      const auto path = root / "levels" / level / bundle;
      FbrbArchive archive;
      std::string error;
      if (!ReadFbrbArchiveIndex(path, archive, error)) continue;
      // Mode variants can reference the base level's texture in their own bundle.
      const FbrbEntry* match = nullptr;
      int candidates = 0;
      for (const auto& entry : archive.entries) {
        if (!entry.active || !entry.payload_size) continue;
        auto key = Lower(entry.path);
        std::replace(key.begin(), key.end(), '\\', '/');
        if (!key.ends_with("/ui/minimaptexture.res")) continue;
        match = &entry;
        if (key == wanted) {
          candidates = 1;
          break;
        }
        ++candidates;
      }
      if (!match || candidates != 1) continue;
      if (!archive.payload_compressed) {
        if (match->payload_offset > archive.stored_payload_size ||
            match->payload_size > archive.stored_payload_size - match->payload_offset ||
            match->payload_size > (size_t(32) << 20)) continue;
        std::ifstream in(path, std::ios::binary);
        std::vector<uint8_t> data(match->payload_size);
        if (in.seekg(std::streamoff(archive.stored_payload_offset + match->payload_offset)) &&
            in.read(reinterpret_cast<char*>(data.data()), std::streamsize(data.size()))) return data;
        REXLOG_WARN("[GameImages] Cannot read {} from {}", name, path.string());
        continue;
      }
      std::vector<uint8_t> payload;
      if (!ReadFbrbPayload(archive, size_t(96) << 20, payload, error) ||
          match->payload_offset > payload.size() || match->payload_size > payload.size() - match->payload_offset) {
        REXLOG_WARN("[GameImages] Cannot read {} from {}: {}", name, path.string(), error);
        continue;
      }
      const auto begin = payload.begin() + match->payload_offset;
      return {begin, begin + match->payload_size};
    }
  }
  REXLOG_WARN("[GameImages] No minimap texture found for {}", level);
  return {};
}

bool IsMinimap(std::string_view name) {
  return name.starts_with("levels/") && name.ends_with("/ui/minimaptexture");
}

Pixels Read(const std::string& name, const std::vector<std::filesystem::path>& roots) {
  if (auto portrait = g_portraits.extract(name); !portrait.empty()) return std::move(portrait.mapped());
  Pixels out;
  std::vector<uint8_t> data;
  const bool minimap = IsMinimap(name);
  if (minimap) {
    data = ReadMinimap(name, roots);
    if (data.empty()) return {};
  } else {
    const auto it = g_sources.find(name);
    if (it == g_sources.end()) return out;
    const Source& source = it->second;
    std::ifstream in(source.file, std::ios::binary);
    data.resize(source.size);
    if (!in.seekg(std::streamoff(source.offset)) || !in.read(reinterpret_cast<char*>(data.data()), std::streamsize(data.size()))) return out;
  }
  // "RES" and the kind of resource stand before the texture.
  const size_t skip = data.size() > 64 && !std::memcmp(data.data(), "RES", 3) ? 64 : 0;
  const std::span<const uint8_t> body(data.data() + skip, data.size() - skip);
  XenonTextureHeader header;
  DecodedTexture texture;
  std::string error;
  if (!ParseXenonTextureHeader(body, header, error) || !DecodeXenonTexture(body, header, texture, error, size_t(32) << 20) ||
      !Unpack(texture, out)) {
    REXLOG_WARN("[GameImages] {} could not be read: {}", name, error);
    return {};
  }
  // Weapons and the like keep their frame: so they stay as large beside each other as the game has them.
  if (minimap) {
    // Preserve the full world frame without pinning 16 MiB per variant.
    while (std::min(out.width, out.height) >= 2 && std::max(out.width, out.height) > 1024) Halve(out);
    return out;
  }
  if (name.find("/size") == std::string::npos) Crop(out);
  while (std::max(out.width, out.height) > 640) Halve(out);
  return out;
}

void Work(const std::vector<std::filesystem::path>& archives, const std::vector<std::filesystem::path>& roots) {
#ifdef _WIN32
  if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
    Portraits(201, "bc1", 5);
    Portraits(202, "bf1943", 3);
    CoUninitialize();
  }
#endif
  for (const auto& path : archives) {
    FbrbArchive archive;
    std::string error;
    if (!ReadFbrbArchiveIndex(path, archive, error) || archive.payload_compressed) {
      REXLOG_WARN("[GameImages] {} is not used: {}", path.string(), error.empty() ? "packed" : error);
      continue;
    }
    for (const FbrbEntry& entry : archive.entries) {
      if (!entry.active || !entry.payload_size || !entry.path.ends_with(".res")) continue;
      g_sources[Lower(entry.path.substr(0, entry.path.size() - 4))] = {path, archive.stored_payload_offset + entry.payload_offset, entry.payload_size};
    }
  }
  REXLOG_INFO("[GameImages] {} of the game's menu pictures are there for the menus", g_sources.size());
  g_ready.store(true, std::memory_order_release);
  while (true) {
    std::string name;
    {
      std::unique_lock lock(g_mutex);
      g_wake.wait(lock, [] { return !g_wanted.empty(); });
      name = std::move(g_wanted.back());  // the page that is up now comes first
      g_wanted.pop_back();
    }
    Pixels pixels = Read(name, roots);
    std::lock_guard lock(g_mutex);
    g_done.emplace_back(std::move(name), std::move(pixels));
  }
}

}  // namespace

void Install(std::vector<std::filesystem::path> archives, std::vector<std::filesystem::path> level_roots) {
  static std::atomic<bool> started{false};
  if (!started.exchange(true)) std::thread(Work, std::move(archives), std::move(level_roots)).detach();
}

const Picture* Find(std::string_view name, bool large) {
  if (name.empty() || !g_ready.load(std::memory_order_acquire)) return nullptr;
  // By the names the scripts gave: which file that is does not change.
  static std::unordered_map<std::string, std::string> files;
  static std::unordered_map<std::string, Picture> pictures;
  {
    // A few a frame go to the renderer.
    std::vector<std::pair<std::string, Pixels>> done;
    {
      std::lock_guard lock(g_mutex);
      const size_t count = std::min<size_t>(g_done.size(), 2);
      static int frame = -1;
      if (count && frame != ImGui::GetFrameCount()) {
        frame = ImGui::GetFrameCount();
        done.assign(std::make_move_iterator(g_done.begin()), std::make_move_iterator(g_done.begin() + std::ptrdiff_t(count)));
        g_done.erase(g_done.begin(), g_done.begin() + std::ptrdiff_t(count));
      }
    }
    for (auto& [file, pixels] : done) {
      if (pixels.rgba.empty()) continue;
      // Lives for the rest of the run, as ImGui and the renderer keep it in their lists.
      auto* texture = IM_NEW(ImTextureData)();
      texture->Create(ImTextureFormat_RGBA32, pixels.width, pixels.height);
      texture->UseColors = true;
      std::memcpy(texture->Pixels, pixels.rgba.data(), pixels.rgba.size());
      ImGui::RegisterUserTexture(texture);
      pictures[file] = {texture, float(pixels.width), float(pixels.height)};
    }
  }
  std::string key(name);
  key += large ? '+' : '-';
  auto file = files.find(key);
  if (file == files.end()) {
    std::string found = Lower(name);
    if (const size_t at = found.find("/size2/"); at != std::string::npos) {
      for (const char* size : large ? std::array{"/size1/", "/size2/", "/size3/"} : std::array{"/size2/", "/size3/", "/size1/"}) {
        std::string other = found;
        other.replace(at, 7, size);
        if (!g_sources.contains(other)) continue;
        found = std::move(other);
        break;
      }
    } else if (large && (found.find("/thumbs/") != std::string::npos)) {
      std::string big = "awards/images/big/" + found.substr(found.rfind('/') + 1);
      if (g_sources.contains(big)) found = std::move(big);
    }
    const bool there = IsMinimap(found) || g_sources.contains(found);
    if (there && !pictures.contains(found)) {
      pictures[found] = {};
      std::lock_guard lock(g_mutex);
      g_wanted.push_back(found);
      g_wake.notify_one();
    }
    if (!there) {
      static int told = 0;
      if (told++ < 12) REXLOG_INFO("[GameImages] the game has no picture '{}'", name);
    }
    file = files.emplace(std::move(key), there ? std::move(found) : std::string()).first;
  }
  const auto it = file->second.empty() ? pictures.end() : pictures.find(file->second);
  return it != pictures.end() && it->second.texture ? &it->second : nullptr;
}

}  // namespace bfbc2::game_images
