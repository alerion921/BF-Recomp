// BC2 scene capture. All recordings and vendor contexts are owned by the
// graphics command processor. No compile or dispatch happens on the UI thread.
#include "scene_fx.h"
#include "bf_dlss.h"
#include "bf_fsr3.h"
#include <gpu/xenos/vulkan/command_processor.h>
#include <gpu/xenos/vulkan/render_target_cache.h>
#include <gpu/xenos/host/vulkan/vulkan_instance.h>
#include <gpu/xenos/host/vulkan/vulkan_objects.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <unordered_set>
#include <optional>

namespace rex::gpu::vulkan::scene_fx {
namespace {
#include "xenia/gpu/shaders/bytecode/vulkan_spirv/bc2_depth_cs.h"
#include "xenia/gpu/shaders/bytecode/vulkan_spirv/bc2_depth_ms_cs.h"
#include "xenia/gpu/shaders/bytecode/vulkan_spirv/bc2_scene_cs.h"
#include "xenia/gpu/shaders/bytecode/vulkan_spirv/bc2_composite_cs.h"

namespace util = rex::gpu::vulkan::objects;
using Device = gpu::vulkan::VulkanDevice;
using Attachment = VulkanRenderTargetCache::SceneAttachment;
using Clock = std::chrono::steady_clock;
constexpr VkImageLayout general = VK_IMAGE_LAYOUT_GENERAL;
constexpr VkImageLayout sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr VkPipelineStageFlags all = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
constexpr VkAccessFlags rw = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
constexpr uint32_t kCandidates = 8, kSets = 2 + kCandidates;
constexpr VkFormat colorFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
struct Image {
  VkImage image{};
  VkDeviceMemory memory{};
  VkImageView view{};
  bool Create(const Device* d, VkFormat format, uint32_t w, uint32_t h) {
    VkImageCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = {w,h,1};
    info.arrayLayers = info.mipLevels = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
                 VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!util::CreateDedicatedAllocationImage(d, info, util::MemoryPurpose::kDeviceLocal, image, memory))
      return false;
    VkImageViewCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vi.image = image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = format;
    vi.subresourceRange = util::BuildSubresourceRange();
    return d->GetFunctions().vkCreateImageView(d->GetDevice(), &vi, nullptr, &view) == VK_SUCCESS;
  }
  void Release(const Device* d) {
    auto& f = d->GetFunctions();
    if (view) f.vkDestroyImageView(d->GetDevice(), view, nullptr);
    if (image) f.vkDestroyImage(d->GetDevice(), image, nullptr);
    if (memory) f.vkFreeMemory(d->GetDevice(), memory, nullptr);
  }
};
struct Params {
  uint32_t sw, sh, w, h;
  float rows[3][4] = {{1,0,0,0},{0,1,0,0},{0,0,1,0}};
  float sharp = 0;
  uint32_t fallback = 0;
};
static_assert(sizeof(Params) == 72);
struct Camera {
  float data[20]{};
  bool valid = false;
  void Read(const uint32_t* c) {
    float a[20];
    std::memcpy(a,c,sizeof(a));
    for (float value : a) if (!std::isfinite(value)) return;
    for (int i=0; i<3; ++i) {
      for (int j=0; j<=i; ++j) {
        float dot = 0;
        for (int k=0; k<3; ++k) dot += a[i*4+k]*a[j*4+k];
        if (std::abs(dot - float(i == j)) > .015f) return;
      }
      float error = a[i*4+3];
      for (int k=0; k<3; ++k) error += a[i*4+k]*a[16+k];
      if (std::abs(error) > .1f) return;
    }
    std::memcpy(data,a,sizeof(data));
    valid = true;
  }
};
struct State {
  const Device* d{};
  bool on{}, dlss{}, native{}, initialized{}, failed{}, fg{}, recorded{}, dispatched{};
  bool amd{}, publish{}, current{}, zoomed{};
  bool fgReported{}, depth{}, past{}, previous{}, cut{}, reported{}, missed{};
  int quality{};
  float sharp{}, jx{}, jy{}, interval{};
  uint32_t sw{},sh{},w{},h{},dw{},dh{}, draws{}, candidates{}, phase{};
  uint32_t largestW{}, largestH{}, depthDraws{};
  uint64_t frame = UINT64_MAX, lastHash{}, hash{};
  Camera camera{}, prior{};
  Clock::time_point last{};
  std::unordered_set<uint64_t> logged;
  VkDescriptorSetLayout layout{};
  VkPipelineLayout pipelineLayout{};
  VkDescriptorPool pool{};
  VkDescriptorSet sets[3*kSets]{};
  VkPipeline pipelines[4]{};
  VkSampler linear{}, nearest{};
  Image scene, z, mv, temporal, result;
  bffsr::Frame inputs{};
  void Begin(uint64_t id) {
    if (frame == id) return;
    if (frame + 1 != id || !recorded) { previous = false; jx = jy = 0; }
    frame = id;
    depth = past = recorded = dispatched = cut = false;
    draws = candidates = hash = 0;
    largestW = largestH = depthDraws = 0;
    camera = {};
  }
  void Fail(const char* reason) {
    if (!failed) REXLOG_WARN("BC2 Vulkan temporal effects disabled: {}", reason);
    failed = true;
    gpu::vulkan::bffg::requested = false;
    gpu::vulkan::VulkanPresenter::request_interpolation.store(false);
    on = false;
    jx = jy = 0;
  }
} s;
bool CreateResources() {
  const auto dev = s.d->GetDevice();
  const auto& f = s.d->GetFunctions();
  if (!s.scene.Create(s.d,colorFormat,s.w,s.h) ||
      !s.z.Create(s.d,VK_FORMAT_R32_SFLOAT,s.w,s.h) ||
      !s.mv.Create(s.d,VK_FORMAT_R16G16_SFLOAT,s.w,s.h) ||
      !s.temporal.Create(s.d,colorFormat,s.dw,s.dh) ||
      !s.result.Create(s.d,colorFormat,s.dw,s.dh)) return false;
  VkSamplerCreateInfo si{};
  si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
  si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  if (f.vkCreateSampler(dev,&si,nullptr,&s.nearest) != VK_SUCCESS) return false;
  si.magFilter = si.minFilter = VK_FILTER_LINEAR;
  if (f.vkCreateSampler(dev,&si,nullptr,&s.linear) != VK_SUCCESS) return false;
  VkDescriptorSetLayoutBinding bindings[5]{};
  for (uint32_t i = 0; i<5; ++i) {
    bindings[i] = {i, (i == 1 || i == 2) ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE :
                   VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
  }
  VkDescriptorSetLayoutCreateInfo li{};
  li.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  li.bindingCount = 5;
  li.pBindings = bindings;
  if (f.vkCreateDescriptorSetLayout(dev,&li,nullptr,&s.layout) != VK_SUCCESS) return false;
  VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(Params)};
  VkPipelineLayoutCreateInfo pi{};
  pi.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  pi.setLayoutCount = pi.pushConstantRangeCount = 1;
  pi.pSetLayouts = &s.layout;
  pi.pPushConstantRanges = &push;
  if (f.vkCreatePipelineLayout(dev,&pi,nullptr,&s.pipelineLayout) != VK_SUCCESS) return false;
  auto make = [](const auto& code) {
    return util::CreateComputePipeline(s.d,s.pipelineLayout,code,sizeof(code));
  };
  s.pipelines[0] = make(bc2_depth_cs);
  s.pipelines[1] = make(bc2_depth_ms_cs);
  s.pipelines[2] = make(bc2_scene_cs);
  s.pipelines[3] = make(bc2_composite_cs);
  for (auto pipeline : s.pipelines) if (!pipeline) return false;
  // One independent descriptor set per capture, across three in-flight
  // frames. Images are shared in queue order with explicit barriers.
  constexpr uint32_t count = 3*kSets;
  VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,2*count},
                                  {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,3*count}};
  VkDescriptorPoolCreateInfo pool{};
  pool.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  pool.maxSets = count;
  pool.poolSizeCount = 2;
  pool.pPoolSizes = sizes;
  if (f.vkCreateDescriptorPool(dev,&pool,nullptr,&s.pool) != VK_SUCCESS) return false;
  std::array<VkDescriptorSetLayout,count> layouts;
  layouts.fill(s.layout);
  VkDescriptorSetAllocateInfo alloc{};
  alloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  alloc.descriptorPool = s.pool;
  alloc.descriptorSetCount = count;
  alloc.pSetLayouts = layouts.data();
  return f.vkAllocateDescriptorSets(dev,&alloc,s.sets) == VK_SUCCESS;
}

