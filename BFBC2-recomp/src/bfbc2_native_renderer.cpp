// bfbc2_recomp - ReXGlue Recompiled Project

#include "bfbc2_native_renderer.h"

#include <algorithm>
#include <atomic>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/graphics/native_guest_renderer.h>
#include <rex/graphics/native_rhi.h>
#include <rex/logging.h>
#include <rex/runtime.h>

#include "bfbc2_frame_capture.h"
#include "bfbc2_native_content.h"
#include "bfbc2_static_scene.h"

REXCVAR_DEFINE_STRING(bfbc2_native_render_mode, "off", "BFBC2/Graphics",
                      "BFBC2 native renderer mode: off, diagnostic, overlay, "
                      "or static")
    .allowed({"off", "diagnostic", "overlay", "static"})
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(
    bfbc2_native_render_coverage_filter, false, "BFBC2/Graphics",
    "Draw only the static placements that the guest drew in its main-scene "
    "pass this frame, as matched by index-data signatures")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(
    bfbc2_native_render_allow_substitute_materials, false, "BFBC2/Graphics",
    "Diagnostic relaxation of static mode: render frames whose placements "
    "use the substitute material instead of yielding them, and count them "
    "as substituted")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace bfbc2 {
namespace {

constexpr char kDiagnosticShader[] = R"(
struct VertexOutput {
  float4 position : SV_Position;
  float2 uv : TEXCOORD0;
};

VertexOutput VSMain(uint vertex_id : SV_VertexID) {
  VertexOutput output;
  float2 uv = float2(float((vertex_id << 1u) & 2u), float(vertex_id & 2u));
  output.position = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
  output.uv = uv;
  return output;
}

float4 PSMain(VertexOutput input) : SV_Target0 {
  float2 cell = floor(input.uv * 16.0);
  float checker = fmod(cell.x + cell.y, 2.0);
  float vignette = saturate(1.15 - length(input.uv - 0.5));
  float3 dark = float3(0.025, 0.055, 0.11);
  float3 blue = float3(0.08, 0.46, 0.92);
  return float4(lerp(dark, blue, checker) * vignette, 1.0);
}
)";

// Material models; see StaticMaterialModel. The layered formulas are the
// albedo of the decoded guest pixel shaders, times their occlusion term,
// without lighting ("Layered material decode" in NativeRenderingPlan.md).
constexpr uint32_t kShaderModelFallback = 0;
constexpr uint32_t kShaderModelDiffuse = 1;
constexpr uint32_t kShaderModelWalkwaySnowStones = 2;
constexpr uint32_t kShaderModelStonesSnowStones = 3;
// Guest sampler slots 1-4 are bound to t0-t3.
constexpr uint32_t kStaticTextureTableSize = kStaticMaterialLayerCount;

constexpr char kStaticMeshShader[] = R"(
Texture2D<float4> layer1 : register(t0);
Texture2D<float4> layer2 : register(t1);
Texture2D<float4> layer3 : register(t2);
Texture2D<float4> layer4 : register(t3);
SamplerState layer_sampler : register(s0);

cbuffer DrawConstants : register(b0) {
  float4 model_row0;
  float4 model_row1;
  float4 model_row2;
  float4 model_row3;
  float4 view_projection_row0;
  float4 view_projection_row1;
  float4 view_projection_row2;
  float4 view_projection_row3;
};

cbuffer MaterialConstants : register(b1) {
  float3 eye_position;
  uint material_model;
  float output_alpha;
};

struct VertexInput {
  float3 position : POSITION;
  float2 uv : TEXCOORD0;
  float2 uv1 : TEXCOORD1;
};

struct VertexOutput {
  float4 position : SV_Position;
  float2 uv : TEXCOORD0;
  float3 world_position : TEXCOORD1;
  float2 uv1 : TEXCOORD2;
};

VertexOutput VSMain(VertexInput input) {
  VertexOutput output;
  float4 local = float4(input.position, 1.0);
  float4 world =
      local.x * model_row0 +
      local.y * model_row1 +
      local.z * model_row2 +
      local.w * model_row3;
  output.position =
      world.x * view_projection_row0 +
      world.y * view_projection_row1 +
      world.z * view_projection_row2 +
      world.w * view_projection_row3;
  output.uv = input.uv;
  output.uv1 = input.uv1;
  output.world_position = world.xyz;
  return output;
}

// The face normal, facing the camera. The guest interpolates vertex
// normals; the decoded meshes are flat-faced blocks, where they agree.
float3 FacingNormal(float3 p) {
  float3 n = normalize(cross(ddx(p), ddy(p)));
  return dot(n, eye_position - p) < 0.0 ? -n : n;
}

float3 SampleRgb(Texture2D<float4> layer, float2 uv) {
  return layer.Sample(layer_sampler, uv).rgb;
}

float4 PSMain(VertexOutput input) : SV_Target0 {
  if (material_model == 1u) {
    return float4(SampleRgb(layer1, input.uv), output_alpha);
  }
  if (material_model == 2u) {
    // Walkway: stone projected on the zy and xy planes, two-scale snow on
    // xz, blended by the (unclamped) normal's y.
    float3 p = input.world_position;
    float3 n = FacingNormal(p);
    float3 stone = lerp(SampleRgb(layer1, p.zy * float2(0.15, -0.15)),
                        SampleRgb(layer1, p.xy * float2(-0.3, -0.15)),
                        abs(n.z));
    float3 a = SampleRgb(layer2, p.xz * 0.09);
    float3 b = SampleRgb(layer2, p.xz * 0.4);
    float3 snow = b + 0.447 * (2.0 * a * b - b);
    float3 albedo = lerp(stone, 1.5 * snow, n.y);
    float occlusion = layer3.Sample(layer_sampler, input.uv1).r * 0.5 + 0.5;
    return float4(albedo * occlusion, output_alpha);
  }
  if (material_model == 3u) {
    // Stones: inverted stone under snow, weighted by the occlusion map's
    // red and the generic mask.
    float occlusion_map = layer3.Sample(layer_sampler, input.uv1).r;
    float weight =
        occlusion_map * layer4.Sample(layer_sampler, input.uv * 0.19).r;
    float3 albedo = lerp(1.0 - SampleRgb(layer1, input.uv),
                         1.2 * SampleRgb(layer2, input.uv * 2.0), weight);
    return float4(albedo * (occlusion_map * 0.5 + 0.5), output_alpha);
  }
  float2 cell = floor(input.uv * 8.0);
  float checker = fmod(abs(cell.x + cell.y), 2.0);
  float height_tint = saturate(input.world_position.y * 0.01 + 0.5);
  float3 low = float3(0.12, 0.20, 0.10);
  float3 high = float3(0.42, 0.52, 0.28);
  float3 color = lerp(low, high, height_tint);
  color *= lerp(0.72, 1.0, checker);
  return float4(color, output_alpha);
}
)";

bool SameAsset(const SceneAssetIdentity &left,
               const SceneAssetIdentity &right) {
  return left.package_path == right.package_path &&
         left.resource_path == right.resource_path &&
         left.resource_type == right.resource_type &&
         left.payload_identity == right.payload_identity;
}

struct GpuStaticSubset {
  std::string name;
  uint64_t vertex_offset = 0;
  uint32_t vertex_size = 0;
  uint64_t index_offset = 0;
  uint32_t index_size = 0;
  uint32_t index_count = 0;
};

struct GpuStaticTexture {
  SceneAssetIdentity identity;
  rex::graphics::nrhi::Texture *texture = nullptr;
  rex::graphics::nrhi::TextureView *view = nullptr;
};

struct StaticTextureFailure {
  SceneAssetIdentity identity;
  std::string reason;
};

struct GpuStaticMesh {
  SceneAssetIdentity identity;
  rex::graphics::nrhi::Buffer *buffer = nullptr;
  std::vector<GpuStaticSubset> subsets;
  std::array<float, 3> bounds_min{};
  std::array<float, 3> bounds_max{};
};

struct StaticDrawConstants {
  std::array<float, 16> model{};
  std::array<float, 16> view_projection{};
};

struct StaticMaterialConstants {
  std::array<float, 3> eye_position{};
  uint32_t material_model = kShaderModelFallback;
  float output_alpha = 1.0f;
};

constexpr float kOverlayAlpha = 0.5f;
constexpr float kNativeClearColor[4] = {0.015f, 0.025f, 0.04f, 1.0f};
// Strict static mode logs each change of decision up to this many times,
// and a summary of all decisions every kStaticSummaryInterval frames.
constexpr uint32_t kMaximumStaticDecisionLogs = 64;
constexpr uint64_t kStaticSummaryInterval = 300;

struct TextureUploadFootprint {
  const DecodedTextureSubresource *subresource = nullptr;
  uint64_t offset = 0;
  uint32_t row_pitch = 0;
  uint32_t row_count = 0;
  uint32_t width = 0;
  uint32_t height = 0;
};

uint64_t AlignUp(uint64_t value, uint64_t alignment) {
  return (value + alignment - 1) & ~(alignment - 1);
}

bool TextureFormat(BlockTextureFormat source,
                   rex::graphics::nrhi::Format &format,
                   uint32_t &bytes_per_block) {
  using rex::graphics::nrhi::Format;
  switch (source) {
  case BlockTextureFormat::kBC1:
    format = Format::kBC1_UNORM;
    bytes_per_block = 8;
    return true;
  case BlockTextureFormat::kBC2:
    format = Format::kBC2_UNORM;
    bytes_per_block = 16;
    return true;
  case BlockTextureFormat::kBC3:
    format = Format::kBC3_UNORM;
    bytes_per_block = 16;
    return true;
  case BlockTextureFormat::kBC5:
    return false;
  }
  return false;
}

