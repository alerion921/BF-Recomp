#pragma once

// The weapons that only the converted maps have (Battlefield 1943's, bfbc2_map_packs.h). The game's list of weapons, from
// which the menus and the HUD take names, pictures and the words of the kill messages, does not know them: here is what
// they are called, and which of the game's own weapons lends its numbers (damage, accuracy, rate of fire). Their
// pictures come with the pack (async/weapon/bf1943_pictures-00.fbrb).

#include <algorithm>
#include <iterator>
#include <string>
#include <string_view>

namespace bfbc2::pack_weapons {

struct Weapon {
  std::string_view id, name, like;
};

inline const Weapon* Find(std::string_view id) {
  static constexpr Weapon kWeapons[] = {
      {"Type5", "TYPE 5 RIFLE", "Garand"},
      {"Nambu100", "TYPE 100 SMG", "M1A1 Thompson"},
      {"Nambu", "NAMBU PISTOL", "M1911"},
      {"m1903", "M1903 SPRINGFIELD", "M24"},
      {"K98", "KARABINER 98K", "M24"},
      {"US_riflegrenade", "RIFLE GRENADE", "40mmgl"},
      {"JAP_riflegrenade", "RIFLE GRENADE", "40mmgl"},
      {"M18", "M18 RECOILLESS RIFLE", "M2CG"},
      {"Expack_US", "EXPLOSIVES", "DTN-4"},
      {"Wrench_US", "WRENCH", "PWR-700"},
      {"US_LongKnife", "COMBAT KNIFE", "KNV-1"},
      {"US_Bayonet", "BAYONET", "KNV-1"},
      {"JAP_Bayonet", "BAYONET", "KNV-1"},
      {"Shingunto", "SHIN GUNTO", "KNV-1"},
      {"US_Pineapple", "MK 2 GRENADE", "HG-2"},
      {"JAP_Type97", "TYPE 97 GRENADE", "HG-2"},
  };
  const auto it = std::ranges::find(kWeapons, id, &Weapon::id);
  return it == std::end(kWeapons) ? nullptr : it;
}
// The id to ask the game's list for.
inline std::string Listed(const std::string& id) {
  const Weapon* weapon = Find(id);
  return weapon ? std::string(weapon->like) : id;
}
// Its picture's name for game_images::Find.
inline std::string Picture(const Weapon& weapon) {
  std::string name = "/bf1943/size2/";
  for (const char c : weapon.id) name += c >= 'A' && c <= 'Z' ? char(c + 32) : c;
  return name;
}

}  // namespace bfbc2::pack_weapons
