#include "bfbc2_pc_pages.h"
#include "bfbc2_admin.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#endif

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <iterator>
#include <fstream>
#include <utility>

#include <imgui_internal.h>
#include <rex/app/app.h>
#include <rex/cvar.h>
#include <rex/logging.h>

#include "bfbc2_live_settings.h"
#include "bfbc2_host_ranks.h"
#include "bfbc2_game_font.h"
#include "bfbc2_game_images.h"
#include "bfbc2_match_hud.h"
#include "bfbc2_menu_stage.h"
#include "bfbc2_online.h"
#include "bfbc2_start_menu.h"

namespace bfbc2 {

struct PcPages::Shown : look::Ink {
  Stage s;
  explicit Shown(const Stage& stage) : look::Ink(look::InkOf(stage)), s(stage) {}
  void Fit(float x, float y, float w, const std::string& text, float size, ImU32 color, char align = 'l') const {
    look::Fit(s, x, y, w, text, size, color, align);
  }
  void Panel(float x, float y, float w, float h, const std::string& title) const {
    s.Box(x, y, w, h, s.Color(0, 0, 0, 120));
    s.Box(x, y, w, 2, orange);
    if (!title.empty()) Fit(x + 16, y + 12, w - 32, Upper(title), 21, white);
  }
  bool Picture(const std::string& name, float x, float y, float w, float h) const {
    const game_images::Picture* picture = name.empty() ? nullptr : game_images::Find(name, true);
    if (!picture) return false;
    const float scale = std::min(w / picture->width, h / picture->height), pw = picture->width * scale, ph = picture->height * scale;
    x += (w - pw) * 0.5f;
    y += (h - ph) * 0.5f;
    s.list->AddImage(picture->texture->GetTexRef(), s.At(x, y), s.At(x + pw, y + ph), ImVec2(0, 0), ImVec2(1, 1), s.Color(255, 255, 255));
    return true;
  }
};

namespace {

constexpr float kLeft = look::kLeft, kRight = look::kRight, kBottom = 636, kFull = kRight - kLeft;

bool Same(std::string_view a, std::string_view b) {
  return std::ranges::equal(a, b, [](unsigned char x, unsigned char y) { return std::tolower(x) == std::tolower(y); });
}
std::string Lower(std::string text) {
  for (char& c : text) c = char(std::tolower(static_cast<unsigned char>(c)));
  return text;
}
bool Digit(char c) { return c >= '0' && c <= '9'; }
bool NameChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == ' ' || c == '-' || c == '_'; }

std::string RankPicture(int rank) {
  char name[48];
  std::snprintf(name, sizeof(name), "/awards/images/ranks/r%03d", std::clamp(rank, 1, 50));
  return rank > 0 ? std::string(name) : std::string();
}

std::string Clock(int seconds) {
  char text[24];
  if (seconds >= 3600) std::snprintf(text, sizeof(text), "%d:%02d:%02d", seconds / 3600, seconds / 60 % 60, seconds % 60);
  else std::snprintf(text, sizeof(text), "%d:%02d", seconds / 60, seconds % 60);
  return text;
}

const char* PlatformName(const std::string& platform) {
  return platform == "psn" ? "PlayStation 3" : platform == "xbl" ? "Xbox 360" : platform == "rpcn" ? "RPCS3" : "";
}

std::string Picture(const std::string& level) { return level.empty() ? std::string() : "/awards/images/levels/" + Lower(level); }

void* Window() {
#ifdef _WIN32
  return GetActiveWindow();
#else
  return nullptr;
#endif
}

// The next of some numbers.
int StepOf(std::initializer_list<int> values, int now, int by) {
  int at = 0, best = 1 << 30, i = 0;
  for (const int v : values) {
    if (std::abs(v - now) < best) best = std::abs(v - now), at = i;
    ++i;
  }
  return *(values.begin() + std::clamp(at + by, 0, int(values.size()) - 1));
}

constexpr std::string_view kModes[] = {"All modes", "Conquest", "Rush", "Squad Rush", "Squad Deathmatch", "Onslaught"};
constexpr const char* kGames[] = {"All games", "Bad Company 2", "Vietnam", "Bad Company 1", "Battlefield 1943", "Battlefield 2", "Battlefield 2142", "Battlefield 3", "Other packs"};
constexpr std::string_view kSources[] = {"", "BC2", "NAM", "BC1", "1943", "BF2", "2142", "BF3", "PACK"};
constexpr const char* kSizes[] = {"All sizes", "16", "32", "64", "Default"};

// "Conquest - Vietnam / Hill 137": the mode and the map of a level's label.
std::pair<std::string, std::string> Parts(const std::string& label) {
  const size_t at = label.find(" - ");
  if (at == std::string::npos) return {std::string(), label};
  return {label.substr(0, at), label.substr(at + 3)};
}

// Host display only. BC1_ is BC2's own remake of Oasis or Harvest Day.
// BFBC1_ is the converted original, even when both share a name and mode.
struct RotationMap {
  const char* game;
  std::string name, mode;
};
// The layout suffix ("16", "32", "64") of a level id, without its game mode suffix.
std::string LayoutOf(std::string id, std::string_view mode) {
  const bool stock = id.starts_with("MP_") || id.starts_with("NAM_") || id.starts_with("BC1_") || id.starts_with("ONS_");
  const auto ends = [&id](std::string_view suffix) {
    if (id.size() <= suffix.size() || id.compare(id.size() - suffix.size(), suffix.size(), suffix) != 0) return false;
    id.resize(id.size() - suffix.size());
    return true;
  };
  if (mode == "Squad Deathmatch") { if (!ends("_SDM") && stock) ends("SDM"); }
  else if (mode == "Squad Rush") { if (!ends("_SQR")) { if (!ends("_SR") && stock) { if (!ends("SQR")) ends("SR"); } } }
  else if (mode == "Rush") { if (!ends("_GR")) { if (!ends("_R") && stock) { if (!ends("GR")) ends("R"); } } }
  else if (mode == "Conquest") { if (!ends("_CQ") && stock) ends("CQ"); }
  if (id.ends_with("_16") || id.ends_with("_32") || id.ends_with("_64")) return id.substr(id.size() - 2);
  return "";
}

RotationMap RotationEntry(const PrivateLevel& level) {
  const auto& id = level.id;
  auto [mode, name] = Parts(level.label);
  const char* game = "PACK";
  if (id.starts_with("BFBC1_")) game = "BC1";
  else if (id.starts_with("BF1943_")) game = "1943";
  else if (id.starts_with("BF2_")) game = "BF2";
  else if (id.starts_with("BF2142_")) game = "2142";
  else if (id.starts_with("BF3_")) game = "BF3";
  else if (id.starts_with("NAM_")) {
    game = "NAM";
    constexpr std::string_view prefix = "Vietnam / ";
    if (name.starts_with(prefix)) name.erase(0, prefix.size());
  } else if (id.starts_with("MP_") || id.starts_with("ONS_") || id.starts_with("BC1_")) {
    game = "BC2";
  }
  return {game, std::move(name), std::move(mode)};
}

}  // namespace

// ---- Opening, and what goes on behind a page

void PcPages::ReadPlan() {
  if (plan_read_) return;
  plan_read_ = true;
  plan_ = host::Load(host::PlanFile());
  masters_ = host::Masters();
  if (plan_.master.empty()) plan_.master = masters_.empty() ? host::kNoMaster : masters_.front();
  if (plan_.master != host::kNoMaster && std::ranges::none_of(masters_, [&](const std::string& m) { return Same(m, plan_.master); })) {
    masters_.push_back(plan_.master);
    host::SaveMasters(masters_);
  }
}

void PcPages::Open(Page page) {
  if (page == page_) return;
  if (page == Page::kHost) host_tab_ = page_ == Page::kMasters ? HostTab::kNetwork : HostTab::kQuick;
  pending_match_.reset();
  page_ = page;
  leaving_ = 0;
  fade_ = 0;
  note_.clear();
  ask_ = {};
  form_.Reset();
  switch (page) {
    case Page::kServers:
      form_.Reset(tab_ ? "matches" : "servers");
      asked_ = -100;
      ReadPlan();
      break;
    case Page::kMasters:
      ReadPlan();
      form_.Reset("masters");
      master_text_.clear();
      master_old_.clear();
      masters_at_ = -100;
      master_row_ = 0;
      for (size_t i = 0; i < masters_.size(); ++i) {
        if (Same(masters_[i], plan_.master)) master_row_ = int(i);
      }
      break;
    case Page::kHost:
      asked_ = -100;
      ReadPlan();
      port_text_ = std::to_string(plan_.port);
      // A DLC that is gone takes its weapons with it.
      if (!preparing_match_.valid() && !armory::Available(plan_.weapons)) plan_.weapons = "maps";
      form_.Reset(host_tab_ == HostTab::kNetwork ? "master" : "where_runs");
      break;
    case Page::kPlayers:
      form_.Reset("roster");
      break;
    case Page::kAdmin:
      form_.Reset("roster");
      cards_at_ = ImGui::GetTime();
      admin_set_at_ = -100;
      admin_map_ = 0;
      if (own_background_ && !GetUiBridge().hosting.on.load()) Tell("host " + rex::cvar::GetFlagByName("user_profile_name"));
      break;
    case Page::kFriends:
      form_.Reset("friends");
      friends_.Refresh(false);
      break;
    case Page::kTogether:
    case Page::kCompare:
      form_.Reset(page == Page::kTogether ? "friends" : "compare");
      compare_on_ = false;
      friends_.Refresh(page == Page::kCompare);
      if (const std::string me = rex::cvar::GetFlagByName("user_profile_name"); !me.empty() && !me_.Has(me)) me_.Add(me);
      me_.Refresh(false);
      break;
    case Page::kProfile:
      name_ = rex::cvar::GetFlagByName("user_profile_name");
      names_ = install::KnownPlayers();
      name_changed_ = tag_read_ = false;
      import_.clear();
      if (!name_.empty() && !me_.Has(name_)) me_.Add(name_);
      me_.Refresh(true);
      form_.Reset("name");
      break;
    case Page::kFiles: (void)install::Overview(true); break;
    case Page::kQuit: form_.Reset("no"); break;
    case Page::kCredits: form_.Reset("own"); break;
    default: break;
  }
}

void PcPages::OpenHost() {
  Open(Page::kHost);
  // Maps of a pack that is gone: they are not in the list any more, so nobody could take them out.
  if (const auto& levels = online_.private_levels(); !levels.empty()) {
    std::erase_if(plan_.maps, [&](const std::string& id) { return std::ranges::find(levels, id, &PrivateLevel::id) == levels.end(); });
  }
  // The multiplayer maps that Onslaught took the place of.
  if (host::Onslaught(plan_) && !match_maps_.empty()) {
    plan_.maps = std::exchange(match_maps_, {});
    map_kind_ = 0;
  }
}

void PcPages::OpenOnslaught() {
  Open(Page::kHost);
  if (!host::Onslaught(plan_)) {
    const auto& levels = online_.private_levels();
    const auto first = std::ranges::find_if(levels, [](const PrivateLevel& level) { return level.id.starts_with("ONS_"); });
    if (first != levels.end()) {
      match_maps_ = plan_.maps;
      plan_.maps = {first->id};
    }
  }
  map_game_ = map_size_ = 0;
  map_kind_ = 5;
  map_row_ = 0;
}

void PcPages::OpenMatches() {
  tab_ = 1;
  page_ = Page::kNone;
  Open(Page::kServers);
}

void PcPages::HostFailed() {
  Open(Page::kHost);
  Note("The match could not be started. The log has the reason ([Online]).", true);
  host::WantRate(0);
}

void PcPages::Close() {
  pending_match_.reset();
  page_ = Page::kNone;
  ask_ = {};
  leaving_ = 0;
  form_.Reset();
}

void PcPages::OnlyFiles() {
  Open(Page::kFiles);
  only_files_ = true;
}

void PcPages::Note(std::string text, bool bad) {
  note_ = std::move(text);
  note_bad_ = bad;
  note_at_ = ImGui::GetTime();
}

std::string PcPages::TakeEntry() { return std::exchange(entry_, {}); }

int PcPages::FilesMissing() {
  int missing = 0;
  for (const install::Part& part : install::Overview()) {
    if (!part.required || part.state == install::Part::kInstalled) continue;
    if (part.id == install::Part::kGame) return -1;
    ++missing;
  }
  return missing;
}

std::string PcPages::MapName(const std::string& id) const {
  for (const PrivateLevel& level : online_.private_levels()) {
    if (level.id == id) return Parts(level.label).second;
  }
  return id;
}

std::string PcPages::RotationName(const std::string& id) const {
  const auto& levels = online_.private_levels();
  const auto level = std::ranges::find(levels, id, &PrivateLevel::id);
  if (level == levels.end()) return id;
  auto [game, name, mode] = RotationEntry(*level);
  const auto size = LayoutOf(id, mode);
  if (mode == "Conquest") mode = "CQ";
  else if (mode == "Squad Rush") mode = "SQR";
  else if (mode == "Squad Deathmatch") mode = "SQDM";
  if (!size.empty()) mode += " / " + size;
  return std::string(game) + " / " + name + (mode.empty() ? "" : " (" + mode + ")");
}

// The level of PS Restored's words for it ("ARICA HARBOR", "CONQUEST").
std::string PcPages::LevelOf(const std::string& map, const std::string& mode) const {
  std::string other;
  for (const PrivateLevel& level : online_.private_levels()) {
    const auto [kind, name] = Parts(level.label);
    const size_t slash = name.find(" / ");
    if (!Same(slash == std::string::npos ? name : name.substr(slash + 3), map)) continue;
    if (Same(kind, mode) || (Same(mode, "Squad DM") && kind == "Squad Deathmatch")) return level.id;
    if (other.empty()) other = level.id;
  }
  return other;
}

std::vector<UiBridge::Server> PcPages::PsServers() {
  UiBridge& bridge = GetUiBridge();
  std::vector<UiBridge::Server> out;
  while (bridge.servers_lock.test_and_set(std::memory_order_acquire)) {}
  out.assign(bridge.servers.begin(), bridge.servers.begin() + bridge.server_count);
  bridge.servers_lock.clear(std::memory_order_release);
  return out;
}

bool PcPages::CheckCapacity(int slots) {
  const bool large = slots > host::kStandardSlots;
  if (host::LargeMatches() == large) return true;
  Question(large ? "Remastered multiplayer" : "PS Restored multiplayer",
           large ? "Leave PS Restored compatibility mode and reopen for Remastered multiplayer?"
                 : "PS Restored uses the original network protocol. Reopen in compatibility mode?",
           {"Restart", "Cancel"}, [this, large](int button) {
             if (!button && !host::RestartForCapacity(large))
               Note("Could not restart the game. Your server is still running.", true);
           });
  return false;
}

void PcPages::JoinMatch(const std::string& address, int port, const std::string& map, const std::string& sky, const std::string& name, int rate, const std::string& weapons,
                        const std::string& weapon_contents, int hardcore, int friendly_fire) {
  // A map of a pack that is not installed here: the game would wait for files that do not come.
  const auto& levels = online_.private_levels();
  const bool own = map.starts_with("MP_") || map.starts_with("NAM_") || map.starts_with("ONS_") || map.starts_with("BC1_") || map.find('_') == std::string::npos;
  if (!own && !levels.empty() && std::ranges::none_of(levels, [&](const PrivateLevel& level) { return Same(level.id, map); })) {
    Note("This server plays " + map + ", a map of a pack that you do not have. Install the same map pack on the Game files page.", true);
    return;
  }
  if (!weapons.empty() && weapons != "maps") {
    if (const std::string why = armory::WhyNot(weapons, weapon_contents); !why.empty()) {
      Note(why, true);
      return;
    }
  }
  admin::Leave();
  join_server_.clear();
  join_rate_ = rate;
  join_hardcore_ = hardcore;
  join_friendly_fire_ = friendly_fire;
  join_address_ = address + ":" + std::to_string(port);
  join_map_ = map;
  join_sky_ = sky;
  join_weapons_ = weapons;
  join_contents_ = weapon_contents;
  join_name_ = name;
  join_at_ = ImGui::GetTime();
  const auto& ours = host::Server();
  own_background_ = ours.running && ours.plan.port == port && ours.plan.name == name;
  own_entered_ = false;
  joined_match_ = true;
  Note("Joining " + name + " ...");
}

void PcPages::JoinPsRestored(const std::string& server) {
  if (!CheckCapacity(host::kStandardSlots)) return;
  admin::Leave();
  join_address_.clear();
  own_background_ = joined_match_ = false;
  host::WantRate(0);  // theirs is the game's own
  host::WantWeapons("maps");
  join_server_ = join_name_ = server;
  join_at_ = ImGui::GetTime();
  Note("Joining " + server + " ...");
}

