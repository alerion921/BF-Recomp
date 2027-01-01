#include "bfbc2_game_pages.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <utility>

#include <rex/logging/log_category.h>

#include "bfbc2_game_hud.h"
#include "bfbc2_game_tips.h"
#include "bfbc2_game_ui.h"
#include "bfbc2_host_kits.h"
#include "bfbc2_kits.h"
#include "bfbc2_pack_weapons.h"
#include "bfbc2_progression.h"
#include "bfbc2_settings_access.h"
#include "bfbc2_ui_bridge.h"

namespace bfbc2::pages {
namespace {

using apt::Apt;

std::string_view ActiveSet() {
  UiBridge* bridge = GameUiBridge();
  if (!bridge) return "maps";
  const std::string_view set = kits::SetName(bridge->kit_set.load(std::memory_order_relaxed));
  if (set != "maps") return set;
  char level[64]{};
  while (bridge->loading_lock.test_and_set(std::memory_order_acquire)) {}
  std::memcpy(level, bridge->loading_level, sizeof(level));
  bridge->loading_lock.clear(std::memory_order_release);
  size_t length = 0;
  while (length < sizeof(level) && level[length]) ++length;
  return kits::SetForLevel(set, std::string_view(level, length));
}

std::string Key(std::string_view key) { return key.empty() ? std::string() : "@" + std::string(key); }

bool Hosted() {
  UiBridge* bridge = GameUiBridge();
  return bridge && bridge->hosting.on.load(std::memory_order_relaxed);
}

class Sheet {
 public:
  void Line(std::initializer_list<std::string_view> fields) {
    bool first = true;
    for (std::string_view field : fields) {
      if (!first) text_ += '\t';
      first = false;
      for (const char c : field) text_ += c == '\t' ? ' ' : c == '\r' || c == '\n' ? '\x1e' : c;
    }
    text_ += '\n';
  }
  void List(int id, std::string_view title, bool focus, float weight, std::initializer_list<std::string_view> columns) {
    char head[48];
    std::snprintf(head, sizeof(head), "%.2f", weight);
    text_ += "list\t" + std::to_string(id) + '\t' + std::string(title) + (focus ? "\t1\t" : "\t0\t") + head;
    for (std::string_view c : columns) text_ += '\t' + std::string(c);
    text_ += '\n';
  }
  void Row(int index, std::string_view flags, std::initializer_list<std::string_view> cells) {
    text_ += "row\t" + std::to_string(index) + '\t' + std::string(flags);
    for (std::string_view cell : cells) {
      text_ += '\t';
      for (const char c : cell) text_ += c == '\t' || c == '\r' || c == '\n' ? ' ' : c;
    }
    text_ += '\n';
  }
  void Panel(std::string_view title, float weight = 1) {
    char number[24];
    std::snprintf(number, sizeof(number), "%.2f", weight);
    Line({"panel", title, number});
  }
  void Image(std::string_view picture, int height) {
    if (!picture.empty()) Line({"image", picture, std::to_string(height)});
  }
  void Pair(std::string_view label, std::string_view value) { Line({"pair", label, value}); }
  void Bar(std::string_view label, double value) {
    char number[24];
    std::snprintf(number, sizeof(number), "%.4f", value);
    Line({"bar", label, number});
  }
  std::string Take() { return std::move(text_); }

 private:
  std::string text_;
};

bool Shown(Apt& apt, uint32_t clip) {
  return apt.Defined(clip) && apt.Number(clip, "_visible", 1) != 0 && apt.Number(clip, "_alpha", 100) > 1;
}
std::string Text(Apt& apt, uint32_t array, int index) { return apt.String(apt.At(array, index)); }

std::string ScoreName(Apt& apt, uint32_t row, bool local_host) {
  if (local_host) {
    const auto profile = ReadSetting<std::string>("bfbc2.user_profile_name", "");
    if (!profile.empty()) return profile;
  }
  return Text(apt, row, 0);
}

double Value(Apt& apt, uint32_t array, int index, double fallback = 0) { return apt.Number(apt.At(array, index), fallback); }
std::string Whole(double value) { return std::to_string(static_cast<long long>(value)); }
std::string Of(double part, double all) { return Whole(part) + " / " + Whole(all); }
std::string Hours(double seconds) {
  const long long s = seconds > 0 ? static_cast<long long>(seconds) : 0;
  char text[32];
  std::snprintf(text, sizeof(text), "%lld:%02lld:%02lld", s / 3600, s / 60 % 60, s % 60);
  return text;
}
// Bad Company 2's own four classes in the order its unlock and stats data keep them.
std::string KitName(int kit) {
  constexpr const char* kNames[] = {"@KIT_ASSAULT", "@KIT_ENGINEER", "@KIT_MEDIC", "@KIT_RECON"};
  return kit >= 0 && kit < 4 ? kNames[kit] : "@MP_KIT_UNKNOWN";
}

// A squad mate's normalized sign, named for the set whose kits are selected.
std::string SquadKit(int kit) {
  if (kit < 0 || kit > 4) return "@MP_KIT_UNKNOWN";
  return "@" + std::string(kits::LabelKey(kit, ActiveSet()));
}

struct Builder {
  Apt& apt;
  const Place& place;
  Nav& nav;
  Sheet out;
  uint32_t game = 0, owner = 0, page = 0;  // extern; what has the d-pad; the page's object (what goes back)
  std::string back;                        // the name of the function that goes back

  bool deploying = false;

  uint32_t Game(const std::string& name) { return apt.Member(game, name); }

  NavList& Nav_(size_t list) {
    if (nav.lists.size() <= list) nav.lists.resize(list + 1);
    return nav.lists[list];
  }

  void Title(std::string_view section, std::string_view title) { out.Line({"page", section, title}); }

  // dice.Menu and dice.MenuLogic: rows by their entries; a row with several values has arrows.
  int MenuRows(int id, uint32_t menu, std::string_view title, bool focus, float weight = 1) {
    const uint32_t entries = apt.Member(menu, "_entries");
    const int count = apt.Length(entries), selected = int(apt.Number(menu, "_cur_sel", 0));
    if (count < 1) return 0;
    NavList& list = Nav_(size_t(id));
    list.selected = selected;
    list.menu = menu;
    list.off.assign(size_t(count), false);
    out.List(id, title, focus, weight, {});
    std::string hint;
    int known = 0;
    for (int i = 0; i < count; ++i) {
      const uint32_t entry = apt.At(entries, i), clip = apt.Member(entry, "clip");
      const bool off = apt.Number(entry, "disabled", 0) != 0;
      list.off[size_t(i)] = off;
      const std::string named = Key(apt.String(apt.Member(entry, "desc")));
      std::string label = apt.Length(apt.Member(clip, "contentArray")) > 0 ? named : apt.Caption(clip);
      if (label.empty()) label = named;
      std::string flags;
      if (i == selected) flags += 's';
      if (off) flags += 'd';
      if (i == selected) hint = apt.String(apt.Member(entry, "hint"));
      const uint32_t values = apt.Member(clip, "contentArray");
      if (const int all = apt.Length(values); all > 0) {
        const int at = int(apt.Number(clip, "contentNum", 0));
        const uint32_t value = apt.At(values, at);
        std::string shown = apt.String(apt.Member(value, "disp"));
        if (shown.empty()) shown = apt.String(value);
        flags += 'v';
        out.Row(i, flags, {label, shown, at > 0 ? "1" : "0", at + 1 < all ? "1" : "0"});
      } else if (label.empty()) {
        out.Row(i, "h", {""});  // a line between the rows
        continue;
      } else {
        out.Row(i, flags, {label});
      }
      ++known;
    }
    if (!hint.empty()) out.Line({"hint", Key(hint)});
    return known;
  }

  void Prompts() {
    const uint32_t actions = apt.Member(place.common, "actions");
    constexpr uint32_t kCodes[13] = {0, apt::kA, apt::kB, apt::kX, apt::kY, apt::kStart, apt::kSelect, apt::kRT, apt::kLT,
                                     0, 0, apt::kLB, apt::kRB};
    for (int i = 1; i < 13; ++i) {
      const uint32_t action = apt.At(actions, i);
      if (i == 1 && deploying) {
        out.Line({"prompt", std::to_string(apt::kCancelDeploy), "Cancel deployment"});
        continue;
      }
      if (!kCodes[i] || !action || apt.Number(action, "isShown", 0) == 0 || apt.Number(action, "isEnabled", 0) == 0) continue;
      std::string text = apt.Caption(apt.Member(action, "textClip"));
      if (place.in_level && (text.find("GAMERCARD") != std::string::npos || text.find("GAMER_CARD") != std::string::npos)) {
        out.Line({"prompt", std::to_string(kCodes[i]), "Players & friends"});
        continue;
      }
      // Omit console services without a PC equivalent.
      // The server browser is a page and a row of ours.
      for (const char* gone : {"SERVER BROWSER", "BACK TO PAUSE", "GAMERCARD", "GAMER_CARD", "PARTY", "ACHIEVEMENT", "DUMMY", "MESSAGES", "MUTE"}) {
        if (text.find(gone) != std::string::npos) text.clear();
      }
      if (!text.empty()) out.Line({"prompt", std::to_string(kCodes[i]), Key(text)});
    }
  }

  void Tabs() {
    if (nav.tabs) return;  // the page gave its own (the results between two rounds)
    for (uint32_t at : {page, owner}) {
      for (int up = 0; up < 3 && apt.Defined(at); ++up) {
        at = apt.Member(at, "_parent");
        const uint32_t tabs = apt.Member(at, "tabs"), names = apt.Member(tabs, "tArray");
        const int count = apt.Length(names);
        if (count < 2) continue;
        if (!Shown(apt, tabs)) return;
        nav.tab = int(apt.Number(tabs, "currentTab", 0));
        nav.tabs = count;
        nav.tab_owner = tabs;
        nav.tab_name = "currentTab";
        const int shown = place.level_page != "loading" && place.tab_goal >= 0 ? place.tab_goal : nav.tab;
        for (int i = 0; i < count; ++i) {
          out.Line({"tab", apt.String(apt.Member(apt.At(names, i), "txt")), i == shown ? "1" : "0"});
        }
        return;
      }
    }
  }

  // Texts, bars and counts.
  uint32_t WeaponData(const std::string& weapon) {
    if (weapon.empty()) return 0;
    const std::string listed = pack_weapons::Listed(weapon);
    const std::string names[] = {listed, weapon, pack_weapons::Name(weapon)};
    for (const std::string& id : names) {
      if (id.empty()) continue;
      uint32_t data = Game("unlockWeaponData$" + id);
      if (apt.Length(data) > 0) return data;
      data = Game("weaponData$" + id);
      if (apt.Length(data) > 0) return data;
    }
    return 0;
  }
  // A weapon's name and picture. Asking the game for one makes a whole list of values each time, so they are kept, and
  // a page with many of them gets a few at each look (all the collectables at every look ran the engine out of values:
  // the game stopped). Misses are kept too, so a failed id cannot spend the budget on every page.
  const std::pair<std::string, std::string>& WeaponLook(const std::string& id) {
    static const std::pair<std::string, std::string> kNone;
    static std::map<std::string, std::pair<std::string, std::string>> known;
    if (id.empty()) return kNone;
    if (const auto it = known.find(id); it != known.end()) return it->second;
    // The pack's own weapons, the converted BF1943 teams' stock weapons and Vietnam's weapons and items know their
    // names and icon files; the game's list does not reliably have either.
    if (const auto* pack = pack_weapons::Find(id)) {
      return known.emplace(id, std::pair(std::string(pack->name), pack_weapons::Picture(*pack))).first->second;
    }
    // Ours (bfbc2_progression.cpp): it has the picture of the one that gives more magazines.
    if (id == progression::kMagazineUpgrade) {
      const std::string picture = WeaponLook("sp_ammsupp").second;
      if (picture.empty()) {
        static const std::pair<std::string, std::string> kBare{"MAG UPGR", ""};
        return kBare;
      }
      return known.emplace(id, std::pair(std::string("MAG UPGR"), picture)).first->second;
    }
    if (pack_weapons::FindAlias(id)) {
      return known.emplace(id, std::pair(pack_weapons::Name(id), pack_weapons::PictureFor(id))).first->second;
    }
    if (looked_up_ >= 16) return kNone;
    ++looked_up_;
    const size_t mark = apt.Mark();
    const uint32_t data = WeaponData(id);
    std::string name = Text(apt, data, 10), picture = Text(apt, data, 3);
    if (name.empty()) name = Text(apt, data, 0);
    apt.Release(mark);
    return known.emplace(id, std::pair(std::move(name), std::move(picture))).first->second;
  }
  int looked_up_ = 0;
  std::string WeaponName(const std::string& id) { return WeaponLook(id).first; }
  std::string WeaponPicture(const std::string& id) { return WeaponLook(id).second; }
  void Weapon(const std::string& id, bool text = true, float weight = 1, int words = 12) {
    if (id == progression::kMagazineUpgrade) {
      const auto& look = WeaponLook(id);
      out.Panel(look.first, weight);
      out.Image(look.second, 96);
      if (text) out.Line({"text", "10 more bullets in every magazine of your main weapon."});
      return;
    }
    const auto* pack = pack_weapons::Find(id);
    const bool alias = !pack && pack_weapons::FindAlias(id) != nullptr;
    const uint32_t data = WeaponData(id);
    const bool has_data = apt.Length(data) >= 8;
    std::string name, picture;
    if (pack) {
      name = pack->name;
      picture = pack_weapons::Picture(*pack);
    } else if (alias) {
      name = pack_weapons::Name(id);
      picture = pack_weapons::PictureFor(id);
    } else if (has_data) {
      name = Text(apt, data, 10);
      picture = Text(apt, data, 3);
      if (name.empty()) name = Text(apt, data, 0);
    }
    if (name.empty() && picture.empty()) {
      const auto& look = WeaponLook(id);
      name = look.first;
      picture = look.second;
    }
    if (name.empty() && picture.empty() && !has_data) return;
    out.Panel(name, weight);
    out.Image(picture, 96);
    if (has_data) {
      const double damage = Value(apt, data, 7), accuracy = Value(apt, data, 4), rate = Value(apt, data, 5);
      if (damage > 0 || accuracy > 0 || rate > 0) {
        out.Bar("@STAT_DAMAGE", damage);
        out.Bar("@STAT_ACCURACY", accuracy);
        out.Bar("@STAT_RATE_OF_FIRE", rate);
      }
      // The words are about the weapon that lends its numbers.
      if (const std::string about = text && !pack ? Text(apt, data, words) : std::string(); !about.empty()) out.Line({"text", about});
    }
  }
  void Stats(uint32_t stats, int most) {
    for (int i = 0; i < std::min(apt.Length(stats), most); ++i) {
      const uint32_t stat = apt.At(stats, i);
      out.Pair(Text(apt, stat, 0),
               Text(apt, stat, 1) + '\x1f' + Text(apt, stat, 2) + '\x1f' + Text(apt, stat, 3) + '\x1f' + Text(apt, stat, 4));
    }
  }
  // One rank array per sheet. Each extern lookup allocates Flash values.
  uint32_t rank_data_ = 0;
  uint32_t RankData() {
    if (!rank_data_) rank_data_ = Game("rankData");
    return rank_data_;
  }
  std::string RankName(int rank) {
    if (rank < 0) return {};
    const std::string name = Text(apt, apt.At(RankData(), rank), 1);
    return name;
  }