const StaticSubsetMaterial *FindSubsetMaterial(
    const StaticSceneInstance &instance, std::string_view subset_name) {
  if (!instance.subset_materials) {
    return nullptr;
  }
  const auto material = std::find_if(
      instance.subset_materials->begin(),
      instance.subset_materials->end(),
      [&](const StaticSubsetMaterial &candidate) {
        return candidate.subset_name == subset_name;
      });
  return material == instance.subset_materials->end() ? nullptr
                                                       : &*material;
}

std::array<float, 4>
TransformRowVector(const std::array<float, 4> &value,
                   const std::array<float, 16> &matrix) {
  std::array<float, 4> result{};
  for (size_t column = 0; column < 4; ++column) {
    for (size_t row = 0; row < 4; ++row) {
      result[column] +=
          value[row] * matrix[row * 4 + column];
    }
  }
  return result;
}

static_assert(sizeof(StaticMeshVertex) == sizeof(float) * 7);
static_assert(sizeof(StaticDrawConstants) == sizeof(float) * 32);
static_assert(sizeof(StaticMaterialConstants) == sizeof(uint32_t) * 5);
static_assert(kStaticTextureTableSize <=
              rex::graphics::nrhi::kMaxTextureTableSize);

// The world-space camera position of a row-vector view matrix: the point
// it maps to the view-space origin. Zero if the rotation is singular.
std::array<float, 3> ViewEyePosition(const std::array<float, 16> &view) {
  const auto m = [&](size_t row, size_t column) {
    return view[row * 4 + column];
  };
  // eye * R + t = 0 with R the upper 3x3 and t the translation row, so
  // eye = -t * inverse(R); inverse(R) is the adjugate over the determinant.
  std::array<float, 9> adjugate{};
  for (size_t row = 0; row < 3; ++row) {
    for (size_t column = 0; column < 3; ++column) {
      const size_t r0 = (column + 1) % 3;
      const size_t r1 = (column + 2) % 3;
      const size_t c0 = (row + 1) % 3;
      const size_t c1 = (row + 2) % 3;
      adjugate[row * 3 + column] =
          m(r0, c0) * m(r1, c1) - m(r0, c1) * m(r1, c0);
    }
  }
  const float determinant = m(0, 0) * adjugate[0] + m(0, 1) * adjugate[3] +
                            m(0, 2) * adjugate[6];
  std::array<float, 3> eye{};
  if (!std::isfinite(determinant) || std::abs(determinant) < 1e-12f) {
    return eye;
  }
  for (size_t column = 0; column < 3; ++column) {
    for (size_t row = 0; row < 3; ++row) {
      eye[column] -= m(3, row) * adjugate[row * 3 + column];
    }
    eye[column] /= determinant;
  }
  return eye;
}

// Every texture a textured material samples: the decoded model's layers, or
// the diffuse texture.
template <typename Function>
void ForEachMaterialTexture(const StaticSubsetMaterial &material,
                            Function &&function) {
  if (!material.textured()) {
    return;
  }
  if (!material.decoded_layers()) {
    function(material.diffuse_texture);
    return;
  }
  for (const SceneAssetIdentity &layer : material.layer_textures) {
    if (!layer.resource_path.empty()) {
      function(layer);
    }
  }
}

} // namespace

struct NativeRenderSystem::Impl {
  std::mutex render_mutex;
  FrameCapture frame_capture;
  std::atomic<float> overlay_alpha{kOverlayAlpha};
  NativeContentStore content_store;
  rex::graphics::nrhi::Device *device = nullptr;
  rex::graphics::nrhi::BindingLayout *diagnostic_layout = nullptr;
  rex::graphics::nrhi::Shader *diagnostic_vs = nullptr;
  rex::graphics::nrhi::Shader *diagnostic_ps = nullptr;
  rex::graphics::nrhi::Pipeline *diagnostic_pipeline = nullptr;
  rex::graphics::nrhi::BindingLayout *static_layout = nullptr;
  rex::graphics::nrhi::Shader *static_vs = nullptr;
  rex::graphics::nrhi::Shader *static_ps = nullptr;
  rex::graphics::nrhi::Pipeline *static_pipeline = nullptr;
  rex::graphics::nrhi::Pipeline *overlay_pipeline = nullptr;
  rex::graphics::nrhi::Texture *depth_target = nullptr;
  rex::graphics::nrhi::Texture *fallback_texture = nullptr;
  rex::graphics::nrhi::TextureView *fallback_texture_view = nullptr;
  uint32_t depth_width = 0;
  uint32_t depth_height = 0;
  std::vector<SceneAssetIdentity> expected_mesh_identities;
  std::vector<SceneAssetIdentity> expected_texture_identities;
  std::vector<GpuStaticMesh> gpu_static_meshes;
  std::vector<GpuStaticTexture> gpu_static_textures;
  std::vector<StaticTextureFailure> static_texture_failures;
  bool diagnostic_pipeline_failed = false;
  bool static_render_failed = false;
  bool unsupported_backend_logged = false;
  bool invalid_context_logged = false;
  bool first_snapshot_logged = false;
  bool stale_snapshot_logged = false;
  bool first_frame_logged = false;
  bool static_assets_ready_logged = false;
  bool static_asset_failure_logged = false;
  bool texture_assets_terminal_logged = false;
  bool first_static_frame_logged = false;
  bool first_overlay_frame_logged = false;
  bool projection_diagnostics_logged = false;
  bool coverage_filter = false;
  bool allow_substitute_materials = false;
  size_t expected_static_meshes = 0;
  // Strict static mode decisions, one per presented frame.
  std::array<uint64_t, size_t(StaticFrameDecision::kCount)>
      static_decisions{};
  uint64_t static_frames = 0;
  // Native frames that used the substitute material under the relaxation.
  uint64_t substituted_frames = 0;
  uint64_t native_streak = 0;
  uint64_t longest_native_streak = 0;
  std::optional<StaticFrameDecision> last_static_decision;
  uint32_t static_decision_logs = 0;

  bool EnsureStaticPipeline();
  bool EnsureDepthTarget(uint32_t width, uint32_t height);
  bool EnsureFallbackTexture(rex::graphics::nrhi::Cmd *cmd);
  bool CommitStaticMeshes();
  bool CommitStaticTextures(rex::graphics::nrhi::Cmd *cmd);
  const GpuStaticMesh *
  FindGpuStaticMesh(const SceneAssetIdentity &identity) const;
  const GpuStaticTexture *
  FindGpuStaticTexture(const SceneAssetIdentity &identity) const;
  bool HasStaticTextureFailure(const SceneAssetIdentity &identity) const;
  void RecordStaticTextureFailure(const SceneAssetIdentity &identity,
                                  std::string reason);
  void DestroyGpuResources();
  // Logs content diagnostics, validates the context, and commits resources.
  // Returns nullopt when the context cannot be used at all, otherwise whether
  // the static scene of `snapshot` can be drawn this frame. Clears `snapshot`
  // when it was not published for the current command frame.
  std::optional<bool> PrepareStaticScene(
      const rex::graphics::NativeGuestOutputRenderContext &context,
      std::shared_ptr<const SceneSnapshot> &snapshot);
  // Records the static scene with the bound pipeline and render targets.
  // With covered_only, only the placements the guest drew in its main pass
  // this frame are drawn.
  void DrawStaticScene(rex::graphics::nrhi::Cmd *cmd,
                       const SceneSnapshot &snapshot, float output_alpha,
                       bool covered_only, bool &logged,
                       std::string_view mode_name, uint32_t width,
                       uint32_t height);
  // Moves the guest output to a full-output render target and back.
  static void BeginOutputPass(
      const rex::graphics::NativeGuestOutputRenderContext &context);
  static void EndOutputPass(
      const rex::graphics::NativeGuestOutputRenderContext &context);
  void RecordStaticDecision(StaticFrameDecision decision, uint64_t token,
                            bool substituted);
  // Yields while a main-pass placement's diffuse or layer texture is still
  // loading, or has failed and would be drawn with a substitute material.
  StaticFrameDecision CoveredTextureDecision(
      const SceneSnapshot &snapshot) const;
};

void NativeRenderSystem::Impl::BeginOutputPass(
    const rex::graphics::NativeGuestOutputRenderContext &context) {
  using rex::graphics::nrhi::ResourceState;
  context.cmd->ProfileRegion(rex::graphics::nrhi::ProfileStage::kMain);
  context.cmd->Barrier(context.guest_output, ResourceState::kGuestOutput,
                       ResourceState::kRenderTarget);
  context.cmd->FlushBarriers();
  context.cmd->SetViewport({0.0f, 0.0f, static_cast<float>(context.guest_output_width),
                            static_cast<float>(context.guest_output_height), 0.0f, 1.0f});
  context.cmd->SetScissor(
      {0, 0, static_cast<int32_t>(context.guest_output_width),
       static_cast<int32_t>(context.guest_output_height)});
  context.cmd->SetPrimitiveTopology(
      rex::graphics::nrhi::PrimitiveTopology::kTriangleList);
}

void NativeRenderSystem::Impl::EndOutputPass(
    const rex::graphics::NativeGuestOutputRenderContext &context) {
  using rex::graphics::nrhi::ResourceState;
  context.cmd->ProfileRegion(rex::graphics::nrhi::ProfileStage::kTail);
  context.cmd->Barrier(context.guest_output, ResourceState::kRenderTarget,
                       ResourceState::kGuestOutput);
  context.cmd->FlushBarriers();
}