void Barrier(VkCommandBuffer cb, VkImage image, VkImageLayout oldLayout, VkImageLayout next,
             VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT) {
  VkImageMemoryBarrier b{};
  b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.srcAccessMask = oldLayout == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : rw;
  b.dstAccessMask = rw;
  b.oldLayout = oldLayout;
  b.newLayout = next;
  b.image = image;
  b.subresourceRange = util::BuildSubresourceRange(aspect);
  s.d->GetFunctions().vkCmdPipelineBarrier(cb,all,all,0,0,nullptr,0,nullptr,1,&b);
}
struct Pass {
  uint32_t pipeline;
  VkDescriptorSet set;
  Params params;
  Attachment target{};
};
Pass Bind(uint32_t pipeline, uint32_t slot, VkImageView input, VkImageView output, Params params) {
  VkDescriptorSet set = s.sets[(s.frame%3)*kSets+slot];
  VkDescriptorImageInfo images[5] = {{pipeline<2?s.nearest:s.linear,input,sampled},
    {VK_NULL_HANDLE,output,general},{VK_NULL_HANDLE,s.mv.view,general},
    {s.linear,s.scene.view,general},{s.linear,s.temporal.view,general}};
  VkWriteDescriptorSet writes[5]{};
  uint32_t count = pipeline == 3 ? 5 : pipeline == 2 ? 2 : 3;
  for (uint32_t i=0; i<count; ++i) {
    auto& w = writes[i];
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = set;
    w.dstBinding = i;
    w.descriptorCount = 1;
    w.descriptorType = i == 1 || i == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE :
                                         VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = images+i;
  }
  s.d->GetFunctions().vkUpdateDescriptorSets(s.d->GetDevice(),count,writes,0,nullptr);
  return {pipeline,set,params};
}
void Run(VkCommandBuffer cb, const Pass& p) {
  const auto& f = s.d->GetFunctions();
  f.vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_COMPUTE,s.pipelines[p.pipeline]);
  f.vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_COMPUTE,s.pipelineLayout,0,1,&p.set,0,nullptr);
  f.vkCmdPushConstants(cb,s.pipelineLayout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(Params),&p.params);
  f.vkCmdDispatch(cb,(p.params.w+7)/8,(p.params.h+7)/8,1);
}
void Capture(VkCommandBuffer cb, const void* payload) {
  Pass p;
  std::memcpy(&p,payload,sizeof(p));
  const bool depth = p.pipeline < 2;
  VkImageAspectFlags mask = depth ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT :
                                    VK_IMAGE_ASPECT_COLOR_BIT;
  Barrier(cb,p.target.image,p.target.layout,sampled,mask);
  auto image = depth ? s.z.image : s.scene.image;
  Barrier(cb,image,VK_IMAGE_LAYOUT_UNDEFINED,general);
  if (depth) Barrier(cb,s.mv.image,VK_IMAGE_LAYOUT_UNDEFINED,general);
  Run(cb,p);
  Barrier(cb,p.target.image,sampled,p.target.layout,mask);
  Barrier(cb,image,general,general);
  if (depth) Barrier(cb,s.mv.image,general,general);
}
void Enqueue(VulkanCommandProcessor& cp, void (*fn)(VkCommandBuffer,const void*), const Pass& p) {
  cp.SubmitBarriers(true);
  cp.GetDeferredCommandBuffer().CmdExternalCompute(fn,p);
  cp.InvalidateExternalCompute();
}
void Upscale(VkCommandBuffer cb, const void* payload) {
  Pass p;
  std::memcpy(&p,payload,sizeof(p));
  Barrier(cb,s.temporal.image,VK_IMAGE_LAYOUT_UNDEFINED,general);
  Barrier(cb,s.result.image,VK_IMAGE_LAYOUT_UNDEFINED,general);
  auto& f = s.inputs;
  s.dispatched = s.dlss ? bfdlss::Evaluate(s.d,cb,f) : bffsr::Dispatch(s.d,cb,f);
  Barrier(cb,s.temporal.image,general,general);
  if (!s.dispatched) {
    // The presenter has already sized its image. Copy the original frame
    // for this submission and bypass the entire effect on subsequent frames.
    p.params.fallback = 1;
    s.Fail("upscale dispatch failed");
  } else if (!s.reported) {
    REXLOG_INFO("BC2 Vulkan {} active: {}x{} -> {}x{}, pre-HUD PS {:016X}",
                s.dlss ? (s.native ? "DLAA" : "DLSS") : (s.native ? "FSR 3 Native AA" : "FSR 3"),
                s.w,s.h,s.dw,s.dh,s.hash);
    s.reported = true;
  }
  Run(cb,p);
  Barrier(cb,s.result.image,general,sampled);
  if (s.dispatched) {
    ++s.phase;
    if (s.dlss) bfdlss::Jitter(s.phase,s.w,s.dw,s.jx,s.jy);
    else bffsr::Jitter(s.phase,s.w,s.dw,s.jx,s.jy);
  }
}
bool Fits(const Attachment& a) { return a.width >= s.sw && a.height >= s.sh; }
} // namespace

