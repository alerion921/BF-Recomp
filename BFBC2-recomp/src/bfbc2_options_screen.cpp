#include "bfbc2_options_screen.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <string_view>

#include <rex/app/app.h>
#include <rex/cvar.h>
#include <rex/gpu/graphics_system.h>
#include <rex/settings_registry.h>

#include "bfbc2_crosshair.h"
#include "bfbc2_game_font.h"
#include "bfbc2_keybinds.h"
#include "bfbc2_live_settings.h"
#include "bfbc2_settings_dialog.h"
#include "bfbc2_standard_settings.h"
#include "bfbc2_menu_stage.h"
#include "bfbc2_start_menu.h"
#include "bfbc2_ui_bridge.h"

namespace bfbc2 {

UiBridge& GetUiBridge() {
  static UiBridge bridge;
  return bridge;
}

}  // namespace bfbc2

#ifdef _WIN32
// bfbc2_game_ui.cpp in the game module asks for it by name.
extern "C" __declspec(dllexport) bfbc2::UiBridge* Bfbc2UiBridge() { return &bfbc2::GetUiBridge(); }
#endif

namespace bfbc2 {
namespace {

// The page, in stage units (1280 x 720, as the game's movies).
constexpr float kLeft = look::kLeft, kRight = look::kRight, kTabsY = look::kTop - 6, kRowsTop = look::kTop + 42,
                kRowHeight = look::kRow, kValueX = 700;
constexpr int kRowsMost = 13;
constexpr float kRowsEnd = kRowsTop + kRowsMost * kRowHeight;
// The crosshairs' page has a picture of them over its rows, in the room of some of these.
constexpr int kUiTab = 6, kCrosshairTab = 7, kPictureRows = 5;
constexpr float kText = look::kText, kSmall = 14;
constexpr std::array<const char*, 8> kTabs = {"CONTROLS", "GAMEPLAY", "SOUND", "VIDEO", "GRAPHICS", "EFFECTS", "UI", "CROSSHAIR"};

std::string Format(const char* format, double value) {
  char text[64];
  std::snprintf(text, sizeof(text), format, value);
  return text;
}

bool NativeRenderer() {
  const auto* graphics = REX_GRAPHICS();
  return graphics && graphics->GetDriverName() == "native";
}

bool Exists(const std::string& name) { return rex::cvar::Find(name) != nullptr; }

bool InMatch() { return rex::cvar::Query<int32_t>("client_phase") == 2; }

// Two settings that are one choice here: the second gets its value with the first.
struct Twin {
  std::string_view key, twin;
  int times;
};
constexpr Twin kTwins[] = {{"gpu.resolution_scale_x", "gpu.resolution_scale_y", 1},
                           {"gpu.xenos.texture_cache_memory_limit_soft", "gpu.xenos.texture_cache_memory_limit_hard", 2}};

void Sound(UiSound sound) { GetUiBridge().sound = sound; }

// The colours of the match's marks: a bar with white at its left end, then every hue. 0..1 along it, and back.
constexpr const char* kMarkColors[] = {"bfbc2_color_friendly", "bfbc2_color_squad", "bfbc2_color_enemy", "bfbc2_color_flag_own",
                                       "bfbc2_color_flag_enemy", "bfbc2_color_flag_free", "bfbc2_color_bomb_attack", "bfbc2_color_bomb_defend",
                                       "bfbc2_plane_own_colors", "bfbc2_color_plane_friendly", "bfbc2_color_plane_squad",
                                       "bfbc2_color_plane_enemy", "bfbc2_color_plane_free"};
constexpr const char* kCrosshairSettings[] = {
    "bfbc2_crosshair", "bfbc2_crosshair_shotgun", "bfbc2_crosshair_color", "bfbc2_crosshair_opacity", "bfbc2_crosshair_size", "bfbc2_crosshair_width",
    "bfbc2_crosshair_outline", "bfbc2_crosshair_dot", "bfbc2_crosshair_moves", "bfbc2_crosshair_reddot_color", "bfbc2_hitmarker", "bfbc2_hitmarker_color",
    "bfbc2_hitmarker_kills_campaign", "bfbc2_hitmarker_kill_color", "bfbc2_hitmarker_size", "bfbc2_hitmarker_time", "bfbc2_sight_own_color", "bfbc2_sight_color"};
constexpr float kWhitePart = 0.08f;

// The game's own options as it comes (Settings/GameSettings.dbx on the disc), in the order of kGameOptions.
constexpr std::array<double, kGameOptionCount> kGameDefaults = {1, 0.7, 0.7, 1, 0, 1,  // sound
                                                                0.5, 0.5,              // picture
                                                                1, 1, 0, 1,            // game
                                                                0.2, 0, 0, 0, 0, 2};   // controller

// The same value, though a number can be written in more than one way.
bool SameValue(const std::string& a, const std::string& b) {
  if (a == b) return true;
  char *end_a = nullptr, *end_b = nullptr;
  const double x = std::strtod(a.c_str(), &end_a), y = std::strtod(b.c_str(), &end_b);
  return !a.empty() && !b.empty() && !*end_a && !*end_b && std::abs(x - y) < 1e-4;
}

ImVec4 ColorAt(float part) {
  ImVec4 c(0.95f, 0.95f, 0.93f, 1);
  if (part > kWhitePart) ImGui::ColorConvertHSVtoRGB(std::min((part - kWhitePart) / (1 - kWhitePart), 0.999f), 0.70f, 0.97f, c.x, c.y, c.z);
  return c;
}

ImVec4 ColorOf(const std::string& text) {
  const unsigned long value = std::strtoul(text.c_str() + (text.starts_with('#') ? 1 : 0), nullptr, 16);
  return ImVec4(float(value >> 16 & 255) / 255, float(value >> 8 & 255) / 255, float(value & 255) / 255, 1);
}

float PartOf(const std::string& text) {
  const ImVec4 c = ColorOf(text);
  float hue = 0, much = 0, light = 0;
  ImGui::ColorConvertRGBtoHSV(c.x, c.y, c.z, hue, much, light);
  return much < 0.12f ? kWhitePart * 0.5f : kWhitePart + hue * (1 - kWhitePart);
}

std::string ColorText(float part) {
  const ImVec4 c = ColorAt(part);
  char text[8];
  std::snprintf(text, sizeof(text), "%02X%02X%02X", int(c.x * 255 + 0.5f), int(c.y * 255 + 0.5f), int(c.z * 255 + 0.5f));
  return text;
}

}  // namespace

float OptionsScreen::RowsY() const { return kRowsTop + (tab_ == kCrosshairTab ? kPictureRows * kRowHeight : 0); }
int OptionsScreen::RowsShown() const { return kRowsMost - (tab_ == kCrosshairTab ? kPictureRows : 0); }

// ---- What is on the pages

void OptionsScreen::Header(const char* label) {
  Row row;
  row.label = label;
  rows_.push_back(std::move(row));
}

void OptionsScreen::Toggle(const char* key, const char* label, const char* hint, Save save) {
  if (save == Save::kLive ? !IsLiveSetting(key) : !Exists(key)) return;
  Row row;
  row.kind = Kind::kToggle;
  row.key = key;
  row.label = label;
  row.hint = hint;
  row.save = save;
  rows_.push_back(std::move(row));
}

void OptionsScreen::Choice(const char* key, const char* label, const char* hint, Save save,
                           std::vector<std::string> values, std::vector<std::string> names) {
  if (save == Save::kLive ? !IsLiveSetting(key) : !Exists(key)) return;
  Row row;
  row.kind = Kind::kChoice;
  row.key = key;
  row.label = label;
  row.hint = hint;
  row.save = save;
  row.values = std::move(values);
  row.names = std::move(names);
  rows_.push_back(std::move(row));
}

void OptionsScreen::Slider(const char* key, const char* label, const char* hint, Save save, double low, double high,
                           double step, const char* format, const char* low_name) {
  if (save == Save::kLive ? !IsLiveSetting(key) : !Exists(key)) return;
  Row row;
  row.kind = Kind::kSlider;
  row.key = key;
  row.label = label;
  row.hint = hint;
  row.save = save;
  row.low = low;
  row.high = high;
  row.step = step;
  // By the smallest number that it shows, so that it goes where it is clicked. The renderer's keep their coarser steps:
  // each one builds its pictures anew.
  if (const char* point = std::strstr(format, "%."); point && save == Save::kLive) {
    const int digits = point[2] - '0';
    if (digits >= 0 && digits <= 3) row.step = std::min(step, std::pow(10.0, -digits));
  }
  row.format = format;
  row.low_name = low_name;
  rows_.push_back(std::move(row));
}

void OptionsScreen::Colour(const char* key, const char* label, const char* hint) {
  if (!IsLiveSetting(key)) return;
  Row row;
  row.kind = Kind::kColor;
  row.key = key;
  row.label = label;
  row.hint = hint;
  rows_.push_back(std::move(row));
}

void OptionsScreen::GameToggle(size_t option, const char* label, const char* hint) {
  if (!GetUiBridge().options[option].known) return;
  Row row;
  row.kind = Kind::kToggle;
  row.save = Save::kGame;
  row.option = option;
  row.label = label;
  row.hint = hint;
  rows_.push_back(std::move(row));
}

void OptionsScreen::GameSlider(size_t option, const char* label, const char* hint) {
  if (!GetUiBridge().options[option].known) return;
  Row row;
  row.kind = Kind::kSlider;
  row.save = Save::kGame;
  row.option = option;
  row.label = label;
  row.hint = hint;
  row.step = 0.01;  // the game's own pages have 16 places, its settings any
  row.format = "%.0f%%";
  rows_.push_back(std::move(row));
}

void OptionsScreen::GameChoice(size_t option, const char* label, const char* hint, std::vector<std::string> names) {
  if (!GetUiBridge().options[option].known) return;
  Row row;
  row.kind = Kind::kChoice;
  row.save = Save::kGame;
  row.option = option;
  row.label = label;
  row.hint = hint;
  for (size_t i = 0; i < names.size(); ++i) row.values.push_back(std::to_string(i));
  row.names = std::move(names);
  rows_.push_back(std::move(row));
}

void OptionsScreen::Action(const char* name, const char* label, const char* hint) {
  Row row;
  row.kind = Kind::kAction;
  row.key = name;
  row.label = label;
  row.hint = hint;
  rows_.push_back(std::move(row));
}

void OptionsScreen::Fixed(const char* label, const char* hint, std::vector<std::string> keys) {
  Row row;
  row.kind = Kind::kFixed;
  row.label = label;
  row.hint = hint;
  std::erase(keys, std::string());
  row.names = std::move(keys);
  rows_.push_back(std::move(row));
}

void OptionsScreen::BuildControls() {
  Header("Mouse");
  Slider("mnk_sensitivity", "Mouse sensitivity", "How far the soldier turns for a movement of the mouse.", Save::kLive,
         0.1, 5.0, 0.05, "%.2f");
  Toggle("mnk_ads_linked", "Same sensitivity when aiming",
         "On: with sights and scopes the picture moves as fast as without, however far they zoom. Off: aiming has a slider of its own.");
  if (!rex::cvar::Query<bool>("mnk_ads_linked")) {
    Slider("mnk_ads_sensitivity", "Mouse sensitivity when aiming",
           "The same scale as the mouse sensitivity: with the same number it feels the same, also in a scope.", Save::kLive, 0.1, 5.0, 0.05, "%.2f");
  }
  Toggle("mnk_invert_y", "Invert mouse", "Moving the mouse forward looks down.");
  Slider("bfbc2_turret_sensitivity", "Tank / turret sensitivity", "At 1.00 as fast as on foot. The turret's maximum turn speed still applies.", Save::kLive,
         0.1, 5.0, 0.05, "%.2f");
  Slider("bfbc2_gunner_sensitivity", "Gunner sensitivity", "At 1.00 as fast as on foot. Mounted weapons, including heavy machine guns.", Save::kLive,
         0.1, 5.0, 0.05, "%.2f");
  Slider("bfbc2_helicopter_sensitivity", "Helicopter sensitivity", "Pilot pitch and roll. Also applies to aircraft with the same flight controls.", Save::kLive,
         0.1, 5.0, 0.05, "%.2f");
  Slider("bfbc2_uav_sensitivity", "UAV sensitivity", "Mouse aim while operating a UAV.", Save::kLive,
         0.1, 5.0, 0.05, "%.2f");
  Slider("bfbc2_vehicle_camera_sensitivity", "Vehicle camera sensitivity", "Free look in vehicles without a turret.", Save::kLive,
         0.1, 5.0, 0.05, "%.2f");
  Toggle("bfbc2_vehicle_invert_y", "Invert mouse in vehicles", "Moving the mouse forward looks or flies down.");
  Toggle("mnk_capture_mouse", "Keep the mouse in the game", "The pointer stays in the window during play.");
  Toggle("bfbc2_hold_to_aim", "Hold to aim",
         "Hold Aim to use the sights. Turn off to aim with one click and lower the weapon with the next.");
  Toggle("bfbc2_hold_to_crouch", "Hold to crouch",
         "Hold Crouch to stay low and release to stand. Turn off to toggle crouch with each press.");

  Header("Camera");
  Slider("bfbc2_camera_shake", "Camera shake", "From blasts and hits. 1.00 is the game's own.", Save::kLive, 0, 2, 0.05,
         "%.2f", "Off");
  Toggle("bfbc2_head_bob", "Head bob", "The view moves up and down when you walk and run.");

  const auto keys = [this](size_t index, bool vehicle) {
    const keybinds::Action& action = vehicle ? keybinds::kVehicleActions[index] : keybinds::kActions[index];
    if (!IsLiveSetting(action.cvar)) return;
    Row row;
    row.kind = Kind::kKeys;
    row.key = action.cvar;
    row.label = action.label;
    row.hint = "Click a key to change it, + for another one. Click the cross to remove a key.";
    row.action = int(index);
    row.vehicle = vehicle;
    rows_.push_back(std::move(row));
  };
  Header("Menu shortcuts");
  for (size_t i = 0; i < menukeys::kActions.size(); ++i) {
    const auto& action = menukeys::kActions[i];
    Row row;
    row.action = int(i);
    row.kind = Kind::kKeys;
    row.key = action.cvar;
    row.label = action.label;
    row.hint = "Click to rebind, + to add another key. Prompts show the first key. Gameplay bindings are separate.";
    row.menu = true;
    rows_.push_back(std::move(row));
  }
  Action("reset_menu", "Reset menu shortcuts", "Restore only the menu shortcuts.");
  Header("Keys on foot");
  Fixed("Look around", "The mouse turns the soldier.", {"Mouse"});
  for (size_t i = 0; i < keybinds::kActions.size(); ++i) keys(i, false);
  Action("reset_foot", "Reset the keys on foot", "Gives every action on foot its default key again.");
  // What a kind of vehicle has of its own, then what they all have.
  const auto section = [&keys](auto&& belongs) {
    for (size_t i = 0; i < keybinds::kVehicleActions.size(); ++i) {
      if (belongs(keybinds::kVehicleActions[i].contexts)) keys(i, true);
    }
  };
  Header("Keys in tanks, cars and boats");
  Fixed("Turret and camera", "The mouse turns the turret or the gun, and the view.", {"Mouse"});
  section([](unsigned c) { return (c & keybinds::kGround) && !(c & keybinds::kPilot); });
  Header("Keys in helicopters");
  Fixed("Roll and pitch", "The mouse to the sides rolls, forward and back pitches.", {"Mouse"});
  section([](unsigned c) { return c == keybinds::kPilot; });
  Header("Keys for the UAV");
  Fixed("Aim", "The mouse turns the view.", {"Mouse"});
  Fixed("Fly", "The keys for accelerate, brake and turn above.",
        {keybinds::DisplayName(keybinds::FirstKey("bfbc2_vkey_forward")), keybinds::DisplayName(keybinds::FirstKey("bfbc2_vkey_left")),
         keybinds::DisplayName(keybinds::FirstKey("bfbc2_vkey_back")), keybinds::DisplayName(keybinds::FirstKey("bfbc2_vkey_right"))});
  section([](unsigned c) { return c == keybinds::kUav; });
  Header("Keys in every vehicle");
  section([](unsigned c) { return (c & keybinds::kGround) && (c & keybinds::kPilot); });
  Action("reset_vehicle", "Reset the vehicle keys", "Gives every vehicle, helicopter and UAV action its default key again.");

  Header("Keys of the program");
  for (size_t i = 0; i < keybinds::kProgramActions.size(); ++i) {
    const keybinds::Action& action = keybinds::kProgramActions[i];
    if (!IsLiveSetting(action.cvar)) continue;
    Row row;
    row.kind = Kind::kKeys;
    row.key = action.cvar;
    row.label = action.label;
    row.hint = std::string_view(action.cvar) == "bfbc2_key_profile"
                   ? "Watches for 20 seconds where the time of each frame goes and writes it into the log."
               : std::string_view(action.cvar) == "bfbc2_key_report"
                   ? "Writes what every part of the program does into the log, for a game that hangs."
                   : "Click to change. Ctrl, Shift and Alt combinations are supported.";
    row.action = int(i);
    row.program = true;
    rows_.push_back(std::move(row));
  }
  Action("reset_program", "Reset the program's keys", "Gives all of these their default key again.");

}

void OptionsScreen::BuildGameplay() {
  Header("Game");
  GameToggle(kOptSubtitles, "Subtitles", "Shows what is said as text.");
  GameToggle(kOptHints, "Hints", "Shows hints during play.");
  GameToggle(kOptToolTips, "Tooltips", "Shows short explanations in the game.");
  Choice("bfbc2_blood", "Blood", "Game is the console's: small and nearly black. More is redder, larger and stays longer.",
         Save::kRestart, {"off", "game", "more"}, {"Off", "Game", "More"});
  Header("View");
  Slider("bfbc2_fov", "Field of view", "In degrees. 55 is the game's own. Scopes keep the zoom that they have with it.",
         Save::kLive, 0, 55, 1, "%.0f");
  rows_.back().shown_from = 55;
  Slider("bfbc2_vehicle_fov", "Field of view in vehicles",
         "Widens open vehicle views. Enclosed sights keep the game's field of view.",
         Save::kLive, 0, 55, 1, "%.0f");
  rows_.back().shown_from = 55;
  Toggle("bfbc2_turn_tilt", "Tilt when turning", "The view leans over when you turn fast.");
  Header("Smoothness");
  Toggle("bfbc2_smooth_match_camera", "Smooth camera",
         "A match moves 30 times a second. This moves the view on every frame between.");
  if (rex::cvar::Query<bool>("bfbc2_smooth_match_camera")) {
    Toggle("bfbc2_smooth_match_objects", "Smooth players and vehicles",
           "Shows soldiers, vehicles, weapons and effects between the 30 steps too.");
  }
  Header("Start and online");
  Toggle("skip_splash", "Skip the intro", "The main menu comes at once and the game loads behind it.", Save::kNative);
  Toggle("psrestored", "PS Restored", "Signs in to their servers for online games. Off: only matches of your own and of other players here.",
         Save::kNative);
  Toggle("discord_rich_presence", "Discord Rich Presence",
         "Show your activity, mode, map and elapsed time on Discord. Requires the Discord desktop app.");
}

void OptionsScreen::BuildSound() {
  Header("Volume");
  GameSlider(kOptVolume, "Effects", "Weapons, vehicles and the world.");
  GameSlider(kOptMusicVolume, "Music", "The music's volume.");
  GameSlider(kOptDialogueVolume, "Dialogue", "The voices' volume.");
  Toggle("apu.mute", "Mute", "No sound at all.");
  Header("Sound");
  GameChoice(kOptSoundSystem, "Sound system", "What the game mixes its sound for. War tapes is the loud, compressed mix.",
             {"Small", "Medium", "Large", "Headphones", "War tapes"});
  GameChoice(kOptVoLanguage, "Voice language", "Localized or original voices.", {"Localized", "Original"});
  GameChoice(kOptOriginalVo, "Enemy voices", "The enemy team in your language or its own.", {"Localized", "Original"});
}

void OptionsScreen::BuildVideo() {
  Header("Display");
  Choice("ui.fullscreen", "Window mode", "Fullscreen without a border, or a window.", Save::kLive, {"true", "false"}, {"Fullscreen", "Window"});
  Choice("ui.monitor", "Monitor", "The display the game opens on.", Save::kNative, {"0", "1", "2", "3", "4"},
         {"Automatic", "Monitor 1", "Monitor 2", "Monitor 3", "Monitor 4"});
  Choice("ui.resolution", "Output resolution", "The video mode and the window's size. The render scale is under Graphics.", Save::kNative,
         {"720p", "1080p", "1440p", "4k"}, {"720p", "1080p", "1440p", "4K"});
  Toggle("native_x_renderer.fill_screen", "Fill wide displays", "Off: black bars beside the game's 16:9 picture.", Save::kNative);
  Header("Frame rate");
  Toggle("bfbc2_realtime_frames", "Unlocked frame rate", "Off: the console's timing of 30 frames a second.");
  Choice("gpu.frame_limit", "Limit in a match", "The highest frame rate during play.", Save::kLive,
         {"0", "30", "60", "90", "120", "144", "165", "240", "300"},
         {"None", "30", "60", "90", "120", "144", "165", "240", "300"});
  Choice("bfbc2_menu_fps", "Limit in the menus", "The main menu's own limit. The lower of the two applies.", Save::kLive,
         {"30", "60", "0"}, {"30", "60", "As in a match"});
  Toggle("gpu.vsync", "Vertical sync", "Waits for the display. No tearing, at the cost of some delay.");
  if (NativeRenderer()) {
    Choice("native_x_renderer.present_mode", "Presentation", "How finished frames reach the display.", Save::kLive,
           {"", "vsync", "mailbox", "immediate"}, {"Default", "V-Sync", "Mailbox", "Immediate"});
    if (!rex::cvar::Query<bool>("ui.fullscreen")) {
      Choice("native_x_renderer.window_present_mode", "Presentation in a window", "For a window that covers only a part of the display.",
             Save::kNative, {"vsync", "mailbox", "immediate"}, {"V-Sync", "Mailbox", "Immediate"});
    }
  }
  Header("Picture");
  GameSlider(kOptBrightness, "Brightness", "The game's own brightness.");
  GameSlider(kOptContrast, "Contrast", "The game's own contrast.");
  if (!NativeRenderer()) return;
  Choice("native_x_renderer.look", "Look", "Changes the finished picture's colours.", Save::kLive,
         {"stock", "enhanced", "vivid", "toon", "noir", "ww2"}, {"Original", "Enhanced", "Vivid", "Toon", "Noir", "WW2 film"});
  Slider("native_x_renderer.picture_brightness", "Picture brightness", "Lifts or darkens the finished picture. 0.00 is neutral.",
         Save::kLive, -0.3, 0.3, 0.02, "%.2f");
  Slider("native_x_renderer.picture_gamma", "Gamma", "Bends the middle tones, not black or white. 1.00 is neutral.",
         Save::kLive, 0.7, 1.3, 0.02, "%.2f");
  Slider("native_x_renderer.midtone_brightness", "Middle tones", "1.00 is the game's own.", Save::kLive, 0.5, 1.5, 0.05, "%.2f");
  Slider("native_x_renderer.shadow_lift", "Dark areas", "Brightens what is in the shade. 0 keeps the console's dark shade.",
         Save::kLive, 0, 2, 0.05, "%.2f");
  Slider("native_x_renderer.film_grain", "Film grain", "1.00 is the game's own.", Save::kLive, 0, 1, 0.05, "%.2f", "Off");
}

void OptionsScreen::BuildUi() {
  Header("Match display");
  Toggle("bfbc2_hud", "New look in the match", "Crosshairs, ammunition, squad, map and icons in the style of these menus. Off: as the game draws them.");
  Slider("bfbc2_icon_size", "Icon size", "Flags, bombs, players and vehicles with their letters, on the map and in the world. 1.00 is the game's own.", Save::kLive,
         0.3, 2, 0.05, "%.2f");
  Slider("bfbc2_name_size", "Name size", "The names over the players and their bars of health. 1.00 is the game's own.", Save::kLive, 0.3, 2, 0.05,
         "%.2f");
  if (rex::cvar::Query<bool>("bfbc2_hud")) {
    Slider("bfbc2_prompt_size", "Prompt size", "What a match says on the screen: prompts, the bomb's bar, tips, points, awards and who killed whom.",
           Save::kLive, 0.6, 1.6, 0.05, "%.2f");
  }
  if (NativeRenderer() && rex::cvar::Query<bool>("bfbc2_hud")) {
    Colour("bfbc2_color_friendly", "Your team", "Players and vehicles of your team.");
    Colour("bfbc2_color_squad", "Your squad", "The players of your squad, their classes and vehicles.");
    Colour("bfbc2_color_enemy", "Spotted enemies", "Enemies and their vehicles, grenades and targets.");
    Colour("bfbc2_color_flag_own", "Your flags", "Flags that your team has.");
    Colour("bfbc2_color_flag_enemy", "Enemy flags", "Flags that the enemy has.");
    Colour("bfbc2_color_flag_free", "Free flags", "Flags that nobody has.");
    Colour("bfbc2_color_bomb_attack", "Bombs to attack", "Crates to destroy in rush, and the campaign's objectives.");
    Colour("bfbc2_color_bomb_defend", "Bombs to defend", "Crates to defend in rush.");
    Toggle("bfbc2_plane_own_colors", "Airplane icon colours", "Choose separate colours for airplanes on the minimap and in the world. Off uses the team colours.");
    if (rex::cvar::Query<bool>("bfbc2_plane_own_colors")) {
      Colour("bfbc2_color_plane_friendly", "Friendly airplanes", "Airplanes flown by your team.");
      Colour("bfbc2_color_plane_squad", "Squad airplanes", "Airplanes flown by squadmates.");
      Colour("bfbc2_color_plane_enemy", "Enemy airplanes", "Spotted enemy airplanes.");
      Colour("bfbc2_color_plane_free", "Empty airplanes", "Unoccupied airplanes.");
    }
    Action("reset_colors", "Reset the colours", "Gives all of these their default colour again.");
  }
  Header("Frame rate display");
  const std::string fps_key = keybinds::FirstKey("bfbc2_key_fps");
  const std::string fps_hint = fps_key.empty() ? std::string("At the top right. It can have a key, under Controls.")
                                               : "At the top right. Also with " + keybinds::DisplayName(fps_key) + ", which can be changed under Controls.";
  Toggle("show_fps_counter", "Show the frame rate", fps_hint.c_str());
  if (rex::cvar::Query<bool>("show_fps_counter")) {
    Choice("bfbc2_fps_detail", "How much of it", "Minimal: the number. Simple: also the frame's time, the slowest frames and the limit. Advanced: everything.",
           Save::kLive, {"minimal", "simple", "advanced"}, {"Minimal", "Simple", "Advanced"});
  }
}

void OptionsScreen::BuildGraphics() {
  if (NativeRenderer()) {
    Header("Antialiasing and scaling");
    Choice("native_x_renderer.antialiasing", "Antialiasing", "Smooth edges. DLSS and FSR also raise the frame rate.",
           Save::kNative,
           {"off", "smaa", "fxaa", "dlaa", "dlss_quality", "dlss_balanced", "dlss_performance", "dlss_ultra_performance",
            "fsr_native", "fsr_quality", "fsr_balanced", "fsr_performance", "fsr_ultra_performance"},
           {"Off", "SMAA", "FXAA", "DLAA", "DLSS quality", "DLSS balanced", "DLSS performance", "DLSS ultra performance",
            "FSR native", "FSR quality", "FSR balanced", "FSR performance", "FSR ultra performance"});
    const std::string aa = rex::cvar::GetFlagByName("native_x_renderer.antialiasing");
    if (aa.starts_with("dlss") || aa == "dlaa") {
      Choice("native_x_renderer.dlss_model", "DLSS model", "Transformer is the newer one.", Save::kNative,
             {"", "transformer", "cnn"}, {"Default", "Transformer", "CNN"});
    }
    Toggle("native_x_renderer.frame_generation", "Frame generation",
           "FSR 3.1 frames between the game's. Needs DLSS or FSR.", Save::kNative);
    Choice("native_x_renderer.scaling", "Picture scaling", "How the picture is brought to the display's size.",
           Save::kNative, {"bilinear", "fsr", "nis"}, {"Bilinear", "FSR 1", "NIS"});
    Slider("native_x_renderer.sharpness", "Sharpness", "Of the picture scaling.", Save::kNative, -1, 1, 0.05, "%.2f", "Default");
    Slider("native_x_renderer.resolution_scale", "Render scale", "Times the console's 1280 x 720.", Save::kNative, 0, 2,
           0.25, "%.2f", "Auto");
    Slider("native_x_renderer.scene_scale", "3D scene scale", "The part of the render scale the 3D scene uses.",
           Save::kNative, 0, 1, 0.05, "%.2f", "Full");
    Header("Textures");
  }
  Choice("gpu.anisotropic_override", "Texture filtering", "Sharper ground and walls at a distance.", Save::kLive,
         {"-1", "0", "1", "2", "3", "4", "5"}, {"Game", "Off", "1x", "2x", "4x", "8x", "16x"});
  if (NativeRenderer()) {
    Slider("native_x_renderer.texture_lod_bias", "Texture detail", "Lower is sharper, 0 is the game's own.", Save::kNative,
           -2, 1, 0.1, "%.2f");
    Slider("native_x_renderer.upscaler_lod_bias", "Texture detail with DLSS or FSR", "Lower brings back detail.",
           Save::kNative, -2, 1, 0.1, "%.2f");
  }
  Header("View distance");
  Slider("bfbc2_object_range", "Object distance",
         "How far away walls, trees and small things are drawn: 1 is the map's own. Lower gives a higher frame rate, "
         "more than 1 costs a lot on large maps.", Save::kLive,
         0.5, 2, 0.1, "%.1f");
  Header("Shadows");
  const std::vector<std::string> states = {"game", "on", "off"}, names = {"Game", "On", "Off"};
  Choice("bfbc2_shadows", "Shadows", "Game keeps the game's own setting.", Save::kRestart, states, names);
  Choice("bfbc2_nice_shadows", "Fine shadows", "The game's better shadow filter.", Save::kRestart, states, names);
  Slider("bfbc2_shadow_distance", "Shadow distance", "The game's own is about 100 to 150.", Save::kRestart, 0, 400, 10,
         "%.0f", "Game");
  if (!NativeRenderer()) return;
  Slider("native_x_renderer.shadow_scale", "Shadow resolution", "Times the game's own.", Save::kNative, 0, 4, 0.5, "%.1f", "Auto");
  Header("Reflections");
  Choice("bfbc2_reflections", "Reflections", "The world in windows, metal and water.", Save::kRestart, {"off", "game"}, {"Off", "On"});
  Header("Ambient occlusion");
  Choice("native_x_renderer.ao", "Ambient occlusion", "Soft shade in corners and under things.", Save::kNative,
         {"off", "low", "medium", "high", "ultra"}, {"Off", "Low", "Medium", "High", "Ultra"});
  if (rex::cvar::GetFlagByName("native_x_renderer.ao") != "off") {
    Slider("native_x_renderer.ao_strength", "Strength", "How dark the shade is.", Save::kNative, 0, 3, 0.1, "%.1f");
    Slider("native_x_renderer.ao_radius", "Radius", "How far the shade reaches.", Save::kNative, 0, 100, 5, "%.0f", "Game");
    Slider("native_x_renderer.ao_bright", "Fade in bright areas", "Lamps and fire keep their light.", Save::kNative, 0, 1,
           0.05, "%.2f");
    Choice("native_x_renderer.ao_resolution", "Resolution", "Half costs about a quarter.", Save::kNative, {"full", "half"},
           {"Full", "Half"});
    Choice("native_x_renderer.ao_denoise", "Smoothing passes", "Auto: one with DLSS or FSR, two without.", Save::kNative,
           {"0", "1", "2", "3", "4"}, {"Auto", "1", "2", "3", "4"});
    Slider("native_x_renderer.ao_denoise_blur", "Smoothing", "Lower blurs the grain more.", Save::kNative, 0.05, 10, 0.25, "%.2f");
    Toggle("native_x_renderer.ao_noise_moves", "Moving grain", "Smoother at high frame rates, may shimmer.", Save::kNative);
    Toggle("native_x_renderer.ao_spare_translucent", "Spare light effects", "Beams and haze are not darkened.", Save::kNative);
  }
  Header("Shader cache");
  Toggle("native_x_renderer.pipeline_storage", "Keep the shader cache", "Fewer pauses after the first run.", Save::kNative);
}

void OptionsScreen::BuildCrosshair() {
  if (!rex::cvar::Query<bool>("bfbc2_hud")) {
    Header("Crosshair");
    Toggle("bfbc2_hud", "New look in the match", "Crosshairs and hit markers can be chosen with it. Off: as the game draws them.");
    return;
  }
  const bool ring = rex::cvar::GetFlagByName("bfbc2_crosshair_shotgun") == "circle";
  Header("Crosshair");
  Choice("bfbc2_crosshair", "Crosshair", "On foot, when you do not aim. Scopes and vehicles have their own sights.", Save::kLive,
         {"classic", "t", "angled", "circle", "corners", "chevron", "dot"}, {"Classic", "T", "Angled", "Circle", "Corners", "Chevron", "Dot"});
  Choice("bfbc2_crosshair_shotgun", "Shotguns", ring ? "Their pellets land in the circle." : "The same one as other weapons have.", Save::kLive,
         {"circle", "same"}, {"Circle", "As other weapons"});
  Colour("bfbc2_crosshair_color", "Colour", "Of every crosshair on foot, tools and launchers too.");
  Slider("bfbc2_crosshair_opacity", "Opacity", "Lower lets more of the picture through.", Save::kLive, 0.2, 1, 0.05, "%.2f");
  Slider("bfbc2_crosshair_size", "Length", "Of the lines. How far they open is the weapon's. 1.00 is the game's own.", Save::kLive, 0.4, 2.5, 0.1, "%.2f");
  Slider("bfbc2_crosshair_width", "Thickness", "Of the lines.", Save::kLive, 1, 5, 0.5, "%.1f");
  Toggle("bfbc2_crosshair_outline", "Dark edge", "Around the lines, so they can be seen on snow and sky. For the hit marker too.");
  Toggle("bfbc2_crosshair_dot", "Dot in the middle", "Together with any crosshair.");
  Toggle("bfbc2_crosshair_moves", "Opens with the spread", "Shows how far shots can stray while you move and fire. Off: it stands still.");
  Colour("bfbc2_crosshair_reddot_color", "Red dot sights", "The dot in the glass of a red dot sight.");
  Header("Hit marker");
  Choice("bfbc2_hitmarker", "Hit marker", "Shown when you hit somebody.", Save::kLive, {"cross", "slim", "arrows", "circle", "dot", "off"},
         {"Cross", "Slim", "Arrows", "Circle", "Dot", "Off"});
  if (rex::cvar::GetFlagByName("bfbc2_hitmarker") != "off") {
    Colour("bfbc2_hitmarker_color", "Hit", "The marker's colour for a hit.");
    Colour("bfbc2_hitmarker_kill_color", "Kill", "The marker's colour for a kill. It is larger then and stays longer. Always on in multiplayer.");
    Toggle("bfbc2_hitmarker_kills_campaign", "Mark kills in the campaign", "The kill marker in singleplayer too.");
    Slider("bfbc2_hitmarker_size", "Size", "Of the hit marker. 1.00 is the game's own.", Save::kLive, 0.5, 2.5, 0.1, "%.2f");
    Slider("bfbc2_hitmarker_time", "Time", "How long it stays, in seconds.", Save::kLive, 0.1, 1, 0.05, "%.2f s");
  }
  Header("Vehicles");
  Toggle("bfbc2_sight_own_color", "Own colour for their sights", "Off: each vehicle has the game's colour.");
  if (rex::cvar::Query<bool>("bfbc2_sight_own_color")) Colour("bfbc2_sight_color", "Vehicle sights", "Tanks, helicopters, guns and the UAV.");
  Header("All of these");
  Action("reset_crosshair", "Reset the crosshair", "Gives everything on this page its default again.");
}

void OptionsScreen::BuildEffects() {
  const std::vector<std::string> states = {"game", "on", "off"}, names = {"Game", "On", "Off"};
  Header("Weather");
  Slider("bfbc2_fog", "Fog", "1.00 is the game's own.", Save::kLive, 0, 2, 0.05, "%.2f", "Off");
  Slider("bfbc2_sun", "Sun", "1.00 is the game's own.", Save::kLive, 0, 2, 0.05, "%.2f", "Off");
  Choice("bfbc2_clouds", "Clouds", "Game keeps the map's own weather.", Save::kLive, states, names);
  Choice("bfbc2_sky", "Sky", "Off also hides the clouds.", Save::kLive, states, names);
  Choice("bfbc2_precipitation", "Rain and snow", "Off lets what is in the air fade out.", Save::kLive, {"on", "off"}, {"On", "Off"});
  Choice("bfbc2_plant_wind", "Wind in plants", "Game keeps the game's own setting.", Save::kRestart, states, names);
  Header("Blur");
  Choice("bfbc2_motion_blur", "Motion blur", "Game keeps the game's own setting.", Save::kRestart, states, names);
  Choice("bfbc2_foreground_blur", "Foreground blur", "Game keeps the game's own setting.", Save::kRestart, states, names);
}

void OptionsScreen::Build() {
  rows_.clear();
  switch (tab_) {
    case 0: BuildControls(); break;
    case 1: BuildGameplay(); break;
    case 2: BuildSound(); break;
    case 3: BuildVideo(); break;
    case 4: BuildGraphics(); break;
    case kUiTab: BuildUi(); break;
    case kCrosshairTab: BuildCrosshair(); break;
    default: BuildEffects(); break;
  }
  // What a restart is needed for, here to do it.
  if (tab_ >= 3 || tab_ == 1) {
    if (!REX_SETTINGS().GetRestartPending().empty() || restart_) {
      Header("Restart");
      Action("restart", InMatch() ? "Restart when the match is over" : "Restart the game now",
             InMatch() ? "Changes marked with a star wait for it. Leave the match first." : "The changes marked with a star are used then.");
    }
  }
  // A header over nothing.
  for (size_t i = rows_.size(); i-- > 0;) {
    if (rows_[i].kind == Kind::kHeader && (i + 1 == rows_.size() || rows_[i + 1].kind == Kind::kHeader)) {
      rows_.erase(rows_.begin() + std::ptrdiff_t(i));
    }
  }
  selected_ = std::clamp(selected_, 0, std::max(0, int(rows_.size()) - 1));
  if (!rows_.empty() && rows_[size_t(selected_)].kind == Kind::kHeader) selected_ = std::min(selected_ + 1, int(rows_.size()) - 1);
  stale_ = false;
}

// ---- Values

std::string OptionsScreen::Value(const Row& row) const {
  if (row.save == Save::kGame) return Format("%.4f", GetUiBridge().options[row.option].value.load());
  return rex::cvar::GetFlagByName(row.key);
}

double OptionsScreen::Number(const Row& row) const { return std::strtod(Value(row).c_str(), nullptr); }

int OptionsScreen::Chosen(const Row& row) const {
  const std::string value = Value(row);
  for (size_t i = 0; i < row.values.size(); ++i) {
    if (value == row.values[i]) return int(i);
  }
  // Numbers are written in more than one way ("60", "60.0"); a number between two choices shows the nearest.
  char* end = nullptr;
  const double number = std::strtod(value.c_str(), &end);
  if (end == value.c_str()) return 0;
  int nearest = 0;
  double distance = DBL_MAX;
  for (size_t i = 0; i < row.values.size(); ++i) {
    const double d = std::abs(std::strtod(row.values[i].c_str(), nullptr) - number);
    if (!row.values[i].empty() && d < distance) distance = d, nearest = int(i);
  }
  return nearest;
}

void OptionsScreen::Set(const Row& row, const std::string& value) {
  const std::string key = row.key;  // the rows may be built again below
  switch (row.save) {
    case Save::kLive: store_.Apply(key, value); break;
    case Save::kRestart: store_.SaveRestart(key, value), restart_ = true; break;
    case Save::kNative: {
      store_.SaveNativeRestart(key, value);
      restart_ = true;
      for (const Twin& twin : kTwins) {
        if (twin.key == key) store_.SaveNativeRestart(twin.twin, std::to_string(std::atoi(value.c_str()) * twin.times));
      }
      break;
    }
    case Save::kGame: {
      auto& options = GetUiBridge().options;
      const double number = std::strtod(value.c_str(), nullptr);
      const auto put = [&options, number](size_t option) {
        options[option].value = number;
        options[option].changed = true;
      };
      put(row.option);
      break;
    }
  }
  // The slider of its own begins where the shared one is.
  if (key == "mnk_ads_linked" && value == "false") {
    store_.Apply("mnk_ads_sensitivity", Format("%.4f", rex::cvar::Query<double>("mnk_sensitivity")));
  }
  stale_ = true;
}

void OptionsScreen::Step(const Row& row, int direction) {
  switch (row.kind) {
    case Kind::kToggle: {
      const bool on = row.save == Save::kGame ? Number(row) != 0 : Value(row) == "true";
      Sound(kSoundChange);
      Set(row, row.save == Save::kGame ? (on ? "0" : "1") : (on ? "false" : "true"));
      break;
    }
    case Kind::kChoice: {
      const int count = int(row.values.size());
      if (!count) return;
      Sound(kSoundChange);
      Set(row, row.values[size_t((Chosen(row) + direction + count) % count)]);
      break;
    }
    case Kind::kSlider: {
      const double now = Number(row);
      const double next = std::clamp(row.low + std::round((now - row.low) / row.step + direction) * row.step, row.low, row.high);
      if (std::abs(next - now) < row.step * 0.01) return;
      Sound(kSoundChange);
      Set(row, Format("%.4f", next));
      break;
    }
    case Kind::kColor:
      Sound(kSoundChange);
      Set(row, ColorText(std::clamp(PartOf(Value(row)) + float(direction) * 0.02f, 0.f, 1.f)));
      break;
    default: break;
  }
}

void OptionsScreen::Accept(const Row& row) {
  if (row.kind == Kind::kToggle || row.kind == Kind::kChoice) {
    Step(row, 1);
  } else if (row.kind == Kind::kKeys) {
    Bind(row, 0);
  } else if (row.kind == Kind::kAction) {
    if (row.key == "restart") {
      if (InMatch()) return;
      Sound(kSoundSelect);
      install::Restart();
      return;
    }
    Sound(kSoundSelect);
    if (row.key == "reset_menu") {
      for (const auto& action : menukeys::kActions) store_.Apply(action.cvar, action.keys);
      store_.SetStatus("Menu shortcuts restored.");
      return;
    }
    if (row.key == "reset_program") {
      for (const keybinds::Action& action : keybinds::kProgramActions) store_.Apply(action.cvar, action.keys);
      return;
    }
    if (row.key == "reset_crosshair") {
      for (const char* key : kCrosshairSettings) {
        if (const auto* setting = rex::cvar::Find(key)) store_.Apply(key, setting->GetDefaultText());
      }
      return;
    }
    if (row.key == "reset_colors") {
      stale_ = true;
      for (const char* key : kMarkColors) {
        if (const auto* setting = rex::cvar::Find(key)) store_.Apply(key, setting->GetDefaultText());
      }
      return;
    }
    store_.ResetKeys(row.key == "reset_vehicle");
  }
}

// Every setting on the page that is up, the keys too, back to how the game comes.
void OptionsScreen::ResetPage() {
  if (tab_ == 0 && ImGui::GetTime() > sure_until_) {
    // Keys that were chosen one by one do not go with a single press.
    Sound(kSoundMove);
    sure_until_ = ImGui::GetTime() + 5;
    store_.SetStatus("Every key and setting on this page goes back to its default. Select the reset button again to confirm.");
    return;
  }
  sure_until_ = 0;
  Sound(kSoundChange);
  if (tab_ == 0) {
    store_.ResetKeys(false);
    store_.ResetKeys(true);
    for (const auto& action : menukeys::kActions) store_.Apply(action.cvar, action.keys);
    for (const keybinds::Action& action : keybinds::kProgramActions) store_.Apply(action.cvar, action.keys);
  }
  // Some rows are only there with another one's value: again for those that come.
  std::vector<std::string> done;
  for (int pass = 0; pass < 3; ++pass) {
    const std::vector<Row> rows = rows_;
    bool any = false;
    for (const Row& row : rows) {
      if (row.kind == Kind::kHeader || row.kind == Kind::kAction || row.kind == Kind::kFixed || row.kind == Kind::kKeys) continue;
      const std::string name = row.save == Save::kGame ? "game " + std::to_string(row.option) : row.key;
      if (std::ranges::find(done, name) != done.end()) continue;
      done.push_back(name);
      const std::string value = row.save == Save::kGame ? Format("%.4f", kGameDefaults[row.option]) : standard::TextOf(row.key);
      if (SameValue(Value(row), value)) continue;
      Set(row, value);
      any = true;
    }
    if (!any) break;
    Build();
  }
  stale_ = true;
  store_.SetStatus("Everything on this page has its default again.");
}

void OptionsScreen::SetKeys(const Row& row, std::vector<std::string> keys) {
  if (!row.program) {
    if (row.vehicle || row.menu) store_.SetContextKeys(size_t(row.action), keys, row.menu);
    else store_.SetKeys(size_t(row.action), keys);
    return;
  }
  // A key does one of these things: the others lose it.
  if (!store_.Apply(row.key, keybinds::JoinKeys(keys))) return;
  std::string message = row.label + ": " + (keys.empty() ? "no key" : keybinds::JoinKeys(keys)) + ".";
  for (const auto& other : keybinds::kProgramActions) {
    if (row.key == other.cvar) continue;
    auto rest = keybinds::BoundKeys(other.cvar);
    if (!std::erase_if(rest, [&](const std::string& key) { return std::ranges::find(keys, key) != keys.end(); })) continue;
    if (!store_.Apply(other.cvar, keybinds::JoinKeys(rest))) return;
    message += std::string(" Taken from \"") + other.label + "\".";
  }
  store_.SetStatus(message);
}

void OptionsScreen::Bind(const Row& row, size_t slot) {
  Sound(kSoundSelect);
  capture_ = int(&row - rows_.data());
  slot_ = slot;
  capture_ready_ = capture_done_ = false;
}

void OptionsScreen::Unbind(const Row& row, size_t slot) {
  auto keys = keybinds::BoundKeys(row.key.c_str());
  if (slot >= keys.size()) return;
  keys.erase(keys.begin() + std::ptrdiff_t(slot));
  Sound(kSoundChange);
  SetKeys(row, std::move(keys));
}

// ---- Drawing, in stage units

ImU32 OptionsScreen::Color(int r, int g, int b, int a) const { return IM_COL32(r, g, b, int(float(a) * fade_)); }

void OptionsScreen::Box(float x, float y, float w, float h, ImU32 color) { list_->AddRectFilled(At(x, y), At(x + w, y + h), color); }

float OptionsScreen::Width(const std::string& text, float size, bool title) const {
  ImFont* font = title ? game_font::Title() : game_font::Text();
  if (!font) font = ImGui::GetFont();
  return font->CalcTextSizeA(size * scale_, FLT_MAX, 0, text.c_str(), text.c_str() + text.size()).x / scale_;
}

float OptionsScreen::Write(float x, float y, const std::string& text, float size, ImU32 color, bool title) {
  ImFont* font = title ? game_font::Title() : game_font::Text();
  if (!font) font = ImGui::GetFont();
  const ImVec2 at = At(x, y);
  list_->AddText(font, size * scale_, ImVec2(std::round(at.x), std::round(at.y)), color, text.c_str(), text.c_str() + text.size());
  return Width(text, size, title);
}

// A key as the game's prompts show it (bfbc2_pc_ui.cpp): a light cap with dark letters. Returns its width.
float OptionsScreen::KeyCap(float x, float y, const std::string& text, bool lit) {
  return look::KeyCap(OnStage(), x, y, Upper(text), lit);
}

Stage OptionsScreen::OnStage() const { return {list_, left_, top_, scale_, fade_}; }

bool OptionsScreen::Over(float x, float y, float w, float h) const {
  return mouse_x_ >= x && mouse_x_ < x + w && mouse_y_ >= y && mouse_y_ < y + h;
}

void OptionsScreen::DrawRow(const Row& row, float y, bool selected, ImGuiIO& io, bool interactive) {
  const float text_y = y + (look::kPlate - kText) * 0.5f - 1.5f;
  if (row.kind == Kind::kHeader) {
    Write(kLeft, y + 9, Upper(row.label), kSmall, Color(240, 150, 30));
    const float x = kLeft + Width(Upper(row.label), kSmall) + 12;
    Box(x, y + 18, kRight - x, 1, Color(240, 150, 30, 90));
    return;
  }
  const int index = int(&row - rows_.data());
  const bool pressed = interactive && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
  const bool over = interactive && capture_ < 0 && Over(kLeft, y, kRight - kLeft, kRowHeight - 2) && mouse_y_ >= RowsY() && mouse_y_ < kRowsEnd;
  // The chosen row as in the game's pages: an orange plate, dark letters.
  const Stage stage = OnStage();
  look::Plate(stage, kLeft, y, kRight - kLeft, look::kPlate, selected, true, over);
  const ImU32 ink = look::On(stage, selected, true, false);
  const ImU32 weak = selected ? Color(34, 26, 20, 170) : Color(150, 150, 146);
  const bool later = row.save == Save::kNative || row.save == Save::kRestart;
  look::Words(stage, kLeft + 14, y, kValueX - kLeft - 30, look::kPlate, Upper(row.label) + (later ? " *" : ""), ink);

  const auto arrow = [&](float x, bool to_right, bool lit) {
    const float half = 6, middle = y + (kRowHeight - 2) * 0.5f;
    const ImU32 color = lit ? ink : weak;
    if (to_right) list_->AddTriangleFilled(At(x, middle - half), At(x + 9, middle), At(x, middle + half), color);
    else list_->AddTriangleFilled(At(x + 9, middle - half), At(x + 9, middle + half), At(x, middle), color);
  };

  if (row.kind == Kind::kToggle || row.kind == Kind::kChoice) {
    std::string value;
    if (row.kind == Kind::kToggle) value = (row.save == Save::kGame ? Number(row) != 0 : Value(row) == "true") ? "On" : "Off";
    else if (!row.names.empty()) value = row.names[size_t(std::clamp(Chosen(row), 0, int(row.names.size()) - 1))];
    value = Upper(value);
    const float x = kValueX, w = kRight - 20 - x;
    arrow(x, false, over && mouse_x_ >= x - 12 && mouse_x_ < x + w * 0.5f);
    arrow(x + w - 9, true, over && mouse_x_ >= x + w * 0.5f);
    Write(x + (w - Width(value, kText)) * 0.5f, text_y, value, kText, ink);
    if (over && pressed) Step(row, mouse_x_ >= x - 12 && mouse_x_ < x + w * 0.5f ? -1 : 1);
    return;
  }
  if (row.kind == Kind::kSlider) {
    const float x = kValueX, w = 360, middle = y + (kRowHeight - 2) * 0.5f;
    if (over && pressed && mouse_x_ >= x - 10 && mouse_x_ <= x + w + 10) drag_ = index;
    double value = std::clamp(Number(row), row.low, row.high);
    if (drag_ == index) {
      if (interactive && io.MouseDown[0]) {
        const double part = std::clamp(double((mouse_x_ - x) / w), 0.0, 1.0);
        const double next = std::clamp(row.low + std::round(part * (row.high - row.low) / row.step) * row.step, row.low, row.high);
        if (std::abs(next - value) > row.step * 0.01) {
          value = next;
          Set(row, Format("%.4f", next));
        }
      } else {
        drag_ = -1;
        Sound(kSoundChange);
      }
    }
    const float part = float((value - row.low) / (row.high - row.low));
    Box(x, middle - 4, w, 8, selected ? Color(38, 30, 24, 90) : Color(255, 255, 255, 45));
    Box(x, middle - 4, w * part, 8, selected ? Color(38, 30, 24) : Color(236, 140, 22));
    Box(x + w * part - 3, middle - 9, 6, 18, selected ? Color(255, 255, 255) : Color(232, 232, 228));
    std::string shown = row.low_name && value - row.low < row.step * 0.5 ? row.low_name
                        : row.save == Save::kGame                       ? Format(row.format, value * 100)
                                                                        : Format(row.format, value + row.shown_from);
    shown = Upper(shown);
    Write(kRight - 20 - Width(shown, kText), text_y, shown, kText, ink);
    return;
  }
  if (row.kind == Kind::kColor) {
    const float x = kValueX, w = 360, middle = y + (kRowHeight - 2) * 0.5f;
    if (over && pressed && mouse_x_ >= x - 10 && mouse_x_ <= x + w + 10) drag_ = index;
    if (drag_ == index) {
      if (interactive && io.MouseDown[0]) {
        const std::string next = ColorText(std::clamp((mouse_x_ - x) / w, 0.f, 1.f));
        if (next != Value(row)) Set(row, next);
      } else {
        drag_ = -1;
        Sound(kSoundChange);
      }
    }
    const std::string value = Value(row);
    const auto ink_of = [this](ImVec4 c) {
      return Color(int(c.x * 255 + 0.5f), int(c.y * 255 + 0.5f), int(c.z * 255 + 0.5f));
    };
    Box(x - 1, middle - 6, w + 2, 12, Color(10, 10, 10, 200));
    Box(x, middle - 5, w * kWhitePart, 10, ink_of(ColorAt(0)));
    constexpr int kSteps = 48;
    for (int i = 0; i < kSteps; ++i) {
      const float from = kWhitePart + (1 - kWhitePart) * float(i) / kSteps, to = kWhitePart + (1 - kWhitePart) * float(i + 1) / kSteps;
      const ImU32 a = ink_of(ColorAt(from + 0.0001f)), b = ink_of(ColorAt(to));
      list_->AddRectFilledMultiColor(At(x + w * from, middle - 5), At(x + w * to, middle + 5), a, b, b, a);
    }
    const float at = x + w * PartOf(value);
    Box(at - 4, middle - 10, 8, 20, Color(10, 10, 10));
    Box(at - 2.5f, middle - 8.5f, 5, 17, Color(255, 255, 255));
    // The mark itself.
    const float cx = kRight - 36;
    const ImU32 color = ink_of(ColorOf(value));
    list_->AddCircleFilled(At(cx, middle), 11.5f * scale_, Color(10, 10, 10, 220));
    if (row.key.find("_flag_") != std::string::npos || row.key.find("_bomb_") != std::string::npos) {
      list_->AddQuad(At(cx, middle - 7), At(cx + 7, middle), At(cx, middle + 7), At(cx - 7, middle), color, 2.4f * scale_);
    } else if (row.key == "bfbc2_crosshair_reddot_color") {
      list_->AddCircleFilled(At(cx, middle), 4 * scale_, color);
    } else if (row.key.find("_hitmarker_") != std::string::npos) {
      for (const float x1 : {-1.f, 1.f}) {
        for (const float y1 : {-1.f, 1.f}) list_->AddLine(At(cx + x1 * 2.5f, middle + y1 * 2.5f), At(cx + x1 * 6.5f, middle + y1 * 6.5f), color, 2 * scale_);
      }
    } else if (row.key.find("_crosshair_") != std::string::npos || row.key.find("_sight_") != std::string::npos) {
      Box(cx - 8, middle - 1, 5, 2, color);
      Box(cx + 3, middle - 1, 5, 2, color);
      Box(cx - 1, middle - 8, 2, 5, color);
      Box(cx - 1, middle + 3, 2, 5, color);
    } else {
      list_->AddTriangleFilled(At(cx, middle - 7), At(cx, middle + 2.6f), At(cx - 5.5f, middle + 5.5f), color);
      list_->AddTriangleFilled(At(cx, middle - 7), At(cx + 5.5f, middle + 5.5f), At(cx, middle + 2.6f), color);
    }
    return;
  }
  if (row.kind == Kind::kFixed) {
    float x = kValueX;
    for (const std::string& name : row.names) {
      KeyCap(x, y + 5, name, false);
      x += std::max(24.0f, Width(Upper(name), kSmall) + 14) + 8;
    }
    return;
  }
  if (row.kind == Kind::kKeys) {
    const auto keys = keybinds::BoundKeys(row.key.c_str());
    float x = kValueX;
    const size_t caps = std::min<size_t>(keys.size() + 1, 4);
    for (size_t k = 0; k < caps; ++k) {
      const bool more = k == keys.size();
      if (more && !selected && !keys.empty()) break;
      const std::string name = more ? (keys.empty() && !selected ? "None" : "+") : keybinds::DisplayName(keys[k]);
      const float w = std::max(24.0f, Width(Upper(name), kSmall) + 14);
      // The cross behind a key takes it away.
      const float cross = !more && (selected || over) ? 20.f : 0.f;
      const bool off = cross > 0 && over && Over(x + w, y, cross, kRowHeight);
      const bool on = over && !off && Over(x, y, w, kRowHeight);
      if (x + w + cross > kRight - 10) break;
      if (cross > 0) {
        const float cx = x + w + 10, cy = y + (kRowHeight - 2) * 0.5f;
        const ImU32 color = off ? Color(214, 46, 30) : selected ? Color(38, 30, 24) : Color(200, 200, 196);
        list_->AddLine(At(cx - 4.5f, cy - 4.5f), At(cx + 4.5f, cy + 4.5f), color, 2.2f * scale_);
        list_->AddLine(At(cx - 4.5f, cy + 4.5f), At(cx + 4.5f, cy - 4.5f), color, 2.2f * scale_);
        if (off && pressed) {
          Unbind(row, k);
          return;
        }
      }
      if (more && keys.empty() && !selected) Write(x, text_y, Upper(name), kText, weak);
      else KeyCap(x, y + 5, name, on && !selected);
      if (on && pressed) Bind(row, k);
      if (on && !more && interactive && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        Unbind(row, k);
        return;
      }
      x += w + cross + 8;
    }
    if (over && pressed && mouse_x_ < kValueX) Bind(row, 0);
    return;
  }
  arrow(kRight - 29, true, true);
  if (over && pressed) Accept(row);
}

void OptionsScreen::DrawCapture() {
  if (capture_ < 0 || capture_ >= int(rows_.size())) return;
  const Row& row = rows_[size_t(capture_)];
  Box(0, 0, 1280, 720, Color(0, 0, 0, 150));
  Box(340, 270, 600, 170, Color(18, 18, 18, 250));
  Box(340, 270, 600, 4, Color(236, 140, 22));
  const std::string label = Upper(row.label), ask = row.menu || row.program ? "PRESS A KEY" : "PRESS A KEY, A MOUSE BUTTON OR TURN THE WHEEL";
  Write(640 - Width(label, 26) * 0.5f, 298, label, 26, Color(236, 140, 22));
  Write(640 - Width(ask, kText) * 0.5f, 346, ask, kText, Color(232, 232, 228));
  const bool takes_escape = row.key == "keybind_start" || row.key == "keybind_b" || row.key == "bfbc2_vkey_menu" || row.menu;
  const std::string cancel = row.menu ? "RIGHT-CLICK TO CANCEL" : takes_escape ? "F1 CANCELS" : "ESCAPE CANCELS";
  Write(640 - Width(cancel, kSmall) * 0.5f, 394, cancel, kSmall, Color(150, 150, 146));
}

// ---- Input

void OptionsScreen::Open(int page, bool over_game_page) {
  if (page >= 1 && page <= 4 && tab_ != page - 1) {
    tab_ = page - 1;
    selected_ = 0;
    scroll_ = scroll_shown_ = 0;
  }
  visible_ = fresh_ = true;
  over_game_page_ = over_game_page;
  fade_ = 0;
  drag_ = capture_ = -1;
  store_.ClearStatus();
  Build();
}

void OptionsScreen::Close() {
  if (!visible_) return;
  visible_ = false;
  drag_ = capture_ = -1;
  Sound(kSoundBack);
}

void OptionsScreen::Tab(int tab) {
  const int count = int(kTabs.size());
  tab_ = (tab + count) % count;
  selected_ = 0;
  scroll_ = scroll_shown_ = 0;
  drag_ = -1;
  sure_until_ = 0;
  store_.ClearStatus();
  Sound(kSoundTab);
  Build();
}

void OptionsScreen::Move(int direction) {
  int next = selected_;
  do {
    next += direction;
  } while (next >= 0 && next < int(rows_.size()) && rows_[size_t(next)].kind == Kind::kHeader);
  if (next < 0 || next >= int(rows_.size())) {
    if (direction < 0) scroll_ = 0;
    return;
  }
  selected_ = next;
  store_.ClearStatus();
  Sound(kSoundMove);
  // The row and, going up, the header over it stay on the page.
  const int top = selected_ > 0 && rows_[size_t(selected_ - 1)].kind == Kind::kHeader ? selected_ - 1 : selected_;
  scroll_ = std::min(scroll_, float(top));
  scroll_ = std::max(scroll_, float(selected_ - RowsShown() + 1));
}

void OptionsScreen::Capture(ImGuiIO& io) {
  if (capture_ >= int(rows_.size())) {
    capture_ = -1;
    return;
  }
  const Row& row = rows_[size_t(capture_)];
  const char* extra = ExtraMouseButton();
  const bool held = !PressedKeyName(true).empty() || io.MouseDown[0] || io.MouseDown[1] || io.MouseDown[2] || extra;
  if (!capture_ready_ || capture_done_) {
    // What opened this is let go first; then the new key, so that it does nothing else here.
    if (!held) {
      if (capture_done_) capture_ = -1;
      capture_ready_ = true;
    }
    return;
  }
  const bool takes_escape = row.key == "keybind_start" || row.key == "keybind_b" || row.key == "bfbc2_vkey_menu" || row.menu;
  std::string key = PressedKeyName(false);
  if (row.program && (key == "Control" || key == "Shift" || key == "Alt")) return;  // held with the one that follows
  if (key.empty() && io.MouseClicked[0]) key = "LMB";
  if (key.empty() && io.MouseClicked[1]) key = "RMB";
  if (key.empty() && io.MouseClicked[2]) key = "MMB";
  if (key.empty() && extra) key = extra;
  if (key.empty() && io.MouseWheel != 0.0f) key = io.MouseWheel > 0.0f ? "WheelUp" : "WheelDown";
  if (key.empty()) return;
  capture_done_ = true;
  if (row.menu ? key == "RMB" : key == (takes_escape ? "F1" : "Escape")) return;
  if (row.program || row.menu) {
    if (key.size() > 2 && (key == "LMB" || key == "RMB" || key == "MMB" || key.starts_with("Mouse") || key.starts_with("Wheel"))) {
      store_.SetStatus("Choose a key of the keyboard for this.");
      return;
    }
  }
  if (row.program) {
    const auto taken = [&](const auto& actions) -> const char* {
      for (const keybinds::Action& action : actions) {
        const auto bound = keybinds::BoundKeys(action.cvar);
        if (std::ranges::find(bound, key) != bound.end()) return action.label;
      }
      return nullptr;
    };
    const char* other = taken(keybinds::kActions);
    if (!other) other = taken(keybinds::kVehicleActions);
    if (!other) other = taken(menukeys::kActions);
    if (other && !io.KeyCtrl && !io.KeyShift && !io.KeyAlt) {
      store_.SetStatus(keybinds::DisplayName(key) + " is \"" + other + "\" in the game. Choose another key.");
      return;
    }
    if (io.KeyAlt) key = "Alt+" + key;
    if (io.KeyShift) key = "Shift+" + key;
    if (io.KeyCtrl) key = "Ctrl+" + key;
  } else if (const char* action = keybinds::ProgramAction(key, false, false, false)) {
    for (const keybinds::Action& other : keybinds::kProgramActions) {
      if (other.cvar == std::string_view(action)) store_.SetStatus(key + " is \"" + other.label + "\" of the program. Change that key first.");
    }
    return;
  }
  auto keys = keybinds::BoundKeys(row.key.c_str());
  const size_t slot = std::min(slot_, keys.size());
  if (slot < keys.size()) keys[slot] = key;
  else keys.push_back(key);
  for (size_t i = keys.size(); i-- > 0;) {
    if (i != slot && keys[i] == key) keys.erase(keys.begin() + std::ptrdiff_t(i));
  }
  Sound(kSoundSelect);
  SetKeys(row, std::move(keys));
}

void OptionsScreen::Input(ImGuiIO& io) {
  if (capture_ >= 0) {
    Capture(io);
    return;
  }
  if (menukeys::Pressed(menukeys::Back)) {
    Close();
    return;
  }
  if (menukeys::Pressed(menukeys::Previous) || menukeys::Pressed(menukeys::PageUp)) Tab(tab_ - 1);
  if (menukeys::Pressed(menukeys::Next) || menukeys::Pressed(menukeys::PageDown) || menukeys::Pressed(menukeys::Focus)) Tab(tab_ + 1);
  if (menukeys::Pressed(menukeys::Up, true)) Move(-1);
  if (menukeys::Pressed(menukeys::Down, true)) Move(1);
  if (io.MouseWheel != 0.0f) {
    const float most = std::max(0.0f, float(int(rows_.size()) - RowsShown()));
    scroll_ = std::clamp(scroll_ - std::round(io.MouseWheel * 3), 0.0f, most);
  }
  if (rows_.empty()) return;
  const Row row = rows_[size_t(selected_)];
  if (menukeys::Pressed(menukeys::Left, true)) Step(row, -1);
  if (menukeys::Pressed(menukeys::Right, true)) Step(row, 1);
  if (menukeys::Pressed(menukeys::Confirm, false)) Accept(rows_[size_t(selected_)]);
  if (menukeys::Pressed(menukeys::Primary, false)) ResetPage();
  if (row.kind == Kind::kKeys && menukeys::Pressed(menukeys::Delete, false)) {
    const auto keys = keybinds::BoundKeys(row.key.c_str());
    if (!keys.empty()) Unbind(row, keys.size() - 1);
  }
}

void OptionsScreen::Draw(ImGuiIO& io, bool interactive, MenuBackdrop* backdrop) {
  if (io.DisplaySize.x < 64 || io.DisplaySize.y < 64) return;
  scale_ = std::min(io.DisplaySize.x / 1280.0f, io.DisplaySize.y / 720.0f);
  left_ = (io.DisplaySize.x - 1280.0f * scale_) * 0.5f;
  top_ = (io.DisplaySize.y - 720.0f * scale_) * 0.5f;
  mouse_x_ = (io.MousePos.x - left_) / scale_;
  mouse_y_ = (io.MousePos.y - top_) / scale_;
  game_font::Update(*io.Fonts);
  if (const unsigned read = GetUiBridge().options_read.load(); read != options_read_) {
    options_read_ = read;
    stale_ = true;
  }
  if (stale_ && drag_ < 0 && capture_ < 0) Build();
  if (interactive) fade_ = std::min(1.0f, fade_ + io.DeltaTime * 8);

  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(io.DisplaySize);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
  const bool open = ImGui::Begin("##bfbc2-options", nullptr,
                                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                     ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoNav |
                                     (interactive ? 0 : ImGuiWindowFlags_NoMouseInputs));
  ImGui::PopStyleVar(2);
  if (!open) {
    ImGui::End();
    return;
  }
  list_ = ImGui::GetWindowDrawList();

  // The key or click that opened the page does nothing on it.
  if (fresh_ && interactive) {
    fresh_ = false;
    interactive = false;
  }
  if (interactive) Input(io);
  if (!visible_) interactive = false;

  // The backdrop: the game's page behind it must not show through.
  list_->AddRectFilled(ImVec2(0, 0), io.DisplaySize, Color(14, 14, 14, 252));
  if (backdrop) {
    // As the game's own options page: its picture, the page on a dark sheet over it.
    backdrop->Show("op");
    if (backdrop->Draw(list_, io.DisplaySize, fade_)) Box(-2000, -2000, 5280, 4720, Color(8, 8, 8, 196));
  } else {
    list_->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(io.DisplaySize.x, At(0, 100).y), Color(60, 46, 30, 120),
                                   Color(20, 20, 20, 0), Color(20, 20, 20, 0), Color(14, 14, 14, 0));
  }
  look::Title(OnStage(), "BAD COMPANY 2", "OPTIONS", kRight);

