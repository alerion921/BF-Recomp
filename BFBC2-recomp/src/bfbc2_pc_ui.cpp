// PC button prompts for the console UI, ported from bf1943-reborn's runtime/pc_ui.cpp.
// The Xbox 360 glyphs in BFBC2's 256x256 button atlas (C4114997E792AF94) are redrawn
// as key caps showing the current PC bindings; no game assets are shipped.
#include "bfbc2_pc_ui.h"

#include "bfbc2_keybinds.h"

#if defined(_WIN32) && defined(BFBC2_HAS_NATIVE_X_RENDERER)

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <rex/cvar.h>
#include <rex/input_keys.h>
#include <rex/logging.h>
#include <native_x_renderer/native_x_renderer.h>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace bfbc2::pc_ui {
namespace {

constexpr uint32_t kAtlasWidth = 256;
constexpr uint32_t kAtlasHeight = 256;
constexpr uint64_t kAtlasHash = 0xC4114997E792AF94ull;

// Inclusive pixel boxes of the Xbox 360 glyphs in the atlas.
struct Icon {
  uint16_t x0, y0, x1, y1;
  const char* binding;  // keybind cvar, or "@DPAD" for the combined d-pad glyph
};

constexpr Icon kIcons[] = {
    {205, 1, 232, 28, "keybind_a"},
    {37, 201, 64, 228, "keybind_b"},
    {70, 187, 97, 214, "keybind_x"},
    {116, 155, 143, 182, "keybind_y"},
    {77, 161, 113, 184, "keybind_left_shoulder"},
    {114, 129, 150, 152, "keybind_right_shoulder"},
    {173, 1, 202, 30, "keybind_left_trigger"},
    {145, 74, 174, 103, "keybind_right_trigger"},
    {69, 1, 114, 42, "@LS"},  // left stick: move + click (sprint)
    {1, 38, 46, 79, "@RS"},   // right stick: look + click (crouch)
    {181, 33, 214, 58, "keybind_start"},
    {1, 194, 34, 219, "keybind_back"},
    {1, 126, 38, 163, "@DPAD"},
};

constexpr const char* kBindings[] = {
    "keybind_left_trigger",  "keybind_right_trigger", "keybind_lstick_up",
    "keybind_lstick_down",   "keybind_lstick_left",   "keybind_lstick_right",
    "keybind_lstick_press",  "keybind_a",             "keybind_b",
    "keybind_x",             "keybind_y",             "keybind_left_shoulder",
    "keybind_right_shoulder", "keybind_rstick_press", "keybind_dpad_up",
    "keybind_dpad_down",     "keybind_dpad_left",     "keybind_dpad_right",
    "keybind_back",          "keybind_start",
};

std::string_view Trim(std::string_view s) {
  auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
  while (!s.empty() && space(s.front())) s.remove_prefix(1);
  while (!s.empty() && space(s.back())) s.remove_suffix(1);
  return s;
}

// A key as an icon label: a short name, or a mouse picture ("@L", "@R", "@W").
std::wstring KeyLabel(int vk) {
  switch (vk) {
    case 0: return L"-";
    case VK_LBUTTON: return L"@L";
    case VK_RBUTTON: return L"@R";
    case VK_MBUTTON: return L"@W";
    case VK_XBUTTON1: return L"M4";
    case VK_XBUTTON2: return L"M5";
    case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT: return L"SHIFT";
    case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL: return L"CTRL";
    case VK_MENU: case VK_LMENU: case VK_RMENU: return L"ALT";
    case VK_SPACE: return L"SPACE";
    case VK_TAB: return L"TAB";
    case VK_ESCAPE: return L"ESC";
    case VK_RETURN: return L"ENTER";
    case VK_BACK: return L"\u232B";
    case VK_UP: return L"\u2191";
    case VK_DOWN: return L"\u2193";
    case VK_LEFT: return L"\u2190";
    case VK_RIGHT: return L"\u2192";
    case VK_CAPITAL: return L"CAPS";
    case VK_INSERT: return L"INS";
    case VK_DELETE: return L"DEL";
    case VK_HOME: return L"HOME";
    case VK_END: return L"END";
    case VK_PRIOR: return L"PGUP";
    case VK_NEXT: return L"PGDN";
    case 0x0E:  // rex::VirtualKey::kWheelUp
    case 0x0F:  // rex::VirtualKey::kWheelDown
      return L"@W";
  }
  if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) return std::wstring(1, wchar_t(vk));
  if (vk >= VK_F1 && vk <= VK_F1 + 23) return L"F" + std::to_wstring(vk - VK_F1 + 1);
  if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD0 + 9) return L"NUM" + std::to_wstring(vk - VK_NUMPAD0);
  switch (vk) {
    case VK_ADD: return L"NUM+";
    case VK_SUBTRACT: return L"NUM-";
    case VK_MULTIPLY: return L"NUM*";
    case VK_DIVIDE: return L"NUM/";
  }
  const UINT scan = MapVirtualKeyW(UINT(vk), MAPVK_VK_TO_VSC);
  wchar_t name[32] = {};
  if (scan && GetKeyNameTextW(LONG(scan << 16), name, 32) > 0) {
    std::wstring s = name;
    for (wchar_t& c : s) c = wchar_t(towupper(c));
    return s;
  }
  return L"?";
}

