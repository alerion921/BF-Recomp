#include "bfbc2_fps_view.h"

#include <algorithm>
#include <cstdio>
#include <functional>

#include "bfbc2_game_font.h"
#include "bfbc2_menu_stage.h"

namespace bfbc2 {
namespace {

constexpr size_t kKept = 1024;

std::string Number(const char* format, double value) {
  char text[32];
  std::snprintf(text, sizeof(text), format, value);
  return text;
}

}  // namespace

bool FpsView::Due() const { return read_at_ < 0 || ImGui::GetTime() - read_at_ > 0.25; }

void FpsView::Set(Facts facts) {
  facts_ = std::move(facts);
  read_at_ = ImGui::GetTime();
  if (times_.empty()) return;
  std::vector<float> sorted = times_;
  const size_t worst = std::max<size_t>(1, sorted.size() / 100);
  std::nth_element(sorted.begin(), sorted.begin() + std::ptrdiff_t(worst - 1), sorted.end(), std::greater<>());
  float sum = 0;
  slowest_ = 0;
  for (size_t i = 0; i < worst; ++i) sum += sorted[i], slowest_ = std::max(slowest_, sorted[i]);
  low_ = sum > 0 ? 1000.f * float(worst) / sum : 0;
}

void FpsView::Sample(uint64_t frames) {
  const double now = ImGui::GetTime();
  if (last_time_ < 0 || frames < last_frames_ || now - last_time_ > 1) {
    // The first one, or it was off meanwhile.
    last_time_ = now;
    last_frames_ = frames;
    return;
  }
  const uint64_t more = frames - last_frames_;
  if (!more) return;
  const float ms = float((now - last_time_) * 1000 / double(more));
  for (uint64_t i = 0; i < std::min<uint64_t>(more, 8); ++i) {
    if (times_.size() < kKept) times_.push_back(ms);
    else times_[next_] = ms;
    next_ = (next_ + 1) % kKept;
  }
  last_time_ = now;
  last_frames_ = frames;
}

void FpsView::Draw(ImGuiIO& io, Detail detail, uint64_t frames) {
  if (io.DisplaySize.x < 64 || io.DisplaySize.y < 64) return;
  Sample(frames);
  game_font::Update(*io.Fonts);
  const Stage s = StageOf(ImGui::GetForegroundDrawList(), io.DisplaySize, 1);
  const look::Ink ink = look::InkOf(s);
  const ImU32 plate = s.Color(10, 10, 10, 196);
  constexpr float kTop = 10, kPad = 10, kBig = 26, kSmall = 13, kRow = 17;
  // To the edge of the display, also of a wide one.
  const float right = (io.DisplaySize.x - s.left) / s.scale - 10;
  const bool known = facts_.fps > 1 && facts_.frame_ms > 0;
  const std::string rate = known ? Number("%.0f", facts_.fps) : std::string("--"), unit = "FPS";
  const float rate_w = s.Width(rate, kBig), unit_w = s.Width(unit, kSmall);
  if (detail == Detail::kMinimal) {
    const float w = kPad + std::max(rate_w, s.Width("000", kBig)) + 5 + unit_w + kPad, x = right - w;
    s.Box(x, kTop, w, 34, plate);
    s.Box(x, kTop, w, 2, ink.orange);
    s.Write(right - kPad - unit_w - 5 - rate_w, kTop + 3, rate, kBig, ink.white);
    s.Write(right - kPad - unit_w, kTop + 14, unit, kSmall, ink.orange);
    return;
  }
  std::vector<std::pair<std::string, std::string>> rows;
  rows.emplace_back("FRAME TIME", known ? Number("%.2f MS", facts_.frame_ms) : "--");
  rows.emplace_back("1% LOW", low_ > 0 ? Number("%.0f FPS", low_) : "--");
  if (detail == Detail::kAdvanced) rows.emplace_back("SLOWEST FRAME", slowest_ > 0 ? Number("%.1f MS", slowest_) : "--");
  if (facts_.shown > 0) rows.emplace_back("ON THE DISPLAY", Number("%.0f FPS", facts_.shown));
  rows.emplace_back("LIMIT", facts_.limit > 0 ? Number("%.0f FPS", facts_.limit) : "NONE");
  if (detail == Detail::kAdvanced) rows.insert(rows.end(), facts_.rows.begin(), facts_.rows.end());
  float w = 168;
  for (const auto& [name, value] : rows) w = std::max(w, s.Width(name, kSmall) + s.Width(value, kSmall) + 2 * kPad + 18);
  const float x = right - w, graph = detail == Detail::kAdvanced ? 46.f : 0.f, head = 36;
  s.Box(x, kTop, w, head + graph + kRow * float(rows.size()) + 6, plate);
  s.Box(x, kTop, w, 2, ink.orange);
  s.Write(x + kPad, kTop + 4, rate, kBig, ink.white);
  s.Write(x + kPad + rate_w + 5, kTop + 15, unit, kSmall, ink.orange);
  float y = kTop + head;
  if (graph > 0) {
    // The last frames' times; the line is the average, the top three of it.
    const float gx = x + kPad, gw = w - 2 * kPad, gh = graph - 8;
    s.Box(gx, y, gw, gh, s.Color(255, 255, 255, 14));
    const size_t shown = std::min(times_.size(), size_t(gw / 1.5f));
    const float most = std::max(1.f, float(known ? facts_.frame_ms : 16.7) * 3);
    for (size_t i = 0; i < shown; ++i) {
      const float ms = times_[(next_ + kKept - shown + i) % kKept % times_.size()];
      const float h = std::clamp(ms / most, 0.02f, 1.f) * gh;
      s.Box(gx + gw - 1.5f * float(shown - i), y + gh - h, 1.5f, h, ms > most * 0.66f ? ink.red : ink.orange);
    }
    s.Box(gx, y + gh - gh / 3, gw, 1, s.Color(255, 255, 255, 90));
    y += graph;
  }
  for (const auto& [name, value] : rows) {
    s.Write(x + kPad, y, name, kSmall, ink.grey);
    s.Write(right - kPad - s.Width(value, kSmall), y, value, kSmall, ink.white);
    y += kRow;
  }
}

}  // namespace bfbc2