void NativeRenderSystem::Impl::RecordStaticDecision(
    StaticFrameDecision decision, uint64_t token, bool substituted) {
  ++static_frames;
  ++static_decisions[size_t(decision)];
  if (substituted) {
    ++substituted_frames;
  }
  if (decision == StaticFrameDecision::kNative) {
    longest_native_streak = std::max(longest_native_streak, ++native_streak);
  } else {
    native_streak = 0;
  }
  if (decision != last_static_decision &&
      static_decision_logs < kMaximumStaticDecisionLogs) {
    ++static_decision_logs;
    REXLOG_INFO("[NativeStatic] command frame {}: {}", token,
                StaticFrameDecisionName(decision));
  }
  last_static_decision = decision;
  if (static_frames % kStaticSummaryInterval != 0) {
    return;
  }
  std::string yields;
  for (size_t reason = 1; reason < static_decisions.size(); ++reason) {
    if (static_decisions[reason] != 0) {
      fmt::format_to(std::back_inserter(yields), " {}={}",
                     StaticFrameDecisionName(StaticFrameDecision(reason)),
                     static_decisions[reason]);
    }
  }
  REXLOG_INFO(
      "[NativeStatic] command frame {}: frames={} native={} substituted={} "
      "streak={} longest_streak={} yields:{}",
      token, static_frames,
      static_decisions[size_t(StaticFrameDecision::kNative)],
      substituted_frames, native_streak, longest_native_streak,
      yields.empty() ? " none" : yields);
}

StaticFrameDecision NativeRenderSystem::Impl::CoveredTextureDecision(
    const SceneSnapshot &snapshot) const {
  StaticFrameDecision decision = StaticFrameDecision::kNative;
  for (uint32_t index : snapshot.coverage->main_instances) {
    for (const StaticSubsetMaterial &material :
         *(*snapshot.static_instances)[index].subset_materials) {
      bool failed = false;
      ForEachMaterialTexture(material, [&](const SceneAssetIdentity &texture) {
        if (FindGpuStaticTexture(texture)) {
          return;
        }
        if (HasStaticTextureFailure(texture)) {
          failed = true;
        } else {
          decision = StaticFrameDecision::kAssetsNotReady;
        }
      });
      if (failed) {
        return StaticFrameDecision::kSubstituteMaterial;
      }
    }
  }
  return decision;
}

bool NativeRenderSystem::Impl::EnsureStaticPipeline() {
  if (static_pipeline) {
    return true;
  }
  if (static_render_failed || !device) {
    return false;
  }

  rex::graphics::nrhi::BindingLayoutDesc layout_desc;
  layout_desc.param_count = 3;
  layout_desc.params[0].kind =
      rex::graphics::nrhi::BindingParamKind::kConstants;
  layout_desc.params[0].shader_register = 0;
  layout_desc.params[0].count = 32;
  layout_desc.params[0].visibility =
      rex::graphics::nrhi::Visibility::kVertex;
  layout_desc.params[1].kind =
      rex::graphics::nrhi::BindingParamKind::kConstants;
  layout_desc.params[1].shader_register = 1;
  layout_desc.params[1].count = sizeof(StaticMaterialConstants) / 4;
  layout_desc.params[1].visibility =
      rex::graphics::nrhi::Visibility::kPixel;
  layout_desc.params[2].kind =
      rex::graphics::nrhi::BindingParamKind::kTextureTable;
  layout_desc.params[2].shader_register = 0;
  layout_desc.params[2].count = kStaticTextureTableSize;
  layout_desc.params[2].visibility =
      rex::graphics::nrhi::Visibility::kPixel;
  layout_desc.static_sampler_count = 1;
  layout_desc.static_samplers[0].shader_register = 0;
  layout_desc.static_samplers[0].filter =
      rex::graphics::nrhi::Filter::kLinear;
  layout_desc.static_samplers[0].address =
      rex::graphics::nrhi::AddressMode::kWrap;
  static_layout = device->CreateBindingLayout(layout_desc);

  rex::graphics::nrhi::ShaderDesc vs_desc;
  vs_desc.stage = rex::graphics::nrhi::ShaderStage::kVertex;
  vs_desc.name = "bfbc2_static_mesh_vs";
  vs_desc.hlsl_source = kStaticMeshShader;
  vs_desc.entry_point = "VSMain";
  static_vs = device->CreateShader(vs_desc);

  rex::graphics::nrhi::ShaderDesc ps_desc;
  ps_desc.stage = rex::graphics::nrhi::ShaderStage::kPixel;
  ps_desc.name = "bfbc2_static_mesh_ps";
  ps_desc.hlsl_source = kStaticMeshShader;
  ps_desc.entry_point = "PSMain";
  static_ps = device->CreateShader(ps_desc);

  constexpr rex::graphics::nrhi::InputElementDesc kInputElements[] = {
      {"POSITION", 0, 0,
       rex::graphics::nrhi::Format::kR32G32B32_FLOAT, 0},
      {"TEXCOORD", 0, 1,
       rex::graphics::nrhi::Format::kR32G32_FLOAT,
       offsetof(StaticMeshVertex, texcoord)},
      {"TEXCOORD", 1, 2,
       rex::graphics::nrhi::Format::kR32G32_FLOAT,
       offsetof(StaticMeshVertex, texcoord1)},
  };
  if (static_layout && static_vs && static_ps) {
    rex::graphics::nrhi::GraphicsPipelineDesc pipeline_desc;
    pipeline_desc.layout = static_layout;
    pipeline_desc.vs = static_vs;
    pipeline_desc.ps = static_ps;
    pipeline_desc.input_elements = kInputElements;
    pipeline_desc.input_element_count =
        static_cast<uint32_t>(std::size(kInputElements));
    pipeline_desc.vertex_stride = sizeof(StaticMeshVertex);
    pipeline_desc.depth.test_enable = true;
    pipeline_desc.depth.write_enable = true;
    pipeline_desc.depth.func =
        rex::graphics::nrhi::CompareFunc::kLessEqual;
    pipeline_desc.cull = rex::graphics::nrhi::CullMode::kNone;
    pipeline_desc.rtv_format =
        rex::graphics::nrhi::Format::kR10G10B10A2_UNORM;
    pipeline_desc.dsv_format =
        rex::graphics::nrhi::Format::kD32_FLOAT;
    static_pipeline = device->CreateGraphicsPipeline(pipeline_desc);
    pipeline_desc.blend.enable = true;
    pipeline_desc.blend.src = rex::graphics::nrhi::BlendFactor::kSrcAlpha;
    pipeline_desc.blend.dst = rex::graphics::nrhi::BlendFactor::kInvSrcAlpha;
    pipeline_desc.blend.src_alpha = rex::graphics::nrhi::BlendFactor::kZero;
    pipeline_desc.blend.dst_alpha = rex::graphics::nrhi::BlendFactor::kOne;
    pipeline_desc.blend.write_mask = 0x7;
    overlay_pipeline = device->CreateGraphicsPipeline(pipeline_desc);
  }
  if (static_pipeline && overlay_pipeline) {
    return true;
  }

  REXLOG_ERROR(
      "BFBC2 native static-mesh pipeline creation failed; retaining "
      "diagnostic output");
  device->DestroyDeferred(static_pipeline);
  device->DestroyDeferred(overlay_pipeline);
  device->DestroyDeferred(static_vs);
  device->DestroyDeferred(static_ps);
  static_pipeline = nullptr;
  overlay_pipeline = nullptr;
  static_vs = nullptr;
  static_ps = nullptr;
  static_render_failed = true;
  return false;
}

bool NativeRenderSystem::Impl::EnsureDepthTarget(uint32_t width,
                                                 uint32_t height) {
  if (depth_target && depth_width == width && depth_height == height) {
    return true;
  }
  if (static_render_failed || !device) {
    return false;
  }
  device->DestroyDeferred(depth_target);
  depth_target = nullptr;
  depth_width = 0;
  depth_height = 0;

  rex::graphics::nrhi::TextureDesc depth_desc;
  depth_desc.width = width;
  depth_desc.height = height;
  depth_desc.format = rex::graphics::nrhi::Format::kD32_FLOAT;
  depth_desc.usage =
      rex::graphics::nrhi::kTextureUsageDepthStencil;
  depth_desc.initial_state =
      rex::graphics::nrhi::ResourceState::kDepthWrite;
  depth_desc.clear_depth = 1.0f;
  depth_target = device->CreateTexture(depth_desc);
  if (!depth_target) {
    REXLOG_ERROR(
        "BFBC2 cannot create a {}x{} native depth target; retaining "
        "diagnostic output",
        width, height);
    static_render_failed = true;
    return false;
  }
  depth_width = width;
  depth_height = height;
  return true;
}

