// BC2, adapted from BF1943: AMD FSR 3.1 frame generation (thirdparty/fidelityfx_fg, the FSR SDK
// 2.4 FFX API; amd_fidelityfx_loader_vk.dll and
// amd_fidelityfx_framegeneration_vk.dll next to the exe, loaded at run time, so
// the game runs without them: the option then just stays off).
//
// The presenter's VkSwapchainKHR is replaced by the SDK's frame generation
// swapchain (the presenter calls the wrappers below instead of the
// vkCreate/Destroy/GetImages/Acquire/Present entry points; with the option off
// they are the plain Vulkan calls). The scene's depth and motion vectors and
// the upscaled frame without the HUD come from the command processor
// (graphics/vulkan/scene_fx.cpp, Publish), once per game frame; at each paint of a new
// game frame the presenter records the frame generation "prepare" pass from
// them, and the swapchain then interpolates one frame between the previous
// and this one inside the present call and paces both presents.

#ifndef REX_UI_VULKAN_BF_FSR3FG_H_
#define REX_UI_VULKAN_BF_FSR3FG_H_

#include <atomic>
#include <memory>
#include <bc2_video.h>
#include <cstdint>

#include "gpu/xenos/host/vulkan/api.h"

namespace rex {
namespace gpu {
namespace vulkan {

class VulkanDevice;

namespace bffg {

// The option (bfbc2_vk_fsr3fg), set before the
// Vulkan device is made: the device then gets the queues and the timeline
// semaphore feature the swapchain needs.
inline std::atomic<bool> requested{false};
inline std::atomic<bool> capable{false};
// Queues the swapchain wants besides the presenter's own (present, async
// compute, image acquire), in the graphics queue family.
constexpr uint32_t kExtraQueues = 3;

// The swapchain is the frame generation one now (the option is on and it
// started).
inline std::atomic<bool> active{false};

// One game frame's inputs, images in VK_IMAGE_LAYOUT_GENERAL (the command
// processor writes a separate copy for each mailbox slot).
struct Snapshot {
  // Owned by the corresponding guest output mailbox image. Its submission
  // references keep the three inputs alive through the GPU read.
  std::shared_ptr<void> storage;
  uint64_t seq = 0;  // 0: none yet
  VkImage depth = VK_NULL_HANDLE;    // R32_SFLOAT, reversed, render size
  VkImage motion = VK_NULL_HANDLE;   // R16G16_SFLOAT, render pixels
  VkImage hudless = VK_NULL_HANDLE;  // R16G16B16A16_SFLOAT, display size: no HUD
  uint32_t render_width = 0, render_height = 0;
  uint32_t display_width = 0, display_height = 0;
  float jitter_x = 0.0f, jitter_y = 0.0f;  // render pixels
  float frame_ms = 16.7f;
  float near_plane = 0.1f, far_plane = 10000.0f, fov_y = 1.0f;
  bool reset = false;
};

// The DLLs are there and load (once).
bool Available();
// From the command processor, before handing the image to the presenter.
void Publish(Snapshot& destination, const Snapshot& snapshot);

// The presenter's swapchain entry points. CreateSwapchain destroys old_swapchain
// itself when it makes the frame generation one (DestroySwapchain of that
// handle afterwards does nothing); where frame generation is off or cannot
// start it is vkCreateSwapchainKHR with old_swapchain.
VkResult CreateSwapchain(const VulkanDevice* device,
                         const VkSwapchainCreateInfoKHR& create_info,
                         VkSwapchainKHR old_swapchain,
                         VkSwapchainKHR* swapchain_out);
void DestroySwapchain(const VulkanDevice* device, VkSwapchainKHR swapchain);
VkResult GetSwapchainImages(const VulkanDevice* device, VkSwapchainKHR swapchain,
                            uint32_t* count, VkImage* images);
VkResult AcquireNextImage(const VulkanDevice* device, VkSwapchainKHR swapchain,
                          uint64_t timeout, VkSemaphore semaphore,
                          uint32_t* image_index);
VkResult QueuePresent(const VulkanDevice* device, VkQueue queue,
                      const VkPresentInfoKHR& present_info, bc2::Upscaler mode, bool generated);

// At the start of the presenter's draw command buffer (before its render
// pass): configures the swapchain for this present and records the prepare
// pass when a new game frame is to be interpolated.
void BeginPresent(const VulkanDevice* device, VkSwapchainKHR swapchain,
                  VkCommandBuffer command_buffer, uint32_t width,
                  uint32_t height, const Snapshot& s);

void Shutdown();

}  // namespace bffg
}  // namespace vulkan
}  // namespace ui
}  // namespace rex

#endif  // REX_UI_VULKAN_BF_FSR3FG_H_
