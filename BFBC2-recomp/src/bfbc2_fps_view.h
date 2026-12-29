#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <imgui.h>

namespace bfbc2 {

// The frame rate at the top right, in the look of the menus: the number alone, with the frame's time, or with everything
// that decides it.
class FpsView {
 public:
  enum class Detail { kMinimal, kSimple, kAdvanced };
  struct Facts {
    double fps = 0, frame_ms = 0;  // of the game's frames, over the last second
    double shown = 0;              // frames a second on the display, 0 when not known
    double limit = 0;              // 0: none
    uint64_t frames = 0;           // of the game since the start
    std::vector<std::pair<std::string, std::string>> rows;  // what else there is to know
  };
  // Whether the facts are wanted now: they are read a few times a second.
  bool Due() const;
  void Set(Facts facts);
  // Every frame while it is on. frames: of the game since the start.
  void Draw(ImGuiIO& io, Detail detail, uint64_t frames);

 private:
  void Sample(uint64_t frames);

  Facts facts_;
  double read_at_ = -1;
  std::vector<float> times_;  // of the last frames, in ms, a ring
  size_t next_ = 0;
  uint64_t last_frames_ = 0;
  double last_time_ = -1;
  float low_ = 0, slowest_ = 0;  // the slowest hundredth as a rate; the slowest frame in ms
};

}  // namespace bfbc2
