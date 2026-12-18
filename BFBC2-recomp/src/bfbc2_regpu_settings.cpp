#include "bfbc2_regpu_settings.h"

#include <cstdlib>

namespace bfbc2 {
namespace {

bool ReadEnvironment(const char* name, char*& value, int& error_code) {
  size_t size = 0;
  error_code = _dupenv_s(&value, &size, name);
  return error_code == 0;
}

bool ApplyEnvironmentDefault(const char* name, const char* default_value,
                             int& error_code) {
  char* current_value = nullptr;
  if (!ReadEnvironment(name, current_value, error_code)) {
    return false;
  }
  const bool has_environment_override = current_value != nullptr;
  std::free(current_value);
  if (has_environment_override) {
    return true;
  }
  error_code = _putenv_s(name, default_value);
  return error_code == 0;
}

}  // namespace

std::optional<GpuSystem> ParseGpuSystem(std::string_view value) {
  if (value == "rexglue") {
    return GpuSystem::kReXGlue;
  }
  if (value == "regpu") {
    return GpuSystem::kReGpu;
  }
  return std::nullopt;
}

const char* GpuSystemName(GpuSystem system) {
  switch (system) {
    case GpuSystem::kReXGlue:
      return "rexglue";
    case GpuSystem::kReGpu:
      return "regpu";
  }
  return "?";
}

std::optional<GpuSystem> ResolveGpuSystem(const GpuSystemRequest& request,
                                          std::string& error) {
  const auto system = ParseGpuSystem(request.gpu_system);
  if (!system) {
    error = "Unknown bfbc2_gpu_system '" + std::string(request.gpu_system) +
            "' (expected rexglue)";
    return std::nullopt;
  }
  // Accept old profiles even when a previous build cached ReGPU support.
  // The application logs the migration once during graphics setup.
  error.clear();
  return GpuSystem::kReXGlue;
}

const char* ReGpuTextureGammaDefault(bool has_environment_override) {
  return has_environment_override ? nullptr : "1";
}

bool ApplyReGpuTextureGammaDefault(int& error_code) {
  constexpr char kEnvironment[] = "REGPU_TEXTURE_GAMMA";
  return ApplyEnvironmentDefault(kEnvironment, ReGpuTextureGammaDefault(false),
                                 error_code);
}

const char* ReGpuNoSettledSkipDefault(bool has_environment_override) {
  return has_environment_override ? nullptr : "1";
}

bool ApplyReGpuNoSettledSkipDefault(int& error_code,
                                    bool& rollback_requested) {
  constexpr char kEnvironment[] = "REGPU_NO_SETTLED_SKIP";
  char* current_value = nullptr;
  if (!ReadEnvironment(kEnvironment, current_value, error_code)) {
    return false;
  }
  rollback_requested =
      current_value && current_value[0] == '0' && current_value[1] == '\0';
  const bool has_environment_override = current_value != nullptr;
  std::free(current_value);
  if (rollback_requested) {
    error_code = _putenv_s(kEnvironment, "");
    return error_code == 0;
  }
  if (has_environment_override) {
    return true;
  }
  error_code =
      _putenv_s(kEnvironment, ReGpuNoSettledSkipDefault(false));
  return error_code == 0;
}

}  // namespace bfbc2
