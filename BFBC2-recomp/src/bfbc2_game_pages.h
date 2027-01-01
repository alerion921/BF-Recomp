#pragma once

// The game's menu pages as text for the PC ones (bfbc2_page_view.cpp). Each page is read from the data its script has
// (extern's arrays, the lists' _data), not from what it draws. A sheet has a line for each part, its fields apart by
// tabs. A field that starts with @ is a text key of the game's; others are shown as they are where the game has no text
// of that name; \x1f starts what goes into a text's {0}, {1}.
//   page   section  title            tab   text  current
//   loadout                          (the lists are the columns of the kit page: name, picture in each row)
//   half                             (a panel over the left half: the level stays in sight)
//   cover  picture                   (over the whole screen on this picture: a level loads behind it)
//   figure picture                   (a tall picture at the right side)
//   list   id  title  focused  weight  heading:width:align ...
//   row    index  flags  cell ...    flags: s selected, d off, h heading, m the player's own, r dead, v a value with arrows
//   player name                      (held scoreboard: preceding row's player without the rank picture)
//   top    picture  words            (over the rows of the list before it: what is chosen in it)
//   grid   columns  rows             tile  x  y  flags  text  picture    flags: s selected, l locked, o owned
//   group  row  rows  text           panel title  weight
//   head/text/note/hint  words       pair  label  value       bar  label  0..1       image  picture  height
//   wait   0..1 or -1  words         (a bar along the bottom)
//   credit y  left  right            prompt  code  text
//   dialog title  text  busy         button  code  text
#include <string>
#include <string_view>
#include <vector>

#include "bfbc2_apt.h"

namespace bfbc2::pages {

struct NavList {
  std::vector<bool> off;  // rows that the steps skip
  int selected = 0;
  bool enters = true;           // one click chooses; else the first click only selects
  const char* state = nullptr;  // the page's own name for being in it (goToState)
  uint32_t menu = 0;            // the dice.Menu whose rows these are, for selectItem; 0: only the steps reach a row
};
struct Nav {
  std::vector<NavList> lists;
  int focus = 0;
  uint32_t page = 0;  // the page's object, for goToState
  uint32_t grid = 0;  // the object with gridData and moveCursor
  uint32_t slots = 0;  // the kit page's object: a click goes to its place in one step
  int tab = -1, tabs = 0;
  uint32_t tab_owner = 0;  // what has the chosen tab's number, by the name tab_name
  const char* tab_name = nullptr;
  bool every_frame = false;  // it moves by itself
  std::string players;       // the names on the scoreboard, \n after each
  std::string remove_mate;
  int players_row = -1;  // PC replacement for the console squad invitation
  int settle = 0;            // ms that the page's selection moves before it takes a button
};
struct Place {
  uint32_t root = 0, common = 0;
  uint32_t menu = 0;       // menuCommon.currentMenu, or 0
  bool in_level = false;
  std::string level_page;  // _root's _page_menu or _page_hud; "loading": the movie that loads a level
  int squad = 1;           // while a level loads: whether to look for a squad there (1) or not (0)
  int tab_goal = -1;       // the tab that is on its way after a click
  bool pause_loadout = false;
  bool browser = false;    // PS Restored's server browser is in the main menu's or the in-game menu's rows
};

uint32_t Extern(apt::Apt& apt);
// PS Restored's plugin puts its servers into the rows of the menu that is up: psr_active in the main menu, psr_paused
// in the in-game menu.
bool BrowserUp(apt::Apt& apt, bool in_level);
// river.rome.MainMenu, where the main menu keeps what is chosen.
uint32_t MainMenuType(apt::Apt& apt);
// The own team and what it has to do, as text keys: hud (hudFaction) or a level that loads (loadingFaction).
void TeamKeys(apt::Apt& apt, bool loading, std::string& team, std::string& objective);
// The level that loads, or that loaded last, as its folder is called ("mp_006cq"). Any thread.
std::string LoadingLevel();
std::string UnlockIcon(const std::string& id);
void SetLoadingLevel(std::string_view path);
// The dialog on top; empty: none. raw: one that is shown as the game has it.
std::string Dialog(apt::Apt& apt, bool& raw);
// The page; empty: not one of the known ones.
std::string Build(apt::Apt& apt, const Place& place, Nav& nav);

}  // namespace bfbc2::pages