void PcPages::Update(bool in_menu, bool dialog) {
  UiBridge& bridge = GetUiBridge();
  const double now = ImGui::GetTime();
  const int phase = rex::cvar::Query<int32_t>("client_phase");
  if (!friends_read_) {
    friends_.Load(install::GetLayout().root / "friends.txt");
    friends_read_ = true;
  }
  if (phase == 2) rules_entered_ = true;
  if (in_menu && phase != 2 && (rules_entered_ || now - joined_at_ > 30)) {
    bridge.joined_hardcore = bridge.joined_friendly_fire = -1;
    rules_entered_ = false;
  }
  host::UpdateSky(phase == 2, in_menu);
  host::UpdateRate(phase == 2, in_menu);
  host::UpdateWeapons(phase == 2, in_menu);
  // A refused name is put right on My profile; another try that works needs nothing.
  if (bridge.login_refused.load()) {
    if (bridge.server_state.load() > 0) bridge.login_refused = false, refused_at_ = -1;
    else if (!in_menu || dialog || phase == 2) refused_at_ = -1;
    else if (refused_at_ < 0) refused_at_ = now;
    else if (now - refused_at_ > 1.5) {
      bridge.login_refused = false;
      refused_at_ = -1;
      refused_ = true;
      install::KeyRefused(rex::cvar::GetFlagByName("user_profile_name"));
      if (page_ == Page::kServers) bridge.browse_back = true;
      Open(Page::kProfile);
      form_.Choose("key");
    }
  }
  if (page_ == Page::kServers || page_ == Page::kFriends || page_ == Page::kTogether) feed_.Refresh(10);
  if (bridge.players_asked.load()) {
    const bool admin = bridge.admin_asked.exchange(false) && bridge.is_host.load();
    if (phase == 2 && !up() && !dialog) {
      cards_.assign(bridge.cards.begin(), bridge.cards.begin() + bridge.card_count);
      card_row_ = bridge.card_focus;
      admin_from_players_ = false;
      Open(admin ? Page::kAdmin : Page::kPlayers);
    } else if (page_ == Page::kAdmin && bridge.card_count > 0) {
      // Who is there now; the chosen one stays the chosen one.
      const std::string chosen = cards_.empty() ? std::string() : cards_[size_t(std::clamp(card_row_, 0, int(cards_.size()) - 1))].name;
      cards_.assign(bridge.cards.begin(), bridge.cards.begin() + bridge.card_count);
      const auto at = std::ranges::find_if(cards_, [&](const auto& p) { return chosen == p.name; });
      if (at != cards_.end()) card_row_ = int(at - cards_.begin());
    }
    bridge.players_asked = false;
  }
  // Only the one whose server it is: this game's own, or the one that it runs in the background and plays on.
  if (joined_match_) {
    if (phase == 2 && bridge.level_there.load()) own_entered_ = true;
    if (in_menu && phase != 2 && (own_entered_ || now - join_at_ > 90)) joined_match_ = own_background_ = false;
  }
  if (own_background_ && !host::Server().running) own_background_ = false;
  bridge.players_match = bridge.hosting.on.load() || joined_match_;
  const bool owner = bridge.hosting.on.load() || own_background_;
  if (!joined_match_ || owner) admin::Leave();
  else if (phase == 2 && bridge.level_there.load()) {
    admin::Tick();
    if (auto note = admin::Notice(); !note.empty()) Note(note);
  }
  bridge.is_host = owner || (joined_match_ && phase == 2 && admin::Remote().allowed);
  if (page_ == Page::kAdmin && !bridge.is_host.load()) Close();
  if ((page_ == Page::kPlayers || page_ == Page::kAdmin) && (phase != 2 || !bridge.level_there.load())) Close();
  if (bridge.compare_asked.exchange(false) && page_ == Page::kNone) Open(Page::kCompare);
  // The game's page is on its way out; a question of its own may keep it there.
  if (bridge.onslaught_asked.exchange(false)) onslaught_at_ = now;
  if (onslaught_at_ >= 0) {
    if (now - onslaught_at_ > 4 || page_ != Page::kNone) {
      onslaught_at_ = -1;
    } else if (in_menu && !dialog && !bridge.page_sheet.version.load()) {
      onslaught_at_ = -1;
      OpenOnslaught();
    }
  }
  if (const uint32_t version = feed_.version(); version != live_version_) {
    live_version_ = version;
    live_ = feed_.Get();
    friends_.Take(live_);
    me_.Take(live_);
  }

  // PS Restored's browser is on: its page is ours.
  const bool browser = bridge.browser_up.load();
  if (browser && !browser_was_ && page_ != Page::kServers) {
    tab_ = 0;
    Open(Page::kServers);
  }
  if (!browser && browser_was_ && page_ == Page::kServers && tab_ == 0 && join_address_.empty()) Close();
  browser_was_ = browser;
  // The game's own page would show without this one: it stays until the browser behind it is gone.
  if (leaving_ > 0 && !browser) Close();
  else if (leaving_ > 0 && now - leaving_ > 1.5) leaving_ = 0;

  // The players of the match, for the friends page.
  if (const uint32_t version = bridge.match_version.load(); version != met_version_) {
    met_version_ = version;
    std::string names;
    while (bridge.match_lock.test_and_set(std::memory_order_acquire)) {}
    names = bridge.match_players;
    bridge.match_lock.clear(std::memory_order_release);
    const std::string me = rex::cvar::GetFlagByName("user_profile_name");
    std::vector<std::string> now_there;
    for (size_t from = 0; from < names.size();) {
      const size_t to = std::min(names.find('\n', from), names.size());
      const auto row = std::string_view(names).substr(from, to - from);
      from = to + 1;
      auto name = hud::ScorePlayerName(row);
      if (name.empty() || Same(name, me)) continue;
      // Older player cards saved the full display name, including the clan tag.
      if (row != name && friends_.Has(row)) name = row;
      friends_.Seen(name, playing_on_);
      now_there.emplace_back(name);
    }
    // The newest first, then the ones from before.
    for (std::string& name : met_) {
      if (std::ranges::find(now_there, name) == now_there.end() && now_there.size() < 100) now_there.push_back(std::move(name));
    }
    met_ = std::move(now_there);
  }

  // Back in the menu without the match: said why, on the list of servers.
  if (!entering_.empty()) {
    if (phase == 2 && bridge.level_known.load()) entering_loads_ = true;
    if (!in_menu || phase == 2) back_at_ = -1;
    else if (back_at_ < 0) back_at_ = now;
    // Its answer was waited for (phase 2) or it was never asked.
    if (phase == 2) entering_asked_ = true;
    const bool failed = back_at_ >= 0 && now - back_at_ > (entering_loads_ || entering_asked_ ? 1.0 : 20.0);
    if (bridge.level_there.load() || dialog || now - entering_at_ > 240) {
      entering_.clear();
    } else if (failed) {
      const std::string server = entering_;
      const bool loads = entering_loads_;
      entering_.clear();
      Open(Page::kServers);
      Note(loads ? "The connection to " + server + " ended while its map was loading. Try it again, or take another server."
                 : server + " did not let you in or did not answer. Try it again, or take another server.", true);
    }
  }
  bridge.joining = !entering_.empty() && now - entering_at_ < 60;

  if (preparing_match_.valid() && preparing_match_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    std::optional<armory::Selection> weapons;
    try {
      weapons = preparing_match_.get();
    } catch (const std::exception& e) {
      REXLOG_ERROR("[Armory] match preparation failed: {}", e.what());
    }
    if (pending_match_) {
      const host::Plan plan = std::move(*pending_match_);
      pending_match_.reset();
      if (!in_menu || phase == 2 || !online_.PrivateReady()) {
        Note("The game's main menu is not ready yet.", true);
      } else if (!weapons || !armory::Select(*weapons)) {
        Note("Could not prepare the weapons for this map. Check the [Armory] log.", true);
      } else if (online_.HostMatch(plan)) {
        plan_.unlocks = host::Rule::kOff;
        host::WantSky(plan.sky);
        host::WantRate(plan.rate);
        Close();
      } else {
        host::WantWeapons("maps");
        Note("The game's main menu is not ready yet.", true);
      }
      return;
    }
  }

  if (join_address_.empty() && join_server_.empty()) return;
  if (phase == 2 && !browser) {
    join_address_.clear();
    join_server_.clear();
    if (page_ != Page::kNone) Close();
    return;
  }
  if (now - join_at_ > 25) {
    Note("The game could not join " + join_name_ + ".", true);
    join_address_.clear();
    join_server_.clear();
    return;
  }
  if (!join_address_.empty()) {
    if (browser) {
      if (now - browser_at_ > 1.5) bridge.browse_back = true, browser_at_ = now;
    } else if (in_menu) {
      host::WantWeapons(join_weapons_, join_map_, join_contents_);
      if (!online_.JoinServer(join_address_, join_map_)) return;
      if (!own_background_) {
        const auto colon = join_address_.rfind(':');
        admin::Join(join_address_.substr(0, colon), rex::cvar::Query<int32_t>("online_beacon_port"),
                    std::atoi(join_address_.c_str() + colon + 1), rex::cvar::GetFlagByName("user_profile_name"));
      }
      host::WantSky(join_sky_);
      host::WantRate(join_rate_);
      bridge.joined_hardcore = join_hardcore_;
      bridge.joined_friendly_fire = join_friendly_fire_;
      playing_on_.clear();
      join_address_.clear();
      joined_at_ = now;
      Close();
    }
    return;
  }
  if (!browser) {
    if (in_menu && now - browser_at_ > 6) entry_ = "psr-browse", browser_at_ = now;
    return;
  }
  // Once: the plugin has it then.
  if (joined_at_ > join_at_) return;
  const auto servers = PsServers();
  const auto found = std::ranges::find_if(servers, [&](const UiBridge::Server& s) {
    const size_t n = std::string_view(s.name).size();
    return Same(s.name, join_server_) || (n >= 30 && join_server_.size() > n && Same(s.name, join_server_.substr(0, n)));
  });
  if (found == servers.end()) {
    if (bridge.server_state.load() != 0 && now - browser_at_ > 8 && now - join_at_ > 8) {
      Note(join_server_ + " is not on PS Restored's list now.", true);
      join_server_.clear();
    }
    return;
  }
  const auto* live = live_.Find(join_server_);
  bridge.joined_hardcore = live ? live->hardcore : -1;
  bridge.joined_friendly_fire = live ? live->friendly_fire : -1;
  bridge.browse_join = int(found - servers.begin()) + 1;
  playing_on_ = found->name;
  joined_at_ = now;
  entering_ = found->name;
  entering_at_ = now;
  entering_loads_ = entering_asked_ = false;
  back_at_ = -1;
}

void PcPages::Back() {
  UiBridge& bridge = GetUiBridge();
  bridge.sound = kSoundBack;
  if (!join_address_.empty() || !join_server_.empty()) {
    join_address_.clear();
    join_server_.clear();
    note_.clear();
    return;
  }
  if (only_files_) {
    rex::app::RequestShutdown(0);
    return;
  }
  if (page_ == Page::kTogether) {
    Open(Page::kFriends);
    return;
  }
  if (page_ == Page::kMasters) {
    Open(masters_from_);
    return;
  }
  if (page_ == Page::kAdmin && admin_from_players_) {
    Open(Page::kPlayers);
    return;
  }
  if (page_ == Page::kHost) host::Save(host::PlanFile(), plan_);
  if (page_ == Page::kServers) bridge.browse_back = true;  // also when it still opens
  if (page_ == Page::kServers && bridge.browser_up.load()) leaving_ = ImGui::GetTime();
  else Close();
}

void PcPages::Draw(ImGuiIO& io, MenuBackdrop* backdrop, bool interactive) {
  if (!up() || io.DisplaySize.x < 64 || io.DisplaySize.y < 64) return;
  game_font::Update(*io.Fonts);
  fade_ = std::min(1.0f, fade_ + io.DeltaTime * 8);
  if (!BeginScreen("##bfbc2-pages", io.DisplaySize, interactive)) {
    ImGui::End();
    return;
  }
  // Over the start menu, whichever of the two was there first.
  ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
  const Stage s = StageOf(ImGui::GetWindowDrawList(), io.DisplaySize, fade_);
  const Shown c(s);
  if (page_ == Page::kQuit) {
    form_.Begin(s, io, interactive);
    DrawQuit(io, c);
    form_.End();
    if (form_.back()) Back();
    ImGui::End();
    return;
  }
  s.list->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(12, 12, 12, 255));
  if (backdrop) {
    backdrop->Show(page_ == Page::kCredits ? "extras" : page_ == Page::kProfile || page_ == Page::kFiles ? "op" : "mp");
    backdrop->Draw(s.list, io.DisplaySize, 1);
  }
  s.list->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(8, 8, 8, backdrop ? 208 : 0));
  form_.Begin(s, io, interactive && leaving_ == 0 && ask_.buttons.empty());
  switch (page_) {
    case Page::kServers: DrawServers(c); break;
    case Page::kHost: DrawHost(c); break;
    case Page::kFriends: DrawFriends(c); break;
    case Page::kProfile: DrawProfile(c); break;
    case Page::kFiles: DrawFiles(c); break;
    case Page::kCredits: DrawCredits(c); break;
    case Page::kTogether: DrawTogether(c); break;
    case Page::kPlayers: DrawPlayers(c); break;
    case Page::kAdmin: DrawAdmin(c); break;
    case Page::kCompare: DrawCompare(c); break;
    case Page::kMasters: DrawMasters(c); break;
    default: break;
  }
  constexpr const char* kPlaces[] = {"", "servers", "host", "friends", "profile", "files", "", "credits", "together", "compare", "masters", "players", "admin"};
  look::Hint(s, "", MenuHint(std::string(kPlaces[size_t(page_)]) + "/" + form_.pointed()));
  if (!note_.empty() && (ImGui::GetTime() - note_at_ < 9 || !join_address_.empty() || !join_server_.empty())) {
    c.Fit(kLeft + 420, 84, kFull - 420, note_, 18, note_bad_ ? c.red : c.note, 'r');
  }
  form_.End();
  if (form_.back()) Back();
  if (!ask_.buttons.empty()) DrawQuestion(io, c);
  ImGui::End();
}

void PcPages::Question(std::string title, std::string text, std::vector<std::string> buttons, std::function<void(int)> done) {
  ask_ = {std::move(title), std::move(text), std::move(buttons), std::move(done)};
  ask_form_.Reset("ask" + std::to_string(ask_.buttons.size() - 1));
}

void PcPages::DrawQuestion(ImGuiIO& io, const Shown& c) {
  const int n = int(ask_.buttons.size());
  constexpr float w = 620, in = 640 - w * 0.5f + 28, iw = w - 56;
  // As high as its words.
  ImFont* font = Stage::Font(false);
  const float words = font->CalcTextSizeA(18 * c.s.scale, FLT_MAX, iw * c.s.scale, ask_.text.c_str()).y / c.s.scale;
  const float h = 28 + 42 + words + 24 + 42 + 28, y = 360 - h * 0.5f;
  c.s.list->AddRectFilled(ImVec2(0, 0), io.DisplaySize, c.s.Color(0, 0, 0, 170));
  c.s.Box(640 - w * 0.5f, y, w, h, c.s.Color(16, 16, 16, 255));
  c.s.Box(640 - w * 0.5f, y, w, 3, c.orange);
  c.Fit(in, y + 26, iw, Upper(ask_.title), 26, c.orange);
  c.s.WriteWrapped(in, y + 70, iw + 2, ask_.text, 18, c.white);
  ask_form_.Begin(c.s, io, true);
  int pressed = -1;
  const float bw = (iw - 10 * float(n - 1)) / float(n);
  for (int i = 0; i < n; ++i) {
    if (ask_form_.Button("ask" + std::to_string(i), in + float(i) * (bw + 10), y + h - 70, bw, ask_.buttons[size_t(i)], false, 'c', 42)) pressed = i;
  }
  ask_form_.End();
  if (ask_form_.back()) {
    ask_ = {};
    GetUiBridge().sound = kSoundBack;
  } else if (pressed >= 0) {
    // What it does may ask the next one.
    const auto done = std::exchange(ask_, {}).done;
    if (done) done(pressed);
  }
}

// ---- The servers

void PcPages::DrawServerPanel(const Shown& c, float top, const std::string& name, const std::string& map, const std::string& picture,
                              const std::string& mode, int players, int most, const std::vector<std::string>& lines) {
  constexpr float x = 862, w = kRight - x, in = x + 16, iw = w - 32;
  c.Panel(x, top, w, kBottom - top, name);
  float y = top + 46;
  if (c.Picture(picture, in, y, iw, 172)) y += 182;
  c.Fit(in, y, iw, Upper(map), 24, c.orange);
  c.Fit(in, y + 30, iw, mode, 18, c.white);
  y += 64;
  if (players >= 0 && most > 0) {
    c.Fit(in, y, iw, "Players", 15, c.grey);
    c.Fit(in, y, iw, std::to_string(players) + " of " + std::to_string(most), 17, c.white, 'r');
    look::Progress(c.s, in, y + 24, iw, float(players) / float(most));
    y += 42;
    c.Fit(in, y, iw, players >= most ? "The server is full" : std::to_string(most - players) + " free", 16, players >= most ? c.red : c.grey);
    y += 28;
  }
  for (const std::string& line : lines) {
    if (y > kBottom - 24) break;
    y += c.s.WriteWrapped(in, y, iw, line, 16, c.white) + 6;
  }
}

void PcPages::DrawServers(const Shown& c) {
  UiBridge& bridge = GetUiBridge();
  const bool in_level = rex::cvar::Query<int32_t>("client_phase") == 2;
  look::Title(c.s, MenuText("MAINMENU_MP"), "SERVERS", 520);
  if (in_level) tab_ = 0;
  const bool switches = !in_level;
  if (switches) {
    constexpr float w = 236;
    for (int i = 0; i < 2; ++i) {
      const float x = kLeft + float(i) * (w + 6);
      const char* name = i ? "PLAYERS' MATCHES" : "PS RESTORED";
      if (form_.Button(i ? "tab1" : "tab0", x, 124, w, name) || false) tab_ = i;
      if (tab_ == i) c.s.Box(x, 124 + look::kPlate + 2, w, 3, c.orange);
    }
    if (form_.on() && !form_.typing() && (menukeys::Pressed(menukeys::Previous) || menukeys::Pressed(menukeys::Next))) tab_ = 1 - tab_, bridge.sound = kSoundTab;
  }
  const float top = switches ? 174.f : 130.f;
  if (tab_) DrawMatches(c, top);
  else DrawPsRestored(c, top);
}

