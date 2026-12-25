// bfbc2_recomp - ReXGlue Recompiled Project

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace bfbc2 {

bool DecompressGzip(std::span<const uint8_t> input, size_t maximum_output_size,
                    std::vector<uint8_t>& output, std::string& error);
bool DecompressZeroPaddedGzip(std::span<const uint8_t> input,
                              size_t maximum_output_size,
                              std::vector<uint8_t>& output,
                              std::string& error);
bool DecompressConcatenatedGzip(std::span<const uint8_t> input,
                                size_t maximum_output_size,
                                std::vector<uint8_t>& output,
                                std::string& error);
bool CompressGzip(std::span<const uint8_t> input, std::vector<uint8_t>& output, std::string& error);
bool CompressGzipFast(std::span<const uint8_t> input, std::vector<uint8_t>& output, std::string& error);

}  // namespace bfbc2
