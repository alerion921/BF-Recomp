#include "bfbc2_start_menu.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <string_view>
#include <utility>

#include <imgui_internal.h>
#include <rex/cvar.h>
#include <rex/gpu/graphics_system.h>
#include <rex/logging.h>

#ifdef BFBC2_HAS_NATIVE_X_RENDERER
#include <native_x_renderer/native_x_renderer.h>
#endif

#include "bfbc2_bink.h"
#include "bfbc2_game_font.h"
#include "bfbc2_game_text.h"
#include "bfbc2_hud_view.h"
#include "bfbc2_keybinds.h"
#include "bfbc2_menu_stage.h"
#include "bfbc2_settings_dialog.h"
#include "bfbc2_ui_bridge.h"

namespace bfbc2 {
namespace {

double Seconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

const char* PartOf(std::string_view heading) {
  if (heading == "MAINMENU_SP") return "sp";
  if (heading == "MAINMENU_MP" || heading == "MAINMENU_COOP" || heading == "MAINMENU_NAM") return "mp";
  if (heading == "MAINMENU_EXTRAS") return "extras";
  return "main";
}

// Shown while the game loads; its own list replaces it.
struct Known {
  const char *heading, *name, *id;
};
constexpr Known kKnown[] = {
    {"MAINMENU_SP", "MENU_SP_NEW_GAME", "sp-startnewgame"},
    {"MAINMENU_SP", "MENU_SP_MY_CAMPAIGN", "sp-mycampaign"},
    {"MAINMENU_SP", "MENU_SP_COLLECTIBLES", "sp-collectibles"},
    {"MAINMENU_MP", "MENU_MP_PLAY_NOW", "mp-quickmatch"},
    {"MAINMENU_MP", "MENU_MP_PLAY_WITH_FRIEND", "mp-custom"},
    {"MAINMENU_MP", "MENU_MP_WNG", "mp-unlocks"},
    {"MAINMENU_MP", "MENU_MP_STATS", "mp-stats"},
    {"MAINMENU_MP", "MENU_MP_LEADERBOARDS", "mp-leaderboards"},
};

float GraphicsProgress() {
#ifdef BFBC2_HAS_NATIVE_X_RENDERER
  const auto* graphics = REX_GRAPHICS();
  if (graphics && graphics->GetDriverName() == "native") return native_x_renderer::LoadingProgress();
#endif
  return 1.0f;
}

// The key that opens the in-game menu, on foot or in a vehicle.
bool MenuKeyPressed() {
  const std::string pressed = PressedKeyName(false);
  if (pressed.empty()) return false;
  for (const char* row : {"keybind_start", "bfbc2_vkey_menu"}) {
    const auto keys = keybinds::BoundKeys(row);
    if (std::ranges::find(keys, pressed) != keys.end()) return true;
  }
  return false;
}

}  // namespace

// ---- The backgrounds

MenuBackdrop::~MenuBackdrop() {
  {
    std::lock_guard lock(mutex_);
    stop_ = true;
  }
  wake_.notify_all();
  if (thread_.joinable()) thread_.join();
}

void MenuBackdrop::Start(const std::filesystem::path& game_root) {
  if (thread_.joinable()) return;
  folder_ = game_root / "Output" / "xenon" / "movies" / "introtransitions";
  thread_ = std::thread([this] { Run(); });
}

void MenuBackdrop::Show(const char* part) {
  std::lock_guard lock(mutex_);
  if (wanted_ == part) return;
  wanted_ = part;
  wake_.notify_all();
}

// One clip; ends when another part is wanted (a loop) or at its last frame. False when it cannot be read.
bool MenuBackdrop::Play(const std::string& file, bool loop, const std::string& part) {
  std::ifstream in(folder_ / file, std::ios::binary);
  std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), {});
  BinkVideo video;
  if (data.empty() || !video.Open(std::move(data))) return false;
  const auto frame = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
      std::chrono::duration<double>(1.0 / std::clamp(video.rate(), 5.0, 60.0)));
  auto next = std::chrono::steady_clock::now();
  bool any = false;
  while (true) {
    if (!video.Decode()) {
      if (!loop || !any) return any;
      video.Rewind();
      if (!video.Decode()) return any;
    }
    any = true;
    decoding_.resize(size_t(video.width()) * size_t(video.height()) * 4);
    video.Rgba(decoding_.data());
    std::unique_lock lock(mutex_);
    picture_.swap(decoding_);
    width_ = video.width();
    height_ = video.height();
    ++version_;
    // Not drawn for a while: rest until it is.
    wake_.wait(lock, [this] { return stop_ || drawn_ < 0 || Seconds() - drawn_ < 0.5; });
    next = std::max(next + frame, std::chrono::steady_clock::now() - frame);
    wake_.wait_until(lock, next, [&] { return stop_ || (loop && wanted_ != part); });
    if (stop_ || (loop && wanted_ != part)) return true;
  }
}

void MenuBackdrop::Run() {
  std::string current;
  while (true) {
    std::string part;
    {
      std::lock_guard lock(mutex_);
      if (stop_) return;
      part = wanted_;
    }
    // The game has clips from the main menu to each part and back.
    if (current == "main" && part != "main") Play("main_" + part + "_transition_bink.res", false, part);
    else if (!current.empty() && part == "main" && current != part) Play(current + "_main_transition_bink.res", false, part);
    if (!Play(part + "_from_memory.res", true, part)) {
      std::unique_lock lock(mutex_);
      if (part == "main") {
        REXLOG_WARN("[StartMenu] the game's menu background {} could not be read", (folder_ / "main_from_memory.res").string());
        return;
      }
      wanted_ = "main";
    }
    current = part;
  }
}