void PcPages::DrawLivePanel(const Shown& c, float x, float top, float w, const net::LiveServer& s) {
  const float in = x + 14, iw = w - 28;
  c.Panel(x, top, w, kBottom - top, {});
  c.Fit(in, top + 10, iw, s.name, 21, c.white);
  float y = top + 42;
  constexpr float kPicture = 176;
  (void)c.Picture(Picture(s.map), in, y, kPicture, 116);
  const float rx = in + kPicture + 14, rw = iw - kPicture - 14;
  c.Fit(rx, y - 2, rw, Upper(s.map_name), 22, c.orange);
  c.Fit(rx, y + 26, rw, s.mode + (s.hardcore == 1 ? ", hardcore" : "") + (s.map.starts_with("NAM_") ? ", Vietnam" : ""), 17, c.white);
  std::string round = s.rounds > 1 ? "Round " + std::to_string(s.round) + " of " + std::to_string(s.rounds) : s.rounds == 1 ? "One round" : "";
  if (s.seconds >= 0) round += (round.empty() ? "" : ", ") + Clock(s.seconds) + " played";
  c.Fit(rx, y + 49, rw, round, 15, c.grey);
  const int free = std::max(0, s.most - s.players);
  const char* state = s.down ? "Down" : !s.open ? "Closed" : !s.players ? "Empty" : !free ? "Full" : s.players * 2 >= s.most ? "Busy" : "Filling";
  c.Fit(rx, y + 72, rw, std::string(state) + ", " + std::to_string(free) + " free", 15, s.open && free ? c.s.Color(150, 214, 120) : c.red);
  c.Fit(rx, y + 72, rw, std::to_string(s.players) + " of " + std::to_string(s.most), 17, c.white, 'r');
  look::Progress(c.s, rx, y + 98, rw, s.most ? float(s.players) / float(s.most) : 0);
  y += 130;

  // The teams beside each other; a squad game's four go two by two.
  int teams = std::max(2, int(s.tickets.size()));
  for (const net::Soldier& one : s.soldiers) teams = std::max(teams, std::min(one.team, 4));
  if (!s.soldiers.empty()) c.Fit(in, kBottom - 19, iw, "Score, kills, deaths. Click a player to add him to your friends.", 13, c.faint);
  const float tw = (iw - 14) * 0.5f, room = (kBottom - y - 22) / float((teams + 1) / 2);
  const bool counts = s.mode == "Rush" || s.mode == "Conquest" || s.mode == "Squad Rush";
  for (int team = 1; team <= teams; ++team) {
    const float tx = in + float((team - 1) % 2) * (tw + 14);
    float ty = y + float((team - 1) / 2) * room;
    const float end = ty + room;
    c.Fit(tx, ty, tw * 0.5f, "TEAM " + std::to_string(team), 14, team % 2 ? c.orange : c.s.Color(120, 170, 220));
    if (size_t(team) <= s.tickets.size()) c.Fit(tx, ty, tw, std::to_string(s.tickets[size_t(team - 1)]) + (counts ? " tickets" : s.mode == "Squad Deathmatch" ? " kills" : " points"), 14, c.white, 'r');
    c.s.Box(tx, ty + 19, tw, 1, c.s.Color(255, 255, 255, 60));
    ty += 23;
    int left = 0;
    for (const net::Soldier& one : s.soldiers) {
      if (one.team != team) continue;
      if (ty + 21 > end) {
        ++left;
        continue;
      }
      const bool over = form_.Over(tx, ty, tw, 21), mine = friends_.Has(one.name);
      if (over) c.s.Box(tx, ty, tw, 21, c.s.Color(236, 140, 22, 84));
      if (over && form_.click() && !mine && friends_.Add(one.name)) {
        friends_.Take(live_);
        friends_.Refresh(false);
        Note(one.name + " is on your friends' list.");
        GetUiBridge().sound = kSoundSelect;
      }
      (void)c.Picture(RankPicture(one.rank), tx + 1, ty, 20, 20);
      c.Fit(tx + 26, ty + 2, tw - 26 - 92, one.name, 15, mine ? c.s.Color(150, 214, 120) : c.white);
      c.Fit(tx + tw - 92, ty + 2, 42, std::to_string(one.score), 14, c.white, 'r');
      c.Fit(tx + tw - 48, ty + 2, 22, std::to_string(one.kills), 14, c.grey, 'r');
      c.Fit(tx + tw - 24, ty + 2, 22, std::to_string(one.deaths), 14, c.faint, 'r');
      ty += 21;
    }
    if (left) c.Fit(tx, ty, tw, "and " + std::to_string(left) + " more", 13, c.grey);
  }
  if (s.soldiers.empty()) c.Fit(in, y + 34, iw, s.players ? "" : "Nobody plays here yet.", 16, c.grey);
}

void PcPages::DrawPsRestored(const Shown& c, float top) {
  UiBridge& bridge = GetUiBridge();
  constexpr float w = 660, px = kLeft + w + 22;
  const double now = ImGui::GetTime();
  const bool up = bridge.browser_up.load();
  if (!up && now - browser_at_ > 6 && now - asked_ > 6) {
    // The plugin's own page has to be open: a server is joined through it.
    entry_ = "psr-browse";
    browser_at_ = asked_ = now;
  }
  // The plugin's servers, with what the site knows of them; before the plugin has its list, the site's.
  struct Row {
    std::string name, map, mode;
    int players = 0, most = 0;
    const net::LiveServer* live = nullptr;
  };
  std::vector<Row> all;
  for (const UiBridge::Server& s : PsServers()) {
    all.push_back({s.name, s.map, s.mode, s.players, s.most, live_.Find(s.name)});
  }
  for (const net::LiveServer& s : live_.servers) {
    if (std::ranges::none_of(all, [&](const Row& r) { return r.live == &s; })) all.push_back({s.name, {}, {}, 0, 0, &s});
  }
  for (Row& r : all) {
    if (r.live) r.name = r.live->name, r.map = r.live->map_name, r.mode = r.live->mode, r.players = r.live->players, r.most = r.live->most;
  }

  struct Column {
    const char* name;
    float x, w;
    char align;
  };
  constexpr Column columns[] = {{"SERVER", 14, 250, 'l'}, {"MAP", 270, 138, 'l'}, {"MODE", 414, 104, 'l'}, {"PLAYERS", 578, 68, 'r'}, {"PING", 528, 42, 'r'}};
  for (int i = 0; i < int(std::size(columns)); ++i) {
    const Column& column = columns[i];
    const bool over = i < 4 && form_.Over(kLeft + column.x - 6, top, column.w + 6, 22);
    c.Fit(kLeft + column.x, top, column.w, column.name, 14, sort_ == i ? c.orange : over ? c.note : c.grey, column.align);
    if (over && form_.click()) {
      sort_down_ = sort_ == i ? !sort_down_ : i == 3;
      sort_ = i;
      bridge.sound = kSoundChange;
    }
  }
  int players = 0;
  for (const Row& r : all) players += r.players;
  const size_t total = all.size();
  if (hide_empty_) std::erase_if(all, [](const Row& r) { return !r.players; });
  std::ranges::stable_sort(all, [&](const Row& a, const Row& b) {
    const Row &x = sort_down_ ? b : a, &y = sort_down_ ? a : b;
    if (sort_ == 3) return x.players < y.players;
    return (sort_ == 0 ? x.name : sort_ == 1 ? x.map : x.mode) < (sort_ == 0 ? y.name : sort_ == 1 ? y.map : y.mode);
  });
  // The same server stays chosen when the list changes.
  for (size_t i = 0; i < all.size(); ++i) {
    if (row_name_ == all[i].name) row_ = int(i);
  }
  const std::string ping = live_.ping < 0 ? "-" : std::to_string(live_.ping);
  const float rows = top + 24;
  const int chosen = form_.Table("servers", kLeft, rows, w, kBottom - rows, int(all.size()), row_, [&](int i, float x, float y, float, bool here, ImU32 ink) {
    const Row& r = all[size_t(i)];
    const bool full = r.most && r.players >= r.most;
    look::Words(c.s, x + 14, y, 250, look::kPlate, r.name, ink, 'l', 17);
    look::Words(c.s, x + 270, y, 138, look::kPlate, r.map, ink, 'l', 17);
    look::Words(c.s, x + 414, y, 104, look::kPlate, r.mode, ink, 'l', 17);
    look::Words(c.s, x + 528, y, 42, look::kPlate, ping, here ? ink : c.grey, 'r', 16);
    look::Words(c.s, x + 578, y, 68, look::kPlate, std::to_string(r.players) + " / " + std::to_string(r.most),
                here ? ink : full ? c.red : r.players ? c.s.Color(150, 214, 120) : c.grey, 'r', 17);
  });
  const int state = bridge.server_state.load();
  if (all.empty()) {
    const char* text = total             ? "Every server is empty now."
                       : feed_.busy()    ? "Asking for the servers ..."
                       : !up             ? "Opening PS Restored's list ..."
                       : state == -1     ? "Signing in to PS Restored ..."
                       : state == 0      ? "Asking for the servers ..."
                       : state == 2      ? "PS Restored does not answer now. Try again with R."
                                         : "No servers are online now.";
    c.s.WriteWrapped(kLeft + 14, rows + 14, w - 28, text, 19, c.white);
    if (state != 2 && !total) look::Progress(c.s, kLeft + 14, rows + 52, 300, -1);
  } else {
    const Row& r = all[size_t(row_)];
    row_name_ = r.name;
    if (r.live) DrawLivePanel(c, px, top, kRight - px, *r.live);
    else DrawServerPanel(c, top, r.name, r.map, Picture(LevelOf(r.map, r.mode)), r.mode, r.players, r.most, {});
  }
  const int key = form_.Keys({{menukeys::Confirm, "JOIN", !all.empty()},
                              {menukeys::Primary, "REFRESH"},
                              {menukeys::Filter, hide_empty_ ? "SHOW EMPTY ONES" : "HIDE EMPTY ONES"},
                              {menukeys::Back, "BACK"}});
  c.Fit(px, 130, kRight - px, std::to_string(total) + " SERVERS   " + std::to_string(players) + " PLAYERS", 17, c.grey, 'r');
  if (key == 1) bridge.browse_refresh = true, feed_.Refresh(0);
  if (key == 2) hide_empty_ = !hide_empty_;
  if (key == 3) Back();
  if ((chosen >= 0 || key == 0) && !all.empty() && join_server_.empty()) JoinPsRestored(all[size_t(chosen >= 0 ? chosen : row_)].name);
}

void PcPages::AskMatches() {
  if (!added_read_) {
    added_read_ = true;
    std::ifstream in(install::GetLayout().root / "servers.txt");
    for (std::string line; std::getline(in, line) && added_.size() < 50;) {
      while (!line.empty() && static_cast<unsigned char>(line.back()) <= 32) line.pop_back();
      if (!line.empty() && line.size() < 80) added_.push_back(std::move(line));
    }
  }
  if (matches_.busy()) return;
  asked_ = ImGui::GetTime();
  master_asked_ = plan_.master;
  matches_.Refresh(added_);
}

void PcPages::SaveAdded() {
  std::ofstream out(install::GetLayout().root / "servers.txt", std::ios::trunc);
  for (const std::string& server : added_) out << server << '\n';
}

namespace {
const char* LinkText(net::Link link) {
  return link == net::Link::kGood     ? "CONNECTED"
         : link == net::Link::kSilent ? "NO ANSWER"
         : link == net::Link::kOther  ? "DOES NOT LIST THIS GAME"
         : link == net::Link::kAsking ? "CONNECTING ..."
                                      : "NOT USED";
}
bool MasterChar(char ch) { return ch > 32 && ch < 127 && ch != '"' && ch != '|'; }
}  // namespace

// The one that lists and is asked from now on.
void PcPages::UseMaster(const std::string& master) {
  plan_.master = master;
  host::Save(host::PlanFile(), plan_);  // MasterUrl goes by it
  asked_ = -100;
}

void PcPages::MasterField(const Shown& c, float x, float y, float w) {
  constexpr float kEdit = 74;
  const int n = int(masters_.size());
  int at = n;  // none
  for (int i = 0; i < n; ++i) {
    if (Same(masters_[size_t(i)], plan_.master)) at = i;
  }
  c.Fit(x, y, w * 0.5f, "MASTER SERVER", 14, c.grey);
  if (const int by = form_.Value("master", x, y + 24, w - kEdit - 6, "", at == n ? "None" : masters_[size_t(at)], n > 0, n > 0)) {
    at = (at + by + n + 1) % (n + 1);
    UseMaster(at == n ? std::string(host::kNoMaster) : masters_[size_t(at)]);
  }
  if (form_.Button("masters", x + w - kEdit, y + 23, kEdit, "Edit", false, 'c', 34)) {
    if (page_ == Page::kHost) host::Save(host::PlanFile(), plan_);
    masters_from_ = page_;
    Open(Page::kMasters);
    return;
  }
  const bool changed = plan_.master != master_asked_;
  if (changed || ImGui::GetTime() - asked_ > 20) AskMatches();
  const net::Link link = at == n ? net::Link::kNone : changed ? net::Link::kAsking : matches_.link();
  c.Fit(x + w * 0.4f, y, w * 0.6f, LinkText(link), 14,
        link == net::Link::kGood ? c.s.Color(130, 210, 100) : link == net::Link::kSilent || link == net::Link::kOther ? c.red : c.grey, 'r');
}

void PcPages::DrawMasters(const Shown& c) {
  look::Title(c.s, MenuText("MAINMENU_MP"), "MASTER SERVERS", 620);
  constexpr float w = 660, sx = kLeft + w + 24, sw = kRight - sx, half = (sw - 8) * 0.5f;
  if (ImGui::GetTime() - masters_at_ > 15 && !master_check_.busy()) {
    masters_at_ = ImGui::GetTime();
    master_check_.Ask(masters_);
  }
  c.Fit(kLeft + 46, 126, 380, "ADDRESS", 14, c.grey);
  c.Fit(kLeft + w - 250, 126, 226, "STATUS", 14, c.grey, 'r');
  const int chosen = form_.Table("masters", kLeft, 150, w, kBottom - 150, int(masters_.size()), master_row_, [&](int i, float x, float y, float rw, bool here, ImU32 ink) {
    const std::string& master = masters_[size_t(i)];
    const net::Link link = master_check_.Of(master);
    look::Tick(c.s, x + 12, y + 7, Same(master, plan_.master), here);
    look::Words(c.s, x + 46, y, rw - 310, look::kPlate, master, ink);
    look::Words(c.s, x + rw - 256, y, 240, look::kPlate, LinkText(link),
                here ? ink : link == net::Link::kGood ? c.s.Color(130, 210, 100) : link == net::Link::kSilent || link == net::Link::kOther ? c.red : c.grey, 'r', 15);
  });
  if (masters_.empty()) c.s.WriteWrapped(kLeft + 14, 166, w - 28, "No master server is kept. Add one at the right: its IP address or domain name, with :port behind it.", 19, c.white);
  const std::string* row = masters_.empty() ? nullptr : &masters_[size_t(master_row_)];

  bool done = false;
  form_.Text("address", sx, 124, sw, master_old_.empty() ? "Add a master server (IP or domain, :port)" : "Change " + master_old_, master_text_, 120,
             host::kUsualMaster, MasterChar, false, &done);
  const bool save = form_.Button("save", sx, 190, master_old_.empty() ? sw : half, master_old_.empty() ? "Add" : "Save", master_text_.empty(), 'c', 38);
  if (!master_old_.empty() && form_.Button("leave", sx + half + 8, 190, half, "Leave it", false, 'c', 38)) {
    master_old_.clear();
    master_text_.clear();
    form_.Choose("masters");
  }
  if ((save || done) && !master_text_.empty()) {
    const auto taken = std::ranges::find_if(masters_, [&](const std::string& m) { return Same(m, master_text_); });
    if (host::MasterAddress(master_text_).empty()) {
      Note("Type an address like 1.2.3.4:27787 or list.example.com.", true);
    } else if (taken != masters_.end() && !Same(*taken, master_old_)) {
      Note(master_text_ + " is on the list already.", true);
    } else {
      const auto old = std::ranges::find(masters_, master_old_);
      if (old != masters_.end()) {
        const bool used = Same(*old, plan_.master);
        *old = master_text_;
        if (used) UseMaster(master_text_);
      } else if (masters_.size() < 30) {
        masters_.push_back(master_text_);
        master_row_ = int(masters_.size()) - 1;
        if (plan_.master == host::kNoMaster) UseMaster(master_text_);
      }
      host::SaveMasters(masters_);
      Note(master_text_ + " is saved.");
      master_old_.clear();
      master_text_.clear();
      masters_at_ = -100;
      form_.Choose("masters");
    }
    return;
  }

  c.Fit(sx, 252, sw, "THE CHOSEN ONE", 14, c.grey);
  const bool used = row && Same(*row, plan_.master);
  const bool use = form_.Button("use", sx, 274, sw, used ? "This one is used" : "Use this one", !row || used, 'c', 38);
  bool edit = form_.Button("edit", sx, 318, half, "Edit", !row, 'c', 38);
  bool remove = form_.Button("delete", sx + half + 8, 318, half, "Delete", !row, 'c', 38);
  if (form_.Button("none", sx, 362, sw, plan_.master == host::kNoMaster ? "No master server is used" : "Use none", plan_.master == host::kNoMaster, 'c', 38)) {
    UseMaster(host::kNoMaster);
  }
  c.s.WriteWrapped(sx, 420, sw, "A master server lists the matches that players host. The one with the tick lists yours and fills Players' matches. PS Restored's own servers are not part of it.", 16, c.grey);

  const int key = form_.Keys({{menukeys::Confirm, "USE", row != nullptr},
                              {menukeys::Next, "EDIT", row != nullptr},
                              {menukeys::Delete, "DELETE", row != nullptr},
                              {menukeys::Primary, master_check_.busy() ? "ASKING ..." : "REFRESH"},
                              {menukeys::Back, "BACK"}});
  edit = edit || key == 1;
  remove = remove || key == 2;
  if (key == 3) masters_at_ = -100;
  if (key == 4) {
    Back();
    return;
  }
  if (!row) return;
  if ((use || chosen >= 0) && !used) {
    UseMaster(*row);
    Note(*row + " is used now.");
  } else if (edit) {
    master_old_ = master_text_ = *row;
    form_.Choose("address");
  } else if (remove) {
    const std::string gone = *row;
    Question("Delete this master server?", gone + " is taken off your list.", {"Delete", "Keep it"}, [this, gone](int button) {
      if (button) return;
      std::erase(masters_, gone);
      host::SaveMasters(masters_);
      master_old_.clear();
      master_text_.clear();
      if (Same(gone, plan_.master)) UseMaster(masters_.empty() ? std::string(host::kNoMaster) : masters_.front());
    });
  }
}

