#pragma once

// Shared by the game module (bfbc2_game_ui.cpp, on the game's thread) and the executable (bfbc2_options_screen.cpp, on
// the UI thread): the game's menus as the keyboard and mouse layer reads them, and the game's own options as the
// options screen shows them. Numbers only, so nothing is allocated in one module and freed in the other.

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace bfbc2 {

// The game's options (Flash settings.swf): the category and name its script gives setSetting, "GstAudio,Volume,0.8".
struct GameOption {
  const char* category;
  const char* name;
};
enum GameOptionId : size_t {
  kOptVolume, kOptMusicVolume, kOptDialogueVolume, kOptSoundSystem, kOptVoLanguage, kOptOriginalVo,
  kOptBrightness, kOptContrast,
  kOptSubtitles, kOptHints, kOptAimAssist, kOptToolTips,
  kOptSensitivity, kOptInvertSoldier, kOptInvertVehicle, kOptInvertFlight, kOptInvertUav, kOptVibration,
  kGameOptionCount
};
inline constexpr std::array<GameOption, kGameOptionCount> kGameOptions = {{
    {"GstAudio", "Volume"}, {"GstAudio", "MusicVolume"}, {"GstAudio", "DialogueVolume"},
    {"GstAudio", "SoundSystemSize"}, {"GstAudio", "VOLanguage"}, {"GstAudio", "OriginalVOForEnemyTeam"},
    {"GstRender", "Brightness"}, {"GstRender", "Contrast"},
    {"GstGameplay", "Subtitles"}, {"GstGameplay", "HintSystem"}, {"GstGameplay", "AimAssist"},
    {"GstGameplay", "ToolTips"},
    {"GstInput", "Scheme1Sensitivity"}, {"GstInput", "Scheme1FlipY"}, {"GstInput", "Scheme2FlipY"},
    {"GstInput", "Scheme3FlipY"}, {"GstInput", "Scheme4FlipY"}, {"GstInput", "Vibration"},
}};

struct UiBridge {
  // The game's options page that is up: 0 none, 1 controls, 2 gameplay, 3 sound, 4 graphics.
  std::atomic<int> page{0};
  // The options screen is up: the game's menus get no keys meanwhile.
  std::atomic<bool> screen_open{false};
  // The options screen was closed: the game's own page goes back.
  std::atomic<bool> leave{false};
  // A sound of the game's menus to play (UiSound).
  std::atomic<int> sound{0};
  // A menu of the game's has the keyboard and mouse.
  std::atomic<bool> menu{false};
  // Counted when the game's options below were read.
  std::atomic<uint32_t> options_read{0};
  struct Option {
    std::atomic<double> value{0};
    std::atomic<bool> known{false}, changed{false};
  };
  std::array<Option, kGameOptionCount> options;
  // The game's main menu, for the start menu (bfbc2_start_menu.cpp): 1 while it is up and nothing is over it. The
  // entries are written before that and stay as they are while it is 1.
  struct MainEntry {
    char heading[40], name[48], id[32];  // the names are the game's text keys (MENU_MP_PLAY_NOW)
    uint8_t column, row;
  };
  static constexpr int kMainEntries = 48;
  std::array<MainEntry, kMainEntries> entries{};
  std::atomic<int> entry_count{0};
  std::atomic<int> main_menu{0};
  // Choose an entry of it: (column + 1) << 8 | row.
  std::atomic<int> choose{0};
  // One of them is up and takes the keys and the pointer.
  std::atomic<bool> covered{false};

  // The game's in-game menu (Escape in a level), for the PC one (PauseMenu in bfbc2_start_menu.cpp).
  struct PauseRow {
    enum Action : uint8_t { kGame, kResume, kOptions, kBrowser };
    char text[48], hint[48];  // the game's text keys
    uint8_t action;
    uint8_t choose;           // what pause_choose takes for it
    bool disabled;
  };
  struct Pause {
    PauseRow rows[8];
    int count;
    bool campaign, failed;
    char map[64], mode[64];                        // the level and the kind of game
    char title[96], text[200];                     // the objective, or why the mission failed; online: the team
    char side[4][200];                             // the campaign's side objectives
    int sides;
    int stations, stations_all, weapons, weapons_all;  // found in this mission; -1: not known
  };
  // Held for a copy only.
  std::atomic_flag pause_lock = ATOMIC_FLAG_INIT;
  Pause pause_info{};
  std::atomic<bool> pause{false};       // it is up
  std::atomic<int> pause_choose{0};     // choose one: PauseRow::choose
  std::atomic<bool> pause_back{false};  // go back to the game

  // A page of the game's as text, for bfbc2_page_view.cpp (its fields: bfbc2_game_pages.h). version 0: none.
  struct Sheet {
    std::atomic_flag lock = ATOMIC_FLAG_INIT;
    std::atomic<uint32_t> version{0};
    uint32_t size = 0;
    char text[65536]{};
  };
  Sheet page_sheet, dialog_sheet;
  // The question's button that Enter takes, counted from the first.
  std::atomic<int> dialog_focus{0};
  // The movie of a level is there (not only the one that loads it).
  std::atomic<bool> level_there{false};
  // A question or page of the game's that is shown as the game has it (the licence, an account's form).
  std::atomic<bool> raw{false};
  // What can be clicked on them, in stage units, as they were drawn last; the later ones lie over the earlier ones.
  struct Hit {
    float x, y, w, h;
    uint32_t action;  // MakeAction
  };
  static constexpr int kMaxHits = 512;
  std::atomic_flag hits_lock = ATOMIC_FLAG_INIT;
  std::array<Hit, kMaxHits> hits{};
  int hit_count = 0;
  // The servers of PS Restored as its plugin has them, while its browser is up (bfbc2_server_page.cpp shows them).
  struct Server {
    char name[36], map[24], mode[20];
    uint16_t players, most;
    uint32_t id;
  };
  static constexpr int kMaxServers = 100;
  // Held for a copy only.
  std::atomic_flag servers_lock = ATOMIC_FLAG_INIT;
  std::array<Server, kMaxServers> servers{};
  int server_count = 0;
  std::atomic<int> server_state{-1};      // -1 not signed in, 0 asking, 1 there, 2 no answer
  std::atomic<uint32_t> servers_version{0};
  std::atomic<bool> browser_up{false};    // the plugin's browser is open in the game's menu behind ours
  std::atomic<int> browse_join{0};        // join one of servers: its place + 1
  std::atomic<bool> browse_refresh{false}, browse_back{false};

  // Hosting (bfbc2_server.cpp in the game module): what the game's own server does with a match. The maps are played in
  // turn, folder names as MP_001; empty: the game's way.
  struct Hosting {
    std::atomic<bool> on{false};
    char maps[32][24]{};
    int map_count = 0, map = 0;             // the one that is played
    std::atomic<int> port{0};               // the server's own UDP port
    std::atomic<int> tickets{100};          // of the level's own, in percent
    std::atomic<int> round{0};              // counted at each change of the map
  };
  Hosting hosting;
  std::atomic<int> players_seen{0};         // addresses that sent the server something in the last seconds

  // The names on the scoreboard of the match (for the friends page), \n between them.
  std::atomic_flag match_lock = ATOMIC_FLAG_INIT;
  char match_players[2048]{};
  std::atomic<uint32_t> match_version{0};

  // A form of the game's with text to type: the licence, an account's, a code (bfbc2_page_view.cpp).
  struct Typed {
    int field;
    char text[128];
  };
  std::atomic_flag typed_lock = ATOMIC_FLAG_INIT;
  Typed typed{};
  std::atomic<uint32_t> typed_version{0};
  std::atomic<int> form_press{0};           // a button of it, by its code

  // What a match shows on the screen, for the PC look of it (bfbc2_game_hud.cpp reads it, bfbc2_hud_view.cpp draws it).
  struct Hud {
    struct Mate {
      char name[32];
      int8_t kit;            // 0 assault, 1 engineer, 2 recon, 4 medic; -1: dead
      bool leader, vehicle;
    };
    bool ammo, low;          // the ammunition is shown; little is left in the magazine
    int clip, reserve, grenades;  // grenades -1: not shown
    char weapon[48];         // a text key, or its name
    bool looking;            // for a squad
    int mate_count;
    Mate mates[4];
    bool map, conquest;      // the small map is up; its head has the teams and the flags
    char team[2][28];        // text keys: the own one, the other
    int tickets[2];
    int flags;
    uint8_t flag[8];         // 0 nobody's, 1 the other team's, 2 the own
    bool flag_blinks[8];
    bool capture, capture_own;
    float capture_part;
  };
  std::atomic_flag hud_lock = ATOMIC_FLAG_INIT;
  Hud hud{};
  std::atomic<bool> hud_up{false};          // it is on the screen now
  std::atomic<bool> hud_on{false};          // the setting (bfbc2_hud): the game's own parts are hidden
  std::atomic<bool> conquest{false};        // the match is about flags (else bombs, or the campaign's objectives)
  std::atomic<float> icon_size{1};          // of the icons on the small map and in the world (bfbc2_icon_size)

  // Where the pointer is on the stage while the game's menus have it.
  std::atomic<float> pointer_x{-1}, pointer_y{-1};
  // Where the program's own menus see it, on the same stage: known before it moves on a page that just opened.
  std::atomic<float> mouse_x{-1}, mouse_y{-1};
  // Counted at each update of the game's interface.
  std::atomic<uint32_t> updates{0};
  // What the pointer is over in the game's menu, in stage units (1280 x 720).
  std::atomic<bool> hover{false};
  std::atomic<float> hover_x{0}, hover_y{0}, hover_w{0}, hover_h{0};
};

// A click on a page: a prompt's button (its code), a row (list, row), a value's arrows (left or right, list, row), a
// tab, a tile of a grid (its place in the game's grid).
enum class UiAction : uint32_t { kNone, kPrompt, kRow, kLess, kMore, kTab, kTile };
constexpr uint32_t MakeAction(UiAction kind, uint32_t a, uint32_t b) {
  return static_cast<uint32_t>(kind) << 28 | (a & 0xFFF) << 16 | (b & 0xFFFF);
}

enum UiSound : int { kSoundNone, kSoundMove, kSoundChange, kSoundSelect, kSoundBack, kSoundTab };

// The executable's one, for the game module (exported as Bfbc2UiBridge).
UiBridge& GetUiBridge();

}  // namespace bfbc2