bool MenuBackdrop::Draw(ImDrawList* list, ImVec2 size, float alpha) {
  {
    std::lock_guard lock(mutex_);
    drawn_ = Seconds();
    if (version_ && version_ != shown_) {
      if (!texture_) {
        // Lives for the rest of the run, as ImGui and the renderer keep it in their lists.
        texture_ = IM_NEW(ImTextureData)();
        texture_->Create(ImTextureFormat_RGBA32, width_, height_);
        texture_->UseColors = true;
        ImGui::RegisterUserTexture(texture_);
      }
      if (texture_->Width == width_ && texture_->Height == height_ && texture_->Pixels) {
        const bool first = shown_ == 0;
        std::memcpy(texture_->Pixels, picture_.data(), picture_.size());
        if (!first) ImTextureDataQueueUpload(texture_, 0, 0, width_, height_);
      }
      shown_ = version_;
    }
  }
  wake_.notify_all();
  if (!texture_) return false;
  // Over the whole screen, cut at the sides or the top and bottom.
  const float scale = std::max(size.x / float(texture_->Width), size.y / float(texture_->Height));
  const ImVec2 half(texture_->Width * scale * 0.5f, texture_->Height * scale * 0.5f);
  list->AddImage(texture_->GetTexRef(), ImVec2(size.x * 0.5f - half.x, size.y * 0.5f - half.y),
                 ImVec2(size.x * 0.5f + half.x, size.y * 0.5f + half.y), ImVec2(0, 0), ImVec2(1, 1),
                 IM_COL32(255, 255, 255, int(255 * alpha)));
  return true;
}

// ---- The menu

void StartMenu::Start(const std::filesystem::path& game_root, bool from_start) {
  backdrop_.Start(game_root);
  news_.Start();
  loading_ = visible_ = from_start;
  started_ = Seconds();
  Build(false, false);
}

void StartMenu::Build(bool from_game, bool hosting) {
  const std::string key = headings_.empty() ? std::string() : headings_[size_t(heading_)].key;
  const Entry before = headings_.empty() || entry_ < 0 ? Entry{} : headings_[size_t(heading_)].entries[size_t(entry_)];
  headings_.clear();
  const auto add = [&](std::string_view heading, std::string_view name, std::string_view entry_id, int column, int row) {
    // The options are our own page and the Xbox's store is closed.
    if (heading == "MAINMENU_SETTINGS" || heading == "MAINMENU_STORE" || heading == "MAINMENU_QUIT" || heading == "DEV") return;
    Entry entry{std::string(name), std::string(entry_id), std::string(heading), column, row};
    auto it = std::ranges::find(headings_, heading, &Heading::key);
    if (it == headings_.end()) {
      Heading made;
      made.key = heading;
      made.part = PartOf(heading);
      headings_.push_back(std::move(made));
      it = headings_.end() - 1;
    }
    // The friends' page has the way to the game's lobby. The server browser lists Vietnam's servers with the others.
    if (entry_id == "mp-custom" || (heading == "MAINMENU_NAM" && entry_id.find("psr") != entry_id.npos)) return;
    it->entries.push_back(std::move(entry));
  };
  if (from_game) {
    const UiBridge& bridge = GetUiBridge();
    for (int i = 0; i < bridge.entry_count.load(); ++i) {
      const auto& e = bridge.entries[size_t(i)];
      add(e.heading, e.name, e.id, e.column, e.row);
    }
  } else {
    for (const Known& k : kKnown) add(k.heading, k.name, k.id, 0, 0);
  }
  if (const auto it = std::ranges::find(headings_, "MAINMENU_MP", &Heading::key); it != headings_.end()) {
    auto& list = it->entries;
    // The servers first, then quick play; after them our own pages.
    const auto browser = std::ranges::find_if(list, [](const Entry& e) { return e.id.find("psr") != std::string::npos; });
    if (browser != list.end()) std::rotate(list.begin(), browser, browser + 1);
    else if (hosting) list.insert(list.begin(), {"PC_SERVER_BROWSER", "pc-servers", {}, 0, 0, Choice::kServers});
    auto after = std::ranges::find_if(list, [](const Entry& e) { return e.id == "mp-unlocks"; });
    after = list.insert(after, {"MENU_FRIENDS_LIST", "pc-friends", {}, 0, 0, Choice::kFriends});
    if (hosting) list.insert(after, {"MENU_HOST_GAME", "pc-host", {}, 0, 0, Choice::kHost});
  }
  // The game's two pages that make an Onslaught match have little to choose: ours has the rest.
  if (const auto it = std::ranges::find(headings_, "MAINMENU_COOP", &Heading::key); hosting && it != headings_.end()) {
    auto& list = it->entries;
    const auto after = std::ranges::find_if(list, [](const Entry& e) { return e.name == "MENU_COOP_LEADERBOARDS"; });
    list.insert(after, {"MENU_HOST_ONSLAUGHT", "pc-host-onslaught", {}, 0, 0, Choice::kHostOnslaught});
  }
  // Vietnam, which the game has only when it is installed, right under multiplayer.
  if (const auto mp = std::ranges::find(headings_, "MAINMENU_MP", &Heading::key),
      nam = std::ranges::find(headings_, "MAINMENU_NAM", &Heading::key);
      mp < nam && nam != headings_.end()) {
    std::rotate(mp + 1, nam, nam + 1);
  }
  const auto own = [this](const char* name, const char* part, Choice choice) {
    Heading heading;
    heading.key = name;
    heading.part = part;
    heading.choice = choice;
    headings_.push_back(std::move(heading));
  };
  // Who made this version, before the game's own credits.
  auto extras = std::ranges::find(headings_, "MAINMENU_EXTRAS", &Heading::key);
  if (extras == headings_.end()) {
    own("MAINMENU_EXTRAS", "extras", Choice::kNone);
    extras = headings_.end() - 1;
  }
  extras->entries.insert(extras->entries.begin(), {"PC_CREDITS", "pc-credits", {}, 0, 0, Choice::kCredits});
  if (hosting) {
    own("MENU_HOST_GAME", "mp", Choice::kHost);
    const auto mp = std::ranges::find(headings_, "MAINMENU_MP", &Heading::key);
    if (mp != headings_.end()) std::rotate(mp + 1, headings_.end() - 1, headings_.end());
  }
  own("MENU_PROFILE", "op", Choice::kProfile);
  own("MENU_GAME_FILES", "op", Choice::kFiles);  // the ISO, DLC and updates are chosen on that page
  own("MAINMENU_SETTINGS", "op", Choice::kOptions);
  own("MAINMENU_QUIT", "main", Choice::kQuit);
  // The same place as before.
  heading_ = 0;
  entry_ = -1;
  for (size_t h = 0; h < headings_.size(); ++h) {
    if (headings_[h].key != key) continue;
    heading_ = int(h);
    for (size_t e = 0; e < headings_[h].entries.size(); ++e) {
      const Entry& entry = headings_[h].entries[e];
      if (!before.id.empty() && entry.id == before.id && entry.heading == before.heading) entry_ = int(e);
    }
  }
  from_game_ = from_game;
  local_ = hosting;
}