// PS Restored's own servers are on the tab before this one. Here: what it does not list.
void PcPages::DrawMatches(const Shown& c, float top) {
  constexpr float w = 782;
  constexpr struct {
    const char* name;
    float x, w;
    char align;
  } columns[] = {{"SERVER", 14, 180, 'l'}, {"MAP", 204, 160, 'l'}, {"MODE", 372, 104, 'l'}, {"WHERE", 486, 112, 'l'}, {"PING", 600, 44, 'r'}, {"PLAYERS (BOTS)", 654, 114, 'r'}};
  for (const auto& column : columns) c.Fit(kLeft + column.x, top, column.w, column.name, 14, c.grey, column.align);
  const std::vector<net::Match> list = matches_.Get();
  const auto mode_of = [&](const net::Match& m) {
    for (const PrivateLevel& level : online_.private_levels()) {
      if (level.id == m.map) return Parts(level.label).first;
    }
    return m.mode;
  };
  const float rows = top + 24;
  const int chosen = form_.Table("matches", kLeft, rows, w, kBottom - rows - 72, int(list.size()), match_row_,
                                 [&](int i, float x, float y, float, bool here, ImU32 ink) {
    const net::Match& m = list[size_t(i)];
    look::Words(c.s, x + 14, y, 180, look::kPlate, m.name.empty() ? m.address : m.name, ink);
    look::Words(c.s, x + 204, y, 160, look::kPlate, MapName(m.map), ink);
    look::Words(c.s, x + 372, y, 104, look::kPlate, mode_of(m), ink);
    look::Words(c.s, x + 486, y, 112, look::kPlate, m.lan && m.online ? "LAN + ONLINE" : m.online ? "ONLINE" : m.lan ? "LAN" : "-",
                here ? ink : m.online ? c.s.Color(130, 210, 100) : m.lan ? c.s.Color(120, 170, 220) : c.grey, 'l', 15);
    look::Words(c.s, x + 600, y, 44, look::kPlate, m.ping < 0 ? "-" : std::to_string(m.ping), ink, 'r');
    look::Words(c.s, x + 654, y, 114, look::kPlate, m.Population(), ink, 'r', 17);
  });
  if (list.empty()) {
    c.s.WriteWrapped(kLeft + 14, rows + 14, w - 28,
                     matches_.busy() ? "Looking for matches ..."
                                     : "No player hosts a match now. Host one yourself, or add a server by its IP address or domain name below.",
                     19, c.white);
    if (matches_.busy()) look::Progress(c.s, kLeft + 14, rows + 72, 300, -1);
  } else {
    const net::Match& m = list[size_t(match_row_)];
    std::vector<std::string> lines = {m.lan && m.online ? "In your network, and online for everybody" : m.lan ? "Only in your network (LAN)"
                                      : m.listed ? "Online, on the master server's list" : m.online ? "Online, added by you" : "Added by you",
                                      m.address.empty() ? "This name leads to no address." : m.address + ":" + std::to_string(m.port)};
    if (m.ping < 0 && !m.address.empty()) lines.push_back("It did not answer: it is off, or its owner's router lets nobody in (UDP " + std::to_string(m.port) + " and 19432).");
    if (m.rate) lines.push_back(std::to_string(m.rate) + " updates a second");
    for (const host::Sky& sky : host::Skies()) {
      if (m.sky == sky.id) lines.push_back(std::string("Time of day: ") + sky.name);
    }
    for (const host::WeaponSet& ws : host::WeaponSets()) {
      if (m.weapons == ws.id) lines.push_back(std::string("Weapons: ") + ws.name);
    }
    if (m.bots >= 0) lines.insert(lines.begin(), std::to_string(m.bots) + (m.bots == 1 ? " bot" : " bots") +
                                (m.bots ? " (players take priority)" : ""));
    DrawServerPanel(c, top, m.name.empty() ? m.address : m.name, MapName(m.map), Picture(m.map), mode_of(m), m.players, m.most, lines);
  }
  constexpr float kOwn = 330, kAdd = 70;
  bool done = false;
  form_.Text("new_server", kLeft, kBottom - 58, kOwn, "Add a server (IP or domain, :port)", new_server_, 70, "1.2.3.4 or play.example.com",
             [](char ch) { return Digit(ch) || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '.' || ch == '-' || ch == ':'; }, false, &done);
  if (form_.Button("add_server", kLeft + kOwn + 6, kBottom - 35, kAdd, "Add", new_server_.empty(), 'c', 34) || (done && !new_server_.empty())) {
    const size_t colon = new_server_.find(':');
    const int port = colon == std::string::npos ? 19567 : std::atoi(new_server_.c_str() + colon + 1);
    if (colon == 0 || new_server_.find('.') == std::string::npos || port < 1 || port > 65535) {
      Note("Type an address like 1.2.3.4 or play.example.com, with :port behind it when it is not 19567.", true);
    } else {
      if (std::ranges::none_of(added_, [&](const std::string& a) { return Same(a, new_server_); }) && added_.size() < 50) {
        added_.push_back(new_server_);
        SaveAdded();
      }
      Note(new_server_ + " is on your list.");
      new_server_.clear();
      asked_ = -100;
    }
  }
  MasterField(c, kLeft + kOwn + kAdd + 24, kBottom - 58, w - kOwn - kAdd - 24);
  if (page_ != Page::kServers) return;
  const int key = form_.Keys({{menukeys::Confirm, "JOIN", !list.empty()},
                              {menukeys::Primary, "REFRESH"},
                              {menukeys::Host, "HOST GAME"},
                              {menukeys::Back, "BACK"},
                              {menukeys::Delete, "REMOVE", !list.empty() && !list[size_t(match_row_)].added.empty()}});
  if (key == 1) AskMatches();
  if (key == 4) {
    std::erase(added_, list[size_t(match_row_)].added);
    SaveAdded();
    AskMatches();
  }
  if (key == 3) Back();
  if ((chosen >= 0 || key == 0) && !list.empty() && join_address_.empty()) {
    const net::Match& m = list[size_t(chosen >= 0 ? chosen : match_row_)];
    if (m.address.empty()) Note("The name " + m.added + " leads to no address.", true);
    else if (CheckCapacity(host::kMaxSlots))
      JoinMatch(m.address, m.port, m.map, m.sky, m.name.empty() ? m.address : m.name, m.rate, m.weapons, m.weapon_contents, m.hardcore, m.friendly_fire);
  }
  if (key == 2) {
    if (GetUiBridge().browser_up.load()) GetUiBridge().browse_back = true;
    Open(Page::kHost);
  }
}

// ---- Hosting

void PcPages::StartHosting(host::Where access, bool dedicated) {
  if (preparing_match_.valid() || plan_.maps.empty()) return;
  host::Plan& p = plan_;
  if (!armory::Available(p.weapons)) {
    Note("These weapons come with a map pack that is not installed, or was made before it had them. Install it again on "
         "the page Game files, or choose other weapons.", true);
    return;
  }
  if (p.where != access) {
    p.where = access;
    if (!host::Save(host::PlanFile(), p)) {
      Note("Could not save the host settings.", true);
      return;
    }
  }
  armory::Limit({});  // a match that was joined before could have had fewer DLCs
  host::Plan now = p;
  now.dedicated = dedicated;  // A one-off server need not change the saved host type.
  now.players = host::PlayersOf(p);
  now.start = std::min(now.start, now.players);
  if (now.dedicated) {
    std::string error;
    if (host::StartServer(now, error)) {
      p.unlocks = host::Rule::kOff;
      Note(host::LargeMatches() ? "Your server starts. It is ready in a moment."
                                : "Server starting. Stay in PS Restored mode or restart to join your server.");
    } else Note(error, true);
  } else {
    try {
      preparing_match_ = std::async(std::launch::async, armory::Prepare, now.weapons, now.maps.front());
      pending_match_ = std::move(now);
      note_.clear();
    } catch (const std::exception& e) {
      REXLOG_ERROR("[Armory] cannot start match preparation: {}", e.what());
      Note("Could not start preparing the match.", true);
    }
  }
}