bool NativeRenderSystem::Impl::EnsureFallbackTexture(
    rex::graphics::nrhi::Cmd *cmd) {
  if (fallback_texture && fallback_texture_view) {
    return true;
  }
  if (static_render_failed || !device || !cmd) {
    return false;
  }

  rex::graphics::nrhi::TextureDesc texture_desc;
  texture_desc.width = 1;
  texture_desc.height = 1;
  texture_desc.format =
      rex::graphics::nrhi::Format::kR8G8B8A8_UNORM;
  texture_desc.initial_state =
      rex::graphics::nrhi::ResourceState::kCopyDest;
  rex::graphics::nrhi::Texture *texture =
      device->CreateTexture(texture_desc);

  rex::graphics::nrhi::BufferDesc buffer_desc;
  buffer_desc.size = rex::graphics::nrhi::kRowPitchAlignment;
  buffer_desc.heap = rex::graphics::nrhi::HeapKind::kUpload;
  buffer_desc.bind_class =
      rex::graphics::nrhi::BufferBindClass::kCopySrc;
  rex::graphics::nrhi::Buffer *upload =
      device->CreateBuffer(buffer_desc);
  void *mapping = upload ? device->Map(upload) : nullptr;
  if (!texture || !mapping) {
    if (mapping) {
      device->Unmap(upload);
    }
    device->DestroyDeferred(upload);
    device->DestroyDeferred(texture);
    REXLOG_ERROR(
        "BFBC2 cannot allocate the native material fallback texture");
    static_render_failed = true;
    return false;
  }
  std::memset(mapping, 0,
              rex::graphics::nrhi::kRowPitchAlignment);
  std::memset(mapping, 0xFF, 4);
  device->Unmap(upload);

  rex::graphics::nrhi::TextureViewDesc view_desc;
  rex::graphics::nrhi::TextureView *view =
      device->CreateTextureView(texture, view_desc);
  if (!view) {
    device->DestroyDeferred(upload);
    device->DestroyDeferred(texture);
    REXLOG_ERROR(
        "BFBC2 cannot create the native material fallback texture view");
    static_render_failed = true;
    return false;
  }

  cmd->CopyBufferToTexture(
      texture, 0, 0, upload, 0,
      rex::graphics::nrhi::kRowPitchAlignment, 1, 1, 1);
  cmd->Barrier(texture, rex::graphics::nrhi::ResourceState::kCopyDest,
               rex::graphics::nrhi::ResourceState::kPixelShaderResource);
  device->DestroyDeferred(upload);
  fallback_texture = texture;
  fallback_texture_view = view;
  return true;
}

bool NativeRenderSystem::Impl::CommitStaticMeshes() {
  if (static_render_failed || !device) {
    return false;
  }
  for (const SceneAssetIdentity &identity : expected_mesh_identities) {
    if (FindGpuStaticMesh(identity)) {
      continue;
    }
    const NativeMeshRequest request = content_store.RequestMesh(identity);
    if (request.status != NativeContentStatus::kReady || !request.mesh) {
      if (request.status == NativeContentStatus::kQueued ||
          request.status == NativeContentStatus::kDecoding) {
        return false;
      }
      REXLOG_ERROR("BFBC2 cannot commit native mesh '{}': {}",
                   identity.resource_path, request.error);
      static_render_failed = true;
      return false;
    }

    uint64_t buffer_size = 0;
    std::vector<GpuStaticSubset> gpu_subsets;
    gpu_subsets.reserve(request.mesh->subsets.size());
    std::array<float, 3> bounds_min = {
        std::numeric_limits<float>::max(),
        std::numeric_limits<float>::max(),
        std::numeric_limits<float>::max()};
    std::array<float, 3> bounds_max = {
        std::numeric_limits<float>::lowest(),
        std::numeric_limits<float>::lowest(),
        std::numeric_limits<float>::lowest()};
    for (const StaticMeshSubset &subset : request.mesh->subsets) {
      if (subset.vertices.empty() || subset.indices.empty()) {
        continue;
      }
      for (const StaticMeshVertex &vertex : subset.vertices) {
        for (size_t axis = 0; axis < 3; ++axis) {
          bounds_min[axis] =
              std::min(bounds_min[axis], vertex.position[axis]);
          bounds_max[axis] =
              std::max(bounds_max[axis], vertex.position[axis]);
        }
      }
      const uint64_t vertex_size =
          subset.vertices.size() * sizeof(StaticMeshVertex);
      const uint64_t index_size =
          subset.indices.size() * sizeof(uint16_t);
      if (vertex_size > std::numeric_limits<uint32_t>::max() ||
          index_size > std::numeric_limits<uint32_t>::max() ||
          buffer_size >
              std::numeric_limits<uint64_t>::max() - vertex_size - 1 ||
          buffer_size + vertex_size >
              std::numeric_limits<uint64_t>::max() - index_size) {
        REXLOG_ERROR("BFBC2 native mesh '{}' exceeds RHI buffer limits",
                     identity.resource_path);
        static_render_failed = true;
        return false;
      }
      GpuStaticSubset gpu_subset;
      gpu_subset.name = subset.name;
      gpu_subset.vertex_offset = buffer_size;
      gpu_subset.vertex_size = static_cast<uint32_t>(vertex_size);
      buffer_size += vertex_size;
      buffer_size = (buffer_size + 1) & ~uint64_t(1);
      gpu_subset.index_offset = buffer_size;
      gpu_subset.index_size = static_cast<uint32_t>(index_size);
      gpu_subset.index_count =
          static_cast<uint32_t>(subset.indices.size());
      buffer_size += index_size;
      gpu_subsets.push_back(gpu_subset);
    }
    if (gpu_subsets.empty()) {
      REXLOG_ERROR("BFBC2 native mesh '{}' has no drawable subsets",
                   identity.resource_path);
      static_render_failed = true;
      return false;
    }

    rex::graphics::nrhi::BufferDesc buffer_desc;
    buffer_desc.size = buffer_size;
    buffer_desc.heap = rex::graphics::nrhi::HeapKind::kUpload;
    buffer_desc.bind_class =
        rex::graphics::nrhi::BufferBindClass::kVertexIndex;
    rex::graphics::nrhi::Buffer *buffer =
        device->CreateBuffer(buffer_desc);
    void *mapping = buffer ? device->Map(buffer) : nullptr;
    if (!mapping) {
      device->DestroyDeferred(buffer);
      REXLOG_ERROR("BFBC2 cannot allocate native mesh buffer for '{}'",
                   identity.resource_path);
      static_render_failed = true;
      return false;
    }

    size_t drawable_subset = 0;
    auto *bytes = static_cast<uint8_t *>(mapping);
    for (const StaticMeshSubset &subset : request.mesh->subsets) {
      if (subset.vertices.empty() || subset.indices.empty()) {
        continue;
      }
      const GpuStaticSubset &gpu_subset =
          gpu_subsets[drawable_subset++];
      std::memcpy(bytes + gpu_subset.vertex_offset,
                  subset.vertices.data(), gpu_subset.vertex_size);
      std::memcpy(bytes + gpu_subset.index_offset,
                  subset.indices.data(), gpu_subset.index_size);
    }
    device->Unmap(buffer);

    GpuStaticMesh gpu_mesh;
    gpu_mesh.identity = identity;
    gpu_mesh.buffer = buffer;
    gpu_mesh.subsets = std::move(gpu_subsets);
    gpu_mesh.bounds_min = bounds_min;
    gpu_mesh.bounds_max = bounds_max;
    gpu_static_meshes.push_back(std::move(gpu_mesh));
  }
  return gpu_static_meshes.size() == expected_mesh_identities.size();
}

const GpuStaticMesh *NativeRenderSystem::Impl::FindGpuStaticMesh(
    const SceneAssetIdentity &identity) const {
  const auto iterator =
      std::find_if(gpu_static_meshes.begin(), gpu_static_meshes.end(),
                   [&](const GpuStaticMesh &mesh) {
                     return SameAsset(mesh.identity, identity);
                   });
  return iterator == gpu_static_meshes.end() ? nullptr : &*iterator;
}

const GpuStaticTexture *NativeRenderSystem::Impl::FindGpuStaticTexture(
    const SceneAssetIdentity &identity) const {
  const auto iterator =
      std::find_if(gpu_static_textures.begin(),
                   gpu_static_textures.end(),
                   [&](const GpuStaticTexture &texture) {
                     return SameAsset(texture.identity, identity);
                   });
  return iterator == gpu_static_textures.end() ? nullptr : &*iterator;
}

bool NativeRenderSystem::Impl::HasStaticTextureFailure(
    const SceneAssetIdentity &identity) const {
  return std::any_of(
      static_texture_failures.begin(), static_texture_failures.end(),
      [&](const StaticTextureFailure &failure) {
        return SameAsset(failure.identity, identity);
      });
}

void NativeRenderSystem::Impl::RecordStaticTextureFailure(
    const SceneAssetIdentity &identity, std::string reason) {
  if (HasStaticTextureFailure(identity)) {
    return;
  }
  REXLOG_WARN("BFBC2 native texture '{}' uses diagnostic fallback: {}",
              identity.resource_path, reason);
  static_texture_failures.push_back({identity, std::move(reason)});
}

