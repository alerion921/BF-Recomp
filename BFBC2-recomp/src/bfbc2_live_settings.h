#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace bfbc2 {

bool IsLiveSetting(std::string_view name);

bool SetLiveSetting(const std::filesystem::path& config_path,
                    std::string_view name, std::string_view value,
                    std::string& error);

}  // namespace bfbc2