void PcPages::DrawHost(const Shown& c) {
  host::Plan& p = plan_;
  look::Title(c.s, MenuText(host::Onslaught(p) ? "MAINMENU_COOP" : "MAINMENU_MP"), "HOST GAME", 520);
  if (preparing_match_.valid()) {
    c.s.Box(kLeft, 124, 520, 116, c.s.Color(0, 0, 0, 130));
    c.Fit(kLeft + 18, 140, 484, pending_match_ ? "PREPARING WEAPONS" : "FINISHING WEAPON CACHE", 20, c.orange);
    if (pending_match_) c.Fit(kLeft + 18, 172, 484, RotationName(pending_match_->maps.front()), 17, c.white);
    look::Progress(c.s, kLeft + 18, 214, 484, -1);
    if (form_.Keys({{menukeys::Back, pending_match_ ? "CANCEL MATCH" : "BACK"}}) == 0) Back();
    return;
  }
  constexpr float x = kLeft, w = 520, kRow = 38, kPlate = 35, kText = 16;
  const host::ServerState& server = host::Server();
  constexpr const char* tabs[] = {"Quick setup", "Rules", "Network", "Progression", "Player history"};
  constexpr float tab_width = (kFull - 24) / 5;
  for (int i = 0; i < 5; ++i) {
    const float tx = x + i * (tab_width + 6);
    if (form_.Button("hosttab" + std::to_string(i), tx, 122, tab_width, tabs[i], false, 'c', 36)) {
      host_tab_ = HostTab(i);
      if (host_tab_ == HostTab::kHistory) {
        history_dedicated_ = p.dedicated;
        history_search_.clear();
        RefreshHistory();
      }
    }
  }
  c.s.Box(x + int(host_tab_) * (tab_width + 6), 159, tab_width, 3, c.orange);
  if (host_tab_ == HostTab::kHistory) {
    DrawHistory(c);
    return;
  }
  float y = 180;
  const auto heading = [&](const char* label) {
    c.Fit(x, y + 4, w, label, 15, c.orange);
    y += 28;
  };
  const auto value = [&](const char* id, const char* name, const std::string& text) {
    const int by = form_.Value(id, x, y, w, name, text, true, true, kPlate, kText);
    y += kRow;
    return by;
  };
  if (host_tab_ == HostTab::kQuick) {
    form_.Text("name", x, y, w, "Server name", p.name, 40, "BC2 Server");
    y += 70;
    if (value("where_runs", "Host type", p.dedicated ? "Dedicated" : "In game")) {
      p.dedicated = !p.dedicated;
    }
    if (value("where", "Access", p.where == host::Where::kThisPc ? "Local only" : "Allow others")) {
      p.where = p.where == host::Where::kThisPc ? host::Where::kLan : host::Where::kThisPc;
    }
    if (host::Onslaught(p)) {
      if (const int by = value("players", "Player limit", std::to_string(host::PlayersOf(p)) + " (Onslaught)")) p.players = StepOf({1, 2, 3, 4}, host::PlayersOf(p), by);
    } else if (host::SquadMatch(p)) {
      if (const int by = value("players", "Player limit", std::to_string(host::PlayersOf(p)) + " (squad modes)"))
        p.players = StepOf({2, 4, 8, 12, 16}, host::PlayersOf(p), by);
    } else if (const int by = value("players", p.bots ? "Slots incl. bots" : "Player limit",
                                    std::to_string(p.players))) {
      p.players = StepOf({2, 4, 8, 12, 16, 20, 24, 32, 40, 48, 56, 64}, p.players, by);
    }
    heading(host::Onslaught(p) ? "CO-OP" : "MATCH");
    if (!host::Onslaught(p)) {
      if (const int by = value("bots", "Bot fill per team", p.bots == host::kMaxFill ? "Fill all slots" : p.bots ? std::to_string(p.bots) : "No bots"))
        p.bots = StepOf({0, 2, 4, 6, 8, 10, 12, 16, 20, 24, 28, 32}, p.bots, by);
      constexpr const char* kSkills[] = {"Easy", "Normal", "Hard", "Expert"};
      if (const int by = value("bot_skill", "Bot skill", kSkills[std::clamp(p.bot_skill, 0, 3)])) p.bot_skill = (p.bot_skill + by + 4) % 4;
    }
    if (host::Onslaught(p)) {
      constexpr const char* kDifficulties[] = {"Casual", "Normal", "Hard", "Hardcore"};
      if (const int by = value("difficulty", "Difficulty", kDifficulties[std::clamp(p.difficulty, 0, 3)])) p.difficulty = (p.difficulty + by + 4) % 4;
      if (const int by = value("enemy_health", "Enemies' health", std::to_string(p.enemy_health) + "%")) {
        p.enemy_health = StepOf({25, 50, 75, 100, 125, 150, 200, 300, 500}, p.enemy_health, by);
      }
    }
    const auto deathmatches = std::ranges::count_if(p.maps, [](const auto& id) { return id.ends_with("SDM"); });
    const char* limit = !deathmatches ? "Tickets" : deathmatches == int(p.maps.size()) ? "Kills" : "Tickets / kills";
    if (const int by = value("tickets", limit, std::to_string(p.tickets) + "%")) {
      p.tickets = StepOf({25, 50, 75, 100, 125, 150, 200, 300, 400, 500, 1000}, p.tickets, by);
    }
    if (value("infantry_quick", "Infantry only", p.infantry_only ? "On" : "Off")) p.infantry_only = !p.infantry_only;
    if (const int by = value("weapons", "Weapons", [&] {
          for (const host::WeaponSet& ws : host::WeaponSets()) {
            if (p.weapons == ws.id) return ws.name;
          }
          return "";
        }())) {
      const auto& sets = host::WeaponSets();
      const int n = int(sets.size());
      int at = 0;
      for (int i = 0; i < n; ++i) {
        if (p.weapons == sets[size_t(i)].id) at = i;
      }
      // Only what is installed; the first one, the map's own, always is.
      do at = (at + (by < 0 ? n - 1 : 1)) % n;
      while (!armory::Available(sets[size_t(at)].id));
      p.weapons = sets[size_t(at)].id;
    }
    const std::string gear = p.unlocks == host::Rule::kOn ? "All gear this session" : "Earned gear";
    if (form_.Button("gear_summary", x, y + 12, w, gear + "   /   " + (p.xp ? std::to_string(p.xp) + "% XP" : "XP paused") + "   /   Edit", false, 'c', 38)) {
      host_tab_ = HostTab::kProgress;
      form_.Choose("unlocks");
    }
  } else if (host_tab_ == HostTab::kRules) {
    heading("GAMEPLAY");
    if (const int by = value("first", "Round starts with", p.start == 1 ? "1 player" : std::to_string(p.start) + " players")) p.start = std::clamp(p.start + by, 1, host::PlayersOf(p));
    if (const int by = value("sky", "Time of day", [&] {
          for (const host::Sky& sky : host::Skies()) {
            if (p.sky == sky.id) return sky.name;
          }
          return "";
        }())) {
      const auto& skies = host::Skies();
      const int n = int(skies.size());
      int at = 0;
      for (int i = 0; i < n; ++i) {
        if (p.sky == skies[size_t(i)].id) at = i;
      }
      p.sky = skies[size_t((at + by + n) % n)].id;
    }
    const auto rule = [&](const char* id, const char* name, host::Rule& r) {
      constexpr const char* kRules[] = {"Game's own", "On", "Off"};
      if (const int by = value(id, name, kRules[int(r)])) r = static_cast<host::Rule>((int(r) + by + 3) % 3);
    };
    if (value("hardcore", "Hardcore", p.hardcore ? "On" : "Off")) p.hardcore = !p.hardcore;
    rule("friendly_fire", "Friendly fire", p.friendly_fire);
    rule("destruction", "Destruction", p.destruction);
    rule("spotting", "Spotting while aiming", p.spotting);
    if (value("infantry_rule", "Infantry only", p.infantry_only ? "On" : "Off")) p.infantry_only = !p.infantry_only;
    if (const int by = value("kicks", "Kick after team kills", p.kicks ? std::to_string(p.kicks) : "Game's own")) p.kicks = StepOf({0, 2, 3, 5, 10, 20}, p.kicks, by);
    c.s.WriteWrapped(x, y + 12, w,
                     p.friendly_fire == host::Rule::kGame
                         ? "Friendly fire follows each map's setting for normal or Hardcore play."
                         : p.friendly_fire == host::Rule::kOn
                               ? "Teammates take full friendly fire damage on every map."
                               : "Friendly fire is disabled on every map, including in Hardcore.",
                     16, c.grey);
  } else if (host_tab_ == HostTab::kNetwork) {
    heading("NETWORK");
    if (const int by = value("rate", "Updates a second", p.rate > 30 ? "60 (experimental)" : p.rate ? std::to_string(p.rate) : "Game's own")) p.rate = StepOf({0, 10, 15, 20, 30, 60}, p.rate, by);
    if (form_.Text("port", x, y + 6, w, "UDP port", port_text_, 5, "19567", Digit)) {
      if (const int port = std::atoi(port_text_.c_str()); port >= 1024 && port < 65536) p.port = port;
    }
    MasterField(c, x, y + 88, w);
    if (page_ != Page::kHost) return;
  } else {
    heading("NEXT HOSTED SESSION");
    if (value("unlocks", "Gear access", p.unlocks == host::Rule::kOn ? "All this session" : "Earn by rank"))
      p.unlocks = p.unlocks == host::Rule::kOn ? host::Rule::kOff : host::Rule::kOn;
    if (const int by = value("xp", "XP rate", p.xp ? std::to_string(p.xp) + "%" : "Paused"))
      p.xp = StepOf({0, 10, 25, 50, 75, 100, 125, 150, 200, 300, 500, 1000}, p.xp, by);
    c.Panel(x, 302, w, 150, p.unlocks == host::Rule::kOn ? "Temporary access" : "Ranked unlocks");
    c.s.WriteWrapped(x + 16, 346, w - 32, p.unlocks == host::Rule::kOn ?
        "Everyone can use all gear in the selected weapon set until the host stops. Saved ranks stay intact." :
        "Players unlock gear in the selected weapon set as they earn ranks on this host.", 16, c.white);
    c.s.WriteWrapped(x + 16, 405, w - 32, p.xp ? "XP is saved at the selected rate, even with all gear enabled." :
        "No XP is earned while paused. This setting carries over.", 15, c.note);
    const bool dedicated = p.dedicated;
    const std::string target = dedicated ? "dedicated server" : "in-game host";
    c.Fit(x, 475, w, "SAVED RANKS   /   " + Upper(target), 15, c.orange);
    c.s.WriteWrapped(x, 503, w, "Use Player history to manage one player at a time. Each host has its own records.", 16, c.grey);
    const bool busy = dedicated ? server.running : GetUiBridge().hosting.on.load();
    if (form_.Button("reset_all", x, 570, w, busy ? "Stop host to reset ranks" : "Reset all player ranks", busy, 'c', 38, true)) {
      Question("Reset all player ranks?", "This clears every saved player record on the " + target +
               ". A backup is saved first. To change one player, cancel and open Player history.",
               {"Reset everyone", "Cancel"}, [this, dedicated](int answer) {
        if (answer != 0) return;
        std::string message;
        const bool reset = host::ResetProgression(dedicated, message);
        if (reset) plan_.unlocks = host::Rule::kOff;
        Note(message, !reset);
      });
    }
  }
  p.start = std::min(p.start, host::PlayersOf(p));

  // Each map has one row for the variant that matches all three filters.
  constexpr float mx = 616, mw = kRight - mx;
  const float half = (mw - 8) * 0.5f;
  const auto& levels = online_.private_levels();
  const bool running = server.running;
  const float maps_end = running ? 388.f : 524.f;
  // Each installed mode and layout is independently queueable. Never substitute another
  // size or edit the rotation merely because the user browsed a different filter.
  const auto filter = [&](const char* id, const char* caption, float left, float width,
                          const auto& choices, int& index) {
    c.Fit(left + 2, 177, width - 4, caption, 14, c.orange);
    if (const int by = form_.Value(id, left, 198, width, "", std::string(choices[index]), true, true, 34, 15)) {
      const int count = int(std::size(choices));
      index = (index + count + by) % count;
      map_row_ = 0;
      form_.ResetScroll("maps");
    }
  };
  filter("mode", "GAME MODE", mx, 232, kModes, map_kind_);
  filter("source", "SOURCE GAME", mx + 240, 210, kGames, map_game_);
  filter("layout", "MAP LAYOUT", mx + 458, mw - 458, kSizes, map_size_);

  struct Choice {
    const PrivateLevel* level;
    RotationMap info;
    std::string size;
    int rotation;
  };
  std::vector<Choice> rows;
  for (const PrivateLevel& level : levels) {
    auto info = RotationEntry(level);
    if (map_kind_ && info.mode != kModes[map_kind_]) continue;
    if (map_game_ && info.game != kSources[map_game_]) continue;
    const auto size = LayoutOf(level.id, info.mode);
    if (map_size_ && (size.empty() ? "Default" : size) != kSizes[map_size_]) continue;
    const auto it = std::ranges::find(p.maps, level.id);
    rows.push_back({&level, std::move(info), size, it == p.maps.end() ? -1 : int(it - p.maps.begin())});
  }
  const int chosen = form_.Table("maps", mx, 240, mw - 10, maps_end - 240, int(rows.size()), map_row_,
    [&](int i, float rx, float ry, float rw, bool here, ImU32 ink) {
      const auto& row = rows[i];
      const bool in = row.rotation >= 0;
      look::Tick(c.s, rx + 8, ry + 7, in, here);
      if (row.rotation >= 0)
        look::Words(c.s, rx + 29, ry, 27, look::kPlate, std::to_string(row.rotation + 1), here ? ink : c.orange, 'c', 14);
      c.s.Box(rx + 62, ry + 5, 48, look::kPlate - 10, here ? c.dark : c.s.Color(0, 0, 0, 135));
      look::Words(c.s, rx + 63, ry, 46, look::kPlate, row.info.game, c.white, 'c', 14);
      look::Words(c.s, rx + 120, ry, rw - 328, look::kPlate, row.info.name, ink, 'l', 17);
      look::Words(c.s, rx + rw - 202, ry, 156, look::kPlate, row.info.mode, here ? ink : c.grey, 'r', 15);
      look::Words(c.s, rx + rw - 40, ry, 34, look::kPlate, row.size.empty() ? "-" : row.size, here ? ink : c.orange, 'c', 15);
    }, true);
  if (chosen >= 0) {
    const auto& row = rows[size_t(chosen)];
    const auto& id = row.level->id;
    if (row.rotation >= 0) {
      p.maps.erase(p.maps.begin() + row.rotation);
    } else {
      if (!p.maps.empty() && host::Onslaught(p) != id.starts_with("ONS_")) p.maps.clear();
      if (p.maps.size() < 32) p.maps.push_back(id);
      else Note("The rotation already has 32 maps.", true);
    }
  }
  y = maps_end + 8;
  if (rows.empty()) {
    c.s.WriteWrapped(mx, 254, mw, levels.empty() ? "Install Multiplayer Update 3 in Game files to add maps."
        : "No installed maps match. Try All sizes or another game mode.", 17, c.white);
  }
  std::string turn = p.maps.empty() ? "Choose at least one map." : p.maps.size() == 1 ? "Repeat   /   " : std::to_string(p.maps.size()) + " maps   /   ";
  for (size_t i = 0; i < p.maps.size(); ++i) {
    const auto next = turn + (i ? ", " : "") + RotationName(p.maps[i]);
    const std::string rest = i + 1 < p.maps.size() ? "   +" + std::to_string(p.maps.size() - i - 1) + " more" : "";
    if (i && c.s.Width(next + rest, 14) > mw) {
      turn += "   +" + std::to_string(p.maps.size() - i) + " more";
      break;
    }
    turn = next;
  }
  c.Fit(mx, y, mw, turn, 16, p.maps.empty() ? c.note : c.grey);
  y += 30;
  if (running) {
    c.s.Box(mx, y, mw, 102, c.s.Color(0, 0, 0, 130));
    c.s.Box(mx, y, 4, 102, c.orange);
    c.Fit(mx + 18, y + 8, mw - 36, Upper(server.plan.name) + (server.state == "playing" ? "  IS RUNNING" : server.seconds > 90 ? "  DOES NOT GET READY: STOP IT" : "  IS STARTING"), 20,
          server.state != "playing" && server.seconds > 90 ? c.red : c.orange);
    const bool limited = server.engine_slots > 0 && server.engine_slots < server.plan.players;
    const auto roster = server.engine_slots > 0 && server.bots > 0
        ? std::to_string(server.roster_people) + " human + " + std::to_string(server.roster_bots) + " bots"
        : std::to_string(server.players) + " players";
    c.Fit(mx + 18, y + 36, mw - 36, (server.map.empty() ? "-" : RotationName(server.map)) + "     " + roster +
          " / " + std::to_string(server.plan.players) + (limited ? " (engine limit " + std::to_string(server.engine_slots) + ")" : "") +
          "     Port " + std::to_string(server.plan.port), 17, limited ? c.note : c.white);
    const bool wanted = server.plan.where == host::Where::kInternet, there = server.listing.starts_with("listed");
    c.Fit(mx + 18, y + 60, mw - 36, !wanted ? "Not on a master server's list" : there ? server.listing == "listed" ? "Online: on the master server's list" : "LAN only: the master server has your network's address" :
          server.listing.empty() ? "Asking the master server ..." : "Not listed: " + server.listing, 16, there ? c.s.Color(130, 210, 100) : wanted && !server.listing.empty() ? c.red : c.grey);
    if (server.state != "playing") look::Progress(c.s, mx + 18, y + 90, mw - 36, -1);
    y += 110;
  }
  const bool ready = online_.PrivateReady();
  const bool port_good = std::atoi(port_text_.c_str()) == p.port;
  const bool configured = !p.maps.empty() && port_good && !levels.empty();
  if (running) {
    if (form_.Button("join_own", mx, y, half, "Join your server", !ready || server.state != "playing", 'c', 40)) {
      if (CheckCapacity(host::kMaxSlots))
        JoinMatch("127.0.0.1", server.plan.port, server.map, server.plan.sky, server.plan.name, server.plan.rate, server.plan.weapons, {},
                  int(server.plan.hardcore), server.plan.friendly_fire == host::Rule::kGame ? -1 : int(server.plan.friendly_fire == host::Rule::kOn));
    }
    if (form_.Button("stop", mx + half + 8, y, half, "Stop your server", false, 'c', 40)) {
      host::StopServer();
      Note("Your server stops.");
    }
    y += 48;
  }
  // The dedicated process starts with its own Remastered layout even when this client uses PS Restored's.
  const bool needs_restart = !p.dedicated && !host::LargeMatches();
  const bool offer_server = needs_restart && !running && p.where != host::Where::kThisPc;
  const char* start_label = p.dedicated ? (running ? "The server is running" : "Start the server")
                                       : needs_restart ? "Restart for in-game play" : "Start the match";
  const bool start = form_.Button("start", mx, y, offer_server ? half : mw, start_label,
                                  !configured || (p.dedicated ? running : !ready), 'c', 40);
  const bool start_server = offer_server && form_.Button("start_dedicated", mx + half + 8, y, half,
                                                        "Start dedicated server", !configured, 'c', 40);
  if (start || start_server) {
    const bool dedicated = p.dedicated || start_server;
    if (!host::Save(host::PlanFile(), p)) {
      Note("Could not save the host settings.", true);
      return;
    }
    if (!dedicated && !CheckCapacity(host::kMaxSlots)) return;
    if (p.where == host::Where::kThisPc) {
      StartHosting(host::Where::kThisPc, dedicated);
    } else {
      const std::string master = host::MasterUrl();
      Question("Add it to the master server?",
               "This match is for Remastered players. It won't appear in PS Restored's console browser. " +
                   (master.empty() ? std::string("Choose a master server in Network before listing.")
                                   : "Yes: list it on " + host::MasterName(master) + ".") +
                   " No: players can join by address or LAN.",
               {"Yes", "No", "Cancel"}, [this, master, dedicated](int button) {
                 if (button == 2) return;
                 if (button == 0 && master.empty()) {
                   Note("Choose a master server first, or add one with Edit.", true);
                   host_tab_ = HostTab::kNetwork;
                   form_.Choose(masters_.empty() ? "masters" : "master");
                   return;
                 }
                 StartHosting(button == 0 ? host::Where::kInternet : host::Where::kLan, dedicated);
               });
    }
  }
  if (!port_good) c.Fit(mx, y + 41, mw, "Set a UDP port from 1024 to 65535 in Network.", 14, c.red);
  const int key = form_.Keys({{menukeys::Confirm, "SELECT"}, {menukeys::Clear, "CLEAR MAPS", !p.maps.empty()},
                              {menukeys::Back, "BACK"}});
  if (key == 1) p.maps.clear();
  if (key == 2) Back();
}

void PcPages::RefreshHistory() {
  history_ = host::PlayerHistory(history_dedicated_, history_error_);
  history_row_ = 0;
}

void PcPages::DrawHistory(const Shown& c) {
  constexpr float w = 578, x = kLeft + w + 32, detail = kRight - x;
  if (form_.Value("history_host", kLeft, 180, w, "Saved ranks", history_dedicated_ ? "Dedicated" : "In game")) {
    history_dedicated_ = !history_dedicated_;
    history_search_.clear();
    RefreshHistory();
  }
  if (form_.Text("history_find", kLeft, 228, w - 146, "Find a player", history_search_, 40, "All players")) history_row_ = 0;
  if (form_.Button("history_refresh", kLeft + w - 134, 250, 134, "Refresh", false, 'c', 36)) RefreshHistory();
  const std::string query = host_ranks::KeyOf(history_search_);
  std::vector<const host::RankedPlayer*> shown;
  for (const auto& row : history_) if (row.name.find(query) != std::string::npos) shown.push_back(&row);
  c.Fit(kLeft + 12, 302, 300, "PLAYER  (" + std::to_string(shown.size()) + ")", 15, c.grey);
  c.Fit(kLeft + 316, 302, 94, "RANK", 15, c.grey, 'r');
  c.Fit(kLeft + 420, 302, w - 434, "XP", 15, c.grey, 'r');
  form_.Table("history_list", kLeft, 326, w, 300, int(shown.size()), history_row_,
              [&](int i, float rx, float ry, float rw, bool, ImU32 ink) {
    const auto& row = *shown[i];
    const int rank = host_ranks::RankFor(row.xp);
    c.Fit(rx + 12, ry + 6, 302, row.name, 17, ink);
    c.Picture(RankPicture(rank), rx + 345, ry + 3, 26, 26);
    c.Fit(rx + 372, ry + 6, 38, std::to_string(rank), 17, ink, 'r');
    c.Fit(rx + 420, ry + 6, rw - 434, std::to_string(row.xp / 100), 17, ink, 'r');
  }, false, 36);
  const bool dedicated = history_dedicated_;
  const bool busy = dedicated ? host::Server().running : GetUiBridge().hosting.on.load();
  const std::string target = dedicated ? "dedicated server" : "in-game host";
  c.Panel(x, 180, detail, 182, target);
  if (shown.empty()) {
    c.s.WriteWrapped(kLeft + 10, 342, w - 20, !history_error_.empty() ? history_error_ :
        history_.empty() ? "No saved players on this host yet." : "No players match your search.", 17, c.note);
    c.s.WriteWrapped(x + 16, 230, detail - 32, "Select a saved player to view rank and XP. In-game and dedicated hosts keep separate records.", 17, c.white);
  } else {
    const auto& row = *shown[size_t(history_row_)];
    const int rank = host_ranks::RankFor(row.xp);
    c.Picture(RankPicture(rank), x + 18, 233, 66, 66);
    c.Fit(x + 98, 225, detail - 116, row.name, 23, c.white);
    c.Fit(x + 98, 258, detail - 116, "RANK " + std::to_string(rank) + "     /     " + std::to_string(row.xp / 100) + " XP", 17, c.note);
    const auto& thresholds = host_ranks::kRankXp;
    const auto next = rank < 50 ? thresholds[rank + 1] : thresholds[50];
    c.Fit(x + 98, 285, detail - 116, rank == 50 ? "Maximum rank" :
        std::to_string(next - row.xp / 100) + " XP to rank " + std::to_string(rank + 1), 15, c.grey);
    look::Progress(c.s, x + 18, 326, detail - 36, rank == 50 ? 1.f :
        float(row.xp - thresholds[rank] * 100) / float((next - thresholds[rank]) * 100));
    const auto action = [&](float y, const char* id, const char* caption, host::RankEdit edit, bool off, const char* effect) {
      if (!form_.Button(id, x, y, detail, caption, busy || off, 'c', 40, edit == host::RankEdit::kDelete)) return;
      Question(std::string(caption) + "?", row.name + " on the " + target + " " + effect + " A backup will be saved first.",
               {caption, "Cancel"}, [this, dedicated, player = row, edit](int answer) {
        if (answer != 0) return;
        std::string message;
        const bool ok = host::EditPlayer(dedicated, player, edit, message);
        RefreshHistory();
        const auto filter = host_ranks::KeyOf(history_search_);
        int index = 0;
        for (const auto& item : history_) {
          if (item.name == player.name) { history_row_ = index; break; }
          if (item.name.find(filter) != std::string::npos) ++index;
        }
        Note(message, !ok);
      });
    };
    action(382, "rank_max", "Set rank to 50", host::RankEdit::kMax, rank == 50, "will receive 5,400,000 total XP and all rank unlocks.");
    action(430, "rank_zero", "Reset to 0 XP", host::RankEdit::kReset, row.xp == 0, "will lose earned XP and unlocks but stay on this list.");
    action(478, "rank_remove", "Delete record", host::RankEdit::kDelete, false, "will lose the saved rank and XP and leave this list.");
    c.s.WriteWrapped(x, 540, detail, busy ? "Stop this host before editing ranks. Refresh to load its latest saved XP." :
        "Changes apply to this host only. Players are identified by saved name. A deleted player starts fresh when they return.", 16, busy ? c.note : c.grey);
  }
  if (form_.Keys({{menukeys::Back, "BACK"}}) == 0) Back();
}

// ---- Friends

float PcPages::DrawRecord(const Shown& c, float x, float y, float w, const net::Player& p, int lines, int weapons) {
  if (p.rank || !p.rank_name.empty()) {
    (void)c.Picture(RankPicture(p.rank), x, y, 58, 58);
    c.Fit(x + 70, y + 2, w - 70, p.rank_name.empty() ? "Rank " + std::to_string(p.rank) : p.rank_name, 20, c.orange);
    c.Fit(x + 70, y + 27, w - 70, "Rank " + std::to_string(p.rank) + (p.place.empty() ? "" : ", " + p.place + " by score"), 15, c.white);
    if (!p.to_next.empty()) {
      look::Progress(c.s, x + 70, y + 49, w - 70, p.part);
      c.Fit(x, y + 64, w, p.to_next, 14, c.grey, 'r');
    }
    y += 86;
  }
  const float half = (w - 20) * 0.5f;
  for (int i = 0; i < std::min(lines, int(p.record.size())); ++i) {
    const float cx = x + float(i % 2) * (half + 20), cy = y + float(i / 2) * 23;
    c.Fit(cx, cy, half * 0.6f, p.record[size_t(i)].first, 15, c.grey);
    c.Fit(cx, cy, half, p.record[size_t(i)].second, 16, c.white, 'r');
  }
  y += float((std::min(lines, int(p.record.size())) + 1) / 2) * 23;
  if (weapons && !p.weapons.empty()) {
    y += 10;
    c.Fit(x, y, w, "TOP WEAPONS", 14, c.orange);
    y += 22;
    for (int i = 0; i < std::min(weapons, int(p.weapons.size())); ++i, y += 22) {
      c.Fit(x, y, w * 0.6f, p.weapons[size_t(i)].first, 16, c.white);
      c.Fit(x, y, w, p.weapons[size_t(i)].second, 15, c.grey, 'r');
    }
  }
  return y;
}

