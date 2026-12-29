// GameDlc.xex's copy of the engine's draw-submit path (sub_82F118B8 in Multiplayer Update 3's
// game.xex, sub_82F125C8 in Title Update 6's game_03.xex; CMakeLists.txt names the one built), the
// same code as Game.xex's sub_833E4A30. See native_x_renderer_bfbc2_engine.cpp.

#include <cstdint>

#include "rex/logging.h"

#include <native_x_renderer/hooks.h>

#include "bfbc2_settings_access.h"

namespace {
uint32_t Load32(const uint8_t* base, uint32_t a) {
  const uint8_t* p = base + a;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
}  // namespace

#ifndef BFBC2_DLC_DRAW_SUBMIT
#define BFBC2_DLC_DRAW_SUBMIT 82F118B8
#endif
#define BFBC2_DLC_JOIN2(a, b) a##b
#define BFBC2_DLC_JOIN(a, b) BFBC2_DLC_JOIN2(a, b)

REX_EXTERN(BFBC2_DLC_JOIN(__imp__sub_, BFBC2_DLC_DRAW_SUBMIT));
REX_HOOK_RAW(BFBC2_DLC_JOIN(sub_, BFBC2_DLC_DRAW_SUBMIT)) {
  if (native_x_renderer::detail::g_hooks_active &&
      bfbc2::ReadSetting<bool>("bfbc2.bfbc2_engine_d3d_path", true)) {
    const uint32_t renderer = ctx.r3.u32;
    const uint32_t holder = renderer ? Load32(base, renderer + 672) : 0;
    const uint32_t config = holder ? Load32(base, holder + 44) : 0;
    if (config && base[config + 201]) {
      static bool logged = false;
      if (!logged) {
        logged = true;
        REXLOG_INFO("BC2 DLC renderer config {:08X}: GPU ownership path turned off", config);
      }
      base[config + 201] = 0;
    }
  }
  BFBC2_DLC_JOIN(__imp__sub_, BFBC2_DLC_DRAW_SUBMIT)(ctx, base);
}
