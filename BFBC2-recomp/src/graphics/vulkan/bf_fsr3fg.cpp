// BC2, adapted from BF1943: AMD FSR 3.1 frame generation (bf_fsr3fg.h).

#include "bf_fsr3fg.h"

#include <algorithm>
#include <filesystem>
#include <cstring>

#include "rex/logging.h"
#include "gpu/xenos/host/vulkan/vulkan_device.h"
#include "gpu/xenos/host/vulkan/vulkan_instance.h"

// Windows, with the SDK fetched (tools/fetch_fsr3fg.py); otherwise the plain
// Vulkan swapchain calls and no frame generation.
#if BC2_VK_TEMPORAL && defined(_WIN32) && __has_include("framegeneration/include/ffx_framegeneration.h")
#define BF_FSR3FG 1
#ifndef _WINDOWS
#define _WINDOWS
#endif
#include <windows.h>
#include "api/include/ffx_api.h"
#include "api/include/ffx_api_loader.h"
#include "api/include/vk/ffx_api_vk.h"
#include "framegeneration/include/ffx_framegeneration.h"
#include "framegeneration/include/vk/ffx_api_framegeneration_vk.h"
#endif

namespace rex {
namespace gpu {
namespace vulkan {
namespace bffg {

void Publish(Snapshot& destination, const Snapshot& snapshot) {
  destination = snapshot;
}

#ifdef BF_FSR3FG

namespace {

struct State {
  bool tried = false, loaded = false, failed = false;
  int failures = 0;  // (frame generation swapchains that could not be made: three in a row switch it off)
  HMODULE module = nullptr;
  ffxFunctions ffx = {};
  // The swapchain (its context, the replacement entry points) and the frame
  // generation context that dispatches the interpolation.
  ffxContext swapchain_context = nullptr, fg_context = nullptr;
  ffxQueryDescSwapchainReplacementFunctionsVK fn = {};
  VkSwapchainKHR swapchain = VK_NULL_HANDLE;
  // Handed back by the caller after CreateSwapchain destroyed it already.
  VkSwapchainKHR retired = VK_NULL_HANDLE;
  uint32_t family = 0;
  VkFormat format = VK_FORMAT_UNDEFINED;
  uint32_t width = 0, height = 0;
  uint64_t frame_id = 0, last_seq = 0;
  bool first_after_reset = true;
} g;

const VulkanDevice* g_device = nullptr;

// The FidelityFX dispatch callback may be on a pacing thread.
std::atomic<bool> interpolated{false};
uint64_t last_present_count = 0;

// Submits the SDK makes on a queue that may also be used by others: the game
// queue is the presenter's (Xenia locks it), the others get a lock each.
VkResult GameSubmit(uint32_t count, const VkSubmitInfo* submits, VkFence fence) {
  const auto queue = g_device->AcquireQueue(g.family, 0);
  return g_device->GetFunctions().vkQueueSubmit(queue.GetQueue(), count, submits, fence);
}
template <uint32_t kIndex>
VkResult OwnSubmit(uint32_t count, const VkSubmitInfo* submits, VkFence fence) {
  const auto queue = g_device->AcquireQueue(g.family, kIndex);
  return g_device->GetFunctions().vkQueueSubmit(queue.GetQueue(), count, submits, fence);
}

FfxApiResource Image(VkImage image, VkFormat format, uint32_t width, uint32_t height) {
  VkImageCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = format;
  info.extent = {width, height, 1};
  info.mipLevels = 1;
  info.arrayLayers = 1;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  // All of them are kept in VK_IMAGE_LAYOUT_GENERAL.
  return ffxApiGetResourceVK(reinterpret_cast<void*>(image),
                             ffxApiGetImageResourceDescriptionVK(image, info, 0),
                             FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
}

bool Load() {
  if (g.tried) return g.loaded;
  g.tried = true;
  wchar_t exe[32768];
  const auto len = GetModuleFileNameW(nullptr, exe, 32768);
  if (!len || len >= 32768) return false;
  const auto dir = std::filesystem::path(exe).parent_path();
  std::error_code ec;
  if (!std::filesystem::is_regular_file(dir / L"amd_fidelityfx_framegeneration_vk.dll", ec)) {
    REXLOG_WARN("BC2 FSR 3 FG inactive, amd_fidelityfx_framegeneration_vk.dll missing");
    return false;
  }
  g.module = LoadLibraryExW((dir / L"amd_fidelityfx_loader_vk.dll").c_str(), nullptr,
                            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
  if (g.module) {
    ffxLoadFunctions(&g.ffx, g.module);
    if (!g.ffx.CreateContext || !g.ffx.Dispatch || !g.ffx.Query || !g.ffx.Configure || !g.ffx.DestroyContext) {
      FreeLibrary(g.module);
      g.module = nullptr;
    }
  }
  if (!g.module) {
    REXLOG_WARN("fsr3fg: amd_fidelityfx_loader_vk.dll not found or incomplete");
    return false;
  }
  g.loaded = true;
  REXLOG_INFO("fsr3fg: loaded");
  return true;
}

void Teardown(const VulkanDevice* device) {
  if (!g.swapchain_context && !g.fg_context && g.swapchain == VK_NULL_HANDLE) return;
  const auto& dfn = device->GetFunctions();
  if (g.swapchain_context) {
    // The presents the swapchain still has in flight.
    ffxDispatchDescFrameGenerationSwapChainWaitForPresentsVK wait = {};
    wait.header.type = FFX_API_DISPATCH_DESC_TYPE_FGSWAPCHAIN_WAIT_FOR_PRESENTS_VK;
    g.ffx.Dispatch(&g.swapchain_context, &wait.header);
  }
  {
    const auto queue = device->AcquireQueue(device->GetQueueFamilyGraphicsCompute(), 0);
    dfn.vkQueueWaitIdle(queue.GetQueue());
  }
  if (g.fg_context) g.ffx.DestroyContext(&g.fg_context, nullptr);
  g.fg_context = nullptr;
  if (g.swapchain_context) g.ffx.DestroyContext(&g.swapchain_context, nullptr);
  g.swapchain_context = nullptr;
  if (g.swapchain != VK_NULL_HANDLE && g.fn.pOutDestroySwapchainFFXAPI) {
    g.fn.pOutDestroySwapchainFFXAPI(device->GetDevice(), g.swapchain, nullptr, nullptr);
  }
  g.retired = g.swapchain;
  g.swapchain = VK_NULL_HANDLE;
  g.fn = {};
  active = false;
}

// The frame generation swapchain in place of vkCreateSwapchainKHR. False (and
// nothing left behind) if it cannot be made.
bool TryCreate(const VulkanDevice* device, const VkSwapchainCreateInfoKHR& create_info,
               VkSwapchainKHR old_swapchain, VkSwapchainKHR* out, bool* old_consumed) {
  *old_consumed = false;
  const auto& queue_families = device->GetQueueFamilies();
  const uint32_t family = device->GetQueueFamilyGraphicsCompute();
  if (queue_families[family].queues.size() < 1 + kExtraQueues) {
    REXLOG_WARN("fsr3fg: the graphics queue family has {} queue(s), {} needed: frame generation off",
           queue_families[family].queues.size(), 1 + kExtraQueues);
    return false;
  }
  if (create_info.imageSharingMode != VK_SHARING_MODE_EXCLUSIVE) {
    REXLOG_WARN("fsr3fg: the presentation queue family differs from the graphics one: frame generation off");
    return false;
  }
  g_device = device;
  g.family = family;
  VkSwapchainCreateInfoKHR info = create_info;
  // The swapchain the game's passes see is the SDK's; it copies and composes
  // into the real one.
  info.imageUsage |= VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                     VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  VkSwapchainKHR swapchain = old_swapchain;
  info.oldSwapchain = old_swapchain;

  ffxCreateContextDescFrameGenerationSwapChainVersionVK version = {};
  version.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_VERSION_VK;
  version.version = FFX_FRAMEGENERATION_SWAPCHAIN_VK_VERSION;
  ffxCreateContextDescFrameGenerationSwapChainModeVK mode = {};
  mode.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FGSWAPCHAIN_MODE_VK;
  mode.composeOnPresentQueue = false;
  version.header.pNext = &mode.header;
  ffxCreateContextDescFrameGenerationSwapChainVK desc = {};
  desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FGSWAPCHAIN_VK;
  desc.header.pNext = &version.header;
  desc.physicalDevice = device->GetPhysicalDevice();
  desc.device = device->GetDevice();
  desc.swapchain = &swapchain;
  desc.allocator = nullptr;
  desc.createInfo = info;
  desc.gameQueue = {queue_families[family].queues[0]->queue, family, GameSubmit};
  desc.presentQueue = {queue_families[family].queues[1]->queue, family, OwnSubmit<1>};
  desc.asyncComputeQueue = {queue_families[family].queues[2]->queue, family, OwnSubmit<2>};
  desc.imageAcquireQueue = {queue_families[family].queues[3]->queue, family, OwnSubmit<3>};
  ffxReturnCode_t r = g.ffx.CreateContext(&g.swapchain_context, &desc.header, nullptr);
  if (r == FFX_API_RETURN_OK && swapchain != old_swapchain) *old_consumed = old_swapchain != VK_NULL_HANDLE;
  if (r != FFX_API_RETURN_OK || swapchain == VK_NULL_HANDLE) {
    REXLOG_ERROR("fsr3fg: no frame generation swapchain ({})", uint32_t(r));
    if (r == FFX_API_RETURN_OK && g.swapchain_context) g.ffx.DestroyContext(&g.swapchain_context, nullptr);
    g.swapchain_context = nullptr;
    return false;
  }
  g.swapchain = swapchain;
  g.fn = {};
  g.fn.header.type = FFX_API_QUERY_DESC_TYPE_FGSWAPCHAIN_FUNCTIONS_VK;
  if (g.ffx.Query(&g.swapchain_context, &g.fn.header) != FFX_API_RETURN_OK || !g.fn.pOutQueuePresentKHR ||
      !g.fn.pOutGetLastPresentCountFFXAPI || !g.fn.pOutAcquireNextImageKHR || !g.fn.pOutGetSwapchainImagesKHR || !g.fn.pOutDestroySwapchainFFXAPI) {
    REXLOG_ERROR("fsr3fg: the swapchain's entry points are missing");
    Teardown(device);
    return false;
  }

  // The frame generation context that interpolates in the swapchain's presents.
  ffxCreateBackendVKDesc backend = {};
  backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
  backend.deviceContext.vkDevice = device->GetDevice();
  backend.deviceContext.vkPhysicalDevice = device->GetPhysicalDevice();
  backend.deviceContext.vkDeviceProcAddr = device->GetVulkanInstance()->GetFunctions().vkGetDeviceProcAddr;
  ffxCreateContextDescFrameGenerationVersion fg_version = {};
  fg_version.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_VERSION;
  fg_version.version = FFX_FRAMEGENERATION_VERSION;
  ffxCreateContextDescFrameGenerationHudless hudless = {};
  hudless.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_HUDLESS;
  hudless.hudlessBackBufferFormat = ffxApiGetSurfaceFormatVK(VK_FORMAT_R16G16B16A16_SFLOAT);
  hudless.header.pNext = &fg_version.header;
  backend.header.pNext = &hudless.header;
  ffxCreateContextDescFrameGeneration fg = {};
  fg.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
  fg.header.pNext = &backend.header;
  // The game's depth is reversed; its motion vectors are in render pixels.
  fg.flags = FFX_FRAMEGENERATION_ENABLE_DEPTH_INVERTED;
  fg.displaySize = {create_info.imageExtent.width, create_info.imageExtent.height};
  fg.maxRenderSize = fg.displaySize;
  fg.backBufferFormat = ffxApiGetSurfaceFormatVK(create_info.imageFormat);
  r = g.ffx.CreateContext(&g.fg_context, &fg.header, nullptr);
  if (r != FFX_API_RETURN_OK) {
    REXLOG_ERROR("fsr3fg: no frame generation context ({})", uint32_t(r));
    g.fg_context = nullptr;
    Teardown(device);
    return false;
  }
  g.format = create_info.imageFormat;
  g.width = create_info.imageExtent.width;
  g.height = create_info.imageExtent.height;
  last_present_count = 0;
  interpolated.store(false);
  g.frame_id = 0;
  g.last_seq = 0;
  g.first_after_reset = true;
  *out = g.swapchain;
  active = true;
  REXLOG_INFO("fsr3fg: frame generation swapchain {}x{}", g.width, g.height);
  return true;
}

ffxReturnCode_t Interpolate(ffxDispatchDescFrameGeneration* params, void* context) {
  const auto result = g.ffx.Dispatch(reinterpret_cast<ffxContext*>(context), &params->header);
  if (result == FFX_API_RETURN_OK && params->numGeneratedFrames)
    interpolated.store(true, std::memory_order_release);
  return result;
}

}  // namespace

bool Available() { return Load(); }

VkResult CreateSwapchain(const VulkanDevice* device, const VkSwapchainCreateInfoKHR& create_info,
                         VkSwapchainKHR old_swapchain, VkSwapchainKHR* swapchain_out) {
  if ((!requested || g.failed) && g.swapchain && old_swapchain == g.swapchain) {
    // A replacement handle belongs to FFX, never pass it to Vulkan directly.
    Teardown(device);
    old_swapchain = VK_NULL_HANDLE;
  }
  if (requested && !g.failed && Load()) {
    VkSwapchainKHR old = old_swapchain;
    bool gone = false;  // old is destroyed already (the caller's later destroy of it is then a no-op)
    if (old != VK_NULL_HANDLE && old == g.swapchain) {
      Teardown(device);
      old = VK_NULL_HANDLE;
      gone = true;
    } else if (g.swapchain != VK_NULL_HANDLE) {
      Teardown(device);
      g.retired = VK_NULL_HANDLE;  // (a swapchain nobody will destroy again: its handle may be reused)
    }
    bool consumed = false;
    if (TryCreate(device, create_info, old, swapchain_out, &consumed)) {
      g.failures = 0;
      if (old != VK_NULL_HANDLE) g.retired = old_swapchain;  // the SDK destroyed it
      return VK_SUCCESS;
    }
    // Not available here (or not working): the plain swapchain, which must not
    // be made from an old one the SDK already destroyed.
    gone |= consumed;
    g.retired = gone ? old_swapchain : VK_NULL_HANDLE;
    if (gone) old = VK_NULL_HANDLE;
    if (++g.failures >= 3) {
      g.failed = true;
      REXLOG_WARN("fsr3fg: three failures to make the swapchain: frame generation off for this run");
    } else {
      REXLOG_WARN("fsr3fg: failure {} of 3 (tried again with the next swapchain)", g.failures);
    }
    old_swapchain = old;
  }
  VkSwapchainCreateInfoKHR info = create_info;
  info.oldSwapchain = old_swapchain;
  return device->GetFunctions().vkCreateSwapchainKHR(device->GetDevice(), &info, nullptr, swapchain_out);
}

void DestroySwapchain(const VulkanDevice* device, VkSwapchainKHR swapchain) {
  if (swapchain == VK_NULL_HANDLE) return;
  if (swapchain == g.retired) {
    g.retired = VK_NULL_HANDLE;
    return;
  }
  if (swapchain == g.swapchain) {
    Teardown(device);
    g.retired = VK_NULL_HANDLE;
    return;
  }
  device->GetFunctions().vkDestroySwapchainKHR(device->GetDevice(), swapchain, nullptr);
}

VkResult GetSwapchainImages(const VulkanDevice* device, VkSwapchainKHR swapchain, uint32_t* count,
                            VkImage* images) {
  if (swapchain != VK_NULL_HANDLE && swapchain == g.swapchain) {
    return g.fn.pOutGetSwapchainImagesKHR(device->GetDevice(), swapchain, count, images);
  }
  return device->GetFunctions().vkGetSwapchainImagesKHR(device->GetDevice(), swapchain, count, images);
}

VkResult AcquireNextImage(const VulkanDevice* device, VkSwapchainKHR swapchain, uint64_t timeout,
                          VkSemaphore semaphore, uint32_t* image_index) {
  if (swapchain != VK_NULL_HANDLE && swapchain == g.swapchain) {
    VkResult r = g.fn.pOutAcquireNextImageKHR(device->GetDevice(), swapchain, timeout, semaphore, VK_NULL_HANDLE,
                                              image_index);
    return r;
  }
  return device->GetFunctions().vkAcquireNextImageKHR(device->GetDevice(), swapchain, timeout, semaphore,
                                                   VK_NULL_HANDLE, image_index);
}

VkResult QueuePresent(const VulkanDevice* device, VkQueue queue, const VkPresentInfoKHR& present_info, bc2::Upscaler mode, bool generated) {
  if (present_info.swapchainCount == 1 && present_info.pSwapchains[0] != VK_NULL_HANDLE &&
      present_info.pSwapchains[0] == g.swapchain) {
    const auto result = g.fn.pOutQueuePresentKHR(queue, &present_info);
    if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) {
      const auto count = g.fn.pOutGetLastPresentCountFFXAPI(g.swapchain);
      const auto delta = count >= last_present_count ? count-last_present_count : 0;
      last_present_count = count;
      bc2::Presented(int(mode), interpolated.exchange(false) ? 2 : 0, int(delta));
    }
    return result;
  }
  const auto result = device->GetFunctions().vkQueuePresentKHR(queue, &present_info);
  if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR)
    bc2::Presented(int(mode), generated ? 1 : 0);
  return result;
}

void BeginPresent(const VulkanDevice* device, VkSwapchainKHR swapchain, VkCommandBuffer command_buffer,
                  uint32_t width, uint32_t height, const Snapshot& s) {
  if (swapchain == VK_NULL_HANDLE || swapchain != g.swapchain || !g.fg_context) return;
  // A new game frame: it and the one before it get a generated frame between
  // them; a repaint of the same game frame is only presented.
  const bool usable = s.seq && s.depth && s.motion && s.render_width && s.render_height &&
                      width == g.width && height == g.height &&
                      s.render_width <= width && s.render_height <= height;
  const bool generate = usable && s.seq != g.last_seq;
  const bool hudless = generate && s.hudless && s.display_width == width && s.display_height == height;
  ++g.frame_id;
  if (!usable) g.first_after_reset = true;

  ffxConfigureDescFrameGeneration config = {};
  config.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
  config.swapChain = reinterpret_cast<void*>(swapchain);
  config.presentCallback = nullptr;
  config.presentCallbackUserContext = nullptr;
  config.frameGenerationCallback = Interpolate;
  config.frameGenerationCallbackUserContext = &g.fg_context;
  config.frameGenerationEnabled = generate;
  config.allowAsyncWorkloads = false;
  if (hudless) config.HUDLessColor = Image(s.hudless, VK_FORMAT_R16G16B16A16_SFLOAT, width, height);
  config.flags = 0;
  config.onlyPresentGenerated = false;
  config.generationRect = {0, 0, int32_t(width), int32_t(height)};
  config.frameID = g.frame_id;
  ffxReturnCode_t r = g.ffx.Configure(&g.fg_context, &config.header);
  if (r != FFX_API_RETURN_OK) {
    static int logs = 0;
    if (logs++ < 5) REXLOG_ERROR("fsr3fg: configure failed ({})", uint32_t(r));
    g.first_after_reset = true;
    if (generate) {
      config.frameGenerationEnabled = false;
      config.HUDLessColor = {};
      g.ffx.Configure(&g.fg_context, &config.header);
    }
    return;
  }
  if (!generate) return;

  // What the game frame wrote (the command processor's copies) to compute.
  const VkMemoryBarrier barrier = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_MEMORY_WRITE_BIT,
                                   VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
  device->GetFunctions().vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &barrier, 0, nullptr, 0,
                                           nullptr);
  ffxDispatchDescFrameGenerationPrepareV2 prepare = {};
  prepare.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2;
  prepare.frameID = g.frame_id;
  prepare.flags = 0;
  prepare.commandList = command_buffer;
  prepare.renderSize = {s.render_width, s.render_height};
  prepare.jitterOffset = {s.jitter_x, s.jitter_y};
  prepare.motionVectorScale = {1.0f, 1.0f};  // already in render pixels
  prepare.frameTimeDelta = s.frame_ms;
  prepare.reset = s.reset || g.first_after_reset || s.seq != g.last_seq + 1;
  prepare.cameraNear = s.near_plane;
  prepare.cameraFar = s.far_plane;
  prepare.cameraFovAngleVertical = s.fov_y;
  prepare.viewSpaceToMetersFactor = 0.0f;
  prepare.depth = Image(s.depth, VK_FORMAT_R32_SFLOAT, s.render_width, s.render_height);
  prepare.motionVectors = Image(s.motion, VK_FORMAT_R16G16_SFLOAT, s.render_width, s.render_height);
  prepare.cameraUp[1] = 1.0f;
  prepare.cameraRight[0] = 1.0f;
  prepare.cameraForward[2] = -1.0f;
  r = g.ffx.Dispatch(&g.fg_context, &prepare.header);
  if (r != FFX_API_RETURN_OK) {
    // Nothing prepared for this frame: it is only presented.
    static int logs = 0;
    g.first_after_reset = true;
    if (logs++ < 5) REXLOG_ERROR("fsr3fg: prepare failed ({})", uint32_t(r));
    ffxConfigureDescFrameGeneration off = config;
    off.frameGenerationEnabled = false;
    off.HUDLessColor = {};
    g.ffx.Configure(&g.fg_context, &off.header);
    return;
  }
  g.last_seq = s.seq;
  g.first_after_reset = false;
}

void Shutdown() {
  if (g_device) Teardown(g_device);
  g_device = nullptr;
  if (g.module) FreeLibrary(g.module);
  g = State{};
  requested = false;
}

#else  // !BF_FSR3FG

bool Available() {
  REXLOG_WARN("BC2 FSR 3 FG support unavailable in this build");
  return false;
}

VkResult CreateSwapchain(const VulkanDevice* device, const VkSwapchainCreateInfoKHR& create_info,
                         VkSwapchainKHR old_swapchain, VkSwapchainKHR* swapchain_out) {
  VkSwapchainCreateInfoKHR info = create_info;
  info.oldSwapchain = old_swapchain;
  return device->GetFunctions().vkCreateSwapchainKHR(device->GetDevice(), &info, nullptr, swapchain_out);
}
void DestroySwapchain(const VulkanDevice* device, VkSwapchainKHR swapchain) {
  device->GetFunctions().vkDestroySwapchainKHR(device->GetDevice(), swapchain, nullptr);
}
VkResult GetSwapchainImages(const VulkanDevice* device, VkSwapchainKHR swapchain, uint32_t* count,
                            VkImage* images) {
  return device->GetFunctions().vkGetSwapchainImagesKHR(device->GetDevice(), swapchain, count, images);
}
VkResult AcquireNextImage(const VulkanDevice* device, VkSwapchainKHR swapchain, uint64_t timeout,
                          VkSemaphore semaphore, uint32_t* image_index) {
  return device->GetFunctions().vkAcquireNextImageKHR(device->GetDevice(), swapchain, timeout, semaphore,
                                                   VK_NULL_HANDLE, image_index);
}
VkResult QueuePresent(const VulkanDevice* device, VkQueue queue, const VkPresentInfoKHR& present_info, bc2::Upscaler mode, bool generated) {
  const auto result = device->GetFunctions().vkQueuePresentKHR(queue, &present_info);
  if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR)
    bc2::Presented(int(mode), generated ? 1 : 0);
  return result;
}
void BeginPresent(const VulkanDevice*, VkSwapchainKHR, VkCommandBuffer, uint32_t, uint32_t, const Snapshot&) {}
void Shutdown() {}

#endif  // BF_FSR3FG

}  // namespace bffg
}  // namespace vulkan
}  // namespace ui
}  // namespace rex