void PcPages::DrawFriendRow(const Shown& c, const net::Player& f, float x, float y, bool here, ImU32 ink, bool busy) {
  constexpr float h = 42;
  c.s.Box(x + 11, y + 17, 8, 8, f.online ? c.s.Color(130, 210, 100) : c.s.Color(110, 110, 106));
  if (!c.Picture(RankPicture(f.rank), x + 26, y + 4, 34, 34)) c.s.Box(x + 34, y + 20, 18, 2, c.faint);
  look::Words(c.s, x + 66, y, 188, h, f.name, ink);
  const std::string where = f.online ? "Playing on " + f.server
                            : f.known && f.platform.empty() ? "PS Restored does not know this name"
                            : !live_.there && busy ? "..."
                                                   : "Not playing";
  const std::string more = f.online ? f.map + (live_.ping < 0 ? "" : "     Ping " + std::to_string(live_.ping)) : f.server.empty() ? "" : "Last seen on " + f.server;
  look::Words(c.s, x + 262, more.empty() ? y : y - 9, 384, h, where, here ? ink : f.online ? c.white : c.grey, 'l', 17);
  look::Words(c.s, x + 262, y + 10, 384, h, more, here ? ink : c.faint, 'l', 14);
}

PcPages::FriendState PcPages::MatchFriend(std::string_view name) const {
  const auto player = hud::ScorePlayerName(name);
  if (player.empty() || Same(player, rex::cvar::GetFlagByName("user_profile_name"))) return FriendState::kSelf;
  if (friends_.Has(player) || (player != name && friends_.Has(name))) return FriendState::kAdded;
  return FriendState::kAvailable;
}

bool PcPages::AddMatchFriend(std::string_view name) {
  if (MatchFriend(name) != FriendState::kAvailable) return false;
  const auto player = hud::ScorePlayerName(name);
  if (!friends_.Add(player)) return false;
  friends_.Seen(player, playing_on_);
  friends_.Take(live_);
  return true;
}

// A snapshot of the scoreboard taken when the player opened this page.
void PcPages::DrawPlayers(const Shown& c) {
  look::Title(c.s, "MULTIPLAYER", "PLAYERS & FRIENDS", 620);
  constexpr float w = 554, sx = kLeft + w + 26, sw = kRight - sx;
  c.Fit(kLeft, 126, w, "MATCH ROSTER", 14, c.grey);
  const std::string me = rex::cvar::GetFlagByName("user_profile_name");
  form_.Table("roster", kLeft, 150, w, kBottom - 150, int(cards_.size()), card_row_,
              [&](int i, float x, float y, float rw, bool, ImU32 ink) {
    const auto& p = cards_[size_t(i)];
    if (p.rank > 0 && p.rank <= 50) c.Picture(RankPicture(p.rank), x + 10, y + 4, 24, 24);
    c.Fit(x + 44, y + 6, rw - 172, p.name, 18, ink);
    const auto player = hud::ScorePlayerName(p.name);
    c.Fit(x + rw - 120, y + 8, 104, p.local || Same(me, player) ? "YOU" : p.enemy ? "ENEMY" :
          p.squad ? "SQUAD" : (friends_.Has(player) || (player != p.name && friends_.Has(p.name))) ? "FRIEND" : "", 14, ink, 'r');
  });
  c.Fit(sx, 126, sw, "PLAYER CARD", 14, c.grey);
  if (cards_.empty()) {
    c.Fit(kLeft + 12, 166, w - 24, "No players reported yet.", 18, c.white);
  } else {
    const auto& p = cards_[size_t(std::clamp(card_row_, 0, int(cards_.size()) - 1))];
    if (p.rank > 0 && p.rank <= 50) c.Picture(RankPicture(p.rank), sx, 154, 54, 54);
    c.Fit(sx + 66, 164, sw - 66, p.name, 26, c.orange);
    const auto stat = [](int n) { return n < 0 ? std::string("-") : std::to_string(n); };
    c.Fit(sx, 224, sw, "KILLS  " + stat(p.kills) + "     DEATHS  " + stat(p.deaths) +
          "     ASSISTS  " + stat(p.assists) + "     SCORE  " + stat(p.score), 17, c.white);
    const auto state = p.local ? FriendState::kSelf : MatchFriend(p.name);
    if (form_.Button("add", sx, 264, sw / 2 - 5, state == FriendState::kSelf ? "You" : state == FriendState::kAdded ? "On friends list" : "Add as friend",
                     state != FriendState::kAvailable)) {
      if (AddMatchFriend(p.name)) {
        Note(std::string(p.name) + " added to friends.");
      } else Note("Could not add this player. Check your friends list.", true);
    }
    if (form_.Button("copy", sx + sw / 2 + 5, 264, sw / 2 - 5, "Copy player name")) {
      ImGui::SetClipboardText(p.name);
      Note("Player name copied.");
    }
  }
  const auto& hosting = GetUiBridge().hosting;
  if (hosting.on.load() && !hosting.only_here.load() && !plan_.name.empty()) {
    c.Fit(sx, 336, sw, "HOSTED MATCH", 14, c.grey);
    c.Fit(sx, 364, sw, plan_.name, 20, c.white);
    if (form_.Button("invite", sx, 402, sw, "Copy server invite")) {
      const auto invite = "Join me in BFBC2 Remastered. Find " + plan_.name + " in the server browser." +
                          (me.empty() ? "" : " Look for " + me + " in the squad menu.");
      ImGui::SetClipboardText(invite.c_str());
      Note("Invitation copied. Paste it into your chat.");
    }
  } else {
    c.Fit(sx, 336, sw, "LOCAL FRIENDS", 14, c.grey);
    c.s.WriteWrapped(sx, 364, sw, "Your friends list is saved on this PC. Adding a player does not send a friend request.", 17, c.white);
  }
  if (GetUiBridge().is_host.load() && form_.Button("admin", sx, 440, sw, "Server admin")) {
    admin_from_players_ = true;
    Open(Page::kAdmin);
    return;
  }
  c.Fit(sx, 478, sw, "GAME AUDIO", 14, c.grey);
  const auto mute = rex::cvar::GetFlagByName("apu.mute");
  const bool muted = mute == "true" || mute == "1";
  if (form_.Button("audio", sx, 506, sw, muted ? "Unmute game audio" : "Mute game audio", mute.empty() || !IsLiveSetting("apu.mute"))) {
    if (!rex::cvar::SetFlagByName("apu.mute", muted ? "false" : "true")) Note("Audio setting unavailable.", true);
  }
  c.Fit(sx, 556, sw, "Affects all game sounds on this PC.", 16, c.grey);
  if (form_.Keys({{menukeys::Back, "BACK"}}) == 0) Back();
}

// ---- The host's own match

void PcPages::Tell(const std::string& order) {
  const bool here = GetUiBridge().hosting.on.load();
  const bool accepted = here || own_background_ ? host::Order(order, !here) : admin::Send(order);
  if (!accepted) Note("Command unavailable. Check your server access.", true);
}

void PcPages::DrawAdmin(const Shown& c) {
  look::Title(c.s, "MULTIPLAYER", "SERVER ADMIN", 620);
  constexpr float w = 554, sx = kLeft + w + 26, sw = kRight - sx, half = (sw - 10) / 2, third = (sw - 20) / 3;
  UiBridge& bridge = GetUiBridge();
  const auto& hosting = bridge.hosting;
  const double now = ImGui::GetTime();
  const bool here = hosting.on.load();
  const bool delegated = !here && !own_background_;
  const auto& remote = admin::Remote();
  const host::ServerState& server = host::Server();
  const std::string me = rex::cvar::GetFlagByName("user_profile_name");

  // Who is there is asked again now and then.
  if (now - cards_at_ > 2) {
    cards_at_ = now;
    bridge.request_players = true;
  }
  // As the server says it is; what was just changed here is shown until it does.
  if (now - admin_set_at_ > 5) {
    if (here) admin_ = {hosting.bots.load(), hosting.bot_skill.load(), hosting.tickets.load(), hosting.locked.load()};
    else if (delegated) admin_ = {remote.bots, remote.skill, remote.tickets, bool(remote.locked)};
    else if (server.bots >= 0) admin_ = {server.bots, server.bot_skill, server.tickets, server.locked};
  }

  const int slots = here ? hosting.players.load() : server.plan.players;
  const int capacity = here ? hosting.engine_slots.load() : server.engine_slots;
  const int bots = here ? hosting.roster_bots.load() : server.roster_bots;
  const int humans = here ? hosting.roster_people.load() : server.roster_people;
  c.Fit(kLeft, 126, w, !delegated && capacity > 0 && admin_.bots > 0
        ? std::to_string(humans) + " HUMAN  +  " + std::to_string(bots) + " BOTS   /   " + std::to_string(std::min(slots, capacity)) + " SLOTS"
        : "PLAYERS", 14, c.grey);
  const int asked = form_.Table("roster", kLeft, 150, w, kBottom - 150, int(cards_.size()), card_row_,
                                [&](int i, float x, float y, float rw, bool, ImU32 ink) {
    const auto& p = cards_[size_t(i)];
    if (p.rank > 0 && p.rank <= 50) c.Picture(RankPicture(p.rank), x + 10, y + 4, 24, 24);
    c.Fit(x + 44, y + 6, rw - 172, p.name, 18, ink);
    c.Fit(x + rw - 120, y + 8, 104, p.local || Same(me, p.name) ? "YOU" : p.enemy ? "ENEMY" : p.squad ? "SQUAD" : "", 14, ink, 'r');
  });
  if (cards_.empty()) c.Fit(kLeft + 12, 166, w - 24, "No players reported yet.", 18, c.white);

  std::string name;
  bool mine = true;
  if (!cards_.empty()) {
    const auto& p = cards_[size_t(std::clamp(card_row_, 0, int(cards_.size()) - 1))];
    name = p.name;
    mine = p.local || Same(me, p.name);
  }
  const bool nobody = name.empty();
  const auto send_away = [this, name](bool for_good) {
    Question(for_good ? "Kick and ban" : "Kick",
             for_good ? name + " leaves the match and cannot come back until your server ends." :
                        name + " leaves the match, and can join again. A bot is replaced by another one.",
             {for_good ? "Kick and ban" : "Kick", "Cancel"}, [this, name, for_good](int button) {
      if (button != 0) return;
      Tell((for_good ? "keepout " : "kick ") + name);
      Note(name + " is sent away.");
      cards_at_ = ImGui::GetTime() - 1;
    });
  };
  c.Fit(sx, 126, sw, "CHOSEN PLAYER", 14, c.grey);
  c.Fit(sx, 146, half, nobody ? "-" : name, 22, c.orange);
  if (!delegated && !mine && !nobody) {
    // The background server and its owner share the same server folder.
    // Read it at most twice a second, never once per rendered frame.
    static admin::Grant grant;
    static double refresh = 0;
    static std::string chosen;
    if (chosen != name || now >= refresh) {
      chosen = name;
      grant = admin::Lookup(name);
      refresh = now + .5;
    }
    if (form_.Button("grant", sx + half + 10, 134, half, grant.approved ? "Revoke admin" : "Grant admin",
                     grant.id.empty())) {
      const bool revoke = grant.approved;
      const auto code = grant.id.substr(0, 16);
      Question(revoke ? "Revoke server admin" : "Grant server admin",
               revoke ? "Take server admin away from " + name + "?" :
               name + " can then change maps, bots and rules, and kick or ban players. It is saved on this PC with the ID of his (" +
               code + "), so he has it again the next time, and nobody else gets it by taking his name.",
               {revoke ? "Revoke" : "Grant access", "Cancel"}, [this, selected = grant](int button) {
        if (button != 0 || (!GetUiBridge().hosting.on.load() && !own_background_)) return;
        if (admin::Change(selected)) Note(selected.name + (selected.approved ? " no longer has admin access." : " is now a server admin."));
        else Note("Request changed or could not be saved. Check the player's ID again.", true);
        refresh = 0;
      });
    }
  }
  if (form_.Button("kick", sx, 178, half, "Kick", nobody || mine, 'c', look::kPlate, true) || (asked >= 0 && !nobody && !mine)) send_away(false);
  if (form_.Button("ban", sx + half + 10, 178, half, "Kick and ban", nobody || mine, 'c', look::kPlate, true)) send_away(true);
  if (form_.Button("team", sx, 218, half, "Move to other team", nobody)) {
    Tell("team " + name);
    Note(name + " changes sides if there is room. Bots stay where they are.");
  }
  if (form_.Button("respawn", sx + half + 10, 218, half, "Force respawn", nobody)) {
    Tell("respawn " + name);
    Note(name + " has to spawn again.");
  }

  // The maps in the order in which they are played.
  std::vector<std::string> maps;
  int at = 0;
  if (here) {
    for (int i = 0; i < hosting.map_count && i < int(std::size(hosting.maps)); ++i) maps.emplace_back(hosting.maps[i]);
    at = hosting.map;
  } else if (delegated) {
    maps = remote.maps;
    at = remote.map;
  } else {
    maps = server.plan.maps;
    for (size_t i = 0; i < maps.size(); ++i) {
      if (Same(maps[i], server.map)) at = int(i);
    }
  }
  const int count = int(maps.size());
  const auto called = [&](int i) { return count > 0 ? RotationName(maps[size_t(i % count)]) : std::string("-"); };
  const auto change = [this](std::string title, std::string order, const std::string& map) {
    Question(std::move(title), "The round ends for everybody, and " + map + " is loaded. A map that was not played yet can need half a minute until its weapons are ready; the round goes on until then.", {"Load it", "Cancel"}, [this, order](int button) {
      if (button != 0) return;
      Tell(order);
      Note("The map changes as soon as its weapons are ready.");
    });
  };
  c.Fit(sx, 270, sw, "MAP   /   NOW: " + called(at) + "   /   NEXT: " + called(at + 1), 14, c.grey);
  if (form_.Button("next", sx, 292, half, "Next map", count < 1)) change("Next map", "next", called(at + 1));
  if (form_.Button("restart", sx + half + 10, 292, half, "Restart this map", count < 1)) change("Restart this map", "restart", called(at));
  if (count > 0) {
    admin_map_ = std::clamp(admin_map_, 0, count - 1);
    if (const int by = form_.Value("map", sx, 332, sw - third - 10, "", std::to_string(admin_map_ + 1) + ".  " + called(admin_map_), count > 1, count > 1)) {
      admin_map_ = (admin_map_ + by + count) % count;
    }
    if (form_.Button("play", sx + sw - third, 332, third, "Play it now")) change("Play this map", "map " + std::to_string(admin_map_), called(admin_map_));
  }

  c.Fit(sx, 384, sw, "SERVER", 14, c.grey);
  float y = 406;
  const auto value = [&](const char* id, const char* title, const std::string& text, bool less, bool more) {
    const int by = form_.Value(id, sx, y, sw, title, text, less, more);
    y += 40;
    if (by) admin_set_at_ = now;
    return by;
  };
  const bool coop = here ? hosting.difficulty.load() >= 0 : delegated ? remote.coop : host::Onslaught(server.plan);
  if (!coop) {
    if (const int by = value("bots", "Bot fill per team", admin_.bots == host::kMaxFill ? "Fill all slots" : admin_.bots ? std::to_string(admin_.bots) : "No bots", admin_.bots > 0, admin_.bots < host::kMaxFill)) {
      admin_.bots = StepOf({0, 2, 4, 6, 8, 10, 12, 16, 20, 24, 28, 32}, admin_.bots, by);
      Tell("bots " + std::to_string(admin_.bots));
    }
    constexpr const char* kSkills[] = {"Easy", "Normal", "Hard", "Expert"};
    if (const int by = value("skill", "Bot skill", kSkills[std::clamp(admin_.skill, 0, 3)], admin_.skill > 0, admin_.skill < 3)) {
      admin_.skill = std::clamp(admin_.skill + by, 0, 3);
      Tell("skill " + std::to_string(admin_.skill));
    }
    if (const int by = value("tickets", count && at >= 0 && maps[(at + 1) % count].ends_with("SDM") ? "Kills, next round" : "Tickets, next round", std::to_string(admin_.tickets) + "%", admin_.tickets > 25, admin_.tickets < 1000)) {
      admin_.tickets = StepOf({25, 50, 75, 100, 125, 150, 200, 300, 400, 500, 1000}, admin_.tickets, by);
      Tell("tickets " + std::to_string(admin_.tickets));
    }
  }
  if (value("lock", "New players", admin_.locked ? "Kept out" : "Can join", true, true)) {
    admin_.locked = !admin_.locked;
    Tell(admin_.locked ? "lock 1" : "lock 0");
  }
  if (form_.Keys({{menukeys::Back, "BACK"}}) == 0) Back();
}

// ---- Playing together

