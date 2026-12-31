#include "bfbc2_settings_dialog.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>

#include <imgui.h>
#include <rex/app/app.h>
#include <rex/cvar.h>
#include <rex/input_keys.h>
#include <rex/hid/input_system.h>
#include <rex/ui/ui_system.h>
#include <rex/gpu/graphics_system.h>
#include <utility>

#include "bfbc2_host_diagnostics.h"
#include "bfbc2_hud_view.h"
#include "bfbc2_keybinds.h"
#include "bfbc2_live_settings.h"
#include "bfbc2_pc_text.h"
#include "bfbc2_pc_ui.h"
#include "bfbc2_profiler.h"
#include "bfbc2_ui_bridge.h"
#if BFBC2_HAS_REGPU
#include "bfbc2_regpu_menu.h"
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif

REXCVAR_DEFINE_STRING(bfbc2_fps_detail, "simple", "BFBC2",
                      "What stands beside the frame rate on the screen (show_fps_counter): minimal, simple or advanced");

namespace bfbc2 {
namespace {

constexpr std::array<const char*, 7> kAnisotropyLabels = {
    "Game default", "Off", "1x", "2x", "4x", "8x", "16x"};
constexpr std::array<const char*, 8> kFrameRateLabels = {
    "30 FPS", "60 FPS", "90 FPS", "120 FPS", "144 FPS", "165 FPS", "240 FPS", "300 FPS"};
constexpr std::array<double, 8> kFrameRates = {
    30.0, 60.0, 90.0, 120.0, 144.0, 165.0, 240.0, 300.0};

int ClosestFrameRateIndex(double value) {
  int closest = 0;
  double closest_distance = std::abs(value - kFrameRates[0]);
  for (size_t i = 1; i < kFrameRates.size(); ++i) {
    const double distance = std::abs(value - kFrameRates[i]);
    if (distance < closest_distance) {
      closest = static_cast<int>(i);
      closest_distance = distance;
    }
  }
  return closest;
}

std::string ActiveRendererName() {
  const auto* graphics = REX_GRAPHICS();
  if (!graphics) return "Starting";
  const std::string driver = graphics->GetDriverName();
  if (driver == "native") return "NativeXRenderer (Vulkan)";
  if (driver == "vulkan") return "ReXGlue (Vulkan)";
  if (driver == "d3d12") return "ReXGlue (Direct3D 12)";
  return driver;
}

int NativeAntialiasingIndex(const std::string& mode) {
  static constexpr std::array<const char*, 13> kModes = {
      "off", "smaa", "fxaa", "dlaa", "dlss_quality", "dlss_balanced",
      "dlss_performance", "dlss_ultra_performance", "fsr_native",
      "fsr_quality", "fsr_balanced", "fsr_performance", "fsr_ultra_performance"};
  for (size_t i = 0; i < kModes.size(); ++i) {
    if (mode == kModes[i]) return static_cast<int>(i);
  }
  return 0;
}

// Mouse buttons that the menu toolkit does not hear of. The input system does not
// either while this menu is open.
const char* ExtraMouseButtonDown() {
#ifdef _WIN32
  DWORD process = 0;
  GetWindowThreadProcessId(GetForegroundWindow(), &process);
  if (process != GetCurrentProcessId()) return nullptr;
  constexpr std::pair<int, const char*> kButtons[] = {
      {VK_MBUTTON, "MMB"}, {VK_XBUTTON1, "Mouse4"}, {VK_XBUTTON2, "Mouse5"}};
  for (const auto& [code, name] : kButtons) {
    if (GetAsyncKeyState(code) & 0x8000) return name;
  }
#endif
  return nullptr;
}

// The key for which the test holds, by the input system's name.
template <typename Test>
std::string FindKey(Test&& test) {
  for (int i = 0; i < 26; ++i) {
    if (test(static_cast<ImGuiKey>(ImGuiKey_A + i))) return std::string(1, char('A' + i));
  }
  for (int i = 0; i < 10; ++i) {
    if (test(static_cast<ImGuiKey>(ImGuiKey_0 + i))) return std::string(1, char('0' + i));
    if (test(static_cast<ImGuiKey>(ImGuiKey_Keypad0 + i))) return "Numpad" + std::to_string(i);
  }
  for (int i = 0; i < 12; ++i) {
    if (test(static_cast<ImGuiKey>(ImGuiKey_F1 + i))) return "F" + std::to_string(i + 1);
  }
  constexpr std::pair<ImGuiKey, const char*> kKeys[] = {
      {ImGuiKey_Space, "Space"},          {ImGuiKey_Enter, "Return"},
      {ImGuiKey_KeypadEnter, "Return"},   {ImGuiKey_Escape, "Escape"},
      {ImGuiKey_Tab, "Tab"},              {ImGuiKey_Backspace, "Backspace"},
      {ImGuiKey_LeftShift, "Shift"},      {ImGuiKey_RightShift, "Shift"},
      {ImGuiKey_LeftCtrl, "Control"},     {ImGuiKey_RightCtrl, "Control"},
      {ImGuiKey_LeftAlt, "Alt"},          {ImGuiKey_RightAlt, "Alt"},
      {ImGuiKey_UpArrow, "Up"},           {ImGuiKey_DownArrow, "Down"},
      {ImGuiKey_LeftArrow, "Left"},       {ImGuiKey_RightArrow, "Right"},
      {ImGuiKey_Insert, "Insert"},        {ImGuiKey_Delete, "Delete"},
      {ImGuiKey_Home, "Home"},            {ImGuiKey_End, "End"},
      {ImGuiKey_PageUp, "PageUp"},        {ImGuiKey_PageDown, "PageDown"},
      {ImGuiKey_CapsLock, "CapsLock"},    {ImGuiKey_NumLock, "NumLock"},
      {ImGuiKey_ScrollLock, "ScrollLock"}, {ImGuiKey_Pause, "Pause"},
      {ImGuiKey_GraveAccent, "Backtick"}, {ImGuiKey_Minus, "Minus"},
      {ImGuiKey_Equal, "Plus"},           {ImGuiKey_LeftBracket, "LBracket"},
      {ImGuiKey_RightBracket, "RBracket"}, {ImGuiKey_Backslash, "Backslash"},
      {ImGuiKey_Semicolon, "Semicolon"},  {ImGuiKey_Apostrophe, "Quote"},
      {ImGuiKey_Comma, "Comma"},          {ImGuiKey_Period, "Period"},
      {ImGuiKey_Slash, "Slash"},          {ImGuiKey_KeypadAdd, "NumpadPlus"},
      {ImGuiKey_KeypadSubtract, "NumpadMinus"}, {ImGuiKey_KeypadMultiply, "NumpadStar"},
      {ImGuiKey_KeypadDivide, "NumpadSlash"},
  };
  for (const auto& [key, name] : kKeys) {
    if (test(key)) return name;
  }
  return {};
}

}  // namespace

std::string PressedKeyName(bool down) {
  return FindKey([down](ImGuiKey key) { return down ? ImGui::IsKeyDown(key) : ImGui::IsKeyPressed(key, false); });
}
const char* ExtraMouseButton() { return ExtraMouseButtonDown(); }

RuntimeSettingsDialog::RuntimeSettingsDialog(std::filesystem::path config_path, OnlineMode& online, rex::ui::IUISystem& ui)
    : ui_(ui), online_(online), view_(std::move(config_path)) {
  pc_.has_entry = [this](const char* id) { return start_.HasEntry(id); };
}

void RuntimeSettingsDialog::Show() {
  if (pc_.up()) return;
  screen_.Open(0, GetUiBridge().page.load() != 0);
}
void RuntimeSettingsDialog::Hide() {
  view_.Hide();
  CloseScreen();
}

// Leaving the options leaves the game's own page behind them as well.
void RuntimeSettingsDialog::CloseScreen() {
  if (screen_.visible()) screen_.Close();
  auto& bridge = GetUiBridge();
  if (screen_.over_game_page() && bridge.page.load() && !page_done_) {
    page_done_ = true;
    leaving_until_ = ImGui::GetTime() + 3;
    bridge.leave = true;
  }
}

// The options screen, and what the pointer is over in the game's own menus.
void RuntimeSettingsDialog::DrawScreen(ImGuiIO& io) {
  auto& bridge = GetUiBridge();
  const int page = bridge.page.load();
  if (!page) page_done_ = false;
  if (page && !page_done_ && !PageOpen()) screen_.Open(page, true);
  if (!page && screen_.visible() && screen_.over_game_page()) screen_.Close();  // the game left its page
  const bool shown = screen_.visible();
  // In the main menu the page stands on the game's picture, in a level on a dark sheet.
  MenuBackdrop* backdrop =
      start_.visible() || rex::cvar::Query<int32_t>("client_phase") == 1 ? &start_.backdrop() : nullptr;
  const bool dialog = pages_.dialog_up();  // a question of the game's over it is answered first
  if (shown) {
    screen_.Draw(io, !dialog, backdrop);
    if (!screen_.visible()) CloseScreen();
  } else if (page && page_done_ && ImGui::GetTime() < leaving_until_) {
    screen_.Draw(io, false, backdrop);
  }
  // Not for the pages that work with the game's menu behind them: what they choose there is still carried out.
  bridge.screen_open = (screen_.visible() && !dialog) || view_.visible();
  if (visible() || !bridge.hover.load() || io.DisplaySize.x < 64 || io.DisplaySize.y < 64) return;
  const float scale = std::min(io.DisplaySize.x / 1280.0f, io.DisplaySize.y / 720.0f);
  const ImVec2 from((io.DisplaySize.x - 1280.0f * scale) * 0.5f + bridge.hover_x * scale,
                    (io.DisplaySize.y - 720.0f * scale) * 0.5f + bridge.hover_y * scale);
  const ImVec2 to(from.x + bridge.hover_w * scale, from.y + bridge.hover_h * scale);
  ImDrawList* list = ImGui::GetBackgroundDrawList();
  list->AddRectFilled(from, to, IM_COL32(236, 140, 22, 40));
  list->AddRectFilled(from, ImVec2(from.x + 3 * scale, to.y), IM_COL32(236, 140, 22, 220));
}
void RuntimeSettingsDialog::Toggle() { PageOpen() ? Hide() : Show(); }

void RuntimeSettingsDialog::DrawStart(ImGuiIO& io) {
  using Page = PcPages::Page;
  if (io.DisplaySize.x >= 64 && io.DisplaySize.y >= 64) {
    const Stage s = StageOf(nullptr, io.DisplaySize, 1);
    const bool known = ImGui::IsMousePosValid(&io.MousePos);
    GetUiBridge().mouse_x = known ? (io.MousePos.x - s.left) / s.scale : -1;
    GetUiBridge().mouse_y = known ? (io.MousePos.y - s.top) / s.scale : -1;
  }
  pages_.Update(start_.visible());
  const bool dialog = pages_.dialog_up();
  pc_.Update(start_.ready() && !dialog, pages_.dialog_asks());
  start_.SetFiles(PcPages::FilesMissing());
  start_.SetBehind(pc_.up() && !pc_.question());
  switch (start_.Draw(io, !PageOpen(), dialog, !online_.private_levels().empty())) {
    case StartMenu::Choice::kOptions: screen_.Open(0, false); break;
    case StartMenu::Choice::kServers: pc_.OpenMatches(); break;
    case StartMenu::Choice::kHost: pc_.OpenHost(); break;
    case StartMenu::Choice::kHostOnslaught: pc_.OpenOnslaught(); break;
    case StartMenu::Choice::kFriends: pc_.Open(Page::kFriends); break;
    case StartMenu::Choice::kProfile: pc_.Open(Page::kProfile); break;
    case StartMenu::Choice::kFiles: pc_.Open(Page::kFiles); break;
    case StartMenu::Choice::kCredits: pc_.Open(Page::kCredits); break;
    case StartMenu::Choice::kQuit: pc_.Open(Page::kQuit); break;
    default: break;
  }
  if (GetUiBridge().options_asked.exchange(false) && !PageOpen()) screen_.Open(0, false);
  // A page of ours that needs one of the game's.
  if (const std::string entry = pc_.TakeEntry(); !entry.empty() && !dialog) (void)start_.ChooseEntry(entry);
  switch (pause_.Draw(io, !PageOpen(), dialog)) {
    case PauseMenu::Choice::kOptions: screen_.Open(0, false); break;
    case PauseMenu::Choice::kAdmin:  // with who is there (ShowPlayers in bfbc2_game_ui.cpp)
      GetUiBridge().admin_asked = true;
      GetUiBridge().request_players = true;
      break;
    case PauseMenu::Choice::kPlayers:
      GetUiBridge().request_players = true;
      break;
    case PauseMenu::Choice::kLoadout:
      GetUiBridge().loadout_asked = true;
      break;
    default: break;
  }
  GetUiBridge().covered = (start_.visible() || pause_.visible() || pc_.up()) && !dialog;
  const bool in_level = rex::cvar::Query<int32_t>("client_phase") == 2;
  pages_.DrawPage(io, start_.backdrop(), start_.visible() || pause_.visible() || (pc_.up() && !pc_.question()), !in_level);
  pc_.Draw(io, in_level ? nullptr : &start_.backdrop(), !screen_.visible() && !view_.visible() && !dialog);
  pages_.DrawDialog(io);
}

void RuntimeSettingsDialog::ProgramKey(const char* action) {
  using Page = PcPages::Page;
  const std::string_view what = action ? action : "";
  if (what == "bfbc2_key_options") {
    Toggle();
  } else if (what == "bfbc2_key_all_settings") {
    // The old window with every setting, among them the ones for the other renderers.
    if (PageOpen()) Hide();
    else view_.Show();
  } else if (what == "bfbc2_key_fps") {
    view_.Apply("show_fps_counter", rex::cvar::Query<bool>("show_fps_counter") ? "false" : "true");
  } else if (what == "bfbc2_key_fps_detail") {
    const std::string now = REXCVAR_GET(bfbc2_fps_detail);
    view_.Apply("bfbc2_fps_detail", now == "minimal" ? "simple" : now == "simple" ? "advanced" : "minimal");
    if (!rex::cvar::Query<bool>("show_fps_counter")) view_.Apply("show_fps_counter", "true");
  } else if (what == "bfbc2_key_achievements" || what == "bfbc2_key_console" ||
             what == "bfbc2_key_debug" || what == "bfbc2_key_runtime") {
    const std::string name(what == "bfbc2_key_runtime" ? "settings" : what.substr(10));
    ui_.PostTask([ui = &ui_, name] { ui->ToggleOverlay(name); });
  } else if (what == "bfbc2_key_mute") {
    const auto mute = rex::cvar::GetFlagByName("apu.mute");
    if (!mute.empty()) rex::cvar::SetFlagByName("apu.mute", mute == "true" || mute == "1" ? "false" : "true");
  } else if (what == "bfbc2_key_players") {
    if (GetUiBridge().level_there && !PageOpen() && !pages_.dialog_up())
      GetUiBridge().request_players = true;
  } else if (what == "bfbc2_key_matches") {
    online_.Trigger();
  } else if (what == "bfbc2_key_profile") {
    const auto* gpu = REX_GRAPHICS();
    const auto stats = gpu ? gpu->GetFrameStats() : rex::gpu::FrameStats{};
    char where[96];
    std::snprintf(where, sizeof(where), "%s, %.0f FPS, %.2f ms a frame",
                  rex::cvar::Query<int32_t>("client_phase") == 2 ? "in a level" : "in the menu", stats.fps, stats.frame_time_ms);
    profiler::Now(20, where);
  } else if (!what.empty() && start_.visible() && start_.ready() && !PageOpen() && !pages_.dialog_up()) {
    if (what == "bfbc2_key_host" && !online_.private_levels().empty()) pc_.OpenHost();
    else if (what == "bfbc2_key_browser" && !online_.private_levels().empty()) pc_.OpenMatches();
    else if (what == "bfbc2_key_friends") pc_.Open(Page::kFriends);
    else if (what == "bfbc2_key_my_profile") pc_.Open(Page::kProfile);
    else if (what == "bfbc2_key_files") pc_.Open(Page::kFiles);
  }
}

// What stands beside the frame rate.
FpsView::Facts RuntimeSettingsDialog::FrameFacts(bool all) {
  FpsView::Facts facts;
  const auto* gpu = REX_GRAPHICS();
  const auto stats = gpu->GetFrameStats();
  facts.fps = stats.fps;
  facts.frame_ms = stats.frame_time_ms;
  facts.frames = stats.frame_count;
  facts.shown = rex::cvar::Query<double>("presented_fps");
  const int phase = rex::cvar::Query<int32_t>("client_phase"), menu = rex::cvar::Query<int32_t>("bfbc2_menu_fps");
  facts.limit = std::strtod(rex::cvar::GetFlagByName("gpu.frame_limit").c_str(), nullptr);
  if (phase != 2 && menu > 0 && (facts.limit <= 0 || menu < facts.limit)) facts.limit = menu;
  if (!all) return facts;
  const auto add = [&](const char* name, std::string value) { facts.rows.emplace_back(name, Upper(std::move(value))); };
  const auto text = [](const char* name) { return rex::cvar::Query<std::string>(name); };
  const bool native = gpu->GetDriverName() == "native";
  add("WHERE", phase == 0 ? "Start" : phase == 1 ? "Menu" : GetUiBridge().conquest ? "Conquest" : "Match");
  add("RENDERER", ActiveRendererName());
  const ImVec2 size = ImGui::GetIO().DisplaySize;
  add("DISPLAY", std::to_string(int(size.x)) + " x " + std::to_string(int(size.y)));
  if (native) {
    const double scale = rex::cvar::Query<double>("native_x_renderer.resolution_scale");
    char number[16];
    std::snprintf(number, sizeof(number), "%.2f", scale);
    add("RENDER SCALE", scale > 0 ? number : "Auto");
    const std::string aa = text("native_x_renderer.antialiasing");
    std::string smooth = aa == "off" ? "Off" : aa;
    std::ranges::replace(smooth, '_', ' ');
    add("ANTIALIASING", smooth);
    add("FRAME GENERATION", rex::cvar::Query<bool>("native_x_renderer.frame_generation") ? "FSR 3.1" : "Off");
    const std::string scaling = text("native_x_renderer.scaling");
    add("SCALING", scaling == "fsr" ? "FSR 1" : scaling);
    const std::string present = text("native_x_renderer.present_mode");
    add("PRESENTATION", !present.empty() ? present : rex::cvar::Query<bool>("gpu.vsync") ? "V-Sync" : "Default");
  } else {
    constexpr const char* kUpscalers[] = {"Off", "DLSS", "DLAA", "FSR 3", "FSR 3 native AA"};
    constexpr const char* kGenerators[] = {"Off", "NVIDIA 2x", "FSR 3"};
    add("UPSCALER", kUpscalers[std::clamp(rex::cvar::Query<int32_t>("active_upscaler"), 0, 4)]);
    add("FRAME GENERATION", kGenerators[std::clamp(rex::cvar::Query<int32_t>("active_generator"), 0, 2)]);
    add("V-SYNC", rex::cvar::Query<bool>("gpu.vsync") ? "On" : "Off");
  }
#ifdef _WIN32
  // The program's part of all processor cores since the last time, and its memory.
  static uint64_t last_used = 0, last_wall = 0;
  static double part = 0;
  FILETIME made{}, ended{}, kernel{}, user{}, wall{};
  const auto of = [](const FILETIME& t) { return uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime; };
  GetSystemTimeAsFileTime(&wall);
  if (GetProcessTimes(GetCurrentProcess(), &made, &ended, &kernel, &user) && of(wall) - last_wall > 9000000) {
    const uint64_t used = of(kernel) + of(user);
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    if (last_wall) part = double(used - last_used) / double(of(wall) - last_wall) / std::max<double>(1, system.dwNumberOfProcessors);
    last_used = used;
    last_wall = of(wall);
  }
  add("PROCESSOR", std::to_string(int(part * 100 + 0.5)) + "%");
  PROCESS_MEMORY_COUNTERS memory{};
  memory.cb = sizeof(memory);
  if (K32GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory))) {
    char gigabytes[16];
    std::snprintf(gigabytes, sizeof(gigabytes), "%.1f GB", double(memory.WorkingSetSize) / (1024.0 * 1024 * 1024));
    add("MEMORY", gigabytes);
  }
  static const std::string card = [] {
    DISPLAY_DEVICEA device{};
    device.cb = sizeof(device);
    for (DWORD i = 0; EnumDisplayDevicesA(nullptr, i, &device, 0); ++i) {
      if (device.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) return std::string(device.DeviceString);
    }
    return std::string();
  }();
  if (!card.empty()) add("GRAPHICS CARD", card);
