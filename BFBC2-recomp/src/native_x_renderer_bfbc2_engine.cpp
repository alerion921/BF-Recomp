// The engine side of NativeXRenderer for Bad Company 2 (Game.xex).
//
// The engine's renderer config, [[renderer+672]+44], has byte +201: its GPU ownership path, where draws set shaders and
// constants by writing the device/command buffer directly instead of going through the XDK Direct3D calls that
// NativeXRenderer hooks. Clearing it at the start of the draw-submit path (sub_833E4A30; r3 is the renderer) makes
// the engine use SetVertexShader, SetPixelShader and the constant setters. The recorded command-buffer byte +209 is
// left alone so the engine's job-thread draw lists still run through RunCommandBuffer, which NativeXRenderer replays.

#include <cstdint>

#include "bfbc2_settings_access.h"

#include <native_x_renderer/hooks.h>

namespace {
uint32_t Load32(const uint8_t* base, uint32_t a) {
  const uint8_t* p = base + a;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
}  // namespace

REX_EXTERN(__imp__sub_833E4A30);
REX_HOOK_RAW(sub_833E4A30) {
  if (native_x_renderer::detail::g_hooks_active &&
      bfbc2::ReadSetting<bool>("bfbc2.bfbc2_engine_d3d_path", true)) {
    const uint32_t renderer = ctx.r3.u32;
    const uint32_t holder = renderer ? Load32(base, renderer + 672) : 0;
    const uint32_t config = holder ? Load32(base, holder + 44) : 0;
    if (config && base[config + 201]) {
      static bool logged = false;
      if (!logged) {
        logged = true;
        REXLOG_INFO("BC2 renderer config {:08X}: GPU ownership path turned off", config);
      }
      base[config + 201] = 0;
    }
  }
  __imp__sub_833E4A30(ctx, base);
}
