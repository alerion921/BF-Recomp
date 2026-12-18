#include <cmath>
#include <cstdio>

#include "bfbc2_survey_math.h"

namespace {

bool Check(bool condition, const char *expression, int line) {
  if (!condition) {
    std::fprintf(stderr, "line %d: %s\n", line, expression);
  }
  return condition;
}

#define CHECK(expression)                             \
  do {                                                \
    if (!Check((expression), #expression, __LINE__)) \
      return 1;                                       \
  } while (false)

bool Near(float value, float expected, float tolerance) {
  return std::abs(value - expected) <= tolerance;
}

}  // namespace

int main() {
  using bfbc2::ComputeSurveyBearing;
  using bfbc2::ParseSurveyTarget;

  // Looking down -z (camera_z = +z): a target ahead, one to the +x side.
  const std::array<float, 3> eye{0.0f, 0.0f, 0.0f};
  const std::array<float, 3> camera_z{0.0f, 0.0f, 1.0f};
  auto ahead = ComputeSurveyBearing(eye, camera_z, {0.0f, 0.0f, -10.0f});
  CHECK(Near(ahead.turn_degrees, 0.0f, 0.01f));
  CHECK(Near(ahead.distance, 10.0f, 0.001f));
  CHECK(Near(ahead.pitch_degrees, 0.0f, 0.01f));
  auto above = ComputeSurveyBearing(eye, camera_z, {0.0f, 10.0f, -10.0f});
  CHECK(Near(above.pitch_degrees, 45.0f, 0.01f));
  CHECK(Near(above.height_difference, 10.0f, 0.001f));
  CHECK(Near(ComputeSurveyBearing(eye, camera_z, {0.0f, 0.0f, 10.0f}).turn_degrees, 180.0f,
             0.01f) ||
        Near(ComputeSurveyBearing(eye, camera_z, {0.0f, 0.0f, 10.0f}).turn_degrees, -180.0f,
             0.01f));

  // The SP_02 stuck-point case: right stick x turned the view toward this
  // wall cluster, about 28 degrees, and it was below the view.
  const auto sp02 = ComputeSurveyBearing({233.76f, 174.70f, -162.97f},
                                         {0.569f, -0.227f, 0.791f}, {214.0f, 159.0f, -318.0f});
  CHECK(Near(sp02.turn_degrees, 28.0f, 2.0f));
  CHECK(sp02.pitch_degrees < -15.0f && sp02.pitch_degrees > -22.0f);

  const auto target = ParseSurveyTarget("-175.5,508,476");
  CHECK(target && Near((*target)[0], -175.5f, 0.001f) && Near((*target)[2], 476.0f, 0.001f));
  CHECK(!ParseSurveyTarget(""));
  CHECK(!ParseSurveyTarget("1,2"));
  CHECK(!ParseSurveyTarget("1,2,3,4"));
  CHECK(!ParseSurveyTarget("1, 2,3"));
  CHECK(!ParseSurveyTarget("a,2,3"));
  return 0;
}