#endif
  return facts;
}

void RuntimeSettingsDialog::DrawFrameRate(ImGuiIO& io) {
  if (const double now = ImGui::GetTime(); now - report_key_at_ > 1) {
    // The report's key is watched on a thread of its own, which goes on when this one hangs.
    report_key_at_ = now;
    const auto chord = rex::ParseKeyChord(keybinds::FirstKey("bfbc2_key_report"));
    const auto held = [&](rex::KeyModifiers m) { return chord && (uint32_t(chord->modifiers) & uint32_t(m)) != 0; };
    SetHangReportKey(chord ? int(chord->key) : 0, held(rex::KeyModifiers::kCtrl), held(rex::KeyModifiers::kShift), held(rex::KeyModifiers::kAlt));
  }
  if (const double left = profiler::Left(); left > 0 && io.DisplaySize.x >= 64 && io.DisplaySize.y >= 64) {
    const Stage s = StageOf(ImGui::GetForegroundDrawList(), io.DisplaySize, 1);
    const look::Ink ink = look::InkOf(s);
    const std::string words = "MEASURING THE PERFORMANCE   " + std::to_string(int(std::ceil(left))) + " S";
    const float w = s.Width(words, 15) + 28;
    s.Box(640 - w * 0.5f, 10, w, 30, s.Color(10, 10, 10, 214));
    s.Box(640 - w * 0.5f, 10, w, 2, ink.orange);
    s.Write(640 - w * 0.5f + 14, 16, words, 15, ink.white);
  }
  auto* gpu = REX_GRAPHICS();
  if (!gpu || !rex::cvar::Query<bool>("show_fps_counter")) return;
  const std::string& wanted = REXCVAR_GET(bfbc2_fps_detail);
  FpsView::Detail detail = wanted == "minimal"    ? FpsView::Detail::kMinimal
                           : wanted == "advanced" ? FpsView::Detail::kAdvanced
                                                  : FpsView::Detail::kSimple;
  // All of it would stand on the menus' own rows.
  if (detail == FpsView::Detail::kAdvanced && MenusOpen()) detail = FpsView::Detail::kSimple;
  if (fps_.Due()) fps_.Set(FrameFacts(detail == FpsView::Detail::kAdvanced));
  fps_.Draw(io, detail, gpu->GetFrameStats().frame_count);
}

