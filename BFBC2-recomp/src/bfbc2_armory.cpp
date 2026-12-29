#include "bfbc2_armory.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <map>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <rex/filesystem/file_system.h>
#include <rex/filesystem/mount.h>
#include <rex/logging.h>

#include "bfbc2_dbx.h"
#include "bfbc2_fbrb.h"
#include "bfbc2_gzip.h"
#include "bfbc2_kits.h"
#include "bfbc2_map_packs.h"
#include "bfbc2_package_manifest.h"
#include "bfbc2_shader_database.h"
#include "bfbc2_ui_bridge.h"
#include "bfbc2_xenon_texture.h"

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

std::mutex g_mutex, g_build_mutex;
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

fs::path SyntheticVietnamFile() { return g_cache / "vietnam-00.fbrb"; }

// An empty armory bundle for the maps-own repair overlay, kept apart from level-00.fbrb which the overlay replaces.
fs::path EmptyArmoryFile() {
  const fs::path file = g_cache / "empty-00.fbrb";
  if (!RegularFile(file)) WriteAll(file, kEmptyFbrb.data(), kEmptyFbrb.size());
  return file;
}

fs::path FindArmoryFile(std::string_view id) {
  if (id == "maps") return {};
  const std::string name = std::string(id) + "-00.fbrb";
  // Several packs can have the sets: the ones that were made last know the most weapons.
  fs::path newest;
  fs::file_time_type when{};
  for (const map_packs::Pack& pack : map_packs::Installed(g_store)) {
    for (const fs::path& at : {pack.folder / "dist" / "xenon" / "armory" / name, pack.folder / "armory" / name}) {
      std::error_code ec;
      if (!fs::is_regular_file(at, ec)) continue;
      const auto time = fs::last_write_time(at, ec);
      if (newest.empty() || (!ec && time > when)) newest = at, when = ec ? fs::file_time_type{} : time;
    }
  }
  return newest;
}

// The older games' DLCs that "all" can hold beside Bad Company 2's own and Vietnam's, which are always there. The order
// is the one the files are read in: the first that has an entry gives it.
struct Dlc {
  std::string_view set, name;
  uint32_t bit;
  std::string_view maps;
};
constexpr std::array<Dlc, 3> kDlcs = {{{"bf1943", "Battlefield 1943", 2, "bf1943_"},
                                       {"bc1", "Bad Company", 1, "bfbc1_"},
                                       {"bf3", "Battlefield 3", 4, "bf3_"}}};
std::atomic<uint32_t> g_mix{0};  // the DLCs that the host of a joined match has in his "all"; 0: every one that is installed here

// Packs of earlier versions carry other games' sets too. Without that game's own maps there are no shaders for its
// soldiers, so it does not count as installed.
bool Installed(const Dlc& dlc) {
  if (FindArmoryFile(dlc.set).empty()) return false;
  for (const map_packs::Pack& pack : map_packs::Installed(g_store)) {
    for (const map_packs::Map& map : pack.maps) {
      if (LowerText(map.id).starts_with(dlc.maps)) return true;
    }
  }
  return false;
}

uint32_t InstalledDlcs() {
  uint32_t mix = 0;
  for (const Dlc& dlc : kDlcs) {
    if (Installed(dlc)) mix |= dlc.bit;
  }
  return mix;
}

// "All of them" is made here from the DLCs that are installed; no pack holds it. Files named all-00.fbrb of earlier
// packs hold the same as the single ones beside them and are not read.
std::vector<fs::path> AllArmoryFiles(uint32_t mix) {
  std::vector<fs::path> files;
  if (const fs::path teams = FindArmoryFile("bc2"); !teams.empty()) files.push_back(teams);
  for (const Dlc& dlc : kDlcs) {
    if (!(mix & dlc.bit)) continue;
    if (const fs::path file = FindArmoryFile(dlc.set); !file.empty()) files.push_back(file);
  }
  return files;
}

// The shader database of Battlefield 3's weapons travels in the armory file: no installed map has their programs. It is
// merged into the level's own and never handed to the game itself.
constexpr std::string_view kArmoryPrograms = "bf3_weapons/shaders/single.res";

