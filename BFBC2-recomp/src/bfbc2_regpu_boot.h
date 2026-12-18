#pragma once
#include <cstdint>
#include <vector>

namespace bfbc2 {
bool DrawReGpuBootScreen(const wchar_t* stage, uint32_t done, uint32_t total,
                         std::vector<uint8_t>& rgba);
}
