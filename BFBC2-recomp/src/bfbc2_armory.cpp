#include "bfbc2_armory.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <rex/filesystem/file_system.h>
#include <rex/filesystem/mount.h>
#include <rex/logging.h>

#include "bfbc2_dbx.h"
#include "bfbc2_fbrb.h"
#include "bfbc2_gzip.h"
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
constexpr size_t kNoSlot = (std::numeric_limits<size_t>::max)();

// An FbRB archive with no entries: the map's own soldiers stay when no other set is chosen.
constexpr std::array<uint8_t, 56> kEmptyFbrb = {
    0x46, 0x62, 0x52, 0x42, 0x00, 0x00, 0x00, 0x1d, 0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0x63,
    0x60, 0x60, 0x60, 0x62, 0x80, 0x02, 0x46, 0x10, 0x01, 0x00, 0xa0, 0x1c, 0xe1, 0x15, 0x11, 0x00, 0x00, 0x00, 0x1f,
    0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x04, 0xff, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

std::mutex g_mutex;
fs::path g_cache, g_store, g_game_root;
EffectivePackageView g_packages;
std::string g_current = "maps";
std::string g_level;

std::string Lower(std::string text) {
  for (char& c : text) c = char(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

std::string LowerText(std::string_view text) {
  std::string out(text.size(), '\0');
  for (size_t i = 0; i < text.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    out[i] = static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
  }
  return out;
}

std::string Utf8(const fs::path& path) {
  const auto text = path.u8string();
  return {text.begin(), text.end()};
}

bool RegularFile(const fs::path& path) {
  std::error_code ec;
  return !path.empty() && fs::is_regular_file(path, ec);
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

bool WriteEmpty() {
  if (!WriteAll(g_cache / kArmoryFile, kEmptyFbrb.data(), kEmptyFbrb.size())) {
    REXLOG_ERROR("[Armory] cannot write '{}'", Utf8(g_cache / kArmoryFile));
    return false;
  }
  return true;
}

bool WriteSelectedRaw(const std::string& id) {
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
  return WriteEmpty();
}

bool WriteOverlayCopy(const fs::path& overlay) {
  std::error_code ec;
  fs::copy_file(overlay, g_cache / kArmoryFile, fs::copy_options::overwrite_existing, ec);
  if (ec) {
    REXLOG_ERROR("[Armory] cannot copy '{}' to '{}' ({})", Utf8(overlay), Utf8(g_cache / kArmoryFile), ec.message());
    return false;
  }
  return true;
}

std::string WithArmory(const std::string& manifest) {
  std::vector<std::string> lines;
  size_t at = 0;
  while (at <= manifest.size()) {
    const size_t end = manifest.find('\n', at);
    std::string line = manifest.substr(at, end == std::string::npos ? std::string::npos : end - at);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    lines.push_back(std::move(line));
    if (end == std::string::npos) break;
    at = end + 1;
  }
  std::string out;
  for (size_t i = 0; i < lines.size(); ++i) {
    const std::string& line = lines[i];
    out += line;
    out += "\r\n";
    const std::string low = Lower(line);
    if (low.starts_with("bundlesource game:levels/") && low.ends_with("/level-00.fbrb")) {
      const bool already = i + 1 < lines.size() && Lower(lines[i + 1]) == "bundletarget game:armory/level-00.fbrb";
      if (!already) out += "BundleTarget game:armory/level-00.fbrb\r\n";
    }
  }
  return out;
}

// ---- The overlay builder

std::string EntryStem(std::string text) {
  text = LowerText(text);
  if (text.ends_with(".dbx") || text.ends_with(".res")) text.resize(text.size() - 4);
  return text;
}

bool IsGuid(std::string_view text) {
  if (text.size() != 36) return false;
  for (size_t i = 0; i < text.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (c != '-') return false;
    } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
      return false;
    }
  }
  return true;
}

bool IsPlainResource(std::string_view type) {
  return type == "Wave" || type == "Dx9ShaderDatabase" || type == "MeshData" || type == "GrannyAnimation" ||
         type == "BinkMemory" || type == "TerrainHeightfield" || type == "XenonTexture";
}

uint32_t ReadBe32(const uint8_t* data) {
  return (uint32_t(data[0]) << 24) | (uint32_t(data[1]) << 16) | (uint32_t(data[2]) << 8) | uint32_t(data[3]);
}

std::string_view TrimView(std::string_view text) {
  const auto space = [](unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f'; };
  while (!text.empty() && space(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
  while (!text.empty() && space(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
  return text;
}

bool MeshOwner(std::string_view stem, std::string& owner) {
  for (size_t i = 1; i < stem.size(); ++i) {
    const std::string_view suffix = stem.substr(i);
    bool match = false;
    if (suffix.starts_with("_lod")) {
      size_t at = 4, digits = 0;
      while (at < suffix.size() && suffix[at] >= '0' && suffix[at] <= '9') {
        ++at;
        ++digits;
      }
      match = digits != 0 && at < suffix.size() && suffix[at] == '_' && at + 1 < suffix.size();
    } else if (suffix == "_occludermesh" || suffix == "_irradiance" || suffix.starts_with("_instancing")) {
      match = true;
    }
    if (match) {
      owner.assign(stem.substr(0, i));
      return true;
    }
  }
  return false;
}

bool TerrainOwner(std::string_view stem, std::string& owner) {
  constexpr std::string_view prefix = "terrains/";
  if (!stem.starts_with(prefix)) return false;
  const size_t slash = stem.find('/', prefix.size());
  if (slash == std::string_view::npos || slash == prefix.size()) return false;
  const std::string_view rest = stem.substr(slash + 1);
  for (size_t length = 1; length < rest.size(); ++length) {
    const char c = rest[length - 1];
    if (c == '/' || c == '.') return false;
    const std::string_view remainder = rest.substr(length);
    if ((!remainder.empty() && remainder.front() == '.') || remainder == "-materialmap") {
      owner.assign(prefix);
      owner.append(stem.substr(prefix.size(), slash - prefix.size()));
      owner.push_back('/');
      owner.append(rest.substr(0, length));
      return true;
    }
  }
  return false;
}

bool PathFirst(uint8_t c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
}

bool PathRest(uint8_t c) { return PathFirst(c) || c == ' ' || c == '&' || c == '-' || c == '.' || c == '/'; }

void PutU32(std::vector<uint8_t>& out, uint32_t value) {
  out.push_back(static_cast<uint8_t>(value >> 24));
  out.push_back(static_cast<uint8_t>(value >> 16));
  out.push_back(static_cast<uint8_t>(value >> 8));
  out.push_back(static_cast<uint8_t>(value));
}

void AddUniquePath(std::vector<fs::path>& out, const fs::path& path) {
  if (!RegularFile(path)) return;
  const std::string key = LowerText(Utf8(path.lexically_normal()));
  for (const fs::path& other : out) {
    if (LowerText(Utf8(other.lexically_normal())) == key) return;
  }
  out.push_back(path);
}

fs::path PackageFile(const EffectivePackageView& packages, std::string_view logical, const fs::path& fallback) {
  if (const EffectivePackageSource* source = packages.Find(logical)) {
    if (RegularFile(source->host_path)) return source->host_path;
  }
  return RegularFile(fallback) ? fallback : fs::path{};
}

std::vector<fs::path> TargetBundles(const std::string& level, const EffectivePackageView& packages, const fs::path& game_root) {
  std::vector<fs::path> out;
  const std::string low_level = LowerText(level);
  for (const map_packs::Pack& pack : map_packs::Installed(g_store)) {
    for (const map_packs::Map& map : pack.maps) {
      if (LowerText(map.id) == low_level) {
        AddUniquePath(out, map.folder / "level-00.fbrb");
        return out;
      }
    }
  }
  const std::string logical = "levels/" + low_level + "/level-00.fbrb";
  const EffectivePackageSource* source = packages.Find(logical);
  if (source && source->materialized_overlay) {
    AddUniquePath(out, source->host_path);
    if (!out.empty()) return out;
  }
  if (!packages.manifest_path.empty()) {
    AddUniquePath(out, packages.manifest_path.parent_path() / "levels" / low_level / "level-00.fbrb");
  }
  if (source) AddUniquePath(out, source->host_path);
  AddUniquePath(out, game_root / "dist" / "xenon" / "levels" / low_level / "level-00.fbrb");
  AddUniquePath(out, game_root / "levels" / low_level / "level-00.fbrb");
  return out;
}

struct NamedBundle {
  std::string id;
  fs::path path;
};

std::vector<NamedBundle> DonorBundles(const std::string& id, const std::string& level) {
  std::vector<NamedBundle> found;
  const std::string target_key = LowerText(level);
  for (const map_packs::Pack& pack : map_packs::Installed(g_store)) {
    for (const map_packs::Map& map : pack.maps) {
      const std::string low = LowerText(map.id);
      const bool bc1 = low.starts_with("bfbc1_");
      const bool bf1943 = low.starts_with("bf1943_");
      if (!((id == "bc1" || id == "all") && bc1) && !((id == "bf1943" || id == "all") && bf1943)) continue;
      if (low == target_key) continue;
      found.push_back({low, map.folder / "level-00.fbrb"});
    }
  }
  std::sort(found.begin(), found.end(), [](const NamedBundle& a, const NamedBundle& b) { return a.id < b.id; });
  std::vector<NamedBundle> out;
  for (const NamedBundle& entry : found) {
    const std::string key = LowerText(Utf8(entry.path.lexically_normal()));
    const bool duplicate = std::any_of(out.begin(), out.end(), [&](const NamedBundle& other) {
      return LowerText(Utf8(other.path.lexically_normal())) == key;
    });
    if (!duplicate && RegularFile(entry.path)) out.push_back(entry);
  }
  return out;
}

std::vector<NamedBundle> BaseDonorBundles(const fs::path& game_root, const EffectivePackageView& packages) {
  std::vector<NamedBundle> out;
  const fs::path usual = game_root / "dist" / "xenon" / "levels" / "mp_006sdm" / "level-00.fbrb";
  if (RegularFile(usual)) return {{"mp_006sdm", usual}};
  for (const EffectivePackageSource& source : packages.sources) {
    const std::string low = LowerText(source.logical_path);
    if (!low.starts_with("levels/mp_") || !low.ends_with("/level-00.fbrb")) continue;
    const std::string id = low.substr(7, low.size() - 7 - std::string_view("/level-00.fbrb").size());
    if (RegularFile(source.host_path)) return {{id, source.host_path}};
  }
  std::error_code ec;
  const fs::path levels = game_root / "dist" / "xenon" / "levels";
  for (fs::directory_iterator it(levels, ec), end; !ec && it != end; it.increment(ec)) {
    const std::string name = LowerText(Utf8(it->path().filename()));
    if (name == "mp_common" || name == "mp2_common") continue;
    const fs::path path = it->path() / "level-00.fbrb";
    if (RegularFile(path)) return {{name, path}};
  }
  return out;
}

enum class Role : uint8_t { kTarget, kArmory, kDonor, kBaseDonor, kDlc, kDisc };

struct ArchiveSlot {
  fs::path path;
  Role role = Role::kTarget;
  std::string alias_prefix;
  FbrbArchive index;
  std::vector<uint8_t> payload;
  bool have_index = false;
  bool have_payload = false;
  uint64_t last_used = 0;

  bool LoadIndex(std::string& error) {
    if (have_index) return true;
    if (!ReadFbrbArchiveIndex(path, index, error)) return false;
    have_index = true;
    return true;
  }
  bool LoadPayload(std::string& error) {
    if (have_payload) return true;
    if (!LoadIndex(error)) return false;
    if (!ReadFbrbPayload(index, index.uncompressed_payload_size, payload, error)) return false;
    have_payload = true;
    return true;
  }
  void ReleasePayload() {
    payload.clear();
    payload.shrink_to_fit();
    have_payload = false;
  }
};

struct Tracked {
  size_t slot = kNoSlot;
  size_t entry = kNoSlot;
  bool active = false;
};

struct Picked {
  size_t slot = kNoSlot;
  size_t entry = kNoSlot;
  bool active = false;
  bool overlay = false;
};

struct AliasRef {
  size_t slot = kNoSlot;
  size_t entry = kNoSlot;
  std::string rel_original;
};

struct OverlayChoice {
  size_t slot = kNoSlot;
  size_t entry = kNoSlot;
  std::string path;
};

bool WriteOverlayArchive(const fs::path& file, const std::vector<uint8_t>& strings,
                         const std::vector<uint8_t>& payload,
                         const std::vector<std::array<uint32_t, 6>>& rows, std::string& error) {
  std::vector<uint8_t> metadata;
  metadata.reserve(8 + strings.size() + 4 + rows.size() * 24 + 5);
  PutU32(metadata, kFbrbVersion);
  PutU32(metadata, static_cast<uint32_t>(strings.size()));
  metadata.insert(metadata.end(), strings.begin(), strings.end());
  PutU32(metadata, static_cast<uint32_t>(rows.size()));
  for (const auto& row : rows) {
    for (uint32_t value : row) PutU32(metadata, value);
  }
  metadata.push_back(1);
  PutU32(metadata, static_cast<uint32_t>(payload.size()));
  std::vector<uint8_t> compressed, compressed_payload;
  std::string gzip_error;
  if (!CompressGzip(metadata, compressed, gzip_error)) {
    error = "cannot compress its bundle: " + gzip_error;
    return false;
  }
  if (!CompressGzipFast(payload, compressed_payload, gzip_error)) {
    error = "cannot compress its bundle payload: " + gzip_error;
    return false;
  }
  std::error_code ec;
  fs::create_directories(file.parent_path(), ec);
  if (ec) {
    error = "cannot create '" + Utf8(file.parent_path()) + "'";
    return false;
  }
  const fs::path temporary = file.string() + ".tmp";
  std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
  if (!out) {
    error = "cannot write '" + Utf8(temporary) + "'";
    return false;
  }
  const std::array<uint8_t, 4> magic = {'F', 'b', 'R', 'B'};
  out.write(reinterpret_cast<const char*>(magic.data()), magic.size());
  std::array<uint8_t, 4> size_bytes = {static_cast<uint8_t>(compressed.size() >> 24), static_cast<uint8_t>(compressed.size() >> 16),
                                        static_cast<uint8_t>(compressed.size() >> 8), static_cast<uint8_t>(compressed.size())};
  out.write(reinterpret_cast<const char*>(size_bytes.data()), size_bytes.size());
  out.write(reinterpret_cast<const char*>(compressed.data()), static_cast<std::streamsize>(compressed.size()));
  out.write(reinterpret_cast<const char*>(compressed_payload.data()), static_cast<std::streamsize>(compressed_payload.size()));
  out.close();
  if (!out) {
    fs::remove(temporary, ec);
    error = "cannot write the payload of '" + Utf8(file) + "'";
    return false;
  }
  fs::rename(temporary, file, ec);
  if (ec) {
    std::error_code ignored;
    fs::remove(temporary, ignored);
    error = "cannot save '" + Utf8(file) + "' (" + ec.message() + ")";
    return false;
  }
  return true;
}

bool BuildOverlay(const std::string& id, const std::string& level, const fs::path& armory_file, fs::path& result,
                  std::string& error) {
  result.clear();
  error.clear();
  const std::string level_lower = LowerText(level);

  std::deque<ArchiveSlot> slots;
  const auto add_slot = [&](const fs::path& path, Role role, const std::string& alias_prefix) -> size_t {
    ArchiveSlot slot;
    slot.path = path;
    slot.role = role;
    slot.alias_prefix = alias_prefix;
    slots.push_back(std::move(slot));
    return slots.size() - 1;
  };

  std::vector<size_t> target_slots, donor_slots, base_donor_slots;
  size_t armory_slot = kNoSlot, dlc_slot = kNoSlot, disc_slot = kNoSlot;
  const std::string target_prefix = "levels/" + level_lower + "/";
  for (const fs::path& path : TargetBundles(level, g_packages, g_game_root)) {
    target_slots.push_back(add_slot(path, Role::kTarget, target_prefix));
  }
  armory_slot = add_slot(armory_file, Role::kArmory, {});
  for (const NamedBundle& bundle : DonorBundles(id, level)) {
    donor_slots.push_back(add_slot(bundle.path, Role::kDonor, "levels/" + bundle.id + "/"));
  }
  for (const NamedBundle& bundle : BaseDonorBundles(g_game_root, g_packages)) {
    base_donor_slots.push_back(add_slot(bundle.path, Role::kBaseDonor, "levels/" + bundle.id + "/"));
  }
  const fs::path disc = PackageFile(g_packages, "levels/mp_common/level-00.fbrb",
                                    g_game_root / "dist" / "xenon" / "levels" / "mp_common" / "level-00.fbrb");
  const fs::path dlc = PackageFile(g_packages, "levels/mp2_common/level-00.fbrb",
                                   g_packages.manifest_dlc && !g_packages.manifest_path.empty()
                                       ? g_packages.manifest_path.parent_path() / "levels" / "mp2_common" / "level-00.fbrb"
                                       : fs::path{});
  if (!disc.empty()) disc_slot = add_slot(disc, Role::kDisc, {});
  if (!dlc.empty()) dlc_slot = add_slot(dlc, Role::kDlc, {});

  uint64_t fingerprint = 14695981039346656037ULL;
  const auto mix = [&fingerprint](uint64_t value) {
    fingerprint ^= value;
    fingerprint *= 1099511628211ULL;
  };
  const auto mix_text = [&mix](std::string_view text) {
    mix(text.size());
    for (const unsigned char c : text) mix(c);
  };
  // Change when the overlay logic changes so old overlays are not reused.
  mix(9);
  mix_text(id);
  mix_text(level_lower);
  for (const ArchiveSlot& slot : slots) {
    std::error_code ec;
    const uintmax_t size = fs::file_size(slot.path, ec);
    if (ec) {
      error = "cannot inspect '" + Utf8(slot.path) + "'";
      return false;
    }
    const auto time = fs::last_write_time(slot.path, ec);
    if (ec) {
      error = "cannot inspect the time of '" + Utf8(slot.path) + "'";
      return false;
    }
    mix(size);
    mix(static_cast<uint64_t>(time.time_since_epoch().count()));
    mix_text(LowerText(Utf8(slot.path.lexically_normal())));
  }
  char name[160];
  std::snprintf(name, sizeof(name), "armory-%s-%s-%016llx.fbrb", id.c_str(), level_lower.c_str(),
                static_cast<unsigned long long>(fingerprint));
  const fs::path folder = g_cache / "overlays";
  const fs::path cached = folder / name;
  std::error_code ec;
  if (fs::is_regular_file(cached, ec) && fs::file_size(cached, ec) > 12) {
    result = cached;
    return true;
  }
  REXLOG_INFO("[Armory] '{}' for '{}': preparing its bundle", id, level);
  if (!slots[armory_slot].LoadIndex(error)) return false;
  for (size_t index : target_slots) {
    if (!slots[index].LoadIndex(error)) return false;
  }
  if (dlc_slot != kNoSlot && !slots[dlc_slot].LoadIndex(error)) {
    REXLOG_WARN("[Armory] cannot read the Update 3 common bundle '{}': {}", Utf8(slots[dlc_slot].path), error);
    dlc_slot = kNoSlot;
    error.clear();
  }
  if (disc_slot != kNoSlot && !slots[disc_slot].LoadIndex(error)) {
    REXLOG_WARN("[Armory] cannot read the disc common bundle '{}': {}", Utf8(slots[disc_slot].path), error);
    disc_slot = kNoSlot;
    error.clear();
  }
  for (auto it = donor_slots.begin(); it != donor_slots.end();) {
    if (!slots[*it].LoadIndex(error)) {
      REXLOG_WARN("[Armory] cannot read donor map '{}': {}", Utf8(slots[*it].path), error);
      error.clear();
      it = donor_slots.erase(it);
    } else {
      ++it;
    }
  }
  for (auto it = base_donor_slots.begin(); it != base_donor_slots.end();) {
    if (!slots[*it].LoadIndex(error)) {
      error.clear();
      it = base_donor_slots.erase(it);
    } else {
      ++it;
    }
  }

  std::unordered_map<std::string, Tracked> target_rows, armory_rows, donor_rows, dlc_rows, disc_rows;
  std::unordered_map<std::string, std::vector<std::string>> stems;
  std::unordered_map<std::string, std::unordered_set<std::string>> alias_rel_sets;
  std::unordered_map<std::string, AliasRef> donor_alias_by_rel, base_alias_by_rel;

  const auto add_active_paths = [&](size_t index, bool with_stems) {
    ArchiveSlot& slot = slots[index];
    for (size_t i = 0; i < slot.index.entries.size(); ++i) {
      const FbrbEntry& entry = slot.index.entries[i];
      if (!entry.active) continue;
      const std::string low = LowerText(entry.path);
      if (with_stems) stems[EntryStem(low)].push_back(low);
    }
  };
  const auto add_normal_rows = [&](size_t index, std::unordered_map<std::string, Tracked>& rows, bool all_rows) {
    const ArchiveSlot& slot = slots[index];
    for (size_t i = 0; i < slot.index.entries.size(); ++i) {
      const FbrbEntry& entry = slot.index.entries[i];
      if (!all_rows && !entry.active) continue;
      rows.emplace(LowerText(entry.path), Tracked{index, i, entry.active != 0});
    }
  };
  for (size_t index : target_slots) {
    add_normal_rows(index, target_rows, true);
    add_active_paths(index, true);
  }
  add_normal_rows(armory_slot, armory_rows, false);
  add_active_paths(armory_slot, true);
  for (size_t index : donor_slots) {
    add_normal_rows(index, donor_rows, false);
    add_active_paths(index, true);
  }
  if (dlc_slot != kNoSlot) {
    add_normal_rows(dlc_slot, dlc_rows, true);
    add_active_paths(dlc_slot, true);
  }
  if (disc_slot != kNoSlot) {
    add_normal_rows(disc_slot, disc_rows, false);
    add_active_paths(disc_slot, true);
  }
  const auto add_aliases = [&](size_t index, std::unordered_map<std::string, AliasRef>* lookup) {
    const ArchiveSlot& slot = slots[index];
    if (slot.alias_prefix.empty()) return;
    for (size_t i = 0; i < slot.index.entries.size(); ++i) {
      const FbrbEntry& entry = slot.index.entries[i];
      if (!entry.active) continue;
      const std::string low = LowerText(entry.path);
      if (!low.starts_with(slot.alias_prefix)) continue;
      const std::string rel_low = low.substr(slot.alias_prefix.size());
      if (rel_low.empty()) continue;
      alias_rel_sets[EntryStem(rel_low)].insert(rel_low);
      if (lookup) {
        std::string rel_original = entry.path.substr(slot.alias_prefix.size());
        lookup->emplace(rel_low, AliasRef{index, i, std::move(rel_original)});
      }
    }
  };
  add_aliases(armory_slot, nullptr);
  for (size_t index : target_slots) add_aliases(index, nullptr);
  for (size_t index : donor_slots) add_aliases(index, &donor_alias_by_rel);
  for (size_t index : base_donor_slots) add_aliases(index, &base_alias_by_rel);

  std::unordered_map<std::string, std::unordered_set<std::string>> parts;
  const auto add_parts = [&parts](const std::string& stem) {
    std::string owner;
    if (MeshOwner(stem, owner)) parts[owner].insert(stem);
    if (TerrainOwner(stem, owner)) parts[owner].insert(stem);
  };
  for (const auto& [stem, names] : stems) {
    (void)names;
    add_parts(stem);
  }
  for (const auto& [stem, names] : alias_rel_sets) {
    (void)names;
    add_parts(stem);
  }

  struct PendingEntry {
    size_t entry = kNoSlot;
    std::string stem_context;
    std::string out_key;
    std::string out_path;
  };
  std::unordered_map<std::string, AliasRef> overlay;
  std::unordered_map<std::string, std::vector<uint8_t>> overlay_data;
  std::vector<std::vector<PendingEntry>> pending(slots.size());
  std::deque<std::string> todo;
  for (const FbrbEntry& entry : slots[armory_slot].index.entries) {
    if (entry.active) todo.push_back(EntryStem(LowerText(entry.path)));
  }
  std::unordered_set<std::string> seen_stems, seen_alias, processed;

  const auto pick_tracked = [](const Tracked& t, bool needs_overlay) {
    return Picked{t.slot, t.entry, t.active, needs_overlay};
  };
  const auto choose_path = [&](const std::string& name_low) -> Picked {
    const bool team = name_low.starts_with("objects/teams/");
    if (team) {
      if (const auto a = armory_rows.find(name_low); a != armory_rows.end()) return pick_tracked(a->second, true);
    }
    const auto target = target_rows.find(name_low);
    if (target != target_rows.end()) {
      if (target->second.active) return pick_tracked(target->second, false);
      if (const auto a = armory_rows.find(name_low); a != armory_rows.end()) return pick_tracked(a->second, true);
      if (const auto donor = donor_rows.find(name_low); donor != donor_rows.end()) return pick_tracked(donor->second, true);
      if (const auto d = dlc_rows.find(name_low); d != dlc_rows.end() && d->second.active) return pick_tracked(d->second, true);
      if (const auto d = disc_rows.find(name_low); d != disc_rows.end()) return pick_tracked(d->second, true);
      return {};
    }
    if (const auto a = armory_rows.find(name_low); a != armory_rows.end()) return pick_tracked(a->second, true);
    if (const auto donor = donor_rows.find(name_low); donor != donor_rows.end()) return pick_tracked(donor->second, true);
    if (const auto d = dlc_rows.find(name_low); d != dlc_rows.end()) {
      if (d->second.active) return pick_tracked(d->second, false);
      if (const auto base = disc_rows.find(name_low); base != disc_rows.end()) return pick_tracked(base->second, true);
      return {};
    }
    if (const auto d = disc_rows.find(name_low); d != disc_rows.end()) return pick_tracked(d->second, false);
    return {};
  };

  std::string build_error;
  size_t cached_payload = 0;
  uint64_t cache_clock = 0;
  // Big enough for the armory plus the largest bundles it pulls entries from, so a
  // build does not keep evicting and re-inflating the same multi-hundred MB archive.
  constexpr size_t kPayloadBudget = 640ull * 1024 * 1024;
  const auto release_slot_payload = [&](size_t index) {
    ArchiveSlot& slot = slots[index];
    if (!slot.have_payload) return;
    cached_payload -= slot.payload.size();
    slot.ReleasePayload();
  };
  const auto ensure_payload = [&](size_t index, std::string& err) -> bool {
    ArchiveSlot& slot = slots[index];
    if (slot.have_payload) {
      slot.last_used = ++cache_clock;
      return true;
    }
    if (!slot.LoadIndex(err)) return false;
    const size_t need = slot.index.uncompressed_payload_size;
    if (cached_payload > 0 && cached_payload + need > kPayloadBudget) {
      std::vector<size_t> victims;
      for (size_t i = 0; i < slots.size(); ++i) {
        if (i != index && slots[i].have_payload) victims.push_back(i);
      }
      std::sort(victims.begin(), victims.end(), [&](size_t a, size_t b) {
        const auto rank = [](Role role) { return role == Role::kTarget || role == Role::kArmory ? 1 : 0; };
        const int ra = rank(slots[a].role), rb = rank(slots[b].role);
        if (ra != rb) return ra < rb;
        return slots[a].last_used < slots[b].last_used;
      });
      for (size_t victim : victims) {
        if (cached_payload + need <= kPayloadBudget) break;
        release_slot_payload(victim);
      }
    }
    if (!slot.LoadPayload(err)) return false;
    cached_payload += slot.payload.size();
    slot.last_used = ++cache_clock;
    REXLOG_INFO("[Armory] '{}' for '{}': reading '{}' ({:.1f} MB)", id, level, Utf8(slot.path.filename()),
                double(slot.payload.size()) / (1024.0 * 1024.0));
    return true;
  };
  const auto enqueue_entry = [&](const Picked& chosen, const std::string& stem_context, const std::string& out_key,
                                 const std::string& out_path, bool record) {
    if (!chosen.active || chosen.slot == kNoSlot) return;
    if (!processed.insert(out_key).second) return;
    if (!record) return;
    pending[chosen.slot].push_back(PendingEntry{chosen.entry, stem_context, out_key, out_path});
  };
  const auto process_slot = [&](size_t index) -> bool {
    std::vector<PendingEntry> queue = std::move(pending[index]);
    pending[index].clear();
    if (queue.empty()) return true;
    if (!ensure_payload(index, build_error)) return false;
    ArchiveSlot& slot = slots[index];
    for (const PendingEntry& item : queue) {
      const FbrbEntry& entry = slot.index.entries[item.entry];
      const std::string path_low = LowerText(entry.path);
      const bool parse = path_low.ends_with(".dbx") || path_low.ends_with(".res");
      if (uint64_t(entry.payload_offset) + entry.payload_size > slot.payload.size()) {
        build_error = "the payload of '" + entry.path + "' is outside '" + Utf8(slot.path) + "'";
        return false;
      }
      static constexpr uint8_t kEmptyByte = 0;
      const uint8_t* data = slot.payload.empty() ? &kEmptyByte : slot.payload.data() + entry.payload_offset;
      const size_t size = entry.payload_size;
      overlay.emplace(item.out_key, AliasRef{index, item.entry, item.out_path});
      overlay_data.emplace(item.out_key, std::vector<uint8_t>(data, data + size));
      if (!parse) continue;
      const auto add_target = [&](std::string target) {
        if (!target.empty()) todo.push_back(std::move(target));
      };
      if (path_low.ends_with(".dbx")) {
        DbxDocument document;
        std::string parse_error;
        if (!ParseDbx(std::span<const uint8_t>(data, size), document, parse_error)) {
          build_error = "cannot read '" + entry.path + "' from '" + Utf8(slot.path) + "': " + parse_error;
          return false;
        }
        for (const DbxNode& node : document.nodes) {
          for (const DbxAttribute& attribute : node.attributes) {
            if (document.String(attribute.name_index) != "ref") continue;
            const std::string_view raw = document.String(attribute.value_index);
            size_t at = 0;
            while (at <= raw.size()) {
              const size_t comma = raw.find(',', at);
              const std::string_view token = TrimView(raw.substr(at, comma == std::string_view::npos ? std::string_view::npos : comma - at));
              if (!token.empty() && LowerText(token) != "null") {
                const size_t slash = token.rfind('/');
                std::string target = slash == std::string_view::npos ? item.stem_context : LowerText(token.substr(0, slash));
                add_target(std::move(target));
              }
              if (comma == std::string_view::npos) break;
              at = comma + 1;
            }
          }
        }
        continue;
      }
      if (size >= 8 && std::memcmp(data, "{binary}", 8) == 0) {
        if (size < 24) continue;
        const uint32_t area = ReadBe32(data + 16);
        const uint32_t count = ReadBe32(data + 20);
        const uint64_t start = 24 + uint64_t(count) * 4;
        const uint64_t end = 24 + uint64_t(area);
        if (start > end || end > size) continue;
        const size_t start_at = static_cast<size_t>(start);
        const size_t end_at = static_cast<size_t>(end);
        size_t chunk = start_at;
        for (size_t at = start_at; at <= end_at; ++at) {
          if (at != end_at && data[at] != 0) continue;
          if (at > chunk) {
            const std::string_view raw(reinterpret_cast<const char*>(data + chunk), at - chunk);
            if (raw.find('/') != std::string_view::npos) {
              size_t token_at = 0;
              while (token_at <= raw.size()) {
                const size_t comma = raw.find(',', token_at);
                const std::string token = LowerText(TrimView(
                    raw.substr(token_at, comma == std::string_view::npos ? std::string_view::npos : comma - token_at)));
                if (!token.empty()) {
                  const size_t slash = token.rfind('/');
                  if (slash != std::string::npos) {
                    const std::string path = token.substr(0, slash);
                    const std::string_view last = std::string_view(token).substr(slash + 1);
                    if (!path.empty()) {
                      if (IsGuid(last)) add_target(path);
                      else add_target(EntryStem(token));
                    }
                  }
                }
                if (comma == std::string_view::npos) break;
                token_at = comma + 1;
              }
            }
          }
          chunk = at + 1;
        }
      } else if (!IsPlainResource(entry.resource_type)) {
        for (size_t at = 0; at < size;) {
          if (!PathFirst(data[at])) {
            ++at;
            continue;
          }
          const size_t limit = (std::min)(size, at + 201);
          size_t end = at + 1;
          while (end < limit && PathRest(data[end])) ++end;
          if (end - (at + 1) < 4) {
            ++at;
            continue;
          }
          bool slash = false;
          for (size_t k = at; k < end; ++k) {
            if (data[k] == '/') {
              slash = true;
              break;
            }
          }
          if (slash) add_target(EntryStem(std::string(reinterpret_cast<const char*>(data + at), end - at)));
          at = end;
        }
      }
    }
    return true;
  };

  while (true) {
    while (!todo.empty()) {
      std::string stem = std::move(todo.back());
      todo.pop_back();
      if (seen_stems.insert(stem).second) {
        const auto expand_parts = [&](const std::string& key) {
          if (const auto found_parts = parts.find(key); found_parts != parts.end()) {
            for (const std::string& child : found_parts->second) {
              if (!seen_stems.contains(child)) todo.push_back(child);
            }
          }
        };
        expand_parts(stem);
        std::string owner;
        if (MeshOwner(stem, owner) && owner != stem) expand_parts(owner);
        if (TerrainOwner(stem, owner) && owner != stem) expand_parts(owner);
        if (const auto found_stem = stems.find(stem); found_stem != stems.end()) {
          for (const std::string& name_low : found_stem->second) {
            if (processed.contains(name_low)) continue;
            const Picked chosen = choose_path(name_low);
            if (chosen.slot == kNoSlot || !chosen.active) continue;
            const std::string out_path = slots[chosen.slot].index.entries[chosen.entry].path;
            enqueue_entry(chosen, stem, name_low, out_path, chosen.overlay);
          }
        }
      }
      if (seen_alias.insert(stem).second) {
        const auto found = alias_rel_sets.find(stem);
        if (found == alias_rel_sets.end()) continue;
        for (const std::string& rel_low : found->second) {
          const std::string out_low = target_prefix + rel_low;
          if (processed.contains(out_low)) continue;
          if (const auto target = target_rows.find(out_low); target != target_rows.end() && target->second.active) {
            const Picked chosen = pick_tracked(target->second, false);
            const std::string out_path = slots[chosen.slot].index.entries[chosen.entry].path;
            enqueue_entry(chosen, stem, out_low, out_path, false);
            continue;
          }
          const AliasRef* pick = nullptr;
          if (const auto donor = donor_alias_by_rel.find(rel_low); donor != donor_alias_by_rel.end()) {
            pick = &donor->second;
          } else if (const auto base = base_alias_by_rel.find(rel_low); base != base_alias_by_rel.end()) {
            pick = &base->second;
          }
          if (!pick || pick->slot == kNoSlot) continue;
          const std::string out_path = "levels/" + level_lower + "/" + pick->rel_original;
          const Picked chosen{pick->slot, pick->entry, true, true};
          enqueue_entry(chosen, stem, out_low, out_path, true);
        }
      }
    }
    size_t next_slot = kNoSlot;
    size_t most_pending = 0;
    for (size_t i = 0; i < pending.size(); ++i) {
      if (pending[i].empty()) continue;
      if (slots[i].have_payload) {
        next_slot = i;
        break;
      }
      if (next_slot == kNoSlot || pending[i].size() > most_pending) {
        next_slot = i;
        most_pending = pending[i].size();
      }
    }
    if (next_slot == kNoSlot) break;
    if (!process_slot(next_slot)) {
      error = build_error;
      return false;
    }
  }

  if (overlay.empty()) {
    const fs::path empty_file = folder / name;
    if (!WriteOverlayArchive(empty_file, {}, {}, {}, error)) return false;
    result = empty_file;
    return true;
  }

  for (size_t i = 0; i < slots.size(); ++i) release_slot_payload(i);

  std::vector<std::pair<std::string, OverlayChoice>> chosen_rows;
  chosen_rows.reserve(overlay.size());
  for (const auto& [key, ref] : overlay) {
    chosen_rows.push_back({key, OverlayChoice{ref.slot, ref.entry, ref.rel_original}});
  }
  std::sort(chosen_rows.begin(), chosen_rows.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

  std::vector<uint8_t> payload;
  uint64_t total_payload = 0;
  for (const auto& [key, choice] : chosen_rows) {
    (void)choice;
    const auto found = overlay_data.find(key);
    if (found == overlay_data.end()) {
      error = "a chosen bundle entry has no payload";
      return false;
    }
    total_payload += found->second.size();
  }
  if (total_payload > std::numeric_limits<uint32_t>::max()) {
    error = "the overlay payload is too large";
    return false;
  }
  payload.reserve(static_cast<size_t>(total_payload));

  std::vector<uint8_t> strings;
  std::unordered_map<std::string, uint32_t> offsets;
  const auto intern = [&](const std::string& value, uint32_t& offset) {
    const auto found = offsets.find(value);
    if (found != offsets.end()) {
      offset = found->second;
      return;
    }
    offset = static_cast<uint32_t>(strings.size());
    strings.insert(strings.end(), value.begin(), value.end());
    strings.push_back(0);
    offsets.emplace(value, offset);
  };
  std::vector<std::array<uint32_t, 6>> rows;
  rows.reserve(chosen_rows.size());
  for (const auto& [key, choice] : chosen_rows) {
    const std::vector<uint8_t>& bytes = overlay_data.find(key)->second;
    const uint32_t path_offset = static_cast<uint32_t>(payload.size());
    payload.insert(payload.end(), bytes.begin(), bytes.end());
    uint32_t path_index = 0, type_index = 0;
    intern(choice.path, path_index);
    const FbrbEntry& entry = slots[choice.slot].index.entries[choice.entry];
    intern(entry.resource_type, type_index);
    rows.push_back({path_index, kFbrbActiveEntry, path_offset, static_cast<uint32_t>(bytes.size()), entry.alternate_size, type_index});
  }
  overlay_data.clear();
  overlay_data.rehash(0);
  if (!WriteOverlayArchive(cached, strings, payload, rows, error)) return false;
  REXLOG_INFO("[Armory] '{}' for '{}': {} entries ({:.1f} MB)", id, level, rows.size(),
              double(total_payload) / (1024.0 * 1024.0));
  result = cached;
  return true;
}

}  // namespace

void Install(rex::filesystem::IFileSystem& files, const fs::path& cache, const fs::path& maps_store,
             const EffectivePackageView& packages, const fs::path& game_root) {
  std::lock_guard lock(g_mutex);
  g_cache = cache / "bfbc2_armory";
  g_store = maps_store;
  g_game_root = game_root;
  g_packages = packages;
  std::error_code ec;
  fs::create_directories(g_cache, ec);
  WriteEmpty();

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

void Select(std::string_view id, std::string_view level) {
  std::lock_guard lock(g_mutex);
  std::string next(id.empty() ? "maps" : std::string(id));
  if (next != "maps" && next != "bc2" && next != "bc1" && next != "bf1943" && next != "all") next = "maps";
  const std::string next_level(level);
  const bool unchanged = next == g_current && next_level == g_level && !g_cache.empty() && next != "maps";
  g_current = next;
  g_level = next_level;
  GetUiBridge().kit_set.store(kits::SetNumber(g_current), std::memory_order_relaxed);
  if (unchanged || g_cache.empty()) return;

  if (g_current == "maps") {
    WriteEmpty();
    return;
  }
  const fs::path armory_file = FindArmoryFile(g_current);
  if (armory_file.empty()) {
    if (g_current != "bc2") {
      REXLOG_WARN("[Armory] '{}' has no armory file in the installed map packs; the map's own kits are kept", g_current);
    }
    WriteEmpty();
    return;
  }
  if (g_level.empty()) {
    WriteSelectedRaw(g_current);
    return;
  }
  fs::path overlay;
  std::string error;
  if (!BuildOverlay(g_current, g_level, armory_file, overlay, error)) {
    REXLOG_WARN("[Armory] cannot prepare '{}' for '{}' ({}); using its own bundle", g_current, g_level, error);
    WriteSelectedRaw(g_current);
    return;
  }
  if (!WriteOverlayCopy(overlay)) {
    WriteSelectedRaw(g_current);
    return;
  }
  REXLOG_INFO("[Armory] '{}' for '{}' from '{}'", g_current, g_level, Utf8(overlay));
}

std::string Current() {
  std::lock_guard lock(g_mutex);
  return g_current;
}

}  // namespace bfbc2::armory

#ifdef _WIN32
// The game module rebuilds the overlay on its thread when a level starts; the armory state lives here.
extern "C" __declspec(dllexport) void Bfbc2ArmoryLoadLevel(const char* level) {
  const std::string current = bfbc2::armory::Current();
  if (!current.empty() && current != "maps") {
    bfbc2::armory::Select(current, level ? std::string_view(level) : std::string_view{});
  }
}
#endif