std::wstring SingleKeyLabel(std::string_view name) {
  const rex::VirtualKey vk = rex::ParseVirtualKey(name);
  if (vk != rex::VirtualKey::kNone) return KeyLabel(int(vk));
  std::wstring fallback;
  for (const char c : name) {
    fallback += wchar_t(std::toupper(static_cast<unsigned char>(c)));
  }
  if (fallback.size() > 6) fallback.resize(6);
  return fallback.empty() ? L"-" : fallback;
}

std::wstring LabelForKeyName(std::string_view name) {
  name = Trim(name);
  if (name.empty()) return L"-";
  if (name.find('+') == std::string_view::npos) return SingleKeyLabel(name);
  std::wstring out;
  while (!name.empty()) {
    const size_t plus = name.find('+');
    const std::string_view part = Trim(plus == std::string_view::npos ? name : name.substr(0, plus));
    if (!part.empty()) {
      if (!out.empty()) out += L"+";
      out += SingleKeyLabel(part);
    }
    if (plus == std::string_view::npos) break;
    name.remove_prefix(plus + 1);
  }
  return out;
}

std::wstring BoundLabel(const char* cvar) {
  const std::string token = bfbc2::keybinds::FirstKey(cvar);
  return token.empty() ? L"-" : LabelForKeyName(token);
}

bool IsSingleKeyLabel(const std::wstring& label) {
  return label.size() == 1 && label[0] != L'-';
}

std::wstring MovementLabel() {
  constexpr const char* kDirs[] = {
      "keybind_lstick_up", "keybind_lstick_left", "keybind_lstick_down",
      "keybind_lstick_right"};
  std::wstring joined;
  for (const char* cvar : kDirs) {
    const std::wstring label = BoundLabel(cvar);
    if (!IsSingleKeyLabel(label)) return L"\u2191\u2190\u2193\u2192";
    joined += label;
  }
  return joined;
}

std::vector<std::wstring> DpadParts() {
  constexpr const char* kDirs[] = {
      "keybind_dpad_up", "keybind_dpad_left", "keybind_dpad_down", "keybind_dpad_right"};
  std::vector<std::wstring> parts;
  for (const char* cvar : kDirs) {
    const std::wstring label = BoundLabel(cvar);
    if (!IsSingleKeyLabel(label)) return {L"\u2191", L"\u2190", L"\u2193", L"\u2192"};
    parts.push_back(label);
  }
  return parts;
}

uint64_t Fnv1aUpdate(uint64_t hash, std::string_view data) {
  for (const unsigned char c : data) {
    hash = (hash ^ c) * 0x100000001b3ull;
  }
  return hash;
}

uint64_t Signature() {
  uint64_t hash = 0xcbf29ce484222325ull;
  for (const char* cvar : kBindings) {
    hash = Fnv1aUpdate(hash, cvar);
    hash = Fnv1aUpdate(hash, std::string_view("\0", 1));
    const std::string value = rex::cvar::GetFlagByName(cvar);
    hash = Fnv1aUpdate(hash, value);
    hash = Fnv1aUpdate(hash, "\n");
  }
  return hash;
}

