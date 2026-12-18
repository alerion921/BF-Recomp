#include "bfbc2_live_settings.h"

#include <rex/cvar.h>

namespace bfbc2 {

bool IsLiveSetting(std::string_view name) {
  const rex::cvar::FlagEntry* entry = rex::cvar::GetFlagInfo(name);
  return entry && entry->type != rex::cvar::FlagType::Command &&
         entry->lifecycle == rex::cvar::Lifecycle::kHotReload;
}

bool SetLiveSetting(const std::filesystem::path& config_path,
                    std::string_view name, std::string_view value,
                    std::string& error) {
  error.clear();
  const rex::cvar::FlagEntry* entry = rex::cvar::GetFlagInfo(name);
  if (!entry) {
    error = "Unknown setting '" + std::string(name) + "'.";
    return false;
  }
  if (entry->type == rex::cvar::FlagType::Command ||
      entry->lifecycle != rex::cvar::Lifecycle::kHotReload) {
    error = "Setting '" + std::string(name) +
            "' is not safe to change while the game is running.";
    return false;
  }

  const std::string previous_value = entry->getter();
  if (!rex::cvar::SetFlagByName(name, value)) {
    error = "The value '" + std::string(value) + "' is invalid for '" +
            std::string(name) + "'.";
    return false;
  }

  if (!rex::cvar::SaveConfigValues(config_path, {name})) {
    rex::cvar::SetFlagByName(name, previous_value);
    error = "The setting could not be saved and was reverted.";
    return false;
  }
  return true;
}

}  // namespace bfbc2