  // The tabs.
  const bool pressed = interactive && capture_ < 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
  int clicked_tab = -1;
  float x = kLeft;
  x += KeyCap(x, kTabsY + 4, menukeys::Label(menukeys::Previous), false) + 8;
  for (int i = 0; i < int(kTabs.size()); ++i) {
    const float w = Width(kTabs[size_t(i)], kText) + 32;
    const bool over = interactive && Over(x, kTabsY, w, 30);
    look::Plate(OnStage(), x, kTabsY, w, 30, i == tab_, true, over);
    look::Words(OnStage(), x + 16, kTabsY, w, 30, kTabs[size_t(i)], look::On(OnStage(), i == tab_, true, false));
    if (over && pressed) clicked_tab = i;
    x += w + 4;
  }
  KeyCap(x + 4, kTabsY + 4, menukeys::Label(menukeys::Next), false);

  // The rows: the list glides to where it was scrolled.
  const float most = std::max(0.0f, float(int(rows_.size()) - RowsShown()));
  scroll_ = std::clamp(scroll_, 0.0f, most);
  scroll_shown_ += (scroll_ - scroll_shown_) * std::min(1.0f, io.DeltaTime * 18);
  if (std::abs(scroll_ - scroll_shown_) < 0.01f) scroll_shown_ = scroll_;
  const bool moved = io.MouseDelta.x != 0 || io.MouseDelta.y != 0 || io.MouseWheel != 0;
  if (interactive && capture_ < 0 && drag_ < 0 && moved && Over(kLeft, RowsY(), kRight - kLeft, kRowsEnd - RowsY())) {
    const int row = int(std::floor((mouse_y_ - RowsY()) / kRowHeight + scroll_shown_));
    if (row >= 0 && row < int(rows_.size()) && row != selected_ && rows_[size_t(row)].kind != Kind::kHeader) {
      selected_ = row;
      store_.ClearStatus();
    }
  }
  if (tab_ == kCrosshairTab) crosshair::Preview(OnStage(), kLeft, kRowsTop, kRight - kLeft, kPictureRows * kRowHeight - 8);
  list_->PushClipRect(At(kLeft - 20, RowsY()), At(kRight + 4, kRowsEnd), true);
  for (int i = std::max(0, int(scroll_shown_) - 1); i < int(rows_.size()) && i < int(scroll_shown_) + RowsShown() + 2; ++i) {
    DrawRow(rows_[size_t(i)], RowsY() + (float(i) - scroll_shown_) * kRowHeight, i == selected_, io, interactive);
  }
  list_->PopClipRect();
  if (most > 0) {
    const float height = kRowsEnd - RowsY(), thumb = height * RowsShown() / float(rows_.size());
    Box(kRight + 10, RowsY(), 4, height, Color(255, 255, 255, 24));
    Box(kRight + 10, RowsY() + (height - thumb) * scroll_shown_ / most, 4, thumb, Color(236, 140, 22));
  }

