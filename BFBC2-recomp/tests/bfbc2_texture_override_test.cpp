#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <rex/cvar.h>
#include <rex/crypto/sha256.h>
#include <rex/graphics/pipeline/texture/override.h>
#include <rex/graphics/pipeline/shader/shader.h>
#include <rex/logging.h>
#include <rex/runtime.h>

namespace {

bool Check(bool condition, const char *expression, int line) {
  if (!condition) {
    std::fprintf(stderr, "line %d: %s\n", line, expression);
  }
  return condition;
}

#define CHECK(expression)                                                      \
  do {                                                                         \
    if (!Check((expression), #expression, __LINE__))                           \
      return false;                                                            \
  } while (false)

void PutU32(std::vector<uint8_t> &data, size_t offset, uint32_t value) {
  for (size_t i = 0; i < 4; ++i) {
    data[offset + i] = uint8_t(value >> (i * 8));
  }
}

std::vector<uint8_t> MakeDds(uint32_t width, uint32_t height) {
  const uint32_t mip_count = std::bit_width(std::max(width, height));
  size_t payload_size = 0;
  for (uint32_t mip = 0; mip < mip_count; ++mip) {
    payload_size += size_t(std::max((width >> mip) + 3, 4u) / 4) *
                    (std::max((height >> mip) + 3, 4u) / 4) * 8;
  }
  std::vector<uint8_t> data(128 + payload_size, 0);
  std::fill(data.begin() + 128, data.end(), 0x5A);
  PutU32(data, 0, 0x20534444);
  PutU32(data, 4, 124);
  PutU32(data, 8, 0xA1007);
  PutU32(data, 12, height);
  PutU32(data, 16, width);
  PutU32(data, 20, width / 4 * (height / 4) * 8);
  PutU32(data, 28, mip_count);
  PutU32(data, 76, 32);
  PutU32(data, 80, 4);
  PutU32(data, 84, 0x31545844);
  PutU32(data, 108, 0x401008);
  return data;
}

bool WriteBytes(const std::filesystem::path &path,
                const std::vector<uint8_t> &bytes) {
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  file.write(reinterpret_cast<const char *>(bytes.data()), bytes.size());
  file.close();
  return bool(file);
}

bool WriteText(const std::filesystem::path &path, const std::string &text) {
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  file << text;
  file.close();
  return bool(file);
}

struct TestDirectory {
  std::filesystem::path path;
  std::string hash = std::string(64, 'a');
  std::string other_hash = std::string(64, 'b');

  TestDirectory() {
    path = std::filesystem::temp_directory_path() /
           ("bfbc2-texture-test-" +
            std::to_string(std::chrono::steady_clock::now()
                               .time_since_epoch()
                               .count()));
  }
  ~TestDirectory() {
    std::error_code error;
    std::filesystem::remove(path / "textures.manifest", error);
    std::filesystem::remove(path / (hash + ".dds"), error);
    std::filesystem::remove(path / (other_hash + ".dds"), error);
    std::filesystem::remove(path, error);
  }
};

std::string Entry(const std::string &hash, const std::string &name = "a.res") {
  return hash + "\t128\t128\t8192\t" + std::string(64, 'c') +
         "\t8192\t" + hash + ".dds\t" + name + "\n";
}

bool Run() {
  using rex::graphics::ParsedTextureFetchInstruction;
  using rex::graphics::IsTextureOverrideFetchSafe;
  using rex::graphics::ucode::FetchOpcode;
  using rex::graphics::xenos::FetchOpDimension;
  using rex::graphics::xenos::TextureFilter;
  ParsedTextureFetchInstruction instruction{};
  instruction.opcode = FetchOpcode::kTextureFetch;
  instruction.dimension = FetchOpDimension::k2D;
  CHECK(IsTextureOverrideFetchSafe(instruction, true));
  CHECK(!IsTextureOverrideFetchSafe(instruction, false));
  instruction.opcode = FetchOpcode::kGetTextureComputedLod;
  CHECK(!IsTextureOverrideFetchSafe(instruction, true));
  instruction.opcode = FetchOpcode::kTextureFetch;
  instruction.attributes.use_register_lod = true;
  CHECK(!IsTextureOverrideFetchSafe(instruction, true));
  instruction.attributes.use_register_lod = false;
  instruction.attributes.offset_x = 0.5f;
  CHECK(!IsTextureOverrideFetchSafe(instruction, true));
  instruction.attributes.offset_x = 0.0f;
  instruction.attributes.mip_filter = TextureFilter::kBaseMap;
  CHECK(!IsTextureOverrideFetchSafe(instruction, true));
  instruction.attributes.mip_filter = TextureFilter::kUseFetchConst;
  instruction.attributes.unnormalized_coordinates = true;
  CHECK(!IsTextureOverrideFetchSafe(instruction, true));
  instruction.attributes.unnormalized_coordinates = false;
  instruction.attributes.use_register_gradients = true;
  CHECK(!IsTextureOverrideFetchSafe(instruction, true));
  instruction.attributes.use_register_gradients = false;
  instruction.attributes.use_computed_lod = false;
  CHECK(!IsTextureOverrideFetchSafe(instruction, true));
  instruction.attributes.use_computed_lod = true;
  instruction.attributes.offset_y = 0.5f;
  CHECK(!IsTextureOverrideFetchSafe(instruction, true));
  instruction.attributes.offset_y = 0.0f;
  instruction.attributes.offset_z = 0.5f;
  CHECK(!IsTextureOverrideFetchSafe(instruction, true));

  TestDirectory test;
  rex::graphics::TextureOverridePack pack;
  CHECK(pack.Load(test.path, false));
  CHECK(pack.entries().empty());
  CHECK(!pack.Load(test.path, true));
  CHECK(std::filesystem::create_directory(test.path));

  rex::Runtime runtime({}, test.path);
  rex::RuntimeConfig config;
  config.tool_mode = true;
  using rex::X_STATUS;
  CHECK(runtime.Setup(std::move(config)) == X_STATUS_SUCCESS);
  CHECK(rex::cvar::SetFlagByName("texture_overrides", "true"));
  CHECK(rex::cvar::SetFlagByName("texture_override_directory", ""));
  bool explicit_directory = true;
  CHECK(rex::graphics::GetTextureOverrideDirectory(explicit_directory) ==
        test.path / "mods" / "textures");
  CHECK(!explicit_directory);
  const std::string custom_directory = (test.path / "custom pack").string();
  CHECK(rex::cvar::SetFlagByName("texture_override_directory", custom_directory));
  CHECK(rex::graphics::GetTextureOverrideDirectory(explicit_directory) ==
        std::filesystem::path(custom_directory));
  CHECK(explicit_directory);
  CHECK(rex::cvar::SetFlagByName("texture_overrides", "false"));
  CHECK(rex::graphics::GetTextureOverrideDirectory(explicit_directory).empty());
  CHECK(!explicit_directory);
  CHECK(rex::cvar::SetFlagByName("texture_overrides", "true"));
  CHECK(rex::cvar::SetFlagByName("texture_override_directory", ""));

  const auto manifest = test.path / "textures.manifest";
  const auto texture = test.path / (test.hash + ".dds");
  CHECK(WriteBytes(texture, MakeDds(256, 256)));
  CHECK(WriteText(manifest, "rex-texture-overrides-v2\n" + Entry(test.hash)));
  CHECK(pack.Load(test.path, true));
  CHECK(pack.entries().size() == 1);
  CHECK(pack.HasCandidate(128, 128, 8192));
  CHECK(!pack.HasCandidate(256, 128, 8192));
  const auto *replacement = pack.FindBaseCandidate(128, 128, 8192, test.hash);
  CHECK(replacement != nullptr);
  CHECK(replacement->width == 256 && replacement->height == 256);
  CHECK(replacement->mips.size() == 9);
  CHECK(replacement->mips[0].row_bytes == 512);
  CHECK(replacement->mips[0].row_count == 64);
  CHECK(replacement->blocks.size() == MakeDds(256, 256).size() - 128);
  CHECK(replacement->guest_mip_size == 8192);
  CHECK(replacement->source_mip_hash == std::string(64, 'c'));
  CHECK(pack.FindBaseCandidate(128, 128, 8192, test.other_hash) == nullptr);
  rex::graphics::TextureOverride mip_identity;
  std::vector<uint8_t> source_mips(8192, 0x3A);
  mip_identity.guest_mip_size = uint32_t(source_mips.size());
  mip_identity.source_mip_hash = rex::crypto::sha256(std::string_view(
      reinterpret_cast<const char *>(source_mips.data()), source_mips.size()));
  CHECK(mip_identity.MatchesSourceMips(source_mips));
  source_mips[4095] ^= 1;
  CHECK(!mip_identity.MatchesSourceMips(source_mips));
  source_mips.pop_back();
  CHECK(!mip_identity.MatchesSourceMips(source_mips));
  std::vector<uint8_t> changed_after_load = MakeDds(256, 256);
  changed_after_load.pop_back();
  CHECK(WriteBytes(texture, changed_after_load));
  CHECK(pack.FindBaseCandidate(128, 128, 8192, test.hash) != nullptr);
  CHECK(WriteBytes(texture, MakeDds(256, 256)));

  CHECK(WriteText(manifest, "bad header\n" + Entry(test.hash)));
  CHECK(!pack.Load(test.path, true));
  CHECK(pack.entries().empty());
  CHECK(WriteText(manifest, "rex-texture-overrides-v1\n" + Entry(test.hash)));
  CHECK(!pack.Load(test.path, true));
  CHECK(pack.entries().empty());

  CHECK(WriteText(manifest, "rex-texture-overrides-v2\n" +
                                test.hash + "\t128\t128\t8192\tbad-mip-hash\t8192\t" +
                                test.hash + ".dds\ta.res\n"));
  CHECK(pack.Load(test.path, true));
  CHECK(pack.entries().empty());
  CHECK(WriteText(manifest, "rex-texture-overrides-v2\n" +
                                test.hash + "\t128\t128\t8192\t" +
                                std::string(64, 'c') + "\t0\t" + test.hash + ".dds\ta.res\n"));
  CHECK(pack.Load(test.path, true));
  CHECK(pack.entries().empty());

  CHECK(WriteText(manifest, "rex-texture-overrides-v2\n" + Entry(test.hash) +
                                Entry(test.hash, "duplicate.res")));
  CHECK(!pack.Load(test.path, true));
  CHECK(pack.entries().empty());

  std::vector<uint8_t> truncated = MakeDds(256, 256);
  truncated.pop_back();
  CHECK(WriteBytes(texture, truncated));
  CHECK(WriteText(manifest, "rex-texture-overrides-v2\n" + Entry(test.hash)));
  CHECK(pack.Load(test.path, true));
  CHECK(pack.entries().empty());

  CHECK(WriteBytes(texture, MakeDds(256, 256)));
  std::vector<uint8_t> volume = MakeDds(256, 256);
  PutU32(volume, 24, 2);
  CHECK(WriteBytes(texture, volume));
  CHECK(pack.Load(test.path, true));
  CHECK(pack.entries().empty());
  PutU32(volume, 24, 0);
  PutU32(volume, 112, 0x200);
  CHECK(WriteBytes(texture, volume));
  CHECK(pack.Load(test.path, true));
  CHECK(pack.entries().empty());

  CHECK(WriteBytes(texture, MakeDds(256, 256)));
  CHECK(WriteText(manifest, "rex-texture-overrides-v2\n" +
                                test.hash + "\t128\t128\t8192\t" +
                                std::string(64, 'c') + "\t8192\t../bad.dds\ta.res\n" +
                                Entry(test.other_hash)));
  CHECK(pack.Load(test.path, true));
  CHECK(pack.entries().empty());

  CHECK(WriteText(manifest, "rex-texture-overrides-v2\n" + Entry(test.hash) +
                                Entry(test.other_hash)));
  CHECK(pack.Load(test.path, true));
  CHECK(pack.entries().size() == 1);
  CHECK(pack.FindBaseCandidate(128, 128, 8192, test.hash) != nullptr);
  return true;
}

} // namespace

int main() {
  rex::InitLogging();
  if (!Run()) {
    return EXIT_FAILURE;
  }
  std::puts("Texture override pack checks passed.");
  return EXIT_SUCCESS;
}