bool StartMenu::HasEntry(std::string_view id) const {
  const UiBridge& bridge = GetUiBridge();
  if (!ready_) return false;
  for (int i = 0; i < bridge.entry_count.load(); ++i) {
    if (std::string_view(bridge.entries[size_t(i)].id).find(id) != std::string_view::npos) return true;
  }
  return false;
}

bool StartMenu::ChooseEntry(std::string_view id) {
  UiBridge& bridge = GetUiBridge();
  if (!ready_ || !wait_id_.empty()) return false;
  for (int i = 0; i < bridge.entry_count.load(); ++i) {
    const auto& e = bridge.entries[size_t(i)];
    if (std::string_view(e.id).find(id) == std::string_view::npos) continue;
    wait_heading_ = e.heading;
    wait_id_ = e.id;
    wait_name_ = e.name;
    bridge.choose = (e.column + 1) << 8 | e.row;
    sent_ = Seconds();
    return true;
  }
  return false;
}

std::string StartMenu::EntryText(const Entry& entry) const {
  if (entry.id.find("psr") != std::string::npos) return Upper(MenuText("PC_SERVER_BROWSER"));
  return Upper(MenuText(entry.name));
}

// Where the game is.
void StartMenu::Update(bool hosting, bool dialog) {
  UiBridge& bridge = GetUiBridge();
  const double now = Seconds();
  if (const uint32_t updates = bridge.updates.load(); updates != updates_) {
    if (!updates_) first_update_ = now;
    updates_ = updates;
    updated_ = now;
  }
  if (bridge.choice_dropped.exchange(false)) {
    sent_ = 0;
    wait_id_.clear();
  }
  const bool running = updates_ && now - updated_ < 1.5;
  const bool in_level = rex::cvar::Query<int32_t>("client_phase") == 2;
  const bool ready = running && !in_level && bridge.main_menu.load() == 1;
  if (ready && !ready_) {
    Build(true, hosting);
    fresh_ = !loading_;
    if (loading_) REXLOG_INFO("[StartMenu] the game's main menu is ready {:.1f} s after the start", now - started_);
    loading_ = false;
  } else if (hosting != local_) {
    Build(from_game_, hosting);
  }
  ready_ = ready;
  if (ready_ && !headings_.empty()) {
    const bool vietnam = std::ranges::find(headings_, "MAINMENU_NAM", &Heading::key) != headings_.end();
    bridge.menu_mod = !vietnam ? 0 : headings_[size_t(heading_)].key == "MAINMENU_NAM" ? 2 : 1;
  }
  if (loading_) {
    // Something of the game's needs an answer first, or its main menu does not come: the game's own screen.
    // Another page of ours takes over; its questions are shown over this menu. A main menu that is not found, or a
    // question that ours cannot show, leaves the game's own screen.
    if (!running || !bridge.menu.load() || dialog) menu_since_ = 0;
    else if (!menu_since_) menu_since_ = now;
    const bool page = running && bridge.page_sheet.version.load() != 0;
    if (in_level || page || bridge.raw.load() || (menu_since_ && now - menu_since_ > 15.0) ||
        (updates_ && !dialog && now - first_update_ > 90.0)) {
      loading_ = false;
      REXLOG_INFO("[StartMenu] gives way after {:.1f} s: {}", now - started_,
                  in_level ? "a level" : page ? "another page" : bridge.raw.load() ? "a form of the game's" : "its main menu was not found");
    }
  }
  if (dialog && sent_) {
    // The choice led to a question.
    sent_ = 0;
    wait_id_.clear();
  }
  if (ready_ && !dialog && !wait_id_.empty() && !sent_ && (!compiling_ || play_anyway_)) {
    for (const Heading& h : headings_) {
      for (const Entry& e : h.entries) {
        if (e.id != wait_id_ || e.heading != wait_heading_) continue;
        bridge.choose = (e.column + 1) << 8 | e.row;
        sent_ = now;
      }
    }
    if (!sent_) wait_id_.clear();  // the game does not have it now
  }
  if (sent_ && (!ready_ || now - sent_ > 10.0)) {
    sent_ = 0;
    wait_id_.clear();
  }
  const bool visible = !headings_.empty() && !bridge.raw.load() && (loading_ || ready_);
  if (visible && !visible_) fade_ = 0;
  visible_ = visible;
}

