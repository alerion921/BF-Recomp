#pragma once

// Shared by the game module (bfbc2_game_ui.cpp, on the game's thread) and the executable (bfbc2_options_screen.cpp, on
// the UI thread): the game's menus as the keyboard and mouse layer reads them, and the game's own options as the
// options screen shows them. Numbers only, so nothing is allocated in one module and freed in the other.

#include <array>
#include <chrono>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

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
  // What was chosen is not carried out any more: its page was left before it was there.
  std::atomic<bool> choice_dropped{false};
  // Whose menu and music the main menu has, by the heading of ours: 0 the game's own choice, 1 Bad Company 2,
  // 2 Vietnam. The game changes it with the column its own menu is on, and starts the music again each time.
  std::atomic<int> menu_mod{0};
  // Ours covers a page of the game's that is not one of ours: it gets no clicks and only Back.
  std::atomic<bool> hidden{false};
  // The way into a match may have begun: a server was chosen, or an online page was the last one. Nothing of the game's
  // shows until the match loads or the menu is back.
  std::atomic<bool> joining{false}, online_page{false};
  // The server answered: the level's page or the level is there. give_up: go back to the menu instead of waiting on.
  std::atomic<bool> options_asked{false};  // the options, from a page of the match
  std::atomic<bool> level_known{false}, give_up{false};
  std::atomic<bool> enter_battle{false};
  // The level that loads, as its folder is called; empty: not known yet.
  std::atomic_flag loading_lock = ATOMIC_FLAG_INIT;
  char loading_level[64]{};
  // One of them is up and takes the keys and the pointer.
  std::atomic<bool> covered{false};

  // The game's in-game menu (Escape in a level), for the PC one (PauseMenu in bfbc2_start_menu.cpp).
  struct PauseRow {
    enum Action : uint8_t { kGame, kResume, kOptions, kBrowser, kAdmin, kLoadout };
    char text[48], hint[48];  // the game's text keys
    uint8_t action;
    uint8_t choose;           // what pause_choose takes for it
    bool disabled;
  };
  struct Pause {
    PauseRow rows[10];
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
  std::atomic<bool> pause_asked{false};  // gameplay's Pause / menu binding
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
    char maps[32][33]{};
    uint32_t marks[32]{};                   // of a map pack's map: the size of its level file; else 0
    int map_count = 0, map = 0;             // the one that is played
    std::atomic<int> port{0};               // the server's own UDP port
    std::atomic<int> tickets{100};          // of the level's own, in percent
    std::atomic<int> difficulty{-1};        // Onslaught's, 3 to 6 (bfbc2_server.cpp); -1: as it is
    std::atomic<int> enemy_health{100};     // Onslaught's enemies', in percent
    std::atomic<int> players{24};           // at most in a match, computer players too
    std::atomic<int> roster_bots{0}, roster_people{0}, engine_slots{0};
    std::atomic<int> bots{0};               // computer players fill each side up to so many (bfbc2_bots.cpp)
    std::atomic<int> bot_skill{1};          // 0 to 3
    std::atomic<bool> hardcore{false};
    std::atomic<int> friendly_fire{0};  // host::Rule
    std::atomic<bool> infantry_only{false}; // no vehicles in this match
    char folder[1024]{};                    // Games\bfbc2, UTF-8: their walking maps are kept there
    char progression[1024]{};               // where hosted rank and XP are kept, UTF-8
    char weapons[16]{"maps"};               // whose kits the match uses (host::WeaponSets)
    std::atomic<int> xp_percent{100};       // earned points for rank and unlocks, in percent
    std::atomic<int> unlock_rule{0};        // host::Rule: 0 the game's own, 1 all unlocked, 2 normal unlocks
    std::atomic<uint32_t> session{0};       // counted each time a hosted match is published
    std::atomic<int> round{0};              // counted at each change of the map
    std::atomic<int> wanted{-1};            // the map that the host chose to be next, once; -1: the one after this
    std::atomic<bool> locked{false};        // by the host: nobody new gets in
    std::atomic<bool> only_here{false};     // nobody but this PC gets in
  };
  Hosting hosting;
  // The kits that armory::Select put in for the next level load: 0 the map's own, 1 BC2, 2 BC1, 3 BF1943, 4 all,
  // 5 Vietnam.
  std::atomic<int> kit_set{0};
  // Steps a second of the match's simulation when a player's own server runs at another rate than the game's 30 (60);
  // 0: the game's. On PS Restored and everywhere else it stays 0 (bfbc2_tick_rate.cpp).
  std::atomic<int> tick_rate{0};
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
      int8_t kit;            // 0 assault, 1 demolition/engineer, 2 recon, 3 specialist, 4 support/medic; -1: dead
      bool leader, vehicle, local;
    };
    bool ammo, low;          // the ammunition is shown; little is left in the magazine
    int clip, reserve, grenades;  // grenades -1: not shown
    char weapon[48];         // a text key, or its name
    char map_name[64], mode_id[24];  // the level and the kind of game, for our own map
    bool looking;            // for a squad
    int mate_count;
    Mate mates[4];
    bool map, conquest;      // the small map is up; its head has the teams and the flags
    bool own_map;            // Vietnam: the round map and its head are the game's
    char team[2][28];        // text keys: the own one, the other
    int tickets[2];
    int flags;
    uint8_t flag[16];         // 0 nobody's, 1 the other team's, 2 the own
    bool flag_blinks[16];
    bool capture, capture_own;
    float capture_part;
    bool rush, attacking;    // the head has the attackers' tickets (their side's) and the crates
    int8_t crate[2];         // -1 not there, 0 whole, 1 armed, 2 destroyed
    char prompt[48];         // what the use key does here (a text key), under the crosshair; empty: nothing
    float prompt_fade;       // 0 to 1
    bool work;               // it takes time (a charge is armed or disarmed), and how much of it is done
    float work_part;
    // Who killed whom: all of the match's at the top, the player's own in the middle. side: 0 nobody's, 1 the squad,
    // 2 the own team, 3 the enemy.
    struct Kill {
      char who[36], whom[36], by[52];  // by: a text key with what goes into it
      int8_t who_side, whom_side;
      float y, fade;                   // from the first row's place, in stage units; 0 to 1
    };
    int feed_count, own_count;
    Kill feed[4], own[3];
    char score[72];          // what the last points were for (a text key with what goes into it)
    float score_fade;
    int total;               // the points of several in a row; 0: not shown
    // After a death: who it was, and the game's tip.
    struct Killer {
      bool shown, suicide, nemesis;
      char name[36], rank[48], rank_picture[96];
      float health;          // 0 to 1
      int8_t kit;            // as a mate's; -1: not known
      uint8_t tip_number;    // one per multiplayer death, 0 for screens without tips
      int8_t tip_attacker;   // -1 when the side isn't known yet
      char weapon[52], weapon_picture[96];
      char special[2][52], special_picture[2][96];
      char tip[2][600];      // its heading, its words
    } killer;
    bool killed;             // the screen after a death is up; the squad is at another place on it
    // Under what the use key does: up to two things that lie there, or the kit (a mate's sign; -1: none).
    struct Item {
      char name[52], picture[96];
    } item[2];
    int8_t item_kit;
    bool prompt_plain;       // it only says something: no key does it
    struct Vehicle {
      bool shown, repair;
      char name[40], picture[96];
      int health, seats;     // percent
      struct Seat {
        char name[36];       // empty: free
        int8_t side, kind;   // as Kill's; 1 driver, 2 gunner, 3 passenger
        bool locked;
      } seat[5];
    } vehicle;
    bool deathmatch;         // four squads: their kills, how many win, which is the own one
    int kills[4], kills_to_win, own_squad;
    bool hardcore;           // no map: its head alone, at the bottom
    int8_t place;            // where the player's controls are (bfbc2::g_place): which keys count
    struct Hint {
      char text[72];
      int8_t input;          // the pad's input that the game means (InputNodeType); -1: none
    } hint[2];
    float hint_fade;
    char notice[240];        // the server's or a mission's words, in the middle at the top
    float notice_fade;
    char counter[96], counter_left[24];
    bool last_man;
    char revived[72];
    float revived_fade;
    float lock;              // a missile's lock, 0 to 1
    int8_t order;            // a rush round begins: 1 attack, 2 defend
    float order_fade;
    char timer[24], best[24];  // the round's time in co-op
    int8_t outcome;          // the round is over: 1 won, 2 lost
    char outcome_text[64];
    char mission[96], mission_more[4][96];  // the campaign's messages
    bool mission_done, mission_death;
    float mission_fade;
  };
  // The world positions of the flags and of the local soldier, for the full map (bfbc2_game_hud.cpp reads them,
  // bfbc2_hud_view.cpp draws them). Held under tactical_lock.
  struct Tactical {
    struct Flag {
      float x, z;
      int owner;
      char letter;
    };
    struct Dot {
      float x, z, heading;
      uint8_t kind;  // 0 soldier, 1 tank, 2 car, 3 boat, 4 heli, 5 plane, 6 uav, 7 gun
      uint8_t side;  // 0 empty, 1 squad, 2 friendly, 3 enemy, 4 local
    };
    Dot allies[64], spotted[64], rides[64];
    int ally_count, spotted_count, ride_count;
    std::chrono::steady_clock::time_point sampled;
    bool valid, player, rush;
    int team, flags;
    float x, z, heading;   // the local soldier
    uint8_t player_kind, player_side;
    float min_x, min_z, max_x, max_z;  // the bounds of everything shown, with room around it
    Flag flag[16];
  };
  std::atomic_flag hud_lock = ATOMIC_FLAG_INIT;
  Hud hud{};
  std::atomic<bool> hud_up{false};          // it is on the screen now
  std::atomic<bool> hud_on{false};          // the setting (bfbc2_hud): the game's own parts are hidden
  std::atomic<bool> weapon_reloading{false};
  std::atomic<bool> xm8_prototype_equipped{false};  // guard against a collapsed XM8 P idle pose
  std::atomic<bool> big_map{false};         // the full map is open (the big map key)
  std::atomic_flag tactical_lock = ATOMIC_FLAG_INIT;
  Tactical tactical{};
  std::atomic<bool> campaign{false};        // the match is a mission
  std::atomic<bool> conquest{false};        // the match is about flags (else bombs, or the campaign's objectives)
  std::atomic<bool> rush{false};            // goldrush or squadrush, even while dead or paused
  std::atomic<float> icon_size{1};          // of the icons on the small map and in the world (bfbc2_icon_size)
  std::atomic<float> name_size{1};          // of the players' names and their bars of health in the world (bfbc2_name_size)
  std::atomic<float> prompt_size{1};        // of what the match says on the screen (bfbc2_prompt_size)

  // What the soldier aims with, read more often than the rest (hud::PollSight), for bfbc2_crosshair.cpp.
  struct Sight {
    enum Kind : int8_t { kNone, kCross, kRing, kSmall, kLadder, kBrackets, kRocket, kTool, kMedkit, kMortar, kCruise, kBomb };
    bool up;                 // the game shows its crosshairs
    int8_t kind;             // kNone: the game's own sight is up, or none
    int8_t aim;              // on 0 nobody, 1 a friend, 2 an enemy, 3 a friend where it does not fire
    bool dot, red_dot, friendly;  // a dot in the middle; the dot of a red dot sight; the sign for a friend
    float spread;            // from the middle to the middle of the lines, in stage units
    float alpha, dot_alpha;
    float arc, arc_alpha;    // what a tool mends or heals: how whole it is, 0 to 1
    int8_t arc_change;       // 1 it gets more, -1 less
    float load;              // the mortar's, 0 to 1; below 0: it cannot fire there
    // Where hits on the soldier or the vehicle came from: turned from straight ahead, clockwise, in degrees.
    struct Blow {
      float turn, size, fade;
      bool vehicle;
    } blow[6];
    int blow_count;
  };
  Sight sight{};                            // under hud_lock
  std::atomic<uint32_t> sight_hits{0}, sight_kills{0};  // counted: the soldier hit somebody, killed an enemy
  std::atomic<uint32_t> sight_color{0};     // of the vehicles' sights, 0x1RRGGBB; 0: the game's own

  // What is on the screen whatever the match does: what is said, the names at the campaign's start, "saving".
  struct Extra {
    char subtitle[2][256];   // text keys, or the words
    float subtitle_fade;
    char credits[2][10][48];
    float credits_fade[2];
    char note[48];           // the game saves, or a picture was taken
    float note_fade;
    bool turning;            // it goes on
    float paused;            // the console's own menu is over the game: 0 to 1
    struct Gadget {
      char name[52], picture[96];
      int part, slot;        // percent; the game's number of its place
    } gadget[4];
    int gadgets;
    float gadgets_fade;
    float meter, meter_fade;  // a mission's bar, 0 to 1
    bool meter_number;        // it is a number
  };
  Extra extra{};                            // under hud_lock
  std::atomic<bool> extra_up{false};

  // Where the pointer is on the stage while the game's menus have it.
  std::atomic<float> pointer_x{-1}, pointer_y{-1};
  // The held scoreboard takes the mouse independently of the pause menu.
  std::atomic<bool> quick_board{false}, score_mouse{false};
  std::atomic<int> score_wheel{0};
  // Where the program's own menus see it, on the same stage: known before it moves on a page that just opened.
  std::atomic<float> mouse_x{-1}, mouse_y{-1};
  // Counted at each update of the game's interface.
  std::atomic<uint32_t> back_sheet{0};  // the page's sheet that Back was pressed on: until another one comes it loads
  std::atomic<uint32_t> updates{0};
  // The game was asked to compare with friends: it knows none, the page of ours does.
  std::atomic<bool> compare_asked{false};
  // More settings than the game's page for an Onslaught match has: the host page, once the game's page is left.
  std::atomic<bool> onslaught_asked{false};
  // PS Restored refused the player's name and key: the box that says so was shown.
  std::atomic<bool> login_refused{false};
  // The clan tag, its letters in one number (0: none): the one that the game has, and one to give it.
  static constexpr uint32_t kNoTag = 0xFFFFFFFF;
  std::atomic<uint32_t> clan_now{kNoTag}, clan_want{kNoTag};
  // What the pointer is over in the game's menu, in stage units (1280 x 720).
  std::atomic<bool> hover{false};
  std::atomic<float> hover_x{0}, hover_y{0}, hover_w{0}, hover_h{0};
  std::atomic<uint32_t> progression_reset{0};  // invalidate pending saves after a host reset
  // Published from the game thread on request. Consume before clearing players_asked.
  struct PlayerCard {
    char name[96]{};
    int rank = -1, kills = -1, deaths = -1, assists = -1, score = -1;
    bool enemy = false, squad = false, local = false;
  };
  std::array<PlayerCard, 64> cards{};
  int card_count = 0, card_focus = 0;
  std::atomic<bool> players_asked{false};
  // Serialize the last match flush with host menu file edits across modules.
  struct ProgressionFile {
    std::atomic_flag busy = ATOMIC_FLAG_INIT;
    void lock() { while (busy.test_and_set(std::memory_order_acquire)) {} }
    void unlock() { busy.clear(std::memory_order_release); }
  } progression_file;
  std::atomic<bool> request_players{false};
  std::atomic<int> host_destruction{0}, host_spotting{0};

  ProgressionFile humans_lock;
  std::array<std::array<char, 16>, 64> humans{};
  unsigned humans_session{};
  std::chrono::steady_clock::time_point humans_at{};

  struct Reward {
    enum Kind { Award, Unlock, Promotion, Dogtags };
    Kind kind{};
    char title[128]{}, image[128]{}, detail[40]{};
  };
  // Events outlive short movie clips and render-thread frame skips.
  struct Rewards {
    std::atomic_flag lock = ATOMIC_FLAG_INIT;
    Reward queue[32]{};
    unsigned head = 0, size = 0;
    std::atomic<unsigned> epoch{0};
    void Push(Reward::Kind kind, const char* title, const char* image = "", const char* detail = "") {
      if (!title || !*title) return;
      Reward r{kind};
      std::snprintf(r.title, sizeof(r.title), "%s", title);
      std::snprintf(r.image, sizeof(r.image), "%s", image);
      std::snprintf(r.detail, sizeof(r.detail), "%s", detail);
      while (lock.test_and_set(std::memory_order_acquire)) {}
      bool duplicate = false;
      for (unsigned i = 0; i < size; ++i) {
        auto& old = queue[(head + i) % 32];
        if (old.kind == kind && !std::strcmp(old.title, r.title)) {
          if (!old.image[0] && r.image[0]) old = r;
          duplicate = true;
          break;
        }
      }
      if (!duplicate && size < 32) queue[(head + size++) % 32] = r;
      lock.clear(std::memory_order_release);
    }
    bool Pop(Reward& r) {
      while (lock.test_and_set(std::memory_order_acquire)) {}
      const bool have = size != 0;
      if (have) { r = queue[head]; head = (head + 1) % 32; --size; }
      lock.clear(std::memory_order_release);
      return have;
    }
    void Clear() {
      while (lock.test_and_set(std::memory_order_acquire)) {}
      head = size = 0;
      ++epoch;
      lock.clear(std::memory_order_release);
    }
  } rewards, earned_items;
  // Host commands are consumed on the server thread by bfbc2_bots.cpp.
  // Network orders enter only after bfbc2_admin verifies permission and a signature.
  struct Orders {
    std::atomic_flag busy = ATOMIC_FLAG_INIT;
    char line[16][64]{};
    int count = 0;
    std::atomic<bool> waiting{false};
    bool Put(const char* text) {
      while (busy.test_and_set(std::memory_order_acquire)) {}
      const bool room = count < 16;
      if (room) {
        size_t i = 0;
        for (; text[i] && i < sizeof(line[0]) - 1; ++i) line[count][i] = text[i];
        line[count++][i] = 0;
        waiting = true;
      }
      busy.clear(std::memory_order_release);
      return room;
    }
  } orders;
  std::atomic<bool> is_host{false};      // can open admin UI. Ownership is checked separately.
  // The match that is played is a player's: hosted here, or joined from the list of them. Never on PS Restored.
  std::atomic<bool> players_match{false};
  // Browser rules for this join only. The loading movie may omit either.
  std::atomic<int> joined_hardcore{-1}, joined_friendly_fire{-1};
  std::atomic<bool> admin_asked{false};  // with players_asked: for the host's page
  std::atomic<bool> loadout_asked{false};  // the in-game menu asks for the kit page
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
