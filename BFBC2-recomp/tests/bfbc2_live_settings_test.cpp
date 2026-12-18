#include "bfbc2_live_settings.h"

#include <rex/cvar.h>

#include <chrono>
#include <cstdio>
#include <fstream>

#include <toml++/toml.hpp>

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

}  // namespace

int main() {
  const auto suffix =
      std::chrono::steady_clock::now().time_since_epoch().count();
  const auto config_path = std::filesystem::temp_directory_path() /
                           ("bfbc2-live-settings-" + std::to_string(suffix) +
                            ".toml");
  {
    std::ofstream config(config_path);
    config << "unrelated_setting = 42\n";
  }

  std::string error;
  CHECK(bfbc2::IsLiveSetting("mnk_sensitivity"));
  CHECK(!bfbc2::IsLiveSetting("gpu_backend"));
  CHECK(!bfbc2::IsLiveSetting("input_backend"));
  CHECK(!bfbc2::IsLiveSetting("audio_device_sample_frames"));

  CHECK(bfbc2::SetLiveSetting(config_path, "mnk_sensitivity", "1.75", error));
  auto config = toml::parse_file(config_path.string());
  CHECK(config["unrelated_setting"].value<int64_t>() == 42);
  CHECK(config["mnk_sensitivity"].value<double>() == 1.75);

  CHECK(!bfbc2::SetLiveSetting(config_path, "gpu_backend", "vulkan", error));
  CHECK(!error.empty());
  CHECK(!bfbc2::SetLiveSetting(config_path, "missing_setting", "true", error));

  std::error_code remove_error;
  std::filesystem::remove(config_path, remove_error);
  return 0;
}
