#include "bfbc2_map_packs.h"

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
#include "bfbc2_json.h"
#include "bfbc2_package_manifest.h"

namespace bfbc2::map_packs {
namespace {

namespace fs = std::filesystem;

constexpr std::array<std::string_view, 4> kBundles = {"level-00.fbrb", "loader-00.fbrb", "terrain-00.fbrb", "ingame-00.fbrb"};
// The announcer and the soldiers' voices. The game asks for the bundle of its language with every map and stops with a
// disc error without one; its own maps have them from the common levels alone.
constexpr std::array<std::string_view, 7> kVoices = {"en", "de", "es", "fr", "it", "pl", "ru"};
constexpr std::string_view kSounds = "streaming_sounds-00.fbrb";
constexpr std::string_view kPictures = "_pictures-00.fbrb";
constexpr std::string_view kMapsDevice = "\\Device\\Bfbc2MapPacks", kListDevice = "\\Device\\Bfbc2MapPackList";
constexpr std::string_view kCleanDevice = "\\Device\\Bfbc2MapClean";
constexpr std::string_view kListName = "GAME:\\map_packs.mft";

std::vector<Map> g_maps;
std::string g_list;
std::map<std::string, std::string> g_pack_targets;
std::mutex g_pack_targets_mutex;
struct MapLink {
  std::string path;      // game:\dist\xenon\levels\<map>\level-00.fbrb
  std::string original;  // its own bundle
  std::string cleaned;   // its own bundle with the common entries the kits name left visible
};
std::vector<MapLink> g_links;
rex::filesystem::IFileSystem* g_files = nullptr;
bool g_base_shown = false;
std::mutex g_links_mutex;

std::string Lower(std::string text) {
  for (char& c : text) c = char(std::tolower(static_cast<unsigned char>(c)));
  return text;
}
std::string Upper(std::string text) {
  for (char& c : text) c = char(std::toupper(static_cast<unsigned char>(c)));
  return text;
}
std::string Utf8(const fs::path& path) {
  const auto text = path.u8string();
  return {text.begin(), text.end()};
}

void PutU32(std::vector<uint8_t>& out, uint32_t value) {
  out.push_back(static_cast<uint8_t>(value >> 24));
  out.push_back(static_cast<uint8_t>(value >> 16));
  out.push_back(static_cast<uint8_t>(value >> 8));
  out.push_back(static_cast<uint8_t>(value));
}

// A custom map's level bundle is a delta over the common levels and uses tombstones to hide the base game's content
// that it does not need. Its own soldiers still work, but the armory teams name the base soldiers and weapons too. Only
// the common entries that the armory's references reach are unmasked; unmasking every entry makes the map load the
// whole base game and runs the guest out of memory.

enum class Layer : uint8_t { kDisc, kDlc, kMap, kArmory };

constexpr size_t kNoSlot = (std::numeric_limits<size_t>::max)();

struct ArchiveSlot {
  fs::path path;
  FbrbArchive index;
  std::vector<uint8_t> payload;
  bool have_index = false;
  bool have_payload = false;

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
};

// The armory files and the common levels below the custom maps, shared by every map's clean bundle.
struct BaseClosure {
  std::deque<ArchiveSlot> slots;
  std::vector<size_t> armory;
  size_t dlc = kNoSlot;
  size_t disc = kNoSlot;
};

bool RegularFile(const fs::path& path) {
  std::error_code ec;
  return !path.empty() && fs::is_regular_file(path, ec);
}

std::string LowerText(std::string_view text) {
  std::string out(text.size(), '\0');
  for (size_t i = 0; i < text.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    out[i] = static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
  }
  return out;
}

std::string_view TrimView(std::string_view text) {
  const auto space = [](unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f'; };
  while (!text.empty() && space(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
  while (!text.empty() && space(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
  return text;
}
std::string SourceKey(std::string_view path) {
  std::string key = Lower(std::string(TrimView(path)));
  std::ranges::replace(key, '\\', '/');
  if (key.starts_with("game:")) key.erase(0, 5);
  while (!key.empty() && key.front() == '/') key.erase(key.begin());
  constexpr std::string_view kDistributionPrefix = "dist/xenon/";
  if (key.starts_with(kDistributionPrefix)) key.erase(0, kDistributionPrefix.size());
  return key;
}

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

// The converter's part_of rules: a mesh or terrain partition belongs to its owning partition.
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

fs::path PackageFile(const EffectivePackageView& packages, std::string_view logical, const fs::path& fallback) {
  if (const EffectivePackageSource* source = packages.Find(logical)) {
    if (RegularFile(source->host_path)) return source->host_path;
  }
  return RegularFile(fallback) ? fallback : fs::path{};
}

bool TargetExists(const EffectivePackageView& packages, const fs::path& game_root, std::string_view target) {
  constexpr std::string_view kGamePrefix = "game:";
  constexpr std::string_view kPackagePrefix = "package:";
  if (target.starts_with(kGamePrefix)) {
    const std::string relative(target.substr(kGamePrefix.size()));
    return RegularFile(game_root / "dist" / "xenon" / fs::path(relative));
  }
  if (target.starts_with(kPackagePrefix)) {
    if (!packages.manifest_dlc || packages.manifest_path.empty()) return false;
    const std::string relative(target.substr(kPackagePrefix.size()));
    return RegularFile(packages.manifest_path.parent_path() / fs::path(relative));
  }
  return false;
}

BaseClosure BuildClosure(const std::vector<Pack>& packs, const EffectivePackageView& packages, const fs::path& game_root) {
  BaseClosure base;
  std::vector<fs::path> armory, all;
  for (const Pack& pack : packs) {
    for (const fs::path& file : pack.armory) {
      if (!RegularFile(file)) continue;
      const std::string key = LowerText(Utf8(file.lexically_normal()));
      if (std::ranges::any_of(armory, [&](const fs::path& other) { return LowerText(Utf8(other.lexically_normal())) == key; })) continue;
      armory.push_back(file);
      if (LowerText(Utf8(file.filename())) == "all-00.fbrb") all.push_back(file);
    }
  }
  // The "all" armory file holds every entry of the other sets and the team documents that name all of them.
  if (!all.empty()) armory = std::move(all);
  std::ranges::sort(armory, [](const fs::path& a, const fs::path& b) { return LowerText(Utf8(a)) < LowerText(Utf8(b)); });
  for (const fs::path& file : armory) {
    ArchiveSlot slot;
    slot.path = file;
    base.armory.push_back(base.slots.size());
    base.slots.push_back(std::move(slot));
  }
  const auto add = [&](const fs::path& file) {
    ArchiveSlot slot;
    slot.path = file;
    base.slots.push_back(std::move(slot));
    return base.slots.size() - 1;
  };
  const fs::path disc = PackageFile(packages, "levels/mp_common/level-00.fbrb",
                                    game_root / "dist" / "xenon" / "levels" / "mp_common" / "level-00.fbrb");
  const fs::path dlc = PackageFile(packages, "levels/mp2_common/level-00.fbrb",
                                   packages.manifest_dlc && !packages.manifest_path.empty()
                                       ? packages.manifest_path.parent_path() / "levels" / "mp2_common" / "level-00.fbrb"
                                       : fs::path{});
  if (!disc.empty()) base.disc = add(disc);
  if (!dlc.empty()) base.dlc = add(dlc);
  return base;
}

struct RestoreSource {
  size_t slot = kNoSlot;
  size_t entry = kNoSlot;
};

// The converter's closure: start at every armory partition and follow DBX references and resource names through the
// effective archive stack (armory over map over mp2_common over mp_common). The base entries this reaches that the map
// tombstones are the ones to restore.
bool ComputeRestorePaths(ArchiveSlot& map_slot, BaseClosure& base, std::unordered_map<std::string, RestoreSource>& restore,
                         uint64_t& restored_bytes, std::string& error) {
  restore.clear();
  restored_bytes = 0;
  error.clear();
  for (size_t index : base.armory) {
    if (!base.slots[index].LoadIndex(error)) return false;
  }
  if (base.dlc != kNoSlot && !base.slots[base.dlc].LoadIndex(error)) return false;
  if (base.disc != kNoSlot && !base.slots[base.disc].LoadIndex(error)) return false;

  struct Item {
    Layer layer;
    size_t slot;
    size_t entry;
  };
  const size_t map_slot_index = base.slots.size();
  std::unordered_map<std::string, Item> effective;
  const auto add_archive = [&](Layer layer, size_t slot, const FbrbArchive& archive) {
    for (size_t i = 0; i < archive.entries.size(); ++i) {
      const FbrbEntry& entry = archive.entries[i];
      if (!entry.active) continue;
      effective[LowerText(entry.path)] = Item{layer, slot, i};
    }
  };
  if (base.disc != kNoSlot) add_archive(Layer::kDisc, base.disc, base.slots[base.disc].index);
  if (base.dlc != kNoSlot) add_archive(Layer::kDlc, base.dlc, base.slots[base.dlc].index);
  add_archive(Layer::kMap, map_slot_index, map_slot.index);
  for (size_t slot : base.armory) add_archive(Layer::kArmory, slot, base.slots[slot].index);

  std::unordered_set<std::string> tombstones;
  for (const FbrbEntry& entry : map_slot.index.entries) {
    if (!entry.active) tombstones.insert(LowerText(entry.path));
  }
  if (tombstones.empty()) return true;

  std::unordered_map<std::string, std::vector<std::string>> stems;
  stems.reserve(effective.size());
  for (const auto& [name, item] : effective) {
    (void)item;
    stems[EntryStem(name)].push_back(name);
  }

  std::unordered_map<std::string, std::unordered_set<std::string>> parts;
  for (const auto& [stem, names] : stems) {
    (void)names;
    std::string owner;
    if (MeshOwner(stem, owner)) parts[owner].insert(stem);
    if (TerrainOwner(stem, owner)) parts[owner].insert(stem);
  }

  std::deque<std::string> todo;
  for (size_t slot : base.armory) {
    for (const FbrbEntry& entry : base.slots[slot].index.entries) {
      if (entry.active) todo.push_back(EntryStem(entry.path));
    }
  }
  std::unordered_set<std::string> seen;
  while (!todo.empty()) {
    std::string stem = std::move(todo.back());
    todo.pop_back();
    if (seen.contains(stem)) continue;
    const auto found_stem = stems.find(stem);
    if (found_stem == stems.end()) continue;
    seen.insert(stem);
    if (const auto found_parts = parts.find(stem); found_parts != parts.end()) {
      for (const std::string& child : found_parts->second) {
        if (!seen.contains(child)) todo.push_back(child);
      }
    }
    for (const std::string& name : found_stem->second) {
      const Item item = effective.find(name)->second;
      ArchiveSlot& slot = item.slot == map_slot_index ? map_slot : base.slots[item.slot];
      const FbrbEntry& entry = slot.index.entries[item.entry];
      if ((item.layer == Layer::kDlc || item.layer == Layer::kDisc) && tombstones.contains(name)) {
        if (restore.emplace(name, RestoreSource{item.slot, item.entry}).second) restored_bytes += entry.payload_size;
      }
      if (!name.ends_with(".dbx") && !name.ends_with(".res")) continue;
      if (!slot.LoadPayload(error)) return false;
      if (uint64_t(entry.payload_offset) + entry.payload_size > slot.payload.size()) {
        error = "the payload of '" + entry.path + "' is outside '" + Utf8(slot.path) + "'";
        return false;
      }
      static constexpr uint8_t kEmptyByte = 0;
      const uint8_t* data = slot.payload.empty() ? &kEmptyByte : slot.payload.data() + entry.payload_offset;
      const size_t size = entry.payload_size;      if (name.ends_with(".dbx")) {
        DbxDocument document;
        std::string parse_error;
        if (!ParseDbx(std::span<const uint8_t>(data, size), document, parse_error)) {
          error = "cannot read '" + entry.path + "' from '" + Utf8(slot.path) + "': " + parse_error;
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
                std::string target = slash == std::string_view::npos ? stem : LowerText(token.substr(0, slash));
                if (!target.empty() && !seen.contains(target)) todo.push_back(std::move(target));
              }
              if (comma == std::string_view::npos) break;
              at = comma + 1;
            }
          }
        }
        continue;
      }
      const auto add_target = [&](std::string target) {
        if (!target.empty() && !seen.contains(target)) todo.push_back(std::move(target));
      };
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
                const std::string token = LowerText(TrimView(raw.substr(token_at, comma == std::string_view::npos ? std::string_view::npos : comma - token_at)));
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
  }
  return true;
}

bool CleanLevel(const fs::path& source, const fs::path& folder, const std::string& level, BaseClosure& base, fs::path& clean,
                std::string& error) {
  clean.clear();
  error.clear();
  std::error_code ec;
  const uintmax_t source_size = fs::file_size(source, ec);
  if (ec) {
    error = "cannot inspect '" + Utf8(source) + "'";
    return false;
  }
  const auto source_time = fs::last_write_time(source, ec);
  if (ec) {
    error = "cannot inspect the time of '" + Utf8(source) + "'";
    return false;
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
  // Change when the restoration logic changes so old clean bundles are not reused.
  mix(4);
  mix(source_size);
  mix(static_cast<uint64_t>(source_time.time_since_epoch().count()));
  for (const ArchiveSlot& slot : base.slots) {
    std::error_code slot_error;
    const uintmax_t size = fs::file_size(slot.path, slot_error);
    if (slot_error) {
      error = "cannot inspect '" + Utf8(slot.path) + "'";
      return false;
    }
    const auto time = fs::last_write_time(slot.path, slot_error);
    if (slot_error) {
      error = "cannot inspect the time of '" + Utf8(slot.path) + "'";
      return false;
    }
    mix(size);
    mix(static_cast<uint64_t>(time.time_since_epoch().count()));
    mix_text(LowerText(Utf8(slot.path)));
  }
  char name[96];
  std::snprintf(name, sizeof(name), "clean-%s-%016llx.fbrb", level.c_str(), static_cast<unsigned long long>(fingerprint));
  const fs::path cached = folder / name;
  if (fs::is_regular_file(cached, ec) && fs::file_size(cached, ec) > 12) {
    clean = cached;
    return true;
  }
  REXLOG_INFO("[Maps] '{}': preparing the common entries its kits name", level);

  ArchiveSlot map_slot;
  map_slot.path = source;
  if (!ReadFbrbArchiveIndex(source, map_slot.index, error)) return false;
  map_slot.have_index = true;
  const bool tombstones = std::ranges::any_of(map_slot.index.entries, [](const FbrbEntry& entry) { return entry.active == 0; });
  if (!tombstones) return false;

  std::unordered_map<std::string, RestoreSource> restore;
  uint64_t restored_bytes = 0;
  if (!ComputeRestorePaths(map_slot, base, restore, restored_bytes, error)) return false;
  if (restore.empty()) return false;

  if (!map_slot.LoadPayload(error)) return false;
  std::vector<uint8_t> payload = std::move(map_slot.payload);
  if (uint64_t(payload.size()) + restored_bytes > std::numeric_limits<uint32_t>::max()) {
    error = "the restored payload of '" + Utf8(source) + "' is too large";
    return false;
  }
  payload.reserve(static_cast<size_t>(uint64_t(payload.size()) + restored_bytes));

  std::vector<uint8_t> strings;
  std::unordered_map<std::string, uint32_t> offsets;
  const auto intern = [&](const std::string& value, uint32_t& offset) {
    const auto found = offsets.find(value);
    if (found != offsets.end()) {
      offset = found->second;
      return true;
    }
    offset = static_cast<uint32_t>(strings.size());
    strings.insert(strings.end(), value.begin(), value.end());
    strings.push_back(0);
    offsets.emplace(value, offset);
    return true;
  };
  struct Row {
    uint32_t path, active, payload, size, alternate, type;
  };
  std::vector<Row> rows;
  rows.reserve(map_slot.index.entries.size());
  for (const FbrbEntry& entry : map_slot.index.entries) {
    Row row{};
    const auto restored = entry.active ? restore.end() : restore.find(LowerText(entry.path));
    if (restored == restore.end()) {
      intern(entry.path, row.path);
      intern(entry.resource_type, row.type);
      row.active = entry.active;
      row.payload = entry.payload_offset;
      row.size = entry.payload_size;
      row.alternate = entry.alternate_size;
      rows.push_back(row);
      continue;
    }
    const RestoreSource origin = restored->second;
    ArchiveSlot& origin_slot = base.slots[origin.slot];
    if (!origin_slot.LoadPayload(error)) return false;
    const FbrbEntry& origin_entry = origin_slot.index.entries[origin.entry];
    if (uint64_t(origin_entry.payload_offset) + origin_entry.payload_size > origin_slot.payload.size()) {
      error = "the payload of '" + origin_entry.path + "' is outside '" + Utf8(origin_slot.path) + "'";
      return false;
    }
    intern(origin_entry.path, row.path);
    intern(origin_entry.resource_type, row.type);
    row.active = kFbrbActiveEntry;
    row.payload = static_cast<uint32_t>(payload.size());
    row.size = origin_entry.payload_size;
    row.alternate = origin_entry.alternate_size;
    const auto begin = origin_slot.payload.begin() + origin_entry.payload_offset;
    payload.insert(payload.end(), begin, begin + origin_entry.payload_size);
    rows.push_back(row);
  }
  std::vector<uint8_t> metadata;
  metadata.reserve(8 + strings.size() + 4 + rows.size() * 24 + 5);
  PutU32(metadata, kFbrbVersion);
  PutU32(metadata, static_cast<uint32_t>(strings.size()));
  metadata.insert(metadata.end(), strings.begin(), strings.end());
  PutU32(metadata, static_cast<uint32_t>(rows.size()));
  for (const Row& row : rows) {
    PutU32(metadata, row.path);
    PutU32(metadata, row.active);
    PutU32(metadata, row.payload);
    PutU32(metadata, row.size);
    PutU32(metadata, row.alternate);
    PutU32(metadata, row.type);
  }
  metadata.push_back(1);
  PutU32(metadata, static_cast<uint32_t>(payload.size()));
  std::vector<uint8_t> compressed;
  std::string gzip_error;
  if (!CompressGzip(metadata, compressed, gzip_error)) {
    error = "cannot compress its bundle: " + gzip_error;
    return false;
  }
  std::vector<uint8_t> compressed_payload;
  if (!CompressGzipFast(payload, compressed_payload, gzip_error)) {
    error = "cannot compress its bundle payload: " + gzip_error;
    return false;
  }
  std::vector<uint8_t>().swap(payload);

  fs::create_directories(folder, ec);
  if (ec) {
    error = "cannot create '" + Utf8(folder) + "'";
    return false;
  }
  const fs::path temporary = cached.string() + ".tmp";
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
    error = "cannot write the payload of '" + Utf8(cached) + "'";
    return false;
  }
  fs::rename(temporary, cached, ec);
  if (ec) {
    std::error_code ignored;
    fs::remove(temporary, ignored);
    error = "cannot save '" + Utf8(cached) + "' (" + ec.message() + ")";
    return false;
  }
  REXLOG_INFO("[Maps] '{}': shows {} common entries ({:.1f} MB) that its tombstones hid for the kits", level, restore.size(),
              double(restored_bytes) / (1024.0 * 1024.0));
  clean = cached;
  return true;
}

// As the host page and its server take a map (bfbc2_host.cpp).
bool GoodId(std::string_view id) {
  return !id.empty() && id.size() <= 32 && std::ranges::all_of(id, [](unsigned char c) { return std::isupper(c) || std::isdigit(c) || c == '_'; });
}
// The game's own levels are never taken from a pack.
bool OwnLevel(std::string_view id) {
  return id.starts_with("MP_") || id.starts_with("MP1_") || id.starts_with("MP2_") || id.starts_with("SP_") || id.starts_with("NAM_") ||
         id.starts_with("ONS_") || id.starts_with("BC1_");
}

// A weapon that only a pack has: never one of the game's own.
bool PackWeapon(const std::string& file) {
  constexpr std::string_view end = "-00.fbrb";
  return (file.starts_with("bf1943_") || file.starts_with("bfbc1_") || file.starts_with("bf3_")) && file.ends_with(end) && file.size() < 64 &&
         std::ranges::all_of(file.substr(0, file.size() - end.size()), [](unsigned char c) { return std::islower(c) || std::isdigit(c) || c == '_'; });
}
bool PackArmory(const std::string& file) {
  constexpr std::string_view end = "-00.fbrb";
  return file.ends_with(end) && file.size() > end.size() && file.size() < 64 &&
         std::ranges::all_of(file.substr(0, file.size() - end.size()), [](unsigned char c) { return std::islower(c) || std::isdigit(c) || c == '_'; });
}
bool VoiceName(const std::string& file, std::string_view prefix, std::string& language) {
  constexpr std::string_view end = "-00.fbrb";
  if (!file.starts_with(prefix) || !file.ends_with(end) || file.size() <= prefix.size() + end.size()) return false;
  const std::string_view lang = std::string_view(file).substr(prefix.size(), file.size() - prefix.size() - end.size());
  if (lang.size() < 2 || lang.size() > 8 || !std::ranges::all_of(lang, [](unsigned char c) { return std::islower(c); })) return false;
  language.assign(lang);
  return true;
}

std::string Clean(std::string text, size_t most) {
  std::erase_if(text, [](unsigned char c) { return c < 32 || c > 126 || c == '"' || c == '\\'; });
  // " - " divides a map's name from its mode in the lists.
  for (size_t at = 0; (at = text.find(" - ", at)) != std::string::npos;) text.replace(at, 3, " ");
  if (text.size() > most) text.resize(most);
  while (!text.empty() && text.back() == ' ') text.pop_back();
  while (!text.empty() && text.front() == ' ') text.erase(0, 1);
  return text;
}
// "BF1943_WAKE_ISLAND_S" -> "Wake Island", for a pack that does not say it.
std::string NameOf(std::string id) {
  for (const std::string_view game : {"BF1943_", "BFBC1_", "BF2142_", "BF3_"}) {
    if (id.starts_with(game)) id.erase(0, game.size());
  }
  if (id.ends_with("_S")) id.resize(id.size() - 2);
  bool first = true;
  for (char& c : id) {
    if (c == '_') c = ' ';
    else if (!first) c = char(std::tolower(static_cast<unsigned char>(c)));
    first = c == ' ';
  }
  return id;
}
std::string ModeOf(const std::string& text) {
  const std::string mode = Lower(text);
  if (mode == "rush" || mode == "goldrush" || mode == "gold rush") return "Rush";
  if (mode.starts_with("squad") && mode.ends_with("rush")) return "Squad Rush";
  if (mode.starts_with("squad") || mode == "tdm" || mode == "sdm") return "Squad Deathmatch";
  return "Conquest";
}

Json ReadJson(const fs::path& file) {
  std::ifstream in(file, std::ios::binary);
  const std::string text{std::istreambuf_iterator<char>(in), {}};
  if (text.empty() || text.size() > (4u << 20)) return {};
  JsonReader reader{text};
  Json json = reader.Read();
  return reader.bad ? Json{} : json;
}

std::string Quote(std::string_view text) { return "\"" + std::string(text) + "\""; }

}  // namespace

Pack Look(const fs::path& folder) {
  Pack pack;
  std::error_code ec;
  // The disc and the store's own packs have levels too.
  for (const char* program : {"default.xex", "Default.xex", "game.xex", "game.xex.orig"}) {
    if (fs::exists(folder / program, ec)) return pack;
  }
  fs::path levels = folder / "levels";
  if (!fs::is_directory(levels, ec)) levels = folder / "dist" / "xenon" / "levels";
  if (!fs::is_directory(levels, ec)) return pack;
  const fs::path root = levels.parent_path();
  Json note = ReadJson(folder / "pack.json");
  if (note.kind != Json::kObject) note = ReadJson(folder / "install.json");
  const Json& about = note["levels"];
  const auto voices_in = [&](const fs::path& dir, std::string_view prefix) {
    std::vector<VoiceFile> found;
    std::error_code none;
    for (fs::directory_iterator it(dir, none), end; !none && it != end; it.increment(none)) {
      std::error_code one;
      if (!it->is_regular_file(one)) continue;
      std::string language;
      if (VoiceName(Lower(Utf8(it->path().filename())), prefix, language)) found.push_back({std::move(language), it->path()});
    }
    std::ranges::sort(found, {}, &VoiceFile::language);
    return found;
  };
  for (fs::directory_iterator it(levels, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code one;
    const std::string id = Upper(Utf8(it->path().filename()));
    if (!GoodId(id) || OwnLevel(id)) continue;
    if (!fs::is_regular_file(it->path() / kBundles[0], one) || !fs::is_regular_file(it->path() / kBundles[1], one)) continue;
    Map map;
    map.id = id;
    map.folder = it->path();
    const Json* say = &about[id];
    if (say->kind != Json::kObject) say = &about[Utf8(it->path().filename())];
    map.name = Clean((*say)["display_name"].text, 32);
    if (map.name.empty()) map.name = NameOf(id);
    map.mode = ModeOf((*say)["game_mode"].text);
    map.common = (*say)["base"].text != "none";
    map.voices = voices_in(map.folder / "vo", "");
    pack.maps.push_back(std::move(map));
  }
  if (pack.maps.empty()) return pack;
  std::ranges::sort(pack.maps, {}, &Map::name);
  pack.folder = folder;
  if (RegularFile(root / kSounds)) pack.sounds = root / kSounds;
  if (RegularFile(root / "vo-00.fbrb")) pack.vo = root / "vo-00.fbrb";
  pack.voice_streams = voices_in(root, "streaming_vo_");
  pack.common_voices = voices_in(root / "levels" / "mp2_common" / "vo", "");
  const fs::path weapon_dir = root / "async" / "weapon";
  {
    std::error_code none;
    for (fs::directory_iterator it(weapon_dir, none), end; !none && it != end; it.increment(none)) {
      std::error_code one;
      if (PackWeapon(Lower(Utf8(it->path().filename()))) && it->is_regular_file(one)) pack.weapons.push_back(it->path());
    }
  }
  std::ranges::sort(pack.weapons);
  for (const fs::path& weapon : pack.weapons) {
    if (Lower(Utf8(weapon.filename())).ends_with(kPictures)) pack.pictures.push_back(weapon);
  }
  const fs::path armory_dir = root / "armory";
  {
    std::error_code none;
    for (fs::directory_iterator it(armory_dir, none), end; !none && it != end; it.increment(none)) {
      std::error_code one;
      if (PackArmory(Lower(Utf8(it->path().filename()))) && it->is_regular_file(one)) pack.armory.push_back(it->path());
    }
  }
  std::ranges::sort(pack.armory);
  pack.name = Clean(note["name"].text, 48);
  pack.id = Lower(note["id"].text);
  std::erase_if(pack.id, [](unsigned char c) { return !std::isalnum(c) && c != '_' && c != '-'; });
  if (pack.id.size() > 40) pack.id.resize(40);
  if (pack.name.empty()) pack.name = pack.maps.size() == 1 ? pack.maps.front().name : "Map pack";
  if (pack.id.empty()) pack.id = Lower(std::ranges::min(pack.maps, {}, &Map::id).id);
  return pack;
}

std::vector<Pack> Installed(const fs::path& store, bool all) {
  std::vector<Pack> packs;
  std::error_code ec;
  for (fs::directory_iterator it(store, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code one;
    if (Utf8(it->path().filename()).starts_with('.') || !it->is_directory(one)) continue;
    if (!all && fs::exists(it->path() / "off", one)) continue;
    Pack pack = Look(it->path());
    if (!pack.maps.empty()) packs.push_back(std::move(pack));
  }
  std::ranges::sort(packs, {}, &Pack::name);
  return packs;
}

std::string Note(const Pack& pack) {
  std::string json = "{\n  \"id\": " + Quote(pack.id) + ",\n  \"name\": " + Quote(pack.name) + ",\n  \"levels\": {";
  for (size_t i = 0; i < pack.maps.size(); ++i) {
    const Map& map = pack.maps[i];
    json += std::string(i ? "," : "") + "\n    " + Quote(map.id) + ": {\"display_name\": " + Quote(map.name) + ", \"game_mode\": " + Quote(Lower(map.mode)) +
            ", \"base\": " + Quote(map.common ? "common" : "none") + "}";
  }
  return json + "\n  }\n}\n";
}

const std::vector<Map>& Maps() { return g_maps; }
const Map* Find(const std::string& id) {
  const auto it = std::ranges::find(g_maps, id, &Map::id);
  return it == g_maps.end() ? nullptr : &*it;
}
const std::string& List() { return g_list; }

void Register(rex::filesystem::IFileSystem& files, const fs::path& store, const fs::path& cache, const fs::path& game_root,
              const EffectivePackageView& packages) {
  {
    std::lock_guard lock(g_links_mutex);
    g_links.clear();
    g_files = &files;
    g_base_shown = false;
  }
  {
    std::lock_guard lock(g_pack_targets_mutex);
    g_pack_targets.clear();
  }
  g_maps.clear();
  g_list.clear();
  const std::vector<Pack> packs = Installed(store);
  if (packs.empty()) return;
  if (packages.dlc_version != 3) {
    REXLOG_WARN("[Maps] {} map packs are installed, but they need Multiplayer Update 3", packs.size());
    return;
  }
  const auto mount = [&](std::string_view device, const fs::path& source) {
    rex::filesystem::MountEntry entry;
    entry.path = device;
    entry.source = source;
    entry.type = rex::filesystem::ProviderType::kHostDirectory;
    const auto result = files.Mount(entry);
    if (!result) REXLOG_ERROR("[Maps] cannot mount '{}': {}", Utf8(source), result.error().GetDescription());
    return result.has_value();
  };
  const auto link = [&](const std::string& from, const std::string& to) {
    const auto result = files.Link(from, to);
    if (!result) REXLOG_ERROR("[Maps] cannot link '{}' to '{}': {}", from, to, result.error().GetDescription());
    return result.has_value();
  };
  const auto link_asset = [&](const std::string& logical, const fs::path& host, std::string& target) {
    std::string inside = Utf8(host.lexically_relative(store));
    std::ranges::replace(inside, '/', '\\');
    std::string guest = "game:\\dist\\xenon\\" + logical;
    std::ranges::replace(guest, '/', '\\');
    if (!link(guest, std::string(kMapsDevice) + "\\" + inside)) return false;
    target += "BundleTarget game:" + logical + "\r\n";
    return true;
  };
  // The bundles that a package's list has for the game's own maps of that update: Oasis', without its own files.
  const auto has = [&](std::string_view path) { return packages.Find(path) != nullptr; };
  if (!has("levels/bc1_oasis_cq/level-00.fbrb")) REXLOG_WARN("[Maps] this Update 3 has no Oasis: its common bundles may be missing too");
  if (!mount(kMapsDevice, store)) return;

  std::string list = "Signature " + std::string(40, '0') + "\r\n";
  std::vector<Map> maps;
  // The game's own streamed sounds and those of the packs make one archive, the game's first.
  std::string sounds;
  std::map<std::string, std::string> voice_streams;
  std::string vo_tree;
  std::map<std::string, std::string> inject;
  std::vector<std::string> weapons;
  for (const Pack& pack : packs) {
    for (const fs::path& weapon : pack.weapons) {
      const std::string file = Lower(Utf8(weapon.filename()));
      if (file.ends_with(kPictures) || std::ranges::find(weapons, file) != weapons.end()) continue;
      std::string inside = Utf8(weapon.lexically_relative(store));
      std::ranges::replace(inside, '/', '\\');
      if (!link("game:\\dist\\xenon\\async\\weapon\\" + file, std::string(kMapsDevice) + "\\" + inside)) continue;
      list += "BundleSource game:async/weapon/" + file + "\r\nBundleTarget game:async/weapon/" + file + "\r\n";
      weapons.push_back(file);
    }
    if (!pack.sounds.empty()) {
      link_asset("map_packs/" + pack.id + "/" + std::string(kSounds), pack.sounds, sounds);
    }
    if (!pack.vo.empty()) {
      const std::string logical = "map_packs/" + pack.id + "/vo-00.fbrb";
      link_asset(logical, pack.vo, vo_tree);
    }
    for (const VoiceFile& voice : pack.voice_streams) {
      const std::string logical = "map_packs/" + pack.id + "/streaming_vo_" + voice.language + "-00.fbrb";
      link_asset(logical, voice.file, voice_streams[voice.language]);
    }
    std::map<std::string, std::string> common_voices;
    for (const VoiceFile& voice : pack.common_voices) {
      const std::string logical = "map_packs/" + pack.id + "/levels/mp2_common/vo/" + Lower(Utf8(voice.file.filename()));
      link_asset(logical, voice.file, common_voices[voice.language]);
    }
    for (const Map& map : pack.maps) {
      if (std::ranges::find(maps, map.id, &Map::id) != maps.end()) continue;
      std::string inside = Utf8(map.folder.lexically_relative(store)), lines;
      std::ranges::replace(inside, '/', '\\');
      const std::string level = Lower(map.id);
      bool ok = true;
      for (const std::string_view bundle : kBundles) {
        std::error_code ec;
        if (!fs::is_regular_file(map.folder / bundle, ec)) continue;
        const std::string name = "levels/" + level + "/" + std::string(bundle);
        const std::string guest = "game:\\dist\\xenon\\levels\\" + level + "\\" + std::string(bundle);
        const std::string original = std::string(kMapsDevice) + "\\" + inside + "\\" + std::string(bundle);
        ok &= link(guest, original);
        lines += "BundleSource game:" + name + "\r\n";
        if (bundle == "level-00.fbrb") {
          lines += "BundleTarget game:armory/level-00.fbrb\r\n";
        }
        lines += "BundleTarget game:" + name + "\r\n";
        if (!map.common) continue;
        lines += "BundleTarget package:levels/mp2_common/" + std::string(bundle) + "\r\n";
        // The disc's common levels have no terrain bundle.
        if (bundle != "terrain-00.fbrb") lines += "BundleTarget game:levels/mp_common/" + std::string(bundle) + "\r\n";
      }
      if (!ok) continue;
      std::map<std::string, std::string> map_voices;
      for (const VoiceFile& voice : map.voices) {
        const std::string logical = "map_packs/" + pack.id + "/levels/" + level + "/vo/" + Lower(Utf8(voice.file.filename()));
        link_asset(logical, voice.file, map_voices[voice.language]);
      }
      std::vector<std::string> languages;
      for (const std::string_view language : kVoices) languages.emplace_back(language);
      const auto add_language = [&](const std::string& language) {
        if (std::ranges::find(languages, language) == languages.end()) languages.push_back(language);
      };
      for (const VoiceFile& voice : map.voices) add_language(voice.language);
      for (const VoiceFile& voice : pack.common_voices) add_language(voice.language);
      for (const VoiceFile& voice : pack.voice_streams) add_language(voice.language);
      for (const std::string& language : languages) {
        const std::string voice_source = "levels/" + level + "/vo/" + language + "-00.fbrb";
        std::string voice_targets;
        if (const auto found = map_voices.find(language); found != map_voices.end()) voice_targets += found->second;
        if (const auto found = common_voices.find(language); found != common_voices.end()) voice_targets += found->second;
        std::string fallbacks;
        for (const std::string& target : {"package:levels/mp2_common/vo/" + language + "-00.fbrb",
                                          "game:levels/mp_common/vo/" + language + "-00.fbrb"}) {
          if (TargetExists(packages, game_root, target)) fallbacks += "BundleTarget " + target + "\r\n";
        }
        if (voice_targets.empty() && fallbacks.empty()) continue;
        if (has(voice_source)) {
          if (!voice_targets.empty()) inject[SourceKey(voice_source)] += voice_targets;
        } else {
          std::string block = "BundleSource game:" + voice_source + "\r\n" + voice_targets + fallbacks;
          if (!voice_targets.empty() || !fallbacks.empty()) lines += block;
        }
      }
      list += lines;
      maps.push_back(map);
    }
  }
  if (maps.empty()) return;
  const auto add_audio_group = [&](const std::string& source, const std::string& targets,
                                   const std::vector<std::string>& fallback_paths) {
    if (targets.empty()) return;
    if (has(source)) {
      inject[SourceKey(source)] += targets;
      return;
    }
    std::string block = "BundleSource game:" + source + "\r\n" + targets;
    bool any = !targets.empty();
    for (const std::string& target : fallback_paths) {
      if (TargetExists(packages, game_root, target)) {
        block += "BundleTarget " + target + "\r\n";
        any = true;
      }
    }
    if (any) list += block;
  };
  if (!sounds.empty()) {
    add_audio_group(std::string(kSounds), sounds,
                    {"package:" + std::string(kSounds), "game:" + std::string(kSounds)});
  }
  for (const auto& [language, targets] : voice_streams) {
    if (!targets.empty()) {
      const std::string source = "streaming_vo_" + language + "-00.fbrb";
      add_audio_group(source, targets, {"package:" + source, "game:" + source});
    }
  }
  if (!vo_tree.empty()) {
    add_audio_group("vo-00.fbrb", vo_tree, {"package:vo-00.fbrb", "game:vo-00.fbrb"});
  }
  std::error_code ec;
  const fs::path folder = cache / "bfbc2_map_packs";
  fs::create_directories(folder, ec);
  // The game and its server in the background have the same one: written only when it is another.
  std::ifstream in(folder / "map_packs.mft", std::ios::binary);
  const bool same = std::string{std::istreambuf_iterator<char>(in), {}} == list;
  in.close();
  if (!same) {
    std::ofstream out(folder / "map_packs.mft", std::ios::binary | std::ios::trunc);
    out << list;
    out.close();
    if (!out) {
      REXLOG_ERROR("[Maps] cannot write '{}'", Utf8(folder / "map_packs.mft"));
      return;
    }
  }
  if (!mount(kListDevice, folder) || !link(std::string(kListName), std::string(kListDevice) + "\\map_packs.mft")) return;
  {
    std::lock_guard lock(g_pack_targets_mutex);
    g_pack_targets = std::move(inject);
  }
  g_maps = std::move(maps);
  g_list = kListName;
  for (const Pack& pack : packs) REXLOG_INFO("[Maps] pack '{}' ({} maps, {} weapons) from '{}'", pack.name, pack.maps.size(), pack.weapons.size(), Utf8(pack.folder));
}

void ShowBaseContent(bool on) {
  // The maps' own bundles now stay in place; the armory overlay handles what another kit set needs.
  (void)on;
}

std::string WithPackTargets(const std::string& manifest) {
  std::map<std::string, std::string> inject;
  {
    std::lock_guard lock(g_pack_targets_mutex);
    inject = g_pack_targets;
  }
  if (inject.empty()) return manifest;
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
  std::map<std::string, bool> used;
  std::string out;
  for (const std::string& line : lines) {
    out += line;
    out += "\r\n";
    const std::string_view trimmed = TrimView(line);
    constexpr std::string_view kPrefix = "bundlesource ";
    if (trimmed.size() >= kPrefix.size() && LowerText(trimmed.substr(0, kPrefix.size())) == kPrefix) {
      const std::string key = SourceKey(trimmed.substr(kPrefix.size()));
      if (const auto found = inject.find(key); found != inject.end()) {
        out += found->second;
        used[key] = true;
      }
    }
  }
  for (const auto& [key, targets] : inject) {
    if (!used.contains(key)) out += "BundleSource game:" + key + "\r\n" + targets;
  }
  return out;
}

}  // namespace bfbc2::map_packs
