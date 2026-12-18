#include "bc2_effects.h"
#include <algorithm>
#include <cstring>
#include <wrl/client.h>
#include "BuildGrid.h"
#include "TraceScene.h"
#include "log.h"

namespace bc2fx {
namespace {
using Microsoft::WRL::ComPtr;
constexpr UINT kGridWidth = 288, kGridHeight = 162;
struct Resources {
    ComPtr<ID3D12Device5> device;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> mesh, trace;
    ComPtr<ID3D12Resource> vertices, scratch, blas, tlas, instance;
    D3D12_RAYTRACING_GEOMETRY_DESC geometry{};
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS bottom{}, top{};
    bool attempted{}, ready{}, logged{};
} rt;

bool Buffer(UINT64 bytes, D3D12_RESOURCE_STATES state, ComPtr<ID3D12Resource>& result) {
    const bool upload = state == D3D12_RESOURCE_STATE_GENERIC_READ;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = upload ? D3D12_HEAP_TYPE_UPLOAD : D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = bytes;
    d.Height = d.DepthOrArraySize = d.MipLevels = d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (!upload) d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    return bytes && SUCCEEDED(rt.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE,
        &d, state, nullptr, IID_PPV_ARGS(&result)));
}

bool Init(ID3D12Device* device) {
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 caps{};
    D3D12_FEATURE_DATA_SHADER_MODEL sm{D3D_SHADER_MODEL_6_5};
    if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &caps, sizeof(caps))) ||
        caps.RaytracingTier < D3D12_RAYTRACING_TIER_1_1 ||
        FAILED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &sm, sizeof(sm))) ||
        sm.HighestShaderModel < D3D_SHADER_MODEL_6_5 ||
        FAILED(device->QueryInterface(IID_PPV_ARGS(&rt.device)))) return false;

    D3D12_DESCRIPTOR_RANGE depth{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,0,0,0};
    D3D12_DESCRIPTOR_RANGE output{D3D12_DESCRIPTOR_RANGE_TYPE_UAV,1,1,0,0};
    D3D12_ROOT_PARAMETER params[5]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants = {0,0,8};
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable = {1,&depth};
    params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
    params[2].Descriptor = {0,0};
    params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    params[3].Descriptor = {1,0};
    params[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[4].DescriptorTable = {1,&output};
    D3D12_ROOT_SIGNATURE_DESC desc{5,params,0,nullptr,D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ComPtr<ID3DBlob> blob;
    if (FAILED(D3D12SerializeRootSignature(&desc,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr)) ||
        FAILED(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),
                                            IID_PPV_ARGS(&rt.root)))) return false;
    D3D12_COMPUTE_PIPELINE_STATE_DESC p{};
    p.pRootSignature = rt.root.Get();
    p.CS = {kBuildGrid,sizeof(kBuildGrid)};
    if (FAILED(device->CreateComputePipelineState(&p,IID_PPV_ARGS(&rt.mesh)))) return false;
    p.CS = {kTraceScene,sizeof(kTraceScene)};
    if (FAILED(device->CreateComputePipelineState(&p,IID_PPV_ARGS(&rt.trace)))) return false;

    constexpr UINT count = kGridWidth * kGridHeight * 6;
    if (!Buffer(count * 12, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, rt.vertices)) return false;
    rt.geometry.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
    rt.geometry.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
    auto& triangles = rt.geometry.Triangles;
    triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
    triangles.VertexCount = count;
    triangles.VertexBuffer = {rt.vertices->GetGPUVirtualAddress(),12};
    rt.bottom.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
    rt.bottom.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
    rt.bottom.NumDescs = 1;
    rt.bottom.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    rt.bottom.pGeometryDescs = &rt.geometry;
    rt.top.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
    rt.top.NumDescs = 1;
    rt.top.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO bottom{}, top{};
    rt.device->GetRaytracingAccelerationStructurePrebuildInfo(&rt.bottom,&bottom);
    rt.device->GetRaytracingAccelerationStructurePrebuildInfo(&rt.top,&top);
    constexpr auto accel = D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE;
    if (!Buffer(bottom.ResultDataMaxSizeInBytes,accel,rt.blas) ||
        !Buffer(top.ResultDataMaxSizeInBytes,accel,rt.tlas) ||
        !Buffer(std::max(bottom.ScratchDataSizeInBytes,top.ScratchDataSizeInBytes),
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS,rt.scratch) ||
        !Buffer(sizeof(D3D12_RAYTRACING_INSTANCE_DESC),D3D12_RESOURCE_STATE_GENERIC_READ,rt.instance))
        return false;
    D3D12_RAYTRACING_INSTANCE_DESC instance{};
    instance.Transform[0][0] = instance.Transform[1][1] = instance.Transform[2][2] = 1.f;
    instance.InstanceMask = 0xff;
    instance.AccelerationStructure = rt.blas->GetGPUVirtualAddress();
    void* mapped{};
    D3D12_RANGE noRead{0,0};
    if (FAILED(rt.instance->Map(0,&noRead,&mapped))) return false;
    std::memcpy(mapped,&instance,sizeof(instance));
    rt.instance->Unmap(0,nullptr);
    rt.top.InstanceDescs = rt.instance->GetGPUVirtualAddress();
    return true;
}
}

