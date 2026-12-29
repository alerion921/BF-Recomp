#pragma once
#include <cstdint>
#include <nvsdk_ngx_defs.h>

namespace bc2 {
// NGX's result macro mixes a signed enum with an unsigned mask.
// Keep its semantics with explicit types for ReXGlue's -Wsign-compare.
inline bool NgxFailed(NVSDK_NGX_Result result) {
  return (static_cast<uint32_t>(result) & 0xFFF00000u) ==
         static_cast<uint32_t>(NVSDK_NGX_Result_Fail);
}
}  // namespace bc2
