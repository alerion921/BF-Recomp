#include <array>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <vector>

#include "bfbc2_xenon_texture.h"

namespace {

bool Check(bool condition, const char *expression, int line) {
  if (!condition) {
    std::fprintf(stderr, "line %d: %s\n", line, expression);
  }
  return condition;
}

#define CHECK(expression)                                                      \
  do {                                                                         \
    if (!Check(bool(expression), #expression, __LINE__)) {                     \
      return false;                                                            \
    }                                                                          \
  } while (false)

void StoreU32(std::vector<uint8_t> &bytes, size_t offset, uint32_t value) {
  bytes[offset] = static_cast<uint8_t>(value >> 24);
  bytes[offset + 1] = static_cast<uint8_t>(value >> 16);
  bytes[offset + 2] = static_cast<uint8_t>(value >> 8);
  bytes[offset + 3] = static_cast<uint8_t>(value);
}

std::vector<uint8_t> MakeTexture(uint32_t width, uint32_t height,
                                 uint32_t mip_count,
                                 uint32_t payload_size) {
  std::vector<uint8_t> bytes(bfbc2::kXenonTextureHeaderSize + payload_size);
  StoreU32(bytes, 0, 3);
  StoreU32(bytes, 4, 0);
  StoreU32(bytes, 8, 0);
  StoreU32(bytes, 12, 1);
  StoreU32(bytes, 16, width);
  StoreU32(bytes, 20, height);
  StoreU32(bytes, 24, 0);
  StoreU32(bytes, 28, mip_count);
  StoreU32(bytes, 32, payload_size);
  return bytes;
}

bool Run() {
  CHECK(bfbc2::XenonTiledBlockIndex(0, 0, 32, 8) == 0);
  CHECK(bfbc2::XenonTiledBlockIndex(7, 0, 32, 8) == 37);
  CHECK(bfbc2::XenonTiledBlockIndex(0, 7, 32, 8) == 194);
  CHECK(bfbc2::XenonTiledBlockIndex(8, 8, 32, 8) == 536);
  CHECK(bfbc2::XenonTiledBlockIndex(31, 31, 32, 8) == 1007);
  CHECK(bfbc2::XenonTiledBlockIndex(7, 7, 32, 16) == 371);

  auto input = MakeTexture(32, 32, 1, 8192);
  constexpr size_t kBlockSize = 8;
  for (uint32_t y = 0; y < 8; ++y) {
    for (uint32_t x = 0; x < 8; ++x) {
      const size_t source =
          bfbc2::kXenonTextureHeaderSize +
          bfbc2::XenonTiledBlockIndex(x, y, 32, kBlockSize) *
              kBlockSize;
      const uint8_t value = static_cast<uint8_t>(y * 8 + x);
      for (size_t byte = 0; byte < kBlockSize; ++byte) {
        input[source + (byte ^ 1)] =
            static_cast<uint8_t>(value + byte);
      }
    }
  }

  bfbc2::XenonTextureHeader header;
  bfbc2::XenonTextureStatus status;
  std::string error = "stale";
  CHECK(bfbc2::ParseXenonTextureHeader(input, header, error, &status));
  CHECK(status == bfbc2::XenonTextureStatus::kSuccess);
  CHECK(error.empty());
  CHECK(header.width == 32);
  CHECK(header.payload_size == 8192);

  bfbc2::DecodedTexture texture;
  CHECK(bfbc2::DecodeXenonTexture(input, header, texture, error, 8192,
                                  &status));
  CHECK(texture.format == bfbc2::BlockTextureFormat::kBC1);
  CHECK(texture.subresources.size() == 1);
  CHECK(texture.subresources[0].row_pitch == 64);
  CHECK(texture.subresources[0].blocks.size() == 512);
  for (uint32_t block = 0; block < 64; ++block) {
    for (size_t byte = 0; byte < kBlockSize; ++byte) {
      CHECK(texture.subresources[0].blocks[block * kBlockSize + byte] ==
            static_cast<uint8_t>(block + byte));
    }
  }

  auto packed_mips = MakeTexture(64, 64, 7, 24576);
  CHECK(bfbc2::ParseXenonTextureHeader(packed_mips, header, error));
  CHECK(bfbc2::DecodeXenonTexture(packed_mips, header, texture, error));
  CHECK(texture.subresources.size() == 7);
  CHECK(texture.subresources[0].blocks.size() == 2048);
  CHECK(texture.subresources[1].blocks.size() == 512);
  CHECK(texture.subresources[6].blocks.size() == 8);

  auto large = MakeTexture(1024, 512, 11, 368640);
  for (size_t i = bfbc2::kXenonTextureHeaderSize; i < large.size(); ++i) {
    large[i] = static_cast<uint8_t>((i >> 12) ^ i);
  }
  bfbc2::DecodedTexture full;
  CHECK(bfbc2::ParseXenonTextureHeader(large, header, error));
  CHECK(bfbc2::DecodeXenonTexture(large, header, full, error));
  CHECK(bfbc2::TrimXenonTextureMips(large, 256));
  CHECK(bfbc2::ParseXenonTextureHeader(large, header, error));
  CHECK(header.width == 256 && header.height == 128 && header.mip_count == 9);
  CHECK(bfbc2::DecodeXenonTexture(large, header, texture, error));
  for (size_t i = 0; i < texture.subresources.size(); ++i) {
    CHECK(texture.subresources[i].blocks == full.subresources[i + 2].blocks);
  }
  CHECK(!bfbc2::TrimXenonTextureMips(large, 256));
  auto unknown_layout = MakeTexture(512, 512, 10, 393216);
  const auto original = unknown_layout;
  CHECK(!bfbc2::TrimXenonTextureMips(unknown_layout, 256));
  CHECK(unknown_layout == original);

  auto bad_size = input;
  StoreU32(bad_size, 32, 8191);
  CHECK(!bfbc2::ParseXenonTextureHeader(bad_size, header, error, &status));
  CHECK(status == bfbc2::XenonTextureStatus::kMalformed);

  auto unsupported = input;
  StoreU32(unsupported, 8, 10);
  CHECK(!bfbc2::ParseXenonTextureHeader(unsupported, header, error, &status));
  CHECK(status == bfbc2::XenonTextureStatus::kUnsupported);
  return true;
}

} // namespace

int main() { return Run() ? 0 : 1; }