namespace {
struct Options {
  std::string mode = rex::cvar::Query<std::string>("bfbc2_vk_upscaler");
  int quality = rex::cvar::Query<int32_t>("bfbc2_vk_quality");
  bool amd = rex::cvar::Query<bool>("bfbc2_vk_fsr3fg");
  bool nvidia = !amd && rex::cvar::Query<bool>("bfbc2_vk_dlssg");
  bool operator==(const Options&) const = default;
};
std::optional<Options> settings;
} // namespace

bool PendingChange() {
  // Only read settings on the command processor, after closing the frame.
  s.sharp = float(rex::cvar::Query<double>("bfbc2_vk_sharpness"));
  return !settings || *settings != Options{};
}
void Start(const Device* device) {
  const auto& config = settings.emplace();
  const auto& mode = config.mode;
  gpu::vulkan::bffg::requested = false;
  bc2::pair_submitted = false;
  ++bc2::video_generation;
  if (mode.empty() || mode == "off") return;
  s.d = device;
  s.dlss = mode == "dlss" || mode == "dlaa";
  s.native = mode == "dlaa" || mode == "fsr3_native";
  s.quality = s.native ? 0 : std::clamp(config.quality,1,3);
  s.sharp = float(rex::cvar::Query<double>("bfbc2_vk_sharpness"));
  VkPhysicalDeviceFeatures features{};
  const auto& fn = device->GetVulkanInstance()->GetFunctions();
  fn.vkGetPhysicalDeviceFeatures(device->GetPhysicalDevice(), &features);
  if (!features.shaderStorageImageExtendedFormats) return s.Fail("no RG16F storage support");
  for (auto format : {colorFormat,VK_FORMAT_R32_SFLOAT,VK_FORMAT_R16G16_SFLOAT}) {
    VkFormatProperties props{};
    fn.vkGetPhysicalDeviceFormatProperties(device->GetPhysicalDevice(),format,&props);
    VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    if (format == colorFormat) needed |= VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    if ((props.optimalTilingFeatures & needed) != needed) return s.Fail("required image format unsupported");
  }
  if (s.dlss ? !bfdlss::Available(device) : !bffsr::Available())
    return s.Fail("requested upscaler unavailable on this device or runtime missing");
  s.on = true;
  s.amd = config.amd && gpu::vulkan::bffg::capable;
  gpu::vulkan::bffg::requested = s.amd;
  if (config.nvidia) {
    s.fg = bfdlss::CanGenerate(device);
    if (!s.fg) REXLOG_WARN("BC2 DLSS-G unavailable, check nvngx_dlssg.dll, adapter and driver");
  }
  REXLOG_INFO("BC2 Vulkan {} ready, waiting for scene depth and a pre-HUD pass",mode);
}

