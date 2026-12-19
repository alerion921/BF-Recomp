// Predict only the common opaque pass. The map index supplies actual linked
// programs, never native binaries. Full description equality is still required
// for a hit, including every render-target, shader and depth/stencil bit.
void PipelineCache::AppendMapPipelines(const std::filesystem::path& path,
                                      std::vector<PipelineStoredDescription>& records,
                                      size_t budget) {
  std::ifstream file(path, std::ios::binary);
  auto get = [&](auto& x) { return bool(file.read(reinterpret_cast<char*>(&x), sizeof(x))); };
  uint64_t revision;
  uint32_t magic, count;
  if (!get(revision) || !get(magic) || magic != 0x42435031 || !get(count) || count > 262144) {
    REXGPU_INFO("BC2 DX12 map warmup: missing or invalid map index, using recorded pipelines");
    return;
  }

  using Mod = DXBCShaderTranslator::Modification;
  struct Pattern {
    PipelineDescription state;
    unsigned uses = 0;
  };
  std::map<std::string, Pattern> frequencies;
  std::set<std::pair<uint64_t, uint64_t>> seen;
  for (const auto& record : records) {
    auto d = record.description;
    if (!d.pixel_shader_hash) continue;
    seen.emplace(d.vertex_shader_hash, d.pixel_shader_hash);
    auto vs = Mod(d.vertex_shader_modification).vertex;
    auto ps = Mod(d.pixel_shader_modification).pixel;
    if (vs.host_vertex_shader_type != Shader::HostVertexShaderType::kVertex ||
        vs.dynamic_addressable_register_count || vs.user_clip_plane_count ||
        vs.output_point_size || vs.vertex_kill_and || ps.dynamic_addressable_register_count ||
        ps.param_gen_enable || ps.interpolators_centroid ||
        ps.depth_stencil_mode != Mod::DepthStencilMode::kEarlyHint ||
        !ps.interpolator_mask || ps.interpolator_mask != vs.interpolator_mask ||
        !d.render_targets[0].used || d.render_targets[1].used ||
        d.render_targets[2].used || d.render_targets[3].used) continue;
    d.vertex_shader_hash = d.pixel_shader_hash = 0;
    auto& pattern = frequencies[std::string(reinterpret_cast<const char*>(&d), sizeof(d))];
    pattern.state = d;
    ++pattern.uses;
  }
  std::map<unsigned, Pattern> common;
  for (const auto& [key, pattern] : frequencies) {
    auto mask = Mod(pattern.state.vertex_shader_modification).vertex.interpolator_mask;
    if (pattern.uses >= 4 && pattern.uses > common[mask].uses) common[mask] = pattern;
  }
  if (common.empty()) {
    REXGPU_INFO("BC2 DX12 map warmup: insufficient matching draw history");
    return;
  }
  struct Code {
    uint64_t hash;
    std::vector<uint32_t> words;
  } vertex, pixel;
  auto read = [&](Code& code) {
    uint32_t n;
    if (!get(code.hash) || !get(n) || !n || n > 65535 || n % 3) return false;
    code.words.resize(n);
    return file.read(reinterpret_cast<char*>(code.words.data()), n * 4) &&
           XXH3_64bits(code.words.data(), n * 4) == code.hash;
  };
  auto load = [&](xenos::ShaderType type, const Code& code) -> D3D12Shader* {
    auto* shader = LoadShader(type, code.words.data(), uint32_t(code.words.size()), code.hash);
    if (shader->GetType() != type) return nullptr;
    if (!shader->IsUcodeAnalyzed()) shader->AnalyzeUcode(ucode_disasm_buffer_, {});
    if (shader->HasRegisterDynamicAddressing() || shader->GetMemExportEMWritten())
      return nullptr;
    return shader;
  };
  auto prepare = [&](D3D12Shader* shader, uint64_t mod) {
    auto* tr = static_cast<D3D12Shader::D3D12Translation*>(shader->GetOrCreateTranslation(mod));
    if (tr->IsTranslated()) return tr->IsValid();
    if (TranslateAnalyzedShader(*shader_translator_, *tr, dxbc_converter_, dxc_utils_, dxc_compiler_))
      return true;
    shader->DestroyTranslation(mod);
    return false;
  };
  const size_t original = records.size();
  size_t analyzed = 0;
  for (uint32_t i = 0; i < count && records.size() - original < budget; ++i) {
    if (!read(vertex) || !read(pixel)) break;
    if (vertex.hash == pixel.hash || !seen.emplace(vertex.hash, pixel.hash).second) continue;
    if (++analyzed > budget * 12) break;
    auto* vs = load(xenos::ShaderType::kVertex, vertex);
    if (!vs) continue;
    auto* ps = load(xenos::ShaderType::kPixel, pixel);
    if (!ps || ps->GetWritesColorTargets() != 1 || !ps->IsImplicitEarlyZWriteAllowed()) continue;
    uint32_t unused;
    const auto mask = vs->GetWritesInterpolators() & ps->GetInterpolatorInputMask({}, {}, unused);
    auto it = common.find(mask);
    if (it == common.end()) continue;
    auto d = it->second.state;
    if (!prepare(vs, d.vertex_shader_modification) || !prepare(ps, d.pixel_shader_modification))
      continue;
    d.vertex_shader_hash = vertex.hash;
    d.pixel_shader_hash = pixel.hash;
    records.push_back({XXH3_64bits(&d, sizeof(d)), d});
  }
  REXGPU_INFO("BC2 DX12 map warmup: {} predictions, {} recorded pipelines, {} indexed pairs",
              records.size() - original, original, count);
}

// A guessed shader may also be used in a completely different draw.
// Queue its bytecode on the first real pipeline reference in either case.
void PipelineCache::RecordBc2Pipeline(u64 hash, const PipelineDescription& description) {
  if (!storage_.pipeline_file.is_open()) return;
  storage_.pipeline_file_flush_needed = true;
  {
    std::lock_guard<std::mutex> lock(storage_.write_request_lock);
    if (storage_.shader_file.is_open() &&
        !command_processor_.GetXenosSettings().async_shader_compilation.Get()) {
      for (u64 id : {description.vertex_shader_hash, description.pixel_shader_hash}) {
        auto it = shaders_.find(id);
        if (!id || it == shaders_.end() ||
            it->second->GetUcodeStorageIndex() == storage_.shader_index) continue;
        it->second->SetUcodeStorageIndex(storage_.shader_index);
        storage_.shader_file_flush_needed = true;
        storage_.write_shader_queue.push_back(it->second.get());
      }
    }
    storage_.write_pipeline_queue.push_back({hash, description});
  }
  storage_.write_request_cond.notify_all();
}
