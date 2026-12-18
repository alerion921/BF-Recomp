// BC2's graphics thread owns both contexts. The swap chain calls Generate on
// presentation. Drain its work before releasing either context.
#include "bc2_effects.h"
#include "log.h"
#include <atomic>
#include <algorithm>
#ifdef REGPU_FSR3
#include <ffx_framegeneration.h>
#include <dx12/ffx_api_framegeneration_dx12.h>
#endif

namespace bc2fx {
#ifdef REGPU_FSR3
namespace {
ffxContext swapContext{}, generation{};
IDXGISwapChain4* chain{};  // borrowed from the presenter
UINT width{}, height{};
uint64_t sequence{};
bool enabled{}, prepared{}, failed{};
std::atomic<uint64_t> generated{};
std::atomic<bool> dispatchError{};

ffxReturnCode_t Generate(ffxDispatchDescFrameGeneration* frame, void*) {
    const auto result = ffxDispatch(&generation, &frame->header);
    if (result != FFX_API_RETURN_OK) {
        dispatchError.store(true);
    } else if (frame->numGeneratedFrames && !frame->reset) {
        generated.store(frame->frameID);
    }
    return result;
}

bool Configure(bool enable) {
    ffxConfigureDescFrameGeneration cfg{};
    cfg.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
    cfg.swapChain = chain;
    cfg.frameID = ++sequence;
    cfg.frameGenerationEnabled = enable;
    cfg.frameGenerationCallback = enable ? Generate : nullptr;
    cfg.generationRect.width = width;
    cfg.generationRect.height = height;
    if (ffxConfigure(&generation, &cfg.header) != FFX_API_RETURN_OK) return false;
    enabled = enable;
    return true;
}

void Disable() {
    if (enabled && !Configure(false)) {
        failed = true;
        Log("BC2 FG: could not disable interpolation");
    }
    prepared = false;
}
}

bool FsrCreateSwapChain(ID3D12Device* device, IDXGIFactory4* factory, ID3D12CommandQueue* queue,
                     HWND hwnd, DXGI_SWAP_CHAIN_DESC1& sd, IDXGISwapChain3** output) {
    ffxCreateContextDescFrameGenerationVersion version{};
    version.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_VERSION;
    version.version = FFX_FRAMEGENERATION_VERSION;
    ffxCreateBackendDX12Desc backend{};
    backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
    backend.header.pNext = &version.header;
    backend.device = device;
    ffxCreateContextDescFrameGeneration create{};
    create.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
    create.header.pNext = &backend.header;
    create.flags = FFX_FRAMEGENERATION_ENABLE_DEPTH_INVERTED;
    create.displaySize = create.maxRenderSize = {sd.Width, sd.Height};
    create.backBufferFormat = ffxApiGetSurfaceFormatDX12(sd.Format);
    if (ffxCreateContext(&generation, &create.header, nullptr) != FFX_API_RETURN_OK) {
        generation = nullptr;
        Log("BC2 FG: effect unavailable, keeping native presentation");
        return false;
    }

    ffxCreateContextDescFrameGenerationSwapChainVersionDX12 scVersion{};
    scVersion.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_VERSION_DX12;
    scVersion.version = FFX_FRAMEGENERATION_SWAPCHAIN_DX12_VERSION;
    ffxCreateContextDescFrameGenerationSwapChainForHwndDX12 sc{};
    sc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_FOR_HWND_DX12;
    sc.header.pNext = &scVersion.header;
    auto desc = sd;
    sc.desc = &desc;
    sc.gameQueue = queue;
    sc.dxgiFactory = factory;
    sc.hwnd = hwnd;
    sc.swapchain = &chain;
    if (ffxCreateContext(&swapContext, &sc.header, nullptr) != FFX_API_RETURN_OK || !chain) {
        Log("BC2 FG: swap chain unavailable, keeping native presentation");
        FsrShutdown();
        return false;
    }
    width = sd.Width;
    height = sd.Height;
    // The provider keeps a separate context reference. Transfer the caller's
    // reference to the presenter's ComPtr through GetAddressOf().
    *output = chain;
    Log("BC2 FG: FidelityFX presentation ready at %ux%u", width, height);
    return true;
}

void FsrPrepareFrame(ID3D12GraphicsCommandList* list, const DlssSetup& s, const DlssFrame& in) {
    if (!generation || failed || prepared || s.outputWidth != width || s.outputHeight != height ||
        !s.depthInverted || !in.depth || !in.motion) return;
    bool reset = !enabled || in.reset || in.frameTimeMs > 100.f;
    if (dispatchError.load() || !Configure(true)) {
        failed = true;
        Disable();
        Log("BC2 FG: dispatch or setup failed, reverting to real frames");
        return;
    }
    ffxDispatchDescFrameGenerationPrepareV2 d{};
    d.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2;
    d.commandList = list;
    d.frameID = sequence;
    d.renderSize = {s.renderWidth, s.renderHeight};
    d.motionVectorScale = {in.motionScaleX, in.motionScaleY};
    d.jitterOffset = {in.jitterX, in.jitterY};
    d.frameTimeDelta = std::clamp(in.frameTimeMs, 1.f, 100.f);
    d.reset = reset;
    // Match ReGPU's camera assumptions in fsr3.cpp. Motion is in UV space.
    d.cameraNear = .1f;
    d.cameraFar = 10000.f;
    d.cameraFovAngleVertical = 1.f;
    d.viewSpaceToMetersFactor = 1.f;
    d.cameraRight[0] = d.cameraUp[1] = d.cameraForward[2] = 1.f;
    d.depth = ffxApiGetResourceDX12(in.depth, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    d.motionVectors = ffxApiGetResourceDX12(in.motion, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    prepared = ffxDispatch(&generation, &d.header) == FFX_API_RETURN_OK;
    if (!prepared) {
        Log("BC2 FG: prepare failed, reverting to real frames");
        failed = true;
        Disable();
    }
}

bool FsrRecentlyGenerated() {
    const auto last = generated.load();
    return enabled && last && sequence >= last && sequence - last <= 3;
}

void FsrBeforePresent(bool gameplay) {
    if (!gameplay || !prepared) Disable();
    prepared = false;
}

void FsrShutdown() {
    Disable();
    if (swapContext) {
        ffxDispatchDescFrameGenerationSwapChainWaitForPresentsDX12 wait{};
        wait.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_WAIT_FOR_PRESENTS_DX12;
        ffxDispatch(&swapContext, &wait.header);
    }
    if (generation) ffxDestroyContext(&generation, nullptr);
    if (swapContext) ffxDestroyContext(&swapContext, nullptr);
    generation = swapContext = nullptr;
    chain = nullptr;
    enabled = prepared = failed = false;
    sequence = 0;
    generated = 0;
    dispatchError = false;
}
#else
bool FsrCreateSwapChain(ID3D12Device*, IDXGIFactory4*, ID3D12CommandQueue*, HWND,
                     DXGI_SWAP_CHAIN_DESC1&, IDXGISwapChain3**) { return false; }
void FsrPrepareFrame(ID3D12GraphicsCommandList*, const DlssSetup&, const DlssFrame&) {}
void FsrBeforePresent(bool) {}
bool FsrRecentlyGenerated() { return false; }
void FsrShutdown() {}
#endif


// The public entry points; the FidelityFX path is the only backend for now.
bool CreateSwapChain(ID3D12Device* device, IDXGIFactory4* factory, ID3D12CommandQueue* queue,
                     HWND hwnd, DXGI_SWAP_CHAIN_DESC1& sd, IDXGISwapChain3** output) {
    return FsrCreateSwapChain(device, factory, queue, hwnd, sd, output);
}
void PrepareFrame(ID3D12GraphicsCommandList* list, const DlssSetup& s, const DlssFrame& in) {
    FsrPrepareFrame(list, s, in);
}
void BeforePresent(bool gameplay) { FsrBeforePresent(gameplay); }
bool RecentlyGenerated() { return FsrRecentlyGenerated(); }
void Shutdown() {
    FsrShutdown();
#ifdef BC2_DXR
    ReleaseTracing();
#endif
}
}