// Only PS Restored's own servers, and only joining them the way its list does: it has no invitations to send.
void PcPages::DrawTogether(const Shown& c) {
  look::Title(c.s, MenuText("MAINMENU_MP"), "PLAY WITH FRIENDS", 620);
  friends_.Refresh(false);
  std::vector<net::Player> list = friends_.Get();
  std::ranges::stable_sort(list, [](const net::Player& a, const net::Player& b) { return a.online > b.online; });
  constexpr float w = 660, sx = kLeft + w + 24, sw = kRight - sx;
  const bool busy = friends_.busy() || feed_.busy();
  c.Fit(kLeft + 66, 126, 220, "PLAYER", 14, c.grey);
  c.Fit(kLeft + 262, 126, 380, "WHERE", 14, c.grey);
  const int chosen = form_.Table("friends", kLeft, 150, w, kBottom - 150, int(list.size()), together_row_, [&](int i, float x, float y, float, bool here, ImU32 ink) {
    DrawFriendRow(c, list[size_t(i)], x, y, here, ink, busy);
  }, false, 44);
  if (list.empty()) c.s.WriteWrapped(kLeft + 14, 166, w - 28, "Nobody is on your list yet. Add players on the page before this one.", 19, c.white);
  const net::Player* f = list.empty() ? nullptr : &list[size_t(std::clamp(together_row_, 0, int(list.size()) - 1))];
  const bool can = f && f->online && join_server_.empty();

  c.Fit(sx, 126, sw, "WHERE THE FRIEND PLAYS", 14, c.grey);
  const bool join = form_.Button("join", sx, 150, sw, f && f->online ? "Play where " + f->name + " plays" : "Play where the friend plays", !can, 'c', 40);
  float y = 204;
  if (const net::LiveServer* at = f && f->online ? live_.Find(f->server) : nullptr) {
    const std::string picture = Picture(at->map);
    if (!c.Picture(picture, sx, y, 176, 100)) c.s.Box(sx, y, 176, 100, c.s.Color(0, 0, 0, 120));
    c.Fit(sx + 190, y, sw - 190, at->name, 18, c.orange);
    c.Fit(sx + 190, y + 28, sw - 190, at->map_name, 17, c.white);
    c.Fit(sx + 190, y + 52, sw - 190, at->mode, 16, c.grey);
    c.Fit(sx + 190, y + 76, sw - 190, std::to_string(at->players) + " of " + std::to_string(at->most) + " players", 16, c.grey);
  } else {
    c.s.WriteWrapped(sx, y, sw, f ? f->name + " does not play now." : "Choose a friend at the left.", 17, c.grey);
  }

  // Everybody goes to the same one: the fullest that still has room comes first.
  std::vector<const net::LiveServer*> open;
  for (const net::LiveServer& s : live_.servers) {
    if (!s.down && s.open) open.push_back(&s);
  }
  std::ranges::stable_sort(open, [](const net::LiveServer* a, const net::LiveServer* b) {
    const bool af = a->most && a->players >= a->most, bf = b->most && b->players >= b->most;
    return af != bf ? bf : a->players > b->players;
  });
  c.Fit(sx, 326, sw, "OR MEET ON A SERVER", 14, c.grey);
  int at = 0;
  for (int i = 0; i < int(open.size()); ++i) {
    if (open[size_t(i)]->name == place_) at = i;
  }
  const int server = form_.Table("place", sx, 350, sw - 8, kBottom - 350, int(open.size()), at, [&](int i, float x, float y2, float rw, bool here, ImU32 ink) {
    const net::LiveServer& s = *open[size_t(i)];
    look::Words(c.s, x + 12, y2, rw - 90, look::kPlate, s.name, ink);
    look::Words(c.s, x + rw - 78, y2, 66, look::kPlate, std::to_string(s.players) + " / " + std::to_string(s.most), here ? ink : c.grey, 'r', 16);
  });
  if (open.empty()) c.s.WriteWrapped(sx, 354, sw, busy ? "Asking PS Restored for its servers ..." : "No server answers now.", 17, c.grey);
  else place_ = open[size_t(std::clamp(at, 0, int(open.size()) - 1))]->name;

  const int key = form_.Keys({{menukeys::Confirm, "JOIN"}, {menukeys::Primary, busy ? "ASKING ..." : "REFRESH"}, {menukeys::Back, "BACK"}});
  if (key == 1) feed_.Refresh(0), friends_.Refresh(true);
  if (key == 2) {
    Back();
    return;
  }
  if ((join || chosen >= 0) && can) JoinPsRestored(f->server);
  else if (server >= 0 && server < int(open.size()) && join_server_.empty()) JoinPsRestored(open[size_t(server)]->name);
}

// ---- The own record beside the friends'

void PcPages::DrawCompare(const Shown& c) {
  look::Title(c.s, MenuText("MAINMENU_MP"), "LEADERBOARDS", 760);
  friends_.Refresh(false);
  const std::string me = rex::cvar::GetFlagByName("user_profile_name");
  std::vector<net::Player> list;
  for (net::Player& p : me_.Get()) {
    if (Same(p.name, me)) list.push_back(std::move(p));
  }
  const size_t own = list.size();
  for (net::Player& p : friends_.Get()) {
    if (!Same(p.name, me)) list.push_back(std::move(p));
  }
  const auto value = [](const net::Player& p, std::string_view name) {
    for (const auto& [key, text] : p.record) {
      if (key == name) return text;
    }
    return std::string("-");
  };
  // "6,673,995", "2.70", "18.2%", "345 h": what it counts; below 0: nothing.
  const auto number = [&](const net::Player& p, std::string_view name) {
    std::string digits;
    for (const char ch : value(p, name)) {
      if (Digit(ch) || ch == '.') digits += ch;
    }
    return digits.empty() ? -1.0 : std::strtod(digits.c_str(), nullptr);
  };
  std::ranges::stable_sort(list, [&](const net::Player& a, const net::Player& b) { return number(a, "Score") > number(b, "Score"); });
  const bool busy = friends_.busy() || me_.busy();
  const net::Player* mine = nullptr;
  for (const net::Player& p : list) {
    if (Same(p.name, me)) mine = &p;
  }
  const float w = compare_on_ ? 420.f : kFull;
  c.Fit(kLeft, 126, 400, "FRIENDS", 15, c.orange);
  c.Fit(kLeft + 14, 152, 48, "#", 14, c.grey, 'r');
  c.Fit(kLeft + 116, 152, 220, "NAME", 14, c.grey);
  constexpr std::pair<const char*, float> kColumns[] = {{"Score", 520}, {"Kills", 636}, {"Deaths", 752}, {"K/D", 836}, {"Wins", 930}, {"Accuracy", 1034}, {"Time played", 1140}};
  if (compare_on_) c.Fit(kLeft + w - 134, 152, 120, "SCORE", 14, c.orange, 'r');
  else {
    for (const auto& [name, right] : kColumns) c.Fit(kLeft + right - 130, 152, 124, Upper(name), 14, name == kColumns[0].first ? c.orange : c.grey, 'r');
  }
  const int chosen = form_.Table("compare", kLeft, 176, w, kBottom - 206, int(list.size()), compare_row_, [&](int i, float x, float y, float rw, bool here, ImU32 ink) {
    const net::Player& p = list[size_t(i)];
    const ImU32 color = here ? ink : Same(p.name, me) ? c.orange : c.white;
    look::Words(c.s, x + 4, y, 58, 42, p.place.starts_with('#') ? p.place.substr(1) : "-", color, 'r', 17);
    if (!c.Picture(RankPicture(p.rank), x + 72, y + 4, 34, 34)) c.s.Box(x + 80, y + 20, 18, 2, c.faint);
    look::Words(c.s, x + 116, y, compare_on_ ? 170 : 270, 42, p.name, color);
    if (compare_on_) look::Words(c.s, x + rw - 134, y, 120, 42, value(p, "Score"), color, 'r', 17);
    else for (const auto& [name, right] : kColumns) look::Words(c.s, x + right - 130, y, 124, 42, value(p, name), color, 'r', 17);
  }, false, 44);
  if (list.size() == own) c.s.WriteWrapped(kLeft + 14, 266, 700, "Nobody is on your friends' list yet. Add players under Multiplayer > Friends.", 19, c.white);

  if (compare_on_ && !list.empty()) {
    // The own record beside the chosen one's: the better number is the orange one.
    const net::Player& other = list[size_t(std::clamp(compare_row_, 0, int(list.size()) - 1))];
    constexpr float x = kLeft + 444, pw = kRight - x, in = x + 18, iw = pw - 36;
    c.Panel(x, 126, pw, kBottom - 156, {});
    const float a = in + iw * 0.36f, b = in + iw * 0.70f, cw = iw * 0.30f;
    const auto head = [&](const net::Player* p, const std::string& name, float hx) {
      if (p && p->rank) (void)c.Picture(RankPicture(p->rank), hx + cw - 46, 138, 46, 46);
      c.Fit(hx, 188, cw, name, 19, c.orange, 'r');
    };
    head(mine, me, a);
    if (!mine || !Same(other.name, me)) head(&other, other.name, b);
    constexpr const char* kLines[] = {"Score", "Kills", "Deaths", "K/D", "Wins", "Losses", "Rounds", "Accuracy", "Dog tags taken", "Dog tags lost", "Time played"};
    float y = 220;
    for (const char* line : kLines) {
      c.s.Box(in, y, iw, 28, c.s.Color(255, 255, 255, 12));
      c.Fit(in + 10, y + 5, iw * 0.34f, line, 16, c.grey);
      const bool less = std::string_view(line) == "Deaths" || std::string_view(line) == "Losses" || std::string_view(line) == "Dog tags lost";
      const double left = mine ? number(*mine, line) : -1, right = number(other, line);
      const bool both = left >= 0 && right >= 0 && left != right;
      c.Fit(a, y + 4, cw - 8, mine ? value(*mine, line) : "-", 17, both && (left > right) != less ? c.orange : c.white, 'r');
      if (!mine || !Same(other.name, me)) c.Fit(b, y + 4, cw - 8, value(other, line), 17, both && (right > left) != less ? c.orange : c.white, 'r');
      y += 30;
    }
  }
  c.Fit(kLeft, kBottom - 24, kFull, busy ? "Asking PS Restored for the records ..." : "The records are from PS Restored's site.", 15, c.grey);
  const bool in_level = rex::cvar::Query<int32_t>("client_phase") == 2;
  const int key = form_.Keys({{menukeys::Confirm, compare_on_ ? "LIST" : "COMPARE", !list.empty()},
                              {menukeys::Back, "BACK"},
                              {menukeys::Primary, "REFRESH"},
                              {menukeys::Filter, "MY FRIENDS", !in_level},
                              {menukeys::Focus, "GLOBAL"}});
  if (key == 0 || chosen >= 0) compare_on_ = !compare_on_;
  if (key == 2) friends_.Refresh(true), me_.Refresh(true);
  if (key == 1 && compare_on_) compare_on_ = false;
  else if (key == 1 || (key == 4 && fade_ >= 1)) Back();  // not the press that opened it
  if (key == 3) Open(Page::kFriends);
}

void PcPages::DrawFriends(const Shown& c) {
  look::Title(c.s, MenuText("MAINMENU_MP"), "FRIENDS", 520);
  friends_.Refresh(false);
  std::vector<net::Player> list = friends_.Get();
  std::ranges::stable_sort(list, [](const net::Player& a, const net::Player& b) { return a.online > b.online; });
  constexpr float w = 660, sx = kLeft + w + 24, sw = kRight - sx, kHeight = 44;
  c.Fit(kLeft + 66, 126, 220, "PLAYER", 14, c.grey);
  c.Fit(kLeft + 262, 126, 380, "WHERE", 14, c.grey);
  const bool busy = friends_.busy() || feed_.busy();
  const int chosen = form_.Table("friends", kLeft, 150, w, kBottom - 150, int(list.size()), friend_row_, [&](int i, float x, float y, float, bool here, ImU32 ink) {
    DrawFriendRow(c, list[size_t(i)], x, y, here, ink, busy);
  }, false, kHeight);
  if (list.empty()) {
    c.s.WriteWrapped(kLeft + 14, 166, w - 28, "Nobody is on your list yet. Type a player's name at the right, or take one of the players below it. In the server browser a click on a player adds him too.", 19, c.white);
  }

  // At the right: a new one by name, or somebody who was in a match or plays now.
  bool done = false;
  form_.Text("new", sx, 124, sw - 92, "Add a player by name", new_friend_, 32, "Name", nullptr, false, &done);
  if (form_.Button("add", sx + sw - 84, 147, 84, "Add", new_friend_.empty(), 'c', 34) || (done && !new_friend_.empty())) {
    Note(friends_.Add(new_friend_) ? new_friend_ + " is on your list." : new_friend_ + " is on your list already.");
    new_friend_.clear();
    friends_.Take(live_);
    friends_.Refresh(false);
  }
  std::vector<std::string> others = met_;
  const size_t met_count = others.size();
  const std::string me = rex::cvar::GetFlagByName("user_profile_name");
  for (const net::Soldier& s : live_.online) {
    if (!Same(s.name, me) && std::ranges::none_of(others, [&](const std::string& o) { return Same(o, s.name); })) others.push_back(s.name);
  }
  c.Fit(sx, 200, sw, met_count ? "PLAYERS YOU MET, AND WHO IS ONLINE" : "WHO IS ONLINE", 15, c.grey);
  const int met = form_.Table("met", sx, 222, sw - 8, 358 - 222, int(others.size()), met_row_, [&](int i, float x, float y, float rw, bool, ImU32 ink) {
    const std::string& name = others[size_t(i)];
    (void)c.Picture(RankPicture(live_.RankOf(name)), x + 8, y + 3, 26, 26);
    look::Words(c.s, x + 42, y, rw - 130, look::kPlate, name, ink);
    look::Words(c.s, x + rw - 84, y, 74, look::kPlate, friends_.Has(name) ? "FRIEND" : "+ ADD", ink, 'r', 14);
  });
  if (met >= 0 && friends_.Add(others[size_t(met)])) {
    if (!playing_on_.empty() && size_t(met) < met_count) friends_.Seen(others[size_t(met)], playing_on_);
    Note(others[size_t(met)] + " is on your list.");
    friends_.Take(live_);
    friends_.Refresh(false);
  }
  if (others.empty()) c.s.WriteWrapped(sx, 226, sw, "Nobody is online now. The scoreboard of your matches adds players here.", 16, c.grey);

  const net::Player* f = list.empty() ? nullptr : &list[size_t(friend_row_)];
  c.Panel(sx, 370, sw, 176, f ? f->name : "");
  if (f) {
    c.Fit(sx + 16, 386, sw - 32, PlatformName(f->platform), 14, c.grey, 'r');
    (void)DrawRecord(c, sx + 16, 408, sw - 32, *f, 4, 0);
  }
  const bool can = f && !f->server.empty();
  const bool join = form_.Button("join", sx, 554, sw, f && !f->online ? "Go to the last server" : "Play with this friend", !can, 'c', 38);
  if (form_.Button("together", sx, 598, sw, "Play with friends", false, 'c', 38)) {
    Open(Page::kTogether);
    return;
  }
  const int key = form_.Keys({{menukeys::Confirm, "JOIN", can},
                              {menukeys::Delete, "REMOVE", f != nullptr},
                              {menukeys::Primary, busy ? "ASKING ..." : "REFRESH"},
                              {menukeys::Back, "BACK"}});
  if (key == 2) feed_.Refresh(0), friends_.Refresh(true);
  if (key == 3) Back();
  if ((join || key == 0 || chosen >= 0) && can && join_server_.empty()) JoinPsRestored(f->server);
  if (key == 1 && f) {
    Note(f->name + " was removed from your list.");
    friends_.Remove(f->name);
  }
}

// ---- The profile

void PcPages::DrawCredits(const Shown& c) {
  look::Title(c.s, "EXTRAS", "BFBC2 REMASTERED", kRight);
  struct Credit {
    const char *id, *name, *by, *about, *link;
  };
  // Fixed addresses: nothing that is read from anywhere is opened.
  constexpr Credit kCredits[] = {
      {"own", "BFBC2 Remastered", "Alerion", "This version of Battlefield: Bad Company 2 for the PC.", "https://github.com/alerion921/BF-Recomp"},
      {"base", "BFBC2-Recomp", "Tzeentchnet", "The base that this project started from, and a lot of information about the game.",
       "https://github.com/Tzeentchnet/BFBC2-Recomp"},
      {"reborn", "Battlefield 1943 Reborn", "TekRantGaming",
       "A base for the renderer and the fixes, and a lot of information: the two games share an engine.",
       "https://github.com/TekRantGaming/Battlefield-1943-Reborn"},
  };
  float y = 130;
  for (const Credit& credit : kCredits) {
    const bool own = &credit == &kCredits[0];
    const float h = own ? 170.f : 136.f;
    c.s.Box(kLeft, y, kFull, h, c.s.Color(0, 0, 0, 120));
    c.s.Box(kLeft, y, own ? 6.f : 3.f, h, c.orange);
    c.Fit(kLeft + 28, y + 16, 600, Upper(credit.name), own ? 34.f : 25.f, c.white);
    const float line = y + (own ? 62 : 50);
    c.Fit(kLeft + 28, line, 600, own ? std::string("Made by ") + credit.by : std::string("By ") + credit.by, own ? 22.f : 18.f, c.orange);
    c.s.WriteWrapped(kLeft + 28, line + (own ? 34 : 28), 620, credit.about, 17, c.white);
    constexpr float w = 470;
    const float x = kRight - w - 24, by = y + h * 0.5f - 21;
    if (form_.Button(credit.id, x, by, w, std::string(credit.link).substr(8), false, 'c', 42)) {
#ifdef _WIN32
      const std::string link = credit.link;
      if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", std::wstring(link.begin(), link.end()).c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
#endif
      {
        Note("The page could not be opened. Its address is on the button.", true);
      }
    }
    y += h + 12;
  }
  c.s.WriteWrapped(kLeft, y + 2, 660, "The game itself is by DICE and Electronic Arts. Its own credits are under Extras as well.", 15, c.grey);
  const int key = form_.Keys({{menukeys::Confirm, "OPEN ITS PAGE"}, {menukeys::Back, "BACK"}});
  if (key == 1) Back();
}