bool NativeRenderSystem::Impl::CommitStaticTextures(
    rex::graphics::nrhi::Cmd *cmd) {
  if (static_render_failed || !device || !cmd) {
    return false;
  }

  for (const SceneAssetIdentity &identity :
       expected_texture_identities) {
    if (FindGpuStaticTexture(identity) ||
        HasStaticTextureFailure(identity)) {
      continue;
    }
    const NativeTextureRequest request =
        content_store.RequestTexture(identity);
    if (request.status == NativeContentStatus::kQueued ||
        request.status == NativeContentStatus::kDecoding ||
        request.status == NativeContentStatus::kQueueFull) {
      continue;
    }
    if (request.status != NativeContentStatus::kReady ||
        !request.texture) {
      RecordStaticTextureFailure(
          identity, request.error.empty()
                        ? "decoded content is unavailable"
                        : request.error);
      continue;
    }

    rex::graphics::nrhi::Format format =
        rex::graphics::nrhi::Format::kUnknown;
    uint32_t bytes_per_block = 0;
    if (!TextureFormat(request.texture->format, format,
                       bytes_per_block)) {
      RecordStaticTextureFailure(
          identity,
          "the selected diffuse candidate is not BC1, BC2, or BC3");
      continue;
    }
    if (request.texture->width == 0 ||
        request.texture->height == 0 ||
        request.texture->mip_count == 0 ||
        request.texture->array_size != 1 ||
        request.texture->subresources.size() !=
            request.texture->mip_count) {
      RecordStaticTextureFailure(
          identity,
          "decoded texture dimensions or 2D subresources are invalid");
      continue;
    }

    std::vector<TextureUploadFootprint> footprints;
    footprints.reserve(request.texture->subresources.size());
    std::vector<bool> seen_mips(request.texture->mip_count);
    uint64_t upload_size = 0;
    bool valid = true;
    std::string invalid_reason;
    for (const DecodedTextureSubresource &subresource :
         request.texture->subresources) {
      if (subresource.array_slice != 0 ||
          subresource.mip_level >= request.texture->mip_count ||
          seen_mips[subresource.mip_level]) {
        valid = false;
        invalid_reason =
            "decoded texture has duplicate or invalid subresources";
        break;
      }
      seen_mips[subresource.mip_level] = true;
      const uint32_t expected_width =
          std::max(request.texture->width >>
                       subresource.mip_level,
                   1u);
      const uint32_t expected_height =
          std::max(request.texture->height >>
                       subresource.mip_level,
                   1u);
      const uint32_t block_columns =
          std::max((expected_width + 3) / 4, 1u);
      const uint32_t block_rows =
          std::max((expected_height + 3) / 4, 1u);
      const uint64_t tight_row_pitch =
          uint64_t(block_columns) * bytes_per_block;
      const uint64_t expected_bytes =
          uint64_t(subresource.row_pitch) * block_rows;
      if (subresource.width != expected_width ||
          subresource.height != expected_height ||
          subresource.row_pitch < tight_row_pitch ||
          expected_bytes != subresource.blocks.size()) {
        valid = false;
        invalid_reason =
            "decoded texture subresource layout is inconsistent";
        break;
      }

      if (upload_size >
          std::numeric_limits<uint64_t>::max() -
              (rex::graphics::nrhi::kTexturePlacementAlignment - 1)) {
        valid = false;
        invalid_reason = "texture upload offsets overflow";
        break;
      }
      const uint64_t offset = AlignUp(
          upload_size,
          rex::graphics::nrhi::kTexturePlacementAlignment);
      const uint64_t aligned_row_pitch =
          AlignUp(subresource.row_pitch,
                  rex::graphics::nrhi::kRowPitchAlignment);
      const uint64_t footprint_size =
          aligned_row_pitch * block_rows;
      if (aligned_row_pitch >
              std::numeric_limits<uint32_t>::max() ||
          footprint_size >
              std::numeric_limits<uint64_t>::max() - offset) {
        valid = false;
        invalid_reason = "texture upload footprint overflows";
        break;
      }
      TextureUploadFootprint footprint;
      footprint.subresource = &subresource;
      footprint.offset = offset;
      footprint.row_pitch =
          static_cast<uint32_t>(aligned_row_pitch);
      footprint.row_count = block_rows;
      footprint.width = std::max((expected_width + 3) & ~3u, 4u);
      footprint.height =
          std::max((expected_height + 3) & ~3u, 4u);
      footprints.push_back(footprint);
      upload_size = offset + footprint_size;
    }
    if (!valid ||
        !std::all_of(seen_mips.begin(), seen_mips.end(),
                     [](bool seen) { return seen; }) ||
        upload_size == 0 ||
        upload_size > std::numeric_limits<size_t>::max()) {
      RecordStaticTextureFailure(
          identity, invalid_reason.empty()
                        ? "decoded texture mip chain is incomplete"
                        : invalid_reason);
      continue;
    }

    rex::graphics::nrhi::TextureDesc texture_desc;
    texture_desc.width = request.texture->width;
    texture_desc.height = request.texture->height;
    texture_desc.mip_levels = request.texture->mip_count;
    texture_desc.format = format;
    texture_desc.initial_state =
        rex::graphics::nrhi::ResourceState::kCopyDest;
    rex::graphics::nrhi::Texture *texture =
        device->CreateTexture(texture_desc);

    rex::graphics::nrhi::BufferDesc buffer_desc;
    buffer_desc.size = upload_size;
    buffer_desc.heap = rex::graphics::nrhi::HeapKind::kUpload;
    buffer_desc.bind_class =
        rex::graphics::nrhi::BufferBindClass::kCopySrc;
    rex::graphics::nrhi::Buffer *upload =
        device->CreateBuffer(buffer_desc);
    void *mapping = upload ? device->Map(upload) : nullptr;
    if (!texture || !mapping) {
      if (mapping) {
        device->Unmap(upload);
      }
      device->DestroyDeferred(upload);
      device->DestroyDeferred(texture);
      RecordStaticTextureFailure(
          identity, "GPU texture or staging allocation failed");
      continue;
    }

    auto *upload_bytes = static_cast<uint8_t *>(mapping);
    for (const TextureUploadFootprint &footprint : footprints) {
      const DecodedTextureSubresource &subresource =
          *footprint.subresource;
      for (uint32_t row = 0; row < footprint.row_count; ++row) {
        uint8_t *destination =
            upload_bytes + static_cast<size_t>(footprint.offset) +
            size_t(row) * footprint.row_pitch;
        std::memcpy(
            destination,
            subresource.blocks.data() +
                size_t(row) * subresource.row_pitch,
            subresource.row_pitch);
      }
    }
    device->Unmap(upload);

    rex::graphics::nrhi::TextureViewDesc view_desc;
    view_desc.mip_levels = request.texture->mip_count;
    rex::graphics::nrhi::TextureView *view =
        device->CreateTextureView(texture, view_desc);
    if (!view) {
      device->DestroyDeferred(upload);
      device->DestroyDeferred(texture);
      RecordStaticTextureFailure(identity,
                                 "GPU texture view creation failed");
      continue;
    }

    for (const TextureUploadFootprint &footprint : footprints) {
      cmd->CopyBufferToTexture(
          texture, footprint.subresource->mip_level, 0, upload,
          footprint.offset, footprint.row_pitch, footprint.width,
          footprint.height, 1);
    }
    cmd->Barrier(texture,
                 rex::graphics::nrhi::ResourceState::kCopyDest,
                 rex::graphics::nrhi::ResourceState::kPixelShaderResource);
    device->DestroyDeferred(upload);
    gpu_static_textures.push_back({identity, texture, view});
  }

  if (!texture_assets_terminal_logged &&
      gpu_static_textures.size() + static_texture_failures.size() ==
          expected_texture_identities.size()) {
    REXLOG_INFO(
        "BFBC2 native materials prepared {} GPU textures with {} "
        "texture fallbacks",
        gpu_static_textures.size(), static_texture_failures.size());
    texture_assets_terminal_logged = true;
  }
  return true;
}

void NativeRenderSystem::Impl::DestroyGpuResources() {
  if (!device) {
    return;
  }
  for (GpuStaticMesh &mesh : gpu_static_meshes) {
    device->DestroyDeferred(mesh.buffer);
  }
  gpu_static_meshes.clear();
  for (GpuStaticTexture &texture : gpu_static_textures) {
    device->DestroyDeferred(texture.view);
    device->DestroyDeferred(texture.texture);
  }
  gpu_static_textures.clear();
  static_texture_failures.clear();
  device->DestroyDeferred(fallback_texture_view);
  device->DestroyDeferred(fallback_texture);
  device->DestroyDeferred(depth_target);
  device->DestroyDeferred(static_pipeline);
  device->DestroyDeferred(overlay_pipeline);
  device->DestroyDeferred(static_vs);
  device->DestroyDeferred(static_ps);
  depth_target = nullptr;
  static_pipeline = nullptr;
  overlay_pipeline = nullptr;
  static_vs = nullptr;
  static_ps = nullptr;
  static_layout = nullptr;
  fallback_texture_view = nullptr;
  fallback_texture = nullptr;
  depth_width = 0;
  depth_height = 0;
}

