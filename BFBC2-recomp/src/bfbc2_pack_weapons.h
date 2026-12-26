#pragma once

// The weapons that only the converted maps have (Battlefield 1943's, bfbc2_map_packs.h). The game's list of weapons, from
// which the menus and the HUD take names, pictures and the words of the kill messages, does not know them: here is what
// they are called, and which of the game's own weapons lends its numbers (damage, accuracy, rate of fire). Their
// pictures come with the pack (async/weapon/bf1943_pictures-00.fbrb).
//
// The stock weapons that the converted BF1943 teams carry and the Vietnam weapons/items of the NAM DLC are named and
// pictured here too: the game's list does not reliably know their display names or their icon files.

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>

namespace bfbc2::pack_weapons {

struct Weapon {
  std::string_view id, name, like;
};

inline std::string Lower(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (const char c : text) out += c >= 'A' && c <= 'Z' ? char(c + 32) : c;
  return out;
}

inline bool ContainsToken(const std::string& text, std::string_view token) {
  if (token.empty()) return false;
  for (size_t at = text.find(token); at != std::string::npos; at = text.find(token, at + 1)) {
    const bool left = at == 0 || text[at - 1] == '/' || text[at - 1] == '_' || text[at - 1] == '\\';
    const size_t end = at + token.size();
    const bool right = end == text.size() || text[end] == '/' || text[end] == '.' || text[end] == '\\';
    if (left && right) return true;
  }
  return false;
}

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
  // A converted soldier refers to its weapon by the id the map conversion tool wrote; the armory repair renames those
  // to the pack ids, but a few alternate spellings remain in the bundles.
  static constexpr Weapon kAlternates[] = {
      {"PowerTool", "WRENCH", "PWR-700"},
      {"Expack", "EXPLOSIVES", "DTN-4"},
      {"US_Pineapple_Gren", "MK 2 GRENADE", "HG-2"},
      {"Type5_rgl", "RIFLE GRENADE", "40mmgl"},
  };
  const std::string key = Lower(id);
  for (const Weapon& weapon : kWeapons) {
    if (key == Lower(weapon.id)) return &weapon;
  }
  for (const Weapon& weapon : kAlternates) {
    if (key == Lower(weapon.id)) return &weapon;
  }
  // Path and reference forms such as beach/m1garand/m1garand/... or objects/weapons/handheld/us_riflegrenade.
  for (const Weapon& weapon : kWeapons) {
    if (ContainsToken(key, Lower(weapon.id))) return &weapon;
  }
  for (const Weapon& weapon : kAlternates) {
    if (ContainsToken(key, Lower(weapon.id))) return &weapon;
  }
  return nullptr;
}

// Names and icons for weapons and items that the game's list cannot name or picture. The key is matched case
// insensitively against the id, and then as a path token (which covers the converted teams' reference strings). The
// `data` id is what the game's weapon list should be asked for its numbers.
struct Alias {
  std::string_view key, name, picture, data;
};

