#pragma once
#include <filesystem>

namespace bfbc2 {
void InstallReGpuMenu(void* host, const std::filesystem::path& config);
void RemoveReGpuMenu();
void RefreshReGpuSettings();
}