// Text coverage (0..255) for a w*h box: the largest bold font whose letters fit,
// placed by what is drawn. Line heights differ between fonts, and centering by
// them cut the lower part off single letters.
std::vector<uint8_t> RenderLabel(const wchar_t* text, int w, int h) {
  std::vector<uint8_t> cover(size_t(w) * h, 0);
  const int canvas_w = w * 4, canvas_h = h * 4;
  HDC dc = CreateCompatibleDC(nullptr);
  BITMAPINFO bi{};
  bi.bmiHeader = {sizeof(BITMAPINFOHEADER), canvas_w, -canvas_h, 1, 32, BI_RGB};
  void* bits = nullptr;
  HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (!bmp || !bits) {
    DeleteDC(dc);
    return cover;
  }
  HGDIOBJ old_bmp = SelectObject(dc, bmp);
  const int len = int(wcslen(text));
  const int room_w = std::max(4, w - std::max(4, w / 5));
  const int room_h = std::max(4, int(h * (len > 1 ? 0.5 : 0.62)));
  for (int size = int(h * 1.1); size >= 6; --size) {
    HFONT font = CreateFontW(-size, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH,
                             len > 1 ? L"Bahnschrift SemiBold Condensed" : L"Segoe UI Symbol");
    HGDIOBJ old_font = SelectObject(dc, font);
    memset(bits, 0, size_t(canvas_w) * canvas_h * 4);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    RECT r{0, 0, canvas_w, canvas_h};
    DrawTextW(dc, text, len, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    GdiFlush();
    SelectObject(dc, old_font);
    DeleteObject(font);
    const auto* px = static_cast<const uint8_t*>(bits);
    auto ink = [px, canvas_w](int x, int y) {
      const uint8_t* p = px + (size_t(y) * canvas_w + x) * 4;
      return std::max({p[0], p[1], p[2]});
    };
    int x0 = canvas_w, y0 = canvas_h, x1 = -1, y1 = -1;
    for (int y = 0; y < canvas_h; ++y) {
      for (int x = 0; x < canvas_w; ++x) {
        if (ink(x, y) < 48) continue;
        x0 = std::min(x0, x);
        x1 = std::max(x1, x);
        y0 = std::min(y0, y);
        y1 = std::max(y1, y);
      }
    }
    if (x1 < 0) break;
    const int ink_w = x1 - x0 + 1, ink_h = y1 - y0 + 1;
    if ((ink_w > room_w || ink_h > room_h) && size > 6) continue;
    const int from_x = x0 - (w - ink_w) / 2, from_y = y0 - (h - ink_h) / 2;
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        const int sx = from_x + x, sy = from_y + y;
        if (sx >= 0 && sx < canvas_w && sy >= 0 && sy < canvas_h) cover[size_t(y) * w + x] = ink(sx, sy);
      }
    }
    break;
  }
  SelectObject(dc, old_bmp);
  DeleteObject(bmp);
  DeleteDC(dc);
  return cover;
}

// Mouse pictogram coverage (0..255): "@M" plain (look), "@L"/"@R" with that
// button filled, "@W" with the wheel filled.
std::vector<uint8_t> RenderMouse(wchar_t part, int w, int h) {
  std::vector<uint8_t> cover(size_t(w) * h, 0);
  const float s = float(std::min(w, h)), cx = w * 0.5f, cy = h * 0.5f;
  const float hw = 0.25f * s, hh = 0.38f * s, line = 0.075f * s, split = cy - 0.06f * s;
  auto inside = [&](float x, float y, float inset) {
    const float r = hw - inset, dx = std::abs(x - cx), dy = std::max(std::abs(y - cy) - (hh - hw), 0.f);
    return dx * dx + dy * dy <= r * r;
  };
  constexpr int kSamples = 4;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      int hit = 0;
      for (int sy = 0; sy < kSamples; ++sy) {
        for (int sx = 0; sx < kSamples; ++sx) {
          const float fx = x + (sx + 0.5f) / kSamples, fy = y + (sy + 0.5f) / kSamples;
          if (!inside(fx, fy, 0)) continue;
          bool on = !inside(fx, fy, line);
          on |= std::abs(fy - split) < line * 0.5f;
          on |= fy < split && std::abs(fx - cx) < line * 0.5f;
          on |= part == L'L' && fy < split && fx < cx;
          on |= part == L'R' && fy < split && fx > cx;
          on |= part == L'W' && std::abs(fx - cx) < line * 1.1f && fy > cy - hh * 0.75f &&
                fy < split - line;
          hit += on;
        }
      }
      cover[size_t(y) * w + x] = uint8_t(hit * 255 / (kSamples * kSamples));
    }
  }
  return cover;
}

