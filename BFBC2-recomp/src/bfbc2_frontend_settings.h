#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace rex::filesystem {
class IFileSystem;
}

namespace bfbc2 {

bool BuildNormalFrontendSettings(std::string_view source, std::string& settings,
                                 std::string& error);

// The same, with extra "Key value" lines appended (later lines win), e.g. the
// online mode's Network.ServerPort.
bool BuildNormalFrontendSettings(std::string_view source,
                                 const std::vector<std::string>& extra,
                                 std::string& settings, std::string& error);

bool BuildDirectCampaignSettings(std::string_view source,
                                 std::string_view campaign_level,
                                 std::string& settings, std::string& error);

bool BuildDirectCampaignSettings(std::string_view source,
                                 std::string_view campaign_level,
                                 const std::vector<std::string>& extra,
                                 std::string& settings, std::string& error);

bool MountNormalFrontendSettings(rex::filesystem::IFileSystem& file_system,
                                 const std::filesystem::path& game_data_root,
                                 std::string& error);

bool MountNormalFrontendSettings(rex::filesystem::IFileSystem& file_system,
                                 const std::filesystem::path& game_data_root,
                                 const std::vector<std::string>& extra,
                                 std::string& error);

bool MountDirectCampaignSettings(
    rex::filesystem::IFileSystem& file_system,
    const std::filesystem::path& game_data_root,
    std::string_view campaign_level, std::string& error);

bool MountDirectCampaignSettings(
    rex::filesystem::IFileSystem& file_system,
    const std::filesystem::path& game_data_root,
    std::string_view campaign_level, const std::vector<std::string>& extra,
    std::string& error);

}  // namespace bfbc2
