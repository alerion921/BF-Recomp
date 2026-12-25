// bfbc2_recomp - ReXGlue Recompiled Project

#ifndef BFBC2_XENON_TEXTURE_H_
#define BFBC2_XENON_TEXTURE_H_

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace bfbc2 {

constexpr size_t kXenonTextureHeaderSize = 92;

enum class BlockTextureFormat {
  kBC1,
  kBC2,
  kBC3,
  kBC5,
};

struct XenonTextureHeader {
  uint32_t version = 0;
  uint32_t type = 0;
  uint32_t source_format = 0;
  uint32_t flags = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t depth = 0;
  uint32_t mip_count = 0;
  uint32_t payload_size = 0;
};

struct DecodedTextureSubresource {
  uint32_t array_slice = 0;
  uint32_t mip_level = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t row_pitch = 0;
  std::vector<uint8_t> blocks;
};

struct DecodedTexture {
  BlockTextureFormat format = BlockTextureFormat::kBC1;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t mip_count = 0;
  uint32_t array_size = 0;
  std::vector<DecodedTextureSubresource> subresources;
};

enum class XenonTextureStatus {
  kSuccess,
  kMalformed,
  kUnsupported,
};

bool ParseXenonTextureHeader(std::span<const uint8_t> input,
                             XenonTextureHeader &header, std::string &error,
                             XenonTextureStatus *status = nullptr);
bool TrimXenonTextureMips(std::vector<uint8_t> &bytes, uint32_t max_dimension);
bool DecodeXenonTexture(std::span<const uint8_t> input,
                        const XenonTextureHeader &header,
                        DecodedTexture &texture, std::string &error,
                        size_t maximum_decoded_size = 1024ull * 1024 * 1024,
                        XenonTextureStatus *status = nullptr);

size_t XenonTiledBlockIndex(uint32_t x, uint32_t y, uint32_t pitch_blocks,
                            uint32_t bytes_per_block);

} // namespace bfbc2

#endif // BFBC2_XENON_TEXTURE_H_