  std::string RankPicture(int rank) {
    if (rank <= 0) return {};
    const std::string picture = Text(apt, apt.At(RankData(), rank), 2);
    if (!picture.empty()) return picture;
    char path[64];
    std::snprintf(path, sizeof(path), "awards/images/ranks/r%03d", std::min(rank, 50));
    return path;
  }

  // ---- Campaign

  void NewCampaign() {
    Title("@VERTICAL_SINGLEPLAYER", "@MENU_SP_NEW_GAME");
    const int selected = int(apt.Number(apt.Member(owner, "menu_sp"), "_cur_sel", 1));
    NavList& list = Nav_(0);
    list.selected = selected;
    list.off.assign(3, false);
    out.List(0, "", true, 1, {});
    constexpr const char* kNames[] = {"@MENU_DIFFICULTY_EASY", "@MENU_DIFFICULTY_NORMAL", "@MENU_DIFFICULTY_HARD"};
    for (int i = 0; i < 3; ++i) out.Row(i, i == selected ? "s" : "", {kNames[i]});
    if (selected >= 0 && selected < 3) {
      out.Panel(kNames[selected]);
      out.Line({"text", "@HINT_DIFFICULTY_LEVEL_" + std::to_string(selected)});
    }
  }

  bool Campaign() {
    const uint32_t list = apt.Member(owner, "levelList"), data = apt.Member(list, "_data");
    const int count = apt.Length(data), selected = int(apt.Number(list, "_cur_sel", 0));
    if (count < 1) return false;
    Title("@VERTICAL_SINGLEPLAYER", "@MENU_SP_MY_CAMPAIGN");
    NavList& rows = Nav_(0);
    rows.selected = selected;
    rows.off.assign(size_t(count), false);
    out.List(0, "", true, 1, {});
    for (int i = 0; i < count; ++i) {
      const uint32_t row = apt.At(data, i);
      const bool heading = Text(apt, row, 0) == "DIVIDER";
      rows.off[size_t(i)] = heading;
      out.Row(i, heading ? "h" : i == selected ? "s" : "", {Text(apt, row, 1)});
    }
    uint32_t level = apt.At(data, selected);
    const std::string kind = Text(apt, level, 2);
    if (kind == "$resume") level = apt.At(data, count - 1);  // the latest one
    if (kind == "$newgame") level = apt.At(Game("levelList$singleplayer"), 0);
    out.Panel(Text(apt, level, 1));
    out.Image(Text(apt, level, 4), 200);
    const uint32_t found = Game("mapCompletion$" + Text(apt, level, 3));
    if (kind != "$newgame" && apt.Length(found) > 8) {
      out.Pair("@PC_STATIONS", Of(Value(apt, found, 7), Value(apt, found, 8)));
      int weapons = 0, all = 0;
      for (int i = 14; i + 1 < apt.Length(found); i += 2, ++all) weapons += Value(apt, found, i + 1) != 0;
      if (all) out.Pair("@PC_WEAPONS", Of(weapons, all));
      out.Line({"head", "@PC_FINISHED"});
      constexpr std::pair<const char*, int> kLevels[] = {
          {"@MENU_DIFFICULTY_EASY", 11}, {"@MENU_DIFFICULTY_NORMAL", 5}, {"@MENU_DIFFICULTY_HARD", 6}};
      for (const auto& [name, at] : kLevels) out.Pair(name, Value(apt, found, at) != 0 ? "PC_YES" : "@PC_NO");
    }
    return true;
  }

  bool Collectables() {
    const uint32_t from = apt.Defined(apt.Member(owner, "gridData")) ? owner : page;
    const uint32_t items = Game("collectiblesGrid");
    if (apt.Length(items) < 1) return false;
    const int cx = int(apt.Number(from, "curX", 0)), cy = int(apt.Number(from, "curY", 0));
    Title("@VERTICAL_SINGLEPLAYER", "@MENU_SP_COLLECTIBLES");
    uint32_t chosen = 0;
    int columns = 1, rows = 1, got = 0;
    for (int i = 0; i < apt.Length(items); ++i) {
      const uint32_t item = apt.At(items, i);
      columns = std::max(columns, int(Value(apt, item, 3)) + 1);
      rows = std::max(rows, int(Value(apt, item, 4)) + 1);
      got += Value(apt, item, 5) != 0;
      if (int(Value(apt, item, 3)) == cx && int(Value(apt, item, 4)) == cy) chosen = item;
    }
    if (back != "ret") {
      nav.grid = from;
      out.Line({"grid", std::to_string(columns), std::to_string(rows)});
      for (int i = 0; i < apt.Length(items); ++i) {
        const uint32_t item = apt.At(items, i);
        std::string flags = Value(apt, item, 5) != 0 ? "o" : "l";
        if (item == chosen) flags += 's';
        out.Line({"tile", Text(apt, item, 3), Text(apt, item, 4), flags, WeaponName(Text(apt, item, 1)), WeaponPicture(Text(apt, item, 1))});
      }
    }
    if (chosen) {
      const std::string id = Text(apt, chosen, 1);
      Weapon(id, true, 0.55f, 1);
      const std::string level = Text(apt, chosen, 6);
      out.Pair("@PC_FOUND_IN", level.empty() ? "@SP_COLLECTIBLES_ALL_LEVELS" : level);
      out.Pair("@PC_FOUND", Of(got, apt.Length(items)));
    }
    return true;
  }

  // ---- Matches

  // The pages with a game mode, a map and so on, and what the chosen ones are.
  bool Match(std::string_view section, std::string_view title) {
    Title(section, title);
    const uint32_t menu = apt.Member(owner, "cmenu");
    const bool coop = section == "@VERTICAL_COOP";
    if (MenuRows(0, menu, "", true) < 1) return false;
    Nav_(0).enters = true;
    const auto chosen = [&](const char* name) {
      const uint32_t clip = apt.Member(owner, name);
      return apt.At(apt.Member(clip, "contentArray"), int(apt.Number(clip, "contentNum", 0)));
    };
    out.Panel("");
    out.Image(apt.String(apt.Member(chosen("toggle_level"), "img")), 190);
    if (coop) {
      out.Line({"head", "@MP_GAMEMODE_ONSLAUGHT_NAME"});
      out.Line({"text", "@MP_GAMEMODE_DESCRIPTION_ONSLAUGHT"});
    } else if (const uint32_t mode = chosen("toggle_gamemode")) {
      std::string id = apt.String(apt.Member(mode, "id"));
      for (char& c : id) c = c >= 'a' && c <= 'z' ? char(c - 32) : c;
      out.Line({"head", apt.String(apt.Member(mode, "disp"))});
      out.Line({"text", "@MP_GAMEMODE_DESCRIPTION_" + id});
    }
    if (const uint32_t level = chosen("toggle_level")) {
      out.Line({"head", apt.String(apt.Member(level, "disp"))});
      out.Line({"text", apt.String(apt.Member(level, "longdesc"))});
    }
    // bfbc2_game_ui.cpp takes the key on these two pages.
    if (title == "@MENU_COOP_PRIVATE" || title == "@MENU_COOP_PUBLIC") {
      out.Line({"text", "@PC_MORE_SETTINGS_WHY"});
      out.Line({"prompt", std::to_string(apt::kStart), "@PC_MORE_SETTINGS"});
    }
    return true;
  }

  void Friends(int id, uint32_t list, bool focus, float weight, std::string_view title) {
    const uint32_t data = Game("onlineFriends");
    const int count = apt.Length(data), selected = int(apt.Number(list, "_cur_sel", 0));
    NavList& rows = Nav_(size_t(id));
    rows.selected = selected;
    rows.off.assign(size_t(count), false);
    rows.enters = false;
    out.List(id, title, focus, weight, {"::", ":0.5:r"});
    for (int i = 0; i < count; ++i) {
      const uint32_t row = apt.At(data, i);
      out.Row(i, focus && i == selected ? "s" : "", {Text(apt, row, 0), Value(apt, row, 3) != 0 ? "@PC_CAN_JOIN" : ""});
    }
    if (!count) out.Row(0, "d", {"@PC_NO_FRIENDS"});
  }

  bool WithFriends() {
    const uint32_t from = apt.Defined(apt.Member(page, "playgroup")) ? page : owner;
    if (!apt.Defined(apt.Member(from, "playgroup"))) return false;
    Title("@VERTICAL_MULTIPLAYER", "@MENU_MP_PLAY_WITH_FRIEND");
    nav.page = from;
    const int focus = int(apt.Number(from, "focus", 1));  // 1 menu, 2 squad, 3 the match, 4 friends
    constexpr int kList[5] = {0, 0, 1, 3, 2};
    nav.focus = focus >= 1 && focus <= 4 ? kList[focus] : 0;
    NavList& menu = Nav_(0);
    menu.off.assign(1, false);
    menu.state = "menu";
    out.List(0, "@PC_SQUAD_OPTIONS", nav.focus == 0, 1, {});
    out.Row(0, nav.focus == 0 ? "s" : "", {apt.Caption(apt.Member(from, "mainOptText"))});
    const uint32_t squad = apt.Path(from, {"playgroup", "squad", "squadList"}), members = Game("onlineCouch");
    NavList& mates = Nav_(1);
    mates.selected = int(apt.Number(squad, "_cur_sel", 0));
    mates.off.assign(size_t(apt.Length(members)), false);
    mates.enters = false;
    mates.state = "squad";
    if (apt.Length(members) > 0) {
      out.List(1, "@MENU_TITLE_SQUAD", nav.focus == 1, 1, {});
      for (int i = 0; i < apt.Length(members); ++i) {
        out.Row(i, nav.focus == 1 && i == mates.selected ? "s" : "", {Text(apt, apt.At(members, i), 0)});
      }
    }
    if (const uint32_t setup = apt.Member(from, "gameMenu"); Shown(apt, setup) && Shown(apt, apt.Member(from, "gameSetup"))) {
      MenuRows(3, setup, "@PC_MATCH", nav.focus == 3);
      Nav_(3).state = "gameSetup";
    }
    Friends(2, apt.Path(from, {"friendsList", "friendlist"}), nav.focus == 2, 1, "@MP_FRIENDS");
    Nav_(2).state = "friends";
    return true;
  }

  bool TeamMatch() {
    uint32_t from = page;
    if (!apt.Defined(apt.Member(from, "teamData"))) from = apt.Member(page, "_parent");
    if (!apt.Defined(apt.Member(from, "teamData"))) return false;
    Title("@VERTICAL_MULTIPLAYER", "@MENU_PRIVATE_TEAM_MATCH");
    const int focus = int(apt.Number(from, "focus", 2));  // 1 teams, 2 menu, 3 invite
    if (focus == 3) {
      Friends(0, apt.Path(from, {"invitePopup", "friendsList", "friendlist"}), true, 1, "@MP_INVITE_FRIEND");
    } else {
      MenuRows(0, apt.Path(from, {"gameMenu", "gameList"}), "", focus == 2, 1.1f);
    }
    const uint32_t active = apt.Member(from, "activeList");
    for (int team = 0; team < 2; ++team) {
      const uint32_t clip = apt.Path(from, {"teams", team ? "teamTwo" : "teamOne"}), data = apt.At(apt.Member(from, "teamData"), team);
      NavList& rows = Nav_(size_t(team + 1));
      rows.selected = int(apt.Number(apt.Member(clip, "teamList"), "_cur_sel", 0));
      rows.off.assign(size_t(apt.Length(data)), focus != 1);
      const bool here = focus == 1 && apt.Defined(active) && active == clip;
      if (here) nav.focus = team + 1;
      out.List(team + 1, team ? "@TAB_TEAM_TWO" : "@TAB_TEAM_ONE", here, 1, {});
      for (int i = 0; i < apt.Length(data); ++i) {
        const uint32_t row = apt.At(data, i);
        const int kind = int(Value(apt, row, 2));
        out.Row(i, std::string(here && i == rows.selected ? "s" : "") + (kind ? "d" : ""),
                {kind == 2 ? "@MP_EMPTY_SLOT" : kind == 1 ? "@MP_REQUIRED_SLOT" : Text(apt, row, 1)});
      }
    }
    const uint32_t limits = apt.Member(from, "limits");
    if (apt.Number(from, "okToStart", 1) == 0) {
      const double missing = apt.Number(limits, "numPlayersTxtVal", 0);
      out.Line({"note", missing > 0 ? "@PC_PLAYERS_NEEDED\x1f" + Whole(missing) : std::string("@PC_TEAMS_UNEVEN")});
    }
    return true;
  }

