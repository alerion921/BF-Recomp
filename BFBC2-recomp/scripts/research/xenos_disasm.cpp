// Disassembles Xenos microcode with the ReXGlue SDK's shader analyzer.
//
// Usage: xenos_disasm <ucode file> [vertex]
//
// The input is the big-endian microcode that shader_database_survey.py
// writes (the container's microcode section). Vertex shaders in the shader
// database have zero vfetch strides, which D3D patches at bind time and the
// analyzer asserts on, so this tool sets a placeholder stride of 16 dwords.
//
// Build from a Developer PowerShell after building bfbc2_recomp (Debug),
// with R = third_party/rexglue-sdk and B = out/build/win-amd64-debug:
//   clang++ -std=c++23 -D_DEBUG -D_DLL -D_MT -Xclang --dependent-lib=msvcrtd
//     -msse4.1 -fno-char8_t -DREX_PLATFORM_WINDOWS=1 -DSPDLOG_COMPILED_LIB
//     -DSPDLOG_FMT_EXTERNAL -DREX_HAS_D3D12=1 -DREX_HAS_VULKAN=1
//     -I$R/include -I$B/rexglue-sdk/include -I$R/thirdparty/fmt/include
//     -I$R/thirdparty/spdlog/include -I$R/thirdparty/simde
//     -I$R/thirdparty/xxHash -isystem $R/thirdparty/tracy/public
//     xenos_disasm.cpp $R/out/win-amd64/rexruntimed.lib
//     $R/out/win-amd64/fmtd.lib $R/out/win-amd64/spdlogd.lib -fuse-ld=lld
//     -o xenos_disasm.exe
// and copy the DLLs from $B next to the executable.

#include <cstdio>
#include <string_view>
#include <vector>

#include <rex/graphics/pipeline/shader/shader.h>
#include <rex/string/buffer.h>

namespace {

uint32_t SwapBytes(uint32_t value) {
  return (value >> 24) | ((value >> 8) & 0xFF00) | ((value << 8) & 0xFF0000) |
         (value << 24);
}

// Sets a placeholder stride on vfetch_full instructions (opcode 0 with the
// must-be-one bit) whose stride is zero. Control-flow instructions come
// first; the first exec's address (bits 0-11) is the first instruction.
void PatchVertexFetchStrides(std::vector<uint32_t> &dwords) {
  if (dwords.empty()) {
    return;
  }
  const size_t first = (SwapBytes(dwords[0]) & 0xFFF) * 3;
  for (size_t index = first; index + 2 < dwords.size(); index += 3) {
    const uint32_t word0 = SwapBytes(dwords[index]);
    const uint32_t word2 = SwapBytes(dwords[index + 2]);
    if ((word0 & 0x1F) == 0 && ((word0 >> 19) & 1) != 0 &&
        (word2 & 0xFF) == 0) {
      dwords[index + 2] = SwapBytes(word2 | 16);
    }
  }
}

} // namespace

int main(int argc, char **argv) {
  if (argc != 2 && !(argc == 3 && std::string_view(argv[2]) == "vertex")) {
    std::fprintf(stderr, "usage: xenos_disasm <ucode file> [vertex]\n");
    return 2;
  }
  FILE *file = std::fopen(argv[1], "rb");
  if (!file) {
    std::fprintf(stderr, "cannot open %s\n", argv[1]);
    return 1;
  }
  std::vector<uint32_t> dwords;
  uint32_t value = 0;
  while (std::fread(&value, sizeof(value), 1, file) == 1) {
    dwords.push_back(value);
  }
  std::fclose(file);
  const bool vertex = argc == 3;
  if (vertex) {
    PatchVertexFetchStrides(dwords);
  }
  rex::graphics::Shader shader(vertex ? rex::graphics::xenos::ShaderType::kVertex
                                      : rex::graphics::xenos::ShaderType::kPixel,
                               1, dwords.data(), dwords.size(),
                               std::endian::big);
  rex::string::StringBuffer buffer;
  shader.AnalyzeUcode(buffer);
  std::printf("%s\n", shader.ucode_disassembly().c_str());
  return 0;
}
