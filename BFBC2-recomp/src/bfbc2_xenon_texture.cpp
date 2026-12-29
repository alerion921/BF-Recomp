// bfbc2_recomp - ReXGlue Recompiled Project

#include "bfbc2_xenon_texture.h"

#include <algorithm>
#include <array>
#include <limits>
#include <optional>

namespace bfbc2 {
namespace {

constexpr uint32_t kTextureType2D = 0;
constexpr uint32_t kTextureTypeCube = 1;
constexpr uint32_t kMaximumDimension = 16384;

struct FormatLayout {
  BlockTextureFormat format;
  uint32_t bytes_per_block;
  uint32_t block_edge;
};

struct StorageLocation {
  size_t offset = 0;
  uint32_t pitch_blocks = 0;
  uint32_t x_blocks = 0;
  uint32_t y_blocks = 0;
};

struct TextureStorageLayout {
  std::vector<StorageLocation> locations;
  size_t size = 0;
  uint32_t array_size = 0;
};

uint32_t LoadU32BigEndian(std::span<const uint8_t> input, size_t offset) {
  return (static_cast<uint32_t>(input[offset]) << 24) |
         (static_cast<uint32_t>(input[offset + 1]) << 16) |
         (static_cast<uint32_t>(input[offset + 2]) << 8) |
         static_cast<uint32_t>(input[offset + 3]);
}

std::optional<FormatLayout> GetFormatLayout(uint32_t source_format) {
  switch (source_format) {
  case 0:
  case 18:
    return FormatLayout{BlockTextureFormat::kBC1, 8, 4};
  case 1:
    return FormatLayout{BlockTextureFormat::kBC2, 16, 4};
  case 2:
    return FormatLayout{BlockTextureFormat::kBC3, 16, 4};
  case 19:
  case 20:
    return FormatLayout{BlockTextureFormat::kBC5, 16, 4};
  default:
    return std::nullopt;
  }
}

uint32_t CeilLog2(uint32_t value) {
  uint32_t result = 0;
  uint32_t power = 1;
  while (power < value) {
    power <<= 1;
    ++result;
  }
  return result;
}

bool AlignUp(uint64_t value, uint64_t alignment, uint64_t &result) {
  if (value > std::numeric_limits<uint64_t>::max() - (alignment - 1)) {
    return false;
  }
  result = (value + alignment - 1) / alignment * alignment;
  return true;
}

std::optional<std::array<uint32_t, 2>>
GetPackedMipOffset(uint32_t width, uint32_t height, uint32_t mip,
                   uint32_t block_edge) {
  const uint32_t width_log2 = CeilLog2(width);
  const uint32_t height_log2 = CeilLog2(height);
  const uint32_t short_log2 = std::min(width_log2, height_log2);
  if (short_log2 > 4 + mip) {
    return std::nullopt;
  }

  const uint32_t base = short_log2 > 4 ? short_log2 - 4 : 0;
  const uint32_t packed_mip = mip - base;
  uint32_t x = 0;
  uint32_t y = 0;
  if (packed_mip < 3) {
    if (width_log2 > height_log2) {
      y = 16 >> packed_mip;
    } else {
      x = 16 >> packed_mip;
    }
  } else if (width_log2 > height_log2) {
    x = (uint32_t{1} << (width_log2 - base)) >> (packed_mip - 2);
  } else {
    y = (uint32_t{1} << (height_log2 - base)) >> (packed_mip - 2);
  }
  return std::array<uint32_t, 2>{x / block_edge, y / block_edge};
}

bool CalculateStorageLayout(const XenonTextureHeader &header,
                            const FormatLayout &format,
                            TextureStorageLayout &layout,
                            std::string &error) {
  const uint32_t array_size =
      header.type == kTextureTypeCube ? 6 : 1;
  layout = {};
  layout.array_size = array_size;
  layout.locations.resize(static_cast<size_t>(array_size) * header.mip_count);

  const auto block_count = [&](uint32_t value) {
    return std::max((value + format.block_edge - 1) / format.block_edge,
                    uint32_t{1});
  };
  const uint64_t base_width_blocks = block_count(header.width);
  const uint64_t base_height_blocks = block_count(header.height);
  uint64_t base_pitch_blocks = 0;
  uint64_t base_height_aligned = 0;
  if (!AlignUp(base_width_blocks, 32, base_pitch_blocks) ||
      !AlignUp(base_height_blocks, 32, base_height_aligned)) {
    error = "XenonTexture base layout overflows";
    return false;
  }
  uint64_t base_size = base_pitch_blocks * base_height_aligned *
                       format.bytes_per_block;
  if (!AlignUp(base_size, 4096, base_size) ||
      base_size > std::numeric_limits<size_t>::max() / array_size) {
    error = "XenonTexture base storage size overflows";
    return false;
  }

  uint64_t position = base_size * array_size;
  bool has_tail = false;
  uint64_t tail_start = 0;
  uint64_t tail_size = 0;
  uint32_t tail_pitch = 0;
  for (uint32_t mip = 0; mip < header.mip_count; ++mip) {
    const auto packed =
        GetPackedMipOffset(header.width, header.height, mip,
                           format.block_edge);
    if (mip == 0) {
      if (packed) {
        has_tail = true;
        tail_start = 0;
        tail_pitch = static_cast<uint32_t>(base_pitch_blocks);
        tail_size = base_size;
      }
      for (uint32_t slice = 0; slice < array_size; ++slice) {
        auto &location =
            layout.locations[static_cast<size_t>(slice) * header.mip_count];
        location.offset = static_cast<size_t>(slice * base_size);
        location.pitch_blocks = static_cast<uint32_t>(base_pitch_blocks);
        if (packed) {
          location.x_blocks = (*packed)[0];
          location.y_blocks = (*packed)[1];
        }
      }
      continue;
    }

    const uint32_t storage_width =
        std::max((uint32_t{1} << CeilLog2(header.width)) >> mip,
                 uint32_t{1});
    const uint32_t storage_height =
        std::max((uint32_t{1} << CeilLog2(header.height)) >> mip,
                 uint32_t{1});
    const uint64_t width_blocks = block_count(storage_width);
    const uint64_t height_blocks = block_count(storage_height);
    uint64_t pitch_blocks = 0;
    uint64_t height_aligned = 0;
    if (!AlignUp(width_blocks, 32, pitch_blocks) ||
        !AlignUp(height_blocks, 32, height_aligned)) {
      error = "XenonTexture mip layout overflows";
      return false;
    }
    uint64_t mip_size =
        pitch_blocks * height_aligned * format.bytes_per_block;
    if (!AlignUp(mip_size, 4096, mip_size) ||
        mip_size > std::numeric_limits<size_t>::max() / array_size) {
      error = "XenonTexture mip storage size overflows";
      return false;
    }

    if (!packed) {
      for (uint32_t slice = 0; slice < array_size; ++slice) {
        auto &location = layout.locations[static_cast<size_t>(slice) *
                                              header.mip_count +
                                          mip];
        location.offset =
            static_cast<size_t>(position + slice * mip_size);
        location.pitch_blocks = static_cast<uint32_t>(pitch_blocks);
      }
      position += mip_size * array_size;
    } else {
      if (!has_tail) {
        has_tail = true;
        tail_start = position;
        tail_pitch = static_cast<uint32_t>(pitch_blocks);
        tail_size = mip_size;
        position += mip_size * array_size;
      }
      for (uint32_t slice = 0; slice < array_size; ++slice) {
        auto &location = layout.locations[static_cast<size_t>(slice) *
                                              header.mip_count +
                                          mip];
        location.offset =
            static_cast<size_t>(tail_start + slice * tail_size);
        location.pitch_blocks = tail_pitch;
        location.x_blocks = (*packed)[0];
        location.y_blocks = (*packed)[1];
      }
    }
    if (position > std::numeric_limits<size_t>::max()) {
      error = "XenonTexture total storage size overflows";
      return false;
    }
  }

  layout.size = static_cast<size_t>(position);
  return true;
}

} // namespace

size_t XenonTiledBlockIndex(uint32_t x, uint32_t y, uint32_t pitch_blocks,
                            uint32_t bytes_per_block) {
  const uint32_t aligned_width = (pitch_blocks + 31) & ~uint32_t{31};
  const uint32_t log_bytes_per_block = bytes_per_block == 8 ? 3 : 4;
  const uint32_t macro =
      ((x >> 5) + (y >> 5) * (aligned_width >> 5))
      << (log_bytes_per_block + 7);
  const uint32_t micro =
      ((x & 7) + ((y & 6) << 2)) << log_bytes_per_block;
  const uint32_t offset =
      macro + ((micro & ~uint32_t{15}) << 1) + (micro & 15) +
      ((y & 8) << (3 + log_bytes_per_block)) + ((y & 1) << 4);
  return (((offset & ~uint32_t{511}) << 3) +
          ((offset & 448) << 2) + (offset & 63) +
          ((y & 16) << 7) +
          (((((y & 8) >> 2) + (x >> 3)) & 3) << 6)) >>
         log_bytes_per_block;
}

bool ParseXenonTextureHeader(std::span<const uint8_t> input,
                             XenonTextureHeader &header, std::string &error,
                             XenonTextureStatus *status) {
  header = {};
  error.clear();
  if (status) {
    *status = XenonTextureStatus::kMalformed;
  }
  if (input.size() < kXenonTextureHeaderSize) {
    error = "XenonTexture header is truncated";
    return false;
  }

  header.version = LoadU32BigEndian(input, 0);
  header.type = LoadU32BigEndian(input, 4);
  header.source_format = LoadU32BigEndian(input, 8);
  header.flags = LoadU32BigEndian(input, 12);
  header.width = LoadU32BigEndian(input, 16);
  header.height = LoadU32BigEndian(input, 20);
  header.depth = LoadU32BigEndian(input, 24);
  header.mip_count = LoadU32BigEndian(input, 28);
  header.payload_size = LoadU32BigEndian(input, 32);

  if (header.version != 3 || header.width == 0 || header.height == 0 ||
      header.width > kMaximumDimension ||
      header.height > kMaximumDimension || header.mip_count == 0 ||
      header.mip_count > 15 ||
      header.mip_count >
          CeilLog2(std::max(header.width, header.height)) + 1) {
    error = "XenonTexture header fields are invalid";
    return false;
  }
  if (header.payload_size != input.size() - kXenonTextureHeaderSize) {
    error = "XenonTexture payload size does not match the header";
    return false;
  }
  if ((header.type != kTextureType2D &&
       header.type != kTextureTypeCube) ||
      (header.depth != 0 && header.depth != 1) ||
      !GetFormatLayout(header.source_format)) {
    if (status) {
      *status = XenonTextureStatus::kUnsupported;
    }
    error = "XenonTexture type, depth, or format is unsupported";
    return false;
  }
  if (status) {
    *status = XenonTextureStatus::kSuccess;
  }
  return true;
}

bool TrimXenonTextureMips(std::vector<uint8_t> &bytes, uint32_t max_dimension) {
  XenonTextureHeader header;
  std::string error;
  if (!ParseXenonTextureHeader(bytes, header, error) || header.type != kTextureType2D ||
      (header.width & (header.width - 1)) || (header.height & (header.height - 1)) ||
      std::any_of(bytes.begin() + 36, bytes.begin() + kXenonTextureHeaderSize,
                  [](uint8_t value) { return value != 0; })) return false;

  XenonTextureHeader smaller = header;
  while (std::max(smaller.width, smaller.height) > max_dimension &&
         std::min(smaller.width, smaller.height) >= 64 && smaller.mip_count > 1) {
    smaller.width >>= 1;
    smaller.height >>= 1;
    --smaller.mip_count;
  }
  const uint32_t skip = header.mip_count - smaller.mip_count;
  if (!skip) return false;

  const auto format = GetFormatLayout(header.source_format);
  TextureStorageLayout original, retained;
  if (!CalculateStorageLayout(header, *format, original, error) || original.size != header.payload_size ||
      !CalculateStorageLayout(smaller, *format, retained, error)) return false;
  const size_t removed = original.locations[skip].offset;
  if (removed + retained.size != original.size) return false;
  // The Xbox packs small mips into shared tiles. Only remove a prefix if every remaining tile still matches.
  for (uint32_t mip = 0; mip < smaller.mip_count; ++mip) {
    const auto &old = original.locations[skip + mip];
    const auto &next = retained.locations[mip];
    if (old.offset != removed + next.offset || old.pitch_blocks != next.pitch_blocks ||
        old.x_blocks != next.x_blocks || old.y_blocks != next.y_blocks) return false;
  }
  bytes.erase(bytes.begin() + kXenonTextureHeaderSize, bytes.begin() + kXenonTextureHeaderSize + removed);
  const auto store = [&](size_t offset, uint32_t value) {
    for (size_t i = 0; i < 4; ++i) bytes[offset + i] = static_cast<uint8_t>(value >> (24 - 8 * i));
  };
  store(16, smaller.width);
  store(20, smaller.height);
  store(28, smaller.mip_count);
  store(32, static_cast<uint32_t>(retained.size));
  return true;
}

bool DecodeXenonTexture(std::span<const uint8_t> input,
                        const XenonTextureHeader &header,
                        DecodedTexture &texture, std::string &error,
                        size_t maximum_decoded_size,
                        XenonTextureStatus *status) {
  texture = {};
  error.clear();
  if (status) {
    *status = XenonTextureStatus::kMalformed;
  }
  const auto format = GetFormatLayout(header.source_format);
  if (!format || (header.type != kTextureType2D &&
                  header.type != kTextureTypeCube)) {
    if (status) {
      *status = XenonTextureStatus::kUnsupported;
    }
    error = "XenonTexture decode format or type is unsupported";
    return false;
  }
  if (input.size() !=
      kXenonTextureHeaderSize + static_cast<size_t>(header.payload_size)) {
    error = "XenonTexture decode input does not match the parsed header";
    return false;
  }

  TextureStorageLayout storage;
  if (!CalculateStorageLayout(header, *format, storage, error)) {
    return false;
  }
  if (storage.size != header.payload_size) {
    if (status) {
      *status = XenonTextureStatus::kUnsupported;
    }
    error = "XenonTexture storage layout does not match the payload size";
    return false;
  }

  texture.format = format->format;
  texture.width = header.width;
  texture.height = header.height;
  texture.mip_count = header.mip_count;
  texture.array_size = storage.array_size;
  texture.subresources.reserve(static_cast<size_t>(storage.array_size) *
                               header.mip_count);
  size_t decoded_size = 0;
  const auto payload = input.subspan(kXenonTextureHeaderSize);
  for (uint32_t slice = 0; slice < storage.array_size; ++slice) {
    for (uint32_t mip = 0; mip < header.mip_count; ++mip) {
      const uint32_t width = std::max(header.width >> mip, uint32_t{1});
      const uint32_t height = std::max(header.height >> mip, uint32_t{1});
      const uint32_t width_blocks =
          std::max((width + format->block_edge - 1) / format->block_edge,
                   uint32_t{1});
      const uint32_t height_blocks =
          std::max((height + format->block_edge - 1) / format->block_edge,
                   uint32_t{1});
      const uint64_t subresource_size =
          static_cast<uint64_t>(width_blocks) * height_blocks *
          format->bytes_per_block;
      if (subresource_size > maximum_decoded_size - decoded_size) {
        error = "XenonTexture decoded output exceeds the configured limit";
        return false;
      }

      DecodedTextureSubresource subresource;
      subresource.array_slice = slice;
      subresource.mip_level = mip;
      subresource.width = width;
      subresource.height = height;
      subresource.row_pitch = width_blocks * format->bytes_per_block;
      subresource.blocks.resize(static_cast<size_t>(subresource_size));
      const auto &location =
          storage.locations[static_cast<size_t>(slice) * header.mip_count +
                            mip];
      for (uint32_t y = 0; y < height_blocks; ++y) {
        for (uint32_t x = 0; x < width_blocks; ++x) {
          const size_t source_block = XenonTiledBlockIndex(
              x + location.x_blocks, y + location.y_blocks,
              location.pitch_blocks, format->bytes_per_block);
          const size_t source_offset =
              location.offset + source_block * format->bytes_per_block;
          const size_t destination_offset =
              (static_cast<size_t>(y) * width_blocks + x) *
              format->bytes_per_block;
          if (source_offset > payload.size() ||
              format->bytes_per_block > payload.size() - source_offset) {
            error = "XenonTexture tiled block exceeds the payload";
            return false;
          }
          for (size_t byte = 0; byte < format->bytes_per_block; ++byte) {
            subresource.blocks[destination_offset + byte] =
                payload[source_offset + (byte ^ 1)];
          }
        }
      }
      decoded_size += static_cast<size_t>(subresource_size);
      texture.subresources.push_back(std::move(subresource));
    }
  }

  if (status) {
    *status = XenonTextureStatus::kSuccess;
  }
  return true;
}

} // namespace bfbc2