  // ---- The player

  bool Unlocks() {
    const uint32_t items = Game("unlockGrid");
    if (!apt.Defined(apt.Member(owner, "gridData")) && !apt.Defined(apt.Member(page, "gridData"))) {
      return ZoomedUnlock();
    }
    const uint32_t from = apt.Defined(apt.Member(owner, "gridData")) ? owner : page;
    const uint32_t range = apt.At(Game("unlockHeaders"), int(apt.Number(from, "virtualPage", 0)));
    if (apt.Length(items) < 1 || apt.Length(range) < 3) return false;
    Title("@VERTICAL_MULTIPLAYER", "@MENU_MP_WNG");
    const int first = int(Value(apt, range, 1)), last = int(Value(apt, range, 2));
    const int cx = int(apt.Number(from, "curX", 0)), cy = int(apt.Number(from, "curY", 0));
    int columns = 1, rows = 1;
    std::vector<uint32_t> shown;
    uint32_t chosen = 0;
    for (int i = 0; i < apt.Length(items); ++i) {
      const uint32_t item = apt.At(items, i);
      const int x = int(Value(apt, item, 7)), y = int(Value(apt, item, 8));
      if (x < first || x >= last) continue;
      shown.push_back(item);
      columns = std::max(columns, x - first + 1);
      rows = std::max(rows, y + 1);
      if (x - first == cx && y == cy) chosen = item;
    }
    if (apt.Number(from, "zoomMode", 0) == 0) {
      nav.grid = from;
      out.Line({"grid", std::to_string(columns), std::to_string(rows), "1"});
      for (int kit = 0; kit < 5 && kit * 2 < rows; ++kit) {
        out.Line({"group", std::to_string(kit * 2), std::to_string(kit < 4 ? 2 : rows - 8), kit < 4 ? KitName(kit) : "@PC_ALL_KITS"});
      }
      for (const uint32_t item : shown) {
        std::string name = Text(apt, item, 10);
        if (name.empty()) name = WeaponName(Text(apt, item, 0));
        std::string flags = Value(apt, item, 3) != 0 ? "o" : "l";
        if (item == chosen) flags += 's';
        out.Line({"tile", Whole(Value(apt, item, 7) - first), Text(apt, item, 8), flags, name, WeaponPicture(Text(apt, item, 0))});
      }
    }
    if (chosen) UnlockDetails(chosen, apt.Number(from, "zoomMode", 0) != 0);
    return true;
  }
  bool ZoomedUnlock() {
    // In the details the d-pad belongs to biginfo; the grid's object is where Back leads.
    return false;
  }
  void UnlockDetails(uint32_t item, bool zoomed) {
    const std::string id = Text(apt, item, 0);
    Weapon(id, true, 0.5f);
    if (Value(apt, item, 3) == 0) {
      out.Line({"head", "@PC_LOCKED"});
      if (const int rank = int(Value(apt, item, 13, -1)); rank >= 0) {
        out.Pair("@PC_NEEDS_RANK", RankName(rank));
        out.Image(RankPicture(rank), 84);
      } else if (const int bucket = int(Value(apt, item, 14, -1)); bucket >= 0) {
        out.Pair("@MP_SCOREBUCKET_" + std::to_string(bucket), Text(apt, item, 15));
      }
    }
    if (const double skill = Value(apt, item, 6); skill > 0) out.Pair("@PC_PROFICIENCY", Whole(skill));
    if (zoomed) {
      out.Panel("@PC_MY_STATS", 0.5f);
      Stats(Game("statsFromPesistenceWeapon$" + id), 8);
    }
  }

  bool Vehicles() {
    const uint32_t items = Game("vehicleGrid");
    const uint32_t from = apt.Defined(apt.Member(owner, "gridData")) ? owner : page;
    if (apt.Length(items) < 1 || !apt.Defined(apt.Member(from, "gridData"))) return false;
    Title("@VERTICAL_MULTIPLAYER", "@TAB_MP_VEHICLES");
    const bool zoomed = apt.Number(from, "zoomMode", 0) != 0;
    const int cx = int(apt.Number(from, "curX", 0)), cy = int(apt.Number(from, "curY", 0));
    int columns = 1, rows = 1;
    uint32_t chosen = 0;
    for (int i = 0; i < apt.Length(items); ++i) {
      const uint32_t item = apt.At(items, i);
      const int x = int(Value(apt, item, 1)), y = int(Value(apt, item, 2));
      columns = std::max(columns, x + 1);
      rows = std::max(rows, y + 1);
      if (x == cx && y == cy) chosen = item;
    }
    if (!zoomed) {
      nav.grid = from;
      out.Line({"grid", std::to_string(columns), std::to_string(rows)});
      for (int i = 0; i < apt.Length(items); ++i) {
        const uint32_t item = apt.At(items, i);
        out.Line({"tile", Text(apt, item, 1), Text(apt, item, 2), item == chosen ? "os" : "o", Text(apt, item, 8), Text(apt, item, 4)});
      }
    }
    if (chosen) {
      out.Panel(Text(apt, chosen, 8), 0.5f);
      out.Image(Text(apt, chosen, 4), 96);
      out.Line({"note", Text(apt, chosen, 7)});
      if (const double skill = Value(apt, chosen, 5); skill > 0) out.Pair("@PC_PROFICIENCY", Whole(skill));
      Stats(Game("statsFromPesistenceVehicle$" + Text(apt, chosen, 0)), 6);
      out.Line({"text", Text(apt, chosen, 3)});
    }
    return true;
  }

  bool Awards() {
    const uint32_t items = Game("awardGrid");
    const uint32_t from = apt.Defined(apt.Member(owner, "gridData")) ? owner : page;
    if (apt.Length(items) < 1 || !apt.Defined(apt.Member(from, "gridData"))) return false;
    Title("@VERTICAL_MULTIPLAYER", "@TAB_MP_AWARDS");
    const int cx = int(apt.Number(from, "curX", 0)), cy = int(apt.Number(from, "curY", 0));
    int columns = 1, rows = 1, taken = 0;
    uint32_t chosen = 0;
    for (int i = 0; i < apt.Length(items); ++i) {
      const uint32_t item = apt.At(items, i);
      const int x = int(Value(apt, item, 4)), y = int(Value(apt, item, 5));
      columns = std::max(columns, x + 1);
      rows = std::max(rows, y + 1);
      taken += Value(apt, item, 7) > 0;
      if (x == cx && y == cy) chosen = item;
    }
    if (apt.Number(from, "bIsZoomed", 0) == 0) {
      nav.grid = from;
      out.Line({"grid", std::to_string(columns), std::to_string(rows)});
      for (int i = 0; i < apt.Length(items); ++i) {
        const uint32_t item = apt.At(items, i);
        const double count = Value(apt, item, 7);
        std::string flags = count > 0 ? "o" : "l";
        if (item == chosen) flags += 's';
        out.Line({"tile", Text(apt, item, 4), Text(apt, item, 5), flags, count > 0 ? Whole(count) : "", Text(apt, item, 0)});
      }
    }
    if (chosen) {
      const uint32_t more = Game("awardDetails$" + Text(apt, chosen, 9));
      out.Panel(Text(apt, chosen, 1) + '\x1f' + Text(apt, more, 10) + '\x1f' + Text(apt, more, 11) + '\x1f' + Text(apt, more, 12), 0.5f);
      out.Image(Text(apt, chosen, 0), 150);
      out.Line({"text", Text(apt, chosen, 2)});
      for (int i = 0; i < 2; ++i) {
        const std::string what = Text(apt, more, 2 * i + 2);
        if (!what.empty()) out.Pair(what, Text(apt, more, 2 * i + 3));
      }
      out.Pair("@PC_TIMES_WON", Whole(Value(apt, chosen, 7)));
      out.Pair("@PC_AWARDS_WON", Of(taken, apt.Length(items)));
    }
    return true;
  }

  void DogTags() {
    Title("@VERTICAL_MULTIPLAYER", "@TAB_MP_DOGTAGS");
    const uint32_t data = Game("dogTagList"), list = apt.Member(owner, "friendlist");
    const int count = apt.Length(data), selected = int(apt.Number(list, "_cur_sel", 0));
    NavList& rows = Nav_(0);
    rows.selected = selected;
    rows.off.assign(size_t(count), false);
    out.List(0, "", true, 1, {"@PC_NAME::", "@TAB_MP_DOGTAGS:0.4:r"});
    for (int i = 0; i < count; ++i) {
      const uint32_t row = apt.At(data, i);
      out.Row(i, i == selected ? "s" : "", {Text(apt, row, 0), Text(apt, row, 2)});
    }
    if (!count) out.Row(0, "d", {"@PC_NO_DOGTAGS"});
    out.Panel("@TAB_MP_DOGTAGS", 0.6f);
    out.Pair("@PC_TOTAL", apt.String(Game("dogTagTotal")));
    out.Pair("@PC_DIFFERENT_PLAYERS", apt.String(Game("dogTagUnique")));
    if (const uint32_t row = apt.At(data, selected)) {
      out.Line({"head", Text(apt, row, 0)});
      out.Pair("@PC_TAKEN", Text(apt, row, 2));
      out.Pair("@PC_WORTH", Text(apt, row, 4));
      out.Pair("@PC_GOLD", Text(apt, row, 11));
      out.Pair("@PC_SILVER", Text(apt, row, 12));
      out.Pair("@PC_BRONZE", Text(apt, row, 13));
    }
  }

  void MyStats() {
    Title("@VERTICAL_MULTIPLAYER", "@TAB_MP_YOURMY_STATS");
    const uint32_t stats = Game("playerStats"), scores = Game("kitScores"), ranks = Game("rankData");
    double total = 0;
    for (int i = 0; i < 6; ++i) total += Value(apt, scores, i);
    int rank = -1;
    for (int i = 0; i < apt.Length(ranks) && total >= Value(apt, apt.At(ranks, i), 0); ++i) rank = i;
    out.Panel("@PC_RANK");
    if (rank >= 0) out.Line({"head", RankName(rank)});
    out.Image(RankPicture(rank), 130);
    const double from = rank >= 0 ? Value(apt, apt.At(ranks, rank), 0) : 0;
    if (rank + 1 < apt.Length(ranks)) {
      const double to = Value(apt, apt.At(ranks, rank + 1), 0);
      out.Bar(RankName(rank + 1), to > from ? (total - from) / (to - from) : 0);
      out.Pair("@PC_TO_NEXT_RANK", Of(total - from, to - from));
    }
    out.Pair("@PC_SCORE", Text(apt, stats, 0));
    out.Pair("@MP_KILLS", Text(apt, stats, 1));
    out.Pair("@PC_DEATHS", Text(apt, stats, 2));
    out.Pair("@PC_KD", apt.String(Game("kdRatio$" + Text(apt, stats, 1) + "," + Text(apt, stats, 2))));
    out.Panel("@PC_SCORES");
    for (int kit = 0; kit < 4; ++kit) out.Pair(KitName(kit), Whole(Value(apt, scores, kit)));
    out.Pair("@TAB_MP_VEHICLES", Whole(Value(apt, scores, 4)));
    out.Pair("@TAB_MP_AWARDS", Whole(Value(apt, scores, 5)));
    out.Pair("@PC_TOTAL", Whole(total));
    out.Panel("@PC_FAVOURITES");
    if (const std::string weapon = Text(apt, stats, 12); !weapon.empty()) {
      out.Line({"head", WeaponName(weapon)});
      out.Image(WeaponPicture(weapon), 74);
      Stats(Game("statsFromPesistenceWeapon$" + weapon), 3);
    }
    if (const std::string vehicle = Text(apt, stats, 16); !vehicle.empty()) {
      out.Line({"head", vehicle});
      Stats(Game("statsFromPesistenceVehicle$" + vehicle), 3);
    }
  }

