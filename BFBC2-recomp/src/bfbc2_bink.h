#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace bfbc2 {

// The pictures of one of the game's Bink movies (Output/xenon/movies/...res), without its sound.
class BinkVideo {
 public:
  BinkVideo();
  ~BinkVideo();
  BinkVideo(const BinkVideo&) = delete;
  BinkVideo& operator=(const BinkVideo&) = delete;

  bool Open(std::vector<uint8_t> file);
  int width() const;
  int height() const;
  double rate() const;    // frames a second
  size_t frames() const;
  size_t next() const;    // the frame Decode makes next

  void Rewind();
  // The next frame; false at the end or on a broken file.
  bool Decode();
  // The last decoded frame: width x height x 4 bytes.
  void Rgba(uint8_t* out) const;

 private:
  struct State;
  std::unique_ptr<State> state_;
};

}  // namespace bfbc2
