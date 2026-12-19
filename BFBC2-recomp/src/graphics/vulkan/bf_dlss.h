// BC2 Vulkan, adapted from BF1943: NVIDIA DLSS super resolution (thirdparty/dlss, the DLSS SDK 310;
// nvngx_dlss.dll next to the exe). The same frame path as FSR 3 (bf_fsr3.h):
// the pre-HUD frame, the scene's depth and motion vectors, upscaled to the
// window's size, the HUD back on top; only the upscale itself differs.

#ifndef REX_BC2_VULKAN_BF_DLSS_H_
#define REX_BC2_VULKAN_BF_DLSS_H_

#include <string>
#include <vector>
#include <cstdint>

#include "bf_fsr3.h"

namespace rex {
namespace gpu {
namespace bfdlss {

std::vector<std::string> Prepare(VkInstance instance, VkPhysicalDevice physical_device);

// NGX started on this device and DLSS supported (tried once).
bool Available(const gpu::vulkan::VulkanDevice* device);

// Records the upscale into cb (the feature is made, or remade when the sizes
// change, on the way). False if DLSS is not available.
bool Evaluate(const gpu::vulkan::VulkanDevice* device, VkCommandBuffer cb, const bffsr::Frame& frame);

// The jitter for frame index n (Halton 2/3, 8 x the scale squared phases), in
// render pixels, each -0.5...0.5.
void Jitter(uint32_t n, uint32_t render_width, uint32_t display_width, float& x, float& y);

bool CanGenerate(const gpu::vulkan::VulkanDevice* device);
bool Generate(VkCommandBuffer cb, const bffsr::Frame& frame, VkFormat format,
              VkImage color, VkImageView color_view, VkImage result, VkImageView result_view);
void Shutdown(const gpu::vulkan::VulkanDevice* device);

}  // namespace bfdlss
}  // namespace graphics
}  // namespace rex

#endif  // REX_BC2_VULKAN_BF_DLSS_H_