  bool Leaderboards() {
    const uint32_t list = apt.Member(owner, "flist");
    if (!apt.Defined(list)) return false;
    const uint32_t order = apt.Member(owner, "sortArray");
    const bool coop = Text(apt, order, 2) == "c";
    Title(coop ? "@VERTICAL_COOP" : "@VERTICAL_MULTIPLAYER", "@MENU_MP_LEADERBOARDS");
    const uint32_t data = Game("leaderboardList"), own = Game("leaderboardLocalUserInfo");
    const bool waiting = Shown(apt, apt.Member(owner, "waiting"));
    const int count = waiting ? 0 : apt.Length(data), selected = int(apt.Number(list, "_cur_sel", 0));
    const int sorted = int(apt.Number(owner, "currentSort", 1));
    NavList& rows = Nav_(0);
    rows.selected = selected;
    rows.off.assign(size_t(count), false);
    rows.enters = false;
    const auto column = [&](int at, const char* name, const char* rest) {
      return std::string(at == sorted ? "*" : "") + name + rest;
    };
    const std::string mine = Text(apt, own, 0);
    if (!waiting && apt.Length(own) > 9 && apt.Number(owner, "isCompare", 0) != 0 && (selected < count)) {
      // Its key Compare only moved a picture of the game's: the own numbers beside the chosen player's.
      const uint32_t other = apt.At(data, selected);
      out.List(0, "", true, 1, {"#:0.3:r", "@PC_NAME:1.2:", "*@PC_SCORE:0.7:r"});
      for (int i = 0; i < count; ++i) {
        const uint32_t line = apt.At(data, i);
        out.Row(i, std::string(i == selected ? "s" : "") + (Text(apt, line, 0) == mine && Text(apt, line, 1) == Text(apt, own, 1) ? "m" : ""),
                {Text(apt, line, 0), Text(apt, line, 1), Text(apt, line, 3)});
      }
      struct Line {
        const char* name;
        int at;
        bool time;
      };
      constexpr Line kBattle[] = {{"@PC_SCORE", 3, false}, {"@PC_SQUAD_SCORE", 8, false}, {"@MP_KILLS", 6, false}, {"@PC_SKILL", 5, false}, {"@PC_TIME", 9, true}};
      constexpr Line kCoop[] = {{"@PC_SCORE", 3, false}, {"@MENU_DIFFICULTY_EASY", 8, false}, {"@MENU_DIFFICULTY_NORMAL", 6, false},
                                {"@MENU_DIFFICULTY_HARD", 5, false}, {"@DIFFICULTY_LEVEL_3", 9, false}};
      out.List(1, "", false, 1, {":0.9:", Text(apt, own, 1) + ":1:r", Text(apt, other, 1) + ":1:r", "+/-:0.8:r"});
      out.Row(0, "x", {"#", Text(apt, own, 0), Text(apt, other, 0), ""});
      int at = 1;
      for (const Line& line : coop ? kCoop : kBattle) {
        const double left = Value(apt, own, line.at), right = Value(apt, other, line.at), more = left - right;
        const std::string size = line.time ? Hours(std::abs(more)) : Whole(std::abs(more));
        out.Row(at++, more > 0 ? "mx" : "x", {line.name, line.time ? Hours(left) : Text(apt, own, line.at), line.time ? Hours(right) : Text(apt, other, line.at),
                                              more == 0 ? "0" : (more > 0 ? "+" : "-") + size});
      }
      return true;
    }
    if (coop) {
      out.List(0, "", true, 1, {"#:0.35:r", "@PC_NAME:1.6:", column(1, "@PC_SCORE", "::r"), column(2, "@MENU_DIFFICULTY_EASY", "::r"),
                                column(3, "@MENU_DIFFICULTY_NORMAL", "::r"), column(4, "@MENU_DIFFICULTY_HARD", "::r"),
                                column(5, "@DIFFICULTY_LEVEL_3", "::r")});
    } else {
      out.List(0, "", true, 1, {"#:0.35:r", "@PC_NAME:1.6:", column(1, "@PC_SCORE", "::r"), column(2, "@PC_SQUAD_SCORE", "::r"),
                                column(3, "@MP_KILLS", "::r"), column(4, "@PC_SKILL", "::r"), column(5, "@PC_TIME", "::r")});
    }
    const auto row = [&](int index, uint32_t line, const std::string& flags) {
      if (coop) {
        out.Row(index, flags, {Text(apt, line, 0), Text(apt, line, 1), Text(apt, line, 3), Text(apt, line, 8), Text(apt, line, 6),
                               Text(apt, line, 5), Text(apt, line, 9)});
      } else {
        out.Row(index, flags, {Text(apt, line, 0), Text(apt, line, 1), Text(apt, line, 3), Text(apt, line, 8), Text(apt, line, 6),
                               Text(apt, line, 5), Hours(Value(apt, line, 9))});
      }
    };
    bool own_shown = false;
    for (int i = 0; i < count; ++i) {
      const uint32_t line = apt.At(data, i);
      const bool me = !mine.empty() && Text(apt, line, 0) == mine;
      own_shown = own_shown || me;
      row(i, line, std::string(i == selected ? "s" : "") + (me ? "m" : ""));
    }
    if (waiting) out.Row(0, "d", {"", "@MP_LEADERBOARD_LOADING"});
    if (!own_shown && !waiting && apt.Length(own) > 9) row(count, own, "mx");
    out.Line({"hint", "@PC_SORT_HINT"});
    return true;
  }

  bool Credits() {
    const uint32_t rows = apt.Member(page, "c");
    if (!apt.Defined(rows)) return false;
    Title("", "@MENU_EXTRAS_CREDITS");
    const double top = apt.Number(rows, "_y", 0);
    nav.every_frame = true;
    for (int i = 0; i < 40; ++i) {
      const uint32_t row = apt.Member(rows, "c" + std::to_string(i));
      if (!apt.Defined(row)) break;
      if (apt.Number(row, "_visible", 0) == 0) continue;
      char y[24];
      std::snprintf(y, sizeof(y), "%.1f", top + apt.Number(row, "_y", 0));
      out.Line({"credit", y, apt.Caption(apt.Member(row, "l")), apt.Number(row, "_currentframe", 1) > 2 ? apt.Caption(apt.Member(row, "r")) : ""});
    }
    return true;
  }

  // ---- In a level

  std::string Mode() {
    std::string mode = Text(apt, apt.At(Game("mapInfo"), 0), 1);
    if (place.level_page == "loading") mode = apt.String(Game("gameModeID"));  // there it is the map's description
    const auto title = game_tips::Keys(mode).title;
    return title.empty() ? "@MAINMENU_MP" : Key(title);
  }

  void Members(int id, uint32_t squad, std::string_view title, int selected, bool focus) {
    out.List(id, title, focus, 1, {"::", ":0.6:r"});
    NavList& rows = Nav_(size_t(id));
    rows.selected = std::max(selected, 0);
    rows.off.assign(size_t(apt.Length(squad)), false);
    rows.enters = false;
    for (int i = 0; i < apt.Length(squad); ++i) {
      const uint32_t mate = apt.At(squad, i);
      const std::string kit = Text(apt, mate, 1);
      const auto name = Text(apt, mate, 0);
      const bool local = Hosted() && GameUiBridge()->hosting.difficulty.load() < 0 &&
                         name.find_first_not_of(" \t\r\n") == std::string::npos;
      out.Row(i, focus && i == selected ? "s" : "",
              {ScoreName(apt, mate, local) + (Value(apt, mate, 2) != 0 ? "  *" : ""), kit.empty() ? std::string() : SquadKit(int(Value(apt, mate, 1)))});
    }
    if (!apt.Length(squad)) out.Row(0, "d", {"@PC_NO_SQUAD"});
  }

  bool Squad() {
    const uint32_t menu = apt.Member(owner, "squadMenu");
    if (!apt.Defined(menu)) return false;
    Title(Mode(), "@MENU_TITLE_SQUAD");
    out.Line({"social"});
    out.Line({"half"});
    const uint32_t popup = apt.Member(owner, "friendsList");
    if (Shown(apt, popup)) {
      Friends(0, apt.Path(popup, {"friendsList", "friendlist"}), true, 1, "@MP_INVITE_TO_SQUAD");
      out.Line({"prompt", std::to_string(apt::kA), "@BUTTON_INVITE"});
      return true;
    }
    const bool members = apt.Number(owner, "navSquad", 0) != 0;
    const uint32_t entries = apt.Member(menu, "_entries");
    NavList& list = Nav_(0);
    list.selected = int(apt.Number(menu, "_cur_sel", 0));
    list.menu = menu;
    list.off.assign(size_t(apt.Length(entries)), false);
    out.List(0, "", !members, 1, {});
    for (int i = 0; i < apt.Length(entries); ++i) {
      const uint32_t entry = apt.At(entries, i);
      const std::string id = apt.String(apt.Member(entry, "id"));
      if (id == "invite") nav.players_row = i;
      const bool off = apt.Number(entry, "disabled", 0) != 0;
      list.off[size_t(i)] = off;
      std::string flags = !members && i == list.selected ? "s" : "";
      if (off) flags += 'd';
      if (id == "toggle_filter") {
        const uint32_t clip = apt.Member(entry, "clip");
        const int at = int(apt.Number(clip, "contentNum", 0));
        out.Row(i, flags + "v", {"@MP_SQUAD_FILTER", at ? "@MP_SQUADFILTER_PRIVATE" : "@MP_SQUADFILTER_PUBLIC", at > 0 ? "1" : "0", at < 1 ? "1" : "0"});
      } else {
        out.Row(i, flags, {id == "lfsquad" ? "@MP_LOOK_FOR_SQUAD" : id == "invite" ? "Players & friends"
                           : id == "leavesquad" ? "@MP_LEAVE_SQUAD" : id == "stoplooking" ? "@MP_STOP_LOOKING_FOR_SQUAD" : Key(id)});
      }
    }
    if (apt.Number(Game("lookingForSquad"), 0) != 0) out.Line({"note", "@PC_LOOKING_FOR_SQUAD"});
    const uint32_t display = apt.Path(owner, {"squadDisplay", "squad"});
    Members(1, Game("squad"), "@PC_YOUR_SQUAD", int(apt.Number(display, "curSel", 0)), members);
    nav.focus = members ? 1 : 0;
    if (members && Hosted() && GameUiBridge()->hosting.difficulty.load() < 0) {
      const auto squad = Game("squad");
      const int at = int(apt.Number(display, "curSel", -1));
      if (at >= 0 && at < apt.Length(squad)) {
        const auto row = apt.At(squad, at);
        const auto target = Text(apt, row, 0);
        const auto profile = ReadSetting<std::string>("bfbc2.user_profile_name", "");
        bool leader = apt.Number(Game("isSquadLeader"), 0) != 0;
        for (int i = 0; i < apt.Length(squad); ++i) {
          const auto member = apt.At(squad, i);
          const auto who = Text(apt, member, 0);
          if (who.empty() || who == profile) leader |= Value(apt, member, 2) != 0;
        }
        if (leader && !Value(apt, row, 2) && target.find_first_not_of(" \t") != std::string::npos && target != profile) {
          nav.remove_mate = target;
          out.Line({"prompt", std::to_string(apt::kRemoveMate), "Remove " + target + " from squad"});
        }
      }
    }
    return true;
  }

  // TU6 writes the replicated rank into live column 3 (82D80930).
  // The results tables put that field at 2 (82D82C80) and 4 (82DA0430).
  std::string RankedName(std::string_view name, uint32_t row, int column) {
    int rank = progression::RankOfName(name);
    if (rank < 0) rank = int(Value(apt, row, column, -1));
    // Onslaught can use 100 as a state marker. It isn't rank 50.
    if (rank < 0 || rank > 50) return std::string(name);
    return std::string(1, '\x1d') + RankPicture(std::max(1, rank)) + '\x1d' + std::string(name);
  }

  static std::string Count(int value) { return value < 0 ? "-" : std::to_string(value); }

  void Team(int id, uint32_t scores, uint32_t list, std::string_view title, bool focus, const hud::ScoreLives& lives) {
    const bool hosted = Hosted();
    out.List(id, title, focus, 1, {"#:0.14:r", "@PC_NAME::", "K:0.17:r", "D:0.17:r", "A:0.17:r", "@PC_SCORE:0.36:r"});
    NavList& rows = Nav_(size_t(id));
    rows.selected = int(apt.Number(list, "_cur_sel", 0));
    rows.off.assign(size_t(apt.Length(scores)), false);
    rows.enters = false;
    for (int i = 0; i < apt.Length(scores); ++i) {
      const uint32_t row = apt.At(scores, i);
      std::string flags = focus && i == rows.selected ? "s" : "";
      const bool local = Value(apt, row, 7) == 1;
      if (local) flags += 'm';
      else if (Value(apt, row, 6) == 1) flags += 'q';
      const std::string at = std::to_string(i + 1);
      const std::string name = ScoreName(apt, row, hosted && local);
      if (lives.Dead(name, id ? 3 - lives.own_team : lives.own_team, local)) flags += 'r';
      const std::string rank_cell = RankedName(name, row, 3);
      if (!local) nav.players += name + '\n';
      const auto stats = progression::CombatOf(Text(apt, row, 0), false);
      out.Row(i, flags, {at, rank_cell, Text(apt, row, 9), Text(apt, row, 10), Count(stats.assists), Text(apt, row, 2)});
      if (!local && place.level_page == "lightboard") out.Line({"player", name});
    }
  }

  // round: the results between two rounds, which have fewer numbers and other places for them.
  void RoundTeam(int id, uint32_t scores, std::string_view title) {
    const bool hosted = Hosted();
    out.List(id, title, false, 1, {"#:0.14:r", "@PC_NAME::", "K:0.17:r", "D:0.17:r", "A:0.17:r", "@PC_SCORE:0.36:r"});
    Nav_(size_t(id)).enters = false;
    for (int i = 0; i < apt.Length(scores); ++i) {
      const uint32_t row = apt.At(scores, i);
      const bool local = Value(apt, row, 6) == 1;
      const bool me = local || Value(apt, row, 7) == 1;
      const std::string name = ScoreName(apt, row, hosted && local);
      if (!local) nav.players += name + '\n';
      out.Row(i, me ? "mx" : Value(apt, row, 5) == 2 ? "qx" : "x",
              {std::to_string(i + 1), RankedName(name, row, 2), Text(apt, row, 8), Text(apt, row, 9),
               Count(progression::CombatOf(Text(apt, row, 0), true).assists), Text(apt, row, 1)});
    }
  }