void StartMenu::UpdateShaders() {
#ifdef BFBC2_HAS_NATIVE_X_RENDERER
  const auto* graphics = REX_GRAPHICS();
  if (!graphics || graphics->GetDriverName() != "native") return;
  const native_x_renderer::ShaderWork work = native_x_renderer::GetShaderWork();
  const bool compiling = work.first && work.busy;
  const double now = Seconds();
  if (compiling && !compiling_) {
    compile_start_ = now;
    REXLOG_INFO("[StartMenu] the shaders are compiled for the first time on this graphics card or driver");
  }
  if (!compiling && compiling_) {
    compile_end_ = now;
    compiled_ = true;
    REXLOG_INFO("[StartMenu] {} shaders are ready after {:.0f} s", work.total, now - compile_start_);
  }
  compiling_ = compiling;
  shaders_done_ = work.done;
  shaders_total_ = work.total;
  native_x_renderer::SetShaderRush(visible_ && !play_anyway_);
#endif
}

void StartMenu::DrawShaders(const Stage& s) {
  const double now = Seconds();
  const bool ready = compiled_ && now - compile_end_ < 6.0;
  if (!compiling_ && !ready) return;
  const look::Ink ink = look::InkOf(s);
  constexpr float w = look::kSide, x = look::kRight - w, y = 448, h = 168, pad = 20;
  s.Box(x, y, w, h, s.Color(10, 10, 10, 224));
  s.Box(x, y, w, 3, ink.orange);
  s.Write(x + pad, y + 16, compiling_ ? "COMPILING SHADERS" : "SHADERS ARE READY", 25, ink.orange);
  s.WriteWrapped(x + pad, y + 50, w - 2 * pad,
                 compiling_ ? "This has to be done once on this PC, and again after a new graphics driver. Wait until it is finished "
                              "before you play: otherwise the game stutters while it makes them."
                            : "You can play now. The next starts are quick.",
                 16, ink.white);
  if (!compiling_) return;
  const float part = shaders_total_ ? float(shaders_done_) / float(shaders_total_) : 0.0f, bar = y + h - 44;
  s.Box(x + pad, bar, w - 2 * pad, 7, s.Color(255, 255, 255, 50));
  if (shaders_total_) {
    s.Box(x + pad, bar, (w - 2 * pad) * part, 7, ink.orange);
  } else {
    const float t = float(std::fmod(now * 0.7, 1.0)), from = std::max(0.0f, t * 1.3f - 0.3f), to = std::min(1.0f, t * 1.3f);
    s.Box(x + pad + (w - 2 * pad) * from, bar, (w - 2 * pad) * (to - from), 7, ink.orange);
  }
  std::string left = shaders_total_ ? std::to_string(shaders_done_) + " / " + std::to_string(shaders_total_) : "READING THE GAME'S SHADERS";
  const double spent = now - compile_start_;
  if (part > 0.05f && spent > 4) {
    const int rest = std::max(1, int(spent / part * (1 - part)));
    left += rest > 90 ? "     ABOUT " + std::to_string((rest + 30) / 60) + " MINUTES LEFT" : "     ABOUT " + std::to_string(rest) + " SECONDS LEFT";
  }
  s.Write(x + pad, bar + 13, left, 16, ink.grey);
  const std::string percent = std::to_string(int(part * 100)) + "%";
  s.Write(x + w - pad - s.Width(percent, 16), bar + 13, percent, 16, ink.orange);
}

void StartMenu::Back() {
  if (!wait_id_.empty()) {
    wait_id_.clear();
  } else if (entry_ >= 0) {
    entry_ = -1;
    GetUiBridge().sound = kSoundBack;
  }
}

void StartMenu::Move(int direction) {
  const int entry = entry_, heading = heading_;
  const auto last = [this](int h) { return int(headings_[size_t(h)].entries.size()) - 1; };
  if (direction > 0) {
    if (entry_ < last(heading_)) ++entry_;
    else if (heading_ + 1 < int(headings_.size())) ++heading_, entry_ = -1;
  } else {
    if (entry_ >= 0) --entry_;
    else if (heading_ > 0) --heading_, entry_ = last(heading_);
  }
  if (entry != entry_ || heading != heading_) GetUiBridge().sound = kSoundMove;
  moved_ = true;
}