void EndDepth(VulkanCommandProcessor& cp, VulkanRenderTargetCache& cache) {
  if (!s.on || !s.initialized || !cp.IsSubmissionOpen() || bc2::Frontend()) return;
  s.Begin(cp.GetCurrentFrame());
  if (s.depth || s.draws < 12) return;
  Attachment target;
  if (!cache.GetSceneAttachment(true,target) || !Fits(target)) return;
  Params p{s.sw,s.sh,s.w,s.h};
  s.cut = s.camera.valid != s.prior.valid;
  if (s.camera.valid && s.prior.valid) {
    float distance = 0;
    for (int i=0;i<3;++i) {
      float diff = s.camera.data[16+i]-s.prior.data[16+i];
      distance += diff*diff;
      for (int j=0;j<3;++j) {
        float dot = 0;
        for (int k=0;k<3;++k) dot += s.prior.data[i*4+k]*s.camera.data[j*4+k];
        p.rows[i][j] = dot;
      }
    }
    s.cut = distance > 16.f || p.rows[2][2] < .85f;
    if (s.cut) p = Params{s.sw,s.sh,s.w,s.h};
  }
  std::memcpy(s.inputs.rotation,p.rows,sizeof(p.rows));
  Pass pass = Bind(target.multisampled ? 1 : 0,0,target.view,s.z.view,p);
  pass.target = target;
  Enqueue(cp,Capture,pass);
  s.depth = true;
}