  void Scoreboard(bool pointer, bool round = false) {
    const std::string mode = apt.String(Game("gameModeID"));
    if (round) Title("@PC_ROUND_OVER", "@MENU_EOR_SCOREBOARD");
    else Title(Mode(), Text(apt, apt.At(Game("mapInfo"), 0), 0));
    if (!round) MatchStatus();
    if (!round && pointer) out.Line({"social"});
    const auto lives = round ? hud::ScoreLives{} : hud::CurrentLives();
    if (mode == "tdm") {
      const uint32_t squads = Game("eorSquads"), players = Game("eorSquadPlayers");
      for (int i = apt.Length(squads) - 1, id = 0; i >= 0 && id < 4; --i, ++id) {
        const uint32_t squad = apt.At(squads, i);
        const int number = int(Value(apt, squad, 2));
        out.List(id, "@MP_LOADING_TEAM_TDM_" + std::to_string((number >> 8) - 1), false, 1, {"@PC_NAME::", "K:0.18:r", "D:0.18:r", "A:0.18:r", "@PC_SCORE:0.35:r"});
        Nav_(size_t(id));
        out.Row(0, "h", {"@EOR_SQUAD_KILLS", Text(apt, squad, 3)});
        for (int p = 0; p < apt.Length(players); ++p) {
          const uint32_t player = apt.At(players, p);
          if (int(Value(apt, player, 3)) == number) {
            const std::string name = Text(apt, player, 0);
            const auto stats = progression::CombatOf(name, round);
            const auto* member = round ? nullptr : lives.Find(name, number >> 8);
            out.Row(p, member && member->dead ? "r" : Value(apt, squad, 1) == 2 ? "q" : "",
                    {RankedName(name, player, 4), Count(stats.kills), Count(stats.deaths), Count(stats.assists), Text(apt, player, 1)});
            if (!round && !pointer && !(member && member->local)) out.Line({"player", name});
          }
        }
      }
      return;
    }
    if (round) {
      RoundTeam(0, Game("statsFriendlyTeamScores"), "@PC_YOUR_TEAM");
      RoundTeam(1, Game("statsEnemyTeamScores"), "@PC_ENEMY_TEAM");
      return;
    }
    const uint32_t friends = apt.Member(owner, "friends_scoreBoardList"), enemies = apt.Member(owner, "enemies_scoreBoardList");
    const bool right = apt.Defined(enemies) && apt.Number(enemies, "_has_focus", 0) != 0;
    const bool rush = mode == "goldrush" || mode == "squadrush", attack = apt.Number(Game("isAttacker"), 0) == 1;
    nav.focus = right ? 1 : 0;
    Team(0, Game("friendlyTeamScores"), friends, rush ? attack ? "@MP_LOADING_TEAM_GR_1" : "@MP_LOADING_TEAM_GR_2" : "@PC_YOUR_TEAM",
         pointer && !right, lives);
    if (mode != "onslaught") {
      Team(1, Game("enemyTeamScores"), enemies, rush ? attack ? "@MP_LOADING_TEAM_GR_2" : "@MP_LOADING_TEAM_GR_1" : "@PC_ENEMY_TEAM",
           pointer && right, lives);
    }
  }

  uint32_t Chosen(uint32_t list) { return apt.At(apt.Member(list, "_data"), int(apt.Number(list, "_cur_sel", 0))); }

  std::string KitImage(std::string_view key) {
    if (key.empty()) return {};
    return apt.String(Game("kitImage$" + std::string(key)));
  }

  int TeamSide() {
    for (const char* name : {"loadingFaction", "hudFaction"}) {
      const uint32_t faction = apt.Member(game, name);
      if (!apt.Defined(faction)) continue;
      const double side = apt.Number(apt.At(faction, 0), 0);
      if (side >= 1 && side <= 3) return int(side);
    }
    const uint32_t team = apt.Member(game, "myTeam");
    if (apt.Defined(team)) {
      const double side = apt.Number(apt.At(team, 0), 0);
      if (side >= 1 && side <= 3) return int(side);
    }
    return 1;
  }

  std::string KitFigure(std::string_view name, int raw, int count, std::string_view set, bool vietnam, int side,
                        const std::string& soldier) {
    const int sign = std::max(kits::SignFor(name, raw, set, vietnam, count), 0);
    // The map faction and the kit's actual army can differ. Use the team's
    // soldier asset in preference to the faction from the loading screen.
    if (!soldier.empty()) {
      side = soldier.find("/ru/") != std::string::npos || soldier.find("/bc1_ru/") != std::string::npos || soldier.find("/bf3_ru/") != std::string::npos ||
             soldier.find("/bc1_mec/") != std::string::npos || soldier.find("/jp/") != std::string::npos ||
             soldier.find("/nam_nva/") != std::string::npos ? 2 : 1;
    }
    const auto class_for = [](int value) -> const char* {
      switch (value) {
        case kits::kAssault: return "assault";
        case kits::kDemolition: return "engineer";
        case kits::kRecon: return "recon";
        case kits::kSpecialist: return "recon";
        case kits::kSupport: return "medic";
        default: return "assault";
      }
    };
    const bool nam = kits::IsVietnamKit(raw, count, set, vietnam);
    if (nam) {
      return std::string("awards/images/kitselection/vietnam/") + (side == 2 ? "vc" : "us") + "_" + class_for(sign);
    }
    if (kits::Is1943Kit(raw, count, set, vietnam)) {
      const int col = sign == kits::kSupport ? 0 : sign == kits::kAssault ? 1 : 2;
      return "hostkits/bf1943/" + std::to_string((side == 2 ? 3 : 0) + col);
    }
    if (kits::IsBC1Kit(raw, count, set)) {
      return "hostkits/bc1/" + std::to_string((side == 1 ? 0 : 5) + sign);
    }
    if (const std::string native = KitImage(name); !native.empty()) return native;
    const bool upgrade = (raw & 1) != 0;
    return std::string("awards/images/kitselection/") + (side == 2 ? "rus" : "us") + "_" + class_for(sign) +
           (upgrade ? "_upgrade" : "_desert");
  }

  // TU6 dice.KitMenu.initialSetup creates just eight arrays of eight
  // values. The movie indexes currentConfig by visible row (getSelection),
  // not by the raw team index used by selectKit. A missing array prevents
  // fetchSpecialization from recording even the default primary, so the
  // game returns no choices for any of the six equipment columns.
  void ExtendKitSelection(int count) {
    constexpr int stock = 8;
    if (count <= stock || count > 32) return;
    const uint32_t config = apt.Member(owner, "currentConfig");
    if (apt.Length(config) < stock || apt.TypeOf(apt.At(config, 0)) != apt::kTypeArray) return;
    const int current = int(apt.Number(owner, "currentKit", -1));
    bool refresh = false;
    int added = 0;
    for (int i = stock; i < count; ++i) {
      if (apt.At(config, i)) continue;
      const uint32_t row = apt.BlankArray(8);
      if (!row) break;
      apt.Set(config, std::to_string(i), row);
      if (apt.At(config, i) != row) break;
      ++added;
      if (i == current) refresh = true;
    }
    // Opening straight into a previously selected extra kit can run
    // onKitChange before our first visit. Repeat its normal data refresh.
    if (refresh) apt.InvokeOn(owner, "bigUpdate", {});
    if (added) REXLOG_INFO("[Armory] added {} loadout records for {} visible kits", added, count);
  }

  // The kit page and the campaign's weapon crate: a column for each slot.
  bool Slots() {
    const uint32_t slots = apt.Member(owner, "slots");
    const int columns = apt.Length(slots);
    if (columns < 2) return false;
    const bool crate = columns == 2;
    Title(crate ? "@VERTICAL_SINGLEPLAYER" : Mode(), crate ? "@PC_WEAPON_CRATE" : "@MP_KIT_SELECTION");
    const uint32_t heads = apt.Member(owner, "slotsHeaders");
    std::string chosen;
    const bool vietnam = apt.String(Game("mod")) == "VIETNAM";
    const std::string_view set = ActiveSet();
    int team_total = 0;
    {
      const uint32_t data = apt.Member(apt.At(slots, 0), "_data");
      for (int i = 0; i < apt.Length(data); ++i) {
        const int raw = int(Value(apt, apt.At(data, i), 1));
        if (raw >= team_total) team_total = raw + 1;
      }
    }
    host_kits::Kit carried;
    bool show_carried = false;
    if (!crate) {
      out.Line({"loadout"});
      nav.slots = owner;
      const int count = int(apt.Length(apt.Member(apt.At(slots, 0), "_data")));
      if (set == "all") ExtendKitSelection(count);
      const int total = team_total > 0 ? team_total : count;
      if (const uint32_t row = Chosen(apt.At(slots, 0))) {
        const int raw = int(Value(apt, row, 1));
        if (Hosted()) {
          const auto& host = GameUiBridge()->hosting;
          const int team = int(apt.Number(apt.At(apt.Member(game, "myTeam"), 0), 0));
          const int loading = int(apt.Number(apt.At(apt.Member(game, "loadingFaction"), 2), 0));
          const int side = team >= 1 && team <= 4 ? team : loading;
          const auto session = host.session.load();
          const int round = host.round.load();
          if (kits::IsVietnamKit(raw, total, set, vietnam)) {
            // Report native choices before the carried-gear fallback can mask an empty list.
            const auto choices = [&](int column) { return apt.Length(apt.Member(apt.At(slots, column), "_data")); };
            const int primary = choices(1), secondary = choices(2), gadget = choices(3);
            const int records = apt.Length(apt.Member(owner, "currentConfig"));
            static thread_local std::array<int, 8> last{};
            const std::array<int, 8> state{int(session), round, side, raw, records, primary, secondary, gadget};
            if (state != last) {
              last = state;
              REXLOG_INFO("[Armory] Vietnam team {} kit {}: {} loadout records, {} primary, {} secondary, {} gadget",
                          side, raw, records, primary, secondary, gadget);
            }
          }
          carried = host_kits::Selected(session, round, side, raw);
          if (carried.soldier.empty() && (side < 1 || side > 4)) {
            // Before team assignment the loading movie may expose only
            // the faction. Attackers are not always the US team.
            const bool us = TeamSide() == 1;
            for (int t : {1, 2}) {
              auto candidate = host_kits::Selected(session, round, t, raw);
              if (candidate.soldier.empty()) continue;
              const bool american = candidate.soldier.find("/us/") != std::string::npos ||
                                    candidate.soldier.find("_us/") != std::string::npos;
              if (american == us) {
                carried = std::move(candidate);
                break;
              }
            }
          }
          show_carried = !carried.soldier.empty() &&
                         (kits::Is1943Kit(raw, total, set, vietnam) || kits::IsBC1Kit(raw, total, set) || kits::IsBF3Kit(raw, total, set) ||
                          kits::IsVietnamKit(raw, total, set, vietnam));
        }
        const std::string figure = KitFigure(Text(apt, row, 0), raw, total, set, vietnam, TeamSide(), carried.soldier);
        if (!figure.empty()) out.Line({"figure", figure});
      }
    }
    nav.focus = int(apt.Number(owner, "curSlot", 0));
    // Keep all native lists selectable. Empty unlock lists describe fixed
    // gear, not missing weapons. Never send a synthetic row to dice.KitMenu.
    for (int c = 0; c < (show_carried ? std::max(columns, 7) : columns); ++c) {
      if (show_carried && c > 0 && c <= 6 &&
          (c >= columns || apt.Length(apt.Member(apt.At(slots, c), "_data")) == 0)) {
        static constexpr int places[] = {0, 0, 1, 2, 5, 7, 8};
        static constexpr const char* labels[] = {"", "Primary", "Secondary", "Gadget", "Tool", "Melee", "Grenade"};
        const auto [name, picture] = pack_weapons::Carried(carried.weapons[places[c]]);
        out.List(c, labels[c], false, 1.f, {});
        out.Row(0, "sf", {name, picture});
        continue;
      }
      const uint32_t slot = apt.At(slots, c), data = apt.Member(slot, "_data");
      const int kit_count = int(apt.Length(data));
      const int selected = int(apt.Number(slot, "_cur_sel", 0));
      NavList& rows = Nav_(size_t(c));
      rows.selected = selected;
      rows.enters = false;
      rows.off.assign(size_t(apt.Length(data)), false);
      if (apt.Length(data) < 1) continue;
      std::string title = crate ? apt.Caption(apt.Member(owner, c ? "rheader" : "lheader")) : c ? apt.Caption(apt.At(heads, c)) : "@PC_KIT";
      out.List(c, title, c == nav.focus, c || crate ? 1.f : set == "all" ? 1.55f : 1.15f, {});
      if (const uint32_t row = apt.At(data, selected)) {
        const std::string id = crate ? Text(apt, row, 0) : c ? Text(apt, row, 4) : std::string();
        if (crate || c) out.Line({"top", WeaponPicture(id), WeaponName(id)});
        else out.Line({"top", "", kits::WithGame(Text(apt, row, 0), int(Value(apt, row, 1)), team_total > 0 ? team_total : kit_count, set, vietnam)});
      }
      for (int i = 0; i < apt.Length(data); ++i) {
        const uint32_t row = apt.At(data, i);
        const std::string id = crate ? Text(apt, row, 0) : c ? Text(apt, row, 4) : std::string();
        const bool off = !crate && c && Value(apt, row, 2, 1) == 0;
        rows.off[size_t(i)] = off;
        const std::string original = crate ? Text(apt, row, 2) : c ? WeaponName(id) : Text(apt, row, 0);
        std::string name = !crate && !c ? kits::WithGame(original, int(Value(apt, row, 1)), team_total > 0 ? team_total : kit_count, set, vietnam) : original;
        if (name.empty()) name = id;
        if (c == nav.focus && i == selected) chosen = id;
        const std::string flags = std::string(i == selected ? "s" : "") + (off ? "d" : "");
        if (crate || c) {
          out.Row(i, flags, {name, WeaponPicture(id)});
        } else {
          const int kit = int(Value(apt, row, 1));
          const int sign = std::max(kits::SignFor(original, kit, set, vietnam, team_total > 0 ? team_total : kit_count), 0);
          out.Row(i, flags, {name, "", std::to_string(sign)});
        }
      }
    }
    if (!crate && nav.focus == 0) {
      // The kit itself, with the words for the class its row names.
      const int kit_count = int(apt.Length(apt.Member(apt.At(slots, 0), "_data")));
      const int total = team_total > 0 ? team_total : kit_count;
      if (const uint32_t row = Chosen(apt.At(slots, 0))) {
        const int kit = int(Value(apt, row, 1));
        const std::string name = Text(apt, row, 0);
        out.Line({"below"});
        out.Panel(kits::WithGame(name, kit, total, set, vietnam));
        out.Line({"text", kits::DescriptionKey(name, kit, set, vietnam, total)});
        if (show_carried) {
          std::string gear;
          for (int slot : {0, 1, 2, 5, 7, 8}) {
            std::string item;
            if (slot < 3 && slot + 1 < columns) {
              const auto selected = Chosen(apt.At(slots, slot + 1));
              if (selected && Value(apt, selected, 1)) item = WeaponName(Text(apt, selected, 4));
            }
            if (item.empty() && !carried.weapons[slot].empty()) item = pack_weapons::Carried(carried.weapons[slot]).first;
            if (item.empty()) continue;
            if (!gear.empty()) gear += ", ";
            gear += item;
          }
          if (!gear.empty()) out.Line({"text", gear});
        } else if (const std::string contents = kits::KitContents(name, kit, total, set, vietnam); !contents.empty()) {
          out.Line({"text", contents});
        }
      }
    } else if (!chosen.empty()) {
      out.Line({"below"});
      Weapon(chosen);
    }
    return true;
  }

