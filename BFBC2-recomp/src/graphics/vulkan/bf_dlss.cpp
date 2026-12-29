// BC2 Vulkan, adapted from BF1943: NVIDIA DLSS super resolution (bf_dlss.h).
// This software contains source code provided by NVIDIA Corporation (the
// DLSS SDK's headers, thirdparty/dlss, under NVIDIA's own licence there).

#include "bf_dlss.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <windows.h>
#include <string>
#include <vector>

#include "rex/logging.h"
#include "gpu/xenos/host/vulkan/vulkan_device.h"
#include "gpu/xenos/host/vulkan/vulkan_instance.h"
#include "gpu/xenos/host/vulkan/vulkan_objects.h"

#if BC2_VK_NGX
#include "nvsdk_ngx_helpers_vk.h"
#include "nvsdk_ngx_vk.h"
#include "nvsdk_ngx_helpers_dlssg_vk.h"
#include "bc2_ngx_result.h"
#include <rex/cvar.h>

namespace rex {
namespace gpu {
namespace bfdlss {
namespace {

// Not a registered NVIDIA application: a project id of our own, engine custom.
constexpr char kProjectId[] = "af271eb4-7a92-48b8-a0da-34b57996002a";
constexpr char kEngineVersion[] = "1.0";
const wchar_t* kDataPath = L".";

bool tried = false, ok = false, initialized = false;
VkPhysicalDevice prepared = VK_NULL_HANDLE;
NVSDK_NGX_Parameter* params = nullptr;
NVSDK_NGX_Handle* feature = nullptr;
NVSDK_NGX_Handle* fg_feature = nullptr;
NVSDK_NGX_Parameter* fg_params = nullptr;
bool fg_present = false;
uint32_t feature_render_w = 0, feature_render_h = 0, feature_display_w = 0, feature_display_h = 0;

NVSDK_NGX_FeatureDiscoveryInfo Discovery() {
  NVSDK_NGX_FeatureDiscoveryInfo info = {};
  info.SDKVersion = NVSDK_NGX_Version_API;
  info.FeatureID = NVSDK_NGX_Feature_SuperSampling;
  info.Identifier.IdentifierType = NVSDK_NGX_Application_Identifier_Type_Project_Id;
  info.Identifier.v.ProjectDesc.ProjectId = kProjectId;
  info.Identifier.v.ProjectDesc.EngineType = NVSDK_NGX_ENGINE_TYPE_CUSTOM;
  info.Identifier.v.ProjectDesc.EngineVersion = kEngineVersion;
  info.ApplicationDataPath = kDataPath;
  return info;
}

std::vector<std::string> DeviceExtensions(VkInstance instance, VkPhysicalDevice physical_device,
                                          bool generation = false) {
  std::vector<std::string> names;
  NVSDK_NGX_FeatureDiscoveryInfo info = Discovery();
  if (generation) info.FeatureID = NVSDK_NGX_Feature_FrameGeneration;
  uint32_t count = 0;
  VkExtensionProperties* extensions = nullptr;
  NVSDK_NGX_Result r = NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements(instance, physical_device, &info,
                                                                              &count, &extensions);
  if (bc2::NgxFailed(r)) {
    REXLOG_INFO("dlss: no device extension requirements ({:08X})", uint32_t(r));
    return names;
  }
  for (uint32_t i = 0; i < count; ++i) names.emplace_back(extensions[i].extensionName);
  REXLOG_INFO("dlss: {} device extensions asked for", count);
  return names;
}

NVSDK_NGX_Resource_VK Resource(VkImage image, VkImageView view, VkFormat format, uint32_t width, uint32_t height,
                               bool write) {
  return NVSDK_NGX_Create_ImageView_Resource_VK(view, image, gpu::vulkan::objects::BuildSubresourceRange(), format,
                                                width, height, write);
}

bool EnsureFeature(VkCommandBuffer cb, const bffsr::Frame& f) {
  if (feature && feature_render_w == f.render_width && feature_render_h == f.render_height &&
      feature_display_w == f.display_width && feature_display_h == f.display_height) {
    return true;
  }
  if (feature) return false;  // Dimensions are fixed until shutdown.
  NVSDK_NGX_DLSS_Create_Params create = {};
  create.Feature.InWidth = f.render_width;
  create.Feature.InHeight = f.render_height;
  create.Feature.InTargetWidth = f.display_width;
  create.Feature.InTargetHeight = f.display_height;
  create.Feature.InPerfQualityValue =
      f.quality == 0 ? NVSDK_NGX_PerfQuality_Value_DLAA :
      f.quality == 3 ? NVSDK_NGX_PerfQuality_Value_MaxPerf :
      f.quality == 2 ? NVSDK_NGX_PerfQuality_Value_Balanced :
                       NVSDK_NGX_PerfQuality_Value_MaxQuality;
  // Depth: reversed (the game's); the colour: the tone-mapped frame (not HDR);
  // the motion vectors: render size, without the jitter.
  create.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_DepthInverted | NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;
  NVSDK_NGX_Result r = NGX_VULKAN_CREATE_DLSS_EXT(cb, 1, 1, &feature, params, &create);
  if (bc2::NgxFailed(r)) {
    REXLOG_WARN("dlss: no feature for {}x{} -> {}x{} ({:08X})", f.render_width, f.render_height, f.display_width,
           f.display_height, uint32_t(r));
    feature = nullptr;
    ok = false;  // not again
    return false;
  }
  feature_render_w = f.render_width, feature_render_h = f.render_height;
  feature_display_w = f.display_width, feature_display_h = f.display_height;
  REXLOG_INFO("dlss: feature {}x{} -> {}x{}", f.render_width, f.render_height, f.display_width, f.display_height);
  return true;
}

float Halton(uint32_t index, uint32_t base) {
  float f = 1.0f, r = 0.0f;
  for (; index; index /= base) {
    f /= float(base);
    r += f * float(index % base);
  }
  return r;
}

}  // namespace

std::vector<std::string> Prepare(VkInstance instance, VkPhysicalDevice physical_device) {
  wchar_t exe[32768];
  auto len = GetModuleFileNameW(nullptr, exe, 32768);
  std::error_code ec;
  if (!len || len >= 32768 || !std::filesystem::is_regular_file(
          std::filesystem::path(exe).parent_path() / L"nvngx_dlss.dll", ec)) {
    REXLOG_WARN("BC2 DLSS disabled, nvngx_dlss.dll missing beside the game");
    return {};
  }
  prepared = physical_device;
  auto extensions = DeviceExtensions(instance,physical_device);
  fg_present = std::filesystem::is_regular_file(std::filesystem::path(exe).parent_path()/L"nvngx_dlssg.dll",ec);
  if (fg_present) {
    auto extra = DeviceExtensions(instance,physical_device,true);
    extensions.insert(extensions.end(),extra.begin(),extra.end());
  }
  return extensions;
}

bool Available(const gpu::vulkan::VulkanDevice* device) {
  if (tried) return ok;
  tried = true;
  if (!prepared || device->GetPhysicalDevice() != prepared) return false;
  const gpu::vulkan::VulkanInstance* instance = device->GetVulkanInstance();
  NVSDK_NGX_FeatureDiscoveryInfo info = Discovery();
  NVSDK_NGX_Result r = NVSDK_NGX_VULKAN_Init_with_ProjectID(
      kProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, kEngineVersion, kDataPath, instance->GetInstance(),
      device->GetPhysicalDevice(), device->GetDevice(), instance->GetFunctions().vkGetInstanceProcAddr,
      instance->GetFunctions().vkGetDeviceProcAddr, info.FeatureInfo);
  if (bc2::NgxFailed(r)) {
    REXLOG_INFO("dlss: NGX did not start ({:08X})", uint32_t(r));
    return false;
  }
  initialized = true;
  if (bc2::NgxFailed(NVSDK_NGX_VULKAN_GetCapabilityParameters(&params)) || !params) {
    REXLOG_INFO("dlss: no capability parameters");
    return false;
  }
  int available = 0, needs_driver = 0;
  NVSDK_NGX_Parameter_GetI(params, NVSDK_NGX_Parameter_SuperSampling_Available, &available);
  NVSDK_NGX_Parameter_GetI(params, NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &needs_driver);
  REXLOG_INFO("dlss: {}{}", available ? "available" : "not available on this GPU",
         needs_driver ? " (needs a newer driver)" : "");
  ok = available != 0 && !needs_driver;
  return ok;
}

bool Evaluate(const gpu::vulkan::VulkanDevice* device, VkCommandBuffer cb, const bffsr::Frame& f) {
  if (!Available(device) || !ok || !EnsureFeature(cb, f)) return false;
  NVSDK_NGX_Resource_VK color = Resource(f.color, f.color_view, f.color_format, f.render_width, f.render_height, false);
  NVSDK_NGX_Resource_VK depth =
      Resource(f.depth, f.depth_view, VK_FORMAT_R32_SFLOAT, f.render_width, f.render_height, false);
  NVSDK_NGX_Resource_VK motion =
      Resource(f.motion, f.motion_view, VK_FORMAT_R16G16_SFLOAT, f.render_width, f.render_height, false);
  NVSDK_NGX_Resource_VK output =
      Resource(f.output, f.output_view, f.output_format, f.display_width, f.display_height, true);
  NVSDK_NGX_VK_DLSS_Eval_Params e = {};
  e.Feature.pInColor = &color;
  e.Feature.pInOutput = &output;
  e.pInDepth = &depth;
  e.pInMotionVectors = &motion;
  e.InJitterOffsetX = f.jitter_x;
  e.InJitterOffsetY = f.jitter_y;
  e.InRenderSubrectDimensions = {f.render_width, f.render_height};
  e.InReset = f.reset ? 1 : 0;
  e.InMVScaleX = e.InMVScaleY = 1.0f;  // already in render pixels
  e.InPreExposure = 1.0f;
  e.InExposureScale = 1.0f;
  e.InFrameTimeDeltaInMsec = f.frame_ms;
  NVSDK_NGX_Result r = NGX_VULKAN_EVALUATE_DLSS_EXT(cb, feature, params, &e);
  if (bc2::NgxFailed(r)) {
    static int logs = 0;
    if (logs++ < 5) REXLOG_WARN("dlss: evaluate failed ({:08X})", uint32_t(r));
    return false;
  }
  return true;
}

void Jitter(uint32_t n, uint32_t render_width, uint32_t display_width, float& x, float& y) {
  float scale = render_width ? float(display_width) / float(render_width) : 1.0f;
  uint32_t phases = std::max(8u, uint32_t(std::ceil(8.0f * scale * scale)));
  uint32_t i = n % phases + 1;
  x = Halton(i, 2) - 0.5f;
  y = Halton(i, 3) - 0.5f;
}

bool CanGenerate(const gpu::vulkan::VulkanDevice* device) {
  if (!fg_present || !Available(device)) return false;
  if (bc2::NgxFailed(NVSDK_NGX_VULKAN_GetCapabilityParameters(&fg_params)) || !fg_params)
    return false;
  int supported = 0, update = 0;
  NVSDK_NGX_Parameter_GetI(fg_params,NVSDK_NGX_Parameter_FrameGeneration_Available,&supported);
  NVSDK_NGX_Parameter_GetI(fg_params,NVSDK_NGX_Parameter_FrameGeneration_NeedsUpdatedDriver,&update);
  return supported && !update;
}

bool Generate(VkCommandBuffer cb, const bffsr::Frame& f, VkFormat format,
              VkImage color, VkImageView color_view, VkImage result, VkImageView result_view) {
  if (!fg_feature) {
    NVSDK_NGX_DLSSG_Create_Params create{};
    create.Width = f.display_width;
    create.Height = f.display_height;
    create.NativeBackbufferFormat = uint32_t(format);
    create.RenderWidth = f.render_width;
    create.RenderHeight = f.render_height;
    auto status = NGX_VK_CREATE_DLSSG(cb,1,1,&fg_feature,fg_params,&create);
    if (bc2::NgxFailed(status) || !fg_feature) {
      REXLOG_WARN("BC2 DLSS-G feature creation failed ({:08X}), using real frames",uint32_t(status));
      return false;
    }
  }
  auto back = Resource(color,color_view,format,f.display_width,f.display_height,false);
  auto out = Resource(result,result_view,format,f.display_width,f.display_height,true);
  auto z = Resource(f.depth,f.depth_view,VK_FORMAT_R32_SFLOAT,f.render_width,f.render_height,false);
  auto mv = Resource(f.motion,f.motion_view,VK_FORMAT_R16G16_SFLOAT,f.render_width,f.render_height,false);
  NVSDK_NGX_VK_DLSSG_Eval_Params eval{};
  eval.pBackbuffer = &back;
  eval.pOutputInterpFrame = &out;
  eval.pDepth = &z;
  eval.pMVecs = &mv;

  NVSDK_NGX_DLSSG_Opt_Eval_Params opt{};
  opt.cameraNear = f.near_plane;
  opt.cameraFar = f.far_plane;
  opt.cameraFOV = f.fov_y;
  opt.cameraAspectRatio = float(f.display_width)/f.display_height;
  opt.cameraRight[0] = opt.cameraUp[1] = 1;
  opt.cameraFwd[2] = -1;
  opt.depthInverted = true;
  opt.cameraMotionIncluded = true;
  opt.reset = f.reset;
  opt.jitterOffset[0] = f.jitter_x;
  opt.jitterOffset[1] = f.jitter_y;
  opt.mvecScale[0] = 1.f/f.render_width;
  opt.mvecScale[1] = 1.f/f.render_height;
  opt.motionVectorsInvalidValue = -65504.f;
  opt.depthSubrectSize = opt.mvecsSubrectSize = {f.render_width,f.render_height};
  opt.outputInterpSubrectSize = opt.backbufferSubrectSize = {f.display_width,f.display_height};
  // Infinite reversed-Z projection in row-vector form. As in the scene
  // shader, only the view rotation is reconstructed from guest constants.
  float y = 1.f/std::tan(.5f*f.fov_y), x = y/opt.cameraAspectRatio;
  opt.cameraViewToClip[0][0]=x; opt.cameraViewToClip[1][1]=y;
  opt.cameraViewToClip[2][3]=-1; opt.cameraViewToClip[3][2]=f.near_plane;
  opt.clipToCameraView[0][0]=1.f/x; opt.clipToCameraView[1][1]=1.f/y;
  opt.clipToCameraView[2][3]=1.f/f.near_plane; opt.clipToCameraView[3][2]=-1;
  for (int i=0;i<4;++i) {
    opt.clipToLensClip[i][i] = 1;
    for (int j=0;j<4;++j) {
      for (int a=0;a<4;++a) for (int b=0;b<4;++b) {
        float weight = opt.clipToCameraView[i][a]*opt.cameraViewToClip[b][j];
        opt.clipToPrevClip[i][j] += weight * f.rotation[b][a];
        opt.prevClipToClip[i][j] += weight * f.rotation[a][b];
      }
    }
  }
  auto status = NGX_VK_EVALUATE_DLSSG(cb,fg_feature,fg_params,&eval,&opt);
  if (bc2::NgxFailed(status)) {
    REXLOG_WARN("BC2 DLSS-G dispatch failed ({:08X}), using real frames",uint32_t(status));
    return false;
  }
  return true;
}

void Shutdown(const gpu::vulkan::VulkanDevice* device) {
  if (fg_feature) NVSDK_NGX_VULKAN_ReleaseFeature(fg_feature);
  if (fg_params && fg_params != params) NVSDK_NGX_VULKAN_DestroyParameters(fg_params);
  fg_params = nullptr;
  fg_feature = nullptr;
  if (feature) NVSDK_NGX_VULKAN_ReleaseFeature(feature);
  feature = nullptr;
  if (params) NVSDK_NGX_VULKAN_DestroyParameters(params);
  params = nullptr;
  if (initialized && device) NVSDK_NGX_VULKAN_Shutdown1(device->GetDevice());
  tried = ok = initialized = false;
  // Keep device discovery for live effect changes on the same VkDevice.
}

}  // namespace bfdlss
}  // namespace graphics
}  // namespace rex

#else
namespace rex::gpu::bfdlss {
std::vector<std::string> Prepare(VkInstance, VkPhysicalDevice) { return {}; }
bool Available(const gpu::vulkan::VulkanDevice*) { return false; }
bool Evaluate(const gpu::vulkan::VulkanDevice*, VkCommandBuffer, const bffsr::Frame&) { return false; }
void Jitter(uint32_t, uint32_t, uint32_t, float& x, float& y) { x = y = 0; }
bool CanGenerate(const gpu::vulkan::VulkanDevice*) { return false; }
bool Generate(VkCommandBuffer, const bffsr::Frame&, VkFormat, VkImage, VkImageView, VkImage, VkImageView) { return false; }
void Shutdown(const gpu::vulkan::VulkanDevice*) {}
}
#endif