std::optional<bool> NativeRenderSystem::Impl::PrepareStaticScene(
    const rex::graphics::NativeGuestOutputRenderContext &context,
    std::shared_ptr<const SceneSnapshot> &snapshot) {
  if (snapshot && !first_snapshot_logged) {
    REXLOG_INFO(
        "BFBC2 native renderer observed command frame token {} "
        "(guest token {})",
        snapshot->frame_token, snapshot->guest_frame_token);
    first_snapshot_logged = true;
  }
  // The snapshot is published by the command swap that precedes this
  // callback on the same thread; anything else belongs to another frame.
  if (snapshot &&
      snapshot->frame_token != frame_capture.command_frame_token()) {
    if (!stale_snapshot_logged) {
      REXLOG_WARN(
          "BFBC2 native renderer ignored stale snapshot token {} "
          "at command frame token {}",
          snapshot->frame_token, frame_capture.command_frame_token());
      stale_snapshot_logged = true;
    }
    snapshot.reset();
  }
  for (const std::string &diagnostic :
       content_store.DrainDiagnostics()) {
    REXLOG_WARN("BFBC2 native content: {}", diagnostic);
  }
  size_t ready_meshes = 0;
  size_t failed_meshes = 0;
  for (const SceneAssetIdentity &identity :
       expected_mesh_identities) {
    const NativeMeshRequest request =
        content_store.RequestMesh(identity);
    if (request.status == NativeContentStatus::kReady && request.mesh) {
      ++ready_meshes;
    } else if (request.status != NativeContentStatus::kQueued &&
               request.status != NativeContentStatus::kDecoding) {
      ++failed_meshes;
    }
  }
  if (!static_asset_failure_logged && failed_meshes != 0) {
    REXLOG_ERROR(
        "BFBC2 native static meshes failed validation ({} of {}); "
        "static rendering will yield to emulation",
        failed_meshes, expected_mesh_identities.size());
    static_asset_failure_logged = true;
    static_render_failed = true;
  } else if (!static_assets_ready_logged &&
             ready_meshes == expected_static_meshes) {
    REXLOG_INFO("BFBC2 native content prepared {} static meshes",
                ready_meshes);
    static_assets_ready_logged = true;
  }
  if (!context.device || !context.cmd || !context.guest_output ||
      context.guest_output_width == 0 || context.guest_output_height == 0 ||
      context.guest_output_width >
          static_cast<uint32_t>(std::numeric_limits<int32_t>::max()) ||
      context.guest_output_height >
          static_cast<uint32_t>(std::numeric_limits<int32_t>::max())) {
    if (!invalid_context_logged) {
      REXLOG_ERROR("BFBC2 native renderer received an invalid output context");
      invalid_context_logged = true;
    }
    return std::nullopt;
  }

  if (context.backend != rex::graphics::NativeGuestOutputBackend::kD3D12) {
    if (!unsupported_backend_logged) {
      REXLOG_WARN("BFBC2 native renderer currently supports D3D12 only");
      unsupported_backend_logged = true;
    }
    return std::nullopt;
  }

  if (device && device != context.device) {
    REXLOG_ERROR("BFBC2 native renderer cannot switch RHI devices at runtime");
    return std::nullopt;
  }
  device = context.device;
  context.cmd->ProfileRegion(
      rex::graphics::nrhi::ProfileStage::kCommit);

  bool render_static_scene = false;
  if (snapshot && snapshot->complete() &&
      !static_render_failed) {
    render_static_scene =
        EnsureStaticPipeline() &&
        CommitStaticMeshes() &&
        EnsureFallbackTexture(context.cmd) &&
        CommitStaticTextures(context.cmd) &&
        EnsureDepthTarget(context.guest_output_width,
                                 context.guest_output_height);
    if (render_static_scene) {
      const bool scene_consistent =
          std::all_of(
              snapshot->static_instances->begin(),
              snapshot->static_instances->end(),
              [&](const StaticSceneInstance &instance) {
                const GpuStaticMesh *mesh =
                    FindGpuStaticMesh(instance.mesh);
                return mesh && instance.subset_materials &&
                       std::all_of(
                           mesh->subsets.begin(), mesh->subsets.end(),
                           [&](const GpuStaticSubset &subset) {
                             return FindSubsetMaterial(instance,
                                                       subset.name) !=
                                    nullptr;
                           });
              });
      if (!scene_consistent) {
        REXLOG_ERROR(
            "BFBC2 native static scene has an uncommitted mesh or "
            "unclassified subset");
        static_render_failed = true;
        render_static_scene = false;
      }
    }
  }
  return render_static_scene;
}

void NativeRenderSystem::Impl::DrawStaticScene(
    rex::graphics::nrhi::Cmd *cmd, const SceneSnapshot &snapshot,
    float output_alpha, bool covered_only, bool &logged,
    std::string_view mode_name, uint32_t width, uint32_t height) {
  if (!projection_diagnostics_logged) {
    size_t positive_w_count = 0;
    size_t visible_center_count = 0;
    for (const StaticSceneInstance &instance :
         *snapshot.static_instances) {
      const GpuStaticMesh *mesh =
          FindGpuStaticMesh(instance.mesh);
      const std::array<float, 4> local_center = {
          (mesh->bounds_min[0] + mesh->bounds_max[0]) * 0.5f,
          (mesh->bounds_min[1] + mesh->bounds_max[1]) * 0.5f,
          (mesh->bounds_min[2] + mesh->bounds_max[2]) * 0.5f,
          1.0f};
      const auto world =
          TransformRowVector(local_center, instance.transform);
      const auto clip = TransformRowVector(
          world, snapshot.camera->view_projection);
      if (std::isfinite(clip[3]) && clip[3] > 0.0f) {
        ++positive_w_count;
        const float ndc_x = clip[0] / clip[3];
        const float ndc_y = clip[1] / clip[3];
        const float ndc_z = clip[2] / clip[3];
        if (std::abs(ndc_x) <= 1.0f &&
            std::abs(ndc_y) <= 1.0f &&
            ndc_z >= 0.0f && ndc_z <= 1.0f) {
          ++visible_center_count;
        }
      }
    }
    REXLOG_INFO(
        "BFBC2 static projection census: {}/{} instance centers "
        "have positive W, {}/{} lie in the D3D clip volume",
        positive_w_count, snapshot.static_instances->size(),
        visible_center_count, snapshot.static_instances->size());
    projection_diagnostics_logged = true;
  }

  // A frame without coverage draws none.
  static const std::vector<uint32_t> kNoInstances;
  const std::vector<uint32_t> *filter = nullptr;
  if (covered_only) {
    filter = snapshot.coverage ? &snapshot.coverage->main_instances
                               : &kNoInstances;
  }
  const size_t instance_count =
      filter ? filter->size() : snapshot.static_instances->size();
  size_t draw_count = 0;
  size_t textured_draw_count = 0;
  size_t decoded_draw_count = 0;
  size_t fallback_draw_count = 0;
  const std::array<float, 3> eye_position =
      ViewEyePosition(snapshot.camera->view);
  size_t depth_only_subset_count = 0;
  for (size_t position = 0; position < instance_count; ++position) {
    const StaticSceneInstance &instance =
        (*snapshot.static_instances)[filter ? (*filter)[position]
                                            : position];
    const GpuStaticMesh *mesh =
        FindGpuStaticMesh(instance.mesh);
    StaticDrawConstants constants;
    constants.model = instance.transform;
    constants.view_projection =
        snapshot.camera->view_projection;
    cmd->SetRootConstants(0, 32, &constants, 0);
    for (const GpuStaticSubset &subset : mesh->subsets) {
      const StaticSubsetMaterial *material =
          FindSubsetMaterial(instance, subset.name);
      if (material->fallback_reason ==
          StaticMaterialFallbackReason::kDepthOnlySubset) {
        ++depth_only_subset_count;
        continue;
      }
      StaticMaterialConstants material_constants;
      material_constants.eye_position = eye_position;
      material_constants.output_alpha = output_alpha;
      std::array<rex::graphics::nrhi::TextureView *, kStaticTextureTableSize>
          views;
      views.fill(fallback_texture_view);
      // A decoded model draws only with all its layers; otherwise the base
      // layer is drawn, as for an undecoded layered material.
      bool layers_resident = material->decoded_layers();
      for (size_t slot = 0; layers_resident && slot < views.size(); ++slot) {
        const SceneAssetIdentity &layer = material->layer_textures[slot];
        if (layer.resource_path.empty()) {
          continue;
        }
        const GpuStaticTexture *texture = FindGpuStaticTexture(layer);
        layers_resident = texture != nullptr;
        if (texture) {
          views[slot] = texture->view;
        }
      }
      const GpuStaticTexture *texture = nullptr;
      if (layers_resident) {
        material_constants.material_model =
            material->model == StaticMaterialModel::kWalkwaySnowStones
                ? kShaderModelWalkwaySnowStones
                : kShaderModelStonesSnowStones;
      } else {
        views.fill(fallback_texture_view);
        texture = material->textured()
                      ? FindGpuStaticTexture(material->diffuse_texture)
                      : nullptr;
        if (texture) {
          views[0] = texture->view;
          material_constants.material_model = kShaderModelDiffuse;
        }
      }
      cmd->SetRootConstants(1, sizeof(material_constants) / 4,
                            &material_constants, 0);
      cmd->SetTextures(2, views.data(), uint32_t(views.size()));
      cmd->SetVertexBuffer(
          mesh->buffer, subset.vertex_offset,
          subset.vertex_size, sizeof(StaticMeshVertex));
      cmd->SetIndexBuffer(
          mesh->buffer, subset.index_offset,
          subset.index_size);
      cmd->DrawIndexed(subset.index_count, 0, 0);
      ++draw_count;
      if (layers_resident) {
        ++decoded_draw_count;
      } else if (texture) {
        ++textured_draw_count;
      } else {
        ++fallback_draw_count;
      }
    }
  }
  if (!logged && (!filter || instance_count != 0)) {
    REXLOG_INFO(
        "BFBC2 {} rendered {} native static instances in {} draws "
        "({} decoded layered, {} textured, {} fallback, {} depth-only "
        "subsets skipped) "
        "using {} GPU meshes at {}x{} for command frame {}{}",
        mode_name, instance_count, draw_count, decoded_draw_count,
        textured_draw_count, fallback_draw_count,
        depth_only_subset_count, gpu_static_meshes.size(), width, height,
        snapshot.frame_token,
        filter ? fmt::format(" (coverage filter, {} placed)",
                             snapshot.static_instances->size())
               : std::string());
    logged = true;
  }
}

NativeRenderSystem::NativeRenderSystem() : impl_(std::make_unique<Impl>()) {}

NativeRenderSystem::~NativeRenderSystem() { Shutdown(); }