  // PS Restored's servers, in the rows of the main menu's Multiplayer or of the in-game menu.
  bool Browser() {
    Title("@VERTICAL_MULTIPLAYER", "@PC_SERVER_BROWSER");
    NavList& rows = Nav_(0);
    if (place.in_level) {
      out.Line({"half"});
      rows.selected = int(apt.Number(apt.Member(owner, "menu_main"), "_cur_sel", 0));
    } else {
      const uint32_t type = MainMenuType(apt);
      rows.selected = int(apt.Number(apt.At(apt.Member(type, "currSub"), int(apt.Number(type, "currMenu", 0))), 1)) - 1;
      nav.settle = 420;
    }
    rows.off.assign(6, false);
    out.List(0, "", true, 1, {});
    for (int i = 0; i < 6; ++i) {
      const std::string text = apt.String(Game("psr_r" + std::to_string(i)));
      std::string flags = i == rows.selected ? "s" : "";
      if (text.empty() || text == "-") out.Row(i, "x" + flags, {""});
      else out.Row(i, flags, {text});
    }
    out.Line({"prompt", std::to_string(apt::kA), "@BUTTON_SELECT"});
    out.Line({"prompt", std::to_string(apt::kB), "@BUTTON_BACK"});
    return true;
  }

  // ---- The movie that loads a level: the briefing, and between two rounds their results.

  bool Loading() {
    const uint32_t map = Game("mapInfo"), names = apt.At(map, 0);
    // The game has a movie for each level here and a picture of it for its lists; both go by the level's name.
    const std::string level = LoadingLevel();
    const std::string picture = level.empty() ? Text(apt, apt.At(map, 1), 0) : "/awards/images/levels/" + level;
    out.Line({"cover", picture, level});
    if (apt.Defined(apt.Member(place.root, "levelInfo"))) {
      // A mission: its name, what it is about, what there is to find.
      Title("@VERTICAL_SINGLEPLAYER", Text(apt, names, 0));
      out.Line({"half"});
      out.Panel("");
      out.Line({"text", Text(apt, names, 1)});
      const uint32_t found = Game("mapCompletion");
      if (Value(apt, found, 8) > 0) out.Pair("@PC_STATIONS", Of(Value(apt, found, 7), Value(apt, found, 8)));
      if (Value(apt, found, 13) > 0) out.Pair("@PC_WEAPONS", Of(Value(apt, found, 12), Value(apt, found, 13)));
      out.Line({"wait", "-1", "@PC_LOADING_MAP"});
      return true;
    }
    std::string name;
    if (apt.TypeOf(place.menu) == apt::kTypeArray) name = Text(apt, place.menu, 1);
    auto tabs = apt.Member(place.root, "tabData");
    if (apt.Length(tabs) < 2) tabs = apt.Path(place.root, {"tabs", "tArray"});
    const int count = apt.Length(tabs);
    if (count > 1) {
      nav.tabs = count;
      // curNav is a transition cursor. Highlight the page the movie actually entered.
      const auto pages = apt.Member(place.root, "menuPages");
      const auto active = name.starts_with("MENU_EOR_") ? kits::Lower(name.substr(9)) : "load1";
      nav.tab = active == "stats" ? 0 : active == "unlocks" ? 1 :
                active == "scoreboard" || active == "squad" ? count - 2 : count - 1;
      for (int i = 0; i < count; ++i) {
        const auto tab = apt.At(tabs, i);
        const auto key = kits::Lower(Text(apt, pages, i) + " " + apt.String(apt.Member(tab, "page")) +
                                     " " + apt.String(apt.Member(tab, "txt")));
        if (key.find(active) != std::string::npos || (active == "stats" && key.find("onslaught") != std::string::npos)) {
          nav.tab = i;
          break;
        }
      }
      nav.tab_owner = place.root;
      nav.tab_name = "curNav";
      for (int i = 0; i < count; ++i) out.Line({"tab", apt.String(apt.Member(apt.At(tabs, i), "txt")), i == nav.tab ? "1" : "0"});
    }
    if (name.starts_with("MENU_EOR_")) {
      // The results of the round, and beside them what comes next.
      std::string team, objective;
      TeamKeys(apt, true, team, objective);
      out.Line({"next", picture, Text(apt, names, 0), Mode(), team, objective});
    }
    if (name == "MENU_EOR_STATS") RoundStats();
    else if (name == "MENU_EOR_UNLOCKS") RoundUnlocks();
    else if (name == "MENU_EOR_SCOREBOARD" || name == "MENU_EOR_SQUAD") Scoreboard(false, true);
    else Briefing(Text(apt, names, 0));
    const bool ready = apt.Number(place.root, "gameIsReady", 0) != 0;
    const uint32_t decision = apt.Member(place.root, "squadDecision");
    const double left = apt.Number(Game("autoJoinTimer"), 0);
    // Before the server has told the time it stands at its largest value (16777215).
    const bool counting = left > 0 && left < 3600;
    if (ready && (apt.Defined(decision) || apt.Defined(apt.Member(place.root, "sentEnterInGame")))) out.Line({"wait", "1", "@PC_JOINING"});
    else if (ready && counting) out.Line({"wait", "1", "@PC_AUTOJOIN\x1f" + Whole(left)});
    else out.Line({"wait", ready ? "1" : "-1", ready ? "@PC_MAP_READY" : "@PC_LOADING_MAP"});
    return true;
  }
  void ServerRules() {
    const auto toggle = [&](uint32_t value) {
      const double flag = apt.Number(value, -1);
      return flag == 1 ? "ON" : flag == 0 ? "OFF" : "NOT REPORTED";
    };
    // Prefer live rules over browser metadata. Hosted options from a
    // previous match must never leak into a remote server's briefing.
    const auto rules = apt.Member(place.root, "serverSettings");
    const auto external = Game("serverSettings");
    const auto setting = [&](const char* key) {
      for (const auto object : {rules, external, place.root, game}) {
        if (!apt.Defined(object)) continue;
        const auto value = apt.Member(object, key);
        const double flag = apt.Number(value, -1);
        if (flag == 1 || flag == 0) return flag == 1 ? "ON" : "OFF";
        if (apt.Defined(value)) {
          const auto text = kits::Lower(apt.String(value));
          if (text == "yes" || text == "on" || text == "true") return "ON";
          if (text == "no" || text == "off" || text == "false") return "OFF";
        }
      }
      return "NOT REPORTED";
    };
    const auto binary = [&](const char* key, const char* alternate, int advertised) {
      std::string_view value = setting(key);
      if (value == "NOT REPORTED") value = setting(alternate);
      if (value == "ON" || value == "OFF") return value == "ON" ? "YES" : "NO";
      return advertised == 1 ? "YES" : advertised == 0 ? "NO" : "NOT REPORTED";
    };
    const auto* joined = Hosted() ? nullptr : GameUiBridge();
    const auto hardcore = binary("hardcore", "isHardcore", joined ? joined->joined_hardcore.load() : -1);
    // An explicit server damage override supersedes the level's own flag.
    const int damage = joined ? joined->joined_friendly_fire.load() : -1;
    const auto friendly = damage >= 0 ? (damage ? "YES" : "NO")
                                      : binary("friendlyFire", "isFriendlyFireEnabled", -1);
    const auto ranked = toggle(Game("isRanked"));
    if (Hosted()) {
      auto& bridge = *GameUiBridge();
      const auto& h = bridge.hosting;
      const auto rule = [](int v) { return v == 1 ? "ON" : v == 2 ? "OFF" : "DEFAULT"; };
      const int fire = h.friendly_fire.load();
      out.Line({"rules", "HARDCORE", h.hardcore.load() ? "YES" : "NO",
                "FRIENDLY FIRE", fire == 1 ? "YES" : fire == 2 ? "NO" : friendly,
                "DESTRUCTION", rule(bridge.host_destruction.load()), "AIM SPOTTING", rule(bridge.host_spotting.load()),
                Mode() == "@MP_LOADING_GAME_MODE_TDM" ? "KILLS" : "TICKETS", std::to_string(h.tickets.load()) + "%", "XP RATE", std::to_string(h.xp_percent.load()) + "%",
                "MAX PLAYERS", std::to_string(h.players.load()), "UNLOCK ALL", rule(h.unlock_rule.load()),
                "INFANTRY ONLY", h.infantry_only.load() ? "ON" : "OFF"});
    } else {
      out.Line({"rules", "HARDCORE", hardcore, "FRIENDLY FIRE", friendly, "RANKED", ranked,
                "GAME MODE", Mode(), "KILL CAM", setting("killCam"), "DESTRUCTION", setting("isDestructionEnabled"),
                "AIM SPOTTING", setting("isSpotWhenZoomedEnabled"), "UNLOCK ALL", setting("unrestrictedUnlocks")});
    }
  }
  void Briefing(const std::string& map) {
    Title(Mode(), map);
    out.Line({"half"});
    ServerRules();
    std::string team, objective;
    TeamKeys(apt, true, team, objective);
    out.Panel(team);
    out.Line({"text", objective});
    // The game took the answer about a squad for Enter; here it is chosen first, then the match is entered.
    if (apt.Number(place.root, "showSquadQuestion", 0) != 0) {
      const uint32_t decision = apt.Member(place.root, "squadDecision");
      const int chosen = apt.Defined(decision) ? int(apt.Number(decision, 1)) : place.squad;
      out.Line({"head", "@MP_LOADING_JOIN_SQUAD_QUESTION"});
      out.Line({"note", "@MP_LOADING_JOIN_SQUAD_TIP"});
      out.Line({"choice", std::to_string(apt::kUp), "@MP_LOADING_SQUAD_YESJOIN", chosen != 0 ? "1" : "0"});
      out.Line({"choice", std::to_string(apt::kDown), "@MP_LOADING_SQUAD_NODONT", chosen == 0 ? "1" : "0"});
    }
    if (apt.Number(place.root, "gameIsReady", 0) != 0 && !apt.Defined(apt.Member(place.root, "sentEnterInGame"))) {
      out.Line({"button", std::to_string(apt::kA), "@BUTTON_SPAWN", "1"});
    }
  }
  void RoundStats() {
    Title("@PC_ROUND_OVER", "@MENU_EOR_STATS");
    const uint32_t stats = apt.At(Game("myStats"), 0), ranks = Game("rankData");
    const double score = Value(apt, stats, 8);
    int rank = -1;
    for (int i = 0; i < apt.Length(ranks) && score >= Value(apt, apt.At(ranks, i), 0); ++i) rank = i;
    out.Panel("@PC_RANK");
    if (rank >= 0) out.Line({"head", RankName(rank)});
    out.Image(RankPicture(rank), 130);
    if (rank >= 0 && rank + 1 < apt.Length(ranks)) {
      const double from = Value(apt, apt.At(ranks, rank), 0), to = Value(apt, apt.At(ranks, rank + 1), 0);
      out.Bar(RankName(rank + 1), to > from ? (score - from) / (to - from) : 0);
      out.Pair("@PC_TO_NEXT_RANK", Of(score - from, to - from));
    }
    out.Panel("@PC_ROUND_SCORE");
    out.Pair("@PC_SCORE", Text(apt, stats, 0));
    out.Pair("@MP_KILLS", Text(apt, stats, 1));
    out.Pair("@PC_DEATHS", Text(apt, stats, 2));
    out.Pair("@PC_KD", apt.String(Game("kdRatio$" + Text(apt, stats, 1) + "," + Text(apt, stats, 2))));
    constexpr std::pair<int, int> kKits[] = {{9, 0}, {10, 1}, {12, 2}, {11, 3}};
    for (const auto& [at, kit] : kKits) out.Pair(KitName(kit), Whole(Value(apt, stats, at)));
    out.Pair("@TAB_MP_VEHICLES", Whole(Value(apt, stats, 13)));
    out.Pair("@TAB_MP_AWARDS", Whole(Value(apt, stats, 14)));
    out.Panel("@PC_AWARDS");
    if (const std::string weapon = Text(apt, stats, 3); !weapon.empty() && Value(apt, stats, 4) != 1) {
      out.Line({"head", WeaponName(weapon)});
      out.Image(WeaponPicture(weapon), 70);
    }
    const uint32_t awards = Game("roundAwards");
    for (int i = 0; i < std::min(apt.Length(awards), 4); ++i) {
      const uint32_t award = apt.At(awards, i);
      out.Line({"head", Text(apt, award, 1) + '\x1f' + Text(apt, award, 4) + '\x1f' + Text(apt, award, 5) + '\x1f' + Text(apt, award, 6)});
      out.Image(Text(apt, award, 0), 56);
    }
    if (!apt.Length(awards)) out.Line({"note", "@EOR_NO_AWARDS"});
  }
  std::string UnlockPicture(const std::string& id) {
    const auto picture = WeaponPicture(id);
    if (!picture.empty() || id.empty()) return picture;
    return UnlockIcon(id);
  }

