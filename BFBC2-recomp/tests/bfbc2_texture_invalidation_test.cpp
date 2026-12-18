#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include <rex/graphics/pipeline/texture/cache.h>
#include <rex/graphics/register_file.h>
#include <rex/graphics/shared_memory.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/system/xmemory.h>
#include <rex/thread/mutex.h>

namespace {

bool Check(bool condition, const char *expression, int line) {
  if (!condition) {
    std::fprintf(stderr, "line %d: %s\n", line, expression);
  }
  return condition;
}

#define CHECK(expression)                                                      \
  do {                                                                         \
    if (!Check((expression), #expression, __LINE__))                           \
      return false;                                                            \
  } while (false)

class TestSharedMemory final : public rex::graphics::SharedMemory {
public:
  explicit TestSharedMemory(rex::memory::Memory &memory)
      : SharedMemory(memory) {
    InitializeCommon();
  }

  uint32_t page_size() const { return uint32_t(1) << page_size_log2(); }
  size_t upload_count() const { return upload_count_; }
  void FailNextUploads(size_t count) { failed_uploads_remaining_ = count; }
  void FailNextUpload() { FailNextUploads(1); }

  void SimulateWrite(uint32_t address) {
    auto global_lock = rex::thread::global_critical_region::AcquireDirect();
    {
      std::lock_guard lock(versions_mutex_);
      ++cpu_versions_[address];
    }
    MemoryInvalidationCallback(address, page_size(), true);
  }

  void WriteWithoutNotification(uint32_t address) {
    std::lock_guard lock(versions_mutex_);
    ++cpu_versions_[address];
  }

  uint32_t CpuVersion(uint32_t address) {
    std::lock_guard lock(versions_mutex_);
    return cpu_versions_[address];
  }

  uint32_t ResidentVersion(uint32_t address) {
    std::lock_guard lock(versions_mutex_);
    return resident_versions_[address];
  }

private:
  bool UploadRanges(
      const std::vector<std::pair<uint32_t, uint32_t>> &ranges) override {
    if (failed_uploads_remaining_) {
      --failed_uploads_remaining_;
      return false;
    }
    for (const auto &[first_page, page_count] : ranges) {
      ++upload_count_;
      MakeRangeValid(first_page << page_size_log2(),
                     page_count << page_size_log2(), false);
      std::lock_guard lock(versions_mutex_);
      for (uint32_t i = 0; i < page_count; ++i) {
        const uint32_t address = (first_page + i) << page_size_log2();
        resident_versions_[address] = cpu_versions_[address];
      }
    }
    return true;
  }

  size_t upload_count_ = 0;
  size_t failed_uploads_remaining_ = 0;
  std::mutex versions_mutex_;
  std::unordered_map<uint32_t, uint32_t> cpu_versions_;
  std::unordered_map<uint32_t, uint32_t> resident_versions_;
};

class TestTextureCache final : public rex::graphics::TextureCache {
public:
  TestTextureCache(const rex::graphics::RegisterFile &registers,
                   TestSharedMemory &shared)
      : TextureCache(registers, shared, 1, 1), shared_(shared) {}

  ~TestTextureCache() override {
    if (invalidator_.joinable()) {
      invalidator_.join();
    }
  }

  void ArmInvalidation(std::vector<uint32_t> addresses) {
    invalidation_addresses_ = std::move(addresses);
    invalidate_on_next_load_ = true;
  }

  void FailNextBackendLoad() { fail_next_backend_load_ = true; }

  void FinishInvalidation() {
    if (invalidator_.joinable()) {
      invalidator_.join();
    }
  }

  size_t load_count() const { return load_count_; }
  uint32_t LoadedVersion(uint32_t address) const {
    return loaded_versions_.at(address);
  }
  std::pair<bool, bool> load_components(size_t index) const {
    return load_components_[index];
  }
  bool ActiveRevision(uint32_t index, uint64_t &revision,
                      uint32_t &outdated) const {
    const TextureBinding *binding = GetValidTextureBinding(index);
    if (!binding || !binding->texture) {
      return false;
    }
    revision = binding->texture->content_revision();
    outdated = binding->texture->outdated_mask();
    return true;
  }

  void InvalidateOnSwizzle(size_t ordinal, uint32_t address) {
    swizzles_until_invalidation_ = ordinal;
    swizzle_invalidation_address_ = address;
  }

  bool LoadStandalone() {
    if (!standalone_) {
      TextureKey key;
      BindingInfoFromFetchConstant(register_file().GetTextureFetch(0), key,
                                   nullptr);
      if (!key.is_valid) {
        return false;
      }
      standalone_ = std::make_unique<TestTexture>(*this, key);
    }
    return LoadTextureData(*standalone_);
  }

private:
  class TestTexture final : public Texture {
  public:
    TestTexture(TextureCache &cache, const TextureKey &key)
        : Texture(cache, key) {}
  };

  uint32_t GetHostFormatSwizzle(TextureKey) const override {
    if (swizzles_until_invalidation_ && --swizzles_until_invalidation_ == 0) {
      shared_.SimulateWrite(swizzle_invalidation_address_);
    }
    return rex::graphics::xenos::XE_GPU_TEXTURE_SWIZZLE_RGBA;
  }

  uint32_t GetMaxHostTextureWidthHeight(
      rex::graphics::xenos::DataDimension) const override {
    return 8192;
  }

  uint32_t GetMaxHostTextureDepthOrArraySize(
      rex::graphics::xenos::DataDimension) const override {
    return 8192;
  }

  std::unique_ptr<Texture> CreateTexture(TextureKey key) override {
    return std::make_unique<TestTexture>(*this, key);
  }

  bool LoadTextureDataFromResidentMemoryImpl(Texture &texture, bool load_base,
                                            bool load_mips) override {
    ++load_count_;
    load_components_.emplace_back(load_base, load_mips);
    if (fail_next_backend_load_) {
      fail_next_backend_load_ = false;
      return false;
    }
    if (load_base) {
      const uint32_t address = texture.key().base_page << 12;
      loaded_versions_[address] = shared_.ResidentVersion(address);
    }
    if (load_mips) {
      const uint32_t address = texture.key().mip_page << 12;
      loaded_versions_[address] = shared_.ResidentVersion(address);
    }
    if (!invalidate_on_next_load_) {
      return true;
    }
    invalidate_on_next_load_ = false;
    invalidator_ = std::thread([this] {
      auto &global_mutex = rex::thread::global_critical_region::mutex();
      const bool acquired = global_mutex.try_lock();
      auto invalidate = [this] {
        for (uint32_t address : invalidation_addresses_) {
          shared_.SimulateWrite(address);
        }
      };
      if (acquired) {
        invalidate();
        global_mutex.unlock();
      }
      {
        std::lock_guard lock(sync_mutex_);
        invalidation_attempted_ = true;
      }
      sync_cv_.notify_one();
      if (!acquired) {
        invalidate();
      }
    });
    std::unique_lock lock(sync_mutex_);
    sync_cv_.wait(lock, [this] { return invalidation_attempted_; });
    return true;
  }

  TestSharedMemory &shared_;
  std::unique_ptr<TestTexture> standalone_;
  size_t load_count_ = 0;
  bool fail_next_backend_load_ = false;
  std::vector<std::pair<bool, bool>> load_components_;
  std::unordered_map<uint32_t, uint32_t> loaded_versions_;
  mutable size_t swizzles_until_invalidation_ = 0;
  uint32_t swizzle_invalidation_address_ = 0;
  bool invalidate_on_next_load_ = false;
  std::vector<uint32_t> invalidation_addresses_;
  std::thread invalidator_;
  std::mutex sync_mutex_;
  std::condition_variable sync_cv_;
  bool invalidation_attempted_ = false;
};

void SetTextureFetch(rex::graphics::RegisterFile &registers, uint32_t index,
                     uint32_t base_address, uint32_t mip_address) {
  using namespace rex::graphics;
  xenos::xe_gpu_texture_fetch_t fetch{};
  fetch.type = xenos::FetchConstantType::kTexture;
  fetch.pitch = 2;
  fetch.format = xenos::TextureFormat::k_8_8_8_8;
  fetch.base_address = base_address >> 12;
  fetch.size_2d.width = 15;
  fetch.size_2d.height = 15;
  fetch.swizzle = xenos::XE_GPU_TEXTURE_SWIZZLE_RGBA;
  fetch.dimension = xenos::DataDimension::k2DOrStacked;
  if (mip_address) {
    fetch.mip_address = mip_address >> 12;
    fetch.mip_max_level = 3;
  }
  const uint32_t words[] = {fetch.dword_0, fetch.dword_1, fetch.dword_2,
                            fetch.dword_3, fetch.dword_4, fetch.dword_5};
  for (uint32_t i = 0; i < 6; ++i) {
    registers[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + index * 6 + i] =
        words[i];
  }
}

bool BatchedLoadsNoticeConcurrentWrites(rex::memory::Memory &memory,
                                        bool invalidate_mips,
                                        bool fail_batch) {
  TestSharedMemory shared(memory);
  rex::graphics::RegisterFile registers;
  const uint32_t page = shared.page_size();
  const uint32_t base1 = 16 * page;
  const uint32_t mip1 = 48 * page;
  const uint32_t base2 = 96 * page;
  const uint32_t mip2 = 128 * page;
  SetTextureFetch(registers, 0, base1, mip1);
  SetTextureFetch(registers, 1, base2, mip2);
  TestTextureCache cache(registers, shared);
  cache.ArmInvalidation(
      invalidate_mips ? std::vector<uint32_t>{mip1, mip2}
                      : std::vector<uint32_t>{base1, base2});
  if (fail_batch) {
    shared.FailNextUpload();
  }

  cache.RequestTextures(3);
  cache.FinishInvalidation();
  CHECK(cache.load_count() == 2);
  CHECK(shared.upload_count() == 4);

  cache.RequestTextures(3);
  CHECK(cache.load_count() == (fail_batch ? 3 : 4));
  CHECK(shared.upload_count() == (fail_batch ? 5 : 6));
  for (uint32_t address : {base1, mip1, base2, mip2}) {
    CHECK(cache.LoadedVersion(address) == shared.CpuVersion(address));
  }
  cache.RequestTextures(3);
  CHECK(cache.load_count() == (fail_batch ? 3 : 4));
  CHECK(shared.upload_count() == (fail_batch ? 5 : 6));
  return true;
}

bool NewlyOutdatedComponentsAreNotMarkedLoaded(rex::memory::Memory &memory,
                                                bool first_loads_base) {
  TestSharedMemory shared(memory);
  rex::graphics::RegisterFile registers;
  const uint32_t page = shared.page_size();
  const uint32_t base1 = 16 * page;
  const uint32_t mip1 = 48 * page;
  SetTextureFetch(registers, 0, base1, mip1);
  SetTextureFetch(registers, 1, 96 * page, 128 * page);
  TestTextureCache cache(registers, shared);
  cache.RequestTextures(3);
  CHECK(cache.load_count() == 2);

  shared.SimulateWrite(first_loads_base ? base1 : mip1);
  cache.InvalidateOnSwizzle(2, first_loads_base ? mip1 : base1);
  cache.RequestTextures(3);
  CHECK(cache.load_count() == 3);
  CHECK(cache.load_components(2) == std::make_pair(first_loads_base, !first_loads_base));

  cache.RequestTextures(3);
  CHECK(cache.load_count() == 4);
  CHECK(cache.load_components(3) == std::make_pair(!first_loads_base, first_loads_base));
  CHECK(cache.LoadedVersion(base1) == shared.CpuVersion(base1));
  CHECK(cache.LoadedVersion(mip1) == shared.CpuVersion(mip1));
  cache.RequestTextures(3);
  CHECK(cache.load_count() == 4);
  return true;
}

bool StandaloneLoadRetriesAfterUploadFailure(rex::memory::Memory &memory) {
  TestSharedMemory shared(memory);
  rex::graphics::RegisterFile registers;
  const uint32_t page = shared.page_size();
  SetTextureFetch(registers, 0, 16 * page, 48 * page);
  TestTextureCache cache(registers, shared);
  shared.FailNextUpload();

  CHECK(!cache.LoadStandalone());
  CHECK(cache.load_count() == 0);
  CHECK(shared.upload_count() == 0);
  CHECK(cache.LoadStandalone());
  CHECK(cache.load_count() == 1);
  CHECK(shared.upload_count() == 2);
  CHECK(cache.LoadStandalone());
  CHECK(cache.load_count() == 1);
  CHECK(shared.upload_count() == 2);
  return true;
}

bool BatchUploadFailureRetriesOnNextDraw(rex::memory::Memory &memory) {
  TestSharedMemory shared(memory);
  rex::graphics::RegisterFile registers;
  const uint32_t page = shared.page_size();
  SetTextureFetch(registers, 0, 16 * page, 48 * page);
  TestTextureCache cache(registers, shared);
  shared.FailNextUploads(2);

  cache.RequestTextures(1);
  CHECK(cache.load_count() == 0);
  CHECK(shared.upload_count() == 0);
  cache.RequestTextures(1);
  CHECK(cache.load_count() == 1);
  CHECK(shared.upload_count() == 2);
  cache.RequestTextures(1);
  CHECK(cache.load_count() == 1);
  return true;
}

bool TextureRevisionsTrackCpuGpuAndCacheInvalidation(
    rex::memory::Memory &memory) {
  TestSharedMemory shared(memory);
  rex::graphics::RegisterFile registers;
  const uint32_t page = shared.page_size();
  const uint32_t base = 16 * page;
  const uint32_t mip = 48 * page;
  SetTextureFetch(registers, 0, base, mip);
  TestTextureCache cache(registers, shared);
  cache.RequestTextures(1);
  uint64_t revision = 0;
  uint32_t outdated = 0;
  CHECK(cache.ActiveRevision(0, revision, outdated));
  CHECK(revision == 0 && outdated == 0);

  shared.SimulateWrite(base);
  CHECK(cache.ActiveRevision(0, revision, outdated));
  CHECK(revision == 1 && outdated != 0);
  cache.RequestTextures(1);
  CHECK(cache.ActiveRevision(0, revision, outdated));
  CHECK(revision == 1 && outdated == 0);

  shared.RangeWrittenByGpu(mip, page);
  CHECK(cache.ActiveRevision(0, revision, outdated));
  CHECK(revision == 2 && outdated != 0);
  cache.RequestTextures(1);
  CHECK(cache.ActiveRevision(0, revision, outdated));
  CHECK(revision == 2 && outdated == 0);

  shared.ClearCache();
  CHECK(cache.ActiveRevision(0, revision, outdated));
  CHECK(revision >= 3 && outdated != 0);
  cache.RequestTextures(1);
  CHECK(cache.ActiveRevision(0, revision, outdated));
  CHECK(outdated == 0);
  return true;
}

bool PageRefreshReloadsCpuTexturesAndPreservesGpuTextures(
    rex::memory::Memory &memory) {
  TestSharedMemory shared(memory);
  rex::graphics::RegisterFile registers;
  const uint32_t page = shared.page_size();
  const uint32_t cpu_base = 16 * page;
  const uint32_t gpu_base = 96 * page;
  SetTextureFetch(registers, 0, cpu_base, 0);
  SetTextureFetch(registers, 1, gpu_base, 0);
  TestTextureCache cache(registers, shared);

  cache.RequestTextures(3);
  CHECK(cache.load_count() == 2);
  CHECK(shared.upload_count() == 2);
  shared.RangeWrittenByGpu(gpu_base, page);
  cache.RequestTextures(3);
  CHECK(cache.load_count() == 3);
  CHECK(shared.upload_count() == 2);

  shared.WriteWithoutNotification(cpu_base);
  shared.SetSystemPageBlocksValidWithGpuDataWritten();
  cache.RequestTextures(3);
  CHECK(cache.load_count() == 4);
  CHECK(shared.upload_count() == 3);
  CHECK(cache.LoadedVersion(cpu_base) == shared.CpuVersion(cpu_base));
  CHECK(cache.LoadedVersion(gpu_base) == shared.CpuVersion(gpu_base));
  cache.RequestTextures(3);
  CHECK(cache.load_count() == 4);
  CHECK(shared.upload_count() == 3);
  return true;
}

bool BackendLoadFailureCanBeRetried(rex::memory::Memory &memory,
                                    bool standalone) {
  TestSharedMemory shared(memory);
  rex::graphics::RegisterFile registers;
  const uint32_t page = shared.page_size();
  SetTextureFetch(registers, 0, 16 * page, 48 * page);
  TestTextureCache cache(registers, shared);
  cache.FailNextBackendLoad();

  if (standalone) {
    CHECK(!cache.LoadStandalone());
  } else {
    cache.RequestTextures(1);
  }
  CHECK(cache.load_count() == 1);
  CHECK(shared.upload_count() == 2);
  shared.SimulateWrite(16 * page);

  if (standalone) {
    CHECK(cache.LoadStandalone());
    CHECK(cache.LoadStandalone());
  } else {
    cache.RequestTextures(1);
    cache.RequestTextures(1);
  }
  CHECK(cache.load_count() == 2);
  CHECK(shared.upload_count() == 3);
  CHECK(cache.LoadedVersion(16 * page) == shared.CpuVersion(16 * page));
  CHECK(cache.LoadedVersion(48 * page) == shared.CpuVersion(48 * page));
  return true;
}

bool StandaloneLoadNoticesConcurrentWrite(rex::memory::Memory &memory,
                                          bool invalidate_mips) {
  TestSharedMemory shared(memory);
  rex::graphics::RegisterFile registers;
  const uint32_t page = shared.page_size();
  const uint32_t base = 16 * page;
  const uint32_t mip = 48 * page;
  SetTextureFetch(registers, 0, base, mip);
  TestTextureCache cache(registers, shared);
  cache.ArmInvalidation({invalidate_mips ? mip : base});

  CHECK(cache.LoadStandalone());
  cache.FinishInvalidation();
  CHECK(cache.load_count() == 1);
  CHECK(shared.upload_count() == 2);

  CHECK(cache.LoadStandalone());
  CHECK(cache.load_count() == 2);
  CHECK(shared.upload_count() == 3);
  CHECK(cache.LoadedVersion(base) == shared.CpuVersion(base));
  CHECK(cache.LoadedVersion(mip) == shared.CpuVersion(mip));
  CHECK(cache.LoadStandalone());
  CHECK(cache.load_count() == 2);
  CHECK(shared.upload_count() == 3);
  return true;
}

} // namespace

int main() {
  using rex::X_STATUS;
  rex::InitLogging();
  rex::Runtime runtime({});
  rex::RuntimeConfig config;
  config.tool_mode = true;
  if (runtime.Setup(std::move(config)) != X_STATUS_SUCCESS ||
      !runtime.memory()) {
    std::fprintf(stderr, "Failed to initialize the test runtime\n");
    return EXIT_FAILURE;
  }
  const bool batch_base =
      BatchedLoadsNoticeConcurrentWrites(*runtime.memory(), false, false);
  const bool batch_mips =
      BatchedLoadsNoticeConcurrentWrites(*runtime.memory(), true, false);
  const bool fallback_base =
      BatchedLoadsNoticeConcurrentWrites(*runtime.memory(), false, true);
  const bool fallback_mips =
      BatchedLoadsNoticeConcurrentWrites(*runtime.memory(), true, true);
  const bool single_base =
      StandaloneLoadNoticesConcurrentWrite(*runtime.memory(), false);
  const bool single_mips =
      StandaloneLoadNoticesConcurrentWrite(*runtime.memory(), true);
  const bool retry = StandaloneLoadRetriesAfterUploadFailure(*runtime.memory());
  const bool batch_upload_retry = BatchUploadFailureRetriesOnNextDraw(*runtime.memory());
  const bool revisions =
      TextureRevisionsTrackCpuGpuAndCacheInvalidation(*runtime.memory());
  const bool refresh_textures =
      PageRefreshReloadsCpuTexturesAndPreservesGpuTextures(*runtime.memory());
  const bool standalone_backend_retry =
      BackendLoadFailureCanBeRetried(*runtime.memory(), true);
  const bool batch_backend_retry =
      BackendLoadFailureCanBeRetried(*runtime.memory(), false);
  const bool delayed_mips =
      NewlyOutdatedComponentsAreNotMarkedLoaded(*runtime.memory(), true);
  const bool delayed_base =
      NewlyOutdatedComponentsAreNotMarkedLoaded(*runtime.memory(), false);
  if (!batch_base || !batch_mips || !fallback_base || !fallback_mips ||
      !single_base || !single_mips || !retry || !batch_upload_retry || !revisions ||
      !refresh_textures ||
      !standalone_backend_retry ||
      !batch_backend_retry || !delayed_mips || !delayed_base) {
    return EXIT_FAILURE;
  }
  std::puts("Texture invalidation checks passed.");
  return EXIT_SUCCESS;
}