void Observe(VulkanCommandProcessor& cp, VulkanRenderTargetCache& cache,
             uint32_t width, uint32_t height, bool depth, bool opaqueScreen,
             uint64_t shader, const uint32_t* view) {
  if (!s.on || !s.initialized || bc2::Frontend()) return;
  s.Begin(cp.GetCurrentFrame());
  if (depth && !s.reported && !s.missed) {
    ++s.depthDraws;
    if (uint64_t(width)*height > uint64_t(s.largestW)*s.largestH) {
      s.largestW = width;
      s.largestH = height;
    }
  }
  if (width != s.sw || height != s.sh) return;
  if (depth && !s.depth) {
    ++s.draws;
    if (!s.camera.valid) s.camera.Read(view);
    return;
  }
  // BC2 has multiple post chains. Prefer the last full-viewport, opaque
  // LDR pass before alpha-blended HUD work. No per-map hash allowlist.
  if (!opaqueScreen || !s.depth || !shader || s.candidates >= kCandidates) return;
  Attachment target;
  if (!cache.GetSceneAttachment(false,target) || target.multisampled || !Fits(target)) return;
  if (s.logged.size() < 64 && s.logged.insert(shader).second)
    REXLOG_INFO("BC2 Vulkan tonemap candidate PS {:016X}, {}x{}, pass {}",shader,width,height,s.candidates+1);
  Pass pass = Bind(2,1+s.candidates++,target.view,s.scene.view,{width,height,s.w,s.h});
  pass.target = target;
  Enqueue(cp,Capture,pass);
  s.hash = shader;
  s.past = true;
}

void Jitter(VkViewport& viewport) {
  // Do not perturb HUD projections or the compressed first-person depth pass.
  if (!s.on || !s.initialized || s.past || !s.previous || bc2::Frontend() ||
      std::abs(viewport.maxDepth - viewport.minDepth) < .25f ||
      s.zoomed != bc2::Zoomed() ||
      viewport.width != float(s.sw) || viewport.height != float(s.sh)) return;
  viewport.x += s.jx * float(s.sw)/s.w;
  viewport.y += s.jy * float(s.sh)/s.h;
}

