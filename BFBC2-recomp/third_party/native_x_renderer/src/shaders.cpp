// NativeXRenderer - see shaders.h.

#include "shaders.h"
#include "sdk.h"
#include "internal.h"
#include "settings.h"

#include "device.h"
#include "pipelines.h"
#include "spirv_patch.h"
#include "storage.h"

#include <rex/logging/log_category.h>
#include <rex/xenos/ucode.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstring>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <string>
#include <vector>

#include <xxhash.h>


namespace native_x_renderer {

using namespace Diligent;

namespace {

// BC2 terrain uses repeated "if !p0 jump past layer" blocks (one per layer; the lighter
// variants have one or two layers and fewer texture slots). Every operation in the
// layer already tests p0. Keeping both tests sends adjacent pixels through different
// iterations of the SPIR-V program-counter loop for implicit-LOD texture samples.
// Remove only redundant forward skips, preserving all ALU and fetch predicates.
// This works on a private host-endian copy. The stored guest program stays intact.
bool FoldLayerJumps(const std::vector<uint32_t>& code, std::vector<uint32_t>& folded) {
  using namespace rex::xenos::ucode;
  using Op = ControlFlowOpcode;
  if (code.size() < 3 || code.size() % 3) return false;
  auto at = [&](uint32_t index) {
    ControlFlowInstruction pair[2];
    UnpackControlFlowInstructions(code.data() + (index / 2) * 3, pair);
    return pair[index & 1];
  };
  const auto first = at(0);
  if (first.GetOpcode() != Op::kExec) return false;
  const uint32_t pairs = first.exec.GetAddress();
  if (!pairs || pairs >= code.size() / 3) return false;
  uint32_t jumps = 0;
  for (uint32_t i = 0; i < 2 * pairs; ++i) {
    const auto cf = at(i);
    const auto op = cf.GetOpcode();
    if (IsControlFlowOpcodeExec(op) && cf.exec.GetAddress() < pairs) return false;
    if (op == Op::kExec || op == Op::kExecEnd || op == Op::kCondExecPred ||
        op == Op::kAlloc || op == Op::kNop) continue;
    if (op != Op::kCondJmp || cf.cond_jmp.IsUnconditional() ||
        !cf.cond_jmp.IsPredicated() || cf.cond_jmp.GetCondition()) return false;
    const uint32_t target = cf.cond_jmp.GetAddress();
    if (target <= i + 1 || target >= 2 * pairs) return false;
    bool samples = false;
    for (uint32_t j = i + 1; j < target; ++j) {
      const auto block = at(j);
      if (block.GetOpcode() != Op::kExec && block.GetOpcode() != Op::kCondExecPred) return false;
      const uint32_t address = block.exec.GetAddress(), count = block.exec.GetCount();
      if (address < pairs || count > 6 || address + count > code.size() / 3) return false;
      for (uint32_t k = 0; k < count; ++k) {
        const auto* words = code.data() + 3 * (address + k);
        if ((block.exec.GetSequence() >> (2 * k)) & 1) {
          FetchInstruction fetch;
          std::memcpy(&fetch, words, sizeof(fetch));
          if (!fetch.IsPredicated() || !fetch.GetPredicateCondition()) return false;
          samples |= fetch.GetOpcode() == FetchOpcode::kTextureFetch;
        } else {
          AluInstruction alu;
          std::memcpy(&alu, words, sizeof(alu));
          if (!alu.IsPredicated() || !alu.GetPredicateCondition()) return false;
        }
      }
    }
    if (!samples) return false;
    ++jumps;
  }
  if (jumps < 1) return false;
  folded = code;
  // Two 48-bit CF instructions share three words. NOP is all zeros.
  for (uint32_t i = 0; i < pairs; ++i) {
    auto* words = folded.data() + 3 * i;
    if (at(2 * i).GetOpcode() == Op::kCondJmp) {
      words[0] = 0;
      words[1] &= 0xFFFF0000u;
    }
    if (at(2 * i + 1).GetOpcode() == Op::kCondJmp) {
      words[1] &= 0x0000FFFFu;
      words[2] = 0;
    }
  }
  return true;
}

// The SDK's analysis throws on some invalid microcode and dereferences null on other (a texture fetch
// whose filter has no name): the access violation becomes a failure here, like the exceptions (which
// the filter lets through to the caller's catch).
bool AnalyzeProtected(rg::Shader& shader, rex::string::StringBuffer& disassembly, bool dump = true) {
#ifdef _WIN32
  __try {
    shader.AnalyzeUcode(disassembly, dump ? "C:/Users/krist/Desktop/BF-Recomp/BFBC2-recomp/out/ucode_dump" : "");
    return true;
  } __except (_exception_code() == 0xC0000005u ? 1 /* EXCEPTION_EXECUTE_HANDLER */
                                                : 0 /* EXCEPTION_CONTINUE_SEARCH */) {
    return false;
  }
#else
  shader.AnalyzeUcode(disassembly, "");
  return true;
#endif
}

}  // namespace

ShaderCache::ShaderCache() = default;

ShaderCache::~ShaderCache() {
  shutdown_.store(true, std::memory_order_release);
  jobs_cv_.notify_all();
  for (std::thread& worker : workers_) {
    if (worker.joinable()) worker.join();
  }
}

bool ShaderCache::Initialize(IRenderDevice* device, const RenderScale& scale, bool scale_in_constants,
                             unsigned worker_count) {
  device_ = device;
  scale_ = scale;
  scale_in_constants_ = scale_in_constants;
  // What the device created by device.cpp has. DiligentCore enables neither clip and cull distances nor
  // sample rate shading, and NativeXRenderer sets texture swizzles in the shader (system constants) rather
  // than in image views. Memory export (vertex and pixel stores) is not used by POTCAWE; off for now.
  features_ = rg::SPIRVShaderTranslator::Features(false);
  const auto& info = device->GetDeviceInfo();
  if (info.APIVersion >= Version{1, 2}) {
    features_.spirv_version = spv::Spv_1_5;
  } else if (info.APIVersion >= Version{1, 1}) {
    features_.spirv_version = spv::Spv_1_3;
  }
  features_.max_storage_buffer_range = UINT32_MAX;  // one binding for the whole 512 MB
  features_.full_draw_index_uint32 = true;
  features_.image_view_format_swizzle = false;
  bc2_ = internal::Guest().title_id == 0x454108A8;
  // Alpha to coverage on targets with one sample: the translator applies its 2x2 dither through the shader's sample
  // mask, which it writes only with sample rate shading (D138).
  features_.sample_rate_shading = SampleRateShadingEnabled(device);
  REXLOG_INFO("[native_x_renderer] sample rate shading {}: alpha to coverage on 1x targets {}",
              features_.sample_rate_shading ? "on" : "off",
              features_.sample_rate_shading ? "dithers in 2x2 as on the console (D138)" : "is off");
  translator_ = std::make_unique<rg::SPIRVShaderTranslator>(features_, true, true, false);
  ConfigureScale(*translator_);
  // D146: needs the textures named by their place, so that a specialized pipeline shares its generic one's resource
  // signature and binding sets.
  specialize_ = GetSettings().specialize.Get() && ResourceSignatureOn();
  REXLOG_INFO("[native_x_renderer] pixel shaders specialized to each draw's texture signs, swizzles and flags (D146): {}",
              specialize_ ? "on" : "off");
  // Two workers: a level load translates about a hundred shaders at up to 2.7 ms each, and the game's
  // threads and DiligentCore's four pipeline compilation threads (D28) need the cores at the same time.
  if (!worker_count) worker_count = std::thread::hardware_concurrency() >= 4 ? 2 : 1;
  for (unsigned i = 0; i < worker_count; ++i) workers_.emplace_back([this] { Worker(); });
  return true;
}

void ShaderCache::ConfigureScale(rg::SPIRVShaderTranslator& translator) const {
  if (scale_in_constants_) {
    // Read from the system constants (the SDK's recomp change 73, D128): the translation is the same at every scale.
    translator.SetDynamicResolutionScale(true);
  } else {
    // Written into the translation, where the shaders read pixel positions and resolved textures (change 30).
    translator.SetFractionalResolutionScale(scale_.x, scale_.y);
  }
}

ShaderCache::Times ShaderCache::TakeTimes() {
  std::lock_guard<std::mutex> lock(times_mutex_);
  Times times = times_;
  times_ = {};
  return times;
}

rg::SPIRVShader* ShaderCache::Get(rg::xenos::ShaderType type, const uint32_t* ucode, uint32_t dwords,
                                  bool* new_failure) {
  return Get(type, ucode, dwords, XXH3_64bits(ucode, size_t(dwords) * sizeof(uint32_t)), new_failure);
}

rg::SPIRVShader* ShaderCache::Get(rg::xenos::ShaderType type, const uint32_t* ucode, uint32_t dwords, uint64_t hash,
                                  bool* new_failure) {
  if (new_failure) *new_failure = false;
  auto key = std::make_pair(hash, uint32_t(type));
  auto it = shaders_.find(key);
  if (it != shaders_.end()) return it->second.get();
  auto start = std::chrono::steady_clock::now();
  auto shader = std::make_unique<rg::SPIRVShader>(type, hash, ucode, dwords);
  std::string error;
  try {
    if (!AnalyzeProtected(*shader, disassembly_buffer_)) error = "access violation";
  } catch (const std::exception& e) {
    // The SDK's disassembly throws on what it cannot name (an unknown vertex format, for one).
    error = e.what();
  }
  if (!error.empty()) {
    REXLOG_ERROR("[native_x_renderer] {} shader {:016X} ({} dwords): analysis failed: {}",
                 type == rg::xenos::ShaderType::kVertex ? "vertex" : "pixel", hash, dwords, error);
    disassembly_buffer_.Reset();
    shader.reset();
    if (new_failure) *new_failure = true;
  }
  // Keep the original analysis and dump as the fallback. Every pixel shader whose jumps are all
  // such layer skips is folded: the terrain family (shadow, height and material slots, one to
  // several guarded layers; the lighter variants of some maps use only slots 0..3) and any other
  // shader of the same shape. FoldLayerJumps accepts only jumps whose skipped instructions all
  // test p0 themselves, so removing them changes no result.
  if (shader && type == rg::xenos::ShaderType::kPixel && !shader->GetLabelAddresses().empty()) {
    std::vector<uint32_t> folded;
    if (FoldLayerJumps(shader->GetUcodeData(), folded)) {
      auto candidate = std::make_unique<rg::SPIRVShader>(type, hash, folded.data(), folded.size(), std::endian::native);
      try {
        if (AnalyzeProtected(*candidate, disassembly_buffer_, false) && candidate->GetLabelAddresses().empty() &&
            candidate->GetTextureBindings().size() == shader->GetTextureBindings().size() &&
            !std::memcmp(candidate->GetConstantRegisterMap().float_bitmap,
                         shader->GetConstantRegisterMap().float_bitmap,
                         sizeof(shader->GetConstantRegisterMap().float_bitmap))) {
          shader = std::move(candidate);
        }
      } catch (const std::exception& e) {
        REXLOG_WARN("[nxr-terrain] retaining original ps={:016x}: {}", hash, e.what());
      }
      disassembly_buffer_.Reset();
    }
  }
  {
    std::lock_guard<std::mutex> lock(times_mutex_);
    times_.analysis.Add(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
  }
  if (shader && storage_) storage_->AddShader(uint8_t(type), hash, ucode, dwords);
  return shaders_.emplace(key, std::move(shader)).first->second.get();
}

rg::SPIRVShader* ShaderCache::Find(rg::xenos::ShaderType type, uint64_t hash) const {
  auto it = shaders_.find(std::make_pair(hash, uint32_t(type)));
  return it != shaders_.end() ? it->second.get() : nullptr;
}

IShader* ShaderCache::GetHostShader(rg::SPIRVShader& shader, uint64_t modification, bool& pending) {
  rg::Shader::Translation* translation = shader.GetOrCreateTranslation(modification);
  auto it = host_shaders_.find(translation);
  if (it == host_shaders_.end()) {
    // New: to a worker. The translation's shader is analyzed and stays as it is; the queue's lock makes
    // the analysis visible to the worker.
    it = host_shaders_.emplace(translation, std::make_unique<HostShader>()).first;
    if (storage_) storage_->AddTranslation(uint8_t(shader.GetType()), shader.GetUcodeDataHash(), modification);
    Queue({translation, it->second.get(), JobKind::kTranslate});
  }
  uint32_t state = it->second->state.load(std::memory_order_acquire);
  pending = state == kPending;
  return state == kReady ? it->second->shader.RawPtr() : nullptr;
}

void ShaderCache::Queue(Job job) {
  {
    std::lock_guard<std::mutex> lock(jobs_mutex_);
    jobs_.push_back(std::move(job));
  }
  jobs_cv_.notify_one();
}

const std::vector<std::pair<uint32_t, uint32_t>>& ShaderCache::SpecializedRanges() {
  using Constants = rg::SPIRVShaderTranslator::SystemConstants;
  static const std::vector<std::pair<uint32_t, uint32_t>> ranges = {
      {uint32_t(offsetof(Constants, flags)), uint32_t(offsetof(Constants, flags) + sizeof(Constants::flags))},
      {uint32_t(offsetof(Constants, textures_resolution_scaled)),
       uint32_t(offsetof(Constants, textures_resolution_scaled) + sizeof(Constants::textures_resolution_scaled))},
      {uint32_t(offsetof(Constants, texture_swizzled_signs)),
       uint32_t(offsetof(Constants, texture_swizzled_signs) + sizeof(Constants::texture_swizzled_signs))},
      {uint32_t(offsetof(Constants, texture_swizzles)),
       uint32_t(offsetof(Constants, texture_swizzles) + sizeof(Constants::texture_swizzles))},
  };
  return ranges;
}

const std::vector<uint32_t>* ShaderCache::SpecializableWords(rg::SPIRVShader& shader, uint64_t modification) {
  auto it = host_shaders_.find(shader.GetOrCreateTranslation(modification));
  if (it == host_shaders_.end() || it->second->state.load(std::memory_order_acquire) != kReady) return nullptr;
  return &it->second->specializable;
}

IShader* ShaderCache::GetSpecializedShader(rg::SPIRVShader& shader, uint64_t modification, uint64_t key,
                                           const uint32_t* values, bool& pending) {
  pending = false;
  rg::Shader::Translation* translation = shader.GetOrCreateTranslation(modification);
  auto base = host_shaders_.find(translation);
  if (base == host_shaders_.end() || base->second->state.load(std::memory_order_acquire) != kReady ||
      base->second->specializable.empty()) {
    return nullptr;
  }
  auto& variants = specialized_shaders_[translation];
  auto it = variants.find(key);
  if (it == variants.end()) {
    it = variants.emplace(key, std::make_unique<HostShader>()).first;
    const std::vector<uint32_t>& words = base->second->specializable;
    Job job{translation, it->second.get(), JobKind::kSpecialize};
    job.base = base->second.get();
    job.values.assign(values, values + words.size());
    job.key = key;
    Queue(std::move(job));
    ++specialized_count_;
  }
  uint32_t state = it->second->state.load(std::memory_order_acquire);
  pending = state == kPending;
  return state == kReady ? it->second->shader.RawPtr() : nullptr;
}

IShader* ShaderCache::GetMotionShader(rg::SPIRVShader& shader, uint64_t modification, bool& pending) {
  pending = false;
  rg::Shader::Translation* translation = shader.GetOrCreateTranslation(modification);
  auto host = host_shaders_.find(translation);
  if (host == host_shaders_.end() || host->second->state.load(std::memory_order_acquire) != kReady) return nullptr;
  auto it = motion_shaders_.find(translation);
  if (it == motion_shaders_.end()) {
    // The translation is finished (its host shader is ready): the worker only reads its SPIR-V.
    it = motion_shaders_.emplace(translation, std::make_unique<HostShader>()).first;
    Queue({translation, it->second.get(), JobKind::kMotion});
  }
  uint32_t state = it->second->state.load(std::memory_order_acquire);
  pending = state == kPending;
  return state == kReady ? it->second->shader.RawPtr() : nullptr;
}

void ShaderCache::Worker() {
  rg::SPIRVShaderTranslator translator(features_, true, true, false);
  ConfigureScale(translator);
  while (!shutdown_.load(std::memory_order_acquire)) {
    Job job;
    {
      std::unique_lock<std::mutex> lock(jobs_mutex_);
      // Woken by new jobs, and every 50 ms to see a shutdown (the destructor does not lock).
      jobs_cv_.wait_for(lock, std::chrono::milliseconds(50),
                        [this] { return !jobs_.empty() || shutdown_.load(std::memory_order_acquire); });
      if (jobs_.empty()) continue;
      job = std::move(jobs_.front());
      jobs_.pop_front();
    }
    auto start = std::chrono::steady_clock::now();
    switch (job.kind) {
      case JobKind::kMotion: MakeMotionShader(job); break;
      case JobKind::kSpecialize: MakeSpecializedShader(job); break;
      default: Translate(translator, job); break;
    }
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::lock_guard<std::mutex> lock(times_mutex_);
    times_.translation.Add(ms);
  }
}

// On a worker thread: the translation's SPIR-V, then its DiligentCore shader (DiligentCore creates device
// objects from any thread).
void ShaderCache::Translate(rg::SPIRVShaderTranslator& translator, const Job& job) {
  rg::Shader::Translation* translation = job.translation;
  const rg::Shader& shader = translation->GetShader();
  uint64_t modification = translation->GetModification();
  bool vertex = shader.GetType() == rg::xenos::ShaderType::kVertex;
  auto finish = [&](uint32_t state) { job.host->state.store(state, std::memory_order_release); };
  bool translated = false;
  try {
    // Keep the regular worker's SPIR-V (and driver cache keys) unchanged for
    // materials, lighting and post-processing. Only create this translator on
    // a particle shader cache miss, for both stored and live translations.
    std::unique_ptr<rg::SPIRVShaderTranslator> particle;
    if (!vertex && ParticleVertexForPixel(shader.GetUcodeDataHash())) {
      auto features = features_;
      features.native_color_range = true;
      particle = std::make_unique<rg::SPIRVShaderTranslator>(features, true, true, false);
      ConfigureScale(*particle);
    }
    auto& active = particle ? *particle : translator;
    active.SetQuadPredication(!vertex && GetSettings().quad_predication.Get());  // D264
    translated = active.TranslateAnalyzedShader(*translation);
  } catch (const std::exception& e) {
    REXLOG_ERROR("[native_x_renderer] translation threw: {}", e.what());
  }
  if (!translated) {
    REXLOG_ERROR("[native_x_renderer] {} shader {:016X} (modification {:016X}): translation failed",
                 vertex ? "vertex" : "pixel", shader.GetUcodeDataHash(), modification);
    return finish(kFailed);
  }
  if (!translation->IsValid()) return finish(kFailed);
  std::vector<uint32_t> spirv = HostModule(*translation);
  static std::atomic<bool> dumped_terrain{false};
  if (vertex && shader.GetUcodeDataHash() == 0xA3DE0120414D58A8ULL && !dumped_terrain.exchange(true)) {
    FILE* f = std::fopen("C:/Users/krist/Desktop/BF-Recomp/BFBC2-recomp/out/vs_A3DE.spv", "wb");
    if (f) {
      std::fwrite(spirv.data(), 4, spirv.size(), f);
      std::fclose(f);
    }
  }
  // D146: what a draw could fix in this pixel shader.
  if (specialize_ && !vertex) {
    job.host->specializable =
        spirv::FindUniformWords(spirv.data(), spirv.size(), "xe_uniform_system_constants", SpecializedRanges());
  }

  std::string name = std::string(vertex ? "VS " : "PS ") + std::to_string(shader.GetUcodeDataHash()) + " mod " +
                     std::to_string(modification);
  ShaderCreateInfo create_info;
  create_info.Desc.Name = name.c_str();
  create_info.Desc.ShaderType = vertex ? SHADER_TYPE_VERTEX : SHADER_TYPE_PIXEL;
  create_info.Desc.UseCombinedTextureSamplers = false;
  create_info.EntryPoint = "main";
  create_info.ByteCode = spirv.data();
  create_info.ByteCodeSize = spirv.size() * 4;
  device_->CreateShader(create_info, &job.host->shader);
  if (!job.host->shader) {
    REXLOG_ERROR("[native_x_renderer] {}: DiligentCore did not accept the SPIR-V ({} bytes)", name, spirv.size() * 4);
    return finish(kFailed);
  }
  finish(kReady);
}

std::vector<uint32_t> ShaderCache::HostModule(const rg::Shader::Translation& translation) const {
  // The translator writes no OpSource, which DiligentCore requires (D18).
  const std::vector<uint8_t>& binary = translation.GetTranslatedBinary();
  std::vector<uint32_t> spirv =
      spirv::PrepareForDiligent(reinterpret_cast<const uint32_t*>(binary.data()), binary.size() / 4);
  // D131: the textures and samplers named by their place, for the game pipelines' one resource signature (a shader
  // with more than it has keeps the translator's names, and its pipelines their own layout).
  if (ResourceSignatureOn()) {
    const uint32_t stage = translation.GetShader().GetType() == rg::xenos::ShaderType::kVertex ? 0 : 1;
    spirv::NamePositionally(spirv, kTexturesSet[stage], kSignaturePrefix[stage], kSignatureTextures[stage],
                            kSignatureSamplers[stage]);
  }
  return spirv;
}

// On a worker thread: a finished pixel translation's SPIR-V with its specializable words made constants (D146).
void ShaderCache::MakeSpecializedShader(const Job& job) {
  const rg::Shader::Translation* translation = job.translation;
  auto finish = [&](uint32_t state) { job.host->state.store(state, std::memory_order_release); };
  std::vector<uint32_t> module = HostModule(*translation);
  std::vector<uint32_t> spirv =
      spirv::SpecializeUniformWords(module.data(), module.size(), "xe_uniform_system_constants", SpecializedRanges(),
                                    job.base->specializable, job.values.data());
  std::string name = "PS " + std::to_string(translation->GetShader().GetUcodeDataHash()) + " mod " +
                     std::to_string(translation->GetModification()) + " specialized " + std::to_string(job.key);
  if (spirv.empty()) {
    REXLOG_WARN("[native_x_renderer] {}: could not be specialized (D146)", name);
    return finish(kFailed);
  }
  ShaderCreateInfo create_info;
  create_info.Desc.Name = name.c_str();
  create_info.Desc.ShaderType = SHADER_TYPE_PIXEL;
  create_info.Desc.UseCombinedTextureSamplers = false;
  create_info.EntryPoint = "main";
  create_info.ByteCode = spirv.data();
  create_info.ByteCodeSize = spirv.size() * 4;
  device_->CreateShader(create_info, &job.host->shader);
  if (!job.host->shader) {
    REXLOG_ERROR("[native_x_renderer] {}: DiligentCore did not accept the SPIR-V ({} bytes)", name, spirv.size() * 4);
    return finish(kFailed);
  }
  finish(kReady);
}

// On a worker thread: the motion vertex shader from a finished translation's SPIR-V (D48).
void ShaderCache::MakeMotionShader(const Job& job) {
  const rg::Shader::Translation* translation = job.translation;
  auto finish = [&](uint32_t state) { job.host->state.store(state, std::memory_order_release); };
  const std::vector<uint8_t>& binary = translation->GetTranslatedBinary();
  std::vector<uint32_t> motion =
      spirv::MakeMotionVertexShader(reinterpret_cast<const uint32_t*>(binary.data()), binary.size() / 4,
                                    kMotionPreviousLocation, kMotionCurrentLocation);
  if (motion.empty()) {
    // Not an error: the shader has no float constants, for one. Its draws get the camera's motion.
    REXLOG_DEBUG("[native_x_renderer] VS {:016X} (modification {:016X}): no motion vertex shader",
                 translation->GetShader().GetUcodeDataHash(), translation->GetModification());
    return finish(kFailed);
  }
  std::vector<uint32_t> spirv = spirv::PrepareForDiligent(motion.data(), motion.size());
  std::string name = "Motion VS " + std::to_string(translation->GetShader().GetUcodeDataHash()) + " mod " +
                     std::to_string(translation->GetModification());
  ShaderCreateInfo create_info;
  create_info.Desc.Name = name.c_str();
  create_info.Desc.ShaderType = SHADER_TYPE_VERTEX;
  create_info.Desc.UseCombinedTextureSamplers = false;
  create_info.EntryPoint = "main";
  create_info.ByteCode = spirv.data();
  create_info.ByteCodeSize = spirv.size() * 4;
  device_->CreateShader(create_info, &job.host->shader);
  if (!job.host->shader) {
    REXLOG_ERROR("[native_x_renderer] {}: DiligentCore did not accept the SPIR-V ({} bytes)", name, spirv.size() * 4);
    return finish(kFailed);
  }
  finish(kReady);
}

}  // namespace native_x_renderer