StartMenu::Choice StartMenu::Accept() {
  const Heading& h = headings_[size_t(heading_)];
  GetUiBridge().sound = kSoundSelect;
  moved_ = true;
  if (h.choice != Choice::kNone) return h.choice;
  if (entry_ < 0) {
    if (!h.entries.empty()) entry_ = 0;
    return Choice::kNone;
  }
  const Entry& e = h.entries[size_t(entry_)];
  if (e.choice != Choice::kNone) return e.choice;
  // The same entry once more, while it waits for the shaders: now, then.
  if (compiling_ && wait_id_ == e.id && wait_heading_ == e.heading) play_anyway_ = true;
  wait_heading_ = e.heading;
  wait_id_ = e.id;
  wait_name_ = e.name;
  sent_ = 0;
  return Choice::kNone;
}

StartMenu::Choice StartMenu::Draw(ImGuiIO& io, bool interactive, bool dialog, bool hosting) {
  if (headings_.empty()) return Choice::kNone;
  UpdateShaders();
  Update(hosting, dialog);
  interactive = interactive && !dialog;
  if (!visible_ || behind_ || io.DisplaySize.x < 64 || io.DisplaySize.y < 64) return Choice::kNone;
  game_font::Update(*io.Fonts);
  fade_ = std::min(1.0f, fade_ + io.DeltaTime * 4);

  if (!BeginScreen("##bfbc2-start", io.DisplaySize, !dialog)) {
    ImGui::End();
    return Choice::kNone;
  }
  const Stage s = StageOf(ImGui::GetWindowDrawList(), io.DisplaySize, fade_);
  float mx = (io.MousePos.x - s.left) / s.scale, my = (io.MousePos.y - s.top) / s.scale;

  const bool waiting = !wait_id_.empty();
  Choice choice = Choice::kNone;
  if (fresh_) {
    // The key that brought the game's main menu back does nothing here.
    fresh_ = false;
    interactive = false;
  }
  const bool ours = interactive && !(waiting && sent_ != 0);
  if (!ours) mx = my = -1;
  if (ours) {
    if (Pressed({ImGuiKey_UpArrow, ImGuiKey_W}, true) || io.MouseWheel > 0) Move(-1);
    if (Pressed({ImGuiKey_DownArrow, ImGuiKey_S}, true) || io.MouseWheel < 0) Move(1);
    if (Pressed({ImGuiKey_Enter, ImGuiKey_KeypadEnter, ImGuiKey_Space, ImGuiKey_RightArrow, ImGuiKey_D}, false)) choice = Accept();
    if (Pressed({ImGuiKey_Escape, ImGuiKey_Backspace, ImGuiKey_LeftArrow, ImGuiKey_A}, false) ||
        ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
      Back();
    }
  }

  // The game's background, dark at the side the menu is on.
  s.list->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(10, 10, 10, 255));
  backdrop_.Show(moved_ ? headings_[size_t(heading_)].part : "main");
  backdrop_.Draw(s.list, io.DisplaySize, fade_);
  const float edge = s.At(500, 0).x, end = s.At(760, 0).x;
  s.list->AddRectFilled(ImVec2(0, 0), ImVec2(edge, io.DisplaySize.y), s.Color(8, 8, 8, 214));
  s.list->AddRectFilledMultiColor(ImVec2(edge, 0), ImVec2(end, io.DisplaySize.y), s.Color(8, 8, 8, 214), s.Color(8, 8, 8, 0),
                                  s.Color(8, 8, 8, 0), s.Color(8, 8, 8, 214));

  const look::Ink ink = look::InkOf(s);
  look::Title(s, "BATTLEFIELD", "BAD COMPANY 2", look::kRight);

  // The headings, and under the chosen one its entries: rows as on every page.
  const bool click = ours && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
  const bool moving = io.MouseDelta.x != 0 || io.MouseDelta.y != 0;
  // More rows than there is room for: lower ones, and beyond that the chosen one is kept in sight.
  constexpr float kEnd = 632;
  const int rows = int(headings_.size() + headings_[size_t(heading_)].entries.size()), at = heading_ + 1 + entry_;
  const float room = kEnd - look::kTop, row = std::clamp(room / float(rows), 25.0f, look::kRow), plate = row - 2;
  const float all = float(rows) * row, here_y = float(at) * row;
  const float least = std::max(0.0f, here_y - room + 2 * row), most_y = std::max(0.0f, here_y - row);
  const float wanted = std::clamp(std::clamp(scroll_, std::min(least, most_y), most_y), 0.0f, std::max(0.0f, all - room));
  scroll_ += (wanted - scroll_) * std::min(1.0f, io.DeltaTime * 14);
  if (std::abs(wanted - scroll_) < 0.5f) scroll_ = wanted;
  float y = look::kTop - scroll_;
  if (all > room + 1) s.list->PushClipRect(s.At(0, look::kTop - 1), s.At(1280, kEnd), true);
  const bool inside = my >= look::kTop && my < kEnd;
  int go_heading = -1, go_entry = -1, over_heading = -1, over_entry = -1;  // over: under the pointer
  constexpr float kIn = 22;
  for (int h = 0; h < int(headings_.size()); ++h) {
    const Heading& heading = headings_[size_t(h)];
    const bool chosen = h == heading_, bar = chosen && entry_ < 0;
    const bool over = inside && mx >= look::kLeft && mx < look::kLeft + look::kMenu && my >= y && my < y + plate;
    look::Plate(s, look::kLeft, y, look::kMenu, plate, bar || chosen, bar, over);
    look::Words(s, look::kLeft + 14, y, look::kMenu - 28, plate, Upper(MenuText(heading.key)),
                chosen && !bar ? ink.orange : look::On(s, bar, true, false));
    if (heading.key == "MENU_GAME_FILES") {
      // Whether everything that is needed is there.
      const bool good = files_missing_ == 0;
      const std::string state = good ? "INSTALLED" : files_missing_ < 0 ? "GAME MISSING" : std::to_string(files_missing_) + " MISSING";
      const float w = s.Width(state, 15);
      look::Words(s, look::kLeft + look::kMenu - 14 - w - 1, y, w + 2, plate, state, bar ? ink.dark : good ? ink.grey : ink.note, 'r', 15);
      s.Box(look::kLeft + look::kMenu - 28 - w, y + plate * 0.5f - 4, 8, 8, good ? s.Color(130, 210, 100) : ink.red);
    }
    if (over) over_heading = h;
    if (over && click) go_heading = h;
    y += row;
    if (!chosen) continue;
    for (int e = 0; e < int(heading.entries.size()); ++e) {
      const Entry& entry = heading.entries[size_t(e)];
      const float x = look::kLeft + kIn, w = look::kMenu - kIn;
      const bool on = inside && mx >= x && mx < x + w && my >= y && my < y + plate;
      if (on) over_heading = h, over_entry = e;
      if (on && moving && entry_ != e) {
        entry_ = e;
        moved_ = true;
      }
      const bool here = entry_ == e;
      const bool starts = waiting && entry.id == wait_id_ && entry.heading == wait_heading_;
      look::Plate(s, x, y, w, plate, here, true, on);
      look::Words(s, x + 14, y, w - 28, plate, EntryText(entry), starts && !here ? ink.note : look::On(s, here, true, false));
      if (on && click) go_heading = h, go_entry = e;
      y += row;
    }
  }
  if (all > room + 1) s.list->PopClipRect();
  if (go_heading >= 0) {
    heading_ = go_heading;
    entry_ = go_entry;
    choice = Accept();
    if (go_entry < 0) entry_ = -1;  // a heading opens; its entries are chosen with the pointer
  }
  // Beside it what is new, over the shaders' notice while there is one.
  const bool notice = compiling_ || (compiled_ && Seconds() - compile_end_ < 6.0);
  news_.Draw(s, look::kRight - look::kSide, look::kTop, look::kSide, notice ? 436.f : 622.f, mx, my, click && go_heading < 0);
  DrawShaders(s);

  // What the game does meanwhile.
  std::string loads;  // the page that it opens
  if (!ready_) {
    const float graphics = GraphicsProgress();
    float progress = 0.04f + 0.72f * graphics;
    if (updates_) progress = std::max(progress, 0.72f + 0.25f * float(1.0 - std::exp(-(Seconds() - first_update_) / 5.0)));
    shown_progress_ += (std::max(progress, shown_progress_) - shown_progress_) * std::min(1.0f, io.DeltaTime * 6);
    const char* stage = graphics < 0.4f ? "PREPARING SHADERS" : graphics < 0.98f && !compiling_ ? "PREPARING GRAPHICS" : "STARTING THE GAME";
    s.Box(look::kLeft, 640, look::kMenu, 5, s.Color(255, 255, 255, 50));
    s.Box(look::kLeft, 640, look::kMenu * shown_progress_, 5, ink.orange);
    char percent[16];
    std::snprintf(percent, sizeof(percent), "%d%%", int(shown_progress_ * 100));
    s.Write(look::kLeft, 650, stage, 17, ink.white);
    s.Write(look::kLeft + look::kMenu - s.Width(percent, 17), 650, percent, 17, ink.orange);
    if (waiting) s.Write(look::kLeft, 674, Upper(MenuText(wait_name_)) + " STARTS WHEN THE GAME IS READY", 17, ink.note);
  } else if (waiting && compiling_ && !play_anyway_) {
    s.Write(look::kLeft, 620, Upper(MenuText(wait_name_)) + " STARTS WHEN THE SHADERS ARE READY", 17, ink.note);
    const int on = look::Prompts(s, look::kRight, {{"ENTER", "PLAY NOW ANYWAY"}, {"ESC", "CANCEL"}}, mx, my);
    if (click && on == 0) play_anyway_ = true;
    if (click && on == 1) Back();
  } else if (waiting) {
    if (sent_ && Seconds() - sent_ > 0.15) loads = MenuText(wait_name_);
  } else {
    std::vector<look::Prompt> prompts = {{"ENTER", "SELECT"}};
    if (entry_ >= 0) prompts.push_back({"ESC", "BACK"});
    const int on = look::Prompts(s, look::kRight, prompts, mx, my);
    if (click && go_heading < 0 && on == 0) choice = Accept();
    if (click && go_heading < 0 && on == 1) Back();
  }
  {
    // What the entry under the pointer is, or else the chosen one.
    const bool pointed = over_heading >= 0 && go_heading < 0;
    const Heading& heading = headings_[size_t(pointed ? over_heading : heading_)];
    const int at_entry = pointed ? over_entry : entry_;
    if (at_entry < 0) {
      look::Hint(s, MenuText(heading.key), MenuHint(heading.key));
    } else {
      const Entry& entry = heading.entries[size_t(at_entry)];
      std::string hint = MenuHint(entry.id.find("psr") != std::string::npos ? "PC_SERVER_BROWSER" : entry.name);
      if (hint.empty()) hint = MenuHint(heading.key);
      else if (entry.heading == "MAINMENU_NAM") hint = "In Vietnam: " + hint;
      look::Hint(s, EntryText(entry), hint);
    }
  }
  if (!loads.empty()) look::Busy(s, FieldText("@PC_LOADING") + "  " + loads);
  ImGui::End();
  return choice;
}

