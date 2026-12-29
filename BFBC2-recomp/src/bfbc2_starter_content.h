#pragma once

#include <windows.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "bfbc2_json.h"
#include "bfbc2_dbx_tree.h"
#include "bfbc2_fbrb.h"
#include "bfbc2_pack_weapons.h"

namespace bfbc2::starter_content {
namespace fs = std::filesystem;

struct Entry {
  std::string game, name, updated, detail;
  uintmax_t bytes = 0;
  std::string mapList;
};
struct Library {
  std::vector<Entry> maps, weapons;
};

inline std::string Size(uintmax_t bytes) {
  if (!bytes) return "-";
  if (bytes < 1024) return std::to_string(bytes) + " B";
  double n = double(bytes);
  const char* unit = "B";
  for (auto next : {"KB", "MB", "GB", "TB"}) {
    if (n < 1024) break;
    n /= 1024;
    unit = next;
  }
  char buf[48];
  std::snprintf(buf, sizeof buf, "%.1f %s", n, unit);
  return buf;
}

inline std::string LocalDate(const SYSTEMTIME& utc) {
  SYSTEMTIME local{};
  if (!SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) return "-";
  char buf[32];
  std::snprintf(buf, sizeof buf, "%04d-%02d-%02d  %02d:%02d", local.wYear, local.wMonth, local.wDay, local.wHour, local.wMinute);
  return buf;
}

// Setup writes pack.json after copying the files, including on reinstall.
inline std::string Updated(const fs::path& manifest) {
  WIN32_FILE_ATTRIBUTE_DATA info{};
  SYSTEMTIME utc{};
  if (!GetFileAttributesExW(manifest.c_str(), GetFileExInfoStandard, &info) ||
      !FileTimeToSystemTime(&info.ftLastWriteTime, &utc)) return "-";
  return LocalDate(utc);
}

// Marketplace DLC has a recorded ISO timestamp and unpacked size from dlc.js.
inline Entry DlcEntry(const Json& note, const std::string& fallback) {
  Entry row{"BC2", note["name"].text, "-", ""};
  if (row.name.empty()) row.name = fallback;
  const auto bytes = note["size"].number;
  if (bytes > 0 && bytes < 9e18) row.bytes = static_cast<uintmax_t>(bytes);
  const auto& iso = note["installed"].text;
  SYSTEMTIME utc{};
  FILETIME checked{};
  if (iso.ends_with("Z") &&
      sscanf_s(iso.c_str(), "%4hu-%2hu-%2huT%2hu:%2hu:%2hu", &utc.wYear, &utc.wMonth, &utc.wDay,
               &utc.wHour, &utc.wMinute, &utc.wSecond) == 6 && SystemTimeToFileTime(&utc, &checked))
    row.updated = LocalDate(utc);
  const int update = note["update"].Int();
  row.detail = update > 0 ? "Multiplayer Update " + std::to_string(update) : "Add-on";
  const auto& maps = note["maps"].items;
  if (!maps.empty()) row.detail += "   /   " + std::to_string(maps.size()) + (maps.size() == 1 ? " map" : " maps");
  for (const auto& map : maps) {
    if (!row.mapList.empty()) row.mapList += ", ";
    row.mapList += map.text;
  }
  return row;
}

inline std::string Game(const std::string& id, const std::string& fallback) {
  if (id.starts_with("bf1943_")) return "BF1943";
  if (id.starts_with("bfbc1_")) return "BC1";
  if (id.starts_with("bf3_")) return "BF3";
  return fallback;
}
inline std::string FileId(const fs::path& path) {
  const auto name = path.filename().u8string();
  return pack_weapons::Lower(std::string(name.begin(), name.end()));
}
inline uintmax_t Bytes(const fs::path& file) {
  std::error_code ec;
  const auto bytes = fs::file_size(file, ec);
  return ec ? 0 : bytes;
}

// Kits can reference weapons directly without shipping separate async files.
inline std::set<std::string> KitItems(const fs::path& file) {
  std::set<std::string> ids;
  FbrbArchive archive;
  std::string error;
  std::vector<uint8_t> payload;
  constexpr size_t limit = 128 * 1024 * 1024;
  if (Bytes(file) > limit || !ReadFbrbArchiveIndex(file, archive, error) ||
      archive.uncompressed_payload_size > limit || !ReadFbrbPayload(archive, limit, payload, error)) return ids;
  const auto add = [&](const dbx_tree::Node* item) {
    const auto* ref = item ? item->Attr("ref") : nullptr;
    if (!ref) return;
    const auto last = ref->rfind('/');
    if (!last || last == std::string::npos) return;
    const auto first = ref->rfind('/', last - 1) + 1;
    if (first < last) ids.insert(pack_weapons::Lower(ref->substr(first, last - first)));
  };
  for (const auto& entry : archive.entries) {
    if (!entry.active || !pack_weapons::Lower(entry.path).starts_with("objects/soldiers/") ||
        uint64_t(entry.payload_offset) + entry.payload_size > payload.size() || entry.payload_size > 2 * 1024 * 1024) continue;
    std::vector<dbx_tree::Node> roots;
    if (!dbx_tree::Parser(payload.data() + entry.payload_offset, entry.payload_size).Parse(roots)) continue;
    for (const auto& root : roots) for (const auto& node : root.children) {
      const auto* type = node.Attr("type");
      if (!type || !type->ends_with(".SoldierEntityData")) continue;
      if (const auto* items = node.Field("Weapons")) for (const auto& item : items->children) add(&item);
      if (const auto* unlocks = node.Field("WeaponUnlocks")) for (const auto& row : unlocks->children) add(row.Field("Weapon"));
    }
  }
  return ids;
}

inline std::string ItemName(const std::string& id) {
  // Keep launcher variants distinct even when the HUD uses the same short label.
  static constexpr std::pair<std::string_view, std::string_view> labels[] = {
      {"bu_rgl_an94abakan", "AN-94 Abakan (GL)"}, {"bu_rif_an94abakan", "AN-94 Abakan"},
      {"bu_rgl_f2000", "F2000 (GL)"}, {"bu_rgl_m16a2", "M16A2 (GL)"}, {"bu_smg_imiuzi", "IMI Uzi"},
      {"bu_smg_pp2000", "PP-2000"}, {"bu_smg_ump", "UMP-45"}, {"bu_sni_vssvintores", "VSS Vintorez"},
      {"bu_shg_neostead", "Neostead"}, {"us_rgl_xm8", "XM8 (GL)"}, {"us_rif_xm8c", "XM8 Compact"},
      {"us_rif_xm8lmg", "XM8 LMG"}, {"mortarstrike", "Mortar strike"}, {"m1garand", "M1 Garand"},
      {"bf1943_bayonetjp", "Bayonet (JP)"}, {"bf1943_bayonetus", "Bayonet (US)"},
      {"bf1943_m18jap", "M18 recoilless rifle (JP)"}, {"bf1943_m1garandgrenade", "M1 Garand rifle grenade"},
      {"bf1943_type5grenade", "Type 5 rifle grenade"}};
  for (auto [key, label] : labels) if (id == key) return std::string(label);
  auto name = pack_weapons::Carried(id).first;
  if (name != id) return name;
  if (id.starts_with("bf1943_")) name = pack_weapons::Name(id.substr(7));
  if (!name.empty() && name != id) return name;
  name = id;
  if (name.starts_with("bu_") || name.starts_with("us_") || name.starts_with("ul_")) {
    name.erase(0, 3);
    if (name.size() > 4 && name[3] == '_') name.erase(0, 4);
  }
  for (auto& c : name) c = c == '_' ? ' ' : char(std::toupper(static_cast<unsigned char>(c)));
  return name;
}

inline Library Scan(const fs::path& root) {
  Library result;
  std::map<std::pair<std::string, std::string>, size_t> titles;
  std::set<std::string> levels;
  std::map<std::pair<std::string, std::string>, Entry> assets;
  std::error_code ec;
  for (fs::directory_iterator pack(root, ec), end; !ec && pack != end; pack.increment(ec)) {
    const auto dir = pack->path();
    std::error_code err;
    if (dir.filename().native().starts_with(L".") || fs::exists(dir / "off", err) || err) continue;
    const auto manifest = dir / "pack.json";
    std::ifstream in(manifest, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), {});
    const auto note = JsonReader{text}.Read();
    const auto updated = Updated(manifest);
    bool playable = false;
    for (fs::directory_iterator it(dir / "levels", err); !err && it != end; it.increment(err)) {
      const auto folder = it->path();
      const auto id = FileId(folder);
      if (id.empty() || id.size() >= 24 || id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") != std::string::npos ||
          id.starts_with("mp_") || id.starts_with("mp1_") || id.starts_with("mp2_") || id.starts_with("sp_") ||
          id.starts_with("nam_") || id.starts_with("ons_") || id.starts_with("bc1_")) continue;
      const auto level = Bytes(folder / "level-00.fbrb"), loader = Bytes(folder / "loader-00.fbrb");
      if (!level || !loader) continue;
      playable = true;
      if (!levels.insert(id).second) continue;
      std::string key = id;
      for (auto& c : key) c = char(std::toupper(static_cast<unsigned char>(c)));
      const auto& meta = note["levels"][key].kind == Json::kObject ? note["levels"][key] : note["levels"][id];
      const auto game = Game(id, note["name"].text);
      const auto name = meta["display_name"].text.empty() ? key : meta["display_name"].text;
      auto [index, added] = titles.try_emplace(std::make_pair(game, pack_weapons::Lower(name)), result.maps.size());
      if (added) result.maps.push_back({game, name, updated});
      auto& row = result.maps[index->second];
      row.bytes += level + loader + Bytes(folder / "terrain-00.fbrb") + Bytes(folder / "ingame-00.fbrb");
      row.updated = std::max(row.updated, updated);
      auto mode = meta["game_mode"].text;
      if (!mode.empty()) {
        mode[0] = char(std::toupper(static_cast<unsigned char>(mode[0])));
        if (!row.detail.empty()) row.detail += ", ";
        row.detail += mode;
      }
    }
    if (!playable) continue;
    for (fs::directory_iterator it(dir / "armory", err); !err && it != end; it.increment(err)) {
      const auto file = FileId(it->path());
      const std::string game = file == "bc1-00.fbrb" ? "BC1" : file == "bf1943-00.fbrb" ? "BF1943" :
                               file == "bf3-00.fbrb" ? "BF3" : "";
      if (game.empty()) continue;
      for (const auto& id : KitItems(it->path()))
        assets.try_emplace({game, id}, Entry{game, ItemName(id), updated, id});
    }
    for (fs::directory_iterator it(dir / "async" / "weapon", err); !err && it != end; it.increment(err)) {
      auto id = FileId(it->path());
      if (!id.ends_with("-00.fbrb") || id.size() >= 64) continue;
      id.resize(id.size() - 8);
      const auto game = Game(id, {});
      if (game.empty() || id.ends_with("_pictures") || id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") != std::string::npos) continue;
      const auto bytes = Bytes(it->path());
      if (bytes) assets[{game, id}] = {game, ItemName(id), updated, id, bytes};
    }
  }
  for (auto& [key, item] : assets) result.weapons.push_back(std::move(item));
  for (auto* list : {&result.maps, &result.weapons}) {
    std::ranges::sort(*list, [](const Entry& a, const Entry& b) {
      if (a.game != b.game) return a.game < b.game;
      return a.name != b.name ? a.name < b.name : a.detail < b.detail;
    });
  }
  return result;
}
}  // namespace bfbc2::starter_content
