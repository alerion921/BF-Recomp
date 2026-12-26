#include "bfbc2_level_movie.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <thread>
#include <utility>

#include <imgui_internal.h>
#include <rex/logging.h>

#include "bfbc2_bink.h"
#include "bfbc2_fbrb.h"
#include "bfbc2_dbx.h"

namespace bfbc2::level_movie {
namespace {

using Clock = std::chrono::steady_clock;

std::vector<std::filesystem::path> g_folders;  // written before the thread starts
std::mutex g_mutex;
std::condition_variable g_wake;
std::string g_level;       // what is wanted
uint32_t g_run = 0;        // counted when it starts again
bool g_none = false;       // it has no movie
bool g_moved = false;      // a picture that the texture does not have
std::vector<uint8_t> g_picture;
int g_width = 0, g_height = 0;
Clock::time_point g_drawn{};
std::atomic<bool> g_started{false};

std::vector<uint8_t> Load(const std::string& level) {
  for (const auto& folder : g_folders) {
    const auto path = folder / "levels" / level / "loader-00.fbrb";
    std::error_code code;
    if (!std::filesystem::is_regular_file(path, code)) continue;
    FbrbArchive archive;
    std::vector<uint8_t> payload;
    std::string error;
    if (!ReadFbrbArchiveIndex(path, archive, error) || !ReadFbrbPayload(archive, size_t(64) << 20, payload, error)) {
      REXLOG_WARN("[LevelMovie] {} could not be read: {}", path.string(), error);
      continue;
    }
    for (const FbrbEntry& entry : archive.entries) {
      // The archives of an update name the disc's movie without having it.
      if (entry.payload_size < 1024 || size_t(entry.payload_offset) + entry.payload_size > payload.size()) continue;
      const uint8_t* data = payload.data() + entry.payload_offset;
      if (!std::memcmp(data, "BIK", 3)) return {data, data + entry.payload_size};
    }
  }
  return {};
}

// Read each map's authored damage scale off the UI thread. The two
// modifiers can differ even between maps in the same rotation.
struct Damage {
  int normal = -1, hardcore = -1;
};
Damage g_damage;
std::string g_damage_level;

Damage ReadDamage(const std::string& level) {
  if (level.empty() || level.starts_with("sp_")) return {};
  const auto wanted = "levels/" + level + ".dbx";
  for (const auto& folder : g_folders) {
    const auto path = folder / "levels" / level / "level-00.fbrb";
    FbrbArchive archive;
    std::string error;
    if (!ReadFbrbArchiveIndex(path, archive, error)) continue;
    for (const auto& entry : archive.entries) {
      if (!entry.payload_size || entry.path.size() != wanted.size()) continue;
      std::string key = entry.path;
      for (auto& c : key) {
        if (c == '\\') c = '/';
        else if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
      }
      if (key != wanted) continue;
      std::vector<uint8_t> payload;
      DbxDocument doc;
      if (!ReadFbrbPayload(archive, size_t(96) << 20, payload, error) ||
          size_t(entry.payload_offset) + entry.payload_size > payload.size() ||
          !ParseDbx(std::span<const uint8_t>(payload.data() + entry.payload_offset, entry.payload_size), doc, error))
        return {};
      Damage result;
      for (const auto& node : doc.nodes) {
        const auto* value = std::get_if<DbxNumericArrayValue>(&node.value);
        if (!value || value->count != 1 || value->bytes.size() != 4) continue;
        const auto* attr = doc.FindAttribute(node, "name");
        if (!attr) continue;
        const auto field = doc.String(attr->value_index);
        if (field != "FriendlyDamageModifier" && field != "HardcoreFriendlyDamageModifier") continue;
        uint32_t bits = 0;
        for (const auto byte : value->bytes) bits = (bits << 8) | byte;
        const float scale = std::bit_cast<float>(bits);
        if (std::isfinite(scale) && scale >= 0 && scale <= 10)
          (field == "FriendlyDamageModifier" ? result.normal : result.hardcore) = int(std::lround(scale * 100));
      }
      return result;
    }
  }
  return {};
}

void Work() {
  uint32_t run = 0;
  std::string loaded;
  std::vector<uint8_t> file;
  while (true) {
    std::string level;
    {
      std::unique_lock lock(g_mutex);
      g_wake.wait(lock, [&] { return g_run != run; });
      run = g_run;
      level = g_level;
    }
    if (level != loaded) {
      file = Load(level);
      const Damage damage = ReadDamage(level);
      std::lock_guard lock(g_mutex);
      g_damage = damage;
      g_damage_level = level;
      loaded = level;
    }
    BinkVideo video;
    if (file.empty() || !video.Open(file)) {
      if (!file.empty()) REXLOG_WARN("[LevelMovie] the movie of {} could not be opened", level);
      std::lock_guard lock(g_mutex);
      if (g_run == run) g_none = true;
      continue;
    }
    const auto frame = std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double>(1.0 / std::clamp(video.rate(), 5.0, 60.0)));
    auto next = Clock::now();
    std::vector<uint8_t> picture;
    bool any = false;
    while (video.Decode()) {
      picture.resize(size_t(video.width()) * size_t(video.height()) * 4);
      video.Rgba(picture.data());
      std::unique_lock lock(g_mutex);
      if (g_run != run) break;
      g_picture.swap(picture);
      g_width = video.width();
      g_height = video.height();
      g_moved = any = true;
      next = std::max(next + frame, Clock::now() - frame);
      g_wake.wait_until(lock, next, [&] { return g_run != run; });
      // Not drawn for a while: it waits.
      g_wake.wait(lock, [&] { return g_run != run || Clock::now() - g_drawn < std::chrono::milliseconds(500); });
      if (g_run != run) break;
    }
    if (!any) {
      std::lock_guard lock(g_mutex);
      if (g_run == run) g_none = true;
    }
  }
}

}  // namespace

