#include "bfbc2_pc_pages.h"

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
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <utility>

#include <imgui_internal.h>
#include <rex/app/app.h>
#include <rex/cvar.h>
#include <rex/logging.h>

#include "bfbc2_game_font.h"
#include "bfbc2_game_images.h"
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

// The modes of the host page's list, by the words the levels' labels start with.
struct Kind {
  const char *name, *mode, *map;
};
constexpr Kind kKinds[] = {{"All", "", ""},
                           {"Conquest", "Conquest", ""},
                           {"Rush", "Rush", ""},
                           {"Squad rush", "Squad Rush", ""},
                           {"Squad deathmatch", "Squad Deathmatch", ""},
                           {"Onslaught", "Onslaught", ""},
                           {"Vietnam", "", "Vietnam"}};

// "Conquest - Vietnam / Hill 137": the mode and the map of a level's label.
std::pair<std::string, std::string> Parts(const std::string& label) {
  const size_t at = label.find(" - ");
  if (at == std::string::npos) return {std::string(), label};
  return {label.substr(0, at), label.substr(at + 3)};
}

}  // namespace

// ---- Opening, and what goes on behind a page

void PcPages::Open(Page page) {
  if (page == page_) return;
  page_ = page;
  leaving_ = 0;
  fade_ = 0;
  note_.clear();
  form_.Reset();
  switch (page) {
    case Page::kServers:
      form_.Reset(tab_ ? "matches" : "servers");
      asked_ = -100;
      break;
    case Page::kHost:
      if (!plan_read_) plan_ = host::Load(host::PlanFile()), plan_read_ = true;
      port_text_ = std::to_string(plan_.port);
      form_.Reset("where_runs");
      break;
    case Page::kFriends:
      form_.Reset("friends");
      friends_.Refresh(false);
      break;
    case Page::kProfile:
      name_ = rex::cvar::GetFlagByName("user_profile_name");
      name_changed_ = false;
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

void PcPages::OpenOnslaught() {
  Open(Page::kHost);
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
}

void PcPages::Close() {
  page_ = Page::kNone;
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

void PcPages::JoinMatch(const std::string& address, int port, const std::string& map, const std::string& sky, const std::string& name) {
  join_server_.clear();
  join_address_ = address + ":" + std::to_string(port);
  join_map_ = map;
  join_sky_ = sky;
  join_name_ = name;
  join_at_ = ImGui::GetTime();
  Note("Joining " + name + " ...");
}

void PcPages::JoinPsRestored(const std::string& server) {
  join_address_.clear();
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
  host::UpdateSky(phase == 2, in_menu);
  if (page_ == Page::kServers || page_ == Page::kFriends) feed_.Refresh(10);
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
      std::string name = names.substr(from, to - from);
      from = to + 1;
      if (name.empty() || Same(name, me)) continue;
      friends_.Seen(name, playing_on_);
      now_there.push_back(std::move(name));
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
    } else if (in_menu && online_.JoinServer(join_address_, join_map_)) {
      host::WantSky(join_sky_);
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
  form_.Begin(s, io, interactive && leaving_ == 0);
  switch (page_) {
    case Page::kServers: DrawServers(c); break;
    case Page::kHost: DrawHost(c); break;
    case Page::kFriends: DrawFriends(c); break;
    case Page::kProfile: DrawProfile(c); break;
    case Page::kFiles: DrawFiles(c); break;
    case Page::kCredits: DrawCredits(c); break;
    default: break;
  }
  constexpr const char* kPlaces[] = {"", "servers", "host", "friends", "profile", "files", "", "credits"};
  look::Hint(s, "", MenuHint(std::string(kPlaces[size_t(page_)]) + "/" + form_.pointed()));
  if (!note_.empty() && (ImGui::GetTime() - note_at_ < 9 || !join_address_.empty() || !join_server_.empty())) {
    c.Fit(kLeft + 420, 84, kFull - 420, note_, 18, note_bad_ ? c.red : c.note, 'r');
  }
  form_.End();
  if (form_.back()) Back();
  ImGui::End();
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
    if (form_.on() && !form_.typing() && Pressed({ImGuiKey_Q, ImGuiKey_E}, false)) tab_ = 1 - tab_, bridge.sound = kSoundTab;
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
  c.Fit(rx, y + 26, rw, s.mode + (s.hardcore ? ", hardcore" : "") + (s.map.starts_with("NAM_") ? ", Vietnam" : ""), 17, c.white);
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
    if (size_t(team) <= s.tickets.size()) c.Fit(tx, ty, tw, std::to_string(s.tickets[size_t(team - 1)]) + (counts ? " tickets" : " points"), 14, c.white, 'r');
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
  const int key = form_.Keys({{ImGuiKey_Enter, "ENTER", "JOIN", !all.empty()},
                              {ImGuiKey_R, "R", "REFRESH"},
                              {ImGuiKey_F, "F", hide_empty_ ? "SHOW EMPTY ONES" : "HIDE EMPTY ONES"},
                              {ImGuiKey_Escape, "ESC", "BACK"}});
  c.Fit(px, 130, kRight - px, std::to_string(total) + " SERVERS   " + std::to_string(players) + " PLAYERS", 17, c.grey, 'r');
  if (key == 1) bridge.browse_refresh = true, feed_.Refresh(0);
  if (key == 2) hide_empty_ = !hide_empty_;
  if (key == 3) Back();
  if ((chosen >= 0 || key == 0) && !all.empty() && join_server_.empty()) JoinPsRestored(all[size_t(chosen >= 0 ? chosen : row_)].name);
}

void PcPages::DrawMatches(const Shown& c, float top) {
  constexpr float w = 782;
  const double now = ImGui::GetTime();
  if (now - asked_ > 20) {
    asked_ = now;
    matches_.Refresh();
  }
  constexpr struct {
    const char* name;
    float x, w;
    char align;
  } columns[] = {{"SERVER", 14, 280, 'l'}, {"MAP", 304, 180, 'l'}, {"MODE", 492, 110, 'l'}, {"PING", 610, 60, 'r'}, {"PLAYERS", 684, 84, 'r'}};
  for (const auto& column : columns) c.Fit(kLeft + column.x, top, column.w, column.name, 14, c.grey, column.align);
  std::string note;
  const std::vector<net::Match> list = matches_.Get(note);
  const auto mode_of = [&](const net::Match& m) {
    for (const PrivateLevel& level : online_.private_levels()) {
      if (level.id == m.map) return Parts(level.label).first;
    }
    return m.mode;
  };
  const float rows = top + 24;
  const int chosen = form_.Table("matches", kLeft, rows, w, kBottom - rows - (note.empty() ? 0 : 30), int(list.size()), match_row_,
                                 [&](int i, float x, float y, float, bool, ImU32 ink) {
    const net::Match& m = list[size_t(i)];
    look::Words(c.s, x + 14, y, 280, look::kPlate, m.name.empty() ? m.address : m.name, ink);
    look::Words(c.s, x + 304, y, 180, look::kPlate, MapName(m.map), ink);
    look::Words(c.s, x + 492, y, 110, look::kPlate, mode_of(m), ink);
    look::Words(c.s, x + 610, y, 60, look::kPlate, m.ping < 0 ? "-" : std::to_string(m.ping), ink, 'r');
    look::Words(c.s, x + 684, y, 84, look::kPlate, m.players < 0 ? "?" : std::to_string(m.players) + " / " + std::to_string(m.most), ink, 'r');
  });
  if (list.empty()) {
    c.s.WriteWrapped(kLeft + 14, rows + 14, w - 28,
                     matches_.busy() ? "Looking for matches on your network and on the internet ..."
                                     : "No player hosts a match now. Host one yourself: it is shown here for everybody who can reach it.",
                     19, c.white);
    if (matches_.busy()) look::Progress(c.s, kLeft + 14, rows + 72, 300, -1);
  } else {
    const net::Match& m = list[size_t(match_row_)];
    std::vector<std::string> lines = {m.lan ? "On your own network" : "On the internet", m.address + ":" + std::to_string(m.port)};
    if (m.ping < 0) lines.push_back("It did not answer: its owner's router may not let others in.");
    for (const host::Sky& sky : host::Skies()) {
      if (m.sky == sky.id) lines.push_back(std::string("Time of day: ") + sky.name);
    }
    DrawServerPanel(c, top, m.name.empty() ? m.address : m.name, MapName(m.map), Picture(m.map), mode_of(m), m.players, m.most, lines);
  }
  if (!note.empty()) c.Fit(kLeft, kBottom - 22, w, note, 16, c.note);
  const int key = form_.Keys({{ImGuiKey_Enter, "ENTER", "JOIN", !list.empty()},
                              {ImGuiKey_R, "R", "REFRESH"},
                              {ImGuiKey_H, "H", "HOST GAME"},
                              {ImGuiKey_Escape, "ESC", "BACK"}});
  if (key == 1) asked_ = now, matches_.Refresh();
  if (key == 3) Back();
  if ((chosen >= 0 || key == 0) && !list.empty() && join_address_.empty()) {
    const net::Match& m = list[size_t(chosen >= 0 ? chosen : match_row_)];
    JoinMatch(m.address, m.port, m.map, m.sky, m.name.empty() ? m.address : m.name);
  }
  if (key == 2) {
    if (GetUiBridge().browser_up.load()) GetUiBridge().browse_back = true;
    Open(Page::kHost);
  }
}

// ---- Hosting

void PcPages::DrawHost(const Shown& c) {
  host::Plan& p = plan_;
  look::Title(c.s, MenuText("MAINMENU_MP"), "HOST GAME", 520);
  constexpr float x = kLeft, w = 520;
  const host::ServerState& server = host::Server();
  float y = 124;
  const auto value = [&](const char* id, const char* name, const std::string& text) {
    const int by = form_.Value(id, x, y, w, name, text);
    y += look::kRow;
    return by;
  };
  form_.Text("name", x, y, 336, "Name of the server", p.name, 40, "BC2 Server");
  if (form_.Text("port", x + 346, y, w - 346, "Port (UDP)", port_text_, 5, "19567", Digit)) {
    if (const int port = std::atoi(port_text_.c_str()); port >= 1024 && port < 65536) p.port = port;
  }
  const bool port_good = std::atoi(port_text_.c_str()) == p.port;
  y += 66;
  if (value("where_runs", "Runs", p.dedicated ? "In the background" : "In this game")) {
    p.dedicated = !p.dedicated;
    if (p.dedicated && p.where == host::Where::kThisPc) p.where = host::Where::kLan;
  }
  constexpr const char* kWhere[] = {"Only me", "My network", "The internet's list"};
  if (const int by = value("where", "Who can join", kWhere[int(p.where)])) {
    const int least = p.dedicated ? 1 : 0, n = 3 - least;
    p.where = static_cast<host::Where>(least + (int(p.where) - least + by + n) % n);
  }
  if (const int by = value("players", "Players at most", std::to_string(p.players))) p.players = StepOf({2, 4, 8, 12, 16, 20, 24}, p.players, by);
  if (const int by = value("first", "Round starts with", p.start == 1 ? "1 player" : std::to_string(p.start) + " players")) p.start = std::clamp(p.start + by, 1, p.players);
  p.start = std::min(p.start, p.players);
  if (const int by = value("tickets", "Round length (tickets)", std::to_string(p.tickets) + "%")) {
    p.tickets = StepOf({25, 50, 75, 100, 125, 150, 200, 300, 400, 500, 1000}, p.tickets, by);
  }
  if (const int by = value("rate", "Updates a second", p.rate ? std::to_string(p.rate) : "Game's own")) p.rate = StepOf({0, 10, 15, 20, 30}, p.rate, by);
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
  rule("destruction", "Destruction", p.destruction);
  rule("unlocks", "Everything unlocked", p.unlocks);
  rule("spotting", "Spotting while aiming", p.spotting);
  if (const int by = value("kicks", "Kick after team kills", p.kicks ? std::to_string(p.kicks) : "Game's own")) p.kicks = StepOf({0, 2, 3, 5, 10, 20}, p.kicks, by);

  // The maps, played in turn.
  constexpr float mx = 616, mw = kRight - mx;
  const auto& levels = online_.private_levels();
  if (const int by = form_.Value("kind", mx, 124, mw, "Maps", kKinds[map_kind_].name)) {
    const int n = int(std::size(kKinds));
    map_kind_ = (map_kind_ + by + n) % n;
    map_row_ = 0;
  }
  std::vector<const PrivateLevel*> shown;
  for (const PrivateLevel& level : levels) {
    const auto [mode, map] = Parts(level.label);
    if ((!*kKinds[map_kind_].mode || mode == kKinds[map_kind_].mode) && map.starts_with(kKinds[map_kind_].map)) shown.push_back(&level);
  }
  const bool running = server.running;
  const float maps_end = running ? 408.f : 500.f;
  const int chosen = form_.Table("maps", mx, 162, mw - 10, maps_end - 162, int(shown.size()), map_row_, [&](int i, float rx, float ry, float rw, bool here, ImU32 ink) {
    const PrivateLevel& level = *shown[size_t(i)];
    const auto [mode, map] = Parts(level.label);
    const auto at = std::ranges::find(p.maps, level.id);
    look::Tick(c.s, rx + 10, ry + 7, at != p.maps.end(), here);
    if (at != p.maps.end()) look::Words(c.s, rx + 34, ry, 26, look::kPlate, std::to_string(at - p.maps.begin() + 1), here ? ink : c.orange, 'c', 15);
    look::Words(c.s, rx + 66, ry, rw - 236, look::kPlate, map, ink);
    look::Words(c.s, rx + rw - 164, ry, 150, look::kPlate, mode, here ? ink : c.grey, 'r', 16);
  }, true);
  if (chosen >= 0) {
    const std::string& id = shown[size_t(chosen)]->id;
    const auto coop = [](const std::string& map) { return map.starts_with("ONS_"); };
    if (const auto at = std::ranges::find(p.maps, id); at != p.maps.end()) {
      p.maps.erase(at);
    } else {
      // Onslaught is a game of its own: it cannot take turns with the others.
      if (!p.maps.empty() && coop(p.maps.front()) != coop(id)) p.maps.clear();
      if (p.maps.size() < 32) p.maps.push_back(id);
    }
  }
  y = maps_end + 8;
  if (levels.empty()) {
    c.s.WriteWrapped(mx, 176, mw, "The maps are there when Multiplayer Update 3 is installed. The page \"Game files\" shows what is missing.", 18, c.white);
  }
  std::string turn;
  for (const std::string& id : p.maps) turn += (turn.empty() ? "" : ", ") + MapName(id);
  c.Fit(mx, y, mw, p.maps.empty() ? "Choose at least one map." : p.maps.size() == 1 ? "Played again and again: " + turn : "In turn: " + turn, 16, p.maps.empty() ? c.note : c.grey);
  y += 30;
  if (running) {
    c.s.Box(mx, y, mw, 78, c.s.Color(0, 0, 0, 130));
    c.s.Box(mx, y, 4, 78, c.orange);
    c.Fit(mx + 18, y + 8, mw - 36, Upper(server.plan.name) + (server.state == "playing" ? "  IS RUNNING" : "  IS STARTING"), 20, c.orange);
    c.Fit(mx + 18, y + 36, mw - 36, "Map: " + (server.map.empty() ? "-" : MapName(server.map)) + "     Players: " + std::to_string(server.players) + " of " +
                                        std::to_string(server.plan.players) + "     Port: " + std::to_string(server.plan.port), 17, c.white);
    if (server.state != "playing") look::Progress(c.s, mx + 18, y + 64, mw - 36, -1);
    y += 86;
  }
  const bool ready = online_.PrivateReady();
  const bool can = !p.maps.empty() && port_good && !levels.empty() && (p.dedicated ? !running : ready);
  constexpr float half = (mw - 8) * 0.5f;
  if (running) {
    if (form_.Button("join_own", mx, y, half, "Join your server", !ready || server.state != "playing", 'c', 40)) {
      JoinMatch("127.0.0.1", server.plan.port, server.map, server.plan.sky, server.plan.name);
    }
    if (form_.Button("stop", mx + half + 8, y, half, "Stop your server", false, 'c', 40)) {
      host::StopServer();
      Note("Your server stops.");
    }
    y += 48;
  }
  if (form_.Button("start", mx, y, mw, p.dedicated ? running ? "The server is running" : "Start the server" : "Start the match", !can, 'c', 40)) {
    host::Save(host::PlanFile(), p);
    if (p.dedicated) {
      std::string error;
      if (host::StartServer(p, error)) Note("Your server starts. It is ready in a moment.");
      else Note(error, true);
    } else if (online_.HostMatch(p)) {
      host::WantSky(p.sky);
      Close();
    } else {
      Note("The game's main menu is not ready yet.", true);
    }
  }
  if (!port_good) c.Fit(x + 346, 184, w - 346, "1024 to 65535", 13, c.red);
  const int key = form_.Keys({{ImGuiKey_Enter, "ENTER", "SELECT"}, {ImGuiKey_C, "C", "CLEAR THE MAPS", !p.maps.empty()}, {ImGuiKey_Escape, "ESC", "BACK"}});
  if (key == 1) p.maps.clear();
  if (key == 2) Back();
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
    const net::Player& f = list[size_t(i)];
    constexpr float h = kHeight - 2;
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
  if (form_.Button("lobby", sx, 598, sw, "The game's own lobby", !has_entry || !has_entry("mp-custom"), 'c', 38)) {
    entry_ = "mp-custom";
    Close();
    return;
  }
  const int key = form_.Keys({{ImGuiKey_Enter, "ENTER", "JOIN", can},
                              {ImGuiKey_Delete, "DEL", "REMOVE", f != nullptr},
                              {ImGuiKey_R, "R", busy ? "ASKING ..." : "REFRESH"},
                              {ImGuiKey_Escape, "ESC", "BACK"}});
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
  const int key = form_.Keys({{ImGuiKey_Enter, "ENTER", "OPEN ITS PAGE"}, {ImGuiKey_Escape, "ESC", "BACK"}});
  if (key == 1) Back();
}

void PcPages::DrawProfile(const Shown& c) {
  look::Title(c.s, "BAD COMPANY 2", "MY PROFILE", 520);
  constexpr float w = 520;
  const std::string now = rex::cvar::GetFlagByName("user_profile_name");
  bool done = false;
  if (form_.Text("name", kLeft, 130, w, "Player name", name_, 15, "Your name", NameChar, false, &done)) name_changed_ = false;
  const std::string clean = install::CleanPlayerName(name_);
  const bool can = !clean.empty() && clean != now && !name_changed_;
  c.s.WriteWrapped(kLeft, 196, w, "Up to 15 letters, numbers, spaces, - and _. Your campaign and settings stay with the profile. PS Restored keeps a player by the name and this PC's key: a new name starts there as a new player, and an earlier one stays yours.", 16, c.grey);
  if (form_.Button("save", kLeft, 256, 256, "Save the name", !can, 'c', 38) || (done && can)) {
    if (install::ChooseName(clean, rex::cvar::GetFlagByName("user_profile_given"))) {
      name_ = clean;
      name_changed_ = true;
      form_.Choose("restart");
    } else {
      Note("The name could not be saved.", true);
    }
  }
  if (name_changed_) {
    c.s.WriteWrapped(kLeft, 306, w, "Saved. The game and the online servers use the new name after a restart.", 18, c.note);
    if (form_.Button("restart", kLeft + 264, 256, 256, "Restart the game now", false, 'c', 38)) rex::app::RequestRestart();
  }
  if (const int taken = install::KeyTaken()) {
    if (taken > 0) {
      name_changed_ = true;
      form_.Choose("restart");
    } else {
      Note("That file is not a console.key.", true);
    }
  }
  float y = 352;
  if (form_.Button("stats", kLeft, y, w, MenuText("MENU_MP_STATS"), false, 'l', 36)) entry_ = "mp-stats", Close();
  if (form_.Button("unlocks", kLeft, y + 40, w, MenuText("MENU_MP_WNG"), false, 'l', 36)) entry_ = "mp-unlocks", Close();
  if (form_.Button("friends", kLeft, y + 80, w, "Friends", false, 'l', 36)) {
    Open(Page::kFriends);
    return;
  }
  // The names from before, and a name's key from another installation.
  y += 124;
  static const std::vector<std::string> kNames = install::KnownPlayers();
  c.Fit(kLeft, y, w, "Names on this PC", 15, c.grey);
  y += 22;
  int at = 0;
  for (const std::string& name : kNames) {
    if (name == now || at == 4) continue;
    const float px = kLeft + float(at % 2) * 264, py = y + float(at / 2) * 40;
    if (form_.Button("name" + std::to_string(at), px, py, 256, name, name_changed_, 'c', 34) &&
        install::ChooseName(name, rex::cvar::GetFlagByName("user_profile_given"))) {
      name_ = name;
      name_changed_ = true;
      form_.Choose("restart");
    }
    ++at;
  }
  if (!at) c.s.WriteWrapped(kLeft, y, w, "No other name yet.", 16, c.white);
  y += at ? float((at + 1) / 2) * 40 + 6 : 34;
  if (form_.Button("key", kLeft, y, w, "Bring this name's console.key from another installation", name_changed_ || install::GetProgress().picking, 'c', 34)) {
    install::Browse(install::Pick::kKey, Window());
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
  const int key = form_.Keys({{ImGuiKey_Enter, "ENTER", "SELECT"}, {ImGuiKey_Escape, "ESC", "BACK"}});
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
    look::Words(c.s, x + 340, y, 110, 38, part.required ? "REQUIRED" : "NOT NEEDED", here ? ink : c.grey, 'l', 14);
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
    if (missing >= 0 && form_.Button("restart", px, 514, pw, only_files_ ? "Start the game" : "Restart the game now", false, 'c', 42)) rex::app::RequestRestart();
  }
  // Given away without the game's code (bfbc2_starter.cpp): an update with a program of its own goes through the starter,
  // which builds it in.
  if (install::HasStarter() && !progress.running && !progress.restart) {
    c.s.WriteWrapped(px, 470, pw, "Title Update 6, Multiplayer Update 3 and the plugin have to be built into the game. The game closes for that.", 16, c.grey);
    if (form_.Button("starter", px, 520, pw, "Add them to the game", progress.picking, 'c', 42) && install::OpenStarter()) rex::app::RequestShutdown(0);
  }
  const int key = form_.Keys({{ImGuiKey_Enter, "ENTER", "SELECT"}, {ImGuiKey_Escape, "ESC", only_files_ ? "QUIT" : "BACK"}});
  if (key == 1) Back();
}

// ---- Quit?

void PcPages::DrawQuit(ImGuiIO& io, const Shown& c) {
  const bool server = host::Server().running;
  const float w = 480, h = server ? 228.f : 146.f, x = 640 - w * 0.5f, y = 360 - h * 0.5f;
  c.s.list->AddRectFilled(ImVec2(0, 0), io.DisplaySize, c.s.Color(0, 0, 0, 150));
  c.s.Box(x, y, w, h, c.s.Color(16, 16, 16, 250));
  c.s.Box(x, y, w, 3, c.orange);
  c.Fit(x + 26, y + 24, w - 52, "DO YOU WANT TO QUIT?", 26, c.white, 'c');
  float by = y + 76;
  if (server) {
    c.s.WriteWrapped(x + 26, by, w - 52, "Your server in the background keeps running.", 16, c.grey);
    by += 34;
  }
  const float half = (w - 60) * 0.5f;
  if (form_.Button("yes", x + 26, by, half, "Yes", false, 'c', 42)) rex::app::RequestShutdown(0);
  if (form_.Button("no", x + 34 + half, by, half, "No", false, 'c', 42)) Close();
  if (server && form_.Button("both", x + 26, by + 50, w - 52, "Yes, and stop the server", false, 'c', 42)) {
    host::StopServer();
    rex::app::RequestShutdown(0);
  }
  if (form_.on() && Pressed({ImGuiKey_Y, ImGuiKey_J}, false)) rex::app::RequestShutdown(0);
  if (form_.on() && Pressed({ImGuiKey_N}, false)) Close();
}

}  // namespace bfbc2
