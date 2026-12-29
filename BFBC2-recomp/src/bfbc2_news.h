#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <vector>

#include "bfbc2_menu_stage.h"

namespace bfbc2 {

// The patch notes beside the main menu: the five latest commits of the project's page on GitHub, their names as titles,
// their descriptions as the text, each a link to the commit there.
class News {
 public:
  static constexpr size_t kMost = 5;
  struct Note {
    std::string title, text, link, day;
  };
  // Asks once, on a worker.
  void Start();
  // From (x, top) down to bottom at most. mx, my: the pointer in stage units, -1 when it is not for this. click: the
  // left button went down now.
  void Draw(const Stage& s, float x, float top, float w, float bottom, float mx, float my, bool click);

 private:
  enum class State { kNone, kAsking, kThere, kFailed };
  struct Shared {
    std::mutex mutex;
    std::vector<Note> notes;
    std::atomic<State> state{State::kNone};
  };
  static Shared& There();
  static void Ask();

  // The notes as lines, made again when the room for them or the lettering changes.
  struct Shown {
    std::vector<std::string> title, text;
    float h = 0;
  };
  void Lay(const Stage& s, float inner, float room);

  std::vector<Note> notes_;
  std::vector<Shown> shown_;
  float all_ = 0, laid_scale_ = 0, laid_room_ = 0;
  const ImFont* laid_font_ = nullptr;
};

}  // namespace bfbc2
