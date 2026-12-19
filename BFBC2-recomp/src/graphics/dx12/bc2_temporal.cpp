// BC2 DX12 native output remains available on every frame. All NGX work
// runs at the end of the guest direct list, before its submission fence.
#include "bc2_temporal.h"
#include <gpu/xenos/d3d12/command_processor.h>
#include "bc2_video.h"
#include <rex/logging.h>
#include <rex/cvar.h>
#include <nvsdk_ngx_helpers.h>
#include <nvsdk_ngx_helpers_dlssg_d3d.h>
#include "bc2_ngx_result.h"
#include <bc2_dx_shaders.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>

namespace rex::gpu::d3d12::temporal {
namespace {
using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;
using Texture = ComPtr<ID3D12Resource>;
using List = ID3D12GraphicsCommandList;
constexpr auto read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr auto write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
constexpr auto paint = Presenter::kGuestOutputInternalState;
constexpr auto format = Presenter::kGuestOutputFormat;
constexpr auto fp16 = DXGI_FORMAT_R16G16B16A16_FLOAT;
constexpr char project[] = "af271eb4-7a92-48b8-a0da-34b57996002a";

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

struct Options {
  bool on = false, fg = false;
  int quality = 3;
  bool operator==(const Options&) const = default;
};
Options Requested() {
  return {rex::cvar::Query<bool>("bfbc2_dx_dlss"), rex::cvar::Query<bool>("bfbc2_dx_dlssg"),
          std::clamp(rex::cvar::Query<int32_t>("bfbc2_dx_quality"),1,3)};
}
struct Constants {
  UINT sw,sh,w,h,dw,dh,zw,zh;
  float rotation[3][4], focal[2], sharp;
  UINT reset;
};
static_assert(sizeof(Constants)==96);
struct Frame {
  UINT render_width{}, render_height{}, display_width{}, display_height{};
  float jitter_x{}, jitter_y{}, frame_ms{}, fov_y=1, near_plane=.1f, far_plane=10000;
  float rotation[4][4] = {{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}};
  bool reset = true;
};
// A fixed 2x pair consumes two slots of the output cap even when the
// renderer could deliver more unique frames. Measure real production cost
// over sustained windows, excluding the command processor's own sleep.
struct AdaptiveGeneration {
  double limit{}, work_ms{}, elapsed_ms{};
  unsigned samples{};
  bool paired{}, idle{};

