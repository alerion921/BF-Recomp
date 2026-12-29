#pragma once
#include <gpu/xenos/host/vulkan/vulkan_device.h>
#include <gpu/xenos/host/vulkan/vulkan_presenter.h>

namespace rex::gpu::vulkan {
class VulkanCommandProcessor;
class VulkanRenderTargetCache;
namespace scene_fx {
void Start(const gpu::vulkan::VulkanDevice* device);
void EndDepth(VulkanCommandProcessor& cp, VulkanRenderTargetCache& cache);
void Observe(VulkanCommandProcessor& cp, VulkanRenderTargetCache& cache,
             uint32_t width, uint32_t height, bool depth, bool opaqueScreen,
             uint64_t shader, const uint32_t* view);
void Jitter(VkViewport& viewport);
VkImageView Record(VulkanCommandProcessor& cp, VkImageView final_view, uint32_t& width,
                   uint32_t& height, uint32_t display_width, uint32_t display_height,
                   uint32_t scale_x, uint32_t scale_y);
void Generate(VulkanCommandProcessor& cp, gpu::vulkan::VulkanPresenter::VulkanGuestOutputRefreshContext& out);
void Finish(gpu::vulkan::VulkanPresenter::VulkanGuestOutputRefreshContext& out);
bool PendingChange();
void Shutdown();
}  // namespace scene_fx
}  // namespace rex::gpu::vulkan
