#include <cstdio>

#include "bfbc2_native_renderer.h"

namespace {

bool Check(bool condition, const char *expression, int line) {
  if (!condition) {
    std::fprintf(stderr, "line %d: %s\n", line, expression);
  }
  return condition;
}

#define CHECK(expression)                                                      \
  do {                                                                         \
    if (!Check((expression), #expression, __LINE__))                            \
      return false;                                                            \
  } while (false)

bool Run() {
  using bfbc2::NativeRenderMode;

  CHECK(bfbc2::ParseNativeRenderMode("off") == NativeRenderMode::kOff);
  CHECK(bfbc2::ParseNativeRenderMode("diagnostic") ==
        NativeRenderMode::kDiagnostic);
  CHECK(bfbc2::ParseNativeRenderMode("overlay") ==
        NativeRenderMode::kOverlay);
  CHECK(bfbc2::ParseNativeRenderMode("static") ==
        NativeRenderMode::kStatic);
  CHECK(!bfbc2::ParseNativeRenderMode(""));
  CHECK(!bfbc2::ParseNativeRenderMode("native"));
  CHECK(!bfbc2::ParseNativeRenderMode("DIAGNOSTIC"));
  CHECK(bfbc2::NativeRenderModeName(NativeRenderMode::kOff) == "off");
  CHECK(bfbc2::NativeRenderModeName(NativeRenderMode::kDiagnostic) ==
        "diagnostic");
  CHECK(bfbc2::NativeRenderModeName(NativeRenderMode::kOverlay) ==
        "overlay");
  CHECK(bfbc2::NativeRenderModeName(NativeRenderMode::kStatic) ==
        "static");
  return true;
}

} // namespace

int main() { return Run() ? 0 : 1; }