// kHidden still supplies absolute coordinates. Leave the system cursor to
// the OS and SDK overlays whenever they take the pointer back.
static void DrawMenuPointer(const ImGuiIO& io, bool exclusive) {
  auto* input = REX_INPUT();
  if (!input || (!exclusive && input->GetPointerModeToApply() != rex::PointerMode::kHidden) ||
      !ImGui::IsMousePosValid(&io.MousePos)) return;
  const float scale = .5f * std::clamp(std::min(io.DisplaySize.x / 1280.f, io.DisplaySize.y / 720.f), 0.85f, 3.f);
  auto* draw = ImGui::GetForegroundDrawList();
  const auto p = [&](float x, float y) {
    return ImVec2(io.MousePos.x + x * scale, io.MousePos.y + y * scale);
  };
  const ImVec2 arrow[]{p(0,0), p(15,13), p(8,13), p(12,21), p(8,23), p(4,15), p(0,20)};
  draw->AddPolyline(arrow, 7, IM_COL32(12, 10, 8, 235), ImDrawFlags_Closed, 3.2f * scale);
  draw->AddConcavePolyFilled(arrow, 7, IM_COL32(255, 144, 12, 255));
  draw->AddTriangleFilled(p(1,2), p(11,11), p(4,10), IM_COL32(255, 212, 112, 255));
}

bool RuntimeSettingsDialog::Draw(ImGuiIO& io) {
  const bool keys_free = !view_.capturing() && !screen_.capturing();
  if (const std::string key = keys_free ? PressedKeyName(false) : std::string(); !key.empty()) {
    // Keep letters available to text fields and the console.
    const bool own = key.size() > 1 && key[0] == 'F' && key[1] >= '1' && key[1] <= '9';
    const char* action = keybinds::ProgramAction(key, io.KeyCtrl, io.KeyShift, io.KeyAlt);
    const bool overlay = action && (std::string_view(action) == "bfbc2_key_console" || std::string_view(action) == "bfbc2_key_debug" ||
                                     std::string_view(action) == "bfbc2_key_runtime" || std::string_view(action) == "bfbc2_key_achievements");
    if ((!io.WantTextInput || own || io.KeyCtrl || io.KeyAlt) &&
        (ui_.IsAnyOverlayVisible() ? overlay : own || !MenusOpen() || (start_.visible() && !PageOpen() && !pages_.dialog_up())))
      ProgramKey(action);
  }
  DrawFrameRate(io);
  DrawHud(io, MenusOpen() || pages_.page_up());
  DrawStart(io);
  if (view_.visible()) view_.Draw(io, true);
  DrawScreen(io);
  if (ui_.IsFocused() && !ui_.IsAnyOverlayVisible()) DrawMenuPointer(io, visible());
  HoldClosingKey();
  return true;
}

void RuntimeSettingsDialog::HoldClosingKey() {
  const double now = ImGui::GetTime();
  if (MenusOpen()) {
    was_open_ = true;
    closing_ = false;
    return;
  }
  if (was_open_) {
    was_open_ = false;
    closing_ = true;
    closing_since_ = now;
  }
  if (!closing_) return;
  bool held = ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsMouseDown(ImGuiMouseButton_Right);
  for (const ImGuiKey key : {ImGuiKey_Escape, ImGuiKey_Backspace, ImGuiKey_Enter, ImGuiKey_KeypadEnter, ImGuiKey_Space}) {
    held = held || ImGui::IsKeyDown(key);
  }
  if (const std::string down = held ? std::string() : PressedKeyName(true); !down.empty()) {
    for (const char* row : {"keybind_start", "bfbc2_vkey_menu"}) {
      const auto keys = keybinds::BoundKeys(row);
      held = held || std::ranges::find(keys, down) != keys.end();
    }
  }
  closing_ = held && now - closing_since_ < 2.0;
}

void RuntimeSettingsDialog::ShowPrivate(PrivatePage page) {
  view_.Hide();
  CloseScreen();
  switch (page) {
    case PrivatePage::kPicker:
      if (pc_.up()) pc_.Close();
      else if (start_.visible()) pc_.Open(PcPages::Page::kHost);
      break;
    case PrivatePage::kCoop:
    case PrivatePage::kTeam: pc_.OpenOnslaught(); break;
    case PrivatePage::kOnlineChoice: pc_.OpenMatches(); break;
    case PrivatePage::kError: pc_.HostFailed(); break;
  }
}

RuntimeSettingsView::RuntimeSettingsView(std::filesystem::path config_path)
    : config_path_(std::move(config_path)) {}

void RuntimeSettingsView::Show() {
  visible_ = true;
  just_shown_ = true;
  status_.clear();
  capture_action_ = -1;
}

void RuntimeSettingsView::Hide() {
  visible_ = false;
  capture_action_ = -1;
}

// Gives an action its keys. A key does one thing, so other actions lose it.
void RuntimeSettingsView::SetKeys(size_t action, const std::vector<std::string>& keys) {
  const auto& target = keybinds::kActions[action];
  if (!Apply(target.cvar, keybinds::JoinKeys(keys))) return;
  std::string shown;
  for (const std::string& key : keys) {
    if (!shown.empty()) shown += ", ";
    shown += keybinds::DisplayName(key);
  }
  std::string message = std::string(target.label) + ": " + (shown.empty() ? "no key" : shown) + ".";
  for (size_t i = 0; i < keybinds::kActions.size(); ++i) {
    if (i == action) continue;
    const auto& other = keybinds::kActions[i];
    auto rest = keybinds::BoundKeys(other.cvar);
    const size_t before = rest.size();
    std::erase_if(rest, [&keys](const std::string& key) {
      return std::find(keys.begin(), keys.end(), key) != keys.end();
    });
    if (rest.size() == before) continue;
    if (!Apply(other.cvar, keybinds::JoinKeys(rest))) return;
    message += std::string(" Taken from \"") + other.label + "\"" + (rest.empty() ? ", which has no key now." : ".");
  }
  keybinds::ReleaseLookKeys();
  status_ = message;
}

void RuntimeSettingsView::DrawKeybinds(unsigned vehicle_context) {
  const bool vehicle = vehicle_context != 0;
  const unsigned mask = vehicle ? vehicle_context : keybinds::kAllVehicles;
  const std::span<const keybinds::Action> actions = vehicle
      ? std::span<const keybinds::Action>(keybinds::kVehicleActions)
      : std::span<const keybinds::Action>(keybinds::kActions);
  ImGui::TextWrapped("Click to change a key, right-click to remove it or use + to add another.");
  // Changes wait until the table is drawn.
  int change = -1;
  std::vector<std::string> new_keys;
  if (ImGui::BeginTable("##keybind-table", 3, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg |
                                                  ImGuiTableFlags_SizingStretchProp)) {
    ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthStretch, 0.40f);
    ImGui::TableSetupColumn("Keys", ImGuiTableColumnFlags_WidthStretch, 0.48f);
    ImGui::TableSetupColumn("##default", ImGuiTableColumnFlags_WidthStretch, 0.12f);
    for (size_t i = 0; i < actions.size(); ++i) {
      const auto& action = actions[i];
      if (!(action.contexts & mask) || !IsLiveSetting(action.cvar)) continue;
      const auto keys = keybinds::BoundKeys(action.cvar);
      const std::string_view row = action.cvar;
      if (const char* group = vehicle                            ? nullptr
                              : row == "keybind_start"           ? "COMMON"
                              : row == "keybind_lstick_up"       ? "MOVEMENT"
                              : row == "keybind_right_trigger"   ? "COMBAT"
                              : row == "keybind_dpad_left"       ? "EQUIPMENT"
                                                                 : nullptr) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextDisabled("%s", group);
      }
      ImGui::PushID(static_cast<int>(i));
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(0);
      ImGui::AlignTextToFramePadding();
      ImGui::TextWrapped("%s", action.label);
      ImGui::TableSetColumnIndex(1);
      for (size_t k = 0; k <= keys.size() && k < 4; ++k) {
        if (k && k % 2 != 0) ImGui::SameLine();
        ImGui::PushID(static_cast<int>(k));
        const bool one_more = k == keys.size();
        if (ImGui::Button(one_more ? "+" : keybinds::DisplayName(keys[k]).c_str())) {
          capture_action_ = (vehicle ? kVehicleCapture : 0) + static_cast<int>(i);
          capture_slot_ = k;
          capture_ready_ = capture_done_ = false;
        }
        if (!one_more && ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
          change = static_cast<int>(i);
          new_keys = keys;
          new_keys.erase(new_keys.begin() + static_cast<std::ptrdiff_t>(k));
        }
        if (ImGui::IsItemHovered()) {
          ImGui::SetTooltip("%s", one_more ? "Add a key" : "Click to change, right-click to remove");
        }
        ImGui::PopID();
      }
      ImGui::TableSetColumnIndex(2);
      const auto standard = keybinds::ParseKeys(action.keys);
      if (keys != standard && ImGui::Button("Default")) {
        change = static_cast<int>(i);
        new_keys = standard;
      }
      ImGui::PopID();
    }
    ImGui::EndTable();
  }
  if (ImGui::Button(vehicle ? "Reset all vehicle and flight keys" : "Reset on-foot keys")) ResetKeys(vehicle);
  if (change >= 0) {
    if (vehicle) SetVehicleKeys(static_cast<size_t>(change), new_keys);
    else SetKeys(static_cast<size_t>(change), new_keys);
  }
}

