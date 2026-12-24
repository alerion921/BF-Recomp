#include "bfbc2_map_packs.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <iterator>
#include <string_view>
#include <utility>

#include <rex/filesystem/file_system.h>
#include <rex/filesystem/mount.h>
#include <rex/logging.h>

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
constexpr std::string_view kPictures = "bf1943_pictures-00.fbrb";
constexpr std::string_view kMapsDevice = "\\Device\\Bfbc2MapPacks", kListDevice = "\\Device\\Bfbc2MapPackList";
constexpr std::string_view kListName = "GAME:\\map_packs.mft";

std::vector<Map> g_maps;
std::string g_list;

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

// As the host page and its server take a map (bfbc2_host.cpp).
bool GoodId(std::string_view id) {
  return !id.empty() && id.size() < 24 && std::ranges::all_of(id, [](unsigned char c) { return std::isupper(c) || std::isdigit(c) || c == '_'; });
}
// The game's own levels are never taken from a pack.
bool OwnLevel(std::string_view id) {
  return id.starts_with("MP_") || id.starts_with("MP1_") || id.starts_with("MP2_") || id.starts_with("SP_") || id.starts_with("NAM_") ||
         id.starts_with("ONS_") || id.starts_with("BC1_");
}

// A weapon that only a pack has: never one of the game's own.
bool PackWeapon(const std::string& file) {
  constexpr std::string_view end = "-00.fbrb";
  return (file.starts_with("bf1943_") || file.starts_with("bfbc1_")) && file.ends_with(end) && file.size() < 64 &&
         std::ranges::all_of(file.substr(0, file.size() - end.size()), [](unsigned char c) { return std::islower(c) || std::isdigit(c) || c == '_'; });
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
  for (const std::string_view game : {"BF1943_", "BFBC1_"}) {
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
  Json note = ReadJson(folder / "pack.json");
  if (note.kind != Json::kObject) note = ReadJson(folder / "install.json");
  const Json& about = note["levels"];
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
    pack.maps.push_back(std::move(map));
  }
  if (pack.maps.empty()) return pack;
  std::ranges::sort(pack.maps, {}, &Map::name);
  pack.folder = folder;
  for (const fs::path& at : {folder / kSounds, folder / "dist" / "xenon" / kSounds}) {
    if (pack.sounds.empty() && fs::is_regular_file(at, ec)) pack.sounds = at;
  }
  for (const fs::path& at : {folder / "async" / "weapon", folder / "dist" / "xenon" / "async" / "weapon"}) {
    if (!pack.weapons.empty()) break;
    std::error_code none;
    for (fs::directory_iterator it(at, none), end; !none && it != end; it.increment(none)) {
      std::error_code one;
      if (PackWeapon(Lower(Utf8(it->path().filename()))) && it->is_regular_file(one)) pack.weapons.push_back(it->path());
    }
  }
  std::ranges::sort(pack.weapons);
  for (const fs::path& weapon : pack.weapons) {
    if (Lower(Utf8(weapon.filename())) == kPictures) pack.pictures = weapon;
  }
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

void Register(rex::filesystem::IFileSystem& files, const fs::path& store, const fs::path& cache, const EffectivePackageView& packages) {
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
  // The bundles that a package's list has for the game's own maps of that update: Oasis', without its own files.
  const auto has = [&](std::string_view path) { return packages.Find(path) != nullptr; };
  if (!has("levels/bc1_oasis_cq/level-00.fbrb")) REXLOG_WARN("[Maps] this Update 3 has no Oasis: its common bundles may be missing too");
  if (!mount(kMapsDevice, store)) return;

  std::string list = "Signature " + std::string(40, '0') + "\r\n";
  std::vector<Map> maps;
  // The game's own streamed sounds and those of the packs make one archive, the game's first.
  std::string sounds;
  std::vector<std::string> weapons;
  for (const Pack& pack : packs) {
    for (const fs::path& weapon : pack.weapons) {
      const std::string file = Lower(Utf8(weapon.filename()));
      if (file == kPictures || std::ranges::find(weapons, file) != weapons.end()) continue;
      std::string inside = Utf8(weapon.lexically_relative(store));
      std::ranges::replace(inside, '/', '\\');
      if (!link("game:\\dist\\xenon\\async\\weapon\\" + file, std::string(kMapsDevice) + "\\" + inside)) continue;
      list += "BundleSource game:async/weapon/" + file + "\r\nBundleTarget game:async/weapon/" + file + "\r\n";
      weapons.push_back(file);
    }
    if (!pack.sounds.empty()) {
      std::string inside = Utf8(pack.sounds.lexically_relative(store));
      std::ranges::replace(inside, '/', '\\');
      const std::string name = "map_packs/" + pack.id + "/" + std::string(kSounds);
      if (link("game:\\dist\\xenon\\map_packs\\" + pack.id + "\\" + std::string(kSounds), std::string(kMapsDevice) + "\\" + inside)) {
        sounds += "BundleTarget game:" + name + "\r\n";
      }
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
        ok &= link("game:\\dist\\xenon\\levels\\" + level + "\\" + std::string(bundle), std::string(kMapsDevice) + "\\" + inside + "\\" + std::string(bundle));
        lines += "BundleSource game:" + name + "\r\n";
        if (bundle == "level-00.fbrb") lines += "BundleTarget game:armory/level-00.fbrb\r\n";
        lines += "BundleTarget game:" + name + "\r\n";
        if (!map.common) continue;
        lines += "BundleTarget package:levels/mp2_common/" + std::string(bundle) + "\r\n";
        // The disc's common levels have no terrain bundle.
        if (bundle != "terrain-00.fbrb") lines += "BundleTarget game:levels/mp_common/" + std::string(bundle) + "\r\n";
      }
      if (!ok) continue;
      for (const std::string_view language : kVoices) {
        const std::string voice = "/vo/" + std::string(language) + "-00.fbrb\r\n";
        lines += "BundleSource game:levels/" + level + voice + "BundleTarget package:levels/mp2_common" + voice +
                 "BundleTarget game:levels/mp_common" + voice;
      }
      list += lines;
      maps.push_back(map);
    }
  }
  if (maps.empty()) return;
  if (!sounds.empty()) list += "BundleSource game:" + std::string(kSounds) + "\r\n" + sounds;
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
  g_maps = std::move(maps);
  g_list = kListName;
  for (const Pack& pack : packs) REXLOG_INFO("[Maps] pack '{}' ({} maps, {} weapons) from '{}'", pack.name, pack.maps.size(), pack.weapons.size(), Utf8(pack.folder));
}

}  // namespace bfbc2::map_packs
