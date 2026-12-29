#ifndef REX_BC2_VULKAN_BF_FSR3_H_
#define REX_BC2_VULKAN_BF_FSR3_H_

#include <atomic>
#include <cstdint>

#include "gpu/xenos/host/vulkan/api.h"

namespace rex {
namespace gpu {
namespace vulkan {
class VulkanDevice;
}  // namespace vulkan
}  // namespace ui
namespace gpu {
namespace vulkan {
class VulkanCommandProcessor;
}  // namespace vulkan
namespace bffsr {

// The FSR DLLs found and loaded (once).
bool Available();

// One frame's inputs, all images in VK_IMAGE_LAYOUT_GENERAL (render size
// unless said otherwise).
struct Frame {
  VkImage color = VK_NULL_HANDLE;   // the pre-HUD frame
  VkFormat color_format = VK_FORMAT_UNDEFINED;
  VkImage depth = VK_NULL_HANDLE;   // R32_SFLOAT
  VkImage motion = VK_NULL_HANDLE;  // R16G16_SFLOAT, in pixels
  VkImage output = VK_NULL_HANDLE;  // display size, storage-capable
  VkFormat output_format = VK_FORMAT_UNDEFINED;
  // Their views (DLSS).
  VkImageView color_view = VK_NULL_HANDLE, depth_view = VK_NULL_HANDLE;
  VkImageView motion_view = VK_NULL_HANDLE, output_view = VK_NULL_HANDLE;
  int quality = 1;  // 0 native AA, 1 quality, 2 balanced, 3 performance
  uint32_t render_width = 0, render_height = 0;
  uint32_t display_width = 0, display_height = 0;
  float jitter_x = 0.0f, jitter_y = 0.0f;  // pixels
  float frame_ms = 16.7f;
  float near_plane = 0.1f, far_plane = 10000.0f, fov_y = 1.0f;
  float rotation[4][4] = {{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}};
  bool reset = false;
  float sharpness = 0.3f;
};

// Records the upscale into cb. False if FSR is not available or the context
// could not be made (it is remade when the sizes change).
bool Dispatch(const gpu::vulkan::VulkanDevice* device, VkCommandBuffer cb, const Frame& frame);

// The jitter for frame index n (Halton 2/3, the phase count FSR asks for at
// these sizes), in render pixels, each -0.5...0.5.
void Jitter(uint32_t n, uint32_t render_width, uint32_t display_width, float& x, float& y);

void Shutdown();

}  // namespace bffsr
}  // namespace graphics
}  // namespace rex

#endif  // REX_BC2_VULKAN_BF_FSR3_H_