bool NativeRenderSystem::Start(rex::Runtime &runtime,
                               const EffectivePackageView &package_view) {
  if (started_) {
    return true;
  }
  started_ = true;

  const std::string configured_mode = REXCVAR_GET(bfbc2_native_render_mode);
  const auto parsed_mode = ParseNativeRenderMode(configured_mode);
  if (!parsed_mode) {
    REXLOG_ERROR("Unsupported BFBC2 native renderer mode '{}'", configured_mode);
    return false;
  }
  mode_ = *parsed_mode;
  if (mode_ == NativeRenderMode::kOff) {
    return true;
  }

  if (!rex::cvar::SetFlagByName("native_render_suppress_emulated_draws", "false")) {
    REXLOG_ERROR("Cannot disable emulated-draw suppression for BFBC2 native diagnostics");
    return false;
  }
  if (!impl_->frame_capture.Start(runtime)) {
    REXLOG_ERROR("Cannot start BFBC2 scene frame capture");
    return false;
  }
  impl_->frame_capture.collector().SetContentRevision(package_view.revision);
  std::string content_error;
  if (!impl_->content_store.Start(
          package_view,
          runtime.cache_root() / "bfbc2_native_content_v1",
          content_error)) {
    REXLOG_ERROR("Cannot start BFBC2 native content store: {}",
                 content_error);
    impl_->frame_capture.Shutdown();
    return false;
  }
  std::vector<StaticSceneInstance> static_instances;
  StaticSceneLoadStats static_stats;
  std::string static_error;
  if (!LoadStaticScene(package_view, static_instances, static_stats,
                       static_error)) {
    REXLOG_ERROR("Cannot load BFBC2 static scene: {}", static_error);
    impl_->content_store.Shutdown();
    impl_->frame_capture.Shutdown();
    return false;
  }
  if (!impl_->frame_capture.collector().SetStaticInstances(
          static_instances)) {
    REXLOG_ERROR("BFBC2 static scene exceeds the snapshot instance limit");
    impl_->content_store.Shutdown();
    impl_->frame_capture.Shutdown();
    return false;
  }
  auto coverage_index =
      std::make_shared<const StaticCoverageIndex>(static_instances);
  REXLOG_INFO(
      "BFBC2 draw coverage indexed {} subset signatures for {} placements; "
      "{} are shared with other meshes among {} scanned ({} unparsed)",
      coverage_index->signature_count(), coverage_index->instance_count(),
      static_stats.shared_signature_count, static_stats.scanned_mesh_count,
      static_stats.unparsed_mesh_count);
  impl_->frame_capture.SetCoverageIndex(std::move(coverage_index));
  impl_->coverage_filter = REXCVAR_GET(bfbc2_native_render_coverage_filter);
  if (impl_->coverage_filter) {
    REXLOG_INFO("BFBC2 native renderer draws only guest-covered placements");
  }
  impl_->allow_substitute_materials =
      REXCVAR_GET(bfbc2_native_render_allow_substitute_materials);
  if (impl_->allow_substitute_materials &&
      mode_ == NativeRenderMode::kStatic) {
    REXLOG_WARN(
        "BFBC2 static mode renders substitute materials instead of "
        "yielding (diagnostic relaxation)");
  }
  impl_->expected_static_meshes = static_stats.unique_mesh_count;
  for (const StaticSceneInstance &instance : static_instances) {
    if (!instance.subset_materials) {
      REXLOG_ERROR(
          "BFBC2 static scene contains an unclassified material table for "
          "'{}'",
          instance.mesh.resource_path);
      impl_->content_store.Shutdown();
      impl_->frame_capture.Shutdown();
      return false;
    }
    if (std::none_of(
            impl_->expected_mesh_identities.begin(),
            impl_->expected_mesh_identities.end(),
            [&](const SceneAssetIdentity &identity) {
              return SameAsset(identity, instance.mesh);
            })) {
      impl_->expected_mesh_identities.push_back(instance.mesh);
    }
    for (const StaticSubsetMaterial &material :
         *instance.subset_materials) {
      if (!material.textured()) {
        continue;
      }
      // The diffuse texture is the base layer that a decoded model falls
      // back to in the relaxed modes, so it is loaded as well.
      std::vector<const SceneAssetIdentity *> textures{
          &material.diffuse_texture};
      ForEachMaterialTexture(material, [&](const SceneAssetIdentity &layer) {
        textures.push_back(&layer);
      });
      for (const SceneAssetIdentity *texture : textures) {
        if (texture->package_path.empty() ||
            texture->resource_path.empty()) {
          REXLOG_ERROR(
              "BFBC2 static scene classified subset '{}' as textured "
              "without a complete texture identity",
              material.subset_name);
          impl_->content_store.Shutdown();
          impl_->frame_capture.Shutdown();
          return false;
        }
        if (std::none_of(impl_->expected_texture_identities.begin(),
                         impl_->expected_texture_identities.end(),
                         [&](const SceneAssetIdentity &identity) {
                           return SameAsset(identity, *texture);
                         })) {
          impl_->expected_texture_identities.push_back(*texture);
        }
      }
    }
  }
  if (impl_->expected_mesh_identities.size() !=
      impl_->expected_static_meshes) {
    REXLOG_ERROR(
        "BFBC2 static-scene mesh identity count changed during startup "
        "({} expected, {} found)",
        impl_->expected_static_meshes,
        impl_->expected_mesh_identities.size());
    impl_->content_store.Shutdown();
    impl_->frame_capture.Shutdown();
    return false;
  }
  for (const SceneAssetIdentity &identity :
       impl_->expected_mesh_identities) {
    const NativeMeshRequest request =
        impl_->content_store.RequestMesh(identity);
    if (request.status == NativeContentStatus::kFailed ||
        request.status == NativeContentStatus::kQueueFull ||
        request.status == NativeContentStatus::kStopped) {
      REXLOG_ERROR("Cannot queue BFBC2 static mesh '{}': {}",
                   identity.resource_path, request.error);
      impl_->content_store.Shutdown();
      impl_->frame_capture.Shutdown();
      return false;
    }
  }
  for (const SceneAssetIdentity &identity :
       impl_->expected_texture_identities) {
    const NativeTextureRequest request =
        impl_->content_store.RequestTexture(identity);
    if (request.status == NativeContentStatus::kFailed ||
        request.status == NativeContentStatus::kStopped) {
      impl_->RecordStaticTextureFailure(identity, request.error);
    } else if (request.status == NativeContentStatus::kQueueFull) {
      REXLOG_WARN(
          "BFBC2 native texture queue is temporarily full for '{}'; "
          "the render thread will retry",
          identity.resource_path);
    }
  }
  REXLOG_INFO(
      "BFBC2 static scene loaded {}/{} instances from {} groups using {} "
      "rigid meshes ({} unresolved placements, {} unsupported meshes); "
      "classified {}/{} unique color subsets ({} layered, {} decoded) for "
      "{} textures",
      static_stats.loaded_instance_count, static_stats.source_instance_count,
      static_stats.group_count, static_stats.unique_mesh_count,
      static_stats.unresolved_blueprint_count,
      static_stats.unsupported_mesh_count,
      static_stats.textured_material_count,
      static_stats.material_binding_count,
      static_stats.layered_material_count,
      static_stats.decoded_layered_material_count,
      impl_->expected_texture_identities.size());
  for (size_t reason = 1;
       reason < static_cast<size_t>(
                    StaticMaterialFallbackReason::kCount);
       ++reason) {
    if (static_stats.material_fallback_counts[reason] != 0) {
      REXLOG_INFO(
          "BFBC2 static material fallback {}: {} unique subsets",
          StaticMaterialFallbackReasonName(
              static_cast<StaticMaterialFallbackReason>(reason)),
          static_stats.material_fallback_counts[reason]);
    }
  }
  for (const std::string &diagnostic :
       static_stats.material_diagnostics) {
    REXLOG_WARN("BFBC2 static material: {}", diagnostic);
  }

  if (mode_ == NativeRenderMode::kOverlay) {
    rex::graphics::SetNativeGuestOutputPostProcessor(
        &NativeRenderSystem::OverlayThunk, this);
    rex::graphics::RequestNativeGuestOutputPostProcess(true);
  } else {
    rex::graphics::SetNativeGuestOutputRenderer(
        &NativeRenderSystem::RenderThunk, this);
  }
  registered_ = true;
  REXLOG_INFO("BFBC2 native renderer mode '{}' registered with emulated draws preserved",
              NativeRenderModeName(mode_));
  return true;
}

bool NativeRenderSystem::OnPostLaunchModule() {
  if (mode_ == NativeRenderMode::kOff) {
    return true;
  }
  return impl_->frame_capture.OnPostLaunchModule();
}

void NativeRenderSystem::Shutdown() {
  if (!started_) {
    return;
  }

  if (registered_) {
    // Keep user_data valid while atomically removing the callback. A callback
    // that already loaded it may still be running on the command-processor
    // thread.
    if (mode_ == NativeRenderMode::kOverlay) {
      rex::graphics::RequestNativeGuestOutputPostProcess(false);
      rex::graphics::SetNativeGuestOutputPostProcessor(nullptr, this);
    } else {
      rex::graphics::SetNativeGuestOutputRenderer(nullptr, this);
    }
  }
  {
    // Waits for an in-flight callback and makes any later one yield before
    // it touches the capture, content store, or GPU state below.
    std::lock_guard<std::mutex> lock(impl_->render_mutex);
    mode_ = NativeRenderMode::kOff;
  }
  impl_->frame_capture.Shutdown();
  impl_->content_store.Shutdown();

  {
    std::lock_guard<std::mutex> lock(impl_->render_mutex);
    if (impl_->device) {
      impl_->DestroyGpuResources();
      impl_->device->DestroyDeferred(impl_->diagnostic_pipeline);
      impl_->device->DestroyDeferred(impl_->diagnostic_vs);
      impl_->device->DestroyDeferred(impl_->diagnostic_ps);
    }
    impl_->diagnostic_pipeline = nullptr;
    impl_->diagnostic_vs = nullptr;
    impl_->diagnostic_ps = nullptr;
    impl_->diagnostic_layout = nullptr;
    impl_->device = nullptr;
    impl_->expected_mesh_identities.clear();
    impl_->expected_texture_identities.clear();
    impl_->static_texture_failures.clear();
    impl_->texture_assets_terminal_logged = false;
    impl_->expected_static_meshes = 0;
  }

  if (registered_) {
    rex::graphics::SetNativeGuestOutputRenderer(nullptr, nullptr);
    rex::graphics::SetNativeGuestOutputPostProcessor(nullptr, nullptr);
  }
  registered_ = false;
  started_ = false;
}