bool WriteEmpty() {
  if (!WriteAll(g_cache / kArmoryFile, kEmptyFbrb.data(), kEmptyFbrb.size())) {
    REXLOG_ERROR("[Armory] cannot write '{}'", Utf8(g_cache / kArmoryFile));
    return false;
  }
  return true;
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

std::vector<fs::path> TargetBundles(const std::string& low_level, const fs::path& dlc, const fs::path& disc) {
  std::vector<fs::path> out;
  for (const map_packs::Pack& pack : map_packs::Installed(g_store)) {
    for (const map_packs::Map& map : pack.maps) {
      if (LowerText(map.id) != low_level) continue;
      AddUniquePath(out, map.folder / "level-00.fbrb");
      if (map.common) {
        AddUniquePath(out, dlc);
        AddUniquePath(out, disc);
      }
      return out;
    }
  }
  const std::string logical = "levels/" + low_level + "/level-00.fbrb";
  if (const auto* source = g_packages.Find(logical)) {
    if (source->materialized_overlay) return {source->host_path};
    if (!source->level_targets.empty()) return source->level_targets;
    AddUniquePath(out, source->host_path);
  }
  AddUniquePath(out, g_game_root / "dist" / "xenon" / logical);
  AddUniquePath(out, g_game_root / logical);
  AddUniquePath(out, disc);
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
  if (const auto* level = packages.Find("levels/mp_006sdm/level-00.fbrb")) {
    if (level->materialized_overlay) return {{"mp_006sdm", level->host_path}};
    for (const auto& path : level->level_targets) {
      if (LowerText(Utf8(path.parent_path().filename())) == "mp_006sdm") out.push_back({"mp_006sdm", path});
    }
    if (!out.empty()) return out;
  }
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

enum class Role : uint8_t { kTarget, kArmory, kDonor, kBaseDonor, kDlc, kDisc, kNam, kShaderDonor };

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

uint32_t InternDbxString(DbxDocument& document, std::string_view value) {
  const std::string text(value);
  for (size_t i = 0; i < document.strings.size(); ++i) {
    if (document.strings[i] == text) return static_cast<uint32_t>(i);
  }
  document.strings.push_back(text);
  return static_cast<uint32_t>(document.strings.size() - 1);
}

std::string DbxAttrText(const DbxDocument& document, const DbxNode& node, std::string_view name) {
  for (const DbxAttribute& attribute : node.attributes) {
    if (document.String(attribute.name_index) == name) return std::string(document.String(attribute.value_index));
  }
  return {};
}

std::string DbxNodeText(const DbxDocument& document, const DbxNode& node) {
  if (const auto* text = std::get_if<DbxTextValue>(&node.value)) {
    return std::string(document.String(text->string_index));
  }
  return {};
}

std::vector<uint8_t> DbxNodeBytes(const DbxDocument& document, const DbxNode& node) {
  (void)document;
  if (const auto* numeric = std::get_if<DbxNumericArrayValue>(&node.value)) return numeric->bytes;
  return {};
}

uint32_t DbxFieldIndex(const DbxDocument& document, const DbxNode& owner, std::string_view field_name) {
  const auto* container = std::get_if<DbxContainerValue>(&owner.value);
  if (!container) return std::numeric_limits<uint32_t>::max();
  for (const uint32_t child : container->children) {
    if (child >= document.nodes.size()) continue;
    const DbxNode& node = document.nodes[child];
    for (const DbxAttribute& attribute : node.attributes) {
      if (document.String(attribute.name_index) == "name" && document.String(attribute.value_index) == field_name) {
        return child;
      }
    }
  }
  return std::numeric_limits<uint32_t>::max();
}

uint32_t DbxInstanceOfType(const DbxDocument& document, std::string_view type) {
  for (uint32_t index = 0; index < document.nodes.size(); ++index) {
    if (DbxAttrText(document, document.nodes[index], "type") == type) return index;
  }
  return std::numeric_limits<uint32_t>::max();
}

uint32_t DbxTeamInstance(const DbxDocument& document) {
  return DbxInstanceOfType(document, "GameSharedResources.TeamData");
}

uint32_t DbxTeamRoot(const DbxDocument& document) {
  for (const uint32_t root_index : document.roots) {
    if (root_index >= document.nodes.size()) continue;
    const DbxNode& node = document.nodes[root_index];
    const bool primary = std::any_of(node.attributes.begin(), node.attributes.end(), [&](const DbxAttribute& a) {
      return document.String(a.name_index) == "primaryInstance";
    });
    if (primary) return root_index;
  }
  return document.roots.empty() ? std::numeric_limits<uint32_t>::max() : document.roots.front();
}

void DbxSetAttr(DbxDocument& document, DbxNode& node, std::string_view name, std::string_view value) {
  for (DbxAttribute& attribute : node.attributes) {
    if (document.String(attribute.name_index) == name) {
      attribute.value_index = InternDbxString(document, value);
      return;
    }
  }
}

bool DbxSetFieldText(DbxDocument& document, uint32_t owner_index, std::string_view field_name, std::string_view value) {
  if (owner_index >= document.nodes.size()) return false;
  const uint32_t field = DbxFieldIndex(document, document.nodes[owner_index], field_name);
  if (field == std::numeric_limits<uint32_t>::max()) return false;
  auto* text = std::get_if<DbxTextValue>(&document.nodes[field].value);
  if (!text) return false;
  text->string_index = InternDbxString(document, value);
  return true;
}

// The converted Sherman and Chi-Ha omit FireInputAction. BC2 defaults that to
// EiaFire, linking the coax to the cannon. Match BC2's tank_coax_firing.
bool RepairTankCoax(DbxDocument& doc) {
  const auto fn = DbxInstanceOfType(doc, "GameSharedResources.FiringFunctionData");
  if (fn >= doc.nodes.size()) return false;
  const auto logic = DbxFieldIndex(doc, doc.nodes[fn], "FireLogic");
  if (logic >= doc.nodes.size()) return false;
  const auto field = DbxFieldIndex(doc, doc.nodes[logic], "FireInputAction");
  if (field < doc.nodes.size()) {
    return DbxNodeText(doc, doc.nodes[field]) == "EiaFire" &&
           DbxSetFieldText(doc, logic, "FireInputAction", "EiaAltFire");
  }
  if (!std::holds_alternative<DbxContainerValue>(doc.nodes[logic].value)) return false;
  DbxNode action;
  action.tag_index = InternDbxString(doc, "field");
  action.descriptor = 0x21;
  action.attributes.push_back({InternDbxString(doc, "name"), InternDbxString(doc, "FireInputAction")});
  action.value = DbxTextValue{InternDbxString(doc, "EiaAltFire")};
  const auto index = static_cast<uint32_t>(doc.nodes.size());
  doc.nodes.push_back(std::move(action));
  std::get<DbxContainerValue>(doc.nodes[logic].value).children.push_back(index);
  return true;
}

// Carrier boats rest on an invisible support. Bypass the BF1943
// input and trigger relays, preserving the map's drop, sound and respawn logic.
int RepairBoatLaunch(DbxDocument& doc) {
  const auto field = [&](uint32_t parent, const char* name) {
    return parent < doc.nodes.size() ? DbxFieldIndex(doc, doc.nodes[parent], name) : UINT32_MAX;
  };
  const auto ref = [&](uint32_t parent, const char* name) {
    const auto i = field(parent, name);
    return i < doc.nodes.size() ? LowerText(DbxAttrText(doc, doc.nodes[i], "ref")) : std::string{};
  };
  const auto event = [&](uint32_t link, const char* side) {
    const auto i = field(field(link, side), "Name");
    return i < doc.nodes.size() ? DbxNodeText(doc, doc.nodes[i]) : std::string{};
  };
  const auto list = field(DbxInstanceOfType(doc, "GameSharedResources.LevelData"), "EventConnections");
  if (list >= doc.nodes.size()) return 0;
  auto* links = std::get_if<DbxContainerValue>(&doc.nodes[list].value);
  if (!links) return 0;
  std::unordered_set<std::string> boats;
  for (uint32_t i = 0; i < doc.nodes.size(); ++i) {
    if (DbxAttrText(doc, doc.nodes[i], "type") == "GameSharedResources.VehicleSpawnEntityData" &&
        ref(i, "Vehicle").find("/lcvp-landingcraft/") != std::string::npos)
      boats.insert(LowerText(DbxAttrText(doc, doc.nodes[i], "guid")));
  }
  std::unordered_map<std::string, uint32_t> launches;
  for (auto link : links->children) {
    if (event(link, "SourceEvent") == "OnOccupantInputTriggered" && event(link, "TargetEvent") == "Trigger")
      launches.emplace(ref(link, "Source"), link);
  }
  // Reuse both existing outputs. The BF1943 multiple trigger is not
  // required by BC2. Leave OnDestroy -> delay -> Heal intact for respawns.
  std::unordered_map<std::string, uint32_t> entries;
  for (auto link : links->children) {
    if (event(link, "SourceEvent") != "OnPlayerEnter" || event(link, "TargetEvent") != "StartOccupantInputCheck" ||
        !boats.contains(ref(link, "Source"))) continue;
    const auto it = launches.find(ref(link, "Target"));
    if (it != launches.end()) entries.emplace(ref(it->second, "Target"), link);
  }
  std::unordered_set<std::string> shells;
  for (uint32_t i = 0; i < doc.nodes.size(); ++i)
    if (ref(i, "ReferencedObject").find("/lcvp_shell/") != std::string::npos)
      shells.insert(LowerText(DbxAttrText(doc, doc.nodes[i], "guid")));

  std::unordered_set<uint32_t> retired;
  for (auto link : links->children) {
    const auto it = entries.find(ref(link, "Source"));
    if (it == entries.end() || event(link, "SourceEvent") != "OnTrigger") continue;
    const bool drop = event(link, "TargetEvent") == "Destroy" && shells.contains(ref(link, "Target"));
    if (!drop && event(link, "TargetEvent") != "Start") continue;
    if (!DbxSetFieldText(doc, field(link, "SourceEvent"), "Name", "OnPlayerEnter")) continue;
    const auto boat = ref(it->second, "Source");
    DbxSetAttr(doc, doc.nodes[field(link, "Source")], "ref", boat);
    if (drop) retired.insert(it->second);
  }
  std::erase_if(links->children, [&](uint32_t link) { return retired.contains(link); });
  return int(retired.size());
}

bool DbxSetFieldBytes(DbxDocument& document, uint32_t owner_index, std::string_view field_name,
                      const std::vector<uint8_t>& bytes) {
  if (owner_index >= document.nodes.size()) return false;
  const uint32_t field = DbxFieldIndex(document, document.nodes[owner_index], field_name);
  if (field == std::numeric_limits<uint32_t>::max()) return false;
  auto* numeric = std::get_if<DbxNumericArrayValue>(&document.nodes[field].value);
  if (!numeric || bytes.empty() || bytes.size() % 4 != 0) return false;
  numeric->element_width = 4;
  numeric->count = bytes.size() / 4;
  numeric->bytes = bytes;
  return true;
}

struct TeamIdentity {
  std::string part_guid, primary_guid, instance_guid, id, name, faction;
  std::vector<uint8_t> max_players, max_squad;
};

bool ReadTeamIdentity(const DbxDocument& document, TeamIdentity& out, std::string& error) {
  const uint32_t root_index = DbxTeamRoot(document);
  const uint32_t instance = DbxTeamInstance(document);
  if (root_index >= document.nodes.size() || instance == std::numeric_limits<uint32_t>::max()) {
    error = "team document has no TeamData instance";
    return false;
  }
  const DbxNode& root = document.nodes[root_index];
  const DbxNode& data = document.nodes[instance];
  out.part_guid = DbxAttrText(document, root, "guid");
  out.primary_guid = DbxAttrText(document, root, "primaryInstance");
  out.instance_guid = DbxAttrText(document, data, "guid");
  out.id = DbxAttrText(document, data, "id");
  const uint32_t name_index = DbxFieldIndex(document, data, "Name");
  const uint32_t faction_index = DbxFieldIndex(document, data, "Faction");
  const uint32_t max_index = DbxFieldIndex(document, data, "MaxPlayerCount");
  const uint32_t squad_index = DbxFieldIndex(document, data, "MaxPlayersPerSquad");
  if (name_index == std::numeric_limits<uint32_t>::max() || faction_index == std::numeric_limits<uint32_t>::max() ||
      max_index == std::numeric_limits<uint32_t>::max() || squad_index == std::numeric_limits<uint32_t>::max()) {
    error = "team document is missing a required field";
    return false;
  }
  out.name = DbxNodeText(document, document.nodes[name_index]);
  out.faction = DbxNodeText(document, document.nodes[faction_index]);
  out.max_players = DbxNodeBytes(document, document.nodes[max_index]);
  out.max_squad = DbxNodeBytes(document, document.nodes[squad_index]);
  return !out.id.empty() && !out.part_guid.empty() && !out.instance_guid.empty();
}

bool ApplyTeamIdentity(DbxDocument& document, const TeamIdentity& identity, std::string& error) {
  const uint32_t root_index = DbxTeamRoot(document);
  const uint32_t instance = DbxTeamInstance(document);
  if (root_index >= document.nodes.size() || instance == std::numeric_limits<uint32_t>::max()) {
    error = "template team document has no TeamData instance";
    return false;
  }
  DbxSetAttr(document, document.nodes[root_index], "guid", identity.part_guid);
  DbxSetAttr(document, document.nodes[root_index], "primaryInstance", identity.primary_guid);
  DbxSetAttr(document, document.nodes[instance], "guid", identity.instance_guid);
  DbxSetAttr(document, document.nodes[instance], "id", identity.id);
  if (!DbxSetFieldText(document, instance, "Name", identity.name) ||
      !DbxSetFieldText(document, instance, "Faction", identity.faction) ||
      !DbxSetFieldBytes(document, instance, "MaxPlayerCount", identity.max_players) ||
      !DbxSetFieldBytes(document, instance, "MaxPlayersPerSquad", identity.max_squad)) {
    error = "template team document is missing a field";
    return false;
  }
  return true;
}

uint32_t AddDbxNode(DbxDocument& document, std::string_view tag, uint8_t kind, std::vector<DbxAttribute> attributes,
                    DbxValue value) {
  DbxNode node;
  node.tag_index = InternDbxString(document, tag);
  node.descriptor = static_cast<uint8_t>((kind << 4) | (attributes.size() & 0xF));
  node.attributes = std::move(attributes);
  node.value = std::move(value);
  document.nodes.push_back(std::move(node));
  return static_cast<uint32_t>(document.nodes.size() - 1);
}

DbxAttribute MakeDbxAttr(DbxDocument& document, std::string_view name, std::string_view value) {
  const uint32_t name_index = InternDbxString(document, name);
  const uint32_t value_index = InternDbxString(document, value);
  return DbxAttribute{name_index, value_index};
}

bool DbxSetOrAddAttr(DbxDocument& document, DbxNode& node, std::string_view name, std::string_view value) {
  for (DbxAttribute& attribute : node.attributes) {
    if (document.String(attribute.name_index) == name) {
      attribute.value_index = InternDbxString(document, value);
      return true;
    }
  }
  if (node.attributes.size() >= 15) return false;
  node.attributes.push_back(MakeDbxAttr(document, name, value));
  node.descriptor = static_cast<uint8_t>((node.descriptor & 0xF0) | (node.attributes.size() & 0x0F));
  return true;
}

// The converter's BF1943 weapon definitions keep the original Frostbite 1.0 id (for example "Knife" for several
// blades) while the name is the pack weapon key. The loadout and the weapon pictures look the weapon up by id.
bool Repair1943WeaponIds(DbxDocument& document) {
  bool changed = false;
  for (size_t index = 0; index < document.nodes.size(); ++index) {
    DbxNode& node = document.nodes[index];
    if (DbxAttrText(document, node, "type") != "GameSharedResources.SoldierWeaponData") continue;
    const uint32_t name_index = DbxFieldIndex(document, node, "Name");
    if (name_index == std::numeric_limits<uint32_t>::max()) continue;
    const std::string name = DbxNodeText(document, document.nodes[name_index]);
    if (name.empty() || DbxAttrText(document, node, "id") == name) continue;
    changed |= DbxSetOrAddAttr(document, node, "id", name);
  }
  return changed;
}

// The converter's BF1943 soldiers leave WeaponUnlocks as an empty text field; give it the kit's carried gear rows so
// the loadout page lists the class's weapons and gadgets. Like the game's own kits, the primary and sidearm are
// selectable, the slot 2 rifle grenade comes with its rifle, other gadgets are fixed, and the knife and hand grenade
// (slots 7 and 8) stay out of the unlock list.
bool Repair1943SoldierUnlocks(DbxDocument& document) {
  const uint32_t instance = DbxInstanceOfType(document, "GameSharedResources.SoldierEntityData");
  if (instance == std::numeric_limits<uint32_t>::max()) return false;
  const uint32_t unlocks_index = DbxFieldIndex(document, document.nodes[instance], "WeaponUnlocks");
  const uint32_t weapons_index = DbxFieldIndex(document, document.nodes[instance], "Weapons");
  if (unlocks_index == std::numeric_limits<uint32_t>::max() || weapons_index == std::numeric_limits<uint32_t>::max()) {
    return false;
  }
  const DbxNode& unlocks = document.nodes[unlocks_index];
  const uint8_t kind = unlocks.descriptor >> 4;
  if (kind == 0xA) {
    const auto* container = std::get_if<DbxContainerValue>(&unlocks.value);
    if (!container || !container->children.empty()) return false;
  } else if (kind != 0x2) {
    return false;
  }
  const auto* weapons = std::get_if<DbxContainerValue>(&document.nodes[weapons_index].value);
  if (!weapons) return false;
  std::array<std::string, 9> carried;
  for (size_t i = 0; i < weapons->children.size() && i < carried.size(); ++i) {
    const uint32_t child = weapons->children[i];
    if (child >= document.nodes.size()) continue;
    std::string ref = DbxAttrText(document, document.nodes[child], "ref");
    if (!ref.empty() && LowerText(ref) != "null") carried[i] = std::move(ref);
  }
  const uint32_t empty_string = InternDbxString(document, "");
  std::vector<uint32_t> rows;
  for (size_t slot = 0; slot < carried.size(); ++slot) {
    const std::string& ref = carried[slot];
    if (ref.empty() || slot == 7 || slot == 8) continue;
    const uint8_t selectable = slot <= 1 ? 1 : 0;
    const uint8_t bundled = slot == 2 && LowerText(ref).find("grenade") != std::string::npos ? 1 : 0;
    std::vector<uint32_t> fields;
    {
      std::vector<DbxAttribute> attrs;
      attrs.push_back(MakeDbxAttr(document, "ref", ref));
      attrs.push_back(MakeDbxAttr(document, "name", "Weapon"));
      fields.push_back(AddDbxNode(document, "field", 0x2, std::move(attrs), DbxTextValue{empty_string}));
    }
    {
      std::vector<DbxAttribute> attrs;
      attrs.push_back(MakeDbxAttr(document, "name", "WeaponSlot"));
      fields.push_back(AddDbxNode(document, "field", 0x7, std::move(attrs),
                                 DbxNumericArrayValue{1, 4, {0, 0, 0, static_cast<uint8_t>(slot)}}));
    }
    {
      std::vector<DbxAttribute> attrs;
      attrs.push_back(MakeDbxAttr(document, "name", "IsSelectable"));
      fields.push_back(AddDbxNode(document, "field", 0x6, std::move(attrs), DbxByteValue{1, selectable}));
    }
    {
      std::vector<DbxAttribute> attrs;
      attrs.push_back(MakeDbxAttr(document, "name", "IsBundledWithSelectable"));
      fields.push_back(AddDbxNode(document, "field", 0x6, std::move(attrs), DbxByteValue{1, bundled}));
    }
    rows.push_back(AddDbxNode(document, "complex", 0xA, {}, DbxContainerValue{0, std::move(fields)}));
  }
  DbxNode& unlock = document.nodes[unlocks_index];
  unlock.descriptor = static_cast<uint8_t>((unlock.descriptor & 0x0F) | 0xA0);
  unlock.value = DbxContainerValue{0, std::move(rows)};
  return true;
}

// BF1943's own map bundles hold active soldier and weapon documents; when the host selects BF1943's gear they must be
// copied through the overlay too so the id and unlock repairs reach the game.
bool Repair1943Path(std::string_view id, const std::string& path_low) {
  return (id == "bf1943" || id == "all" || id == "maps") && path_low.find("/bf1943/") != std::string::npos &&
         path_low.ends_with(".dbx");
}

constexpr std::array<std::string_view, 8> kBC2UsKits = {
    "objects/soldiers/us/assault/e10ee50d-47fa-441b-8dfe-249ac41768d8",
    "objects/soldiers/us/upg_assault/1b04a992-5a76-4c11-8d04-a406c26616dc",
    "objects/soldiers/us/demolition/c280535d-66a9-4c46-b3b4-7c5b354b01b2",
    "objects/soldiers/us/upg_demolition/6d9be32c-8f37-4ef8-8e33-4e59b1b70335",
    "objects/soldiers/us/support/629a3ea2-2cb7-471a-a0a7-276a4d63d297",
    "objects/soldiers/us/upg_support/43edde1b-b58c-4cd0-8d05-88109dd80194",
    "objects/soldiers/us/recon/9ef49951-7beb-4ff0-bd63-6fa4ea00667d",
    "objects/soldiers/us/upg_recon/1e814d7d-d99e-4bc2-8eb0-8bf62e09bd9f",
};
constexpr std::array<std::string_view, 8> kBC2RuKits = {
    "objects/soldiers/ru/assault/247fc97a-7f38-41fa-abd0-42a256ac4f74",
    "objects/soldiers/ru/upg_assault/f772b175-5a5e-416e-9a0e-18b662b243e9",
    "objects/soldiers/ru/demolition/ab1318c6-dab7-4462-aace-3b7b78acb356",
    "objects/soldiers/ru/upg_demolition/d81c9244-0828-47d4-9b91-c9bba3bf361c",
    "objects/soldiers/ru/support/0012957e-4616-4129-acb5-ca5616297d9f",
    "objects/soldiers/ru/upg_support/af3200f1-7a2f-40dd-b067-2550d99d5f2b",
    "objects/soldiers/ru/recon/74379b6b-5f55-4892-a319-2cd0a91faf6c",
    "objects/soldiers/ru/upg_recon/a02647be-b44d-45ca-b4cd-a699749e1735",
};
constexpr std::array<std::string_view, 5> kBC1UsKits = {
    "objects/soldiers/bc1_us/assault/ccd5edb6-860e-53af-a324-c6f84b40db26",
    "objects/soldiers/bc1_us/demolition/892806c6-ac5f-5941-932f-a5de338274a0",
    "objects/soldiers/bc1_us/recon/bd9a863f-b916-522e-925f-8b18d44f68a0",
    "objects/soldiers/bc1_us/specialist/df31870d-a97a-51ee-8618-8d9272adbc82",
    "objects/soldiers/bc1_us/support/ff027418-8a69-557e-b943-32c63eb08ecd",
};
constexpr std::array<std::string_view, 5> kBC1RuKits = {
    "objects/soldiers/bc1_ru/assault/10d30d4a-9098-5f33-b6b6-2eb4f9bd15d3",
    "objects/soldiers/bc1_ru/demolition/4f82f93d-9ce6-5eb9-bca9-5af90a1a4196",
    "objects/soldiers/bc1_ru/recon/2bc65c9a-0069-5aa9-96a2-4c856c791741",
    "objects/soldiers/bc1_ru/specialist/2257e8ea-ca32-50a2-b456-5137e9eb9977",
    "objects/soldiers/bc1_ru/support/c5898d3e-0e1b-5e2b-8ce2-fc0f45e24311",
};
constexpr std::array<std::string_view, 3> k1943UsKits = {
    "objects/soldiers/bf1943/us/support/2d565034-8790-5bd3-a5bf-ebc4703e8c5f",
    "objects/soldiers/bf1943/us/assault/f3861fc6-74d4-5d29-9f0a-d7943b314209",
    "objects/soldiers/bf1943/us/specialist/10293107-420f-5fb2-b200-8baa661aaec4",
};
constexpr std::array<std::string_view, 3> k1943JpKits = {
    "objects/soldiers/bf1943/jp/support/fddf8a62-0b52-5e97-b5c0-ff6334373600",
    "objects/soldiers/bf1943/jp/assault/a6b01f82-eed4-5844-8cbf-180a135ddd71",
    "objects/soldiers/bf1943/jp/specialist/03ee4d13-b5ca-5e94-8dec-9fd9a392c1e9",
};
constexpr std::array<std::string_view, 4> kNamUsKits = {
    "objects/soldiers/nam_us/assault/d94bcc9a-0a63-47cc-8cf0-d859334f87ab",
    "objects/soldiers/nam_us/demolition/da4bed27-7e88-4a1e-a438-a4efda51958b",
    "objects/soldiers/nam_us/support/103b0c81-2ebb-4606-b2b1-9c8cb5e6ae87",
    "objects/soldiers/nam_us/recon/0d9cc7fd-6da1-44c2-84a7-2528bcd3a125",
};
constexpr std::array<std::string_view, 4> kNamNvaKits = {
    "objects/soldiers/nam_nva/assault/bf0eda0b-022a-4a21-a34d-8c2e29889826",
    "objects/soldiers/nam_nva/demolition/08876972-e45f-408b-ba4c-ab1a767cab84",
    "objects/soldiers/nam_nva/support/313256bc-4eb2-4b9a-a9dc-68e5a1eed98d",
    "objects/soldiers/nam_nva/recon/efb1d197-7ea1-4799-ade5-5e1c4acfc47e",
};

template <size_t N>
std::vector<std::string> MergeKits(const std::vector<std::string>& have,
                                   const std::array<std::string_view, N>& canonical) {
  if (have.size() == N) return have;
  std::vector<std::string> out;
  out.reserve(N);
  for (const std::string_view ref : canonical) out.emplace_back(ref);
  return out;
}

// The combined set's team documents must hold the kits in the menu's order: BC2 (8), then of the installed DLCs BC1 (5)
// and BF1943 (3), Vietnam (4), and Battlefield 3 (4). more: the kits that the DLCs' own documents of this team have.
// Names without a BC2 or Vietnam block are filled by the team's side, while an existing block (such as the onslaught
// soldiers) is kept as it is.
bool ExpandAllTeamKits(DbxDocument& document, const std::vector<std::string>& more, uint32_t mix) {
  const uint32_t instance = DbxTeamInstance(document);
  if (instance == std::numeric_limits<uint32_t>::max()) return false;
  const uint32_t kits_index = DbxFieldIndex(document, document.nodes[instance], "Kits");
  if (kits_index == std::numeric_limits<uint32_t>::max()) return false;
  auto* kits = std::get_if<DbxContainerValue>(&document.nodes[kits_index].value);
  if (!kits) return false;
  std::vector<std::string> bc2, bc1, bf1943, nam, bf3;
  bool us = false, ru = false;
  std::vector<std::string> named;
  for (const uint32_t child : kits->children) {
    if (child < document.nodes.size()) named.push_back(DbxAttrText(document, document.nodes[child], "ref"));
  }
  for (const std::string& ref : more) {
    const auto same = [&](const std::string& other) { return LowerText(other) == LowerText(ref); };
    if (std::none_of(named.begin(), named.end(), same)) named.push_back(ref);
  }
  for (const std::string& ref : named) {
    const std::string low = LowerText(ref);
    if (low.empty() || low == "null") continue;
    if (low.find("/nam_us/") != std::string::npos) us = true;
    else if (low.find("/nam_nva/") != std::string::npos) ru = true;
    else if (low.find("/bc1_us/") != std::string::npos) us = true;
    else if (low.find("/bc1_ru/") != std::string::npos || low.find("/bc1_mec/") != std::string::npos) ru = true;
    else if (low.find("/bf1943/us/") != std::string::npos) us = true;
    else if (low.find("/bf1943/jp/") != std::string::npos) ru = true;
    else if (low.find("/bf3_us/") != std::string::npos) us = true;
    else if (low.find("/bf3_ru/") != std::string::npos) ru = true;
    else if (low.find("/soldiers/us/") != std::string::npos || low.find("/ons_us/") != std::string::npos) us = true;
    else if (low.find("/soldiers/ru/") != std::string::npos) ru = true;
    if (low.find("/soldiers/nam_") != std::string::npos) nam.push_back(ref);
    else if (low.find("/soldiers/bc1_") != std::string::npos) bc1.push_back(ref);
    else if (low.find("/soldiers/bf1943/") != std::string::npos) bf1943.push_back(ref);
    else if (low.find("/soldiers/bf3_") != std::string::npos) bf3.push_back(ref);
    else bc2.push_back(ref);
  }
  if (!us && !ru) {
    const uint32_t faction_index = DbxFieldIndex(document, document.nodes[instance], "Faction");
    const std::string faction =
        faction_index == std::numeric_limits<uint32_t>::max() ? std::string() : LowerText(DbxNodeText(document, document.nodes[faction_index]));
    us = faction.starts_with("factionus");
  }
  const std::vector<std::string> final_bc2 = MergeKits(bc2, us ? kBC2UsKits : kBC2RuKits);
  std::vector<std::string> final_bc1, final_1943;
  if (mix & 1) final_bc1 = MergeKits(bc1, us ? kBC1UsKits : kBC1RuKits);
  if (mix & 2) final_1943 = MergeKits(bf1943, us ? k1943UsKits : k1943JpKits);
  if (!(mix & 4)) bf3.clear();
  const std::vector<std::string> final_nam = MergeKits(nam, us ? kNamUsKits : kNamNvaKits);
  std::vector<std::string> wanted;
  wanted.reserve(24);
  for (const std::vector<std::string>* list : std::initializer_list<const std::vector<std::string>*>{
           &final_bc2, &final_bc1, &final_1943, &final_nam, &bf3}) {
    for (const std::string& ref : *list) wanted.push_back(ref);
  }
  std::vector<std::string> current;
  current.reserve(kits->children.size());
  for (const uint32_t child : kits->children) {
    if (child >= document.nodes.size()) continue;
    current.push_back(LowerText(DbxAttrText(document, document.nodes[child], "ref")));
  }
  bool same = current.size() == wanted.size();
  for (size_t i = 0; same && i < wanted.size(); ++i) same = current[i] == LowerText(wanted[i]);
  if (same) return false;
  const uint32_t empty_string = InternDbxString(document, "");
  std::vector<uint32_t> rows;
  rows.reserve(wanted.size());
  for (const std::string& ref : wanted) {
    std::vector<DbxAttribute> attrs;
    attrs.push_back(MakeDbxAttr(document, "ref", ref));
    rows.push_back(AddDbxNode(document, "item", 0x2, std::move(attrs), DbxTextValue{empty_string}));
  }
  std::get<DbxContainerValue>(document.nodes[kits_index].value).children = std::move(rows);
  return true;
}

void AppendDlcLevelCandidates(std::vector<fs::path>& candidates, const std::string& level_low) {
  std::error_code ec;
  const fs::path dlc = g_game_root / "dlc";
  if (!fs::is_directory(dlc, ec)) return;
  for (fs::directory_iterator it(dlc, ec), end; !ec && it != end; it.increment(ec)) {
    candidates.push_back(it->path() / "levels" / level_low / "level-00.fbrb");
  }
}

fs::path FindDlcLevelBundle(const std::string& level_low) {
  const std::string logical = "levels/" + level_low + "/level-00.fbrb";
  if (const EffectivePackageSource* source = g_packages.Find(logical)) {
    if (RegularFile(source->host_path)) return source->host_path;
  }
  std::vector<fs::path> candidates;
  if (!g_packages.manifest_path.empty()) {
    candidates.push_back(g_packages.manifest_path.parent_path() / "levels" / level_low / "level-00.fbrb");
  }
  AppendDlcLevelCandidates(candidates, level_low);
  for (const fs::path& candidate : candidates) {
    if (RegularFile(candidate)) return candidate;
  }
  return {};
}

fs::path NamCommonFile() {
  if (const EffectivePackageSource* source = g_packages.Find("levels/nam_common/level-00.fbrb")) {
    if (RegularFile(source->host_path)) return source->host_path;
  }
  std::vector<fs::path> candidates;
  if (!g_packages.manifest_path.empty()) {
    candidates.push_back(g_packages.manifest_path.parent_path() / "levels" / "nam_common" / "level-00.fbrb");
  }
  AppendDlcLevelCandidates(candidates, "nam_common");
  candidates.push_back(g_game_root / "dist" / "xenon" / "levels" / "nam_common" / "level-00.fbrb");
  candidates.push_back(g_game_root / "levels" / "nam_common" / "level-00.fbrb");
  for (const fs::path& candidate : candidates) {
    if (RegularFile(candidate)) return candidate;
  }
  return {};
}

std::vector<NamedBundle> NamShaderDonorBundles(const std::string& id, const std::string& level) {
  std::vector<NamedBundle> out;
  if (id != "vietnam" && id != "all") return out;
  const std::string target_key = LowerText(level);
  const auto add = [&](const std::string& name) {
    if (name.empty() || name == target_key) return;
    for (const NamedBundle& existing : out) {
      if (existing.id == name) return;
    }
    const fs::path path = FindDlcLevelBundle(name);
    if (RegularFile(path)) out.push_back({name, path});
  };
  add("nam_mp_007cq");
  add("nam_mp_002sr");
  if (!out.empty()) return out;
  std::vector<std::string> names;
  const auto offer = [&](const std::string& name, const fs::path& path) {
    if (name == target_key || !RegularFile(path)) return;
    if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
  };
  const std::string_view prefix = "levels/nam_mp_";
  const std::string_view suffix = "/level-00.fbrb";
  for (const EffectivePackageSource& source : g_packages.sources) {
    const std::string low = LowerText(source.logical_path);
    if (!low.starts_with(prefix) || !low.ends_with(suffix) || low.size() <= prefix.size() + suffix.size()) continue;
    offer(low.substr(prefix.size(), low.size() - prefix.size() - suffix.size()), source.host_path);
  }
  std::error_code ec;
  const fs::path dlc = g_game_root / "dlc";
  if (fs::is_directory(dlc, ec)) {
    for (fs::directory_iterator it(dlc, ec), end; !ec && it != end; it.increment(ec)) {
      std::error_code child_ec;
      const fs::path levels = it->path() / "levels";
      for (fs::directory_iterator level_it(levels, child_ec), level_end; !child_ec && level_it != level_end;
           level_it.increment(child_ec)) {
        const std::string name = LowerText(Utf8(level_it->path().filename()));
        if (!name.starts_with("nam_mp_")) continue;
        offer(name, level_it->path() / "level-00.fbrb");
      }
    }
  }
  std::sort(names.begin(), names.end());
  for (size_t i = 0; i < names.size() && i < 2; ++i) {
    const fs::path path = FindDlcLevelBundle(names[i]);
    if (RegularFile(path)) out.push_back({names[i], path});
  }
  return out;
}

std::string FileStamp(const fs::path& path) {
  std::error_code ec;
  const uintmax_t size = fs::file_size(path, ec);
  if (ec) return {};
  const auto time = fs::last_write_time(path, ec);
  if (ec) return {};
  return Utf8(path.lexically_normal()) + "|" + std::to_string(size) + "|" +
         std::to_string(time.time_since_epoch().count());
}

const FbrbEntry* FindActiveEntry(const FbrbArchive& archive, std::string_view path_low) {
  for (const FbrbEntry& entry : archive.entries) {
    if (entry.active && LowerText(entry.path) == path_low) return &entry;
  }
  return nullptr;
}

bool EnsureVietnamArmory(std::string& error) {
  error.clear();
  const fs::path out = SyntheticVietnamFile();
  fs::path skeleton_path = FindArmoryFile("bc2");
  if (skeleton_path.empty()) skeleton_path = FindArmoryFile("all");
  const fs::path nam_path = NamCommonFile();
  if (skeleton_path.empty() || nam_path.empty()) {
    error = skeleton_path.empty() ? "the BC2 armory team definitions are missing"
                                  : "the Vietnam common level bundle is missing";
    return false;
  }
  const fs::path stamp_file = g_cache / "vietnam-00.source";
  const std::string stamp = "vietnam-armory-2|" + FileStamp(skeleton_path) + "|" + FileStamp(nam_path);
  std::string old_stamp;
  std::error_code ec;
  if (ReadAll(stamp_file, old_stamp) && old_stamp == stamp && RegularFile(out) && fs::file_size(out, ec) > 12) {
    return true;
  }

  FbrbArchive skeleton_index, nam_index;
  if (!ReadFbrbArchiveIndex(skeleton_path, skeleton_index, error)) return false;
  std::vector<uint8_t> skeleton_payload;
  if (!ReadFbrbPayload(skeleton_index, skeleton_index.uncompressed_payload_size, skeleton_payload, error)) return false;

  const auto template_doc = [&](const FbrbArchive& archive, const std::vector<uint8_t>& payload,
                                std::initializer_list<std::string_view> paths, DbxDocument& document) -> bool {
    for (const std::string_view path_low : paths) {
      const FbrbEntry* entry = FindActiveEntry(archive, path_low);
      if (!entry) continue;
      if (uint64_t(entry->payload_offset) + entry->payload_size > payload.size()) continue;
      return ParseDbx(std::span<const uint8_t>(payload.data() + entry->payload_offset, entry->payload_size),
                      document, error);
    }
    error = "the Vietnam team templates are missing";
    return false;
  };

  DbxDocument us_template, nva_template;
  if (!ReadFbrbArchiveIndex(nam_path, nam_index, error)) return false;
  std::vector<uint8_t> nam_payload;
  if (!ReadFbrbPayload(nam_index, nam_index.uncompressed_payload_size, nam_payload, error)) return false;
  if (!template_doc(nam_index, nam_payload, {"objects/teams/us4pl_nam.dbx", "objects/teams/us_nam.dbx"}, us_template) ||
      !template_doc(nam_index, nam_payload, {"objects/teams/nva4pl_nam.dbx", "objects/teams/nva_nam.dbx"}, nva_template)) {
    return false;
  }

  struct MadeEntry {
    std::string path;
    std::vector<uint8_t> bytes;
  };
  std::vector<MadeEntry> made;
  for (const FbrbEntry& entry : skeleton_index.entries) {
    if (!entry.active) continue;
    const std::string low = LowerText(entry.path);
    if (!low.starts_with("objects/teams/") || !low.ends_with(".dbx")) continue;
    if (uint64_t(entry.payload_offset) + entry.payload_size > skeleton_payload.size()) continue;
    DbxDocument skeleton_doc;
    if (!ParseDbx(std::span<const uint8_t>(skeleton_payload.data() + entry.payload_offset, entry.payload_size),
                  skeleton_doc, error)) {
      error = "cannot read team '" + entry.path + "': " + error;
      return false;
    }
    TeamIdentity identity;
    if (!ReadTeamIdentity(skeleton_doc, identity, error)) {
      error = "cannot read team '" + entry.path + "': " + error;
      return false;
    }
    const std::string faction = LowerText(identity.faction);
    DbxDocument document = faction.starts_with("factionus") ? us_template : nva_template;
    if (!ApplyTeamIdentity(document, identity, error)) {
      error = "cannot prepare team '" + entry.path + "': " + error;
      return false;
    }
    std::vector<uint8_t> bytes;
    if (!WriteDbx(document, bytes, error)) {
      error = "cannot write team '" + entry.path + "': " + error;
      return false;
    }
    made.push_back({entry.path, std::move(bytes)});
  }
  nam_payload.clear();
  nam_payload.shrink_to_fit();
  skeleton_payload.clear();
  skeleton_payload.shrink_to_fit();
  if (made.empty()) {
    error = "the BC2 armory has no team definitions";
    return false;
  }
  std::sort(made.begin(), made.end(), [](const MadeEntry& a, const MadeEntry& b) {
    return LowerText(a.path) < LowerText(b.path);
  });

  std::vector<uint8_t> strings, payload;
  std::unordered_map<std::string, uint32_t> offsets;
  uint64_t payload_size = 0;
  for (const MadeEntry& entry : made) payload_size += entry.bytes.size();
  if (payload_size > std::numeric_limits<uint32_t>::max()) {
    error = "the Vietnam armory is too large";
    return false;
  }
  payload.reserve(static_cast<size_t>(payload_size));
  const auto intern = [&](const std::string& value) -> uint32_t {
    const auto found = offsets.find(value);
    if (found != offsets.end()) return found->second;
    const uint32_t at = static_cast<uint32_t>(strings.size());
    strings.insert(strings.end(), value.begin(), value.end());
    strings.push_back(0);
    offsets.emplace(value, at);
    return at;
  };
  const uint32_t type_index = intern("<non-resource>");
  std::vector<std::array<uint32_t, 6>> rows;
  rows.reserve(made.size());
  for (const MadeEntry& entry : made) {
    const uint32_t path_index = intern(entry.path);
    const uint32_t at = static_cast<uint32_t>(payload.size());
    payload.insert(payload.end(), entry.bytes.begin(), entry.bytes.end());
    rows.push_back({path_index, kFbrbActiveEntry, at, static_cast<uint32_t>(entry.bytes.size()), 0, type_index});
  }
  if (!WriteOverlayArchive(out, strings, payload, rows, error)) return false;
  WriteAll(stamp_file, stamp.data(), stamp.size());
  REXLOG_INFO("[Armory] Vietnam armory: {} team definitions from '{}' and '{}'", made.size(), Utf8(skeleton_path),
              Utf8(nam_path));
  return true;
}

// The kits that a team document names.
std::vector<std::string> TeamKits(const DbxDocument& document) {
  std::vector<std::string> out;
  const uint32_t instance = DbxTeamInstance(document);
  if (instance == std::numeric_limits<uint32_t>::max()) return out;
  const uint32_t kits = DbxFieldIndex(document, document.nodes[instance], "Kits");
  if (kits == std::numeric_limits<uint32_t>::max()) return out;
  if (const auto* rows = std::get_if<DbxContainerValue>(&document.nodes[kits].value)) {
    for (const uint32_t child : rows->children) {
      if (child < document.nodes.size()) out.push_back(DbxAttrText(document, document.nodes[child], "ref"));
    }
  }
  return out;
}

// armory_files: one for a game's own set; for "all" one for each DLC of mix, behind the BC2 teams.
bool BuildOverlay(const std::string& id, const std::string& level, const std::vector<fs::path>& armory_files, uint32_t mix_of,
                  fs::path& result, std::string& error) {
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
  std::vector<size_t> armory_slots;
  size_t dlc_slot = kNoSlot, disc_slot = kNoSlot, nam_slot = kNoSlot;
  const std::string target_prefix = "levels/" + level_lower + "/";
  const fs::path disc = PackageFile(g_packages, "levels/mp_common/level-00.fbrb",
                                    g_game_root / "dist" / "xenon" / "levels" / "mp_common" / "level-00.fbrb");
  const fs::path dlc = PackageFile(g_packages, "levels/mp2_common/level-00.fbrb",
                                   g_packages.manifest_dlc && !g_packages.manifest_path.empty()
                                       ? g_packages.manifest_path.parent_path() / "levels" / "mp2_common" / "level-00.fbrb"
                                       : fs::path{});
  for (const fs::path& path : TargetBundles(level_lower, dlc, disc)) {
    target_slots.push_back(add_slot(path, Role::kTarget, target_prefix));
  }
  for (const fs::path& file : armory_files) armory_slots.push_back(add_slot(file, Role::kArmory, {}));
  for (const NamedBundle& bundle : DonorBundles(id, level)) {
    if (id == "all" && !(mix_of & (bundle.id.starts_with("bfbc1_") ? 1u : 2u))) continue;
    donor_slots.push_back(add_slot(bundle.path, Role::kDonor, "levels/" + bundle.id + "/"));
  }
  for (const NamedBundle& bundle : BaseDonorBundles(g_game_root, g_packages)) {
    base_donor_slots.push_back(add_slot(bundle.path, Role::kBaseDonor, "levels/" + bundle.id + "/"));
  }
  const auto common_slot = [&](const fs::path& path, Role role) {
    if (path.empty()) return kNoSlot;
    for (size_t index : target_slots) {
      if (slots[index].path == path) return index;
    }
    return add_slot(path, role, {});
  };
  disc_slot = common_slot(disc, Role::kDisc);
  dlc_slot = common_slot(dlc, Role::kDlc);
  if (id == "vietnam" || id == "all") nam_slot = common_slot(NamCommonFile(), Role::kNam);
  std::vector<size_t> nam_shader_slots;
  for (const NamedBundle& bundle : NamShaderDonorBundles(id, level)) {
    nam_shader_slots.push_back(add_slot(bundle.path, Role::kShaderDonor, "levels/" + bundle.id + "/"));
  }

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
  mix(id == "all" ? 23 : id == "vietnam" ? 22 : id == "bf1943" ? 21 : 19);
  if (id == "all") mix(mix_of);
  if (level_lower.starts_with("bf1943_")) mix_text("carrier-awake-4");
  mix(target_slots.size());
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
  for (size_t index : armory_slots) {
    if (!slots[index].LoadIndex(error)) return false;
  }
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
  if (nam_slot != kNoSlot && !slots[nam_slot].LoadIndex(error)) {
    REXLOG_WARN("[Armory] cannot read the Vietnam common bundle '{}': {}", Utf8(slots[nam_slot].path), error);
    nam_slot = kNoSlot;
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
  std::vector<size_t> loaded_nam_shader_slots;
  for (size_t index : nam_shader_slots) {
    if (!slots[index].LoadIndex(error)) {
      REXLOG_WARN("[Armory] cannot read Vietnam donor map '{}': {}", Utf8(slots[index].path), error);
      error.clear();
    } else {
      loaded_nam_shader_slots.push_back(index);
    }
  }

  std::unordered_map<std::string, Tracked> target_rows, armory_rows, donor_rows, dlc_rows, disc_rows, nam_rows;
  std::unordered_map<std::string, std::vector<std::string>> stems;
  std::unordered_map<std::string, std::unordered_set<std::string>> alias_rel_sets;
  std::unordered_map<std::string, AliasRef> donor_alias_by_rel, base_alias_by_rel;

  const auto add_normal_rows = [&](size_t index, std::unordered_map<std::string, Tracked>& rows, bool all_rows) {
    const ArchiveSlot& slot = slots[index];
    for (size_t i = 0; i < slot.index.entries.size(); ++i) {
      const FbrbEntry& entry = slot.index.entries[i];
      if (!all_rows && !entry.active) continue;
      const std::string low = LowerText(entry.path);
      rows.emplace(low, Tracked{index, i, entry.active != 0});
      if (entry.active) stems[EntryStem(low)].push_back(low);
    }
  };
  // First row wins, including a deletion that hides a later common bundle's active row.
  for (size_t index : target_slots) {
    add_normal_rows(index, target_rows, true);
  }
  for (size_t index : armory_slots) add_normal_rows(index, armory_rows, false);
  for (size_t index : donor_slots) {
    add_normal_rows(index, donor_rows, false);
  }
  if (dlc_slot != kNoSlot) {
    add_normal_rows(dlc_slot, dlc_rows, false);
  }
  if (disc_slot != kNoSlot) {
    add_normal_rows(disc_slot, disc_rows, false);
  }
  if (nam_slot != kNoSlot) {
    add_normal_rows(nam_slot, nam_rows, false);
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
  for (size_t index : armory_slots) add_aliases(index, nullptr);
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
    bool record = true;
  };
  std::unordered_map<std::string, AliasRef> overlay;
  std::unordered_map<std::string, std::vector<uint8_t>> overlay_data;
  std::vector<std::vector<PendingEntry>> pending(slots.size());
  std::deque<std::string> todo;
  if (id == "maps") {
    for (size_t index : target_slots) {
      for (const FbrbEntry& entry : slots[index].index.entries) {
        if (!entry.active) continue;
        const std::string low = LowerText(entry.path);
        if (Repair1943Path(id, low)) todo.push_back(EntryStem(low));
      }
    }
  } else {
    for (size_t index : armory_slots) {
      for (const FbrbEntry& entry : slots[index].index.entries) {
        const std::string low = LowerText(entry.path);
        if (entry.active && low != kArmoryPrograms) todo.push_back(EntryStem(low));
      }
    }
    // The armory bundles hold no persistence tables, so the game would fall back to the older
    // common bundle that lacks the Vietnam weapon and specialization entries.
    todo.push_back("persistence/weapons");
    todo.push_back("persistence/specializations");
  }
  // The combined soldier trees use the common locomotion clips even
  // when a weapon bundle only refers to them through a runtime transition.
  // Keep complete clip pairs in the first-mounted archive. Avoid pulling
  // in stand-alone weapon delta definitions from another game.
  std::unordered_map<std::string, Tracked> movement;
  if (id == "all") {
    const auto common = [&](const std::string& key) -> const Tracked* {
      for (const auto* rows : {&target_rows, &dlc_rows, &disc_rows}) {
        const auto it = rows->find(key);
        if (it != rows->end() && it->second.active) return &it->second;
      }
      return nullptr;
    };
    for (const auto& entry : stems) {
      const auto& stem = entry.first;
      if (!stem.starts_with("characters/animations/")) continue;
      const auto clip = std::string_view(stem).substr(stem.rfind('/') + 1);
      if (clip.find("sprint") == clip.npos && clip.find("swim") == clip.npos && !clip.starts_with("run")) continue;
      const auto* definition = common(stem + ".dbx");
      const auto* resource = common(stem + ".res");
      if (!definition || !resource) continue;
      movement.emplace(stem + ".dbx", *definition);
      movement.emplace(stem + ".res", *resource);
      todo.push_back(stem);
    }
    REXLOG_INFO("[Armory] {} common movement clips for '{}'", movement.size() / 2, level);
  }
  std::unordered_set<std::string> seen_stems, seen_alias, processed;

  const auto pick_tracked = [](const Tracked& t, bool needs_overlay) {
    return Picked{t.slot, t.entry, t.active, needs_overlay};
  };
  const auto choose_path = [&](const std::string& name_low) -> Picked {
    if (const auto clip = movement.find(name_low); clip != movement.end()) return pick_tracked(clip->second, true);
    if (name_low == "persistence/weapons.dbx" || name_low == "persistence/specializations.dbx") {
      if (const auto n = nam_rows.find(name_low); n != nam_rows.end() && n->second.active) return pick_tracked(n->second, true);
      if (const auto d = dlc_rows.find(name_low); d != dlc_rows.end() && d->second.active) return pick_tracked(d->second, true);
      if (const auto d = disc_rows.find(name_low); d != disc_rows.end() && d->second.active) return pick_tracked(d->second, true);
      return {};
    }
    if (name_low.starts_with("objects/teams/")) {
      if (const auto a = armory_rows.find(name_low); a != armory_rows.end()) return pick_tracked(a->second, true);
    }
    if (const auto t = target_rows.find(name_low); t != target_rows.end() && t->second.active) {
      return pick_tracked(t->second, Repair1943Path(id, name_low));
    }
    for (const auto* rows : {&armory_rows, &nam_rows, &donor_rows, &dlc_rows, &disc_rows}) {
      if (const auto it = rows->find(name_low); it != rows->end()) return pick_tracked(it->second, true);
    }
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
  // Each DLC's file names its own kits in every team's document. The first file's document is the one that is used; it
  // gets the others' kits too, so that an army keeps its own soldiers (Bad Company's third one is not the Russians).
  std::unordered_map<std::string, std::vector<std::string>> team_kits;
  if (id == "all") {
    for (size_t index : armory_slots) {
      if (!ensure_payload(index, error)) return false;
      const ArchiveSlot& slot = slots[index];
      for (const FbrbEntry& entry : slot.index.entries) {
        const std::string low = LowerText(entry.path);
        if (!entry.active || !low.starts_with("objects/teams/") || !low.ends_with(".dbx")) continue;
        DbxDocument document;
        if (uint64_t(entry.payload_offset) + entry.payload_size > slot.payload.size() ||
            !ParseDbx(std::span<const uint8_t>(slot.payload.data() + entry.payload_offset, entry.payload_size), document, error)) {
          error = "cannot read '" + entry.path + "' from '" + Utf8(slot.path) + "'";
          return false;
        }
        std::vector<std::string>& kits = team_kits[low];
        for (std::string& kit : TeamKits(document)) kits.push_back(std::move(kit));
      }
    }
  }
  std::unordered_set<std::string> meshes;
  const auto enqueue_entry = [&](const Picked& chosen, const std::string& stem_context, const std::string& out_key,
                                 const std::string& out_path, bool record) {
    if (!chosen.active || chosen.slot == kNoSlot) return;
    if (!processed.insert(out_key).second) return;
    const FbrbEntry& entry = slots[chosen.slot].index.entries[chosen.entry];
    const auto& type = entry.resource_type;
    if (type == "MeshData" || type == "SkinnedMeshSet" || type == "RigidMeshSet") {
      std::string owner;
      meshes.insert(MeshOwner(stem_context, owner) ? owner : stem_context);
    }
    if (!record) {
      const std::string path_low = LowerText(entry.path);
      if (IsPlainResource(entry.resource_type)) return;
      if (!path_low.ends_with(".dbx") && !path_low.ends_with(".res")) return;
      if (!path_low.starts_with("objects/weapons/") && !path_low.starts_with("objects/soldiers/") &&
          !path_low.starts_with("characters/")) {
        return;
      }
    }
    pending[chosen.slot].push_back(PendingEntry{chosen.entry, stem_context, out_key, out_path, record});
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
      if (item.record) {
        overlay.emplace(item.out_key, AliasRef{index, item.entry, item.out_path});
        overlay_data.emplace(item.out_key, std::vector<uint8_t>(data, data + size));
      }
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
        bool fixed_any = false;
        if (path_low.find("/bf1943/") != std::string::npos) {
          fixed_any |= Repair1943WeaponIds(document);
          fixed_any |= Repair1943SoldierUnlocks(document);
        }
        if (id == "all" && path_low.starts_with("objects/teams/")) {
          fixed_any |= ExpandAllTeamKits(document, team_kits[path_low], mix_of);
        }
        if (fixed_any) {
          std::vector<uint8_t> fixed;
          std::string write_error;
          if (!WriteDbx(document, fixed, write_error)) {
            build_error = "cannot rewrite '" + entry.path + "' from '" + Utf8(slot.path) + "': " + write_error;
            return false;
          }
          if (item.record) overlay_data[item.out_key] = std::move(fixed);
        }
        for (size_t node_index = 0; node_index < document.nodes.size(); ++node_index) {
          const DbxNode& node = document.nodes[node_index];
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

  std::unordered_set<std::string> texture_stems;
  const auto add_shaders = [&] {
    // First-person meshes stream from async/weapon, but their shaders live in the family's level database.
    meshes.insert("objects/weapons/handheld");
    const std::string db_key = "levels/" + level_lower + "/shaders/single.res";
    size_t target_db_slot = kNoSlot, target_db_entry = kNoSlot;
    if (const auto found = target_rows.find(db_key); found != target_rows.end() && found->second.active) {
      target_db_slot = found->second.slot;
      target_db_entry = found->second.entry;
    }
    if (target_db_slot == kNoSlot) {
      for (size_t index : target_slots) {
        const ArchiveSlot& slot = slots[index];
        for (size_t entry = 0; entry < slot.index.entries.size(); ++entry) {
          const FbrbEntry& candidate = slot.index.entries[entry];
          if (candidate.active && LowerText(candidate.path) == db_key) {
            target_db_slot = index;
            target_db_entry = entry;
            break;
          }
        }
        if (target_db_slot != kNoSlot) break;
      }
    }
    std::vector<size_t> db_slots, db_entries;
    if (target_db_slot != kNoSlot) {
      db_slots.push_back(target_db_slot);
      db_entries.push_back(target_db_entry);
    }
    const auto slot_id = [&](size_t index) -> std::string {
      const std::string& prefix = slots[index].alias_prefix;
      if (prefix.size() > 8 && prefix.starts_with("levels/") && prefix.ends_with("/")) {
        return prefix.substr(7, prefix.size() - 8);
      }
      return {};
    };
    const auto find_donor = [&](std::string_view wanted, std::string_view family, bool any) -> size_t {
      for (size_t index : donor_slots) {
        const std::string name = slot_id(index);
        if (name == std::string(wanted)) return index;
      }
      if (!any) return kNoSlot;
      for (size_t index : donor_slots) {
        if (slot_id(index).starts_with(family)) return index;
      }
      return kNoSlot;
    };
    const auto add_db_slot = [&](size_t index) {
      if (index == kNoSlot || !slots[index].have_index) return;
      if (std::find(db_slots.begin(), db_slots.end(), index) != db_slots.end()) return;
      if (target_db_slot != kNoSlot &&
          LowerText(Utf8(slots[index].path.lexically_normal())) ==
              LowerText(Utf8(slots[target_db_slot].path.lexically_normal()))) {
        return;
      }
      const std::string path_low = slots[index].alias_prefix + "shaders/single.res";
      const ArchiveSlot& slot = slots[index];
      for (size_t entry = 0; entry < slot.index.entries.size(); ++entry) {
        const FbrbEntry& candidate = slot.index.entries[entry];
        if (candidate.active && LowerText(candidate.path) == path_low) {
          db_slots.push_back(index);
          db_entries.push_back(entry);
          return;
        }
      }
    };
    if (id == "bc1" || id == "all") {
      if (level_lower != "bfbc1_final_ignition") {
        add_db_slot(find_donor("bfbc1_final_ignition", "bfbc1_", false));
      }
      if (level_lower != "bfbc1_ascension") {
        add_db_slot(find_donor("bfbc1_ascension", "bfbc1_", false));
      }
      bool any = false;
      for (size_t index : donor_slots) {
        if (!slot_id(index).starts_with("bfbc1_")) continue;
        if (std::find(db_slots.begin(), db_slots.end(), index) != db_slots.end()) any = true;
      }
      if (!any) add_db_slot(find_donor("", "bfbc1_", true));
    }
    if (id == "bf1943" || id == "all") {
      if (level_lower != "bf1943_coral_sea") {
        size_t coral = find_donor("bf1943_coral_sea", "bf1943_", false);
        if (coral == kNoSlot) coral = find_donor("", "bf1943_", true);
        add_db_slot(coral);
      }
    }
    if (id == "bf3" || id == "all") {
      for (size_t index : armory_slots) {
        const ArchiveSlot& slot = slots[index];
        for (size_t entry = 0; entry < slot.index.entries.size(); ++entry) {
          const FbrbEntry& candidate = slot.index.entries[entry];
          if (!candidate.active || LowerText(candidate.path) != kArmoryPrograms) continue;
          db_slots.push_back(index);
          db_entries.push_back(entry);
          break;
        }
      }
    }
    if (id == "bc2" || id == "bc1" || id == "bf3" || id == "all") {
      for (size_t index : base_donor_slots) {
        const size_t before = db_slots.size();
        add_db_slot(index);
        if (db_slots.size() != before || (target_db_slot != kNoSlot && slots[index].path == slots[target_db_slot].path)) break;
      }
    }
    for (size_t index : loaded_nam_shader_slots) add_db_slot(index);
    if (db_slots.empty()) {
      error = "no shader database found for the selected meshes";
      return false;
    }
    std::vector<std::vector<uint8_t>> db_bytes;
    db_bytes.reserve(db_slots.size());
    for (size_t i = 0; i < db_slots.size(); ++i) {
      const size_t index = db_slots[i];
      if (!ensure_payload(index, error)) return false;
      const ArchiveSlot& slot = slots[index];
      const FbrbEntry& entry = slot.index.entries[db_entries[i]];
      if (!entry.payload_size || uint64_t(entry.payload_offset) + entry.payload_size > slot.payload.size()) {
        error = "invalid shader database payload in '" + Utf8(slot.path) + "'";
        return false;
      }
      const auto begin = slot.payload.begin() + entry.payload_offset;
      db_bytes.emplace_back(begin, begin + entry.payload_size);
      release_slot_payload(index);
    }
    std::span<const uint8_t> base;
    if (target_db_slot != kNoSlot) base = db_bytes.front();
    std::vector<std::span<const uint8_t>> donors;
    for (size_t i = base.empty() ? 0 : 1; i < db_bytes.size(); ++i) donors.emplace_back(db_bytes[i]);
    std::vector<uint8_t> merged_db;
    std::unordered_set<std::string> paths;
    if (!MergeXenonShaderDatabases(base, donors, meshes, merged_db, paths, error)) return false;
    for (const std::string& path : paths) texture_stems.insert(EntryStem(path));
    if (merged_db.empty()) return true;
    const std::string out_path = target_db_slot != kNoSlot
        ? slots[target_db_slot].index.entries[target_db_entry].path
        : ("Levels/" + level + "/Shaders/Single.res");
    overlay[db_key] = AliasRef{db_slots.front(), db_entries.front(), out_path};
    overlay_data[db_key] = std::move(merged_db);
    REXLOG_INFO("[Armory] '{}' for '{}': merged {} shader databases ({:.1f} MB) for {} meshes, {} shader textures to check",
                id, level, db_slots.size(), double(overlay_data[db_key].size()) / (1024.0 * 1024.0),
                meshes.size(), texture_stems.size());
    return true;
  };

  bool need_shaders = id != "maps";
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
            const bool repair = Repair1943Path(id, out_low);
            const Picked chosen = pick_tracked(target->second, repair);
            const std::string out_path = slots[chosen.slot].index.entries[chosen.entry].path;
            enqueue_entry(chosen, stem, out_low, out_path, repair);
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
    if (next_slot == kNoSlot) {
      if (!need_shaders) break;
      need_shaders = false;
      if (!add_shaders()) return false;
      for (const std::string& stem : texture_stems) {
        const std::string key = stem + ".res";
        if (processed.contains(key)) continue;
        const Picked chosen = choose_path(key);
        if (chosen.slot == kNoSlot || !chosen.overlay) continue;
        const FbrbEntry& entry = slots[chosen.slot].index.entries[chosen.entry];
        if (entry.resource_type == "XenonTexture") enqueue_entry(chosen, stem, key, entry.path, true);
      }
      continue;
    }
    if (!process_slot(next_slot)) {
      error = build_error;
      return false;
    }
  }

  // Converted wave definitions can still ask for loose files that were never
  // shipped. Preserve their GUID, classification and name. Pair the replacement
  // samples with their own duration and resident loading flags.
  const auto fallback_wave = [&](const std::string& stem, const std::string& donor) {
    const auto db = stem + ".dbx", res = stem + ".res";
    if (choose_path(res).active || overlay.contains(res)) return;
    const auto original = choose_path(db);
    if (!original.active || (!overlay.contains(db) && !target_rows.contains(db))) return;
    Picked source, sample;
    for (const auto* rows : {&disc_rows, &nam_rows, &dlc_rows}) {
      const auto def = rows->find(donor + ".dbx"), wave = rows->find(donor + ".res");
      if (def == rows->end() || wave == rows->end() || def->second.slot != wave->second.slot) continue;
      source = pick_tracked(def->second, true);
      sample = pick_tracked(wave->second, true);
      break;
    }
    if (!source.active || !sample.active) return;
    std::string why;
    const auto read = [&](Picked row, DbxDocument& doc) {
      if (!ensure_payload(row.slot, why)) return false;
      const auto& slot = slots[row.slot];
      const auto& e = slot.index.entries[row.entry];
      if (uint64_t(e.payload_offset) + e.payload_size > slot.payload.size()) return false;
      return ParseDbx(std::span<const uint8_t>(slot.payload.data() + e.payload_offset, e.payload_size), doc, why);
    };
    DbxDocument dest, src;
    if (!read(original, dest) || !read(source, src)) return;
    const auto to = DbxInstanceOfType(dest, "Audio.WaveAsset"), from = DbxInstanceOfType(src, "Audio.WaveAsset");
    if (to >= dest.nodes.size() || from >= src.nodes.size()) return;
    for (const char* field : {"IsOnDemand", "IsStreaming", "LengthInSeconds"}) {
      const auto a = DbxFieldIndex(dest, dest.nodes[to], field), b = DbxFieldIndex(src, src.nodes[from], field);
      if (a >= dest.nodes.size() || b >= src.nodes.size()) return;
      const auto& value = src.nodes[b].value;
      if (value.index() != dest.nodes[a].value.index()) return;
      if (const auto* flag = std::get_if<DbxByteValue>(&value)) {
        if (flag->value) return;
      } else if (!std::holds_alternative<DbxNumericArrayValue>(value)) return;
      dest.nodes[a].value = value;
    }
    const auto& slot = slots[sample.slot];
    const auto& wave = slot.index.entries[sample.entry];
    if (LowerText(wave.resource_type) != "wave" || !wave.payload_size ||
        uint64_t(wave.payload_offset) + wave.payload_size > slot.payload.size()) return;
    std::vector<uint8_t> bytes;
    if (!WriteDbx(dest, bytes, why)) return;
    const auto& path = slots[original.slot].index.entries[original.entry].path;
    overlay[db] = AliasRef{original.slot, original.entry, path};
    overlay[res] = AliasRef{sample.slot, sample.entry, path.substr(0, path.size() - 4) + ".res"};
    overlay_data[db] = std::move(bytes);
    const auto* start = slot.payload.data() + wave.payload_offset;
    overlay_data[res].assign(start, start + wave.payload_size);
    REXLOG_INFO("[Armory] Missing wave '{}' replaced with '{}'", stem, donor);
  };
  if (id == "all" || id == "bf1943" || id == "vietnam") {
    for (int i = 1; i <= 10; ++i) {
      const std::string suffix = (i < 10 ? "0" : "") + std::to_string(i) + "_wave";
      fallback_wave("sound/beach_sfx/bulletcraft/shells/bsfx_bc_30shelldrop_dirt_" + suffix,
                    "sound/maoism/shell_casings/50cal/dirt/shell_casing_50cal_dirt_" + suffix);
    }
    fallback_wave("sound/explosions/particle_tails_2/ceramic/ceramic_particle_tail_l_04_wave",
                  "sound/explosions/particle_tails_2/ceramic/ceramic_particle_tail_s_04_wave");
  }

  // These belong to the destination level, regardless of the selected kits.
  // Copy just the repaired DBX, without importing the level's dependency tree.
  if (level_lower.starts_with("bf1943_")) {
    const auto repair = [&](const std::string& key, bool boats) {
      const auto found = target_rows.find(key);
      if (found == target_rows.end() || !found->second.active) return;
      const auto& row = found->second;
      const auto& slot = slots[row.slot];
      const auto& entry = slot.index.entries[row.entry];
      DbxDocument doc;
      std::string why;
      if (!ensure_payload(row.slot, why) ||
          uint64_t(entry.payload_offset) + entry.payload_size > slot.payload.size() ||
          !ParseDbx(std::span<const uint8_t>(slot.payload.data() + entry.payload_offset, entry.payload_size), doc, why)) {
        REXLOG_WARN("[Armory] Cannot read vehicle data '{}': {}", key, why);
        return;
      }
      // The rack disappears under a stationary hull. Keep the LCVP
      // simulating gravity even when the driver hasn't touched the throttle.
      const bool hull = key.ends_with("/lcvp-landingcraft.dbx");
      int changes = 0;
      if (hull) {
        for (auto& node : doc.nodes) {
          if (DbxAttrText(doc, node, "name") != "UseStandStillSleep") continue;
          if (auto* flag = std::get_if<DbxByteValue>(&node.value); flag && flag->value) {
            flag->value = 0;
            ++changes;
          }
        }
      } else {
        changes = boats ? RepairBoatLaunch(doc) : int(RepairTankCoax(doc));
      }
      if (!changes) return;
      std::vector<uint8_t> bytes;
      if (!WriteDbx(doc, bytes, why)) {
        REXLOG_WARN("[Armory] Cannot write vehicle data '{}': {}", key, why);
        return;
      }
      overlay[key] = AliasRef{row.slot, row.entry, entry.path};
      overlay_data[key] = std::move(bytes);
      REXLOG_INFO("[Armory] {}: repaired {} {} in {}", level, changes, hull ? "LCVP sleep setting" : boats ? "carrier launches" : "coax binding", key);
    };
    repair("objects/vehicles/beach/m4-sherman/m4-sherman_coax-mg_firing.dbx", false);
    repair("objects/vehicles/beach/type97-chiha/type97-chiha_coax-mg_firing.dbx", false);
    if (level_lower == "bf1943_wake_island_s" || level_lower == "bf1943_iwo_jima_s") {
      repair("levels/" + level_lower + ".dbx", true);
      repair("objects/vehicles/beach/lcvp-landingcraft/lcvp-landingcraft.dbx", false);
    }
  }

  // What a level's things are made of is a list in the level itself, and Vietnam's has five names that no other map
  // knows. A name that is not in the list is "Default": the flamethrower's fire then did its 200 a second and the 100 of
  // each drop to walls and houses too, and a head was as good as an arm. The medkit's material does to everything what
  // the fire's does on Vietnam's own maps: whole damage to soldiers, none to walls, trees and vehicles, no marks.
  if ((id == "all" || id == "vietnam") && !level_lower.starts_with("nam_")) {
    static constexpr std::pair<std::string_view, std::string_view> kMadeOf[] = {
        {"firebullets", "MedKit"},          {"small_explosion_fire", "MedKit"},      {"bullet_vietnam_sniper", "Bullet"},
        {"soldierbody_vietnam", "SoldierBody"}, {"soldierhead_vietnam", "SoldierHead"}};
    int documents = 0, names = 0;
    for (auto& [key, data] : overlay_data) {
      if (!key.ends_with(".dbx")) continue;
      const std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
      if (text.find("_Vietnam") == text.npos && text.find("_vietnam") == text.npos && text.find("ireBullets") == text.npos &&
          text.find("explosion_fire") == text.npos) continue;
      DbxDocument doc;
      std::string why;
      if (!ParseDbx(std::span<const uint8_t>(data), doc, why)) continue;
      int changes = 0;
      for (size_t i = 0; i < doc.nodes.size(); ++i) {
        if (DbxAttrText(doc, doc.nodes[i], "name") != "Material") continue;
        const std::string made_of = LowerText(DbxNodeText(doc, doc.nodes[i]));
        for (const auto& [from, to] : kMadeOf) {
          if (made_of != from) continue;
          const uint32_t string = InternDbxString(doc, to);
          std::get<DbxTextValue>(doc.nodes[i].value).string_index = string;
          ++changes;
          break;
        }
      }
      std::vector<uint8_t> bytes;
      if (!changes || !WriteDbx(doc, bytes, why)) continue;
      data = std::move(bytes);
      ++documents;
      names += changes;
    }
    REXLOG_INFO("[Armory] {}: {} of Vietnam's own materials in {} files are this map's now", level, names, documents);
  }

  if (overlay.empty()) {
    const fs::path empty_file = folder / name;
    if (!WriteOverlayArchive(empty_file, {}, {}, {}, error)) return false;
    result = empty_file;
    return true;
  }

  for (size_t i = 0; i < slots.size(); ++i) release_slot_payload(i);

  std::vector<std::vector<uint8_t>*> imported_textures;
  size_t texture_bytes = 0;
  for (const auto& [key, ref] : overlay) {
    const auto& entry = slots[ref.slot].index.entries[ref.entry];
    if (entry.resource_type != "XenonTexture" || !texture_stems.contains(EntryStem(key))) continue;
    auto& bytes = overlay_data.at(key);
    texture_bytes += bytes.size();
    if (entry.alternate_size == entry.payload_size) imported_textures.push_back(&bytes);
  }
  const size_t initial_bytes = texture_bytes;
  // The guest's physical heap also has to hold the native level and the weapon streamed at spawn.
  constexpr size_t kImportedTextureBudget = 24 * 1024 * 1024;
  for (uint32_t dimension : {512u, 256u}) {
    if (texture_bytes <= kImportedTextureBudget) break;
    for (auto* bytes : imported_textures) {
      const size_t before = bytes->size();
      if (TrimXenonTextureMips(*bytes, dimension)) texture_bytes -= before - bytes->size();
    }
  }
  if (initial_bytes) {
    REXLOG_INFO("[Armory] '{}' for '{}': imported shader textures {:.1f} MB, retained {:.1f} MB", id, level,
                double(initial_bytes) / (1024.0 * 1024.0), double(texture_bytes) / (1024.0 * 1024.0));
  }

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
    const uint32_t size = static_cast<uint32_t>(bytes.size());
    const uint32_t alternate = entry.alternate_size == entry.payload_size ? size : entry.alternate_size;
    rows.push_back({path_index, kFbrbActiveEntry, path_offset, size, alternate, type_index});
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
  std::scoped_lock lock(g_mutex, g_build_mutex);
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
  const std::string made = map_packs::WithPackTargets(WithArmory(manifest));
  if (!WriteAll(g_cache / kManifestFile, made.data(), made.size())) {
    REXLOG_ERROR("[Armory] cannot write '{}'", Utf8(g_cache / kManifestFile));
    return;
  }
  // Only the active package's own drive: a package.mft on another DLC drive makes Default.xex pick that drive.
  const std::string manifest_drive = packages.manifest_dlc ? "DLC00000002" : "GAME";
  link(manifest_drive + ":\\package.mft", std::string(kManifestFile));
  REXLOG_INFO("[Armory] the game reads '{}' with the armory bundle first in every level", Utf8(g_cache / kManifestFile));
}

namespace {

// What a DLC's file says to the game: its documents. Pictures, meshes and shaders may differ between two PCs.
uint32_t DocumentsOf(const fs::path& file) {
  static std::map<std::string, std::pair<std::string, uint32_t>> known;
  const std::string key = Utf8(file), stamp = FileStamp(file);
  if (const auto it = known.find(key); it != known.end() && it->second.first == stamp) return it->second.second;
  uint32_t hash = 2166136261u;
  const auto mix = [&hash](const uint8_t* data, size_t size) {
    for (size_t i = 0; i < size; ++i) hash = (hash ^ data[i]) * 16777619u;
  };
  FbrbArchive archive;
  std::vector<uint8_t> payload;
  std::string error;
  if (!ReadFbrbArchiveIndex(file, archive, error) || !ReadFbrbPayload(archive, archive.uncompressed_payload_size, payload, error)) {
    REXLOG_WARN("[Armory] cannot read '{}': {}", key, error);
    return 0;
  }
  for (const FbrbEntry& entry : archive.entries) {
    const std::string low = LowerText(entry.path);
    if (!entry.active || !low.ends_with(".dbx") || uint64_t(entry.payload_offset) + entry.payload_size > payload.size()) continue;
    mix(reinterpret_cast<const uint8_t*>(low.data()), low.size());
    mix(payload.data() + entry.payload_offset, entry.payload_size);
  }
  known[key] = {stamp, hash};
  return hash;
}

uint32_t DlcsOf(std::string_view id) {
  if (id == "all") return InstalledDlcs();
  for (const Dlc& dlc : kDlcs) {
    if (id == dlc.set) return Installed(dlc) ? dlc.bit : 0;
  }
  return 0;
}

std::string ContentsOf(uint32_t mix) {
  uint32_t hash = 2166136261u;
  for (const Dlc& dlc : kDlcs) {
    if (mix & dlc.bit) hash = (hash ^ DocumentsOf(FindArmoryFile(dlc.set))) * 16777619u;
  }
  char text[24];
  std::snprintf(text, sizeof(text), "%x.%08x", mix, hash);
  return text;
}

std::string NamesOf(uint32_t mix) {
  std::string out;
  for (const Dlc& dlc : kDlcs) {
    if (!(mix & dlc.bit)) continue;
    mix &= ~dlc.bit;
    if (!out.empty()) out += mix ? ", " : " and ";
    out += dlc.name;
  }
  return out;
}

}  // namespace

bool Available(std::string_view id) {
  if (id != "bc1" && id != "bf1943" && id != "bf3" && id != "all" && id != "vietnam") return true;
  std::lock_guard lock(g_build_mutex);
  if (g_cache.empty()) return true;
  if (id == "vietnam") return !(FindArmoryFile("bc2").empty() && FindArmoryFile("all").empty()) && !NamCommonFile().empty();
  return DlcsOf(id) != 0;
}

std::string Contents(std::string_view id) {
  std::lock_guard lock(g_build_mutex);
  const uint32_t mix = g_cache.empty() ? 0 : DlcsOf(id);
  return mix ? ContentsOf(mix) : std::string();
}

std::string WhyNot(std::string_view id, std::string_view contents) {
  if (contents.empty()) {
    return Available(id) ? std::string() : "This match uses weapons of a map pack that you do not have. Install the host's map packs on the Game files page.";
  }
  std::lock_guard lock(g_build_mutex);
  if (g_cache.empty()) return {};
  const uint32_t mix = static_cast<uint32_t>(std::strtoul(std::string(contents.substr(0, contents.find('.'))).c_str(), nullptr, 16)) & 7u;
  if (const uint32_t missing = mix & ~InstalledDlcs()) {
    return "This match uses the weapons of " + NamesOf(missing) + ". Install the map pack" + (missing & (missing - 1) ? "s" : "") +
           " of " + NamesOf(missing) + " on the Game files page to join it.";
  }
  if (mix && ContentsOf(mix) != contents) {
    return "Your map pack" + std::string(mix & (mix - 1) ? "s" : "") + " of " + NamesOf(mix) +
           " and the host's are not the same version, so the weapons do not match. Both of you need the same.";
  }
  return {};
}

void Limit(std::string_view contents) {
  const uint32_t mix = static_cast<uint32_t>(std::strtoul(std::string(contents.substr(0, contents.find('.'))).c_str(), nullptr, 16)) & 7u;
  if (g_mix.exchange(mix) == mix) return;
  std::lock_guard lock(g_mutex);
  if (g_current == "all") g_level.clear();  // the next Select makes it again
}

std::optional<Selection> Prepare(std::string_view id, std::string_view level) {
  if (id != "bc2" && id != "bc1" && id != "bf1943" && id != "bf3" && id != "all" && id != "vietnam") id = "maps";
  Selection next{std::string(id), std::string(level), {}};
  if (id == "maps" && kits::SetForLevel("maps", level) != "bf1943") return next;

  std::lock_guard lock(g_build_mutex);
  if (g_cache.empty()) return std::nullopt;
  std::vector<fs::path> armory_files;
  uint32_t mix = 0;
  std::string error;
  if (id == "vietnam") {
    if (!EnsureVietnamArmory(error)) {
      REXLOG_WARN("[Armory] cannot prepare the Vietnam kits ({})", error);
      return std::nullopt;
    }
    armory_files = {SyntheticVietnamFile()};
  } else if (id == "maps") {
    armory_files = {EmptyArmoryFile()};
  } else if (id == "all") {
    mix = InstalledDlcs();
    if (const uint32_t theirs = g_mix.load()) {
      if (const uint32_t missing = theirs & ~mix) {
        REXLOG_WARN("[Armory] the match has the weapons of {}, which are not installed", NamesOf(missing));
        return std::nullopt;
      }
      mix = theirs;
    }
    if (mix) {
      armory_files = AllArmoryFiles(mix);
      REXLOG_INFO("[Armory] all of them: Bad Company 2, Vietnam, {}", NamesOf(mix));
    }
  } else if (const fs::path file = FindArmoryFile(id); !file.empty()) {
    armory_files = {file};
  }
  if (armory_files.empty()) {
    if (id == "bc2") {
      if (kits::SetForLevel("maps", level) != "bf1943") return next;
      if (!BuildOverlay("maps", next.level, {EmptyArmoryFile()}, 0, next.overlay, error))
        REXLOG_WARN("[Armory] Cannot prepare BF1943 vehicle fixes for '{}': {}", level, error);
      return next;
    }
    REXLOG_WARN("[Armory] '{}' has no armory file in the installed map packs", id);
    return std::nullopt;
  }
  if (level.empty()) {
    if (armory_files.size() == 1) next.overlay = armory_files.front();  // "all" is put together when the level is known
  } else if (!BuildOverlay(next.id, next.level, armory_files, mix, next.overlay, error)) {
    REXLOG_WARN("[Armory] cannot prepare '{}' for '{}' ({})", id, level, error);
    return std::nullopt;
  }
  return next;
}

bool Select(const Selection& next) {
  std::lock_guard lock(g_mutex);
  if (g_cache.empty()) return false;
  const bool ok = next.overlay.empty() ? WriteEmpty() : WriteOverlayCopy(next.overlay);
  if (!ok && !next.overlay.empty()) WriteEmpty();
  g_current = ok ? next.id : "maps";
  g_level = ok ? LowerText(next.level) : std::string();
  GetUiBridge().kit_set.store(kits::SetNumber(g_current), std::memory_order_relaxed);
  if (ok && !next.overlay.empty()) REXLOG_INFO("[Armory] '{}' for '{}' from '{}'", next.id, next.level, Utf8(next.overlay));
  return ok;
}

void Select(std::string_view id, std::string_view level) {
  {
    std::lock_guard lock(g_mutex);
    if (!level.empty() && id == g_current && LowerText(level) == g_level) return;
  }
  const auto next = Prepare(id, level);
  if (next) Select(*next);
  else Select(Selection{"maps", {}, {}});
}

std::string Current() {
  std::lock_guard lock(g_mutex);
  return g_current;
}

}  // namespace bfbc2::armory

#ifdef _WIN32
// Whether the weapons of a level can be had at once: 1, or 0 while they are put together on a thread of its own. The first
// call for a level starts that. Putting them together where a level loads held the whole game for half a minute.
extern "C" __declspec(dllexport) int Bfbc2ArmoryReady(const char* level) {
  using namespace bfbc2::armory;
  static std::mutex lock;
  static std::string wanted;             // the last one that was asked for, with its set
  static std::atomic<bool> working{false};
  const std::string id = Current(), name = level ? std::string(level) : std::string();
  if (id.empty() || name.empty() || (id == "maps" && bfbc2::kits::SetForLevel("maps", name) != "bf1943")) return 1;
  {
    std::lock_guard held(g_mutex);
    if (id == g_current && LowerText(name) == g_level) return 1;
  }
  const std::string key = id + "/" + LowerText(name);
  std::lock_guard held(lock);
  if (working.load()) return 0;
  if (key == wanted) return 1;           // done, or it cannot be done: the level's start says why
  wanted = key;
  working = true;
  std::thread([id, name] {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    try {
      (void)Prepare(id, name);
    } catch (const std::exception& e) {
      REXLOG_ERROR("[Armory] '{}' for '{}' could not be prepared: {}", id, name, e.what());
    }
    working = false;
  }).detach();
  return 0;
}

// The game module rebuilds the overlay on its thread when a level starts; the armory state lives here.
extern "C" __declspec(dllexport) void Bfbc2ArmoryLoadLevel(const char* level) {
  const std::string current = bfbc2::armory::Current();
  const std::string level_name = level ? std::string(level) : std::string();
  if (!current.empty() &&
      (current != "maps" || bfbc2::kits::SetForLevel("maps", level_name) == "bf1943")) {
    bfbc2::armory::Select(current, level_name);
  }
}
#endif
