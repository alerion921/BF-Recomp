#include "bfbc2_game_text.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <thread>
#include <unordered_map>
#include <utility>

#include <rex/logging.h>

#include "bfbc2_fbrb.h"

namespace bfbc2::game_text {
namespace {

std::unordered_map<uint32_t, std::string> g_texts;
std::atomic<bool> g_ready{false};

// The game's hash of a key.
uint32_t Hash(std::string_view key) {
  uint32_t h = 0xFFFFFFFF;
  for (const char c : key) h = uint32_t(uint8_t(c)) + 33 * h;
  return h;
}

// language_english_histogram.bin's characters above ASCII; from 160 on they are themselves.
// 189 ends a line.
void Append(std::string& out, uint8_t c) {
  if (c == 0xBD) {
    out += '\n';
    return;
  }
  constexpr uint16_t kHigh[8] = {'?', 0x2019, 0x2026, 0x2122, 0x2013, 0x201C, 0x201D, 0x2018};
  const uint32_t code = c < 0x80 ? c : c < 0x88 ? kHigh[c - 0x80] : c;
  if (code < 0x80) {
    out += char(code);
  } else if (code < 0x800) {
    out += char(0xC0 | code >> 6);
    out += char(0x80 | (code & 0x3F));
  } else {
    out += char(0xE0 | code >> 12);
    out += char(0x80 | (code >> 6 & 0x3F));
    out += char(0x80 | (code & 0x3F));
  }
}

uint32_t Le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }

// language_english_normal.bin: magic, size, then (from 8 on) the count, where the table (hash, offset) and the texts are.
size_t Read(const uint8_t* data, size_t size) {
  if (size < 0x24 || Le32(data) != 0x00039000) return 0;
  const uint64_t count = Le32(data + 8), table = 8 + uint64_t(Le32(data + 12)), texts = 8 + uint64_t(Le32(data + 16));
  if (count > 100000 || table + count * 8 > size || texts >= size) return 0;
  size_t read = 0;
  for (uint64_t i = 0; i < count; ++i) {
    const uint8_t* row = data + table + i * 8;
    const uint64_t at = texts + Le32(row + 4);
    if (at >= size) continue;
    const auto* end = static_cast<const uint8_t*>(std::memchr(data + at, 0, size_t(size - at)));
    if (!end) continue;
    std::string text;
    for (const uint8_t* c = data + at; c != end; ++c) Append(text, *c);
    g_texts[Le32(row)] = std::move(text);
    ++read;
  }
  return read;
}

// Who runs the online games now, and what they run on. Only whole names: the credits keep theirs.
void Rename() {
  constexpr std::pair<std::string_view, std::string_view> kNew[] = {
      {"EA ONLINE", "PS RESTORED"},           {"EA Online", "PS Restored"},
      {"XBOX LIVE", "PS RESTORED"},           {"Xbox LIVE", "PS Restored"},
      {"EA ACCOUNT", "PS RESTORED ACCOUNT"},  {"EA Account", "PS Restored account"},
      {"EA account", "PS Restored account"},  {"XBOX 360 CONSOLE", "PC"},
      {"XBOX 360 CONTROLLER", "KEYBOARD AND MOUSE"},  {"XBOX 360 MEMORY UNIT", "DRIVE"},
      {"XBOX 360 GUIDE", "MENU"}};
  for (auto& [key, text] : g_texts) {
    for (const auto& [from, to] : kNew) {
      for (size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) text.replace(at, from.size(), to);
    }
  }
}

void Load(const std::vector<std::filesystem::path>& archives) {
  size_t total = 0;
  for (const auto& path : archives) {
    FbrbArchive archive;
    std::vector<uint8_t> payload;
    std::string error;
    if (!ReadFbrbArchiveIndex(path, archive, error) || !ReadFbrbPayload(archive, size_t(256) << 20, payload, error)) {
      REXLOG_WARN("[GameText] {} could not be read: {}", path.string(), error);
      continue;
    }
    for (const FbrbEntry& entry : archive.entries) {
      if (!entry.active || !entry.path.ends_with("Localization/bin/language_english_normal.bin") ||
          uint64_t(entry.payload_offset) + entry.payload_size > payload.size()) {
        continue;
      }
      total += Read(payload.data() + entry.payload_offset, entry.payload_size);
      break;
    }
  }
  Rename();
  if (total) REXLOG_INFO("[GameText] {} of the game's texts are ready for the menus", g_texts.size());
  else REXLOG_WARN("[GameText] the game's texts were not found; the menus use their own");
  g_ready.store(total != 0, std::memory_order_release);
}

}  // namespace

void Install(std::vector<std::filesystem::path> archives) {
  static std::atomic<bool> started{false};
  if (!started.exchange(true)) std::thread([archives = std::move(archives)] { Load(archives); }).detach();
}

std::string Find(std::string_view key) {
  if (key.empty() || !g_ready.load(std::memory_order_acquire)) return {};
  const auto it = g_texts.find(Hash(key));
  return it == g_texts.end() ? std::string() : it->second;
}

std::string Text(std::string_view key) {
  std::string text = Find(key);
  if (!text.empty()) return text;
  const bool is_key = key.find('_') != std::string_view::npos && key.find(' ') == std::string_view::npos;
  return is_key ? std::string() : std::string(key);
}

}  // namespace bfbc2::game_text