VkImageView Record(VulkanCommandProcessor& cp, VkImageView final_view, uint32_t& width,
                   uint32_t& height, uint32_t display_width, uint32_t display_height,
                   uint32_t scale_x, uint32_t scale_y) {
  if (!s.on) return VK_NULL_HANDLE;
  s.Begin(cp.GetCurrentFrame());
  if (bc2::Frontend()) {
    s.previous = false;
    s.jx = s.jy = 0;
    return VK_NULL_HANDLE;
  }
  if (!s.initialized) {
    if (!width || !height || display_width < 640 || display_height < 360) return VK_NULL_HANDLE;
    s.dw = display_width;
    s.dh = display_height;
    // BC2's native scene is 720p. An unscaled final resolve may still
    // contain an internally scaled scene, so use the actual draw scale.
    s.sw = 1280 * scale_x;
    s.sh = 720 * scale_y;
    float ratio[] = {1.f,2.f/3.f,1.f/1.7f,.5f};
    if (s.native && (s.sw < s.dw || s.sh < s.dh)) {
      s.Fail("native AA needs a higher render scale for this output");
      return VK_NULL_HANDLE;
    }
    s.w = std::min(s.sw,uint32_t(std::round(s.dw*ratio[s.quality])));
    s.h = std::min(s.sh,uint32_t(std::round(s.dh*ratio[s.quality])));
    if (!CreateResources()) { s.Fail("could not allocate scene resources"); return VK_NULL_HANDLE; }
    s.initialized = true;
    return VK_NULL_HANDLE;
  }
  if (display_width != s.dw || display_height != s.dh) {
    // Present the native frame and retire old-size resources after submission.
    settings.reset();
    s.previous = false;
    s.jx = s.jy = 0;
    return VK_NULL_HANDLE;
  }
  if (!s.depth || !s.past || !s.candidates) {
    if (!s.missed && s.depthDraws >= 12) {
      REXLOG_INFO("BC2 Vulkan native output, expected {}x{}, largest depth viewport {}x{}, "
                  "matching draws={}, depth captured={}, pre-HUD candidates={}",
                  s.sw,s.sh,s.largestW,s.largestH,s.draws,s.depth,s.candidates);
      s.missed = true;
    }
    s.previous = false;
    s.jx = s.jy = 0;
    return VK_NULL_HANDLE;
  }
  auto now = Clock::now();
  auto& f = s.inputs;
  f.color = s.scene.image; f.color_view = s.scene.view;
  f.depth = s.z.image; f.depth_view = s.z.view;
  f.motion = s.mv.image; f.motion_view = s.mv.view;
  f.output = s.temporal.image; f.output_view = s.temporal.view;
  f.color_format = f.output_format = colorFormat;
  f.render_width = s.w; f.render_height = s.h;
  f.display_width = s.dw; f.display_height = s.dh;
  f.quality = s.quality; f.sharpness = s.sharp;
  f.jitter_x = s.jx; f.jitter_y = s.jy;
  f.frame_ms = s.previous ? std::chrono::duration<float,std::milli>(now-s.last).count() : 16.67f;
  const bool zoomed = bc2::Zoomed();
  f.reset = !s.previous || s.cut || s.hash != s.lastHash || f.frame_ms > 100.f ||
            s.zoomed != zoomed;
  s.zoomed = zoomed;
  s.last = now;
  s.lastHash = s.hash;
  s.prior = s.camera;
  s.previous = s.recorded = true;
  gpu::vulkan::VulkanPresenter::request_interpolation.store(s.fg);
  s.past = false;
  Params p{width,height,s.dw,s.dh};
  p.sharp = s.dlss ? s.sharp : 0.f;
  Enqueue(cp,Upscale,Bind(3,kSets-1,final_view,s.result.view,p));
  width = s.dw;
  height = s.dh;
  return s.result.view;
}

