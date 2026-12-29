
#include "bfbc2_live_settings.h"

#include <rex/cvar.h>
#include <rex/setting.h>
#include <rex/settings_registry.h>

namespace bfbc2 {

    bool IsLiveSetting(std::string_view name) {
        auto* setting = rex::cvar::Find(name);
        return setting && !setting->IsFrozen() &&
            setting->GetConstraints().mode ==
            rex::SettingMode::kNormal;
    }

    bool SetLiveSetting(
        const std::filesystem::path& config_path,
        std::string_view name,
        std::string_view value,
        std::string& error) {

        error.clear();

        auto& registry = REX_SETTINGS();
        auto* setting = rex::cvar::Find(name);

        if (!setting) {
            error = "Unknown setting '" +
                std::string(name) + "'.";
            return false;
        }

        if (setting->IsFrozen() ||
            setting->GetConstraints().mode !=
            rex::SettingMode::kNormal) {
            error = "Setting '" + std::string(name) +
                "' is not safe to change while running.";
            return false;
        }

        const std::string previous_value =
            setting->GetText();

        auto result = setting->SetText(
            rex::SettingLayer::kRuntime, value);

        if (!result) {
            error = result.error().GetDescription();
            return false;
        }

        auto saved = registry.Save(config_path);

        if (!saved) {
            auto reverted = setting->SetText(
                rex::SettingLayer::kRuntime,
                previous_value);

            error = saved.error().GetDescription();

            if (!reverted) {
                error += "; rollback failed: ";
                error += reverted.error().GetDescription();
            }

            return false;
        }

        return true;
    }

}  // namespace bfbc2
