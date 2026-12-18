#pragma once
#include <d3d12.h>
#include <dxgi1_6.h>
#include "gpu/dlss.h"

namespace bc2fx {
bool CreateSwapChain(ID3D12Device*, IDXGIFactory4*, ID3D12CommandQueue*, HWND,
                     DXGI_SWAP_CHAIN_DESC1&, IDXGISwapChain3**);
void PrepareFrame(ID3D12GraphicsCommandList*, const DlssSetup&, const DlssFrame&);
void BeforePresent(bool gameplay);
bool RecentlyGenerated();
void Shutdown();
#ifdef BC2_DXR
bool Trace(ID3D12Device*, ID3D12GraphicsCommandList*, const DlssSetup&, const DlssFrame&,
           ID3D12DescriptorHeap*, UINT slot, UINT stride, unsigned effects);
void ReleaseTracing();
#endif
}