void RuntimeSettingsView::ResetKeys(bool vehicle) {
  const std::span<const keybinds::Action> actions = vehicle
      ? std::span<const keybinds::Action>(keybinds::kVehicleActions)
      : std::span<const keybinds::Action>(keybinds::kActions);
  for (const auto& action : actions) {
    if (!Apply(action.cvar, action.keys)) return;
  }
  if (!vehicle) keybinds::ReleaseLookKeys();
  status_ = vehicle ? "Vehicle and flight keys reset." : "On-foot keys reset.";
}

// A vehicle action's keys. A key does one thing in a seat, so other vehicle actions lose it.
void RuntimeSettingsView::SetVehicleKeys(size_t action, const std::vector<std::string>& keys) {
  const auto& target = keybinds::kVehicleActions[action];
  if (!Apply(target.cvar, keybinds::JoinKeys(keys))) return;
  std::string message = std::string(target.label) + ": " + (keys.empty() ? "no key" : keybinds::JoinKeys(keys)) + ".";
  for (size_t i = 0; i < keybinds::kVehicleActions.size(); ++i) {
    if (i == action) continue;
    const auto& other = keybinds::kVehicleActions[i];
    if (!(target.contexts & other.contexts)) continue;
    auto rest = keybinds::BoundKeys(other.cvar);
    const size_t before = rest.size();
    std::erase_if(rest, [&keys](const std::string& key) {
      return std::find(keys.begin(), keys.end(), key) != keys.end();
    });
    if (rest.size() == before) continue;
    if (!Apply(other.cvar, keybinds::JoinKeys(rest))) return;
    message += std::string(" Taken from \"") + other.label + "\".";
  }
  status_ = message;
}

void RuntimeSettingsView::DrawCapture(ImGuiIO& io) {
  if (!capturing()) return;
  constexpr const char* kTitle = "Press a key##bfbc2-capture";
  if (!ImGui::IsPopupOpen(kTitle)) ImGui::OpenPopup(kTitle);
  ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always,
                          ImVec2(0.5f, 0.5f));
  if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove |
                                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav)) {
    return;
  }
  const bool vehicle = capture_action_ >= kVehicleCapture;
  const size_t index = static_cast<size_t>(vehicle ? capture_action_ - kVehicleCapture : capture_action_);
  const auto& action = vehicle ? keybinds::kVehicleActions[index] : keybinds::kActions[index];
  // Allow Escape for pause and back. F1 always cancels capture.
  const std::string_view cvar = action.cvar;
  const bool takes_escape = cvar == "keybind_start" || cvar == "keybind_b" || cvar == "bfbc2_vkey_menu";
  ImGui::TextUnformatted(action.label);
  ImGui::Spacing();
  ImGui::TextUnformatted("Press a key, a mouse button or turn the wheel.");
  ImGui::TextDisabled(takes_escape ? "F1 cancels." : "Escape cancels.");

  auto down = [](ImGuiKey key) { return ImGui::IsKeyDown(key); };
  const char* extra = ExtraMouseButtonDown();
  const bool held = !FindKey(down).empty() || io.MouseDown[0] || io.MouseDown[1] || io.MouseDown[2] || extra;
  if (!capture_ready_ || capture_done_) {
    // The click that opened this has to end first. And the new key has to be let
    // go, so that it does not also press something in the menu.
    if (!held) {
      if (capture_done_) {
        capture_action_ = -1;
        ImGui::CloseCurrentPopup();
      }
      capture_ready_ = true;
    }
    ImGui::EndPopup();
    return;
  }

  std::string key = FindKey([](ImGuiKey k) { return ImGui::IsKeyPressed(k, false); });
  if (key.empty() && io.MouseClicked[0]) key = "LMB";
  if (key.empty() && io.MouseClicked[1]) key = "RMB";
  if (key.empty() && io.MouseClicked[2]) key = "MMB";
  if (key.empty() && extra) key = extra;
  if (key.empty() && io.MouseWheel != 0.0f) key = io.MouseWheel > 0.0f ? "WheelUp" : "WheelDown";
  if (key == "F1" || (key == "Escape" && !takes_escape)) {
    capture_done_ = true;
  } else if (keybinds::ProgramAction(key, false, false, false)) {
    status_ = key + " already belongs to the recomp. Choose another key.";
    capture_done_ = true;
  } else if (!key.empty()) {
    auto keys = keybinds::BoundKeys(action.cvar);
    const size_t slot = std::min(capture_slot_, keys.size());
    if (slot < keys.size()) keys[slot] = key;
    else keys.push_back(key);
    // The same key twice: keep the place that was just chosen.
    for (size_t i = keys.size(); i-- > 0;) {
      if (i != slot && keys[i] == key) keys.erase(keys.begin() + static_cast<std::ptrdiff_t>(i));
    }
    if (vehicle) SetVehicleKeys(index, keys);
    else SetKeys(index, keys);
    capture_done_ = true;
  }
  ImGui::EndPopup();
}

bool RuntimeSettingsView::Apply(std::string_view name,
                                  std::string_view value) {
  std::string error;
  if (!SetLiveSetting(config_path_, name, value, error)) {
    status_ = std::move(error);
    return false;
  }
  status_ = "Saved " + std::string(name) + ".";
  if (name.starts_with("keybind_")) {
    bfbc2::pc_ui::OnBindingsChanged();
    bfbc2::pc_text::OnBindingsChanged();
  }
#if BFBC2_HAS_REGPU
  if (name == "vsync" || name == "show_fps_counter" || name == "anisotropic_override" ||
      name == "d3d12_present_frame_limiter" || name == "d3d12_present_frame_limiter_fps")
    RefreshReGpuSettings();
#endif
  return true;
}

bool RuntimeSettingsView::DrawBool(std::string_view name, const char* label,
                                     const char* description) {
  if (!IsLiveSetting(name)) {
    return false;
  }
  bool value = rex::cvar::Query<bool>(name);
  if (ImGui::Checkbox(label, &value)) {
    Apply(name, value ? "true" : "false");
  }
  if (description && ImGui::IsItemHovered()) {
    ImGui::SetTooltip("%s", description);
  }
  return true;
}

void RuntimeSettingsView::SaveRestart(std::string_view name, std::string_view value) {
  const auto* entry = rex::cvar::GetFlagInfo(name);
  if (!entry || entry->lifecycle != rex::cvar::Lifecycle::kRequiresRestart) return;
  const auto old = entry->getter();
  if (!rex::cvar::SetFlagByName(name, value)) {
    status_ = "Could not set " + std::string(name);
  } else if (!rex::cvar::SaveConfigValues(config_path_, {name})) {
    rex::cvar::SetFlagByName(name, old);
    status_ = "Could not save " + std::string(name);
  } else {
    status_ = "Saved. It is used after a restart.";
  }
}

void RuntimeSettingsView::SaveNativeRestart(std::string_view name,
                                            std::string_view value) {
  auto found = REX_SETTINGS().Find(name);
  if (!found) {
    status_ = "Unknown setting '" + std::string(name) + "'.";
    return;
  }
  auto* setting = *found;
  const std::string previous = setting->GetText();
  auto result = setting->SetText(rex::SettingLayer::kRuntime, value);
  if (!result) {
    status_ = result.error().GetDescription();
    return;
  }
  auto saved = REX_SETTINGS().Save(config_path_);
  if (!saved) {
    auto reverted = setting->SetText(rex::SettingLayer::kRuntime, previous);
    status_ = saved.error().GetDescription();
    if (!reverted) {
      status_ += "; rollback failed: ";
      status_ += reverted.error().GetDescription();
    }
    return;
  }
  status_ = "Saved. It is used after a restart.";
}

#if BFBC2_HAS_REGPU
void RuntimeSettingsView::ReGpuGraphics() {
  ImGui::TextColored(ImVec4(1, .72f, .24f, 1), "ReGPU  /  Direct3D 12");
  ImGui::TextDisabled("These settings take effect after restarting BC2.");
  auto combo = [&](const char* key, const char* label, const char* items, int max) {
    int value = std::clamp(rex::cvar::Query<int32_t>(key), 0, max);
    if (ImGui::Combo(label, &value, items)) SaveRestart(key, std::to_string(value));
  };
  auto option = [&](const char* key, const char* label) {
    bool value = rex::cvar::Query<bool>(key);
    if (ImGui::Checkbox(label, &value)) SaveRestart(key, value ? "true" : "false");
  };
  auto slider = [&](const char* key, const char* label, float low, float high) {
    float value = float(rex::cvar::Query<double>(key));
    if (ImGui::SliderFloat(label, &value, low, high, "%.2f", ImGuiSliderFlags_AlwaysClamp))
      SaveRestart(key, std::to_string(value));
  };
#if BFBC2_GRAPHICS_PACK
  constexpr const char* scalers[] = {"off", "fsr1", "fsr3", "dlss"};
  auto scaler = rex::cvar::Query<std::string>("bfbc2_upscaler");
  int selected = scaler == "dlss" ? 3 : scaler == "fsr3" ? 2 : scaler == "fsr1" ? 1 : 0;
  if (ImGui::Combo("Scene upscaler", &selected, "Off\0FSR 1\0FSR 3\0DLSS\0"))
    SaveRestart("bfbc2_upscaler", scalers[selected]);
  combo("bfbc2_upscale_quality", "Quality", "Native AA (DLAA, no FPS gain)\0Quality\0Balanced\0Performance\0Ultra performance\0", 4);
  if (selected != 3) slider("bfbc2_upscale_sharpness", "FSR sharpness", 0.f, 1.f);
  option("bfbc2_frame_generation", "Frame generation (FSR 3, works with DLSS)");
#if BFBC2_HAS_DXR
  combo("bfbc2_ray_effects", "DXR", "Off\0Contact shadows\0Ambient occlusion\0Both\0", 3);
  ImGui::TextDisabled("DXR uses visible surfaces and a camera-relative light.");
#else
  ImGui::TextDisabled("DXR unavailable in this build.");
#endif
  ImGui::TextWrapped("Frame generation and DXR use DLSS or FSR 3. With Off or FSR 1 selected, "
                     "enabling either effect selects FSR 3 Native AA and disables MSAA.");
#endif
  if (rex::cvar::Query<std::string>("bfbc2_upscaler") == "off" &&
      !rex::cvar::Query<bool>("bfbc2_frame_generation") &&
      !rex::cvar::Query<int32_t>("bfbc2_ray_effects")) {
    const auto samples = rex::cvar::Query<int32_t>("bfbc2_msaa");
    int index = samples == 8 ? 3 : samples == 4 ? 2 : samples == 2 ? 1 : 0;
    if (ImGui::Combo("Multisampling", &index, "Off\0" "2x\0" "4x\0" "8x\0"))
      SaveRestart("bfbc2_msaa", std::to_string(1 << index));
  }
  ImGui::Separator();
  combo("bfbc2_look", "Look", "Stock\0Enhanced\0Vivid\0Toon\0Noir\0WW2\0", 5);
  option("bfbc2_enhance", "Enhanced contrast");
  slider("bfbc2_brightness", "Brightness", .5f, 1.5f);
  slider("bfbc2_saturation", "Saturation", 0.f, 2.f);
  ImGui::Separator();
  combo("bfbc2_shader_scope", "Prepare shaders", "Automatic\0Selected map\0All multiplayer\0All installed maps\0", 3);
  ImGui::TextWrapped("Automatic restores recorded pipelines in the background and warms them "
                     "during map loads. The other choices scan whole archives before startup.");
  option("bfbc2_async_shaders", "Compile shaders in the background");
  ImGui::TextWrapped("Objects appear once their shaders are ready instead of freezing "
                     "loading screens and gameplay.");
  option("bfbc2_optimize_shaders", "Optimize shader bytecode");
  ImGui::TextWrapped("Can take much longer to prepare on the first launch. "
                     "Optimized shaders remain cached. Show FPS reports GPU and shader wait times.");
}
#endif

