#include "bfbc2_armory.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>

#include <rex/filesystem/file_system.h>
#include <rex/filesystem/mount.h>
#include <rex/logging.h>

#include "bfbc2_kits.h"
#include "bfbc2_map_packs.h"
#include "bfbc2_package_manifest.h"
#include "bfbc2_ui_bridge.h"

namespace bfbc2::armory {
namespace {

namespace fs = std::filesystem;

constexpr std::string_view kArmoryDevice = "\\Device\\Bfbc2Armory";
constexpr std::string_view kArmoryFile = "level-00.fbrb";
constexpr std::string_view kManifestFile = "package.mft";

// An FbRB archive with no entries: the map's own soldiers stay when no other set is chosen.
constexpr std::array<uint8_t, 56> kEmptyFbrb = {
    0x46, 0x62, 0x52, 0x42, 0x00, 0x00, 0x00, 0x1d, 0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0x63,
    0x60, 0x60, 0x60, 0x62, 0x80, 0x02, 0x46, 0x10, 0x01, 0x00, 0xa0, 0x1c, 0xe1, 0x15, 0x11, 0x00, 0x00, 0x00, 0x1f,
    0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x04, 0xff, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

std::mutex g_mutex;
fs::path g_cache, g_store;
std::string g_current = "maps";

std::string Lower(std::string text) {
  for (char& c : text) c = char(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

std::string Utf8(const fs::path& path) {
  const auto text = path.u8string();
  return {text.begin(), text.end()};
}

bool ReadAll(const fs::path& path, std::string& out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  out.assign(std::istreambuf_iterator<char>(in), {});
  return true;
}

bool WriteAll(const fs::path& path, const void* data, size_t size) {
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) return false;
  out.write(static_cast<const char*>(data), std::streamsize(size));
  out.close();
  return bool(out);
}

fs::path FindArmoryFile(std::string_view id) {
  if (id == "maps") return {};
  const std::string name = std::string(id) + "-00.fbrb";
  for (const map_packs::Pack& pack : map_packs::Installed(g_store)) {
    for (const fs::path& at : {pack.folder / "dist" / "xenon" / "armory" / name, pack.folder / "armory" / name}) {
      std::error_code ec;
      if (fs::is_regular_file(at, ec)) return at;
    }
  }
  return {};
}

bool WriteSelected(const std::string& id) {
  fs::path file = FindArmoryFile(id);
  std::string bytes;
  if (!file.empty() && ReadAll(file, bytes)) {
    if (!WriteAll(g_cache / kArmoryFile, bytes.data(), bytes.size())) {
      REXLOG_ERROR("[Armory] cannot write '{}'", Utf8(g_cache / kArmoryFile));
      return false;
    }
    REXLOG_INFO("[Armory] '{}' from '{}'", id, Utf8(file));
    return true;
  }
  if (id != "maps" && id != "bc2") {
    REXLOG_WARN("[Armory] '{}' has no armory file in the installed map packs; the map's own kits are kept", id);
  }
  if (!WriteAll(g_cache / kArmoryFile, kEmptyFbrb.data(), kEmptyFbrb.size())) {
    REXLOG_ERROR("[Armory] cannot write '{}'", Utf8(g_cache / kArmoryFile));
    return false;
  }
  return true;
}

std::string WithArmory(const std::string& manifest) {
  std::string out, line;
  size_t at = 0;
  while (at <= manifest.size()) {
    const size_t end = manifest.find('\n', at);
    line.assign(manifest, at, end == std::string::npos ? std::string::npos : end - at);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    out += line;
    out += "\r\n";
    const std::string low = Lower(line);
    if (low.starts_with("bundlesource game:levels/") && low.ends_with("/level-00.fbrb")) {
      out += "BundleTarget game:armory/level-00.fbrb\r\n";
    }
    if (end == std::string::npos) break;
    at = end + 1;
  }
  return out;
}

}  // namespace

void Install(rex::filesystem::IFileSystem& files, const fs::path& cache, const fs::path& maps_store,
             const EffectivePackageView& packages) {
  std::lock_guard lock(g_mutex);
  g_cache = cache / "bfbc2_armory";
  g_store = maps_store;
  std::error_code ec;
  fs::create_directories(g_cache, ec);
  WriteSelected(g_current);
  map_packs::ShowBaseContent(g_current != "maps");

  rex::filesystem::MountEntry entry;
  entry.path = kArmoryDevice;
  entry.source = g_cache;
  entry.type = rex::filesystem::ProviderType::kHostDirectory;
  if (auto result = files.Mount(entry); !result) {
    REXLOG_ERROR("[Armory] cannot mount '{}': {}", Utf8(g_cache), result.error().GetDescription());
    return;
  }
  const auto link = [&](const std::string& from, const std::string& file) {
    if (auto result = files.Link(from, std::string(kArmoryDevice) + "\\" + file); !result) {
      REXLOG_WARN("[Armory] cannot link '{}': {}", from, result.error().GetDescription());
    }
  };
  link("game:\\dist\\xenon\\armory\\" + std::string(kArmoryFile), std::string(kArmoryFile));

  std::string manifest;
  if (packages.manifest_path.empty() || !ReadAll(packages.manifest_path, manifest)) {
    REXLOG_WARN("[Armory] cannot read the package manifest '{}'; only the map packs get the armory",
                Utf8(packages.manifest_path));
    return;
  }
  const std::string made = WithArmory(manifest);
  if (!WriteAll(g_cache / kManifestFile, made.data(), made.size())) {
    REXLOG_ERROR("[Armory] cannot write '{}'", Utf8(g_cache / kManifestFile));
    return;
  }
  // Only the active package's own drive: a package.mft on another DLC drive makes Default.xex pick that drive.
  const std::string manifest_drive = packages.manifest_dlc ? "DLC00000002" : "GAME";
  link(manifest_drive + ":\\package.mft", std::string(kManifestFile));
  REXLOG_INFO("[Armory] the game reads '{}' with the armory bundle first in every level", Utf8(g_cache / kManifestFile));
}

void Select(std::string_view id) {
  std::lock_guard lock(g_mutex);
  std::string next(id.empty() ? "maps" : std::string(id));
  if (next != "maps" && next != "bc2" && next != "bc1" && next != "bf1943" && next != "all") next = "maps";
  g_current = next;
  GetUiBridge().kit_set.store(kits::SetNumber(g_current), std::memory_order_relaxed);
  map_packs::ShowBaseContent(g_current != "maps");
  if (g_cache.empty()) return;
  WriteSelected(g_current);
}

std::string Current() {
  std::lock_guard lock(g_mutex);
  return g_current;
}

}  // namespace bfbc2::armory
