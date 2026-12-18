#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <rex/graphics/d3d12/texture_override.h>

namespace {

using Microsoft::WRL::ComPtr;
using rex::graphics::TextureOverride;
using rex::graphics::TextureOverrideMip;
using rex::graphics::d3d12::PreparedTextureOverride;

bool Check(bool condition, const char* expression, int line) {
  if (!condition) {
    std::fprintf(stderr, "line %d: %s\n", line, expression);
  }
  return condition;
}

bool CheckResult(HRESULT result, const char* expression, int line) {
  if (FAILED(result)) {
    std::fprintf(stderr, "line %d: %s failed: 0x%08X\n", line, expression,
                 uint32_t(result));
    return false;
  }
  return true;
}

#define CHECK(expression)                           \
  do {                                              \
    if (!Check((expression), #expression, __LINE__)) \
      return false;                                 \
  } while (false)
#define CHECK_HR(expression)                              \
  do {                                                    \
    if (!CheckResult((expression), #expression, __LINE__)) \
      return false;                                       \
  } while (false)

struct EventHandle {
  HANDLE value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  ~EventHandle() {
    if (value) {
      CloseHandle(value);
    }
  }
};

struct GateRelease {
  ID3D12Fence* fence;
  ~GateRelease() {
    if (fence) {
      fence->Signal(1);
    }
  }
};

TextureOverride SolidTexture(uint32_t size, uint16_t base_color,
                             uint16_t mip_color) {
  TextureOverride texture;
  texture.width = size;
  texture.height = size;
  const uint32_t count = uint32_t(std::bit_width(size));
  for (uint32_t mip = 0; mip < count; ++mip) {
    TextureOverrideMip layout;
    layout.width = std::max(size >> mip, 1u);
    layout.height = layout.width;
    layout.row_bytes = std::max((layout.width + 3) / 4, 1u) * 8;
    layout.row_count = std::max((layout.height + 3) / 4, 1u);
    layout.offset = texture.blocks.size();
    const uint16_t color = mip == 0 ? base_color : mip_color;
    for (uint32_t block = 0; block < layout.row_bytes / 8 * layout.row_count;
         ++block) {
      texture.blocks.push_back(uint8_t(color));
      texture.blocks.push_back(uint8_t(color >> 8));
      texture.blocks.insert(texture.blocks.end(), 6, 0);
    }
    texture.mips.push_back(layout);
  }
  return texture;
}

void RecordUpload(ID3D12GraphicsCommandList& list,
                  const PreparedTextureOverride& prepared) {
  for (UINT mip = 0; mip < UINT(prepared.footprints.size()); ++mip) {
    D3D12_TEXTURE_COPY_LOCATION destination = {};
    destination.pResource = prepared.texture.Get();
    destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    destination.SubresourceIndex = mip;
    D3D12_TEXTURE_COPY_LOCATION source = {};
    source.pResource = prepared.upload.Get();
    source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    source.PlacedFootprint = prepared.footprints[mip];
    list.CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
  }
  D3D12_RESOURCE_BARRIER barrier = {};
  barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  barrier.Transition.pResource = prepared.texture.Get();
  barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
  barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
  barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
  list.ResourceBarrier(1, &barrier);
}

bool Near(float actual, float expected) {
  return std::abs(actual - expected) < 0.015f;
}

bool VerifySamples(const float* values, bool replacement) {
  const std::array<float, 4> expected_base =
      replacement ? std::array<float, 4>{0, 1, 0, 1}
                  : std::array<float, 4>{1, 0, 0, 1};
  const std::array<float, 4> expected_mip =
      replacement ? std::array<float, 4>{0, 0, 1, 1}
                  : std::array<float, 4>{1, 1, 0, 1};
  const float size = replacement ? 256.0f : 128.0f;
  const float levels = replacement ? 9.0f : 8.0f;
  for (size_t component = 0; component < 4; ++component) {
    CHECK(Near(values[component], expected_base[component]));
    CHECK(Near(values[4 + component], expected_mip[component]));
    CHECK(Near(values[12 + component],
               replacement ? expected_mip[component] : expected_base[component]));
  }
  CHECK(Near(values[8], size));
  CHECK(Near(values[9], size));
  CHECK(Near(values[10], levels));
  return true;
}

bool Run() {
  ComPtr<IDXGIFactory4> factory;
  CHECK_HR(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
  ComPtr<IDXGIAdapter> adapter;
  CHECK_HR(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)));
  ComPtr<ID3D12Device> device;
  CHECK_HR(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0,
                             IID_PPV_ARGS(&device)));

  TextureOverride original = SolidTexture(128, 0xF800, 0xFFE0);
  TextureOverride replacement = SolidTexture(256, 0x07E0, 0x001F);
  PreparedTextureOverride original_gpu;
  PreparedTextureOverride replacement_gpu;
  std::string error;
  CHECK(rex::graphics::d3d12::PrepareTextureOverride(
      *device.Get(), D3D12_HEAP_FLAG_NONE, original, original_gpu, error));
  CHECK(rex::graphics::d3d12::PrepareTextureOverride(
      *device.Get(), D3D12_HEAP_FLAG_NONE, replacement, replacement_gpu, error));
  TextureOverride invalid = replacement;
  invalid.blocks.pop_back();
  PreparedTextureOverride failed;
  CHECK(!rex::graphics::d3d12::PrepareTextureOverride(
      *device.Get(), D3D12_HEAP_FLAG_NONE, invalid, failed, error));
  CHECK(!error.empty() && !failed.texture && !failed.upload);

  D3D12_COMMAND_QUEUE_DESC queue_desc = {};
  queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
  ComPtr<ID3D12CommandQueue> queue;
  CHECK_HR(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue)));
  ComPtr<ID3D12CommandAllocator> allocator;
  CHECK_HR(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                          IID_PPV_ARGS(&allocator)));
  ComPtr<ID3D12GraphicsCommandList> list;
  CHECK_HR(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                     allocator.Get(), nullptr,
                                     IID_PPV_ARGS(&list)));
  ComPtr<ID3D12Fence> completion;
  ComPtr<ID3D12Fence> gate;
  CHECK_HR(device->CreateFence(0, D3D12_FENCE_FLAG_NONE,
                               IID_PPV_ARGS(&completion)));
  CHECK_HR(device->CreateFence(0, D3D12_FENCE_FLAG_NONE,
                               IID_PPV_ARGS(&gate)));
  EventHandle event;
  CHECK(event.value != nullptr);

  D3D12_DESCRIPTOR_RANGE ranges[2] = {};
  ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
  ranges[0].NumDescriptors = 2;
  ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
  ranges[1].NumDescriptors = 1;
  D3D12_ROOT_PARAMETER parameters[3] = {};
  for (size_t i = 0; i < 2; ++i) {
    parameters[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[i].DescriptorTable.NumDescriptorRanges = 1;
    parameters[i].DescriptorTable.pDescriptorRanges = &ranges[i];
    parameters[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
  }
  parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
  parameters[2].Constants.Num32BitValues = 1;
  parameters[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
  D3D12_STATIC_SAMPLER_DESC sampler = {};
  sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
  sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
  sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
  sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
  sampler.MaxLOD = D3D12_FLOAT32_MAX;
  sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
  D3D12_ROOT_SIGNATURE_DESC root_desc = {};
  root_desc.NumParameters = 3;
  root_desc.pParameters = parameters;
  root_desc.NumStaticSamplers = 1;
  root_desc.pStaticSamplers = &sampler;
  ComPtr<ID3DBlob> root_bytes;
  ComPtr<ID3DBlob> errors;
  HRESULT hr = D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1,
                                            &root_bytes, &errors);
  if (FAILED(hr) && errors) {
    std::fprintf(stderr, "%s\n", static_cast<const char*>(errors->GetBufferPointer()));
  }
  CHECK_HR(hr);
  ComPtr<ID3D12RootSignature> root;
  CHECK_HR(device->CreateRootSignature(0, root_bytes->GetBufferPointer(),
                                        root_bytes->GetBufferSize(),
                                        IID_PPV_ARGS(&root)));
  constexpr char kShader[] = R"(
Texture2DArray<float4> textures[2] : register(t0);
RWStructuredBuffer<float4> output : register(u0);
SamplerState point_sampler : register(s0);
cbuffer Constants : register(b0) { uint texture_index; }
[numthreads(4, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  float3 uv = float3(0.5, 0.5, 0.0);
  if (id.x == 0) output[0] = textures[texture_index].SampleLevel(point_sampler, uv, 0);
  if (id.x == 1) output[1] = textures[texture_index].SampleLevel(point_sampler, uv, 1);
  if (id.x == 2) {
    uint width, height, layers, levels;
    textures[texture_index].GetDimensions(0, width, height, layers, levels);
    output[2] = float4(width, height, levels, 0);
  }
  if (id.x == 3) output[3] = textures[texture_index].SampleGrad(
      point_sampler, uv, float2(1.0 / 128.0, 0), float2(0, 1.0 / 128.0));
}
)";
  ComPtr<ID3DBlob> shader;
  errors.Reset();
  hr = D3DCompile(kShader, sizeof(kShader) - 1, nullptr, nullptr, nullptr,
                  "main", "cs_5_1", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                  &shader, &errors);
  if (FAILED(hr) && errors) {
    std::fprintf(stderr, "%s\n", static_cast<const char*>(errors->GetBufferPointer()));
  }
  CHECK_HR(hr);
  D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline_desc = {};
  pipeline_desc.pRootSignature = root.Get();
  pipeline_desc.CS = {shader->GetBufferPointer(), shader->GetBufferSize()};
  ComPtr<ID3D12PipelineState> pipeline;
  CHECK_HR(device->CreateComputePipelineState(&pipeline_desc,
                                               IID_PPV_ARGS(&pipeline)));

  D3D12_RESOURCE_DESC buffer_desc = {};
  buffer_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
  buffer_desc.Width = 4 * 4 * sizeof(float);
  buffer_desc.Height = 1;
  buffer_desc.DepthOrArraySize = 1;
  buffer_desc.MipLevels = 1;
  buffer_desc.SampleDesc.Count = 1;
  buffer_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
  buffer_desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
  D3D12_HEAP_PROPERTIES heap = {};
  heap.Type = D3D12_HEAP_TYPE_DEFAULT;
  heap.CreationNodeMask = 1;
  heap.VisibleNodeMask = 1;
  ComPtr<ID3D12Resource> output;
  CHECK_HR(device->CreateCommittedResource(
      &heap, D3D12_HEAP_FLAG_NONE, &buffer_desc,
      D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr, IID_PPV_ARGS(&output)));
  heap.Type = D3D12_HEAP_TYPE_READBACK;
  buffer_desc.Flags = D3D12_RESOURCE_FLAG_NONE;
  ComPtr<ID3D12Resource> readback;
  CHECK_HR(device->CreateCommittedResource(
      &heap, D3D12_HEAP_FLAG_NONE, &buffer_desc, D3D12_RESOURCE_STATE_COPY_DEST,
      nullptr, IID_PPV_ARGS(&readback)));

  D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {};
  heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
  heap_desc.NumDescriptors = 2;
  ComPtr<ID3D12DescriptorHeap> cpu_heap;
  CHECK_HR(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&cpu_heap)));
  heap_desc.NumDescriptors = 3;
  heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
  ComPtr<ID3D12DescriptorHeap> gpu_heap;
  CHECK_HR(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&gpu_heap)));
  const UINT increment = device->GetDescriptorHandleIncrementSize(heap_desc.Type);
  const auto cpu_start = cpu_heap->GetCPUDescriptorHandleForHeapStart();
  const auto gpu_cpu_start = gpu_heap->GetCPUDescriptorHandleForHeapStart();
  const auto gpu_start = gpu_heap->GetGPUDescriptorHandleForHeapStart();
  auto cpu_handle = [increment](D3D12_CPU_DESCRIPTOR_HANDLE start, UINT index) {
    start.ptr += SIZE_T(increment) * index;
    return start;
  };
  D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
  srv.Format = DXGI_FORMAT_BC1_UNORM;
  srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
  srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
  srv.Texture2DArray.ArraySize = 1;
  srv.Texture2DArray.MipLevels = UINT(original.mips.size());
  device->CreateShaderResourceView(original_gpu.texture.Get(), &srv, cpu_handle(cpu_start, 0));
  srv.Texture2DArray.MipLevels = UINT(replacement.mips.size());
  device->CreateShaderResourceView(replacement_gpu.texture.Get(), &srv, cpu_handle(cpu_start, 1));
  device->CopyDescriptorsSimple(2, gpu_cpu_start, cpu_start, heap_desc.Type);
  D3D12_UNORDERED_ACCESS_VIEW_DESC uav = {};
  uav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
  uav.Buffer.NumElements = 4;
  uav.Buffer.StructureByteStride = 4 * sizeof(float);
  device->CreateUnorderedAccessView(output.Get(), nullptr, &uav, cpu_handle(gpu_cpu_start, 2));
  D3D12_GPU_DESCRIPTOR_HANDLE uav_gpu = gpu_start;
  uav_gpu.ptr += UINT64(increment) * 2;

  RecordUpload(*list.Get(), original_gpu);
  RecordUpload(*list.Get(), replacement_gpu);
  uint64_t submission = 0;
  auto submit_and_check = [&](uint32_t index, bool expect_replacement,
                              bool block_first) -> bool {
    list->SetPipelineState(pipeline.Get());
    list->SetComputeRootSignature(root.Get());
    ID3D12DescriptorHeap* heaps[] = {gpu_heap.Get()};
    list->SetDescriptorHeaps(1, heaps);
    list->SetComputeRootDescriptorTable(0, gpu_start);
    list->SetComputeRootDescriptorTable(1, uav_gpu);
    list->SetComputeRoot32BitConstant(2, index, 0);
    list->Dispatch(1, 1, 1);
    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = output.Get();
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    list->ResourceBarrier(1, &barrier);
    list->CopyBufferRegion(readback.Get(), 0, output.Get(), 0, 4 * 4 * sizeof(float));
    CHECK_HR(list->Close());
    if (block_first) {
      CHECK_HR(queue->Wait(gate.Get(), 1));
    }
    GateRelease release{block_first ? gate.Get() : nullptr};
    ID3D12CommandList* lists[] = {list.Get()};
    queue->ExecuteCommandLists(1, lists);
    CHECK_HR(queue->Signal(completion.Get(), ++submission));
    CHECK_HR(completion->SetEventOnCompletion(submission, event.value));
    if (block_first) {
      CHECK(completion->GetCompletedValue() == 0);
      CHECK(WaitForSingleObject(event.value, 0) == WAIT_TIMEOUT);
      original.blocks.clear();
      replacement.blocks.clear();
      CHECK_HR(gate->Signal(1));
      release.fence = nullptr;
    }
    CHECK(WaitForSingleObject(event.value, 10000) == WAIT_OBJECT_0);
    void* mapping = nullptr;
    D3D12_RANGE read_range = {0, 4 * 4 * sizeof(float)};
    CHECK_HR(readback->Map(0, &read_range, &mapping));
    CHECK(mapping != nullptr);
    const bool samples_match = VerifySamples(static_cast<const float*>(mapping), expect_replacement);
    D3D12_RANGE no_write = {0, 0};
    readback->Unmap(0, &no_write);
    CHECK(samples_match);
    CHECK_HR(allocator->Reset());
    CHECK_HR(list->Reset(allocator.Get(), nullptr));
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    list->ResourceBarrier(1, &barrier);
    return true;
  };

  CHECK(submit_and_check(0, false, true));
  device->CopyDescriptorsSimple(1, gpu_cpu_start, cpu_handle(cpu_start, 1), heap_desc.Type);
  CHECK(submit_and_check(0, true, false));
  device->CopyDescriptorsSimple(1, gpu_cpu_start, cpu_handle(cpu_start, 0), heap_desc.Type);
  CHECK(submit_and_check(0, false, false));
  CHECK(submit_and_check(1, true, false));
  CHECK(submit_and_check(0, false, false));
  CHECK_HR(list->Close());
  return true;
}

}  // namespace

int main() {
  if (!Run()) {
    return EXIT_FAILURE;
  }
  std::puts("D3D12 WARP texture override sampling checks passed.");
  return EXIT_SUCCESS;
}
