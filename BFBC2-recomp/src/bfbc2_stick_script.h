#pragma once

#include <charconv>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace bfbc2 {

// One timed step of a scripted stick sequence. Axis values are XInput thumb
// values; zero leaves the device's value unchanged. buttons is an XInput
// button mask held for the step (e.g. 64 = left thumb click).
struct StickScriptStep {
  uint16_t buttons = 0;
  int16_t lx = 0;
  int16_t ly = 0;
  int16_t rx = 0;
  int16_t ry = 0;
  uint32_t milliseconds = 0;
};

// Parses "ly=32767@40000;rx=12000,ry=-8000@500;bt=64@200": steps separated
// by ';', each a comma-separated list of lx/ly/rx/ry/bt assignments, '@', and a hold
// time in milliseconds. A step without axes waits. Returns nothing on any
// syntax error, out-of-range value, or zero hold time.
inline std::optional<std::vector<StickScriptStep>> ParseStickScript(std::string_view text) {
  std::vector<StickScriptStep> steps;
  if (text.empty() || text.back() == ';') {
    return std::nullopt;
  }
  while (!text.empty()) {
    const size_t end = text.find(';');
    std::string_view item = text.substr(0, end);
    text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);

    const size_t at = item.rfind('@');
    if (at == std::string_view::npos) {
      return std::nullopt;
    }
    StickScriptStep step;
    const std::string_view hold = item.substr(at + 1);
    auto [hold_end, hold_error] =
        std::from_chars(hold.data(), hold.data() + hold.size(), step.milliseconds);
    if (hold_error != std::errc{} || hold_end != hold.data() + hold.size() ||
        step.milliseconds == 0) {
      return std::nullopt;
    }

    std::string_view axes = item.substr(0, at);
    while (!axes.empty()) {
      const size_t comma = axes.find(',');
      const std::string_view assignment = axes.substr(0, comma);
      axes = comma == std::string_view::npos ? std::string_view{} : axes.substr(comma + 1);
      if (assignment.size() < 4 || assignment[2] != '=') {
        return std::nullopt;
      }
      const std::string_view name = assignment.substr(0, 2);
      if (name == "bt") {
        const std::string_view value = assignment.substr(3);
        auto [value_end, value_error] =
            std::from_chars(value.data(), value.data() + value.size(), step.buttons);
        if (value_error != std::errc{} || value_end != value.data() + value.size()) {
          return std::nullopt;
        }
        continue;
      }
      int16_t* axis = name == "lx"   ? &step.lx
                      : name == "ly" ? &step.ly
                      : name == "rx" ? &step.rx
                      : name == "ry" ? &step.ry
                                     : nullptr;
      if (!axis) {
        return std::nullopt;
      }
      const std::string_view value = assignment.substr(3);
      auto [value_end, value_error] =
          std::from_chars(value.data(), value.data() + value.size(), *axis);
      if (value_error != std::errc{} || value_end != value.data() + value.size()) {
        return std::nullopt;
      }
    }
    steps.push_back(step);
  }
  return steps;
}

}  // namespace bfbc2