  void RoundUnlocks() {
    Title("@PC_ROUND_OVER", "@MENU_EOR_UNLOCKS");
    const uint32_t stats = apt.At(Game("myStats"), 0);
    // The host tracks total career XP. Use the same thresholds as the
    // server, even if unrestricted gear is temporarily available.
    if (Hosted()) {
      const auto profile = ReadSetting<std::string>("bfbc2.user_profile_name", "");
      auto xp = progression::EarnedXp(profile);
      if (xp < 0) {
        const auto team = Game("statsFriendlyTeamScores");
        for (int i = 0; i < apt.Length(team); ++i) {
          const auto row = apt.At(team, i);
          if (Value(apt, row, 6) == 1) xp = progression::EarnedXp(Text(apt, row, 0));
        }
      }
      if (xp >= 0) {
        constexpr struct { const char* id; const char* label; } tracks[][14] = {
            {{"ammb", "Ammo box"}, {"xm8", "XM8"}, {"40mmsmk", "40mm smoke"},
             {"f2000", "F2000"}, {"sp_assault_r", "Red dot sight"}, {"40mmsg", "40mm shotgun"},
             {"aug", "AUG"}, {"sp_assault_s", "4x scope"}, {"an94", "AN-94"},
             {"sp_assault_a", "Marksman training"}, {"m416", "M416"}, {"m16", "M16"},
             {"m16k", "M16 variant"}},
            {{"rept", "Repair tool"}, {"scar", "SCAR"}, {"atm", "Anti-tank mine"},
             {"aks74u", "AKS-74U"}, {"sp_smg_r", "Red dot sight"}, {"m2cg", "M2 Carl Gustav"},
             {"pp2", "PP-2000"}, {"sp_smg_s", "4x scope"}, {"xm8c", "XM8 Compact"},
             {"sp_smg_a", "Marksman training"}, {"uzi", "Uzi"}, {"m136", "M136"},
             {"ump", "UMP-45"}, {"umpk", "UMP variant"}},
            {{"medk", "Medkit"}, {"m249", "M249"}, {"defi", "Defibrillator"},
             {"qju88", "Type 88 LMG"}, {"sp_lmg_r", "Red dot sight"}, {"sp_medheal", "Medkit healing"},
             {"m60", "M60"}, {"sp_lmg_s", "4x scope"}, {"xm8lmg", "XM8 LMG"},
             {"sp_lmg_aim", "Marksman training"}, {"mg36", "MG36"}, {"sp_medradius", "Medkit range"},
             {"mg3", "MG3"}, {"mg3k", "MG3 variant"}},
            {{"mots", "Motion sensor"}, {"qby88", "Type 88 sniper"}, {"mst", "Mortar strike"},
             {"sv98", "SV98"}, {"sp_sniper_r", "Red dot sight"}, {"svu", "SVU"},
             {"sp_sczmplus", "Scope zoom"}, {"sp_sniper_s", "4x scope"}, {"gol", "GOL"},
             {"sp_spscope", "Spotting scope"}, {"vss", "VSS"}, {"m95", "M95"},
             {"m95k", "M95 variant"}},
            {{"sp_vehmosens", "Motion sensor"}, {"sp_harveharm", "Vehicle armor"}, {"sp_tnsmk", "Smoke"},
             {"sp_vreload", "Quick reload"}, {"sp_tnzm", "Optics"}, {"sp_coaxmg", "Coaxial gun"},
             {"sp_vdamage", "Vehicle damage"}},
        };
        for (int kit = 0; kit < 5; ++kit) {
          const auto track = kit == 4 ? std::string("@TAB_MP_VEHICLES") : KitName(kit);
          double previous = 0, target = 0;
          std::string name, picture, detail;
          for (const auto& [id, fallback] : tracks[kit]) {
            if (!id) break;
            const double need = double(progression::RequiredXp(id));
            if (need <= xp) {
              previous = std::max(previous, need);
            } else if (!target || need < target) {
              target = need;
              name = WeaponName(id);
              if (name.empty() || kits::Lower(name) == id) name = fallback;
              picture = UnlockPicture(id);
              detail = "RANK " + std::to_string(progression::RequiredRank(id));
            }
          }
          out.Line({"unlock", track, name, picture, Whole(xp), Whole(target), Whole(previous), detail, "CAREER XP"});
        }
        return;
      }
    }
    // The loading movie supplies per-class thresholds, unlike the host's career XP.
    // kitRankData uses score bucket minus seven, including -1 for vehicles.
    const auto items = Game("kitRankData");
    const auto grid = apt.Length(items) ? 0u : Game("unlockGrid");
    const auto holder = apt.Defined(apt.Member(place.root, "assaultMeter")) ? place.root : apt.ChildWith(place.root, "assaultMeter");
    constexpr struct { int now, all, kit; const char* clip; } meters[] = {
        {9, 15, 0, "assaultMeter"}, {10, 16, 1, "engineerMeter"}, {12, 18, 2, "medicMeter"},
        {11, 17, 3, "reconMeter"}, {13, 19, -1, "vehicleMeter"}};
    for (const auto& meter : meters) {
      const auto track = meter.kit < 0 ? std::string("@TAB_MP_VEHICLES") : KitName(meter.kit);
      const auto clip = apt.Member(holder, meter.clip);
      const double total = apt.Number(clip, "newScore", Value(apt, stats, meter.all));
      double previous = 0, target = 0;
      uint32_t next = 0;
      for (int i = 0; i < apt.Length(items); ++i) {
        const auto row = apt.At(items, i);
        if (int(Value(apt, row, 2, -2)) != meter.kit) continue;
        const double cost = Value(apt, row, 0);
        if (cost <= total) previous = std::max(previous, cost);
        else if (!next || cost < target) {
          target = cost;
          next = row;
        }
      }
      // Some servers return only the inventory grid, which uses raw score buckets.
      for (int i = 0; i < apt.Length(grid); ++i) {
        const auto row = apt.At(grid, i);
        if (int(Value(apt, row, 14, -1)) != meter.kit + 7) continue;
        const double cost = Value(apt, row, 15);
        if (cost <= total) previous = std::max(previous, cost);
        else if (!Value(apt, row, 3) && (!next || cost < target)) {
          target = cost;
          next = row;
        }
      }
      const auto id = next ? Text(apt, next, grid ? 0 : 4) : std::string();
      auto name = WeaponName(id), picture = UnlockPicture(id);
      const double native = apt.Number(clip, "nextRankScore", 0);
      if (native > total) {
        const auto caption = apt.Caption(apt.Member(clip, "nextWeaponName"));
        const auto icon = apt.String(apt.Path(clip, {"nextWeaponImage", "_id"}));
        if (!caption.empty()) name = caption;
        if (!icon.empty()) picture = icon;
        target = native;
        previous = apt.Number(clip, "prevRankScore", previous);
      }
      if (name.empty() && next && !grid) name = Text(apt, next, 3);
      if (name.empty()) name = id;
      out.Line({"unlock", track, name, picture, Whole(total), Whole(target), Whole(previous),
                "+" + Whole(Value(apt, stats, meter.now)) + " THIS ROUND", meter.kit < 0 ? "VEHICLE SCORE" : "CLASS SCORE"});
    }
  }

  void MatchStatus(bool deploy = false) {
    const auto mode = apt.String(Game("gameModeID"));
    if (mode == "conquest") {
      const auto ours = Game("ticketsClient"), theirs = Game("ticketsOther");
      if (!apt.Length(ours) || !apt.Length(theirs)) return;
      if (deploy)
        out.Line({"tickets", "YOUR TEAM", Text(apt, ours, 0), "ENEMY", Text(apt, theirs, 0)});
      else
        out.Line({"note", "TICKETS    YOUR TEAM   " + Text(apt, ours, 0) + "     /     ENEMY   " + Text(apt, theirs, 0)});
    } else if (mode == "goldrush" || mode == "squadrush") {
      const bool attack = apt.Number(Game("isAttacker"), 0) == 1;
      const auto side = apt.Path(place.root, {"mcG", "mapInfo1", "reinf", attack ? "home_attacker" : "away_attacker"});
      auto left = apt.Caption(apt.Path(side, {"txt", "txt"}));
      if (left.empty()) left = Text(apt, Game(attack ? "ticketsClient" : "ticketsOther"), 0);
      if (left.empty()) return;
      if (deploy)
        out.Line({"tickets", attack ? "ATTACKING" : "DEFENDING", "", "ATTACKER TICKETS", left, attack ? "home" : "away"});
      else out.Line({"note", std::string(attack ? "ATTACKING" : "DEFENDING") + "    /    ATTACKER TICKETS   " + left});
    }
  }

  bool Spawn() {
    const uint32_t list = apt.Member(owner, "splist");
    if (!apt.Defined(list)) return false;
    Title(Mode(), Text(apt, apt.At(Game("mapInfo"), 0), 0));
    out.Line({"half"});
    MatchStatus(true);
    const uint32_t squad = Game("squad");
    const uint32_t points = Game("spawnPoints");
    const int selected = int(apt.Number(list, "_cur_sel", 0));
    NavList& rows = Nav_(0);
    rows.selected = selected;
    rows.enters = false;
    rows.off.assign(size_t(apt.Length(points)), false);
    out.List(0, "@PC_SPAWN_AT", true, 1, {});
    for (int i = 0; i < apt.Length(points); ++i) {
      const uint32_t point = apt.At(points, i);
      const bool heading = Value(apt, point, 1) < 0;
      const bool mate = !heading && Value(apt, point, 3) != 0;
      const std::string label = Text(apt, point, 0);
      bool off = !heading && Value(apt, point, 2) == 0;
      // The spawn list can still contain the previous live target after a squad death.
      if (mate && !off) {
        for (int j = 0; j < apt.Length(squad); ++j) {
          const auto member = apt.At(squad, j);
          if (Text(apt, member, 0) != label) continue;
          off = Value(apt, member, 1) < 0;
          break;
        }
      }
      rows.off[size_t(i)] = heading || off;
      std::string flags = heading ? "h" : i == selected ? "ps" : "p";
      if (off) flags += 'd';
      if (mate) flags += 'q';
      out.Row(i, flags, {label});
    }
    const double players = apt.Number(Game("playersRemaining"), 0), wait = apt.Number(Game("timeToRespawn"), 0);
    const bool asked = apt.Number(owner, "tryingToSpawn", 0) != 0 || apt.Number(owner, "spawnOn100", 0) != 0 || Shown(apt, apt.Member(owner, "waitSpawn"));
    deploying = asked;
    if (!asked) out.Line({"social"});
    if (players > 0) out.Line({"note", "@PC_PLAYERS_NEEDED\x1f" + Whole(players)});
    else if (wait > 0 && wait < 3600) out.Line({"note", (asked ? "@MP_JOINING_IN\x1f" : "@MP_READY_TO_JOIN_IN\x1f") + Whole(std::ceil(wait))});
    const uint32_t actions = apt.Member(place.common, "actions");
    const auto enabled = [&](int i) {
      const auto action = apt.At(actions, i);
      return apt.Number(action, "isShown", 0) && apt.Number(action, "isEnabled", 1);
    };
    const bool valid = selected >= 0 && selected < int(rows.off.size()) && !rows.off[selected];
    if (asked) out.Line({"button", std::to_string(apt::kCancelDeploy), "Cancel deployment", "cancel"});
    else if (enabled(1) && valid) out.Line({"button", std::to_string(apt::kA), "@PC_DEPLOY", "1"});
    if (enabled(2)) out.Line({"button", std::to_string(apt::kB), "@PC_LOADOUT", "0"});
    const auto mode = apt.String(Game("gameModeID"));
    const int team = int(Value(apt, Game("myTeam"), 0));
    if (!asked && (team == 1 || team == 2) && (mode == "goldrush" || mode == "squadrush" || mode == "conquest"))
      out.Line({"button", std::to_string(apt::kSwapTeam), "Switch team", "0"});
    return true;
  }

  // The squad, before the deployment.
  bool SquadFirst() {
    const uint32_t squad = apt.Member(page, "squadData");
    if (!apt.Length(squad)) return false;
    Title(Mode(), Text(apt, apt.At(Game("mapInfo"), 0), 0));
    out.Line({"half"});
    Members(0, squad, "@PC_YOUR_SQUAD", -1, false);
    return true;
  }

  // A plain menu whose rows have their texts.
  bool Plain(std::string_view section, std::string_view title) {
    for (const uint32_t menu : {owner, apt.Member(owner, "gamemenu"), apt.Member(owner, "menu_game")}) {
      if (apt.Length(apt.Member(menu, "_entries")) < 1) continue;
      Title(section, title);
      if (place.in_level) out.Line({"half"});
      return MenuRows(0, menu, "", true) > 0;
    }
    return false;
  }