void RuntimeSettingsView::Draw(ImGuiIO& io, bool embedded) {
  if (!visible_) {
    return;
  }

  if (just_shown_) {
    just_shown_ = false;
  } else if (!capturing() && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
    Hide();
    return;
  }

  const float scale = std::max(1.0f, ImGui::GetFontSize() / 16.0f);
  const ImVec2 window_size(760.0f * scale, 620.0f * scale);
  ImGui::SetNextWindowSize(window_size, ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowPos(
      ImVec2((io.DisplaySize.x - window_size.x) * 0.5f,
             (io.DisplaySize.y - window_size.y) * 0.5f),
      ImGuiCond_FirstUseEver);
  if (!embedded) {
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
  }
  ImGui::SetNextWindowBgAlpha(0.96f);

  bool open = true;
  if (!ImGui::Begin("BFBC2 Settings##runtime", &open,
                    ImGuiWindowFlags_NoCollapse | (embedded ? 0 : ImGuiWindowFlags_NoMove |
                        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings))) {
    ImGui::End();
    if (!open) {
      Hide();
    }
    return;
  }

  ImGui::Text("Active renderer: %s", ActiveRendererName().c_str());
  ImGui::TextDisabled("Use BF Recomp Launcher for renderer and resolution changes.");
  ImGui::Separator();

  if (ImGui::BeginTabBar("##settings-tabs")) {
    if (ImGui::BeginTabItem("Video")) {
      DrawBool("vsync", "Vertical sync",
               "Synchronize presentation to the display refresh rate.");
      DrawBool("show_fps_counter", "Show FPS counter");

      if (IsLiveSetting("anisotropic_override")) {
        int anisotropy =
            std::clamp(rex::cvar::Query<int32_t>("anisotropic_override"), -1,
                       5);
        int index = anisotropy + 1;
        if (ImGui::Combo("Texture filtering", &index,
                         kAnisotropyLabels.data(),
                         static_cast<int>(kAnisotropyLabels.size()))) {
          Apply("anisotropic_override", std::to_string(index - 1));
        }
      }

      DrawBool("bfbc2_realtime_frames", "Unlock gameplay FPS",
               "Use elapsed time for client frames. Turn off to restore console timing.");
      DrawBool("bfbc2_smooth_match_camera", "Smooth camera in matches",
               "Multiplayer and Onslaught simulate 30 times a second. Moves the view on every frame between.");
      // Moving objects in front of a camera that jumps would look worse.
      ImGui::BeginDisabled(!rex::cvar::Query<bool>("bfbc2_smooth_match_camera"));
      DrawBool("bfbc2_smooth_match_objects", "Smooth players, bots and vehicles in matches",
               "Shows soldiers, vehicles, weapons and their effects between the 30 steps too. "
               "Needs the smooth camera. Game speed, bots and hits stay the same.");
      ImGui::EndDisabled();
      if (IsLiveSetting("gpu.frame_limit")) {
        const double limit = rex::cvar::Query<double>("gpu.frame_limit");
        bool enabled = limit > 0.0;
        if (ImGui::Checkbox("Limit gameplay FPS", &enabled))
          Apply("gpu.frame_limit", enabled ? "60" : "0");
        int rate = ClosestFrameRateIndex(limit > 0.0 ? limit : 60.0);
        ImGui::BeginDisabled(!enabled);
        if (ImGui::Combo("Gameplay limit", &rate, kFrameRateLabels.data(),
                         static_cast<int>(kFrameRateLabels.size())))
          Apply("gpu.frame_limit", std::to_string(kFrameRates[rate]));
        ImGui::EndDisabled();
      }
      if (IsLiveSetting("bfbc2_menu_fps")) {
        const int32_t fps = rex::cvar::Query<int32_t>("bfbc2_menu_fps");
        constexpr std::array<int32_t, 3> rates = {30, 60, 0};
        constexpr std::array<const char*, 3> labels = {
            "30 FPS", "60 FPS", "Follow gameplay"};
        const std::string current = fps ? std::to_string(fps) + " FPS" : "Follow gameplay";
        if (ImGui::BeginCombo("Main menu limit", current.c_str())) {
          for (size_t i = 0; i < rates.size(); ++i) {
            if (ImGui::Selectable(labels[i], fps == rates[i])) {
              Apply("bfbc2_menu_fps", std::to_string(rates[i]));
            }
          }
          ImGui::EndCombo();
        }
        ImGui::TextDisabled("The lower of the gameplay and main menu limits applies in menus.");
      }
      ImGui::EndTabItem();
    }

#if BFBC2_HAS_REGPU
    if (!embedded && ImGui::BeginTabItem("Graphics")) {
      ReGpuGraphics();
      ImGui::EndTabItem();
    }
#endif
    if (embedded && ImGui::BeginTabItem("Graphics")) {
      const auto* driver = REX_GRAPHICS();
      if (driver && driver->GetDriverName() == "native") {
        ImGui::TextUnformatted("NativeXRenderer (Vulkan)");
        ImGui::TextDisabled("Most NativeXRenderer options take effect after restarting BC2.");
        ImGui::Separator();

        ImGui::TextUnformatted("Upscaling and antialiasing");
        constexpr std::array<const char*, 13> kNativeAaModes = {
            "off", "smaa", "fxaa", "dlaa", "dlss_quality", "dlss_balanced",
            "dlss_performance", "dlss_ultra_performance", "fsr_native",
            "fsr_quality", "fsr_balanced", "fsr_performance", "fsr_ultra_performance"};
        const std::string aa = rex::cvar::Query<std::string>("native_x_renderer.antialiasing");
        int aa_index = NativeAntialiasingIndex(aa);
        if (ImGui::Combo("Antialiasing / upscaler", &aa_index,
                         "Off\0SMAA\0FXAA\0DLAA\0DLSS Quality\0DLSS Balanced\0"
                         "DLSS Performance\0DLSS Ultra Performance\0"
                         "FSR 3.1 Native AA\0FSR 3.1 Quality\0FSR 3.1 Balanced\0"
                         "FSR 3.1 Performance\0FSR 3.1 Ultra Performance\0")) {
          SaveNativeRestart("native_x_renderer.antialiasing", kNativeAaModes[aa_index]);
        }
        if (aa.rfind("dlss", 0) == 0 || aa == "dlaa") {
          constexpr std::array<const char*, 3> kDlssModels = {"", "transformer", "cnn"};
          const std::string model = rex::cvar::Query<std::string>("native_x_renderer.dlss_model");
          int model_index = model == "transformer" ? 1 : model == "cnn" ? 2 : 0;
          if (ImGui::Combo("DLSS model", &model_index, "Default\0Transformer\0CNN\0"))
            SaveNativeRestart("native_x_renderer.dlss_model", kDlssModels[model_index]);
        }
        bool frame_generation = rex::cvar::Query<bool>("native_x_renderer.frame_generation");
        if (ImGui::Checkbox("Frame generation (FSR 3.1)", &frame_generation))
          SaveNativeRestart("native_x_renderer.frame_generation", frame_generation ? "true" : "false");
        if (ImGui::IsItemHovered()) {
          ImGui::SetTooltip("Needs DLSS or FSR 3.1 and the game running at half the display's refresh rate.");
        }
        constexpr std::array<const char*, 3> kNativeScalingModes = {"bilinear", "fsr", "nis"};
        const std::string scaling = rex::cvar::Query<std::string>("native_x_renderer.scaling");
        int scaling_index = scaling == "fsr" ? 1 : scaling == "nis" ? 2 : 0;
        if (ImGui::Combo("Present scaling", &scaling_index,
                         "Bilinear\0FSR 1\0NIS (NVIDIA Image Scaling)\0")) {
          SaveNativeRestart("native_x_renderer.scaling", kNativeScalingModes[scaling_index]);
        }
        float sharpness = static_cast<float>(rex::cvar::Query<double>("native_x_renderer.sharpness"));
        if (ImGui::SliderFloat("Sharpness (-1 = filter default)", &sharpness, -1.f, 1.f,
                               "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
          SaveNativeRestart("native_x_renderer.sharpness", std::to_string(sharpness));
        }
        float resolution_scale =
            static_cast<float>(rex::cvar::Query<double>("native_x_renderer.resolution_scale"));
        if (ImGui::SliderFloat("Render scale (0 = auto)", &resolution_scale, 0.f, 2.f,
                               "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
          SaveNativeRestart("native_x_renderer.resolution_scale", std::to_string(resolution_scale));
        }
        float scene_scale =
            static_cast<float>(rex::cvar::Query<double>("native_x_renderer.scene_scale"));
        if (ImGui::SliderFloat("3D scene scale (0 = full)", &scene_scale, 0.f, 1.f,
                               "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
          SaveNativeRestart("native_x_renderer.scene_scale", std::to_string(scene_scale));
        }

        ImGui::Separator();
        ImGui::TextUnformatted("Presentation (live)");
        constexpr std::array<const char*, 4> kPresentModes = {"", "vsync", "mailbox", "immediate"};
        const std::string present_mode =
            rex::cvar::Query<std::string>("native_x_renderer.present_mode");
        int present_index = 0;
        for (int i = 1; i < 4; ++i) {
          if (present_mode == kPresentModes[i]) present_index = i;
        }
        if (ImGui::Combo("Present mode", &present_index,
                         "Default (mailbox, else immediate)\0V-Sync (FIFO)\0Mailbox\0Immediate (tearing)\0")) {
          Apply("native_x_renderer.present_mode", kPresentModes[present_index]);
        }
        constexpr std::array<const char*, 3> kWindowModes = {"vsync", "mailbox", "immediate"};
        const std::string window_mode =
            rex::cvar::Query<std::string>("native_x_renderer.window_present_mode");
        int window_index = window_mode == "mailbox" ? 1 : window_mode == "immediate" ? 2 : 0;
        if (ImGui::Combo("Windowed V-Sync", &window_index,
                         "V-Sync (FIFO)\0Mailbox\0Immediate (tearing)\0")) {
          Apply("native_x_renderer.window_present_mode", kWindowModes[window_index]);
        }
        if (ImGui::IsItemHovered()) {
          ImGui::SetTooltip("Present mode in a window that does not cover its display, while V-Sync is selected.");
        }
        bool pipeline_storage = rex::cvar::Query<bool>("native_x_renderer.pipeline_storage");
        if (ImGui::Checkbox("Keep shader and pipeline cache between runs", &pipeline_storage))
          SaveNativeRestart("native_x_renderer.pipeline_storage", pipeline_storage ? "true" : "false");
      } else {
        DrawBool("present_dither", "Output dithering");
        DrawBool("present_letterbox", "Preserve aspect ratio");
      if (driver && driver->GetDriverName() == "vulkan") {
        int readback = rex::cvar::Query<std::string>("bfbc2_vk_readback") == "fast" ? 1 : 0;
        if (ImGui::Combo("Resolve readback (next start)", &readback, "Full\0Fast\0"))
          SaveRestart("bfbc2_vk_readback", readback ? "fast" : "full");
        const auto currentReadback = rex::cvar::GetFlagByName("gpu.xenos.readback_resolve");
        ImGui::TextDisabled("Active readback: %s. Full can reduce FPS.", currentReadback.c_str());
#if BC2_VK_TEMPORAL
        ImGui::TextUnformatted("Vulkan upscaling (live)");
        constexpr const char* modes[] = {"off", "dlss", "dlaa", "fsr3", "fsr3_native"};
        const auto currentMode = rex::cvar::Query<std::string>("bfbc2_vk_upscaler");
        int mode = 0;
        for (int i = 1; i < 5; ++i) if (currentMode == modes[i]) mode = i;
        if (ImGui::Combo("Upscaling", &mode, "Off\0DLSS\0DLAA\0FSR 3\0FSR 3 Native AA\0"))
          Apply("bfbc2_vk_upscaler", modes[mode]);
        if (mode) {
          if (mode == 1 || mode == 3) {
            int quality = rex::cvar::Query<int32_t>("bfbc2_vk_quality") - 1;
            if (ImGui::Combo("Upscale quality", &quality, "Quality\0Balanced\0Performance\0"))
              Apply("bfbc2_vk_quality", std::to_string(quality + 1));
          } else {
            ImGui::TextDisabled("Native AA needs 2x render scale for 1440p or 3x for 4K.");
          }
          int sharp = int(std::round(20.0 * rex::cvar::Query<double>("bfbc2_vk_sharpness")));
          if (ImGui::SliderInt("Scene sharpness", &sharp, 0, 20, "%d / 20"))
            Apply("bfbc2_vk_sharpness", std::to_string(sharp / 20.0));
          int fg = rex::cvar::Query<bool>("bfbc2_vk_fsr3fg") ? 2 :
                   rex::cvar::Query<bool>("bfbc2_vk_dlssg") ? 1 : 0;
          if (ImGui::Combo("Frame generation", &fg, "Off\0NVIDIA DLSS 2x\0FSR 3 2x\0")) {
            const auto oldNvidia = rex::cvar::Query<bool>("bfbc2_vk_dlssg");
            const auto oldAmd = rex::cvar::Query<bool>("bfbc2_vk_fsr3fg");
            if (rex::cvar::SetFlagByName("bfbc2_vk_dlssg", fg == 1 ? "true" : "false") &&
                rex::cvar::SetFlagByName("bfbc2_vk_fsr3fg", fg == 2 ? "true" : "false") &&
                rex::cvar::SaveConfigValues(config_path_, {"bfbc2_vk_dlssg", "bfbc2_vk_fsr3fg"})) {
              status_ = "Frame generation saved. Check F2 for active effects.";
            } else {
              rex::cvar::SetFlagByName("bfbc2_vk_dlssg", oldNvidia ? "true" : "false");
              rex::cvar::SetFlagByName("bfbc2_vk_fsr3fg", oldAmd ? "true" : "false");
              status_ = "Could not save frame generation.";
            }
          }
          ImGui::TextDisabled("F2 shows active effects and FPS. Switching modes may briefly pause rendering.");
          ImGui::TextDisabled("Motion is estimated from camera rotation.");
        }
        ImGui::Separator();
        ImGui::TextUnformatted("Vulkan performance");
        ImGui::TextDisabled("Draws wait for their shaders. New shaders can cause brief pauses.");
        const auto threads = rex::cvar::Query<int32_t>("vulkan_pipeline_creation_threads");
        const auto current = threads < 0 ? std::string("Auto") : std::to_string(threads);
        if (ImGui::BeginCombo("Cache loading workers (restart)", current.c_str())) {
          for (int n : {-1, 2, 4, 8}) {
            const auto label = n < 0 ? std::string("Auto") : std::to_string(n);
            if (ImGui::Selectable(label.c_str(), threads == n))
              SaveRestart("vulkan_pipeline_creation_threads", std::to_string(n));
          }
          ImGui::EndCombo();
        }
#else
        ImGui::TextDisabled("This build lacks Vulkan upscaling support.");
#endif
      } else {
        DrawBool("d3d12_submit_on_primary_buffer_end", "Submit each command buffer");
        const int budget = rex::cvar::Query<int32_t>("bfbc2_dx_map_warmup");
        int warmup = budget <= 0 ? 0 : budget <= 384 ? 1 : 2;
        if (ImGui::Combo("Map warmup (next start)", &warmup, "Off\0Standard\0Extended\0"))
          Apply("bfbc2_dx_map_warmup", warmup == 0 ? "0" : warmup == 1 ? "384" : "1024");
#if BC2_DX_NGX
        ImGui::TextUnformatted("Direct3D 12 upscaling (live)");
        DrawBool("bfbc2_dx_dlss", "NVIDIA DLSS Super Resolution",
                 "Uses the completed DX12 frame. Requires an RTX GPU and scene depth.");
        const bool dlss = rex::cvar::Query<bool>("bfbc2_dx_dlss");
        ImGui::BeginDisabled(!dlss);
        int quality = rex::cvar::Query<int32_t>("bfbc2_dx_quality") - 1;
        if (ImGui::Combo("DLSS quality", &quality, "Quality\0Balanced\0Performance\0"))
          Apply("bfbc2_dx_quality", std::to_string(quality + 1));
        int sharp = int(std::round(20.0 * rex::cvar::Query<double>("bfbc2_dx_sharpness")));
        if (ImGui::SliderInt("DLSS sharpness", &sharp, 0, 20, "%d / 20"))
          Apply("bfbc2_dx_sharpness", std::to_string(sharp / 20.0));
        DrawBool("bfbc2_dx_dlssg", "NVIDIA DLSS Frame Generation (2x)",
                 "Includes generated frames in the FPS cap. Disable for a rendered FPS benchmark.");
        if (rex::cvar::Query<bool>("bfbc2_dx_dlssg"))
          DrawBool("bfbc2_dx_adaptive_fg", "Adaptive frame generation",
                   "With a cap, use 2x only when sustained rendered FPS falls below half the cap.");
        ImGui::EndDisabled();
        ImGui::TextDisabled("Gameplay only. F2 shows active effects. Camera motion is estimated.");
#else
        ImGui::TextDisabled("The NVIDIA SDK was unavailable at build time.");
#endif
      }
      }
      ImGui::EndTabItem();
    }

    if (embedded && ImGui::BeginTabItem("Picture")) {
      // Field of view (src/bfbc2_fov.cpp): degrees added to the game's own, live.
      constexpr auto kFov = "bfbc2_fov";
      float fov = static_cast<float>(rex::cvar::Query<double>(kFov));
      if (ImGui::SliderFloat("Field of view", &fov, 0.f, 55.f, fov < 0.5f ? "Game" : "+%.0f degrees",
                             ImGuiSliderFlags_AlwaysClamp)) {
        Apply(kFov, std::to_string(std::round(fov)));
      }
      ImGui::TextDisabled("Live. Wider than the game's own view; aiming and scopes keep their zoom.");
      float seat_fov = static_cast<float>(rex::cvar::Query<double>("bfbc2_vehicle_fov"));
      if (ImGui::SliderFloat("Field of view in vehicles", &seat_fov, 0.f, 55.f, seat_fov < 0.5f ? "Game" : "+%.0f degrees",
                             ImGuiSliderFlags_AlwaysClamp)) {
        Apply("bfbc2_vehicle_fov", std::to_string(std::round(seat_fov)));
      }
      ImGui::TextDisabled("While driving or at a vehicle's gun. A tank's sight fills the screen at the game's own.");
      const auto* picture_driver = REX_GRAPHICS();
      if (picture_driver && picture_driver->GetDriverName() == "native") {
        ImGui::Separator();
        constexpr std::array<const char*, 6> kLooks = {"stock", "enhanced", "vivid", "toon", "noir", "ww2"};
        const std::string look = rex::cvar::Query<std::string>("native_x_renderer.look");
        int look_index = 0;
        for (int i = 0; i < 6; ++i) {
          if (look == kLooks[i]) look_index = i;
        }
        if (ImGui::Combo("Look", &look_index, "Stock\0Enhanced\0Vivid\0Toon\0Noir\0WW2 film\0")) {
          Apply("native_x_renderer.look", kLooks[look_index]);
        }
        ImGui::TextDisabled("Live. Applied to the finished picture, including the HUD.");
        constexpr auto kPictureBrightness = "native_x_renderer.picture_brightness";
        float picture_brightness =
            static_cast<float>(rex::cvar::Query<double>(kPictureBrightness));
        if (ImGui::SliderFloat("Brightness", &picture_brightness, -0.3f, 0.3f, "%.2f",
                               ImGuiSliderFlags_AlwaysClamp)) {
          Apply(kPictureBrightness, std::to_string(picture_brightness));
        }
        ImGui::TextDisabled("Live. Lifts or darkens the finished picture after the look. 0.00 is neutral.");
        constexpr auto kPictureGamma = "native_x_renderer.picture_gamma";
        float picture_gamma = static_cast<float>(rex::cvar::Query<double>(kPictureGamma));
        if (ImGui::SliderFloat("Gamma", &picture_gamma, 0.7f, 1.3f, "%.2f",
                               ImGuiSliderFlags_AlwaysClamp)) {
          Apply(kPictureGamma, std::to_string(picture_gamma));
        }
        ImGui::TextDisabled("Live. Bends midtones without changing black or white. 1.00 is neutral.");
        constexpr auto kGrain = "native_x_renderer.film_grain";
        float grain = static_cast<float>(rex::cvar::Query<double>(kGrain));
        if (ImGui::SliderFloat("Film grain", &grain, 0.f, 1.f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
          Apply(kGrain, std::to_string(grain));
        }
        ImGui::TextDisabled("Live. 0 = off, 1 = original.");
        constexpr auto kBrightness = "native_x_renderer.midtone_brightness";
        float brightness = static_cast<float>(rex::cvar::Query<double>(kBrightness));
        if (ImGui::SliderFloat("Midtone brightness", &brightness, 0.5f, 1.5f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
          Apply(kBrightness, std::to_string(brightness));
        }
        ImGui::TextDisabled("1.00 is neutral. Raise to brighten the picture and HUD while preserving black and white.");
        constexpr auto kShadowLift = "native_x_renderer.shadow_lift";
        float lift = static_cast<float>(rex::cvar::Query<double>(kShadowLift));
        if (ImGui::SliderFloat("Shadow brightness", &lift, 0.f, 2.f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
          Apply(kShadowLift, std::to_string(lift));
        }
        ImGui::TextDisabled("0 keeps the original shadows. Higher values reduce contrast.");
        if (ImGui::Button("Restore original color curve")) {
          if (Apply(kBrightness, "1.0") && Apply(kShadowLift, "0.0")) {
            status_ = "Restored the game's midtones and shadows.";
          }
        }
        ImGui::Separator();
        ImGui::TextUnformatted("Texture detail (restart)");
        float texture_lod =
            static_cast<float>(rex::cvar::Query<double>("native_x_renderer.texture_lod_bias"));
        if (ImGui::SliderFloat("Texture LOD bias", &texture_lod, -2.f, 1.f, "%.2f",
                               ImGuiSliderFlags_AlwaysClamp)) {
          SaveNativeRestart("native_x_renderer.texture_lod_bias", std::to_string(texture_lod));
        }
        if (ImGui::IsItemHovered()) {
          ImGui::SetTooltip("Negative sharpens scene textures; positive softens them. 0 is neutral.");
        }
        float upscaler_lod =
            static_cast<float>(rex::cvar::Query<double>("native_x_renderer.upscaler_lod_bias"));
        if (ImGui::SliderFloat("Upscaler LOD bias", &upscaler_lod, -2.f, 1.f, "%.2f",
                               ImGuiSliderFlags_AlwaysClamp)) {
          SaveNativeRestart("native_x_renderer.upscaler_lod_bias", std::to_string(upscaler_lod));
        }
        if (ImGui::IsItemHovered()) {
          ImGui::SetTooltip("Extra scene texture bias with DLSS, DLAA or FSR 3.1. Negative restores detail.");
        }
      }
      ImGui::Separator();
      ImGui::TextUnformatted("Game picture (restart)");
      constexpr std::array<const char*, 3> kGameStates = {"game", "on", "off"};
      const auto game_toggle = [this, &kGameStates](const char* key, const char* label,
                                                   const char* description) {
        const std::string current = rex::cvar::Query<std::string>(key);
        int state = current == "on" ? 1 : current == "off" ? 2 : 0;
        if (ImGui::Combo(label, &state, "Game\0On\0Off\0")) {
          SaveRestart(key, kGameStates[state]);
        }
        if (description && ImGui::IsItemHovered()) {
          ImGui::SetTooltip("%s", description);
        }
      };
      game_toggle("bfbc2_shadows", "Shadows",
                  "Sets BC2's Render.ShadowsEnable. Game keeps the game's configured value.");
      game_toggle("bfbc2_nice_shadows", "High-quality shadows",
                  "Sets BC2's Render.NiceShadowsEnable. Game keeps the game's configured value.");
      constexpr auto kShadowDistance = "bfbc2_shadow_distance";
      float shadow_distance =
          static_cast<float>(rex::cvar::Query<double>(kShadowDistance));
      if (ImGui::SliderFloat("Shadow distance", &shadow_distance, 0.f, 400.f,
                             shadow_distance < 0.5f ? "Game" : "%.0f",
                             ImGuiSliderFlags_AlwaysClamp)) {
        SaveRestart(kShadowDistance, std::to_string(std::round(shadow_distance)));
      }
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Sets WorldRender.ShadowmapViewDistance. Game keeps the game's configured value; BC2 normally uses about 100 to 150.");
      }
      game_toggle("bfbc2_motion_blur", "Motion blur",
                  "Sets BC2's Render.BlurEnable. Game keeps the game's configured value.");
      game_toggle("bfbc2_foreground_blur", "Foreground blur",
                  "Sets BC2's Render.ForegroundBlurEnable. Game keeps the game's configured value.");
      ImGui::EndTabItem();
    }
    if (embedded && ImGui::BeginTabItem("Effects")) {
      // Camera shake (src/bfbc2_camera_shake.cpp): scales the game's own shake curves, live.
      constexpr auto kCameraShake = "bfbc2_camera_shake";
      float camera_shake = static_cast<float>(rex::cvar::Query<double>(kCameraShake));
      if (ImGui::SliderFloat("Camera shake", &camera_shake, 0.f, 2.f, "%.2f",
                             ImGuiSliderFlags_AlwaysClamp)) {
        Apply(kCameraShake, std::to_string(camera_shake));
      }
      ImGui::TextDisabled("Live. 1.00 is the game's own shake from blasts and hits; 0 disables it.");
      ImGui::Separator();
      const auto* effects_driver = REX_GRAPHICS();
      if (effects_driver && effects_driver->GetDriverName() == "native") {
        ImGui::TextDisabled("NativeXRenderer effects. These take effect after restarting BC2.");
        ImGui::Separator();
        ImGui::TextUnformatted("Ambient occlusion (restart)");
        constexpr std::array<const char*, 5> kAoModes = {"off", "low", "medium", "high", "ultra"};
        const std::string ao = rex::cvar::Query<std::string>("native_x_renderer.ao");
        int ao_index = 0;
        for (int i = 0; i < 5; ++i) {
          if (ao == kAoModes[i]) ao_index = i;
        }
        if (ImGui::Combo("Ambient occlusion", &ao_index, "Off\0Low\0Medium\0High\0Ultra\0"))
          SaveNativeRestart("native_x_renderer.ao", kAoModes[ao_index]);
        if (ao_index > 0) {
          float ao_radius =
              static_cast<float>(rex::cvar::Query<double>("native_x_renderer.ao_radius"));
          if (ImGui::SliderFloat("AO radius (world units)", &ao_radius, 0.f, 100.f,
                                 "%.1f", ImGuiSliderFlags_AlwaysClamp)) {
            SaveNativeRestart("native_x_renderer.ao_radius", std::to_string(ao_radius));
          }
          if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("0 uses the game's profile radius.");
          }
          float ao_strength =
              static_cast<float>(rex::cvar::Query<double>("native_x_renderer.ao_strength"));
          if (ImGui::SliderFloat("AO strength", &ao_strength, 0.f, 3.f, "%.2f",
                                 ImGuiSliderFlags_AlwaysClamp)) {
            SaveNativeRestart("native_x_renderer.ao_strength", std::to_string(ao_strength));
          }
          float ao_bright =
              static_cast<float>(rex::cvar::Query<double>("native_x_renderer.ao_bright"));
          if (ImGui::SliderFloat("AO fade-out luminance", &ao_bright, 0.f, 1.f, "%.2f",
                                 ImGuiSliderFlags_AlwaysClamp)) {
            SaveNativeRestart("native_x_renderer.ao_bright", std::to_string(ao_bright));
          }
          if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Occlusion fades out from this luminance, keeping lamps and fire bright. 1 never fades.");
          }
          const std::string ao_resolution =
              rex::cvar::Query<std::string>("native_x_renderer.ao_resolution");
          int ao_res = ao_resolution == "half" ? 1 : 0;
          if (ImGui::Combo("AO resolution", &ao_res, "Full\0Half\0"))
            SaveNativeRestart("native_x_renderer.ao_resolution", ao_res == 1 ? "half" : "full");
          if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Half costs about a quarter of the work and is enlarged by depth onto the scene.");
          }
          int ao_denoise =
              std::clamp(rex::cvar::Query<int32_t>("native_x_renderer.ao_denoise"), 0, 4);
          if (ImGui::Combo("AO denoise passes", &ao_denoise, "Auto\0" "1\0" "2\0" "3\0" "4\0"))
            SaveNativeRestart("native_x_renderer.ao_denoise", std::to_string(ao_denoise));
          if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Auto uses one pass with DLSS or FSR 3.1, two without.");
          }
          float ao_denoise_blur =
              static_cast<float>(rex::cvar::Query<double>("native_x_renderer.ao_denoise_blur"));
          if (ImGui::SliderFloat("AO denoise blur", &ao_denoise_blur, 0.05f, 10.f, "%.2f",
                                 ImGuiSliderFlags_AlwaysClamp)) {
            SaveNativeRestart("native_x_renderer.ao_denoise_blur", std::to_string(ao_denoise_blur));
          }
          if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("1.20 is XeGTAO's default. Lower blurs the AO grain more; higher keeps more edge detail.");
          }
          bool ao_noise_moves = rex::cvar::Query<bool>("native_x_renderer.ao_noise_moves");
          if (ImGui::Checkbox("AO grain moves", &ao_noise_moves))
            SaveNativeRestart("native_x_renderer.ao_noise_moves", ao_noise_moves ? "true" : "false");
          if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Changes the AO noise every frame without a temporal upscaler. May smooth grain at high FPS or shimmer.");
          }
          bool ao_spare_translucent =
              rex::cvar::Query<bool>("native_x_renderer.ao_spare_translucent");
          if (ImGui::Checkbox("AO spares translucent light", &ao_spare_translucent))
            SaveNativeRestart("native_x_renderer.ao_spare_translucent",
                              ao_spare_translucent ? "true" : "false");
          if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Keeps light from beams, haze and other translucent effects from being darkened by AO.");
          }
        }

        ImGui::Separator();
        ImGui::TextUnformatted("Shadows (restart)");
        float shadow_scale =
            static_cast<float>(rex::cvar::Query<double>("native_x_renderer.shadow_scale"));
        if (ImGui::SliderFloat("Shadow map scale (0 = render scale)", &shadow_scale, 0.f, 4.f,
                               "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
          SaveNativeRestart("native_x_renderer.shadow_scale", std::to_string(shadow_scale));
        }

      } else {
        ImGui::TextDisabled("Effects need NativeXRenderer (Renderer: Automatic or NativeXRenderer).");
      }
      ImGui::Separator();
      ImGui::TextUnformatted("Game effects (restart)");
      constexpr std::array<const char*, 3> kGameStates = {"game", "on", "off"};
      const std::string plant_wind = rex::cvar::Query<std::string>("bfbc2_plant_wind");
      int plant_state = plant_wind == "on" ? 1 : plant_wind == "off" ? 2 : 0;
      if (ImGui::Combo("Plant wind", &plant_state, "Game\0On\0Off\0")) {
        SaveRestart("bfbc2_plant_wind", kGameStates[plant_state]);
      }
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Sets BC2's Overgrowth.WindEnable. Game keeps the game's configured value.");
      }
      ImGui::Separator();
      ImGui::TextUnformatted("Game weather (live)");
      constexpr auto kFog = "bfbc2_fog";
      float fog = static_cast<float>(rex::cvar::Query<double>(kFog));
      if (ImGui::SliderFloat("Fog thickness", &fog, 0.f, 2.f, "%.2f",
                             ImGuiSliderFlags_AlwaysClamp)) {
        Apply(kFog, std::to_string(fog));
      }
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Scales BC2's weather fog density. 1.00 is the game's own; 0 disables fog.");
      }
      constexpr std::array<const char*, 3> kWeatherStates = {"game", "on", "off"};
      const auto weather_toggle = [this, &kWeatherStates](const char* key, const char* label,
                                                         const char* description) {
        const std::string current = rex::cvar::Query<std::string>(key);
        int state = current == "on" ? 1 : current == "off" ? 2 : 0;
        if (ImGui::Combo(label, &state, "Game\0On\0Off\0")) {
          Apply(key, kWeatherStates[state]);
        }
        if (description && ImGui::IsItemHovered()) {
          ImGui::SetTooltip("%s", description);
        }
      };
      weather_toggle("bfbc2_clouds", "Clouds",
                     "Controls BC2's weather cloud layers. Game keeps the weather's own setting.");
      weather_toggle("bfbc2_sky", "Sky",
                     "Controls BC2's weather skydome. Off also hides clouds because they share the weather pass.");
      constexpr auto kSun = "bfbc2_sun";
      float sun = static_cast<float>(rex::cvar::Query<double>(kSun));
      if (ImGui::SliderFloat("Sun brightness", &sun, 0.f, 2.f, "%.2f",
                             ImGuiSliderFlags_AlwaysClamp)) {
        Apply(kSun, std::to_string(sun));
      }
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Scales BC2's weather sun intensity. 1.00 is the game's own; 0 disables the sun.");
      }
      const std::string precipitation = rex::cvar::Query<std::string>("bfbc2_precipitation");
      int precipitation_state = precipitation == "off" ? 1 : 0;
      if (ImGui::Combo("Rain and snow", &precipitation_state, "On\0Off\0")) {
        Apply("bfbc2_precipitation", precipitation_state == 1 ? "off" : "on");
      }
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Off stops BC2's ambient rain and snow emitters; particles already in the air fade out. Switching back On may need a level reload.");
      }
      ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Controls")) {
      bool mnk_enabled = rex::cvar::Query<bool>("mnk_mode");
      if (IsLiveSetting("mnk_mode") &&
          ImGui::Checkbox("Enable mouse and keyboard", &mnk_enabled)) {
        if (Apply("mnk_mode", mnk_enabled ? "true" : "false") &&
            !mnk_enabled && IsLiveSetting("mnk_capture_mouse")) {
          Apply("mnk_capture_mouse", "false");
        }
      }

      ImGui::BeginDisabled(!mnk_enabled);
      DrawBool("mnk_capture_mouse", "Capture mouse while playing");
      DrawBool("mnk_raw_aim", "1:1 infantry mouse aim",
               "Turn a fixed angle per count on foot. Enable capture for raw input.");
      if (IsLiveSetting("mnk_sensitivity")) {
        float sensitivity = static_cast<float>(
            rex::cvar::Query<double>("mnk_sensitivity"));
        if (ImGui::SliderFloat("Mouse sensitivity", &sensitivity, 0.1f, 5.0f,
                               "%.2f",
                               ImGuiSliderFlags_AlwaysClamp)) {
          Apply("mnk_sensitivity", std::to_string(sensitivity));
        }
      }
      const bool direct = IsLiveSetting("mnk_raw_aim") &&
                          rex::cvar::Query<bool>("mnk_raw_aim");
      if (direct) DrawBool("mnk_ads_linked", "Same sensitivity when aiming");
      if (direct && !rex::cvar::Query<bool>("mnk_ads_linked") && IsLiveSetting("mnk_ads_sensitivity")) {
        float ads = static_cast<float>(rex::cvar::Query<double>("mnk_ads_sensitivity"));
        if (ImGui::SliderFloat("Mouse sensitivity when aiming", &ads, 0.1f, 5.0f,
                               "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
          Apply("mnk_ads_sensitivity", std::to_string(ads));
        }
        if (ImGui::IsItemHovered()) {
          ImGui::SetTooltip("The same scale as the mouse sensitivity.");
        }
      }
      if (!direct && IsLiveSetting("mnk_aim_deadzone")) {
        float deadzone = static_cast<float>(
            rex::cvar::Query<double>("mnk_aim_deadzone"));
        if (ImGui::SliderFloat("Aim deadzone compensation", &deadzone, 0.0f,
                               0.6f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
          Apply("mnk_aim_deadzone", std::to_string(deadzone));
        }
        if (ImGui::IsItemHovered()) {
          ImGui::SetTooltip(
              "Skips the game's stick deadzone so small mouse movements "
              "turn the camera. Raise it if slow movements are ignored.");
        }
      }
      if (!direct && IsLiveSetting("mnk_aim_curve")) {
        float curve =
            static_cast<float>(rex::cvar::Query<double>("mnk_aim_curve"));
        if (ImGui::SliderFloat("Aim response curve", &curve, 0.25f, 4.0f,
                               "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
          Apply("mnk_aim_curve", std::to_string(curve));
        }
        if (ImGui::IsItemHovered()) {
          ImGui::SetTooltip(
              "Cancels the game's stick acceleration curve. Raise it if "
              "slow aiming feels too fast.");
        }
      }
      DrawBool("mnk_invert_y", "Invert mouse Y");
      ImGui::EndDisabled();

      DrawBool("hid_rumble_enabled", "Controller vibration");

      ImGui::Separator();
      if (ImGui::BeginTabBar("##PC controls")) {
        if (ImGui::BeginTabItem("On foot")) {
          if (direct) {
            DrawBool("bfbc2_native_keys", "Native infantry keys",
                     "Read keys directly during play. Menus still use the keyboard pad.");
            DrawBool("bfbc2_hold_to_aim", "Hold to aim", "With native keys, turn off to toggle sights with each click.");
            DrawBool("bfbc2_hold_to_crouch", "Hold to crouch", "With native keys, turn off to toggle crouch with each press.");
          } else {
            ImGui::TextDisabled("Stick emulation uses the keyboard pad. Enable 1:1 aim for native infantry keys.");
          }
          ImGui::TextWrapped("Mouse to look. Tap the spot key for orders or hold it for scores. "
                             "In campaign the same button activates binoculars. "
                             "All switch weapon keys cycle the console weapon pair.");
          DrawKeybinds();
          ImGui::EndTabItem();
        }
        for (auto [name, context] : {std::pair{"Vehicles", keybinds::kGround},
                                    std::pair{"Helicopter", keybinds::kPilot},
                                    std::pair{"UAV", keybinds::kUav}}) {
          if (!ImGui::BeginTabItem(name)) continue;
          DrawBool("bfbc2_vehicle_mnk", "Native vehicle controls",
                   "Use the vehicle bindings in all seats. Disable for keyboard pad controls.");
          if (context == keybinds::kGround) {
            const auto aim_slider = [&](const char* id, const char* label) {
              if (!IsLiveSetting(id)) return;
              float value = float(rex::cvar::Query<double>(id));
              if (ImGui::SliderFloat(label, &value, 0.1f, 5.f, "%.2f", ImGuiSliderFlags_AlwaysClamp))
                Apply(id, std::to_string(value));
            };
            aim_slider("bfbc2_turret_sensitivity", "Tank / turret sensitivity");
            aim_slider("bfbc2_gunner_sensitivity", "Gunner sensitivity");
          }
          if (IsLiveSetting("bfbc2_vehicle_mouse_sensitivity")) {
            float sens = static_cast<float>(rex::cvar::Query<double>("bfbc2_vehicle_mouse_sensitivity"));
            if (ImGui::SliderFloat("Aircraft / camera sensitivity", &sens, 0.1f, 5.f, "%.2f", ImGuiSliderFlags_AlwaysClamp))
              Apply("bfbc2_vehicle_mouse_sensitivity", std::to_string(sens));
          }
          DrawBool("bfbc2_vehicle_invert_y", "Invert vehicle mouse Y");
          if (context == keybinds::kPilot)
            ImGui::TextWrapped("Move the mouse sideways to roll and vertically to pitch. Yaw uses the keys below.");
          else if (context == keybinds::kUav)
            ImGui::TextWrapped("On UAV layouts with separate climb and descend controls, these replace reload and alternate fire.");
          else
            ImGui::TextWrapped("Secondary fire operates the Sherman and Chi-Ha coaxial gun. In gunner seats it zooms when available.");
          ImGui::TextWrapped("Common vehicle bindings are shared. The seat keys go to that seat when it is free.");
          DrawKeybinds(context);
          ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
      }
      DrawCapture(ImGui::GetIO());
      ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Audio")) {
      DrawBool("audio_mute", "Mute audio");

      ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("About")) {
      ImGui::TextWrapped(
          "Press F1 or Escape to close this menu. Gameplay input is suppressed while "
          "the menu owns keyboard or mouse input, but the game simulation is "
          "not paused.");
      ImGui::Spacing();
      if (ImGui::Button("Close settings")) {
        Hide();
      }
      ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
  }

  ImGui::Separator();
  if (!status_.empty()) {
    ImGui::TextWrapped("%s", status_.c_str());
  } else {
    ImGui::TextDisabled("Changes apply immediately and are saved automatically.");
  }

  ImGui::End();
  if (!open) {
    Hide();
  }
}

}  // namespace bfbc2
