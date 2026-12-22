#pragma once

#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <imgui.h>

namespace bfbc2 {

// The game's own menu backgrounds (Output/xenon/movies/introtransitions, Bink) as a picture for ImGui: a loop for each
// part of the menu and the clips between them, decoded on a thread of its own.
class MenuBackdrop {
 public:
  ~MenuBackdrop();
  void Start(const std::filesystem::path& game_root);
  // Which one: "main", "sp", "mp", "op", "extras" or "store".
  void Show(const char* part);
  // Decodes only while it is drawn. False until there is a picture.
  bool Draw(ImDrawList* list, ImVec2 size, float alpha);

 private:
  void Run();
  bool Play(const std::string& file, bool loop, const std::string& part);

  std::filesystem::path folder_;
  std::thread thread_;
  std::mutex mutex_;
  std::condition_variable wake_;
  bool stop_ = false;
  double drawn_ = -1;  // when it was drawn last, by the thread's clock
  std::string wanted_ = "main";
  std::vector<uint8_t> picture_, decoding_;
  int width_ = 0, height_ = 0;
  uint32_t version_ = 0, shown_ = 0;
  ImTextureData* texture_ = nullptr;
};

// A main menu for the PC over the game's own: up from the start, while the game still loads behind it, and whenever the
// game is on its main menu. Its entries are the game's (bfbc2_game_ui.cpp reads them); a choice made while the game
// loads is carried out when it is ready.
class StartMenu {
 public:
  enum class Choice { kNone, kOptions, kLocalMatch, kQuit };

  // from_start: also while the game loads (the intro is skipped, nothing of it would be covered).
  void Start(const std::filesystem::path& game_root, bool from_start);
  bool visible() const { return visible_; }
  // The game's pictures behind other pages over this menu.
  MenuBackdrop& backdrop() { return backdrop_; }
  // Once a frame. interactive: nothing of ours is over it. dialog: a question of the game's is. local_match: there are
  // maps for one.
  Choice Draw(ImGuiIO& io, bool interactive, bool dialog, bool local_match);

 private:
  struct Entry {
    std::string name, id;  // name: the game's text key
    int column = 0, row = 0;
  };
  struct Heading {
    std::string key;  // the game's text key
    const char* part = "main";
    Choice choice = Choice::kNone;  // a heading that does something itself
    std::vector<Entry> entries;
  };

  void Update(bool local_match, bool dialog);
  void Build(bool from_game, bool local_match);
  Choice Accept();
  void Move(int direction);
  void Back();
  // The shaders of a first start: where that is, and its notice at the right side.
  void UpdateShaders();
  void DrawShaders(const struct Stage& s);

  MenuBackdrop backdrop_;
  std::vector<Heading> headings_;
  bool visible_ = false, loading_ = false, ready_ = false, from_game_ = false, local_ = false;
  bool moved_ = false, fresh_ = true;
  int heading_ = 0, entry_ = -1;  // entry -1: the heading itself
  std::string wait_heading_, wait_id_, wait_name_;  // chosen before the game was ready
  double started_ = 0, sent_ = 0, updated_ = 0, first_update_ = 0, menu_since_ = 0;
  uint32_t updates_ = 0;
  float shown_progress_ = 0, fade_ = 0;
  bool compiling_ = false, compiled_ = false, play_anyway_ = false;
  uint32_t shaders_done_ = 0, shaders_total_ = 0;
  double compile_start_ = 0, compile_end_ = -100;
};

// The in-game menu for the PC (Escape in a level): the game's own entries, objective and counts on a panel over the
// left half, the level and the game's map beside it. The game's page works on behind it, unseen.
class PauseMenu {
 public:
  enum class Choice { kNone, kOptions };
  bool visible() const { return visible_; }
  // Once a frame. interactive: nothing else is over it.
  Choice Draw(ImGuiIO& io, bool interactive, bool dialog);

 private:
  bool visible_ = false, fresh_ = false, back_ = false;
  int row_ = 0, chosen_ = 0;
  double chosen_at_ = 0;
  float fade_ = 0;
};

}  // namespace bfbc2
