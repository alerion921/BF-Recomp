#include "bfbc2_regpu_settings.h"

#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>

namespace {

bool Check(bool condition, const char* expression, int line) {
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

bool ReadEnvironment(const char* name, std::optional<std::string>& value) {
  char* current = nullptr;
  size_t size = 0;
  const int error = _dupenv_s(&current, &size, name);
  value = current ? std::optional<std::string>(current) : std::nullopt;
  std::free(current);
  return error == 0;
}

}  // namespace

int main() {
  using bfbc2::GpuSystem;
  using bfbc2::GpuSystemRequest;

  CHECK(bfbc2::ParseGpuSystem("rexglue") == GpuSystem::kReXGlue);
  CHECK(bfbc2::ParseGpuSystem("regpu") == GpuSystem::kReGpu);
  CHECK(!bfbc2::ParseGpuSystem(""));
  CHECK(!bfbc2::ParseGpuSystem("ReGPU"));
  CHECK(std::string(bfbc2::GpuSystemName(GpuSystem::kReGpu)) == "regpu");

  std::string error;

  // The default stays ReXGlue on every backend, with or without ReGPU built.
  for (const bool compiled : {false, true}) {
    for (const char* backend : {"auto", "d3d12", "vulkan"}) {
      error.clear();
      CHECK(bfbc2::ResolveGpuSystem({"rexglue", backend, "diagnostic", compiled}, error) ==
            GpuSystem::kReXGlue);
      CHECK(error.empty());
    }
  }

  CHECK(!bfbc2::ResolveGpuSystem({"vulkan", "auto", "off", true}, error));
  CHECK(error.find("Unknown bfbc2_gpu_system") != std::string::npos);

  error.clear();
  CHECK(!bfbc2::ResolveGpuSystem({"regpu", "auto", "off", false}, error));
  CHECK(error.find("BFBC2_ENABLE_REGPU") != std::string::npos);

  CHECK(bfbc2::ResolveGpuSystem({"regpu", "auto", "off", true}, error) == GpuSystem::kReGpu);
  CHECK(bfbc2::ResolveGpuSystem({"regpu", "d3d12", "", true}, error) == GpuSystem::kReGpu);

  error.clear();
  CHECK(!bfbc2::ResolveGpuSystem({"regpu", "vulkan", "off", true}, error));
  CHECK(error.find("Direct3D 12") != std::string::npos);

  error.clear();
  CHECK(!bfbc2::ResolveGpuSystem({"regpu", "d3d12", "overlay", true}, error));
  CHECK(error.find("native renderer") != std::string::npos);

  CHECK(std::string(bfbc2::ReGpuTextureGammaDefault(false)) == "1");
  CHECK(bfbc2::ReGpuTextureGammaDefault(true) == nullptr);
  constexpr char kTextureGammaEnvironment[] = "REGPU_TEXTURE_GAMMA";
  std::optional<std::string> saved_texture_gamma;
  CHECK(ReadEnvironment(kTextureGammaEnvironment, saved_texture_gamma));
  CHECK(_putenv_s(kTextureGammaEnvironment, "") == 0);
  int environment_error = -1;
  CHECK(bfbc2::ApplyReGpuTextureGammaDefault(environment_error));
  CHECK(environment_error == 0);
  std::optional<std::string> applied_texture_gamma;
  CHECK(ReadEnvironment(kTextureGammaEnvironment, applied_texture_gamma));
  CHECK(applied_texture_gamma == "1");
  CHECK(_putenv_s(kTextureGammaEnvironment, "0") == 0);
  CHECK(bfbc2::ApplyReGpuTextureGammaDefault(environment_error));
  std::optional<std::string> overridden_texture_gamma;
  CHECK(ReadEnvironment(kTextureGammaEnvironment, overridden_texture_gamma));
  CHECK(overridden_texture_gamma == "0");
  CHECK(_putenv_s(kTextureGammaEnvironment,
                  saved_texture_gamma ? saved_texture_gamma->c_str() : "") == 0);

  CHECK(std::string(bfbc2::ReGpuNoSettledSkipDefault(false)) == "1");
  CHECK(bfbc2::ReGpuNoSettledSkipDefault(true) == nullptr);
  constexpr char kNoSettledSkipEnvironment[] = "REGPU_NO_SETTLED_SKIP";
  std::optional<std::string> saved_no_settled_skip;
  CHECK(ReadEnvironment(kNoSettledSkipEnvironment, saved_no_settled_skip));
  CHECK(_putenv_s(kNoSettledSkipEnvironment, "") == 0);
  bool rollback_requested = true;
  CHECK(
      bfbc2::ApplyReGpuNoSettledSkipDefault(environment_error, rollback_requested));
  CHECK(environment_error == 0);
  CHECK(!rollback_requested);
  std::optional<std::string> applied_no_settled_skip;
  CHECK(ReadEnvironment(kNoSettledSkipEnvironment, applied_no_settled_skip));
  CHECK(applied_no_settled_skip == "1");
  CHECK(_putenv_s(kNoSettledSkipEnvironment, "0") == 0);
  CHECK(
      bfbc2::ApplyReGpuNoSettledSkipDefault(environment_error, rollback_requested));
  CHECK(rollback_requested);
  std::optional<std::string> normalized_no_settled_skip;
  CHECK(ReadEnvironment(kNoSettledSkipEnvironment, normalized_no_settled_skip));
  CHECK(!normalized_no_settled_skip);
  CHECK(_putenv_s(kNoSettledSkipEnvironment, "1") == 0);
  CHECK(
      bfbc2::ApplyReGpuNoSettledSkipDefault(environment_error, rollback_requested));
  CHECK(!rollback_requested);
  std::optional<std::string> overridden_no_settled_skip;
  CHECK(ReadEnvironment(kNoSettledSkipEnvironment, overridden_no_settled_skip));
  CHECK(overridden_no_settled_skip == "1");
  CHECK(_putenv_s(kNoSettledSkipEnvironment,
                  saved_no_settled_skip ? saved_no_settled_skip->c_str() : "") == 0);

  std::puts("bfbc2_regpu_settings_test passed");
  return 0;
}