void Install(std::vector<std::filesystem::path> folders) {
  if (g_started.exchange(true)) return;
  g_folders = std::move(folders);
  std::thread(Work).detach();
}

std::string FriendlyFire(const std::string& level, bool hardcore) {
  std::lock_guard lock(g_mutex);
  if (level != g_damage_level) return {};
  const int percent = hardcore ? g_damage.hardcore : g_damage.normal;
  if (percent < 0) return {};
  return percent ? std::to_string(percent) + "% (MAP)" : "OFF (MAP)";
}

State Draw(ImDrawList* list, ImVec2 size, const std::string& level) {
  static ImTextureData* texture = nullptr;
  static bool there = false;  // the texture has this run's picture
  static float fade = 0;
  if (level.empty() || !g_started) return State::kNone;
  {
    std::lock_guard lock(g_mutex);
    const auto now = Clock::now();
    if (level != g_level || now - g_drawn > std::chrono::seconds(3)) {
      g_level = level;
      ++g_run;
      g_none = g_moved = there = false;
      fade = 0;
    }
    g_drawn = now;
    if (g_none) return State::kNone;
    if (g_moved && (!texture || (texture->Width == g_width && texture->Height == g_height))) {
      g_moved = false;
      const bool first = !texture;
      if (first) {
        // Lives for the rest of the run, as ImGui and the renderer keep it in their lists.
        texture = IM_NEW(ImTextureData)();
        texture->Create(ImTextureFormat_RGBA32, g_width, g_height);
        texture->UseColors = true;
        ImGui::RegisterUserTexture(texture);
      }
      if (texture->Pixels) {
        std::memcpy(texture->Pixels, g_picture.data(), g_picture.size());
        if (!first) ImTextureDataQueueUpload(texture, 0, 0, g_width, g_height);
        there = true;
      }
    }
  }
  g_wake.notify_all();
  if (!texture || !there) return State::kComing;
  fade = std::min(1.0f, fade + ImGui::GetIO().DeltaTime * 3);
  const float scale = std::max(size.x / float(texture->Width), size.y / float(texture->Height));
  const ImVec2 half(float(texture->Width) * scale * 0.5f, float(texture->Height) * scale * 0.5f);
  list->AddImage(texture->GetTexRef(), ImVec2(size.x * 0.5f - half.x, size.y * 0.5f - half.y),
                 ImVec2(size.x * 0.5f + half.x, size.y * 0.5f + half.y), ImVec2(0, 0), ImVec2(1, 1),
                 IM_COL32(255, 255, 255, int(255 * fade)));
  return State::kShown;
}

}  // namespace bfbc2::level_movie
