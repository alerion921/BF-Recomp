#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <optional>
#include <string_view>

namespace bfbc2 {

// Where a world-space target lies relative to the main-pass camera, in the
// terms a player steers by.
struct SurveyBearing {
  float distance = 0.0f;
  float horizontal_distance = 0.0f;
  // Positive: turn right. Range -180..180.
  float turn_degrees = 0.0f;
  // Positive: look up. Target pitch minus the current view pitch.
  float pitch_degrees = 0.0f;
  // Target height minus eye height.
  float height_difference = 0.0f;
};

// camera_z is the camera's z axis in world space; the view looks down
// -camera_z. Turn sign was checked against SP_02 stick input: positive right
// stick x turned toward targets this reports as positive.
inline SurveyBearing ComputeSurveyBearing(const std::array<float, 3> &eye,
                                          const std::array<float, 3> &camera_z,
                                          const std::array<float, 3> &target) {
  constexpr float kDegrees = 57.29577951f;
  const float dx = target[0] - eye[0];
  const float dy = target[1] - eye[1];
  const float dz = target[2] - eye[2];
  const float fx = -camera_z[0];
  const float fy = -camera_z[1];
  const float fz = -camera_z[2];
  SurveyBearing bearing;
  bearing.height_difference = dy;
  bearing.horizontal_distance = std::sqrt(dx * dx + dz * dz);
  bearing.distance = std::sqrt(dx * dx + dy * dy + dz * dz);
  const float right = fx * dz - fz * dx;
  const float ahead = fx * dx + fz * dz;
  bearing.turn_degrees = std::atan2(right, ahead) * kDegrees;
  const float forward_length = std::sqrt(fx * fx + fy * fy + fz * fz);
  const float view_pitch =
      forward_length > 0.0f ? std::asin(std::clamp(fy / forward_length, -1.0f, 1.0f))
                            : 0.0f;
  const float target_pitch =
      bearing.distance > 0.0f ? std::asin(std::clamp(dy / bearing.distance, -1.0f, 1.0f))
                              : 0.0f;
  bearing.pitch_degrees = (target_pitch - view_pitch) * kDegrees;
  return bearing;
}

// Parses "x,y,z" (whitespace not allowed).
inline std::optional<std::array<float, 3>> ParseSurveyTarget(std::string_view text) {
  std::array<float, 3> value{};
  for (size_t axis = 0; axis < 3; ++axis) {
    const size_t comma = text.find(',');
    if ((axis < 2) == (comma == std::string_view::npos)) {
      return std::nullopt;
    }
    const std::string_view part = text.substr(0, comma);
    auto [end, error] = std::from_chars(part.data(), part.data() + part.size(), value[axis]);
    if (error != std::errc{} || end != part.data() + part.size() || !std::isfinite(value[axis])) {
      return std::nullopt;
    }
    text = comma == std::string_view::npos ? std::string_view{} : text.substr(comma + 1);
  }
  return value;
}

}  // namespace bfbc2