inline const Alias* FindAlias(std::string_view id) {
  static constexpr Alias kAliases[] = {
      // The stock weapons of the converted BF1943 teams (their beach references resolve to these stock ids).
      {"M1Garand", "M1 GARAND", "awards/images/weapons/size2/m1garand", "M1Garand"},
      {"M1Garand_Assault", "M1 GARAND", "awards/images/weapons/size2/m1garand", "M1Garand_Assault"},
      {"Thompson", "M1A1 THOMPSON", "awards/images/weapons/size2/m1a1thompson", "Thompson"},
      {"Thompson_Assault", "M1A1 THOMPSON", "awards/images/weapons/size2/m1a1thompson", "Thompson_Assault"},
      {"M1911A1", "M1911", "awards/images/weapons/size2/m1911colt45", "M1911A1"},
      // Vietnam weapons: the armory's internal object ids and the catalog keys their Name fields use.
      {"NAM_shg_870", "870MCS", "awards/images/weapons/vietnam/size2/870mcs", "870MCS"},
      {"NAM_shg_870_Frag", "870MCS", "awards/images/weapons/vietnam/size2/870mcs", "870MCS"},
      {"NAM_shg_870_Slug", "870MCS", "awards/images/weapons/vietnam/size2/870mcs", "870MCS"},
      {"870MCS", "870MCS", "awards/images/weapons/vietnam/size2/870mcs", "870MCS"},
      {"NAM_rif_AK47", "AK-47", "awards/images/weapons/vietnam/size2/ak47", "AK47V"},
      {"AK47V", "AK-47", "awards/images/weapons/vietnam/size2/ak47", "AK47V"},
      {"NAM_rif_M14", "M14", "awards/images/weapons/vietnam/size2/m14", "M14V"},
      {"M14V", "M14", "awards/images/weapons/vietnam/size2/m14", "M14V"},
      {"NAM_rif_M16A1", "M16A1", "awards/images/weapons/vietnam/size2/m16", "M16A1V"},
      {"M16A1V", "M16A1", "awards/images/weapons/vietnam/size2/m16", "M16A1V"},
      {"NAM_rif_M1Garand", "GARAND", "awards/images/weapons/vietnam/size2/m1_garand", "Garand"},
      {"Garand", "GARAND", "awards/images/weapons/vietnam/size2/m1_garand", "Garand"},
      {"NAM_smg_M1A1", "M1A1 THOMPSON", "awards/images/weapons/vietnam/size2/m1a2_thompson", "M1A1 Thompson"},
      {"M1A1 Thompson", "M1A1 THOMPSON", "awards/images/weapons/vietnam/size2/m1a2_thompson", "M1A1 Thompson"},
      {"NAM_smg_PPSh", "PPSh", "awards/images/weapons/vietnam/size2/ppsh", "PPShV"},
      {"PPShV", "PPSh", "awards/images/weapons/vietnam/size2/ppsh", "PPShV"},
      {"NAM_smg_MAC10", "MAC-10", "awards/images/weapons/vietnam/size2/mac10", "MAC10V"},
      {"MAC10V", "MAC-10", "awards/images/weapons/vietnam/size2/mac10", "MAC10V"},
      {"NAM_smg_UZI", "UZI", "awards/images/weapons/vietnam/size2/uzi", "UZIV"},
      {"UZIV", "UZI", "awards/images/weapons/vietnam/size2/uzi", "UZIV"},
      {"NAM_sni_M21", "M21", "awards/images/weapons/vietnam/size2/m21", "M21V"},
      {"M21V", "M21", "awards/images/weapons/vietnam/size2/m21", "M21V"},
      {"NAM_sni_M40", "M40", "awards/images/weapons/vietnam/size2/m40", "M40V"},
      {"M40V", "M40", "awards/images/weapons/vietnam/size2/m40", "M40V"},
      {"NAM_sni_SVD", "SVD", "awards/images/weapons/vietnam/size2/svd", "SVDV"},
      {"SVDV", "SVD", "awards/images/weapons/vietnam/size2/svd", "SVDV"},
      {"NAM_lmg_RPK", "RPK", "awards/images/weapons/vietnam/size2/rpk", "RPKV"},
      {"RPKV", "RPK", "awards/images/weapons/vietnam/size2/rpk", "RPKV"},
      {"NAM_lmg_M60", "M60", "awards/images/weapons/vietnam/size2/m60", "M60V"},
      {"M60V", "M60", "awards/images/weapons/vietnam/size2/m60", "M60V"},
      {"NAM_lmg_XM22", "XM22", "awards/images/weapons/vietnam/size2/xm22", "XM22V"},
      {"XM22V", "XM22", "awards/images/weapons/vietnam/size2/xm22", "XM22V"},
      {"NAM_hg_1911", "M1911", "awards/images/weapons/vietnam/size2/m1911", "M1911"},
      {"M1911", "M1911", "awards/images/weapons/vietnam/size2/m1911", "M1911"},
      {"NAM_hg_TT33", "TT-33", "awards/images/weapons/vietnam/size2/tt-33", "TT33V"},
      {"TT33V", "TT-33", "awards/images/weapons/vietnam/size2/tt-33", "TT33V"},
      {"NAM_Flamethower_M1", "M2 FLAMETHROWER", "awards/images/weapons/vietnam/size2/m2_flamethrower", "M2V"},
      {"M2V", "M2 FLAMETHROWER", "awards/images/weapons/vietnam/size2/m2_flamethrower", "M2V"},
      // Vietnam gadgets, launchers and explosives.
      {"NAM_gl_M79", "M79", "awards/images/items/vietnam/size2/m79_thumper", "M79V"},
      {"M79V", "M79", "awards/images/items/vietnam/size2/m79_thumper", "M79V"},
      {"NAM_Handgrenade", "HG-2", "awards/images/items/vietnam/size2/grenade", "HG-2"},
      {"HG-2", "HG-2", "awards/images/items/vietnam/size2/grenade", "HG-2"},
      {"NAM_Knife_US", "KNIFE", "awards/images/items/vietnam/size2/knife", "KNV-1"},
      {"KNV-1", "KNIFE", "awards/images/items/vietnam/size2/knife", "KNV-1"},
      {"NAM_At_mine", "ATM-00", "awards/images/items/size2/atmine", "ATM-00"},
      {"ATM-00", "ATM-00", "awards/images/items/size2/atmine", "ATM-00"},
      {"NAM_at_RPG7", "RPG-7", "awards/images/items/vietnam/size2/rpg-7", "RPG7"},
      {"RPG7", "RPG-7", "awards/images/items/vietnam/size2/rpg-7", "RPG7"},
      {"NAM_gadget_Ammobox", "AMMO BOX", "awards/images/items/vietnam/size2/ammokit", "AMMOBOX-1"},
      {"AMMOBOX-1", "AMMO BOX", "awards/images/items/vietnam/size2/ammokit", "AMMOBOX-1"},
      {"NAM_gadget_Defib", "SYRINGE", "awards/images/items/vietnam/size2/syringe", "SYRINGEV"},
      {"SYRINGEV", "SYRINGE", "awards/images/items/vietnam/size2/syringe", "SYRINGEV"},
      {"NAM_gadget_Medkit", "MEDKIT", "awards/images/items/vietnam/size2/medkit", "MDK-112"},
      {"MDK-112", "MEDKIT", "awards/images/items/vietnam/size2/medkit", "MDK-112"},
      {"NAM_gadget_Mortar", "MORTAR STRIKE", "awards/images/items/vietnam/size2/mortar_strike", "MORTARV"},
      {"MORTARV", "MORTAR STRIKE", "awards/images/items/vietnam/size2/mortar_strike", "MORTARV"},
      {"NAM_gadget_TNT", "TNT", "awards/images/items/vietnam/size2/tnt_charge", "TNTV"},
      {"TNTV", "TNT", "awards/images/items/vietnam/size2/tnt_charge", "TNTV"},
      {"NAM_gadget_Wrench", "BLOWTORCH", "awards/images/items/vietnam/size2/blowtorch", "TORCHV"},
      {"TORCHV", "BLOWTORCH", "awards/images/items/vietnam/size2/blowtorch", "TORCHV"},
  };
  const std::string key = Lower(id);
  for (const Alias& alias : kAliases) {
    if (key == Lower(alias.key)) return &alias;
  }
  for (const Alias& alias : kAliases) {
    if (ContainsToken(key, Lower(alias.key))) return &alias;
  }
  return nullptr;
}