  bool Page() {
    std::string section, name;
    if (apt.TypeOf(place.menu) == apt::kTypeArray) {
      section = Text(apt, place.menu, 0);
      name = Text(apt, place.menu, 1);
    } else if (apt.Defined(place.menu)) {
      name = apt.String(place.menu);
    }
    if (place.browser) return Browser();
    if (place.in_level) {
      if (place.level_page == "loading") return Loading();
      if (place.level_page == "scoreboard" || place.level_page == "squadstats" || place.level_page == "lightboard" ||
          name == "MENU_SCOREBOARD") {
        Scoreboard(place.level_page != "lightboard");
        return true;
      }
      if (name == "MENU_IGM_SQUAD") return Squad();
      if (name == "VERTICAL_COLLECTABLES") return Collectables();
      // The game's page "spawn" is the kit's columns, "newspawn" the places to deploy at.
      if (Spawn() || Slots() || SquadFirst()) {
        // Escape leads back between these two: the match's menu and the options have their own ways.
        if (place.level_page == "spawn" || place.level_page == "newspawn") {
          out.Line({"prompt", std::to_string(apt::kMatchMenu), "@PC_MATCH_MENU"});
          out.Line({"prompt", std::to_string(apt::kOptionsPage), "@PC_OPTIONS"});
        }
        return true;
      }
      if (name == "VERTICAL_GAME") return Plain("@MAINMENU_SP", "@PC_MISSION");
      if (name == "MENU_IGM_GAME") return Plain(Mode(), "@PC_GAME");
      return false;
    }
    if (name == "MENU_SP_NEW_GAME") return NewCampaign(), true;
    if (name == "MENU_MY_CAMPAIGN") return Campaign();
    if (name == "VERTICAL_COLLECTABLES") return Collectables();
    if (name == "MENU_PLAY_NOW") return Match("@VERTICAL_MULTIPLAYER", "@MENU_MP_PLAY_NOW");
    if (name == "MENU_COOP_FIND" || name == "MENU_COOP_PRIVATE" || name == "MENU_COOP_PUBLIC") {
      return Match("@VERTICAL_COOP", "@" + name);
    }
    if (name == "MENU_PLAY_WITH_FRIENDS") return WithFriends();
    if (name == "MENU_PRIVATE_TEAM_MATCH") return TeamMatch();
    if (name == "MENU_WEAPONS_AND_GADGETS") return Unlocks();
    if (name == "MENU_VEHICLE_STATS") return Vehicles();
    if (name == "MENU_AWARDS") return Awards();
    if (name == "MENU_DOGTAGS") return DogTags(), true;
    if (name == "MENU_YOUR_STATS") return MyStats(), true;
    if (name == "MENU_LEADERBOARDS") return Leaderboards();
    if (name == "VERTICAL_CREDITS" || name == "VERTICAL_GAMEOVER" || name == "MENU_EXTRAS_CREDITS_VIETNAM") return Credits();
    // Without a name it is told by what it has: the campaign's missions, else a plain menu of its own.
    if (name.empty() && apt.Defined(owner)) {
      return Campaign() || Plain(section.empty() ? "@VERTICAL_SINGLEPLAYER" : section, "@MENU_SP_MY_CAMPAIGN");
    }
    return false;
  }
};

}  // namespace

namespace {
std::mutex g_level_mutex;
std::string g_loading_level;
}  // namespace

std::string LoadingLevel() {
  std::lock_guard lock(g_level_mutex);
  return g_loading_level;
}

// "Levels/MP_006CQ"
void SetLoadingLevel(std::string_view path) {
  std::string name(path.substr(path.find_last_of("/\\") + 1));
  for (char& c : name) c = c >= 'A' && c <= 'Z' ? char(c + 32) : c;
  // It becomes a part of a path.
  for (const char c : name) {
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return;
  }
  std::lock_guard lock(g_level_mutex);
  g_loading_level = std::move(name);
}

uint32_t Extern(Apt& apt) {
  const uint32_t object = apt.Variable("extern");
  return apt.TypeOf(object) == apt::kTypeExtern ? object : apt.Member(apt.root(), "extern");
}

uint32_t MainMenuType(Apt& apt) {
  uint32_t river = apt.Variable("river");
  if (!apt.Defined(river)) river = apt.Member(apt.Variable("_global"), "river");
  return apt.Path(river, {"rome", "MainMenu"});
}

bool BrowserUp(Apt& apt, bool in_level) {
  return apt.String(apt.Member(Extern(apt), in_level ? "psr_paused" : "psr_active")) == "1";
}

void TeamKeys(Apt& apt, bool loading, std::string& team, std::string& objective) {
  const uint32_t game = Extern(apt);
  const std::string mode = apt.String(apt.Member(game, "gameModeID"));
  const uint32_t faction = apt.Member(game, loading ? "loadingFaction" : "hudFaction");
  if (mode == "goldrush" || mode == "squadrush") {
    const bool attack = apt.Number(apt.Member(game, loading ? "loadIsAttacker" : "isAttacker"), 0) == 1;
    team = attack ? "MP_LOADING_TEAM_GR_1" : "MP_LOADING_TEAM_GR_2";
    objective = game_tips::Objective(mode, attack);
  } else if (mode == "tdm") {
    const double number = loading ? apt.Number(apt.At(faction, 2), 1) : apt.Number(apt.At(apt.Member(game, "myTeam"), 0), 1);
    team = "MP_LOADING_TEAM_TDM_" + Whole(number - 1);
    objective = game_tips::Objective(mode, -1);
  } else if (mode == "onslaught") {
    team = "MP_LOADING_OBJECTIVE_HEADER";
    objective = game_tips::Objective(mode, -1);
  } else {
    const int side = int(apt.Number(apt.At(faction, 0), 1));
    const bool vietnam = apt.String(apt.Member(game, "mod")) == "VIETNAM";
    team = side == 2 ? vietnam ? "MP_LOADING_TEAM_NAM_CQ_2" : "MP_LOADING_TEAM_CQ_2"
           : side == 3 ? "MP_LOADING_TEAM_CQ_3" : "MP_LOADING_TEAM_CQ_1";
    objective = game_tips::Objective("conquest", -1);
  }
}

std::string Dialog(Apt& apt, bool& raw) {
  raw = false;
  uint32_t dice = apt.Variable("dice");
  if (!apt.Defined(dice)) dice = apt.Member(apt.Variable("_global"), "dice");
  const uint32_t type = apt.Member(dice, "Dialog");
  const uint32_t stack = apt.Path(type, {"dialogClip", "_dlg_screen"});
  const int count = apt.Length(stack);
  if (count < 1) return {};
  const uint32_t dialog = apt.Path(apt.At(stack, count - 1), {"dlg"});
  if (!dialog) return {};
  const double kind = apt.Number(dialog, "dialogType", -1);
  const auto is = [&](const char* name) { return apt.Number(type, name, -2) == kind; };
  Sheet out;
  const uint32_t clip = apt.Member(dialog, "instanceClip");
  if (is("EULA")) {
    std::string words = apt.LongString(apt.Member(Extern(apt), "eula"), 60000);
    out.Line({"form", apt.String(apt.Member(dialog, "dialogCaption"))});
    out.Line({"text", words});
    out.Line({"button", std::to_string(apt::kA), "BUTTON_EULA_ACCEPT"});
    out.Line({"button", std::to_string(apt::kB), "BUTTON_CANCEL"});
    return out.Take();
  }
  if (is("CREATE_ACCOUNT")) {
    out.Line({"form", apt.String(apt.Member(dialog, "dialogCaption"))});
    if (const std::string words = apt.String(apt.Member(dialog, "dialogText")); !words.empty()) out.Line({"text", words});
    const auto label = [&](const char* row, const char* else_) {
      const std::string words = apt.Caption(apt.Member(clip, row));
      return words.empty() ? std::string(else_) : words;
    };
    out.Line({"field", "0", label("menu_0", "Email"), apt.String(apt.Member(dialog, "email")), "0"});
    out.Line({"field", "1", label("menu_1", "Password"), apt.String(apt.Member(dialog, "password")), "1"});
    const uint32_t ticks = apt.Member(dialog, "checkboxValues");
    out.Line({"check", "2", label("menu_2", "Send me news from EA"), apt.Number(apt.At(ticks, 0), 0) != 0 ? "1" : "0"});
    out.Line({"check", "3", label("menu_3", "Share my details with EA's partners"), apt.Number(apt.At(ticks, 1), 0) != 0 ? "1" : "0"});
    const std::string yes = apt.String(apt.Member(dialog, "leftButtonText")), no = apt.String(apt.Member(dialog, "rightButtonText"));
    out.Line({"button", std::to_string(apt::kA), yes.empty() ? "BUTTON_OK" : yes});
    if (!no.empty()) out.Line({"button", std::to_string(apt::kB), no});
    return out.Take();
  }
  std::string title = apt.String(apt.Member(dialog, "dialogCaption")), text = apt.String(apt.Member(dialog, "dialogText"));
  if (is("CONFIRM_ACCOUNT")) {
    if (const std::string mail = apt.String(apt.Member(dialog, "email")); !mail.empty()) text += "\n" + mail;
  }
  if (const std::string weapon = apt.String(apt.Member(dialog, "weaponName")); !weapon.empty()) {
    if (title.empty()) title = weapon;
    else text = weapon + "\x1e" + text;
    const std::string about = apt.String(apt.Member(dialog, "weaponDesc"));
    if (text.empty()) text = about;
  }
  if (text.empty()) text = apt.String(apt.Member(dialog, "imageDescText"));
  const bool asks = apt.Number(dialog, "hasInputButtons", 0) != 0;
  out.Line({"dialog", title, text, asks ? "0" : "1"});
  // What was won, unlocked or found.
  for (const char* name : {"imageId", "retailImageId"}) {
    if (const std::string picture = apt.String(apt.Member(dialog, name)); !picture.empty()) {
      out.Image(picture, 150);
      break;
    }
  }
  if (asks) {
    const uint32_t buttons = apt.Member(dialog, "btns");
    for (int i = 0; i < apt.Length(buttons); ++i) {
      const uint32_t button = apt.At(buttons, i);
      const std::string which = apt.String(apt.Member(button, "which"));
      const uint32_t code = which == "a" ? apt::kA : which == "b" ? apt::kB : which == "y" ? apt::kY : apt::kX;
      std::string label = apt.String(apt.Member(button, "txt"));
      // "Are you sure" is answered with yes or no.
      if (title == "DIALOG_TITLE_CONFIRM") label = label == "BUTTON_OK" ? "PC_YES" : label == "BUTTON_CANCEL" ? "PC_NO" : label;
      out.Line({"button", std::to_string(code), Key(label)});
    }
  }
  return out.Take();
}

std::string Build(Apt& apt, const Place& place, Nav& nav) {
  nav = {};
  Builder b{apt, place, nav, {}, 0, 0, 0, {}};
  b.game = Extern(apt);
  b.owner = apt.Member(place.common, "dpadVObj");
  const uint32_t actions = apt.Member(place.common, "actions");
  for (const int i : {2, 1, 3, 4}) {
    const uint32_t action = apt.At(actions, i);
    if (!action || apt.Number(action, "isShown", 0) == 0) continue;
    b.page = apt.Member(action, "callbackObj");
    if (!apt.Defined(b.page)) continue;
    if (i == 2) b.back = apt.String(apt.Member(action, "callbackMember"));
    break;
  }
  if (!apt.Defined(b.owner)) b.owner = b.page;
  if (!apt.Defined(b.page)) b.page = b.owner;
  if (place.pause_loadout) {
    if (!b.Slots()) return {};
    b.out.Line({"prompt", std::to_string(apt::kA), "Apply next spawn"});
    b.out.Line({"prompt", std::to_string(apt::kB), "Back"});
    return b.out.Take();
  }
  if (!b.Page()) return {};
  b.Tabs();
  b.Prompts();
  return b.out.Take();
}

std::string UnlockIcon(const std::string& id) {
  // Persistent ids and the filenames in ondemand_awards do not always agree.
  const auto key = kits::Lower(id);
  static const std::map<std::string, std::string> icons = {
      {"ammb", "items/size2/ammobox"},
      {"rept", "items/size2/powertool"},
      {"medk", "items/size2/medkit"},
      {"mots", "items/size2/motionsensor"},
      {"40mmsmk", "items/size2/gl_smoke"},
      {"atm", "items/size2/atmine"},
      {"defi", "items/size2/defib"},
      {"mst", "items/size2/mortarstrike"},
      {"40mmsg", "items/size2/gl_shotgun"},
      {"m2cg", "items/size2/carlgustaf"},
      {"m136", "items/size2/m136"},
      {"sp_spscope", "items/size2/sniperspotter"},
      {"sp_vehmosens", "specializations/spec_vehicle/size2/vehiclemotionsensor"},
      {"sp_harveharm", "specializations/spec_vehicle/size2/hardenedarmor"},
      {"sp_tnsmk", "specializations/spec_vehicle/size2/smokelaunchers"},
      {"sp_vreload", "specializations/spec_vehicle/size2/reloadtimer"},
      {"sp_tnzm", "specializations/spec_vehicle/size2/canonoptics"},
      {"sp_coaxmg", "specializations/spec_vehicle/size2/coaxmg"},
      {"sp_vdamage", "specializations/spec_vehicle/size2/extradamage"},
      {"sp_medheal", "specializations/spec_item/size2/medkitspeed"},
      {"sp_medradius", "specializations/spec_item/size2/medkitrange"},
      {"sp_assault_r", "specializations/spec_weapon/size2/reddotscopear"},
      {"sp_smg_r", "specializations/spec_weapon/size2/reddotscopesmg"},
      {"sp_lmg_r", "specializations/spec_weapon/size2/reddotscopelmg"},
      {"sp_sniper_r", "specializations/spec_weapon/size2/reddotscopesr"},
      {"sp_assault_s", "specializations/spec_weapon/size2/scopear"},
      {"sp_smg_s", "specializations/spec_weapon/size2/scopesmg"},
      {"sp_lmg_s", "specializations/spec_weapon/size2/scopelmg"},
      {"sp_sniper_s", "specializations/spec_weapon/size2/scopesr"},
      {"sp_assault_a", "specializations/spec_weapon/size2/arplus"},
      {"sp_smg_a", "specializations/spec_weapon/size2/smgplus"},
      {"sp_lmg_aim", "specializations/spec_weapon/size2/lmgplus"},
      {"sp_sczmplus", "specializations/spec_weapon/size2/srscopeplus"},
      {"scar", "weapons/size2/fnscarl"},
      {"m249", "weapons/size2/m249fnminimi"},
      {"qby88", "weapons/size2/qbu88"},
      {"qju88", "weapons/size2/qjy88"},
      {"pp2", "weapons/size2/pp2000"},
      {"m416", "weapons/size2/hk416"},
      {"uzi", "weapons/size2/imiuzi"},
  };
  if (auto it = icons.find(key); it != icons.end()) return "/awards/images/" + it->second;
  return "/awards/images/weapons/size2/" + key;
}

}  // namespace bfbc2::pages