// Two labels stacked in one icon box (movement keys above sprint key).
std::vector<uint8_t> RenderStack(const std::wstring& top, const std::wstring& bottom,
                                 int w, int h) {
  const int half = h / 2;
  const std::vector<uint8_t> a = RenderLabel(top.c_str(), w, half);
  const std::vector<uint8_t> b = RenderLabel(bottom.c_str(), w, h - half);
  std::vector<uint8_t> cover(size_t(w) * h, 0);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const uint8_t first = y < half ? a[size_t(y) * w + x] : 0;
      const uint8_t second = y >= half ? b[size_t(y - half) * w + x] : 0;
      cover[size_t(y) * w + x] = std::max(first, second);
    }
  }
  return cover;
}

// The four d-pad keys laid out as a cross.
std::vector<uint8_t> RenderDpad(const std::vector<std::wstring>& parts, int w, int h) {
  const int cell = std::max(8, int(std::min(w, h) * 0.4f));
  const int mid_x = (w - cell) / 2, mid_y = (h - cell) / 2;
  const int xs[4] = {mid_x, 0, mid_x, w - cell};
  const int ys[4] = {0, mid_y, h - cell, mid_y};
  std::vector<uint8_t> cover(size_t(w) * h, 0);
  for (int i = 0; i < 4; ++i) {
    const std::vector<uint8_t> part = RenderLabel(parts[i].c_str(), cell, cell);
    for (int y = 0; y < cell; ++y) {
      for (int x = 0; x < cell; ++x) {
        uint8_t& dst = cover[size_t(ys[i] + y) * w + xs[i] + x];
        dst = std::max(dst, part[size_t(y) * cell + x]);
      }
    }
  }
  return cover;
}

// Mouse pictogram beside the crouch key (the right stick glyph serves as both).
std::vector<uint8_t> RenderMouseKey(const std::wstring& label, int w, int h) {
  const int mouse_w = std::max(8, int(w * 0.55f));
  const std::vector<uint8_t> mouse = RenderMouse(L'M', mouse_w, h);
  const std::vector<uint8_t> key = RenderLabel(label.c_str(), w - mouse_w, h);
  std::vector<uint8_t> cover(size_t(w) * h, 0);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const uint8_t first = x < mouse_w ? mouse[size_t(y) * mouse_w + x] : 0;
      const uint8_t second =
          x >= mouse_w ? key[size_t(y) * (w - mouse_w) + (x - mouse_w)] : 0;
      cover[size_t(y) * w + x] = std::max(first, second);
    }
  }
  return cover;
}

// Dark key cap with a light rim and the label, written over the icon's box in an
// untiled RGBA8 image.
void DrawKeyCap(std::vector<uint8_t>& rgba, uint32_t width, const Icon& icon) {
  const int w = icon.x1 - icon.x0 + 1, h = icon.y1 - icon.y0 + 1;
  std::vector<uint8_t> text;
  if (std::strcmp(icon.binding, "@LS") == 0) {
    text = RenderStack(MovementLabel(), BoundLabel("keybind_lstick_press"), w, h);
  } else if (std::strcmp(icon.binding, "@RS") == 0) {
    text = RenderMouseKey(BoundLabel("keybind_rstick_press"), w, h);
  } else if (std::strcmp(icon.binding, "@DPAD") == 0) {
    text = RenderDpad(DpadParts(), w, h);
  } else {
    const std::wstring label = BoundLabel(icon.binding);
    text = label.size() == 2 && label[0] == L'@' ? RenderMouse(label[1], w, h)
                                                 : RenderLabel(label.c_str(), w, h);
  }
  const float r = std::min(w, h) * 0.28f;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const float px = x + 0.5f - w * 0.5f, py = y + 0.5f - h * 0.5f;
      const float qx = std::abs(px) - (w * 0.5f - 0.5f - r), qy = std::abs(py) - (h * 0.5f - 0.5f - r);
      const float d = std::hypot(std::max(qx, 0.f), std::max(qy, 0.f)) + std::min(std::max(qx, qy), 0.f) - r;
      const float shape = std::clamp(0.5f - d, 0.f, 1.f);
      const float rim = std::clamp(1.0f - std::abs(d + 1.0f), 0.f, 1.f);
      const float t = text[size_t(y) * w + x] / 255.f;
      float gray = 28 + (200 - 28) * rim;
      gray = gray + (255 - gray) * t;
      uint8_t* p = rgba.data() + (size_t(icon.y0) + y) * width * 4 + (size_t(icon.x0) + x) * 4;
      p[0] = p[1] = p[2] = uint8_t(std::lround(gray));
      p[3] = uint8_t(std::lround(shape * 235));
    }
  }
}

