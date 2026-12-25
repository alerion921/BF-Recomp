#pragma once

// The classes that a kit can be, across Bad Company 2, Bad Company, Battlefield 1943 and the combined set. The game's
// menus and HUD number them as normalized signs: 0 assault, 1 demolition/engineer, 2 recon, 3 specialist, 4
// support/medic. A custom armory names its kits; these helpers read those names and fall back to the set's order.

#include <cctype>
#include <string>
#include <string_view>

namespace bfbc2::kits {

enum Sign : int {
  kAssault = 0,
  kDemolition = 1,  // engineer in Bad Company 2
  kRecon = 2,
  kSpecialist = 3,
  kSupport = 4,     // medic in Bad Company 2
};

struct ClassInfo {
  const char* key;
  const char* name;
  const char* desc_key;
  const char* desc;
  int sign;
};

inline constexpr ClassInfo kAssaultInfo = {
    "KIT_ASSAULT", "Assault", "KIT_ASSAULT_DESC",
    "Assault rifles with rifle grenades and ammunition to keep the squad fighting at medium range.", kAssault};
inline constexpr ClassInfo kEngineerInfo = {
    "KIT_ENGINEER", "Engineer", "KIT_ENGINEER_DESC",
    "Repairs and destroys vehicles with the repair tool, rocket launcher and anti-tank mines.", kDemolition};
inline constexpr ClassInfo kDemolitionInfo = {
    "KIT_DEMOLITION", "Demolition", "KIT_DEMOLITION_DESC",
    "Close-range explosives and anti-tank weapons for breaking through defences.", kDemolition};
inline constexpr ClassInfo kReconInfo = {
    "KIT_RECON", "Recon", "KIT_RECON_DESC",
    "Sniper rifles, spotting and explosives for long-range support.", kRecon};
inline constexpr ClassInfo kSpecialistInfo = {
    "KIT_SPECIALIST", "Specialist", "KIT_SPECIALIST_DESC",
    "Silenced weapons and sabotage gear for close-range work behind enemy lines.", kSpecialist};
inline constexpr ClassInfo kMedicInfo = {
    "KIT_MEDIC", "Medic", "KIT_MEDIC_DESC",
    "Light machine guns with medkits and a defibrillator to keep the squad alive.", kSupport};
inline constexpr ClassInfo kSupportInfo = {
    "KIT_SUPPORT", "Support", "KIT_SUPPORT_DESC",
    "Light machine guns and ammunition to keep the squad supplied.", kSupport};
inline constexpr ClassInfo kRiflemanInfo = {
    "KIT_RIFLEMAN", "Rifleman", "KIT_RIFLEMAN_DESC",
    "Semi-automatic rifle with rifle grenades for medium and long-range engagements.", kAssault};
inline constexpr ClassInfo kScoutInfo = {
    "KIT_SCOUT", "Scout", "KIT_SCOUT_DESC",
    "Sniper rifle and explosives for long-range marksmanship and sabotage.", kSpecialist};
inline constexpr ClassInfo kInfantryInfo = {
    "KIT_INFANTRY", "Infantry", "KIT_INFANTRY_DESC",
    "Submachine gun and explosives for close-range attacks.", kSupport};

inline std::string Lower(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (const unsigned char c : text) out.push_back(char(std::tolower(c)));
  return out;
}

// The armory set as a number, for the shared bridge (UiBridge::kit_set) and back.
inline int SetNumber(std::string_view id) {
  const std::string key = Lower(id);
  static constexpr std::string_view kSets[] = {"maps", "bc2", "bc1", "bf1943", "all"};
  for (int i = 0; i < 5; ++i) {
    if (key == kSets[i]) return i;
  }
  return 0;
}

inline std::string_view SetName(int set) {
  static constexpr std::string_view kSets[] = {"maps", "bc2", "bc1", "bf1943", "all"};
  return set >= 0 && set < 5 ? kSets[set] : kSets[0];
}

// For "maps", the converted map's own kits: BF1943 and Bad Company levels keep their game's class names.
inline std::string_view SetForLevel(std::string_view set, std::string_view level) {
  if (Lower(set) != "maps") return set;
  const std::string name = Lower(level);
  if (name.starts_with("bf1943_")) return "bf1943";
  if (name.starts_with("bfbc1_")) return "bc1";
  return set;
}

inline std::string Normalized(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (const unsigned char c : text) {
    if (std::isalnum(c)) out.push_back(char(std::tolower(c)));
  }
  return out;
}

// By a class's name, key or a longer row title that contains it.
inline const ClassInfo* Find(std::string_view text) {
  const std::string key = Normalized(text);
  if (key.empty()) return nullptr;
  const auto has = [&](std::string_view word) { return key.find(word) != std::string::npos; };
  if (has("specialist")) return &kSpecialistInfo;
  if (has("scout")) return &kScoutInfo;
  if (has("rifleman")) return &kRiflemanInfo;
  if (has("infantry")) return &kInfantryInfo;
  if (has("engineer")) return &kEngineerInfo;
  if (has("demolition") || has("demo")) return &kDemolitionInfo;
  if (has("assault")) return &kAssaultInfo;
  if (has("medic")) return &kMedicInfo;
  if (has("support")) return &kSupportInfo;
  if (has("recon") || has("sniper")) return &kReconInfo;
  return nullptr;
}

// Which game a row of the combined set comes from. The team documents hold the set's own kits
// first, then Bad Company's five, then Battlefield 1943's three.
inline std::string_view SourceGame(int raw, int count, std::string_view set) {
  if (Lower(set) != "all" || raw < 0) return {};
  if (count >= 8) {
    if (raw >= count - 3) return "1943";
    if (raw >= count - 8) return "BC1";
  }
  return "BC2";
}

// The class's sign, with the combined set's game order applied.
inline int SignFor(std::string_view name, int raw, std::string_view set, bool vietnam, int count = -1) {
  if (const ClassInfo* info = Find(name)) return info->sign;
  const std::string which = Lower(set);
  if (which == "bc1") return raw >= 0 && raw <= 4 ? raw : -1;
  if (which == "bf1943") {
    // The source data's order: support, assault, specialist.
    constexpr int kOrder[] = {kSupport, kAssault, kSpecialist};
    return raw >= 0 && raw < 3 ? kOrder[raw] : -1;
  }
  if (which == "all") {
    const int total = count > 0 ? count : 16;
    if (raw < 0 || raw >= total) return -1;
    if (total >= 8 && raw >= total - 3) {
      constexpr int kOrder[] = {kSupport, kAssault, kSpecialist};
      return kOrder[raw - (total - 3)];
    }
    if (total >= 8 && raw >= total - 8) return raw - (total - 8);
    constexpr int kOrder[] = {kAssault, kDemolition, kSupport, kRecon};
    const int at = vietnam ? raw : raw / 2;
    return at >= 0 && at < 4 ? kOrder[at] : -1;
  }
  // Bad Company 2's own: two kits per class, in assault, engineer, medic, recon; Vietnam has one per class.
  constexpr int kOrder[] = {kAssault, kDemolition, kSupport, kRecon};
  const int at = vietnam ? raw : raw / 2;
  return at >= 0 && at < 4 ? kOrder[at] : -1;
}

// A kit row's title, with the source game added when the combined set is selected.
inline std::string WithGame(std::string_view name, int raw, int count, std::string_view set, bool vietnam) {
  const std::string_view source = SourceGame(raw, count, set);
  if (source.empty()) return std::string(name);
  if (name.empty()) return "Kit (" + std::string(source) + ")";
  if (name.front() != '@' && !Lower(name).starts_with("kit_")) {
    return std::string(name) + " (" + std::string(source) + ")";
  }
  if (const ClassInfo* info = Find(name)) return std::string(info->name) + " (" + std::string(source) + ")";
  const int sign = SignFor(name, raw, set, vietnam, count);
  if (sign < 0 || sign > 4) return "Kit (" + std::string(source) + ")";
  static constexpr const char* kNames[] = {"Assault", "Demolition", "Recon", "Specialist", "Support"};
  return std::string(kNames[sign]) + " (" + std::string(source) + ")";
}

inline std::string_view LabelKey(int sign, std::string_view set) {
  if (sign < 0 || sign > 4) return "MP_KIT_UNKNOWN";
  const std::string which = Lower(set);
  if (which == "bf1943") {
    static constexpr std::string_view kNames[] = {"KIT_RIFLEMAN", "KIT_DEMOLITION", "KIT_RECON", "KIT_SCOUT", "KIT_INFANTRY"};
    return kNames[sign];
  }
  if (which == "bc1" || which == "all") {
    static constexpr std::string_view kNames[] = {"KIT_ASSAULT", "KIT_DEMOLITION", "KIT_RECON", "KIT_SPECIALIST", "KIT_SUPPORT"};
    return kNames[sign];
  }
  static constexpr std::string_view kNames[] = {"KIT_ASSAULT", "KIT_ENGINEER", "KIT_RECON", "KIT_SPECIALIST", "KIT_MEDIC"};
  return kNames[sign];
}

inline bool Is1943Kit(int raw, int count, std::string_view set, bool vietnam) {
  (void)vietnam;
  if (Lower(set) == "bf1943") return raw >= 0 && raw < 3;
  return SourceGame(raw, count, set) == "1943";
}

inline std::string KitContents(std::string_view name, int raw, int count, std::string_view set, bool vietnam) {
  if (!Is1943Kit(raw, count, set, vietnam)) return {};
  switch (SignFor(name, raw, set, vietnam, count)) {
    case kAssault:
      return "M1 Garand / Type 5 rifle, rifle grenades, bayonet and hand grenades.";
    case kSupport:
      return "Thompson / Nambu 100 submachine gun, M18 recoilless rifle, wrench and hand grenades.";
    case kSpecialist:
      return "Springfield / Karabiner 98k sniper rifle, pistol, expack and combat knife.";
    default:
      return {};
  }
}

inline std::string DescriptionKey(std::string_view name, int raw, std::string_view set, bool vietnam, int count = -1) {
  if (const ClassInfo* info = Find(name)) return std::string("@") + info->desc_key;
  const int sign = SignFor(name, raw, set, vietnam, count);
  if (sign < 0 || sign > 4) return "@MP_KIT_UNKNOWN";
  return "@" + std::string(LabelKey(sign, set)) + "_DESC";
}

// A KIT_* key outside the game's own texts: its class's words, and for the combined set which game it comes from.
inline std::string DescribeKey(std::string_view key) {
  if (!(key.starts_with("KIT_") || key.starts_with("kit_"))) return {};
  const bool desc = key.ends_with("_DESC") || key.ends_with("_desc");
  const ClassInfo* info = Find(key);
  if (!info) return {};
  if (desc) return info->desc;
  std::string text = info->name;
  const std::string normalized = Normalized(key);
  if (normalized.find("bf1943") != std::string::npos || normalized.find("1943") != std::string::npos) {
    text += " (1943)";
  } else if (normalized.find("bc1") != std::string::npos) {
    text += " (BC1)";
  } else if (normalized.find("bc2") != std::string::npos) {
    text += " (BC2)";
  }
  return text;
}

}  // namespace bfbc2::kits
