// Build-time only. Keep game-owned Xenos programs in the local cache.
#include "bfbc2_fbrb.h"
#include "bfbc2_shader_database.h"
#define XXH_INLINE_ALL
#include <xxhash.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

namespace {
namespace fs = std::filesystem;
using Words = std::vector<uint32_t>;
using Pair = std::pair<uint64_t, uint64_t>;
std::map<uint64_t, Words> shaders;
std::map<Pair, unsigned> coverage;

std::string Lower(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

uint64_t Intern(const bfbc2::ShaderDatabaseShader& source) {
  bfbc2::XenonShaderCode code;
  std::string error;
  if (!bfbc2::ParseXenonShaderCode(source.code, code, error) ||
      code.ucode.empty() || code.ucode.size() > 65535 || code.ucode.size() % 3) return 0;
  // ReXGlue hashes the bytes in guest memory before converting to host words.
  for (auto& x : code.ucode)
    x = (x >> 24) | ((x >> 8) & 0xff00) | ((x << 8) & 0xff0000) | (x << 24);
  auto hash = XXH3_64bits(code.ucode.data(), code.ucode.size() * 4);
  shaders.try_emplace(hash, std::move(code.ucode));
  return hash;
}

bool Index(const fs::path& path) {
  bfbc2::FbrbArchive archive;
  std::string error;
  if (!bfbc2::ReadFbrbArchiveIndex(path, archive, error)) return false;
  // An Onslaught archive can contain both MP and ONS shader databases.
  // Read the payload once and count each pair just once per package.
  std::vector<uint8_t> payload;
  std::set<Pair> unique;
  for (const auto& entry : archive.entries) {
    if (entry.active != bfbc2::kFbrbActiveEntry ||
        Lower(entry.resource_type) != "dx9shaderdatabase" ||
        !Lower(entry.path).ends_with("/shaders/single.res")) continue;
    if (payload.empty() && !bfbc2::ReadFbrbPayload(archive, 512u << 20, payload, error))
      return false;
    if (entry.payload_offset > payload.size() ||
        entry.payload_size > payload.size() - entry.payload_offset) continue;
    bfbc2::XenonShaderDatabase db;
    if (!bfbc2::ParseXenonShaderDatabase(
            std::span(payload).subspan(entry.payload_offset, entry.payload_size), db, error))
      continue;
    std::vector<uint64_t> vs, ps;
    for (const auto& shader : db.vertex_shaders) vs.push_back(Intern(shader));
    for (const auto& shader : db.pixel_shaders) ps.push_back(Intern(shader));
    for (const auto& program : db.programs) {
      Pair key{vs.at(program.vertex_shader), ps.at(program.pixel_shader)};
      if (key.first && key.second && unique.insert(key).second) ++coverage[key];
    }
  }
  return !unique.empty();
}

void Write(const fs::path& dir, uint64_t revision) {
  std::vector<Pair> pairs;
  for (const auto& [key, count] : coverage) pairs.push_back(key);
  std::stable_sort(pairs.begin(), pairs.end(), [](const Pair& a, const Pair& b) {
    return coverage.at(a) > coverage.at(b);
  });
  fs::create_directories(dir);
  auto tmp = dir / "bc2-pairs.tmp";
  std::ofstream file(tmp, std::ios::binary | std::ios::trunc);
  file.exceptions(std::ios::badbit | std::ios::failbit);
  auto put = [&](auto value) { file.write(reinterpret_cast<const char*>(&value), sizeof(value)); };
  put(revision);
  put(uint32_t(0x42435031)); // BCP1
  put(uint32_t(pairs.size()));
  for (auto [v, p] : pairs) {
    for (auto hash : {v, p}) {
      const auto& words = shaders.at(hash);
      put(hash);
      put(uint32_t(words.size()));
      file.write(reinterpret_cast<const char*>(words.data()), words.size() * 4);
    }
  }
  file.close();
  fs::rename(tmp, dir / "bc2-pairs.bin");
}
}  // namespace

int wmain(int argc, wchar_t** argv) try {
  if (argc != 4) return 1;
  std::set<fs::path> levels;
  for (fs::path dir : {fs::path(argv[1]) / "levels", fs::path(argv[2])}) {
    if (!fs::is_directory(dir)) continue;
    for (const auto& f : fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied)) {
      if (Lower(f.path().filename().string()) == "level-00.fbrb" &&
          !Lower(f.path().parent_path().filename().string()).ends_with("_common"))
        levels.insert(f.path());
    }
  }
  fs::path dir(argv[3]);
  uint64_t revision = 1;
  for (const auto& p : levels) {
    const auto& name = p.native();
    revision = XXH3_64bits_withSeed(name.data(), name.size() * sizeof(wchar_t), revision);
    revision ^= fs::file_size(p) ^ uint64_t(fs::last_write_time(p).time_since_epoch().count());
  }
  {
    std::ifstream prior(dir / "bc2-pairs.bin", std::ios::binary);
    uint64_t stamp{};
    if (prior.read(reinterpret_cast<char*>(&stamp), 8) && stamp == revision) {
      std::printf("BC2 DX12 shader index unchanged (%zu packages)\n", levels.size());
      return 0;
    }
  }
  size_t scanned = 0;
  for (const auto& p : levels) scanned += Index(p);
  if (!coverage.empty()) Write(dir, revision);
  std::printf("BC2 DX12 indexed %zu shader pairs in %zu/%zu packages\n",
              coverage.size(), scanned, levels.size());
  return 0;
} catch (const std::exception& e) {
  std::fprintf(stderr, "Optional BC2 DX12 index skipped: %s\n", e.what());
  return 0;
}