// The id to ask the game's list for.
inline std::string Listed(const std::string& id) {
  if (const Weapon* weapon = Find(id)) return std::string(weapon->like);
  if (const Alias* alias = FindAlias(id); alias && !alias->data.empty()) return std::string(alias->data);
  return id;
}

// Its picture's name for game_images::Find.
inline std::string Picture(const Weapon& weapon) {
  std::string name = "/bf1943/size2/";
  for (const char c : weapon.id) name += c >= 'A' && c <= 'Z' ? char(c + 32) : c;
  return name;
}

// Fallback display name and icon path when the game's list has neither.
inline std::string Name(std::string_view id) {
  if (const Weapon* weapon = Find(id)) return std::string(weapon->name);
  if (const Alias* alias = FindAlias(id)) return std::string(alias->name);
  return {};
}

inline std::string PictureFor(std::string_view id) {
  if (const Weapon* weapon = Find(id)) return Picture(*weapon);
  if (const Alias* alias = FindAlias(id)) return std::string(alias->picture);
  return {};
}

// SoldierEntityData.Weapons holds asset names, unlike the catalog ids in
// the native menu. Keep this mapping local to the hosted equipment display.
inline std::pair<std::string, std::string> Carried(std::string_view asset) {
  if (asset.empty()) return {"None", {}};
  static constexpr std::pair<std::string_view, std::string_view> converted[] = {
      {"bf1943_springfield", "m1903"}, {"bf1943_nambupistol", "Nambu"},
      {"bf1943_m18jap", "M18"}, {"bf1943_m1garandgrenade", "US_riflegrenade"},
      {"bf1943_type5grenade", "JAP_riflegrenade"}, {"bf1943_wrench", "Wrench_US"},
      {"bf1943_expack", "Expack_US"}, {"bf1943_longknife", "US_LongKnife"},
      {"bf1943_bayonetjp", "JAP_Bayonet"}, {"bf1943_bayonetus", "US_Bayonet"},
      {"bf1943_pineapple", "US_Pineapple"}, {"bf1943_type97", "JAP_Type97"}};
  for (const auto& [path, key] : converted) {
    if (asset == path) return {Name(key), PictureFor(key)};
  }
  struct Icon { std::string_view id, name, file; };
  static constexpr Icon weapons[] = {
      {"ru_rgl_aek971", "AEK-971", "aek971"}, {"ul_rif_hk416", "M416", "hk416"},
      {"mec_rgl_steyraug", "AUG", "aug"}, {"ru_shg_saiga12", "Saiga 12", "saiga12"},
      {"us_shg_remington870mcs", "870MCS", "870mcs"}, {"mec_shg_toz194", "TOZ-194", "toz194"},
      {"us_sni_m24", "M24", "m24"}, {"ru_sni_sv98", "SV98", "sv98"}, {"mec_sni_gol", "GOL", "gol"},
      {"us_hg_m9beretta", "M9", "m9beretta"}, {"ru_hg_mp443grach", "MP-443", "mp443grach"},
      {"mec_hg_mp412rex", "MP-412", "mp412rex"}, {"ru_rif_aks74u", "AKS-74U", "aks74u"},
      {"ul_rif_fnscarl", "SCAR-L", "fnscarl"}, {"mec_rif_9a91", "9A-91", "9a91"},
      {"ul_lmg_fnminimi", "M249", "m249fnminimi"}, {"ru_lmg_pkm", "PKM", "pkm"},
      {"mec_lmg_qjy88", "QJY-88", "qjy88"}};
  static constexpr Icon items[] = {
      {"ru_rgl_gp30", "GP-30", "gl_frag"}, {"ul_rgl_hk416", "40mm GL", "gl_frag"},
      {"mec_rgl_m203", "M203", "gl_frag"}, {"ru_at_rpg7", "RPG-7", "rpg7"},
      {"us_at_m136", "M136", "m136"}, {"mec_at_carlgustaf", "M2 CG", "carlgustaf"},
      {"motionsensor", "Sensor", "motionsensor"}, {"tracerdartgun", "Tracer dart", "tracerdartgun"},
      {"powertool", "Repair tool", "powertool"}, {"medkit", "Medkit", "medkit"},
      {"knife", "Knife", "knife"}, {"handgrenade", "Grenade", "grenade"},
      {"c4_explosives", "C4", "c4"}, {"at_mine", "Mine", "atmine"}};
  for (const auto& w : weapons)
    if (asset == w.id) return {std::string(w.name), "awards/images/weapons/size2/" + std::string(w.file)};
  for (const auto& w : items)
    if (asset == w.id) return {std::string(w.name), "awards/images/items/size2/" + std::string(w.file)};
  const std::string name = Name(asset);
  return {name.empty() ? std::string(asset) : name, PictureFor(asset)};
}

}  // namespace bfbc2::pack_weapons