// ---- The in-game menu

PauseMenu::Choice PauseMenu::Draw(ImGuiIO& io, bool interactive, bool dialog) {
  UiBridge& bridge = GetUiBridge();
  const bool up = bridge.pause.load();
  if (!up || io.DisplaySize.x < 64 || io.DisplaySize.y < 64) {
    // Its page is gone, or a question of the game's is over it.
    if (rex::cvar::Query<int32_t>("client_phase") != 2) row_ = 0;
    if (back_) row_ = 0;
    visible_ = back_ = false;
    chosen_ = 0;
    return Choice::kNone;
  }
  if (!visible_) {
    visible_ = fresh_ = true;
    fade_ = 0;
  }
  UiBridge::Pause pause;
  while (bridge.pause_lock.test_and_set(std::memory_order_acquire)) {}
  pause = bridge.pause_info;
  bridge.pause_lock.clear(std::memory_order_release);
  if (pause.count < 1) return Choice::kNone;
  // Loadouts while alive, and the host's own page, before the way out of the match.
  if (!pause.campaign && pause.count < int(std::size(pause.rows))) {
    UiBridge::PauseRow loadout{};
    std::snprintf(loadout.text, sizeof(loadout.text), "LOADOUT");
    loadout.action = UiBridge::PauseRow::kLoadout;
    pause.rows[pause.count] = pause.rows[pause.count - 1];
    pause.rows[pause.count - 1] = loadout;
    ++pause.count;
  }
  if (bridge.is_host.load() && !pause.campaign && pause.count < int(std::size(pause.rows))) {
    UiBridge::PauseRow admin{};
    std::snprintf(admin.text, sizeof(admin.text), "SERVER ADMIN");
    admin.action = UiBridge::PauseRow::kAdmin;
    pause.rows[pause.count] = pause.rows[pause.count - 1];
    pause.rows[pause.count - 1] = admin;
    ++pause.count;
  }
  game_font::Update(*io.Fonts);
  fade_ = std::min(1.0f, fade_ + io.DeltaTime * 8);
  if (!BeginScreen("##bfbc2-pause", io.DisplaySize, !dialog)) {
    ImGui::End();
    return Choice::kNone;
  }
  const Stage s = StageOf(ImGui::GetWindowDrawList(), io.DisplaySize, fade_);
  float mx = (io.MousePos.x - s.left) / s.scale, my = (io.MousePos.y - s.top) / s.scale;

  const auto free_row = [&](int row) { return row >= 0 && row < pause.count && !pause.rows[row].disabled; };
  if (row_ >= pause.count) row_ = 0;
  for (int i = 0; i < pause.count && !free_row(row_); ++i) row_ = (row_ + 1) % pause.count;
  if (chosen_ && (dialog || ImGui::GetTime() - chosen_at_ > 1.2)) chosen_ = 0;  // it asks, or did not take it
  interactive = interactive && !dialog;
  if (fresh_) interactive = fresh_ = false;                           // the key that opened it
  const bool ours = interactive && !chosen_ && !back_;
  Choice choice = Choice::kNone;
  bool accept = false;
  if (ours) {
    const auto move = [&](int by) {
      int row = row_;
      do row += by;
      while (row >= 0 && row < pause.count && !free_row(row));
      if (!free_row(row) || row == row_) return;
      row_ = row;
      bridge.sound = kSoundMove;
    };
    if (Pressed({ImGuiKey_UpArrow, ImGuiKey_W}, true) || io.MouseWheel > 0) move(-1);
    if (Pressed({ImGuiKey_DownArrow, ImGuiKey_S}, true) || io.MouseWheel < 0) move(1);
    accept = Pressed({ImGuiKey_Enter, ImGuiKey_KeypadEnter, ImGuiKey_Space}, false);
    // Out by Escape or by the key that opens it. A failed mission has nothing to go back to.
    if (free_row(0) && (Pressed({ImGuiKey_Escape, ImGuiKey_Backspace}, false) || MenuKeyPressed() ||
                        ImGui::IsMouseClicked(ImGuiMouseButton_Right))) {
      bridge.pause_back = back_ = true;
      accept = false;
    }
  }

  if (!ours) mx = my = -1;

  // The left half; the level and the game's map stay in sight beside it.
  look::HalfSheet(s, io.DisplaySize);
  const look::Ink ink = look::InkOf(s);
  constexpr float kLeft = look::kLeft, kWidth = look::kMenu;
  std::string map = game_text::Text(pause.map);
  if (map.empty()) map = pause.failed ? "MISSION FAILED" : "PAUSED";
  if (!pause.campaign) {
    char level[sizeof(bridge.loading_level)]{};
    while (bridge.loading_lock.test_and_set(std::memory_order_acquire)) {}
    std::memcpy(level, bridge.loading_level, sizeof(level));
    bridge.loading_lock.clear(std::memory_order_release);
    std::string id(level);
    for (char& c : id) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    if (id.starts_with("bf2_") || id.starts_with("bf3_") || id.starts_with("bf1943_") || id.starts_with("bfbc1_")) {
      UiBridge::Tactical tactical;
      while (bridge.tactical_lock.test_and_set(std::memory_order_acquire)) {}
      tactical = bridge.tactical;
      bridge.tactical_lock.clear(std::memory_order_release);
      DrawPauseOverview(s, map, MenuText(pause.mode), tactical);
    }
    constexpr float friends_x = look::kRight - 236;
    const bool friends_over = ours && mx >= friends_x && mx < friends_x + 236 && my >= 8 && my < 48;
    look::Plate(s, friends_x, 8, 236, 40, friends_over, true, friends_over);
    look::Words(s, friends_x, 8, 236, 40, "PLAYERS & FRIENDS", look::On(s, friends_over, true, false), 'c');
    if (bridge.is_host.load()) {
      const bool admin_over = ours && mx >= friends_x - 190 && mx < friends_x - 10 && my >= 8 && my < 48;
      look::Plate(s, friends_x - 190, 8, 180, 40, admin_over, true, admin_over);
      look::Words(s, friends_x - 190, 8, 180, 40, "SERVER ADMIN", look::On(s, admin_over, true, false), 'c');
    }
  }
  look::Title(s, MenuText(pause.mode), map, kLeft + kWidth, pause.failed);

  float y = look::kTop;
  const bool click = ours && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
  if (!pause.campaign && click) {
    constexpr float friends_x = look::kRight - 236;
    if (mx >= friends_x && mx < friends_x + 236 && my >= 8 && my < 48) {
      choice = Choice::kPlayers;
      accept = false;
      bridge.sound = kSoundSelect;
    } else if (bridge.is_host.load() && mx >= friends_x - 190 && mx < friends_x - 10 && my >= 8 && my < 48) {
      choice = Choice::kAdmin;
      accept = false;
      bridge.sound = kSoundSelect;
    }
  }
  const bool moving = io.MouseDelta.x != 0 || io.MouseDelta.y != 0;
  for (int i = 0; i < pause.count; ++i) {
    const bool off = pause.rows[i].disabled;
    const bool over = !off && mx >= kLeft && mx < kLeft + kWidth && my >= y && my < y + look::kPlate;
    if (over && moving && row_ != i) row_ = i;
    if (over && click) {
      row_ = i;
      accept = true;
    }
    const bool here = row_ == i;
    look::Plate(s, kLeft, y, kWidth, look::kPlate, here, true, over);
    look::Words(s, kLeft + 14, y, kWidth - 28, look::kPlate, Upper(MenuText(pause.rows[i].text)), look::On(s, here, true, off));
    y += look::kRow;
  }
  y += 16;
  std::vector<look::Prompt> prompts = {{"ENTER", "SELECT"}};
  if (free_row(0)) prompts.push_back({"ESC", "BACK TO THE GAME"});
  const int on = look::Prompts(s, look::kRight, prompts, mx, my);
  {
    const auto& row = pause.rows[row_];
    std::string hint = MenuHint(row.text);
    if (hint.empty()) hint = game_text::Find(row.hint);
    look::Hint(s, MenuText(row.text), hint);
  }
  if (click && on == 0) accept = true;
  if (click && on == 1) {
    bridge.pause_back = back_ = true;
    accept = false;
  }

  if (choice == Choice::kNone && accept && free_row(row_)) {
    bridge.sound = kSoundSelect;
    if (pause.rows[row_].action == UiBridge::PauseRow::kOptions) {
      choice = Choice::kOptions;
    } else if (pause.rows[row_].action == UiBridge::PauseRow::kAdmin) {
      choice = Choice::kAdmin;
    } else if (pause.rows[row_].action == UiBridge::PauseRow::kLoadout) {
      choice = Choice::kLoadout;
    } else if (pause.rows[row_].action == UiBridge::PauseRow::kResume) {
      bridge.pause_back = back_ = true;
    } else {
      chosen_ = row_ + 1;
      chosen_at_ = ImGui::GetTime();
      bridge.pause_choose = pause.rows[row_].choose;
    }
  }

  // The same information as the game's page has: the objective and what was found in this mission, or the own team and
  // what it has to do.
  const float bottom = 636;
  s.Box(kLeft, y, kWidth, 1, s.Color(255, 255, 255, 60));
  y += 12;
  std::string heading = game_text::Text(pause.title);
  if (heading.empty()) heading = pause.failed ? "MISSION FAILED" : MenuText("SP_OBJECTIVES_HEADING");
  y += s.WriteWrapped(kLeft, y, kWidth, Upper(heading), 21, pause.failed ? ink.red : ink.orange) + 6;
  if (const std::string text = game_text::Text(pause.text); !text.empty()) {
    y += s.WriteWrapped(kLeft, y, kWidth, text, 17, ink.white) + 10;
  }
  if (pause.campaign) {
    for (int i = 0; i < pause.sides && y < bottom - 60; ++i) {
      const std::string text = game_text::Text(pause.side[i]);
      if (text.empty()) continue;
      s.Box(kLeft, y + 7, 5, 5, ink.orange);
      y += s.WriteWrapped(kLeft + 16, y, kWidth - 16, text, 16, ink.grey) + 4;
    }
    const auto count = [&](float x, const char* name, int found, int all) {
      if (found < 0 || all < 1) return;
      const std::string number = std::to_string(found) + "/" + std::to_string(all);
      s.Write(x, bottom - 28, name, 16, ink.grey);
      s.Write(x + s.Width(name, 16) + 10, bottom - 31, number, 20, ink.white);
    };
    count(kLeft, "M-COM STATIONS", pause.stations, pause.stations_all);
    count(kLeft + 220, "WEAPONS", pause.weapons, pause.weapons_all);
  }
  ImGui::End();
  return choice;
}

}  // namespace bfbc2