bool Trace(ID3D12Device* device, ID3D12GraphicsCommandList* commands, const DlssSetup& s,
           const DlssFrame& in, ID3D12DescriptorHeap* heap, UINT slot, UINT stride, unsigned effects) {
    if (!rt.attempted) {
        rt.attempted = true;
        rt.ready = Init(device);
        if (!rt.ready) Log("BC2 DXR: initialization failed or DXR 1.1 unavailable");
    }
    if (!rt.ready || !s.depthInverted) return false;
    ComPtr<ID3D12GraphicsCommandList4> list;
    if (FAILED(commands->QueryInterface(IID_PPV_ARGS(&list)))) return false;
    const auto target = in.output->GetDesc();
    D3D12_FEATURE_DATA_FORMAT_SUPPORT support{target.Format};
    if (!(target.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) ||
        FAILED(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))) ||
        !(support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_LOAD) ||
        !(support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE)) return false;

    auto cpu = heap->GetCPUDescriptorHandleForHeapStart();
    auto gpu = heap->GetGPUDescriptorHandleForHeapStart();
    cpu.ptr += SIZE_T(slot)*stride;
    gpu.ptr += UINT64(slot)*stride;
    device->CreateShaderResourceView(in.depth,nullptr,cpu);
    cpu.ptr += stride;
    device->CreateUnorderedAccessView(in.output,nullptr,nullptr,cpu);
    list->SetDescriptorHeaps(1,&heap);
    list->SetComputeRootSignature(rt.root.Get());
    UINT params[] = {s.renderWidth,s.renderHeight,s.outputWidth,s.outputHeight,
                     kGridWidth,kGridHeight,effects,0};
    list->SetComputeRoot32BitConstants(0,8,params,0);
    list->SetComputeRootDescriptorTable(1,gpu);
    list->SetComputeRootUnorderedAccessView(2,rt.vertices->GetGPUVirtualAddress());
    list->SetPipelineState(rt.mesh.Get());
    list->Dispatch((kGridWidth+7)/8,(kGridHeight+7)/8,1);

    D3D12_RESOURCE_BARRIER transition{};
    transition.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    transition.Transition = {rt.vertices.Get(),0,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                             D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE};
    list->ResourceBarrier(1,&transition);
    // One queue. Order the previous frame's rays, both builds sharing scratch,
    // and this frame's upscale writes before reading the resulting structures.
    D3D12_RESOURCE_BARRIER order{};
    order.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    list->ResourceBarrier(1,&order);
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC build{};
    build.ScratchAccelerationStructureData = rt.scratch->GetGPUVirtualAddress();
    build.DestAccelerationStructureData = rt.blas->GetGPUVirtualAddress();
    build.Inputs = rt.bottom;
    list->BuildRaytracingAccelerationStructure(&build,0,nullptr);
    list->ResourceBarrier(1,&order);
    build.DestAccelerationStructureData = rt.tlas->GetGPUVirtualAddress();
    build.Inputs = rt.top;
    list->BuildRaytracingAccelerationStructure(&build,0,nullptr);
    list->ResourceBarrier(1,&order);
    std::swap(transition.Transition.StateBefore,transition.Transition.StateAfter);
    list->ResourceBarrier(1,&transition);
    list->SetPipelineState(rt.trace.Get());
    list->SetComputeRootShaderResourceView(3,rt.tlas->GetGPUVirtualAddress());
    gpu.ptr += stride;
    list->SetComputeRootDescriptorTable(4,gpu);
    list->Dispatch((s.outputWidth+7)/8,(s.outputHeight+7)/8,1);
    if (!rt.logged) {
        Log("BC2 DXR: visible geometry rays dispatched, flags %u",effects);
        rt.logged = true;
    }
    return true;
}

void ReleaseTracing() { rt = Resources{}; }
}