  // The prompts, which can be clicked too.
  const bool hears = interactive && capture_ < 0;
  const int on = look::Prompts(OnStage(), kRight, {{menukeys::Label(menukeys::Back), "BACK"}, {menukeys::Label(menukeys::Confirm), "CHANGE"}, {menukeys::Label(menukeys::Primary), sure_until_ > ImGui::GetTime() ? "PRESS AGAIN" : "DEFAULT (THIS PAGE)"}}, hears ? mouse_x_ : -1,
                               hears ? mouse_y_ : -1);
  // What the row does, or what became of a change.
  if (!rows_.empty()) {
    const Row& row = rows_[size_t(selected_)];
    std::string hint = store_.status().empty() ? row.hint : store_.status();
    if (store_.status().empty() && (row.save == Save::kNative || row.save == Save::kRestart)) hint += InMatch() ? " Saved now, used after a restart." : " Used after a restart.";
    look::Hint(OnStage(), row.label, hint);
  }
  const bool back = on == 0 && pressed, change = on == 1 && pressed, standard = on == 2 && pressed;
  DrawCapture();

  if (interactive && capture_ < 0 && visible_) {
    // A right click that took a key off a row is not Back as well.
    const bool on_key = !rows_.empty() && rows_[size_t(selected_)].kind == Kind::kKeys && mouse_x_ >= kValueX &&
                        Over(kLeft, RowsY(), kRight - kLeft, kRowsEnd - RowsY());
    if (back || (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !on_key)) Close();
    else if (clicked_tab >= 0 && clicked_tab != tab_) Tab(clicked_tab);
    else if (change && !rows_.empty()) Accept(rows_[size_t(selected_)]);
    else if (standard && !rows_.empty()) ResetPage();
  }
  ImGui::End();
}

}  // namespace bfbc2