void PcPages::DrawProfile(const Shown& c) {
  look::Title(c.s, "BAD COMPANY 2", "MY PROFILE", 520);
  constexpr float w = 520, half = 256;
  const std::string now = rex::cvar::GetFlagByName("user_profile_name"), given = rex::cvar::GetFlagByName("user_profile_given");
  const double time = ImGui::GetTime();
  const auto use = [this, given](const std::string& name) {
    if (install::ChooseName(name, given)) {
      name_ = name;
      name_changed_ = true;
      form_.Choose("restart");
    } else {
      Note("The name could not be saved.", true);
    }
  };

  // The name, and whether it can be used.
  bool done = false;
  if (form_.Text("name", kLeft, 124, w - 132, "Player name", name_, 15, "Your name", NameChar, false, &done)) name_changed_ = false, typed_at_ = time;
  const std::string clean = install::CleanPlayerName(name_);
  const bool can = !clean.empty() && clean != now && !name_changed_ && import_.empty();
  if (can && !Same(clean, now) && !install::HasKey(clean) && !Same(clean, taken_name_) && time - typed_at_ > 0.8 && !taken_.busy()) {
    if (!taken_name_.empty()) taken_.Remove(taken_name_);
    for (const net::Player& p : taken_.Get()) taken_.Remove(p.name);
    taken_name_ = clean;
    taken_.Add(clean);
    taken_.Refresh(false);
  }
  bool taken = false, asking = false;
  if (can && Same(clean, taken_name_)) {
    for (const net::Player& p : taken_.Get()) taken = taken || (p.known && !p.platform.empty());
    asking = taken_.busy();
  }
  const bool save = form_.Button("save", kLeft + w - 124, 147, 124, "Save", !can, 'c', 34) || (done && can);
  if (save && !taken) {
    // One from before has a key here already, which need not be its first one.
    if (install::HasKey(clean)) import_ = clean;
    else use(clean);
  }
  if (save && taken) {
    Question("This name is taken", "PS Restored has a player named " + clean + " already. Without that player's console.key you cannot play online with this name. Use it anyway? The game starts again then.",
             {"Yes", "No"}, [this, clean](int button) { if (button == 0) import_ = clean; });
  }
  // A name goes with the key that it was first used with, or PS Restored lets nobody in.
  if (std::vector<install::FoundKey> found; !import_.empty() && ask_.buttons.empty() && install::FindKeys(import_, found)) {
    const std::string name = std::exchange(import_, {});
    const auto start = [use, name] {
      use(name);
      install::Restart();
    };
    const auto one = std::ranges::find_if(found, [](const install::FoundKey& key) { return key.better; });
    if (one == found.end()) {
      start();
    } else {
      Question(name + "'s first key was found",
               one->folder + " has a console.key of " + one->day + (one->named ? " that belongs to " + name : " that may be " + name + "'s") +
                   (install::HasKey(name) ? ", older than the one here" : "") + ". PS Restored takes a name only with the key it was first used with. Use that one? No plays with the one here. The game starts again either way.",
               {"Yes", "No", "Cancel"}, [this, start, name, file = one->file](int button) {
                 if (button > 1) return;
                 if (button == 0) {
                   install::TakeFoundKey(name, file);
                   if (install::KeyTaken() < 0) {
                     Note("That key could not be used.", true);
                     return;
                   }
                 }
                 start();
               });
    }
  }
  if (!import_.empty()) {
    c.s.WriteWrapped(kLeft, 192, w, "Looking for " + import_ + "'s key on this PC. The game starts again as " + import_ + " when that is done ...", 17, c.note);
  } else if (name_changed_) {
    c.Fit(kLeft, 192, w, "Saved. The new name is used after a restart.", 17, c.note);
    if (form_.Button("restart", kLeft, 218, w, "Restart the game now", false, 'c', 36)) install::Restart();
  } else if (refused_ && Same(clean, now)) {
    c.s.WriteWrapped(kLeft, 192, w, "PS Restored refused " + now + ": this installation has another console.key than the one the name was first used with. " +
                                        (key_look_ == 1 ? "Looking for that one on this PC ..." : "Choose that one with the button below, or take another name."), 15, c.red);
    if (!key_look_) key_look_ = 1, key_at_ = 0;
    if (std::vector<install::FoundKey> found; key_look_ == 1 && ask_.buttons.empty() && install::FindKeys(now, found)) {
      if (key_at_ >= found.size()) {
        key_look_ = 2;
        if (found.empty()) Note("No other installation on this PC has a console.key for " + now + ".", true);
      } else {
        const install::FoundKey& one = found[key_at_++];
        Question(now + "'s key was found",
                 one.folder + " has a console.key of " + one.day + (one.named ? " that belongs to " + now : " that may be " + now + "'s") + (one.refused ? ". It was refused before" : "") + ". Use it here? The game starts again then.",
                 {"Yes", "No"}, [this, now, file = one.file](int button) {
                   if (button) return;
                   key_look_ = 2;
                   key_name_ = now;
                   install::TakeFoundKey(now, file);
                   const int taken = install::KeyTaken();
                   if (taken > 0) install::Restart();
                   else Note("That key could not be used.", true);
                 });
      }
    }
  } else if (taken) {
    c.s.WriteWrapped(kLeft, 192, w, "PS Restored has a player with this name already. It lets you in only with that player's console.key: take another name, or bring the key with the button below.", 15, c.red);
  } else {
    c.s.WriteWrapped(kLeft, 192, w, asking ? "Asking PS Restored whether this name is free ..." : "Up to 15 letters, numbers, spaces, - and _. On PS Restored each name is a player of its own, and belongs to the key that it was first used with.", 15, c.grey);
  }
  if (const int key = install::KeyTaken()) {
    if (key > 0) {
      if (key_name_.empty() || Same(key_name_, now)) name_changed_ = true, form_.Choose("restart");
      else use(key_name_);
    } else {
      Note("That file is not a console.key.", true);
    }
  }

  // The clan tag.
  UiBridge& bridge = GetUiBridge();
  const uint32_t want = bridge.clan_want.load(), tag_now = want != UiBridge::kNoTag ? want : bridge.clan_now.load();
  std::string tag;
  if (tag_now != UiBridge::kNoTag) {
    for (uint32_t left = tag_now; left; left >>= 8) tag += char(left & 0xFF);
    if (!tag_read_) tag_ = tag, tag_read_ = true;
  }
  bool tag_done = false;
  form_.Text("tag", kLeft, 268, 124, "Clan tag", tag_, 3, "ABC", [](char ch) { return std::isalnum(static_cast<unsigned char>(ch)) != 0; }, false, &tag_done);
  if (form_.Button("set_tag", kLeft + 132, 291, 124, "Apply", tag_ == tag, 'c', 34) || (tag_done && tag_ != tag)) {
    uint32_t packed = 0;
    for (size_t i = 0; i < tag_.size(); ++i) packed |= uint32_t(uint8_t(tag_[i])) << (8 * i);
    bridge.clan_want = packed;
  }
  c.Fit(kLeft + 276, 276, w - 276, tag.empty() ? now : "[" + tag + "] " + now, 20, c.white);
  c.s.WriteWrapped(kLeft + 276, 302, w - 276, want != UiBridge::kNoTag ? "Waits until you are signed in to PS Restored." : tag.empty() ? "No tag now. Three letters or numbers." : "This is how others see you.", 14, want != UiBridge::kNoTag ? c.note : c.grey);

  // The names from before, and a name's key from another installation.
  float y = 342;
  c.Fit(kLeft, y, w, "Names on this PC", 15, c.grey);
  y += 21;
  int at = 0;
  for (const std::string& name : names_) {
    if (Same(name, now) || at == 4) continue;
    if (form_.Button("name" + std::to_string(at), kLeft + float(at % 2) * (half + 8), y + float(at / 2) * 38, half, name, name_changed_ || !import_.empty(), 'c', 34)) {
      // The search takes a moment: it is mostly done when the questions are answered.
      std::vector<install::FoundKey> soon;
      (void)install::FindKeys(name, soon);
      Question(name, "What do you want to do with this name?", {"Import", "Delete", "Cancel"}, [this, name](int button) {
        if (button == 0) {
          Question("Import " + name, "Play as " + name + ", with its own console.key? The game starts again then.", {"Yes", "No"}, [this, name](int yes) { if (yes == 0) import_ = name; });
        } else if (button == 1) {
          Question("Delete " + name, "Take " + name + " off this PC? Its console.key and its save are put away in the folder save-backups. Without them it cannot play on PS Restored.", {"Yes", "No"},
                   [this, name](int yes) {
                     if (yes != 0) return;
                     if (install::ForgetPlayer(name)) Note(name + " was deleted.");
                     else Note(name + " could not be deleted.", true);
                     names_ = install::KnownPlayers();
                   });
        }
      });
    }
    ++at;
  }
  if (!at) c.Fit(kLeft, y + 6, w, "No other name yet.", 16, c.white);
  y = 442;
  const std::string whose = clean.empty() ? now : clean;
  if (form_.Button("key", kLeft, y, w, "Bring " + whose + "'s console.key from another installation", name_changed_ || install::GetProgress().picking, 'c', 34)) {
    key_name_ = whose;
    install::KeyFor(whose);
    install::Browse(install::Pick::kKey, Window());
  }
  y = 500;
  if (form_.Button("stats", kLeft, y, w, MenuText("MENU_MP_STATS"), false, 'l', 36)) entry_ = "mp-stats", Close();
  if (form_.Button("unlocks", kLeft, y + 40, w, MenuText("MENU_MP_WNG"), false, 'l', 36)) entry_ = "mp-unlocks", Close();
  if (form_.Button("friends", kLeft, y + 80, w, "Friends", false, 'l', 36)) {
    Open(Page::kFriends);
    return;
  }
  constexpr float x = 640, pw = kRight - x, in = x + 16, iw = pw - 32;
  c.Panel(x, 130, pw, kBottom - 130, now.empty() ? "No name yet" : now);
  const std::vector<net::Player> mine = me_.Get();
  const auto own = std::ranges::find_if(mine, [&](const net::Player& p) { return Same(p.name, now); });
  if (own != mine.end() && !own->platform.empty()) {
    c.Fit(in, 146, iw, std::string("On PS Restored, ") + PlatformName(own->platform), 14, c.grey, 'r');
    (void)DrawRecord(c, in, 176, iw, *own, 11, 3);
  } else if (own != mine.end() && me_.busy()) {
    c.Fit(in, 180, iw, "Asking PS Restored for your record ...", 17, c.white);
    look::Progress(c.s, in, 210, iw, -1);
  } else {
    c.s.WriteWrapped(in, 180, iw, "PS Restored has no record under this name yet. It is there after your first match on one of their servers.", 17, c.white);
  }
  const bool live = rex::cvar::Query<bool>("user_live_signed_in");
  c.s.Box(in, 548, iw, 1, c.s.Color(255, 255, 255, 50));
  c.Fit(in, 556, 90, "Profile", 14, c.grey);
  c.Fit(in + 90, 556, iw - 90, rex::cvar::GetFlagByName("user_profile_xuid") + (live ? "" : "  (not signed in for online games)"), 15, c.white);
  c.Fit(in, 578, 90, "Saved in", 14, c.grey);
  const auto folder = install::GetLayout().user.u8string();
  c.Fit(in + 90, 578, iw - 90, std::string(folder.begin(), folder.end()), 15, c.white);
  c.s.WriteWrapped(in, 600, iw, "A new name that is set in the launcher takes over from this one.", 14, c.grey);
  const int key = form_.Keys({{menukeys::Confirm, "SELECT"}, {menukeys::Back, "BACK"}});
  if (key == 1) Back();
}

// ---- The game's files

void PcPages::DrawFiles(const Shown& c) {
  using install::Part;
  const install::Progress progress = install::GetProgress();
  if (progress.version != files_version_) {
    files_version_ = progress.version;
    (void)install::Overview(true);
  }
  const std::vector<Part>& parts = install::Overview();
  const int missing = FilesMissing();
  look::Title(c.s, "BAD COMPANY 2", "GAME FILES", 520);
  const bool all = missing == 0;
  constexpr float w = 640, px = kLeft + w + 24, pw = kRight - px;
  c.s.Box(kLeft, 126, w, 40, c.s.Color(0, 0, 0, 130));
  c.s.Box(kLeft, 126, 4, 40, all ? c.s.Color(130, 210, 100) : c.red);
  look::Words(c.s, kLeft + 18, 126, w - 30, 40,
              all           ? "Everything is installed: the campaign, multiplayer, Onslaught, Vietnam and the online servers."
              : missing < 0 ? "The game's own files are missing. Choose your European Limited Edition disc (ISO)."
              : missing == 1 ? "One file is missing for multiplayer and the online servers."
                             : std::to_string(missing) + " files are missing for multiplayer and the online servers.",
              all ? c.white : c.note, 'l', 17);
  const int count = int(parts.size());
  form_.Table("parts", kLeft, 176, w, float(count) * 40 + 2, count, part_row_, [&](int i, float x, float y, float rw, bool here, ImU32 ink) {
    const Part& part = parts[size_t(i)];
    const bool good = part.state == Part::kInstalled, extra = !part.required;
    const ImU32 light = good ? c.s.Color(130, 210, 100) : extra || part.state == Part::kIncluded ? c.s.Color(110, 110, 106) : c.red;
    c.s.Box(x + 14, y + 14, 10, 10, light);
    look::Words(c.s, x + 38, y, 300, 38, part.name, ink);
    look::Words(c.s, x + 340, y, 110, 38, part.required ? "REQUIRED" : part.id == Part::kMaps ? "EXTRA" : "NOT NEEDED", here ? ink : c.grey, 'l', 14);
    const char* state = good ? "INSTALLED" : part.state == Part::kIncluded ? "IN UPDATE 3" : part.state == Part::kWrong ? "WRONG FILE" : extra ? "-" : "MISSING";
    look::Words(c.s, x + rw - 170, y, 156, 38, state, here ? ink : good ? c.s.Color(150, 214, 120) : extra ? c.grey : c.red, 'r', 16);
  }, false, 40);

  // What the chosen one is.
  if (count) {
    const Part& part = parts[size_t(std::clamp(part_row_, 0, count - 1))];
    c.Panel(px, 126, pw, 330, part.name);
    float y = 170;
    y += c.s.WriteWrapped(px + 16, y, pw - 32, part.about, 18, c.white) + 14;
    if (part.state != Part::kInstalled && part.state != Part::kIncluded) {
      c.Fit(px + 16, y, pw - 32, "WHAT TO LOOK FOR", 14, c.orange);
      y += 22;
      y += c.s.WriteWrapped(px + 16, y, pw - 32, part.source, 17, c.white) + 12;
    }
    if (!part.detail.empty()) c.s.WriteWrapped(px + 16, y, pw - 32, part.detail, 15, part.state == Part::kWrong ? c.red : c.grey);
    if (part.id == Part::kMaps && part.state == Part::kInstalled && !progress.running &&
        form_.Button("remove_maps", px + 16, 408, pw - 32, "Remove the map packs", progress.picking, 'c', 34)) {
      Question("Remove the map packs?", "Their maps are deleted from the game's folder. The game's own maps stay, and what you installed them from stays too.", {"Yes", "No"},
               [](int button) { if (button == 0) install::RemoveMapPacks(); });
    }
  }

  // Choosing files, or how far they are.
  float y = 466;
  if (progress.running) {
    c.s.Box(kLeft, y, w, 96, c.s.Color(0, 0, 0, 130));
    c.Fit(kLeft + 18, y + 12, w - 120, progress.text, 18, c.white);
    if (progress.part >= 0) c.Fit(kLeft + 18, y + 12, w - 36, std::to_string(int(progress.part * 100)) + "%", 18, c.orange, 'r');
    look::Progress(c.s, kLeft + 18, y + 46, w - 36, float(progress.part));
    if (form_.Button("cancel", kLeft + w - 178, y + 60, 160, "Cancel", false, 'c', 28)) install::Cancel();
  } else {
    const bool off = progress.picking;
    constexpr float half = (w - 8) * 0.5f;
    if (form_.Button("iso", kLeft, y, half, "Choose the game's ISO", off, 'c', 42)) install::Browse(install::Pick::kDisc, Window());
    if (form_.Button("dlc", kLeft + half + 8, y, half, "Choose DLC and update files", off, 'c', 42)) install::Browse(install::Pick::kFiles, Window());
    if (form_.Button("folder", kLeft, y + 48, w, "Choose a folder with any of them", off, 'c', 36)) install::Browse(install::Pick::kFolder, Window());
    y += 92;
    if (progress.finished) c.s.WriteWrapped(kLeft, y, w, progress.result, 17, progress.failed ? c.red : c.note);
    else c.s.WriteWrapped(kLeft, y, w, "Archives (zip, 7z, rar), Xbox 360 packages, unpacked folders and single files all work. The game finds out by itself what is in them. Your originals stay as they are.", 16, c.grey);
  }
  if (progress.restart && !progress.running) {
    c.s.WriteWrapped(px, 470, pw, only_files_ ? "The game can start now." : "What was installed is used after a restart.", 18, c.note);
    if (missing >= 0 && form_.Button("restart", px, 514, pw, only_files_ ? "Start the game" : "Restart the game now", false, 'c', 42)) install::Restart();
  }
  // Given away without the game's code (bfbc2_starter.cpp): an update with a program of its own goes through the starter,
  // which builds it in.
  if (install::HasStarter() && !progress.running && !progress.restart) {
    c.s.WriteWrapped(px, 470, pw, "Title Update 6, Multiplayer Update 3 and the plugin have to be built into the game. The game closes for that.", 16, c.grey);
    // Nothing is missing: only for whoever has just put something new there.
    if (form_.Button("starter", px, 520, pw, "Add them to the game", progress.picking, 'c', 42, all)) {
      const auto add = [] {
        if (install::OpenStarter()) rex::app::RequestShutdown(0);
      };
      if (all) {
        Question("Did you add something new?", "Everything that the game needs is built in already. Only choose Yes when you have added new files to the game since then: it closes and builds them in, which takes a while.",
                 {"Yes", "No"}, [add](int button) { if (button == 0) add(); });
      } else {
        add();
      }
    }
  }
  const int key = form_.Keys({{menukeys::Confirm, "SELECT"}, {menukeys::Back, only_files_ ? "QUIT" : "BACK"}});
  if (key == 1) Back();
}

// ---- Quit?

void PcPages::DrawQuit(ImGuiIO& io, const Shown& c) {
  const bool server = host::Server().running;
  const float w = 480, h = server ? 180.f : 146.f, x = 640 - w * 0.5f, y = 360 - h * 0.5f;
  c.s.list->AddRectFilled(ImVec2(0, 0), io.DisplaySize, c.s.Color(0, 0, 0, 150));
  c.s.Box(x, y, w, h, c.s.Color(16, 16, 16, 250));
  c.s.Box(x, y, w, 3, c.orange);
  c.Fit(x + 26, y + 24, w - 52, "DO YOU WANT TO QUIT?", 26, c.white, 'c');
  float by = y + 76;
  if (server) {
    c.s.WriteWrapped(x + 26, by, w - 52, "Your server in the background stops too.", 16, c.grey);
    by += 34;
  }
  const float half = (w - 60) * 0.5f;
  if (form_.Button("yes", x + 26, by, half, "Yes  [" + menukeys::Label(menukeys::Yes) + "]", false, 'c', 42)) rex::app::RequestShutdown(0);
  if (form_.Button("no", x + 34 + half, by, half, "No  [" + menukeys::Label(menukeys::No) + "]", false, 'c', 42)) Close();
  if (form_.on() && menukeys::Pressed(menukeys::Yes)) rex::app::RequestShutdown(0);
  if (form_.on() && menukeys::Pressed(menukeys::No)) Close();
}

}  // namespace bfbc2
