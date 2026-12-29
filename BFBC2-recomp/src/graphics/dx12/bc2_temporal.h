#pragma once
#include <gpu/xenos/host/d3d12/d3d12_presenter.h>
namespace rex::gpu::d3d12 {
class D3D12CommandProcessor;
namespace temporal {
using Presenter = rex::gpu::d3d12::D3D12Presenter;
bool PendingChange();
bool PendingDispatch();
void Configure();
void Warmup(ID3D12Device* device);
void Shutdown();
void Observe(uint64_t frame, UINT width, UINT height, const uint32_t* view);
void Capture(D3D12CommandProcessor& cp, ID3D12Resource* depth);
void Jitter(D3D12_VIEWPORT& viewport);
void Prepare(Presenter::D3D12GuestOutputRefreshContext& context, uint64_t frame,
             UINT width, UINT height, UINT scale_x, UINT scale_y);
void Execute(ID3D12GraphicsCommandList* list, UINT index);
void EndFrame();
}  // namespace temporal
}  // namespace rex::gpu::d3d12
