// BC2 Vulkan, adapted from BF1943: AMD FSR 3 temporal upscaling (bf_fsr3.h).

#include "bf_fsr3.h"

#include <chrono>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

#include <algorithm>
#include <windows.h>
#include <filesystem>
#include <rex/logging.h>
#include <gpu/xenos/host/vulkan/vulkan_device.h>
#include <gpu/xenos/host/vulkan/vulkan_instance.h>
#include "ffx_api.h"
#include "ffx_api_loader.h"
#include "ffx_upscale.h"
#include "vk/ffx_api_vk.h"

namespace rex {
namespace gpu {
namespace bffsr {
namespace {

bool tried = false;
HMODULE module = nullptr;
ffxFunctions ffx = {};
ffxContext context = nullptr;
uint32_t context_render_w = 0, context_render_h = 0, context_display_w = 0, context_display_h = 0;

void Message(uint32_t type, const wchar_t* message) {
  char text[512];
  size_t n = 0;
  for (; message[n] && n + 1 < sizeof(text); ++n) text[n] = char(message[n] < 128 ? message[n] : '?');
  text[n] = 0;
  REXLOG_INFO("fsr3: {}{}", type == FFX_API_MESSAGE_TYPE_ERROR ? "error: " : "", text);
}

FfxApiResource Image(VkImage image, VkFormat format, uint32_t width, uint32_t height, bool storage) {
  VkImageCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = format;
  info.extent = {width, height, 1};
  info.mipLevels = 1;
  info.arrayLayers = 1;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | (storage ? VK_IMAGE_USAGE_STORAGE_BIT : 0);
  // All of them are in VK_IMAGE_LAYOUT_GENERAL (FSR's state for that).
  return ffxApiGetResourceVK(reinterpret_cast<void*>(image),
                             ffxApiGetImageResourceDescriptionVK(image, info, 0),
                             FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
}

bool EnsureContext(const gpu::vulkan::VulkanDevice* device, const Frame& f) {
  if (context && context_render_w == f.render_width && context_render_h == f.render_height &&
      context_display_w == f.display_width && context_display_h == f.display_height) {
    return true;
  }
  if (context) return false;
  ffxCreateBackendVKDesc backend = {};
  backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
  backend.deviceContext.vkDevice = device->GetDevice();
  backend.deviceContext.vkPhysicalDevice = device->GetPhysicalDevice();
  backend.deviceContext.vkDeviceProcAddr = device->GetVulkanInstance()->GetFunctions().vkGetDeviceProcAddr;
  ffxCreateContextDescUpscale desc = {};
  desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
  desc.header.pNext = &backend.header;
  // Depth: reversed (the game's), the colour: the tone-mapped frame.
  desc.flags = FFX_UPSCALE_ENABLE_DEPTH_INVERTED | FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE;
  desc.maxRenderSize = {f.render_width, f.render_height};
  desc.maxUpscaleSize = {f.display_width, f.display_height};
  desc.fpMessage = Message;
  if (ffx.CreateContext(&context, &desc.header, nullptr) != FFX_API_RETURN_OK) {
    REXLOG_WARN("fsr3: no context for {}x{} -> {}x{}", f.render_width, f.render_height, f.display_width,
           f.display_height);
    context = nullptr;
    return false;
  }
  context_render_w = f.render_width, context_render_h = f.render_height;
  context_display_w = f.display_width, context_display_h = f.display_height;
  REXLOG_INFO("fsr3: context {}x{} -> {}x{}", f.render_width, f.render_height, f.display_width,
         f.display_height);
  return true;
}

}  // namespace

bool Available() {
  if (!tried) {
    tried = true;
    wchar_t exe[32768];
    auto len = GetModuleFileNameW(nullptr, exe, 32768);
    if (!len || len >= 32768) return false;
    const auto dir = std::filesystem::path(exe).parent_path();
    std::error_code ec;
    if (std::filesystem::is_regular_file(dir / L"amd_fidelityfx_upscaler_vk.dll", ec))
      module = LoadLibraryExW((dir / L"amd_fidelityfx_loader_vk.dll").c_str(), nullptr,
          LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (module) {
      ffxLoadFunctions(&ffx, module);
      if (!ffx.CreateContext || !ffx.Dispatch || !ffx.Query || !ffx.DestroyContext) {
        FreeLibrary(module);
        module = nullptr;
      }
    }
    REXLOG_INFO("fsr3: {}", module ? "loaded" : "amd_fidelityfx_loader_vk.dll not found or incomplete");
  }
  return module != nullptr;
}

void Jitter(uint32_t n, uint32_t render_width, uint32_t display_width, float& x, float& y) {
  x = y = 0.0f;
  if (!Available() || !context) return;
  int32_t phases = 8;
  ffxQueryDescUpscaleGetJitterPhaseCount count = {};
  count.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETJITTERPHASECOUNT;
  count.renderWidth = render_width;
  count.displayWidth = display_width;
  count.pOutPhaseCount = &phases;
  ffx.Query(&context, &count.header);
  ffxQueryDescUpscaleGetJitterOffset offset = {};
  offset.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETJITTEROFFSET;
  offset.index = int32_t(n % uint32_t(std::max(phases, 1)));
  offset.phaseCount = phases;
  offset.pOutX = &x;
  offset.pOutY = &y;
  ffx.Query(&context, &offset.header);
}

bool Dispatch(const gpu::vulkan::VulkanDevice* device, VkCommandBuffer cb, const Frame& f) {
  if (!Available() || !EnsureContext(device, f)) return false;
  ffxDispatchDescUpscale d = {};
  d.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
  d.commandList = cb;
  d.color = Image(f.color, f.color_format, f.render_width, f.render_height, false);
  d.depth = Image(f.depth, VK_FORMAT_R32_SFLOAT, f.render_width, f.render_height, false);
  d.motionVectors = Image(f.motion, VK_FORMAT_R16G16_SFLOAT, f.render_width, f.render_height, false);
  d.output = Image(f.output, f.output_format, f.display_width, f.display_height, true);
  d.jitterOffset = {f.jitter_x, f.jitter_y};
  d.motionVectorScale = {1.0f, 1.0f};  // already in render pixels
  d.renderSize = {f.render_width, f.render_height};
  d.upscaleSize = {f.display_width, f.display_height};
  d.enableSharpening = f.sharpness > 0.0f;
  d.sharpness = f.sharpness;
  d.frameTimeDelta = f.frame_ms;
  d.preExposure = 1.0f;
  d.reset = f.reset;
  d.cameraNear = f.near_plane;
  d.cameraFar = f.far_plane;
  d.cameraFovAngleVertical = f.fov_y;
  d.viewSpaceToMetersFactor = 1.0f;
  d.flags = FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB;
  ffxReturnCode_t r = ffx.Dispatch(&context, &d.header);
  if (r != FFX_API_RETURN_OK) {
    static int logs = 0;
    if (logs++ < 5) REXLOG_WARN("fsr3: dispatch failed ({})", uint32_t(r));
    return false;
  }
  return true;
}

void Shutdown() {
  if (context) ffx.DestroyContext(&context, nullptr);
  context = nullptr;
  if (module) FreeLibrary(module);
  module = nullptr;
  ffx = {};
  tried = false;
}
}  // namespace bffsr
}  // namespace graphics
}  // namespace rex