using Presenter = gpu::vulkan::VulkanPresenter;
using Output = Presenter::VulkanGuestOutputRefreshContext;
struct Pair { VkImage real, generated; VkImageView realView, generatedView; };
void Interpolate(VkCommandBuffer cb, const void* data) {
  Pair out;
  std::memcpy(&out,data,sizeof(out));
  if (!s.dispatched || !s.fg) return;
  Barrier(cb,out.real,sampled,general);
  Barrier(cb,out.generated,VK_IMAGE_LAYOUT_UNDEFINED,general);
  Barrier(cb,s.z.image,general,general);
  Barrier(cb,s.mv.image,general,general);
  bool ok = bfdlss::Generate(cb,s.inputs,Presenter::kGuestOutputFormat,
                            out.real,out.realView,out.generated,out.generatedView);
  Barrier(cb,out.real,general,sampled);
  Barrier(cb,out.generated,general,sampled);
  if (!ok) {
    s.fg = false;
    Presenter::request_interpolation.store(false);
    return;
  }
  if (!s.inputs.reset) {
    s.interval = std::clamp(s.inputs.frame_ms*.5f, .5f, 8.f);
    if (!s.fgReported) {
      s.fgReported = true;
      REXLOG_INFO("BC2 DLSS-G 2x: first interpolated frame recorded");
    }
  }
}
namespace bffg = gpu::vulkan::bffg;
// Keep snapshots attached to the corresponding presenter mailbox image.
// The host may repaint, skip or delay a frame independently of IssueSwap.
struct FrameImages {
  const Device* device;
  Image depth, motion, hudless;
  explicit FrameImages(const Device* d) : device(d) {}
  ~FrameImages() {
    depth.Release(device);
    motion.Release(device);
    hudless.Release(device);
  }
};
struct Copies { VkImage depth, motion, hudless; };
void CopyFrame(VkCommandBuffer cb, const void* data) {
  if (!s.dispatched) return;
  Copies images;
  std::memcpy(&images, data, sizeof(images));
  auto copy = [cb](VkImage from, VkImage to, uint32_t w, uint32_t h) {
    VkImageCopy region{};
    region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
    region.extent = {w,h,1};
    Barrier(cb,from,general,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    Barrier(cb,to,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    s.d->GetFunctions().vkCmdCopyImage(cb,from,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                  to,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&region);
    Barrier(cb,to,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,general);
    Barrier(cb,from,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,general);
  };
  copy(s.z.image, images.depth, s.w, s.h);
  copy(s.mv.image, images.motion, s.w, s.h);
  copy(s.temporal.image, images.hudless, s.dw, s.dh);
  s.publish = true;
}
void Finish(Output& out) {
  bc2::pair_submitted = s.current && s.dispatched && (s.interval > 0 || s.publish);
  if (!s.current || !s.dispatched) return;
  using Mode = bc2::Upscaler;
  out.upscaler = s.dlss ? (s.native ? Mode::DLAA : Mode::DLSS)
                         : (s.native ? Mode::NativeAA : Mode::FSR3);
  out.interpolated_interval_ms = s.interval;
  if (!s.publish || !out.fsr_frame) return;
  const auto& f = s.inputs;
  auto frame = *out.fsr_frame;
  frame.seq = s.frame + 1;
  frame.render_width = f.render_width;
  frame.render_height = f.render_height;
  frame.display_width = f.display_width;
  frame.display_height = f.display_height;
  frame.jitter_x = f.jitter_x; frame.jitter_y = f.jitter_y;
  frame.frame_ms = f.frame_ms;
  frame.near_plane = f.near_plane; frame.far_plane = f.far_plane;
  frame.fov_y = f.fov_y;
  frame.reset = f.reset;
  bffg::Publish(*out.fsr_frame, frame);
}
void Generate(VulkanCommandProcessor& cp, Output& out) {
  s.interval = 0;
  s.publish = false;
  s.current = s.on && s.recorded && s.frame == cp.GetCurrentFrame();
  if (!s.current) return;
  if (s.amd && bffg::active && out.fsr_frame) {
    auto& frame = *out.fsr_frame;
    if (!frame.storage) {
      auto images = std::make_shared<FrameImages>(s.d);
      if (!images->depth.Create(s.d,VK_FORMAT_R32_SFLOAT,s.w,s.h) ||
          !images->motion.Create(s.d,VK_FORMAT_R16G16_SFLOAT,s.w,s.h) ||
          !images->hudless.Create(s.d,colorFormat,s.dw,s.dh)) {
        REXLOG_WARN("BC2 FSR 3 FG snapshot allocation failed, keeping real frames");
        s.amd = false;
        return;
      }
      frame.storage = images;
      frame.depth = images->depth.image;
      frame.motion = images->motion.image;
      frame.hudless = images->hudless.image;
    }
    cp.SubmitBarriers(true);
    Copies images{frame.depth, frame.motion, frame.hudless};
    cp.GetDeferredCommandBuffer().CmdExternalCompute(CopyFrame, images);
    return;
  }
  if (!s.fg) return;
  if (!out.interpolated || !out.interpolated_view) {
    REXLOG_WARN("BC2 DLSS-G output allocation unavailable, keeping real frames");
    s.fg = false;
    Presenter::request_interpolation.store(false);
    return;
  }
  cp.SubmitBarriers(true);
  Pair pair{out.GetImage(),out.interpolated,out.GetImageView(),out.interpolated_view};
  cp.GetDeferredCommandBuffer().CmdExternalCompute(Interpolate,pair);
  cp.InvalidateExternalCompute();
}

void Shutdown() {
  Presenter::request_interpolation.store(false);
  if (!s.d) return;
  bfdlss::Shutdown(s.d);
  bffsr::Shutdown();
  auto dev = s.d->GetDevice();
  auto& f = s.d->GetFunctions();
  if (s.pool) f.vkDestroyDescriptorPool(dev,s.pool,nullptr);
  for (auto p : s.pipelines) if (p) f.vkDestroyPipeline(dev,p,nullptr);
  if (s.pipelineLayout) f.vkDestroyPipelineLayout(dev,s.pipelineLayout,nullptr);
  if (s.layout) f.vkDestroyDescriptorSetLayout(dev,s.layout,nullptr);
  if (s.linear) f.vkDestroySampler(dev,s.linear,nullptr);
  if (s.nearest) f.vkDestroySampler(dev,s.nearest,nullptr);
  for (auto* i : {&s.scene,&s.z,&s.mv,&s.temporal,&s.result}) i->Release(s.d);
  s = State{};
}
}  // namespace rex::gpu::vulkan::scene_fx
