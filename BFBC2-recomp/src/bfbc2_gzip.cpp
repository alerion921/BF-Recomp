// bfbc2_recomp - ReXGlue Recompiled Project

#include "bfbc2_gzip.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>

#define MINIZ_ENABLE_INFLATE_APIS
#define MINIZ_USE_SYSTEM_MALLOC
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#endif
#include "miniz.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

namespace bfbc2 {
namespace {

constexpr uint8_t kGzipFlagHeaderCrc = 1U << 1;
constexpr uint8_t kGzipFlagExtra = 1U << 2;
constexpr uint8_t kGzipFlagName = 1U << 3;
constexpr uint8_t kGzipFlagComment = 1U << 4;
constexpr uint8_t kGzipReservedFlags = 0xE0;
constexpr size_t kGzipHeaderSize = 10;
constexpr size_t kGzipTrailerSize = 8;

uint16_t LoadU16LittleEndian(std::span<const uint8_t> input, size_t offset) {
  return uint16_t(input[offset]) | (uint16_t(input[offset + 1]) << 8);
}

uint32_t LoadU32LittleEndian(std::span<const uint8_t> input, size_t offset) {
  return uint32_t(input[offset]) | (uint32_t(input[offset + 1]) << 8) |
         (uint32_t(input[offset + 2]) << 16) | (uint32_t(input[offset + 3]) << 24);
}

void AppendU32LittleEndian(std::vector<uint8_t>& output, uint32_t value) {
  output.push_back(static_cast<uint8_t>(value));
  output.push_back(static_cast<uint8_t>(value >> 8));
  output.push_back(static_cast<uint8_t>(value >> 16));
  output.push_back(static_cast<uint8_t>(value >> 24));
}

bool SkipZeroTerminatedField(std::span<const uint8_t> input, size_t limit, size_t& offset,
                             std::string& error) {
  while (offset < limit && input[offset] != 0) {
    ++offset;
  }
  if (offset == limit) {
    error = "gzip header contains an unterminated field";
    return false;
  }
  ++offset;
  return true;
}

bool InflateRawMember(std::span<const uint8_t> input,
                      size_t maximum_output_size,
                      std::vector<uint8_t>& output,
                      size_t& consumed_size,
                      std::string& error) {
  constexpr size_t kInputChunkSize = 64 * 1024;
  std::array<uint8_t, TINFL_LZ_DICT_SIZE> dictionary{};
  tinfl_decompressor decompressor;
  tinfl_init(&decompressor);

  size_t input_offset = 0;
  size_t dictionary_offset = 0;
  bool exact_boundary_mode = false;
  while (input_offset < input.size()) {
    const size_t available_input =
        std::min(exact_boundary_mode ? size_t{1} : kInputChunkSize,
                 input.size() - input_offset);
    const size_t checkpoint_input_offset = input_offset;
    const size_t checkpoint_dictionary_offset = dictionary_offset;
    const size_t checkpoint_output_size = output.size();
    tinfl_decompressor checkpoint_decompressor;
    std::array<uint8_t, TINFL_LZ_DICT_SIZE> checkpoint_dictionary;
    if (!exact_boundary_mode) {
      checkpoint_decompressor = decompressor;
      checkpoint_dictionary = dictionary;
    }

    size_t consumed_input = available_input;
    size_t produced_output = dictionary.size() - dictionary_offset;
    const uint32_t flags =
        input_offset + available_input < input.size()
            ? TINFL_FLAG_HAS_MORE_INPUT
            : 0;
    const tinfl_status status = tinfl_decompress(
        &decompressor, input.data() + input_offset, &consumed_input,
        dictionary.data(), dictionary.data() + dictionary_offset,
        &produced_output, flags);
    input_offset += consumed_input;
    if (produced_output > maximum_output_size - output.size()) {
      error = "gzip output exceeds the supported size";
      return false;
    }
    output.insert(output.end(), dictionary.data() + dictionary_offset,
                  dictionary.data() + dictionary_offset + produced_output);
    dictionary_offset =
        (dictionary_offset + produced_output) & (TINFL_LZ_DICT_SIZE - 1);

    if (status == TINFL_STATUS_DONE) {
      if (!exact_boundary_mode && available_input > 1) {
        input_offset = checkpoint_input_offset;
        dictionary_offset = checkpoint_dictionary_offset;
        output.resize(checkpoint_output_size);
        decompressor = checkpoint_decompressor;
        dictionary = checkpoint_dictionary;
        exact_boundary_mode = true;
        continue;
      }
      consumed_size = input_offset;
      return true;
    }
    if (status < 0) {
      error = "gzip deflate payload could not be decompressed";
      return false;
    }
    if (consumed_input == 0 && produced_output == 0) {
      error = "gzip deflate decoder made no progress";
      return false;
    }
  }

  error = "gzip deflate payload is truncated";
  return false;
}

bool DecompressGzipInternal(std::span<const uint8_t> input, size_t maximum_output_size,
                            bool allow_multiple_members,
                            bool allow_zero_padding,
                            std::vector<uint8_t>& output,
                            std::string& error) {
  output.clear();
  size_t member_offset = 0;
  size_t member_count = 0;
  while (member_offset < input.size()) {
    if (input.size() - member_offset < kGzipHeaderSize + kGzipTrailerSize ||
        input[member_offset] != 0x1F || input[member_offset + 1] != 0x8B ||
        input[member_offset + 2] != 8) {
      output.clear();
      error = "input is not a supported gzip stream";
      return false;
    }

    const uint8_t flags = input[member_offset + 3];
    if (flags & kGzipReservedFlags) {
      output.clear();
      error = "gzip header uses reserved flags";
      return false;
    }

    size_t compressed_offset = member_offset + kGzipHeaderSize;
    if (flags & kGzipFlagExtra) {
      if (compressed_offset + 2 > input.size()) {
        output.clear();
        error = "gzip extra-field length is truncated";
        return false;
      }
      const size_t extra_size = LoadU16LittleEndian(input, compressed_offset);
      compressed_offset += 2;
      if (extra_size > input.size() - compressed_offset) {
        output.clear();
        error = "gzip extra field is truncated";
        return false;
      }
      compressed_offset += extra_size;
    }
    if ((flags & kGzipFlagName) &&
        !SkipZeroTerminatedField(input, input.size(), compressed_offset, error)) {
      output.clear();
      return false;
    }
    if ((flags & kGzipFlagComment) &&
        !SkipZeroTerminatedField(input, input.size(), compressed_offset, error)) {
      output.clear();
      return false;
    }
    if (flags & kGzipFlagHeaderCrc) {
      if (compressed_offset + 2 > input.size()) {
        output.clear();
        error = "gzip header CRC is truncated";
        return false;
      }
      compressed_offset += 2;
    }
    if (compressed_offset >= input.size()) {
      output.clear();
      error = "gzip stream does not contain a deflate payload";
      return false;
    }

    const size_t output_start = output.size();
    size_t compressed_size = 0;
    if (!InflateRawMember(input.subspan(compressed_offset),
                          maximum_output_size, output, compressed_size,
                          error)) {
      output.clear();
      return false;
    }
    if (compressed_size > input.size() - compressed_offset ||
        input.size() - compressed_offset - compressed_size < kGzipTrailerSize) {
      output.clear();
      error = "gzip trailer is truncated";
      return false;
    }

    const size_t trailer_offset = compressed_offset + compressed_size;
    const uint32_t expected_crc = LoadU32LittleEndian(input, trailer_offset);
    const uint32_t expected_size = LoadU32LittleEndian(input, trailer_offset + 4);
    const size_t member_output_size = output.size() - output_start;
    if (member_output_size > std::numeric_limits<uint32_t>::max() ||
        expected_size != static_cast<uint32_t>(member_output_size)) {
      output.clear();
      error = "gzip output size does not match";
      return false;
    }
    const uint32_t actual_crc = static_cast<uint32_t>(
        mz_crc32(MZ_CRC32_INIT, output.data() + output_start, member_output_size));
    if (actual_crc != expected_crc) {
      output.clear();
      error = "gzip payload CRC does not match";
      return false;
    }

    ++member_count;
    member_offset = trailer_offset + kGzipTrailerSize;
    if (!allow_multiple_members && member_offset != input.size()) {
      if (allow_zero_padding &&
          std::all_of(input.begin() + member_offset, input.end(),
                      [](uint8_t value) { return value == 0; })) {
        member_offset = input.size();
        continue;
      }
      output.clear();
      error = "gzip stream contains multiple members";
      return false;
    }
  }

  if (member_count == 0) {
    error = "input is not a supported gzip stream";
    return false;
  }
  return true;
}

}  // namespace

bool DecompressGzip(std::span<const uint8_t> input, size_t maximum_output_size,
                    std::vector<uint8_t>& output, std::string& error) {
  error.clear();
  return DecompressGzipInternal(input, maximum_output_size, false, false,
                                output, error);
}

bool DecompressZeroPaddedGzip(std::span<const uint8_t> input,
                              size_t maximum_output_size,
                              std::vector<uint8_t>& output,
                              std::string& error) {
  error.clear();
  return DecompressGzipInternal(input, maximum_output_size, false, true,
                                output, error);
}

bool DecompressConcatenatedGzip(std::span<const uint8_t> input,
                                size_t maximum_output_size,
                                std::vector<uint8_t>& output,
                                std::string& error) {
  error.clear();
  return DecompressGzipInternal(input, maximum_output_size, true, false,
                                output, error);
}

bool CompressGzip(std::span<const uint8_t> input, std::vector<uint8_t>& output,
                  std::string& error) {
  output.clear();
  if (input.size() > std::numeric_limits<uint32_t>::max()) {
    error = "gzip input exceeds the supported size";
    return false;
  }

  size_t compressed_size = 0;
  void* compressed = tdefl_compress_mem_to_heap(input.data(), input.size(), &compressed_size,
                                                TDEFL_DEFAULT_MAX_PROBES);
  if (!compressed) {
    error = "gzip deflate payload could not be compressed";
    return false;
  }

  const uint8_t header[kGzipHeaderSize] = {0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 0, 0xFF};
  output.reserve(kGzipHeaderSize + compressed_size + kGzipTrailerSize);
  output.insert(output.end(), std::begin(header), std::end(header));
  const auto* compressed_bytes = static_cast<const uint8_t*>(compressed);
  output.insert(output.end(), compressed_bytes, compressed_bytes + compressed_size);
  mz_free(compressed);

  const uint32_t crc = static_cast<uint32_t>(mz_crc32(MZ_CRC32_INIT, input.data(), input.size()));
  AppendU32LittleEndian(output, crc);
  AppendU32LittleEndian(output, static_cast<uint32_t>(input.size()));
  return true;
}

bool CompressGzipWithFlags(std::span<const uint8_t> input, std::vector<uint8_t>& output,
                           int flags, std::string& error) {
  output.clear();
  if (input.size() > std::numeric_limits<uint32_t>::max()) {
    error = "gzip input exceeds the supported size";
    return false;
  }

  size_t compressed_size = 0;
  void* compressed = tdefl_compress_mem_to_heap(input.data(), input.size(), &compressed_size, flags);
  if (!compressed) {
    error = "gzip deflate payload could not be compressed";
    return false;
  }

  const uint8_t header[kGzipHeaderSize] = {0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 0, 0xFF};
  output.reserve(kGzipHeaderSize + compressed_size + kGzipTrailerSize);
  output.insert(output.end(), std::begin(header), std::end(header));
  const auto* compressed_bytes = static_cast<const uint8_t*>(compressed);
  output.insert(output.end(), compressed_bytes, compressed_bytes + compressed_size);
  mz_free(compressed);

  const uint32_t crc = static_cast<uint32_t>(mz_crc32(MZ_CRC32_INIT, input.data(), input.size()));
  AppendU32LittleEndian(output, crc);
  AppendU32LittleEndian(output, static_cast<uint32_t>(input.size()));
  return true;
}

bool CompressGzipFast(std::span<const uint8_t> input, std::vector<uint8_t>& output,
                      std::string& error) {
  error.clear();
  return CompressGzipWithFlags(input, output, int(TDEFL_GREEDY_PARSING_FLAG) | 32, error);
}

}  // namespace bfbc2

