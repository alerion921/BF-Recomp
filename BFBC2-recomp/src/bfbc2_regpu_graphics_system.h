#pragma once

// Experimental ReGPU graphics system (docs/Implementation/ReGPUPlan.md, R3).
// Built only with BFBC2_ENABLE_REGPU; selected with bfbc2_gpu_system=regpu.

#include <cstdint>
#include <filesystem>
#include <string_view>

#include <rex/system/interfaces/graphics.h>

namespace bfbc2 {

struct EffectivePackageView;

// The SDK's X_STATUS_* macros name X_STATUS unqualified.
using rex::X_STATUS;

// The pinned ReGPU commit (BFBC2_REGPU_REVISION in cmake/bfbc2_regpu.cmake).
const char* ReGpuRevision();

// Supplies the effective package view used by ReGPU's first-boot static shader
// scan. The view is copied because ReGPU scans it asynchronously.
void ConfigureReGpuStaticShaderScan(const EffectivePackageView& package_view,
                                    const std::filesystem::path& game_data_root,
                                    std::string_view level_directory);

// IGraphicsSystem over standalone ReGPU: ReGPU runs the command processor,
// translates shaders, and presents into ReXApp's host window. ReGPU's host
// callbacks are plain function pointers, so only one instance may exist.
class ReGpuGraphicsSystem final : public rex::system::IGraphicsSystem {
 public:
  ReGpuGraphicsSystem();
  ~ReGpuGraphicsSystem() override;

  ReGpuGraphicsSystem(const ReGpuGraphicsSystem&) = delete;
  ReGpuGraphicsSystem& operator=(const ReGpuGraphicsSystem&) = delete;

  // ReGPU presents into the host window ReXApp creates after this call, so
  // there is nothing to build here.
  X_STATUS SetupPresentation(rex::ui::WindowedAppContext* app_context) override;
  // Registers the GPU MMIO range, fills regpu::Config and regpu::Host, and
  // calls regpu::Start on the existing host window.
  X_STATUS SetupGuestGpu(rex::runtime::FunctionDispatcher* function_dispatcher,
                         rex::system::KernelState* kernel_state) override;
  bool has_presentation() const override { return presentation_ready_; }

  void InitializeRingBuffer(uint32_t ptr, uint32_t size_log2) override;
  void EnableReadPointerWriteBack(uint32_t ptr, uint32_t block_size_log2) override;
  void SetInterruptCallback(uint32_t callback, uint32_t user_data) override;
  // ReGPU keeps its own caches under its user directory; this only checks
  // that the title matches the directory chosen at SetupGuestGpu.
  void InitializeShaderStorage(const std::filesystem::path& cache_root, uint32_t title_id,
                               bool blocking) override;

  // Closes the shutdown gate, stops and joins ReGPU, saves its caches, and
  // releases its host-thread references. Shutdown calls it too.
  void BeginShutdown();
  void Shutdown() override;

 private:
  bool presentation_ready_ = false;
  bool started_ = false;
};

}  // namespace bfbc2