bool WriteTga(const std::filesystem::path& path, const std::vector<uint8_t>& rgba,
              uint32_t width, uint32_t height) {
  if (rgba.size() != size_t(width) * height * 4) return false;
  std::vector<uint8_t> file(18 + rgba.size(), 0);
  file[2] = 2;  // uncompressed true-color
  file[12] = uint8_t(width);
  file[13] = uint8_t(width >> 8);
  file[14] = uint8_t(height);
  file[15] = uint8_t(height >> 8);
  file[16] = 32;
  file[17] = 0x28;  // top-left origin, 8 alpha bits
  for (size_t i = 0; i < rgba.size(); i += 4) {
    file[18 + i + 0] = rgba[i + 2];
    file[18 + i + 1] = rgba[i + 1];
    file[18 + i + 2] = rgba[i + 0];
    file[18 + i + 3] = rgba[i + 3];
  }
  std::ofstream out(path, std::ios::binary);
  if (!out) return false;
  out.write(reinterpret_cast<const char*>(file.data()), std::streamsize(file.size()));
  return bool(out);
}

std::mutex g_mutex;
std::filesystem::path g_dir;
uint64_t g_signature = 0;
bool g_registered = false;
unsigned g_generation = 0;

void RedrawLocked(bool force) {
  if (g_dir.empty()) return;
  const uint64_t signature = Signature();
  if (!force && g_registered && signature == g_signature) return;
  std::error_code error;
  std::filesystem::create_directories(g_dir, error);
  if (error) {
    REXLOG_WARN("[bfbc2_pc_ui] cannot create prompt directory {}: {}", g_dir.string(), error.message());
    return;
  }
  std::vector<uint8_t> rgba(size_t(kAtlasWidth) * kAtlasHeight * 4, 0);
  for (const Icon& icon : kIcons) {
    DrawKeyCap(rgba, kAtlasWidth, icon);
  }
  char name[96];
  std::snprintf(name, sizeof(name), "pc_buttons_%016llX_%u.tga", (unsigned long long)signature,
                ++g_generation);
  const auto path = g_dir / name;
  if (!WriteTga(path, rgba, kAtlasWidth, kAtlasHeight)) {
    REXLOG_WARN("[bfbc2_pc_ui] cannot write {}", path.string());
    return;
  }
  native_x_renderer::ReplaceTexture(kAtlasHash, path, 1.0f);
  REXLOG_INFO("[bfbc2_pc_ui] PC button prompts -> {}", path.string());
  g_signature = signature;
  g_registered = true;
}

}  // namespace

void Install(std::filesystem::path cache_root) {
  std::lock_guard lock(g_mutex);
  std::error_code error;
  g_dir = std::filesystem::absolute(std::move(cache_root) / "pc_button_prompts", error);
  if (error) g_dir = std::move(cache_root) / "pc_button_prompts";
  g_registered = false;
  RedrawLocked(true);
}

void OnBindingsChanged() {
  std::lock_guard lock(g_mutex);
  RedrawLocked(false);
}

}  // namespace bfbc2::pc_ui

#else

namespace bfbc2::pc_ui {

void Install(std::filesystem::path) {}
void OnBindingsChanged() {}

}  // namespace bfbc2::pc_ui

#endif
