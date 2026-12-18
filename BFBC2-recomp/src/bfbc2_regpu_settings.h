#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace bfbc2 {

// Startup selector for the graphics system (bfbc2_gpu_system). ReXGlue is the
// default and the oracle; ReGPU is the experimental backend from
// docs/Implementation/ReGPUPlan.md.
enum class GpuSystem {
  kReXGlue,
  kReGpu,
};

std::optional<GpuSystem> ParseGpuSystem(std::string_view value);
const char* GpuSystemName(GpuSystem system);

// The inputs that decide whether a selection can start.
struct GpuSystemRequest {
  std::string_view gpu_system;          // bfbc2_gpu_system
  std::string_view gpu_backend;         // gpu_backend
  std::string_view native_render_mode;  // bfbc2_native_render_mode
  bool regpu_compiled = false;          // built with BFBC2_ENABLE_REGPU
};

// Rejects ReGPU when it is not compiled, with the Vulkan backend, or with the
// BFBC2 native renderer (which hooks ReXGlue's command processor). On failure
// returns nullopt and sets error.
std::optional<GpuSystem> ResolveGpuSystem(const GpuSystemRequest& request,
                                          std::string& error);

// BFBC2 relies on the Xenos fetch gamma metadata for material textures. Returns
// the process-environment default to install, or null when the user supplied an
// explicit REGPU_TEXTURE_GAMMA override.
const char* ReGpuTextureGammaDefault(bool has_environment_override);

// Applies the default through the C runtime environment used by ReGPU's
// getenv calls. Returns false and supplies the CRT error code on failure.
bool ApplyReGpuTextureGammaDefault(int& error_code);

// BFBC2 waits for settled opaque pipelines by default rather than dropping a
// one-shot draw. Returns the environment default to install, or null when the
// user supplied an explicit REGPU_NO_SETTLED_SKIP override.
const char* ReGpuNoSettledSkipDefault(bool has_environment_override);

// ReGPU's live switches treat every non-empty value as enabled. An explicit
// REGPU_NO_SETTLED_SKIP=0 is therefore normalized to an unset switch and
// reported through rollback_requested. Other explicit values are preserved.
bool ApplyReGpuNoSettledSkipDefault(int& error_code, bool& rollback_requested);

}  // namespace bfbc2