bool NativeRenderSystem::RenderThunk(
    const rex::graphics::NativeGuestOutputRenderContext &context, void *user_data) {
  auto *renderer = static_cast<NativeRenderSystem *>(user_data);
  return renderer && renderer->Render(context);
}

bool NativeRenderSystem::Render(
    const rex::graphics::NativeGuestOutputRenderContext &context) {
  std::lock_guard<std::mutex> lock(impl_->render_mutex);

  if (mode_ == NativeRenderMode::kStatic) {
    return RenderStatic(context);
  }
  if (mode_ != NativeRenderMode::kDiagnostic) {
    return false;
  }
  auto snapshot = impl_->frame_capture.latest();
  const std::optional<bool> prepared =
      impl_->PrepareStaticScene(context, snapshot);
  if (!prepared) {
    return false;
  }
  const bool render_static_scene = *prepared;

  if (!impl_->diagnostic_pipeline && !impl_->diagnostic_pipeline_failed) {
    rex::graphics::nrhi::BindingLayoutDesc layout_desc;
    layout_desc.allow_input_layout = false;
    impl_->diagnostic_layout = context.device->CreateBindingLayout(layout_desc);

    rex::graphics::nrhi::ShaderDesc vs_desc;
    vs_desc.stage = rex::graphics::nrhi::ShaderStage::kVertex;
    vs_desc.name = "bfbc2_native_diagnostic_vs";
    vs_desc.hlsl_source = kDiagnosticShader;
    vs_desc.entry_point = "VSMain";
    impl_->diagnostic_vs = context.device->CreateShader(vs_desc);

    rex::graphics::nrhi::ShaderDesc ps_desc;
    ps_desc.stage = rex::graphics::nrhi::ShaderStage::kPixel;
    ps_desc.name = "bfbc2_native_diagnostic_ps";
    ps_desc.hlsl_source = kDiagnosticShader;
    ps_desc.entry_point = "PSMain";
    impl_->diagnostic_ps = context.device->CreateShader(ps_desc);

    if (impl_->diagnostic_layout && impl_->diagnostic_vs && impl_->diagnostic_ps) {
      rex::graphics::nrhi::GraphicsPipelineDesc pipeline_desc;
      pipeline_desc.layout = impl_->diagnostic_layout;
      pipeline_desc.vs = impl_->diagnostic_vs;
      pipeline_desc.ps = impl_->diagnostic_ps;
      pipeline_desc.cull = rex::graphics::nrhi::CullMode::kNone;
      pipeline_desc.rtv_format = rex::graphics::nrhi::Format::kR10G10B10A2_UNORM;
      pipeline_desc.sample_count = 1;
      impl_->diagnostic_pipeline = context.device->CreateGraphicsPipeline(pipeline_desc);
    }

    if (!impl_->diagnostic_pipeline) {
      REXLOG_ERROR("BFBC2 native diagnostic pipeline creation failed; using emulated output");
      context.device->DestroyDeferred(impl_->diagnostic_vs);
      context.device->DestroyDeferred(impl_->diagnostic_ps);
      impl_->diagnostic_vs = nullptr;
      impl_->diagnostic_ps = nullptr;
      impl_->diagnostic_pipeline_failed = true;
      return false;
    }
  }

  if (!impl_->diagnostic_pipeline) {
    return false;
  }

  Impl::BeginOutputPass(context);
  if (render_static_scene) {
    context.cmd->SetBindingLayout(impl_->static_layout);
    context.cmd->SetPipeline(impl_->static_pipeline);
    context.cmd->SetRenderTargets(context.guest_output,
                                  impl_->depth_target);
    context.cmd->ClearRenderTarget(context.guest_output, kNativeClearColor);
    context.cmd->ClearDepth(impl_->depth_target, 1.0f);
    impl_->DrawStaticScene(context.cmd, *snapshot, 1.0f,
                           impl_->coverage_filter,
                           impl_->first_static_frame_logged,
                           NativeRenderModeName(mode_),
                           context.guest_output_width,
                           context.guest_output_height);
  } else {
    context.cmd->SetBindingLayout(impl_->diagnostic_layout);
    context.cmd->SetPipeline(impl_->diagnostic_pipeline);
    context.cmd->SetRenderTargets(context.guest_output, nullptr);
    context.cmd->Draw(3, 0);
  }
  Impl::EndOutputPass(context);
  if (!impl_->first_frame_logged) {
    REXLOG_INFO("BFBC2 native diagnostic frame rendered at {}x{} on D3D12",
                context.guest_output_width, context.guest_output_height);
    impl_->first_frame_logged = true;
  }
  return true;
}

bool NativeRenderSystem::RenderStatic(
    const rex::graphics::NativeGuestOutputRenderContext &context) {
  // Prepare every frame, so that assets keep committing while frames yield.
  auto snapshot = impl_->frame_capture.latest();
  const std::optional<bool> prepared =
      impl_->PrepareStaticScene(context, snapshot);
  const uint64_t token = impl_->frame_capture.command_frame_token();
  StaticFrameDecision decision =
      prepared ? ClassifyStaticFrame(snapshot.get(), token)
               : StaticFrameDecision::kRendererError;
  bool substituted = false;
  const auto relax_substitute = [&] {
    if (decision == StaticFrameDecision::kSubstituteMaterial &&
        impl_->allow_substitute_materials) {
      decision = StaticFrameDecision::kNative;
      substituted = true;
    }
  };
  relax_substitute();
  if (decision == StaticFrameDecision::kNative && !*prepared) {
    decision = impl_->static_render_failed
                   ? StaticFrameDecision::kRendererError
                   : StaticFrameDecision::kAssetsNotReady;
  }
  if (decision == StaticFrameDecision::kNative) {
    decision = impl_->CoveredTextureDecision(*snapshot);
    relax_substitute();
  }
  substituted = substituted && decision == StaticFrameDecision::kNative;
  impl_->RecordStaticDecision(decision, token, substituted);
  if (decision != StaticFrameDecision::kNative) {
    return false;
  }

  Impl::BeginOutputPass(context);
  context.cmd->SetBindingLayout(impl_->static_layout);
  context.cmd->SetPipeline(impl_->static_pipeline);
  context.cmd->SetRenderTargets(context.guest_output, impl_->depth_target);
  context.cmd->ClearRenderTarget(context.guest_output, kNativeClearColor);
  context.cmd->ClearDepth(impl_->depth_target, 1.0f);
  impl_->DrawStaticScene(context.cmd, *snapshot, 1.0f, true,
                         impl_->first_static_frame_logged,
                         NativeRenderModeName(mode_),
                         context.guest_output_width,
                         context.guest_output_height);
  Impl::EndOutputPass(context);
  return true;
}

void NativeRenderSystem::OverlayThunk(
    const rex::graphics::NativeGuestOutputRenderContext &context,
    void *user_data) {
  auto *renderer = static_cast<NativeRenderSystem *>(user_data);
  if (renderer) {
    renderer->Overlay(context);
  }
}

void NativeRenderSystem::Overlay(
    const rex::graphics::NativeGuestOutputRenderContext &context) {
  std::lock_guard<std::mutex> lock(impl_->render_mutex);

  const float alpha = impl_->overlay_alpha.load(std::memory_order_relaxed);
  if (mode_ != NativeRenderMode::kOverlay || alpha <= 0.0f) {
    return;
  }
  // Runs after the emulated output has been written for this frame. Draw
  // nothing unless the current frame's static scene is ready, so the
  // emulated image is always visible.
  auto snapshot = impl_->frame_capture.latest();
  const std::optional<bool> prepared =
      impl_->PrepareStaticScene(context, snapshot);
  if (!prepared || !*prepared) {
    return;
  }

  Impl::BeginOutputPass(context);
  context.cmd->SetBindingLayout(impl_->static_layout);
  context.cmd->SetPipeline(impl_->overlay_pipeline);
  context.cmd->SetRenderTargets(context.guest_output, impl_->depth_target);
  context.cmd->ClearDepth(impl_->depth_target, 1.0f);
  impl_->DrawStaticScene(context.cmd, *snapshot, alpha,
                         impl_->coverage_filter,
                         impl_->first_overlay_frame_logged,
                         NativeRenderModeName(mode_),
                         context.guest_output_width,
                         context.guest_output_height);
  Impl::EndOutputPass(context);
}

std::optional<MainPassCamera> NativeRenderSystem::LatestCamera() const {
  if (!started_) {
    return std::nullopt;
  }
  return impl_->frame_capture.latest_camera();
}

void NativeRenderSystem::SetOverlayAlpha(float alpha) {
  impl_->overlay_alpha.store(std::clamp(alpha, 0.0f, 1.0f),
                             std::memory_order_relaxed);
}

float NativeRenderSystem::overlay_alpha() const {
  return impl_->overlay_alpha.load(std::memory_order_relaxed);
}

bool NativeRenderSystem::RequestConstantDump(std::string path) {
  return started_ && impl_->frame_capture.RequestConstantDump(std::move(path));
}

} // namespace bfbc2