  bool ShouldGenerate(const Frame& f) {
    const double cap = bc2::OutputLimit();
    if (!rex::cvar::Query<bool>("bfbc2_dx_adaptive_fg") || cap <= 0) {
      *this = {};
      return true;
    }
    if (cap != limit) {
      *this = {};
      limit = cap;
    }
    if (f.reset || f.frame_ms > 40.f) {
      elapsed_ms = work_ms = 0;
      samples = 0;
    } else {
      const double sleep = bc2::dx::last_pacer.load(std::memory_order_relaxed) / 1000.;
      work_ms += std::max(.1, f.frame_ms - sleep);
      elapsed_ms += f.frame_ms;
      ++samples;
      if (elapsed_ms >= 750. && samples >= 20) {
        const double rate = 1000. * samples / work_ms;
        // Hysteresis prevents repeated switches near the crossover.
        const bool next = paired ? rate < cap * .60 : rate < cap * .48;
        if (next != paired)
          REXLOG_INFO("BC2 DX12 adaptive FG: {} (estimated {:.1f} rendered FPS, cap {:.1f})",
                      next ? "2x" : "real frames", rate, cap);
        paired = next;
        elapsed_ms = work_ms = 0;
        samples = 0;
      }
    }
    return paired;
  }
};
struct State {
  Options opt;
  AdaptiveGeneration adaptive;
  bool failed{}, initialized{}, ready{}, resize{}, captured{}, previous{}, zoom{}, fg{}, used{};
  UINT sw{},sh{},zw{},zh{},draws{},phase{},misses{};
  uint64_t id=UINT64_MAX;
  Camera camera{},prior{};
  Clock::time_point last{};
  Frame frame;
  ID3D12Device* device{};
  NVSDK_NGX_Parameter *params{}, *fg_params{};
  NVSDK_NGX_Handle *feature{}, *fg_feature{};
  Texture snapshot, color, z, mv, upscaled;
  ComPtr<ID3D12RootSignature> root;
  ComPtr<ID3D12PipelineState> depth, depth_ms, composite;
  ComPtr<ID3D12DescriptorHeap> heaps[3]; // protected by closed_frame_submissions_
  Presenter::D3D12GuestOutputRefreshContext* pending{};
  void Fail(const char* why) {
    if (!failed) REXLOG_WARN("BC2 DX12 DLSS unavailable ({}), using original frames",why);
    failed=true;
    previous=false;
  }
} s;

void Transition(List* cmd, ID3D12Resource* resource, D3D12_RESOURCE_STATES from,
                D3D12_RESOURCE_STATES to) {
  D3D12_RESOURCE_BARRIER b{};
  b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  b.Transition={resource,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,from,to};
  cmd->ResourceBarrier(1,&b);
}

bool Allocate(Texture& tex, D3D12_RESOURCE_DESC desc, D3D12_RESOURCE_STATES state) {
  D3D12_HEAP_PROPERTIES heap{};
  heap.Type=D3D12_HEAP_TYPE_DEFAULT;
  heap.CreationNodeMask=heap.VisibleNodeMask=1;
  return SUCCEEDED(s.device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,
                                    state,nullptr,IID_PPV_ARGS(tex.ReleaseAndGetAddressOf())));
}
bool Image(Texture& tex,UINT w,UINT h,DXGI_FORMAT fmt,D3D12_RESOURCE_STATES state=write) {
  if (tex && tex->GetDesc().Width==w && tex->GetDesc().Height==h) return true;
  D3D12_RESOURCE_DESC desc{};
  desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
  desc.Width=w; desc.Height=h;
  desc.DepthOrArraySize=desc.MipLevels=1;
  desc.Format=fmt;
  desc.SampleDesc.Count=1;
  desc.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
  return Allocate(tex,desc,state);
}
bool Pipelines() {
  D3D12_DESCRIPTOR_RANGE ranges[2] = {
    {D3D12_DESCRIPTOR_RANGE_TYPE_SRV,2,0,0,0},
    {D3D12_DESCRIPTOR_RANGE_TYPE_UAV,3,0,0,2}};
  D3D12_ROOT_PARAMETER args[2]{};
  args[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
  args[0].Constants={0,0,sizeof(Constants)/4};
  args[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
  args[1].DescriptorTable={2,ranges};
  D3D12_STATIC_SAMPLER_DESC sampler{};
  sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
  sampler.Filter=D3D12_FILTER_MIN_MAG_MIP_LINEAR;
  sampler.ComparisonFunc=D3D12_COMPARISON_FUNC_ALWAYS;
  sampler.MaxAnisotropy=1;
  sampler.MaxLOD=D3D12_FLOAT32_MAX;
  D3D12_ROOT_SIGNATURE_DESC desc{2,args,1,&sampler,D3D12_ROOT_SIGNATURE_FLAG_NONE};
  ComPtr<ID3DBlob> binary;
  if (FAILED(D3D12SerializeRootSignature(&desc,D3D_ROOT_SIGNATURE_VERSION_1,&binary,nullptr)) ||
      FAILED(s.device->CreateRootSignature(0,binary->GetBufferPointer(),binary->GetBufferSize(),
                                           IID_PPV_ARGS(&s.root)))) return false;
  auto make=[](auto& code,ComPtr<ID3D12PipelineState>& pso) {
    D3D12_COMPUTE_PIPELINE_STATE_DESC p{};
    p.pRootSignature=s.root.Get();
    p.CS={code,sizeof(code)};
    return SUCCEEDED(s.device->CreateComputePipelineState(&p,IID_PPV_ARGS(&pso)));
  };
  for(auto& heap:s.heaps) {
    D3D12_DESCRIPTOR_HEAP_DESC d{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,10,
                                D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE,0};
    if(FAILED(s.device->CreateDescriptorHeap(&d,IID_PPV_ARGS(&heap)))) return false;
  }
  return make(kBC2Depth,s.depth) && make(kBC2DepthMS,s.depth_ms) && make(kBC2Composite,s.composite);
}

bool HasRuntime(const wchar_t* name) {
  wchar_t exe[32768]{};
  DWORD n=GetModuleFileNameW(nullptr,exe,32768);
  std::error_code error;
  return n && n<32768 && std::filesystem::is_regular_file(std::filesystem::path(exe).parent_path()/name,error);
}
bool InitRuntime() {
  if (s.initialized) return true;
  const auto begin = Clock::now();
  if (!HasRuntime(L"nvngx_dlss.dll") ||
      bc2::NgxFailed(NVSDK_NGX_D3D12_Init_with_ProjectID(project,NVSDK_NGX_ENGINE_TYPE_CUSTOM,
                                                          "1.0",L".",s.device))) return false;
  s.initialized=true;
  REXLOG_INFO("BC2 DX12 NGX device initialization took {:.1f} ms",
              std::chrono::duration<double, std::milli>(Clock::now()-begin).count());
  return true;
}
void ConfigureGeneration() {
  if (s.fg_feature) NVSDK_NGX_D3D12_ReleaseFeature(s.fg_feature);
  if (s.fg_params && s.fg_params!=s.params) NVSDK_NGX_D3D12_DestroyParameters(s.fg_params);
  s.fg_feature=nullptr;
  s.fg_params=nullptr;
  s.fg=false;
  int available=0, driver=0;
  if (s.opt.fg) {
    if (HasRuntime(L"nvngx_dlssg.dll") &&
        !bc2::NgxFailed(NVSDK_NGX_D3D12_GetCapabilityParameters(&s.fg_params)) && s.fg_params) {
      NVSDK_NGX_Parameter_GetI(s.fg_params,NVSDK_NGX_Parameter_FrameGeneration_Available,&available);
      NVSDK_NGX_Parameter_GetI(s.fg_params,NVSDK_NGX_Parameter_FrameGeneration_NeedsUpdatedDriver,&driver);
      s.fg=available && !driver;
    }
    if (!s.fg) REXLOG_WARN("BC2 DX12 DLSS-G unavailable, retaining DLSS and real frames");
  }
}

bool Start() {
  if (!InitRuntime()) return false;
  if (bc2::NgxFailed(NVSDK_NGX_D3D12_GetCapabilityParameters(&s.params)) || !s.params) return false;
  int available=0, driver=0;
  NVSDK_NGX_Parameter_GetI(s.params,NVSDK_NGX_Parameter_SuperSampling_Available,&available);
  NVSDK_NGX_Parameter_GetI(s.params,NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver,&driver);
  if (!available || driver) return false;
  ConfigureGeneration();
  auto w=s.frame.render_width, h=s.frame.render_height;
  return (s.composite || Pipelines()) && Image(s.color,w,h,fp16) && Image(s.z,w,h,DXGI_FORMAT_R32_FLOAT) &&
         Image(s.mv,w,h,DXGI_FORMAT_R16G16_FLOAT) &&
         Image(s.upscaled,s.frame.display_width,s.frame.display_height,fp16);
}

bool Upscale(List* cmd, const Frame& f) {
  if (!s.feature) {
    NVSDK_NGX_DLSS_Create_Params create{};
    create.Feature.InWidth=f.render_width;
    create.Feature.InHeight=f.render_height;
    create.Feature.InTargetWidth=f.display_width;
    create.Feature.InTargetHeight=f.display_height;
    create.Feature.InPerfQualityValue=s.opt.quality==3 ? NVSDK_NGX_PerfQuality_Value_MaxPerf :
        s.opt.quality==2 ? NVSDK_NGX_PerfQuality_Value_Balanced : NVSDK_NGX_PerfQuality_Value_MaxQuality;
    create.InFeatureCreateFlags=NVSDK_NGX_DLSS_Feature_Flags_DepthInverted |
                                NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;
    auto r=NGX_D3D12_CREATE_DLSS_EXT(cmd,1,1,&s.feature,s.params,&create);
    if (bc2::NgxFailed(r) || !s.feature) {
      REXLOG_WARN("BC2 DX12 DLSS create failed ({:08X})",uint32_t(r));
      return false;
    }
    REXLOG_INFO("BC2 DX12 DLSS created {}x{} -> {}x{}",f.render_width,f.render_height,
                f.display_width,f.display_height);
  }
  NVSDK_NGX_D3D12_DLSS_Eval_Params e{};
  e.Feature.pInColor=s.color.Get();
  e.Feature.pInOutput=s.upscaled.Get();
  e.pInDepth=s.z.Get();
  e.pInMotionVectors=s.mv.Get();
  e.InJitterOffsetX=f.jitter_x; e.InJitterOffsetY=f.jitter_y;
  e.InRenderSubrectDimensions={f.render_width,f.render_height};
  e.InReset=f.reset;
  e.InMVScaleX=e.InMVScaleY=e.InPreExposure=e.InExposureScale=1.f;
  e.InFrameTimeDeltaInMsec=f.frame_ms;
  auto r=NGX_D3D12_EVALUATE_DLSS_EXT(cmd,s.feature,s.params,&e);
  if (bc2::NgxFailed(r)) REXLOG_WARN("BC2 DX12 DLSS evaluation failed ({:08X})",uint32_t(r));
  return !bc2::NgxFailed(r);
}
bool Generate(List* cmd, const Frame& f, Presenter::TemporalOutput& out) {
  if (!s.fg_feature) {
    NVSDK_NGX_DLSSG_Create_Params create{};
    create.Width=f.display_width; create.Height=f.display_height;
    create.NativeBackbufferFormat=uint32_t(format);
    create.RenderWidth=f.render_width; create.RenderHeight=f.render_height;
    auto r=NGX_D3D12_CREATE_DLSSG(cmd,1,1,&s.fg_feature,s.fg_params,&create);
    if (bc2::NgxFailed(r) || !s.fg_feature) {
      REXLOG_WARN("BC2 DX12 DLSS-G create failed ({:08X})",uint32_t(r));
      return false;
    }
    REXLOG_INFO("BC2 DX12 DLSS-G 2x created");
  }
  NVSDK_NGX_D3D12_DLSSG_Eval_Params eval{};
  eval.pBackbuffer=out.real.Get();
  eval.pOutputInterpFrame=out.generated.Get();
  eval.pDepth=s.z.Get();
  eval.pMVecs=s.mv.Get();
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
  // Infinite reversed-Z projection in row-vector form. As in the motion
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

  auto r=NGX_D3D12_EVALUATE_DLSSG(cmd,s.fg_feature,s.fg_params,&eval,&opt);
  if (bc2::NgxFailed(r)) REXLOG_WARN("BC2 DX12 DLSS-G evaluation failed ({:08X})",uint32_t(r));
  return !bc2::NgxFailed(r);
}
float Halton(UINT n, UINT base) {
  float f=1, r=0;
  while(n) { f/=base; r+=f*(n%base); n/=base; }
  return r-.5f;
}
}  // namespace

bool PendingDispatch() { return s.pending!=nullptr; }
bool PendingChange() { return s.resize || Requested()!=s.opt; }
void ReleaseFeatures() {
  if(s.fg_feature) NVSDK_NGX_D3D12_ReleaseFeature(s.fg_feature);
  if(s.feature) NVSDK_NGX_D3D12_ReleaseFeature(s.feature);
  if(s.fg_params && s.fg_params!=s.params) NVSDK_NGX_D3D12_DestroyParameters(s.fg_params);
  if(s.params) NVSDK_NGX_D3D12_DestroyParameters(s.params);
}
void Shutdown() {
  ReleaseFeatures();
  if(s.initialized) NVSDK_NGX_D3D12_Shutdown1(s.device);
  s=State{};
}
void Configure() {
  // Caller drained outstanding commands. Features depend on image size
  // and quality, but the NGX runtime belongs to the D3D12 device.
  const Options next=Requested();
  if (!s.resize && !s.failed && s.ready && s.opt.on && next.on &&
      next.quality==s.opt.quality && next.fg!=s.opt.fg) {
    // The supersampling feature and the scene buffers are unchanged.
    s.opt=next;
    s.previous=false;
    s.frame.jitter_x=s.frame.jitter_y=0;
    ConfigureGeneration();
    return;
  }
  auto* device = s.device;
  const bool initialized = s.initialized;
  ReleaseFeatures();
  s=State{};
  s.device=device;
  s.initialized=initialized;
  s.opt=next;
  if (s.opt.on)
    REXLOG_INFO("BC2 DX12 DLSS requested, quality {}, frame generation {}, waiting for scene depth",
                s.opt.quality, s.opt.fg);
}
void Warmup(ID3D12Device* device) {
  s.device=device;
  Configure();
  if (s.opt.on && (!InitRuntime() || !Pipelines())) s.Fail("NGX device or compute setup");
}
void Observe(uint64_t frame, UINT width, UINT height, const uint32_t* view) {
  if (!s.opt.on || s.failed || s.captured || width!=s.zw || height!=s.zh || bc2::Frontend()) return;
  s.id=frame;
  ++s.draws;
  if(!s.camera.valid) s.camera.Read(view);
}
void Jitter(D3D12_VIEWPORT& viewport) {
  if (!s.previous || s.failed || s.captured || bc2::Frontend() ||
      viewport.TopLeftX!=0 || viewport.TopLeftY!=0 ||
      viewport.Width!=s.zw || viewport.Height!=s.zh ||
      std::abs(viewport.MaxDepth-viewport.MinDepth)<.25f || s.zoom!=bc2::Zoomed()) return;
  viewport.TopLeftX+=s.frame.jitter_x*s.zw/s.frame.render_width;
  viewport.TopLeftY+=s.frame.jitter_y*s.zh/s.frame.render_height;
}

void Capture(D3D12CommandProcessor& cp, ID3D12Resource* depth) {
  if (!s.opt.on || s.failed || s.captured || s.draws<12 || !depth ||
      s.id!=cp.GetCurrentFrame() || bc2::Frontend()) return;
  const auto d=depth->GetDesc();
  if (d.Width<s.zw || d.Height<s.zh ||
      (d.Format!=DXGI_FORMAT_R24G8_TYPELESS && d.Format!=DXGI_FORMAT_R32G8X24_TYPELESS)) return;
  if (!s.snapshot) {
    s.device=cp.GetD3D12Provider().GetDevice();
    auto desc=d;
    desc.Flags=D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    if (!Allocate(s.snapshot,desc,read)) return s.Fail("depth snapshot allocation");
  }
  auto stored=s.snapshot->GetDesc();
  if (d.Width!=stored.Width || d.Height!=stored.Height || d.Format!=stored.Format ||
      d.SampleDesc.Count!=stored.SampleDesc.Count || d.SampleDesc.Quality!=stored.SampleDesc.Quality)
    return;
  // Copy the full depth plane before the guest resolves/clears its depth.
  // Restore the exact state expected by the host render target cache.
  cp.PushTransitionBarrier(depth,D3D12_RESOURCE_STATE_DEPTH_WRITE,D3D12_RESOURCE_STATE_COPY_SOURCE);
  cp.PushTransitionBarrier(s.snapshot.Get(),read,D3D12_RESOURCE_STATE_COPY_DEST);
  cp.SubmitBarriers();
  D3D12_TEXTURE_COPY_LOCATION dst{},src{};
  dst.pResource=s.snapshot.Get(); src.pResource=depth;
  dst.Type=src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
  cp.GetDeferredCommandList().D3DCopyTextureRegion(&dst,0,0,0,&src,nullptr);
  cp.PushTransitionBarrier(s.snapshot.Get(),D3D12_RESOURCE_STATE_COPY_DEST,read);
  cp.PushTransitionBarrier(depth,D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_DEPTH_WRITE);
  cp.SubmitBarriers();
  s.captured=true;
}

void Prepare(Presenter::D3D12GuestOutputRefreshContext& context, uint64_t frame,
             UINT width, UINT height, UINT scale_x, UINT scale_y) {
  if(!s.opt.on || s.failed || bc2::Frontend() || !context.temporal) return;
  auto& f=s.frame;
  const auto d=context.GetResourceUAVCapable()->GetDesc();
  if (!f.display_width) {
    if(width<640 || height<360) return;
    f.display_width=width; f.display_height=height;
    s.sw=UINT(d.Width); s.sh=d.Height;
    s.zw=1280*scale_x; s.zh=720*scale_y;
    float ratio=s.opt.quality==1 ? 2.f/3.f : s.opt.quality==2 ? 1.f/1.7f : .5f;
    f.render_width=std::min(s.sw,UINT(std::round(width*ratio)));
    f.render_height=std::min(s.sh,UINT(std::round(height*ratio)));
    return;
  }
  if (width!=f.display_width || height!=f.display_height || d.Width!=s.sw || d.Height!=s.sh ||
      s.zw!=1280*scale_x || s.zh!=720*scale_y) {
    s.resize=true;
    return;
  }
  if (!s.captured || s.id!=frame) {
    if (++s.misses==60)
      REXLOG_WARN("BC2 DX12 DLSS waiting for {}x{} scene depth, matching draws {}, using original frames",
                  s.zw,s.zh,s.draws);
    return;
  }
  s.pending=&context;
}

void Execute(List* cmd, UINT index) {
  auto* ctx=s.pending;
  s.pending=nullptr;
  if (!ctx) return;
  if (!s.ready) {
    if (!Start()) return s.Fail("NGX runtime, adapter support or compute initialization");
    s.ready=true;
  }
  auto& out=*ctx->temporal;
  auto& f=s.frame;
  auto* raw=ctx->GetResourceUAVCapable();
  const UINT w=f.render_width,h=f.render_height,dw=f.display_width,dh=f.display_height;
  if (!Image(out.real,dw,dh,format,paint)) return s.Fail("output allocation");
  if (s.fg && !Image(out.generated,dw,dh,format,paint)) {
    REXLOG_WARN("BC2 DX12 DLSS-G image unavailable, retaining real frames");
    s.fg=false;
  }

  const auto now=Clock::now();
  f.frame_ms=s.previous ? std::chrono::duration<float,std::milli>(now-s.last).count() : 16.67f;
  const bool zoom=bc2::Zoomed();
  f.reset=!s.previous || zoom!=s.zoom || f.frame_ms>100 || s.camera.valid!=s.prior.valid;
  f.fov_y=zoom ? .65f : 1.f; // projection estimate, not a per-weapon lens model
  float distance=0;
  if(s.camera.valid && s.prior.valid) {
    for(int i=0;i<3;++i) {
      float diff=s.camera.data[16+i]-s.prior.data[16+i];
      distance+=diff*diff;
      for(int j=0;j<3;++j) {
        float dot=0;
        for(int k=0;k<3;++k) dot+=s.prior.data[i*4+k]*s.camera.data[j*4+k];
        f.rotation[i][j]=dot;
      }
    }
    f.reset|=distance>16.f || f.rotation[2][2]<.85f;
  }
  if(f.reset || !s.camera.valid) {
    for(int i=0;i<3;++i) for(int j=0;j<3;++j) f.rotation[i][j]=float(i==j);
  }
  if(zoom!=s.zoom) f.jitter_x=f.jitter_y=0;
  s.zoom=zoom;
  s.prior=s.camera;
  s.last=now;
  Constants c{s.sw,s.sh,w,h,dw,dh,s.zw,s.zh,{}, {}, 0.f, 0};
  std::memcpy(c.rotation,f.rotation,sizeof(c.rotation));
  c.focal[1]=1.f/std::tan(.5f*f.fov_y);
  c.focal[0]=c.focal[1]*dh/dw;
  c.sharp=float(rex::cvar::Query<double>("bfbc2_dx_sharpness"));
  c.reset=f.reset;
  ID3D12DescriptorHeap* heap=s.heaps[index].Get();
  UINT step=s.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
  auto cpu=[&](UINT offset) {
    auto p=heap->GetCPUDescriptorHandleForHeapStart(); p.ptr+=offset*step; return p;
  };
  auto dispatch=[&](ID3D12PipelineState* pipeline,UINT offset,UINT x,UINT y) {
    cmd->SetDescriptorHeaps(1,&heap);
    cmd->SetComputeRootSignature(s.root.Get());
    cmd->SetPipelineState(pipeline);
    cmd->SetComputeRoot32BitConstants(0,sizeof(c)/4,&c,0);
    auto gpu=heap->GetGPUDescriptorHandleForHeapStart(); gpu.ptr+=offset*step;
    cmd->SetComputeRootDescriptorTable(1,gpu);
    cmd->Dispatch((x+7)/8,(y+7)/8,1);
  };
  auto depth_desc=s.snapshot->GetDesc();
  bool ms=depth_desc.SampleDesc.Count>1;
  D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
  srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
  srv.Format=depth_desc.Format==DXGI_FORMAT_R24G8_TYPELESS ?
      DXGI_FORMAT_R24_UNORM_X8_TYPELESS : DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
  srv.ViewDimension=ms ? D3D12_SRV_DIMENSION_TEXTURE2DMS : D3D12_SRV_DIMENSION_TEXTURE2D;
  if(!ms) srv.Texture2D.MipLevels=1;
  s.device->CreateShaderResourceView(raw,nullptr,cpu(0));
  s.device->CreateShaderResourceView(s.snapshot.Get(),&srv,cpu(1));
  s.device->CreateUnorderedAccessView(s.color.Get(),nullptr,nullptr,cpu(2));
  s.device->CreateUnorderedAccessView(s.z.Get(),nullptr,nullptr,cpu(3));
  s.device->CreateUnorderedAccessView(s.mv.Get(),nullptr,nullptr,cpu(4));
  s.device->CreateShaderResourceView(raw,nullptr,cpu(5));
  s.device->CreateShaderResourceView(s.upscaled.Get(),nullptr,cpu(6));
  s.device->CreateUnorderedAccessView(out.real.Get(),nullptr,nullptr,cpu(7));
  s.device->CreateUnorderedAccessView(s.z.Get(),nullptr,nullptr,cpu(8));
  s.device->CreateUnorderedAccessView(s.mv.Get(),nullptr,nullptr,cpu(9));
  Transition(cmd,raw,paint,read);
  dispatch(ms?s.depth_ms.Get():s.depth.Get(),0,w,h);
  for(auto* tex:{s.color.Get(),s.z.Get(),s.mv.Get()}) Transition(cmd,tex,write,read);
  if (Upscale(cmd,f)) {
    Transition(cmd,s.upscaled.Get(),write,read);
    Transition(cmd,out.real.Get(),paint,write);
    dispatch(s.composite.Get(),5,dw,dh);
    Transition(cmd,s.upscaled.Get(),read,write);
    Transition(cmd,out.real.Get(),write,read);
    const bool resume = s.adaptive.idle;
    s.adaptive.idle = s.fg && !s.adaptive.ShouldGenerate(f);
    bc2::dx::adaptive_idle.store(s.adaptive.idle, std::memory_order_relaxed);
    if (s.fg && !s.adaptive.idle) {
      // Never interpolate across a gap. Reset only generation history,
      // leaving the super-resolution history and camera samples intact.
      auto generation = f;
      generation.reset |= resume;
      Transition(cmd,out.generated.Get(),paint,write);
      s.fg=Generate(cmd,generation,out);
      Transition(cmd,out.generated.Get(),write,paint);
      if(s.fg && !generation.reset) out.interval_ms=std::clamp(f.frame_ms*.5f,.5f,16.67f);
    }
    Transition(cmd,out.real.Get(),read,paint);
    if (!s.previous && s.misses) {
      REXLOG_INFO("BC2 DX12 DLSS resumed after {} frames without scene depth",s.misses);
      s.misses=0;
    }
    s.used=out.active=true;
  } else {
    s.Fail("evaluation");
  }
  for(auto* tex:{s.color.Get(),s.z.Get(),s.mv.Get()}) Transition(cmd,tex,read,write);
  Transition(cmd,raw,read,paint);
  bc2::pair_submitted=out.interval_ms>0;
}

void EndFrame() {
  s.pending=nullptr;
  s.previous=s.used;
  if (!s.used || !s.fg) {
    s.adaptive = {};
    bc2::dx::adaptive_idle.store(false, std::memory_order_relaxed);
  }
  if(!s.used) bc2::pair_submitted=false;
  s.draws=0;
  s.camera={};
  s.captured=s.used=false;
  auto& f=s.frame;
  if(s.previous) {
    UINT i=(s.phase++ % 32)+1;
    f.jitter_x=Halton(i,2);
    f.jitter_y=Halton(i,3);
  } else f.jitter_x=f.jitter_y=0;
  // Keep a fast producer from overwriting frames in the presentation mailbox.
  // With no cap the game remains free-running, even when interpolation is active.
  const bool pair=bc2::pair_submitted && !bc2::Frontend();
  const auto start=Clock::now();
  bc2::producer.Wait(pair ? bc2::OutputLimit()*.5 : 0.);
  bc2::dx::last_pacer = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count();
}
}  // namespace rex::gpu::d3d12::temporal
