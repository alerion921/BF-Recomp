#include "bfbc2_shader_archives.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_set>
#include <utility>

#include <rex/logging.h>

#include "bfbc2_fbrb.h"

namespace bfbc2 {
namespace {

std::mutex g_mutex;
std::vector<std::filesystem::path> g_roots;

// Levels share most of their shaders' files: each is given once.
uint64_t Hash(const uint8_t* data, size_t size) {
  uint64_t h = 0xCBF29CE484222325ull ^ size;
  const size_t step = std::max<size_t>(1, size / 4096);
  for (size_t i = 0; i < size; i += step) h = (h ^ data[i]) * 0x100000001B3ull;
  return h;
}

}  // namespace

void SetShaderArchiveRoots(std::vector<std::filesystem::path> roots) {
  std::lock_guard lock(g_mutex);
  g_roots = std::move(roots);
}

void ReadShaderArchives(const std::filesystem::path& game_data_root,
                        const std::function<void(const uint8_t* data, size_t size)>& add) {
  std::vector<std::filesystem::path> roots, files;
  {
    std::lock_guard lock(g_mutex);
    roots = g_roots;
  }
  if (roots.empty() && !game_data_root.empty()) roots.push_back(game_data_root / "dist" / "xenon");
  for (const auto& root : roots) {
    std::error_code error;
    for (std::filesystem::recursive_directory_iterator it(root, error), end; !error && it != end; it.increment(error)) {
      const std::string name = it->path().filename().string();
      if (name == "level-00.fbrb" || name == "startup-00.fbrb") files.push_back(it->path());
    }
  }
  std::atomic<size_t> next{0};
  std::mutex adding;
  std::unordered_set<uint64_t> given;
  const auto work = [&] {
    for (size_t i = next++; i < files.size(); i = next++) {
      FbrbArchive archive;
      std::vector<uint8_t> payload;
      std::string error;
      if (!ReadFbrbArchiveIndex(files[i], archive, error) || !ReadFbrbPayload(archive, size_t(512) << 20, payload, error)) {
        REXLOG_WARN("[ShaderArchives] {} could not be read: {}", files[i].string(), error);
        continue;
      }
      for (const FbrbEntry& entry : archive.entries) {
        if (!entry.active || entry.payload_size < 200 || !entry.path.ends_with(".res")) continue;
        std::string path = entry.path;
        for (char& c : path) c = c >= 'A' && c <= 'Z' ? char(c + 32) : c;
        if (path.find("shader") == std::string::npos) continue;
        if (uint64_t(entry.payload_offset) + entry.payload_size > payload.size()) continue;
        const uint8_t* data = payload.data() + entry.payload_offset;
        const uint64_t hash = Hash(data, entry.payload_size);
        std::lock_guard lock(adding);
        if (given.insert(hash).second) add(data, entry.payload_size);
      }
    }
  };
  std::vector<std::thread> threads;
  const unsigned count = std::clamp(std::thread::hardware_concurrency() / 2, 2u, 8u);
  for (unsigned i = 1; i < count; ++i) threads.emplace_back(work);
  work();
  for (std::thread& thread : threads) thread.join();
}

}  // namespace bfbc2
