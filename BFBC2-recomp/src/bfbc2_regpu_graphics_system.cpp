#include "bfbc2_regpu_graphics_system.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <unordered_set>
#include <vector>

#include <regpu/driver.h>
#include <regpu/regpu.h>

#include <rex/cvar.h>
#include <rex/filesystem/vfs.h>
#include <rex/kernel/xboxkrnl/video.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/kernel_state.h>
#include <rex/system/thread_state.h>
#include <rex/system/xmemory.h>
#include <rex/system/xthread.h>
#include <rex/system/xvideo.h>
#include <rex/ui/window.h>

#include "bfbc2_fbrb.h"
#include "bfbc2_host_diagnostics.h"
#include "bfbc2_online.h"
#include "bfbc2_regpu_boot.h"
#include "bfbc2_package_manifest.h"
#include "bfbc2_regpu_settings.h"
#include "bfbc2_shader_database.h"

// ReGPU graphics-thread entry points used during Host::staticShaders.
void BootPresent(const std::vector<uint8_t>& rgba);
bool ReGpuStopping();

REXCVAR_DEFINE_INT32(bfbc2_regpu_force_terminate_after_swaps, 0, "BFBC2/Debug",
                     "ReGPU only: call std::terminate after this many presented frames "
                     "to test the abort report (0 = off)");
REXCVAR_DEFINE_DOUBLE(
    bfbc2_regpu_guest_vblank_hz, 0.0, "BFBC2/Debug",
    "ReGPU guest vblank rate override in Hz (0 = use the guest video mode)")
    .range(0.0, 1000.0);

REXCVAR_DEFINE_STRING(bfbc2_upscaler, "off", "BFBC2/Graphics",
                      "ReGPU scene scaler before post-processing and HUD")
    .allowed({"off", "fsr1", "fsr3", "dlss"})
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_INT32(bfbc2_upscale_quality, 1, "BFBC2/Graphics",
                     "0 native AA, 1 quality, 2 balanced, 3 performance, 4 ultra performance")
    .range(0, 4).lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_DOUBLE(bfbc2_upscale_sharpness, 0.5, "BFBC2/Graphics", "FSR sharpening")
    .range(0.0, 1.0).lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_INT32(bfbc2_look, 0, "BFBC2/Graphics", "Stock, enhanced, vivid, toon, noir or WW2")
    .range(0, 5).lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_DOUBLE(bfbc2_saturation, 1.0, "BFBC2/Graphics", "Final image color saturation")
    .range(0.0, 2.0).lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_DOUBLE(bfbc2_brightness, 1.0, "BFBC2/Graphics", "Final image brightness")
    .range(0.5, 1.5).lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(bfbc2_enhance, false, "BFBC2/Graphics", "ReGPU local contrast pass")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_INT32(bfbc2_msaa, 1, "BFBC2/Graphics", "ReGPU samples per pixel")
    .range(1, 8).lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(bfbc2_lean_fetch, false, "BFBC2/Graphics", "Use simplified 2D texture sampling")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_INT32(bfbc2_shader_scope, 0, "BFBC2/Graphics",
                     "ReGPU shaders: background with level warmup, selected map, multiplayer, or all maps")
    .range(0, 3).lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(bfbc2_optimize_shaders, false, "BFBC2/Graphics",
                    "Optimize ReGPU shader bytecode at build time while retaining the pipeline library")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(bfbc2_async_shaders, true, "BFBC2/Graphics",
                    "ReGPU: skip a draw until its shader and pipeline finish compiling instead of freezing")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(bfbc2_frame_generation, false, "BFBC2/Graphics", "FidelityFX frame generation")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_INT32(bfbc2_ray_effects, 0, "BFBC2/Graphics", "DXR contact shadows (1), AO (2), or both (3)")
    .range(0, 3).lifecycle(rex::cvar::Lifecycle::kRequiresRestart);

namespace bfbc2 {
// Only the command processor writes the running ReGPU configuration.
static std::atomic<bool> refresh_display_settings{false};
void RefreshReGpuSettings() { refresh_display_settings.store(true); }

namespace {

// Battlefield: Bad Company 2. Default.xex, Splash.xex, and Game.xex share it.
// ReGPU's cache directory is fixed at regpu::Start, before the module loads,
// so InitializeShaderStorage checks the real title against this one.
constexpr uint32_t kTitleId = 0x454108A8;

constexpr uint32_t kGpuRegisterBase = 0x7FC80000;
constexpr uint32_t kPhysicalPageSize = 64 * 1024;
constexpr uint32_t kCpRbRptr = 0x01C4;
constexpr uint32_t kCpRbWptr = 0x01C5;
constexpr uint32_t kSnowParticleLightingWidth = 256;
constexpr uint32_t kSnowParticleLightingHeight = 32;
constexpr uint32_t kXenosFormatRgba32Float = 38;

// State used by ReGPU's callbacks. File-scope rather than members: ReGPU's
// threads cannot be stopped and may call in after the adapter is destroyed.
rex::memory::Memory* g_memory = nullptr;
rex::runtime::FunctionDispatcher* g_dispatcher = nullptr;
rex::system::KernelState* g_kernel_state = nullptr;
std::atomic<bool> g_shutting_down{false};
std::atomic<bool> g_instance_exists{false};
std::atomic<uint64_t> g_swaps{0};

std::mutex g_static_shader_mutex;
std::optional<EffectivePackageView> g_static_shader_packages;
std::filesystem::path g_static_shader_shared_package;
std::string g_static_shader_level;
enum class ShaderScope { Automatic, Selected, Multiplayer, All };
ShaderScope g_static_shader_scope = ShaderScope::Selected;

ShaderScope StartupShaderScope() {
  // Inventory scripts request one cache group per run.
  return std::getenv("REGPU_SHADER_CACHE_GROUP") ? ShaderScope::Selected :
         static_cast<ShaderScope>(REXCVAR_GET(bfbc2_shader_scope));
}

// Ring lifecycle, for the R4 check that a module's new ring replaces the old
// one without stale packets. The generation counts VdInitializeRingBuffer
// calls; the first swap after each one checks that the command processor
// reads the new ring. Guarded by g_ring_mutex, except the pending flag that
// the command processor's swap callback polls.
std::mutex g_ring_mutex;
uint32_t g_ring_generation = 0;
uint32_t g_ring_physical = 0;
uint32_t g_ring_dwords = 0;
uint32_t g_rptr_writeback_physical = 0;
uint32_t g_interrupt_callback = 0;
uint32_t g_interrupt_data = 0;
std::atomic<bool> g_ring_check_pending{false};

// Guest interrupt dispatches by source (0 vblank, 1 command processor), for
// the R4 vblank-pacing check: the rate is logged every 600 swaps.
std::atomic<uint64_t> g_vblank_interrupts{0};
std::atomic<uint64_t> g_cp_interrupts{0};

// Guest vblank rates. The splash and frontend play videos timed by vblanks,
// so they get the video mode rate. Gameplay presents on vblanks too, so it
// gets ReGPU's own fast cadence (0) and the frame cap sets the frame rate.
std::atomic<double> g_menu_vblank_hz{60.0};
std::atomic<double> g_gameplay_vblank_hz{0.0};
std::atomic<int> g_gameplay_vblank{-2};  // -2: ReGPU not running

std::mutex g_threads_mutex;
std::unique_ptr<std::vector<rex::system::object_ref<rex::system::XHostThread>>> g_threads;

std::string FoldPackagePath(std::string_view value) {
  std::string result(value);
  std::replace(result.begin(), result.end(), '\\', '/');
  std::transform(result.begin(), result.end(), result.begin(),
                 [](unsigned char character) {
                   if (character >= 'A' && character <= 'Z') {
                     return static_cast<char>(character - 'A' + 'a');
                   }
                   return static_cast<char>(character);
                 });
  while (!result.empty() && result.back() == '/') {
    result.pop_back();
  }
  return result;
}

uint64_t ReGpuShaderHash(const regpu::ScannedShader& shader) {
  uint64_t hash = 14695981039346656037ULL;
  const auto bytes = std::as_bytes(std::span(shader.code));
  for (std::byte value : bytes) {
    hash ^= std::to_integer<uint8_t>(value);
    hash *= 1099511628211ULL;
  }
  return hash ^ uint64_t(shader.pixel);
}

// Reuse the deduplicated Xbox microcode across launches, independent of GPU,
// upscaler and compiler settings. ReGPU owns the separate compiled caches.
constexpr uint64_t kShaderIndexVersion = 0x4243325348445201ULL;
constexpr uint64_t kMaxIndexBytes = 256ull << 20;

bool LoadShaderIndex(const std::filesystem::path& path, uint64_t revision,
                     std::vector<regpu::ScannedShader>& shaders) {
  std::ifstream file(path, std::ios::binary | std::ios::ate);
  if (!file || file.tellg() > std::streamoff(kMaxIndexBytes)) return false;
  file.seekg(0);
  auto read = [&](auto& value) {
    return bool(file.read(reinterpret_cast<char*>(&value), sizeof(value)));
  };
  uint64_t version, saved_revision, count;
  if (!read(version) || version != kShaderIndexVersion || !read(saved_revision) ||
      saved_revision != revision || !read(count) || !count || count > 100000) return false;

  std::vector<regpu::ScannedShader> loaded;
  loaded.reserve(count);
  for (uint64_t i = 0; i < count; ++i) {
    uint64_t hash;
    uint32_t words, pixel;
    if (!read(hash) || !read(pixel) || pixel > 1 || !read(words) || !words || words > 65536)
      return false;
    regpu::ScannedShader shader;
    shader.pixel = pixel != 0;
    shader.code.resize(words);
    if (!file.read(reinterpret_cast<char*>(shader.code.data()), words * sizeof(uint32_t)) ||
        ReGpuShaderHash(shader) != hash) return false;
    loaded.push_back(std::move(shader));
  }
  if (file.peek() != std::char_traits<char>::eof()) return false;
  shaders = std::move(loaded);
  return true;
}

bool SaveShaderIndex(const std::filesystem::path& path, uint64_t revision,
                     const std::vector<regpu::ScannedShader>& shaders) {
  auto temp = path;
  temp += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
  std::ofstream file(temp, std::ios::binary | std::ios::trunc);
  if (!file) return false;
  auto write = [&](auto value) {
    file.write(reinterpret_cast<const char*>(&value), sizeof(value));
  };
  write(kShaderIndexVersion);
  write(revision);
  write(uint64_t(shaders.size()));
  for (const auto& shader : shaders) {
    write(ReGpuShaderHash(shader));
    write(uint32_t(shader.pixel));
    write(uint32_t(shader.code.size()));
    file.write(reinterpret_cast<const char*>(shader.code.data()), shader.code.size() * sizeof(uint32_t));
  }
  file.close();
  if (file && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
  std::error_code ec;
  std::filesystem::remove(temp, ec);
  return false;
}

std::vector<regpu::ScannedShader> HostStaticShaders() {
  EffectivePackageView package_view;
  std::filesystem::path shared_package;
  std::string level_directory;
  ShaderScope scope;
  {
    std::lock_guard lock(g_static_shader_mutex);
    if (!g_static_shader_packages || g_static_shader_level.empty()) {
      REXLOG_ERROR("ReGPU shader precache has no effective package view");
      return {};
    }
    package_view = *g_static_shader_packages;
    shared_package = g_static_shader_shared_package;
    level_directory = g_static_shader_level;
    scope = g_static_shader_scope;
  }

  constexpr std::string_view shared_shader_path =
      "scenes/uibackground/shaders/single.res";
  constexpr std::string_view shared_shader_source = "async/startup-00.fbrb";
  if (!package_view.Find(shared_shader_source)) {
    package_view.sources.push_back(
        {.logical_path = std::string(shared_shader_source),
         .host_path = std::move(shared_package)});
  }
  // Discover levels from the active manifest including DLC replacements.
  // Keep a stable order across hosts, joins and rotations for the same set.
  constexpr std::string_view suffix = "/level-00.fbrb";
  std::vector<const EffectivePackageSource*> sources;
  uint64_t revision = package_view.dlc_version;
  bool cacheable = scope != ShaderScope::Selected;
  for (const auto& source : package_view.sources) {
    const auto path = FoldPackagePath(source.logical_path);
    if (path != shared_shader_source) {
      if (!path.starts_with("levels/") || !path.ends_with(suffix)) continue;
      const auto level = path.substr(0, path.size() - suffix.size());
      if (level.ends_with("_common")) continue;
      if (scope == ShaderScope::Selected && level != level_directory) continue;
      if (scope == ShaderScope::Multiplayer && level.starts_with("levels/sp_")) continue;
    }
    sources.push_back(&source);
    auto stamp = source.revision;
    if (!stamp) {
      // The disc startup archive can be outside the package manifest.
      std::error_code ec;
      stamp = uint64_t(std::filesystem::last_write_time(source.host_path, ec).time_since_epoch().count());
      if (ec) cacheable = false;
      stamp ^= std::filesystem::file_size(source.host_path, ec);
      if (ec) cacheable = false;
    }
    revision = (revision ^ stamp) * 1099511628211ULL;
  }
  const auto index = regpu::GetConfig().userDir /
      (scope == ShaderScope::All ? "bc2-all-shaders.bin" : "bc2-mp-shaders.bin");
  std::vector<regpu::ScannedShader> result;
  if (cacheable && LoadShaderIndex(index, revision, result)) {
    REXLOG_INFO("ReGPU: reused {} unique shaders from {} packages ({})",
                result.size(), sources.size(), index.filename().string());
    return result;
  }
  std::unordered_set<uint64_t> seen;
  size_t databases = 0;
  size_t level_databases = 0;
  size_t containers = 0;
  size_t malformed = 0;

  std::vector<uint8_t> progress;
  auto last_update = std::chrono::steady_clock::now() - std::chrono::seconds(1);
  for (size_t i = 0; i < sources.size(); ++i) {
    if (ReGpuStopping()) return {};
    const auto now = std::chrono::steady_clock::now();
    if (now - last_update >= std::chrono::milliseconds(200)) {
      last_update = now;
      if (DrawReGpuBootScreen(L"READING MAP SHADERS", uint32_t(i), uint32_t(sources.size()), progress))
        BootPresent(progress);
    }
    const auto& source = *sources[i];
    const auto source_path = FoldPackagePath(source.logical_path);
    const bool shared = source_path == shared_shader_source;
    const auto shader_path = shared ? std::string(shared_shader_path) :
        source_path.substr(0, source_path.size() - suffix.size()) + "/shaders/single.res";

    FbrbArchive archive;
    std::string error;
    if (!ReadFbrbArchiveIndex(source.host_path, archive, error)) {
      REXLOG_WARN("ReGPU shader precache cannot index '{}': {}", source.host_path.string(),
                  error);
      continue;
    }

    const FbrbEntry* database_entry = nullptr;
    for (const FbrbEntry& entry : archive.entries) {
      if (entry.active != kFbrbActiveEntry) {
        continue;
      }
      const std::string entry_path = FoldPackagePath(entry.path);
      if (entry_path == shader_path) {
        database_entry = &entry;
        break;
      }
    }
    if (!database_entry) {
      REXLOG_WARN("ReGPU: missing active shader database '{}' in {}", shader_path, source_path);
      continue;
    }
    if (FoldPackagePath(database_entry->resource_type) != "dx9shaderdatabase") {
      REXLOG_ERROR("ReGPU shader precache entry '{}' has resource type '{}'",
                   database_entry->path, database_entry->resource_type);
      continue;
    }

    std::vector<uint8_t> payload;
    if (!ReadFbrbPayload(archive, archive.uncompressed_payload_size, payload, error)) {
      REXLOG_ERROR("ReGPU shader precache cannot read '{}': {}", source.host_path.string(),
                   error);
      continue;
    }
    if (database_entry->payload_offset > payload.size() ||
        database_entry->payload_size >
            payload.size() - database_entry->payload_offset) {
      REXLOG_ERROR("ReGPU shader precache entry '{}' exceeds its package payload",
                   database_entry->path);
      continue;
    }

    XenonShaderDatabase database;
    const auto bytes =
        std::span(payload).subspan(database_entry->payload_offset,
                                   database_entry->payload_size);
    if (!ParseXenonShaderDatabase(bytes, database, error)) {
      REXLOG_ERROR("ReGPU shader precache cannot parse '{}': {}",
                   database_entry->path, error);
      continue;
    }
    ++databases;
    if (!shared) {
      ++level_databases;
    }

    const auto append = [&](const ShaderDatabaseShader& container, bool pixel) {
      ++containers;
      XenonShaderCode code;
      std::string parse_error;
      if (!ParseXenonShaderCode(container.code, code, parse_error) ||
          code.ucode.empty()) {
        ++malformed;
        REXLOG_WARN("ReGPU shader precache skipped {} shader {} in '{}': {}",
                    pixel ? "pixel" : "vertex", containers - 1,
                    database_entry->path,
                    parse_error.empty() ? "empty microcode" : parse_error);
        return;
      }

      regpu::ScannedShader shader;
      shader.pixel = pixel;
      shader.code.reserve(code.ucode.size());
      for (uint32_t word : code.ucode) {
        shader.code.push_back(std::byteswap(word));
      }
      if (seen.insert(ReGpuShaderHash(shader)).second) {
        result.push_back(std::move(shader));
      }
    };
    for (const ShaderDatabaseShader& shader : database.vertex_shaders) {
      append(shader, false);
    }
    for (const ShaderDatabaseShader& shader : database.pixel_shaders) {
      append(shader, true);
    }
  }

  if (!level_databases) {
    REXLOG_ERROR("ReGPU shader precache found no level databases (selected {})", level_directory);
    return result;
  }
  if (scope == ShaderScope::Selected) {
    // Start-ReGPUTest.ps1 checks the selected level and malformed count.
    REXLOG_INFO(
        "ReGPU shader precache found {} unique shaders in {} database(s) "
        "({} containers, {} malformed) for '{}'",
        result.size(), databases, containers, malformed, level_directory);
    return result;
  }
  if (cacheable && databases == sources.size() && !malformed && !result.empty() &&
      !ReGpuStopping() && !SaveShaderIndex(index, revision, result)) {
    REXLOG_WARN("ReGPU: cannot save shader index '{}'", index.string());
  }
  REXLOG_INFO(
      "ReGPU shader precache found {} unique shaders in {} of {} packages "
      "({} level databases, {} containers, {} malformed)",
      result.size(), databases, sources.size(), level_databases, containers, malformed);
  return result;
}

// Big-endian guest dword at a physical address; 0 when the address is 0.
uint32_t ReadPhysicalDword(uint32_t physical) {
  return physical ? _byteswap_ulong(*g_memory->TranslatePhysical<const uint32_t*>(physical)) : 0;
}

// MMIO ----------------------------------------------------------------------

uint32_t ReadRegisterThunk(void*, void*, uint32_t address) {
  return regpu::driver::ReadRegister((address & 0xFFFF) / 4);
}

void WriteRegisterThunk(void*, void*, uint32_t address, uint32_t value) {
  regpu::driver::WriteRegister((address & 0xFFFF) / 4, value);
}

// regpu::Host callbacks ------------------------------------------------------

uint32_t HostAlloc(bool physical, uint32_t size, uint32_t align) {
  const char* address_class = physical ? "physical" : "virtual";
  uint32_t address = 0;
  if (physical) {
    auto* heap = g_memory->LookupHeapByType(true, kPhysicalPageSize);
    if (!heap ||
        !heap->Alloc(size, std::max(align, kPhysicalPageSize),
                     rex::memory::kMemoryAllocationReserve | rex::memory::kMemoryAllocationCommit,
                     rex::memory::kMemoryProtectRead | rex::memory::kMemoryProtectWrite, false,
                     &address)) {
      address = 0;
    }
  } else {
    address = g_memory->SystemHeapAlloc(size, std::max(align, 16u),
                                        rex::memory::kSystemHeapVirtual);
  }
  if (!address) {
    REXLOG_ERROR("ReGPU: {} allocation of {} bytes (align {}) failed", address_class, size,
                 align);
  }
  return address;
}

void HostCreateThread(const char* name, void (*body)(PPCContext&)) {
  std::lock_guard lock(g_threads_mutex);
  if (g_shutting_down.load(std::memory_order_acquire)) {
    REXLOG_WARN("ReGPU: thread '{}' not created: shutdown began", name);
    return;
  }
  if (!g_threads) {
    REXLOG_ERROR("ReGPU: thread '{}' not created: host thread storage is unavailable", name);
    return;
  }
  auto thread = rex::system::object_ref<rex::system::XHostThread>(
      new rex::system::XHostThread(g_kernel_state, 128 * 1024, 0, [body]() {
        body(*rex::runtime::ThreadState::Get()->context());
        return 0;
      }));
  thread->set_name(name);
  const X_STATUS status = thread->Create();
  if (XFAILED(status)) {
    REXLOG_ERROR("ReGPU: cannot create guest thread '{}' ({:08X})", name, status);
    REX_FATAL("ReGPU cannot create its guest thread '{}'", name);
    return;
  }
  REXLOG_INFO("ReGPU: started guest thread '{}'", name);
  g_threads->push_back(std::move(thread));
}

void HostJoinThreads() {
  std::vector<rex::system::object_ref<rex::system::XHostThread>> threads;
  {
    std::lock_guard lock(g_threads_mutex);
    if (!g_threads) {
      return;
    }
    threads.swap(*g_threads);
  }
  for (const auto& thread : threads) {
    const X_STATUS status = thread->Wait(0, 0, 0, nullptr);
    if (XFAILED(status)) {
      REXLOG_ERROR("ReGPU: waiting for guest thread '{}' failed ({:08X})",
                   thread->name(), status);
    }
  }
  REXLOG_INFO("ReGPU: joined {} guest thread(s)", threads.size());
  {
    std::lock_guard lock(g_threads_mutex);
    g_threads.reset();
  }
}

uint32_t HostCurrentPcr() {
  return rex::system::XThread::GetCurrentThread()->pcr_ptr();
}

void HostGuestCall(PPCContext& ctx, uint32_t address) {
  if (g_shutting_down.load(std::memory_order_acquire)) {
    REXLOG_INFO("ReGPU: guest call to {:08X} skipped: shutdown began", address);
    return;
  }
  auto* thread_state = rex::runtime::ThreadState::Get();
  if (!thread_state || thread_state->context() != &ctx) {
    REXLOG_ERROR("ReGPU: guest call to {:08X} on a thread that does not own its context; "
                 "skipped",
                 address);
    return;
  }
  (ctx.r3.u32 == 0 ? g_vblank_interrupts : g_cp_interrupts).fetch_add(1,
                                                                      std::memory_order_relaxed);
  uint64_t args[] = {ctx.r3.u64, ctx.r4.u64};
  g_dispatcher->ExecuteInterrupt(thread_state, address, args, std::size(args));
}

regpu::Writeback HostResolveWriteback(const regpu::ResolveCopy& copy) {
  static const bool disabled =
      GetEnvironmentVariableW(L"REGPU_NO_GPU_VERTEX_RESOLVE_WRITEBACK", nullptr, 0) != 0;
  if (disabled || copy.depth || copy.width != kSnowParticleLightingWidth ||
      copy.height != kSnowParticleLightingHeight ||
      copy.format != kXenosFormatRgba32Float || copy.samples != 1 || copy.top != 0 ||
      copy.bottom != static_cast<int32_t>(kSnowParticleLightingHeight)) {
    return {};
  }

  static std::once_flag logged;
  std::call_once(logged, [] {
    REXLOG_INFO(
        "ReGPU: immediately writing back the 256x32 RGBA32F resolve consumed as "
        "snow-particle vertex data");
  });
  regpu::Writeback writeback;
  writeback.mode = regpu::Writeback::Mode::Now;
  return writeback;
}

// ExecuteInterrupt holds the global critical region, so no lock is taken
// here; only the active CPU is set, as ReXGlue's own dispatch does.
void HostInterruptLockAcquire(int cpu) {
  rex::system::XThread::GetCurrentThread()->SetActiveCpu(uint8_t(cpu));
}

void HostInterruptLockRelease() {}

std::string HostCpuUsage(double wall_seconds) {
  return ThreadCpuUsageText(wall_seconds);
}

// ReGPU's hang watchdog (no swap for 10 s, a renderer wait over 20 s) calls
// this; with LogState it reports the ring, last packet, wait, and callback.
void HostLogThreadStacks(const char* why) {
  {
    std::lock_guard lock(g_ring_mutex);
    REXLOG_WARN("ReGPU: hang report ({}): ring #{} {:08X} ({} dwords), rptr {} wptr {} "
                "writeback {}, callback {:08X} data {:08X}, {} swaps",
                why ? why : "", g_ring_generation, g_ring_physical, g_ring_dwords,
                regpu::driver::ReadRegister(kCpRbRptr), regpu::driver::ReadRegister(kCpRbWptr),
                ReadPhysicalDword(g_rptr_writeback_physical), g_interrupt_callback,
                g_interrupt_data, g_swaps.load());
  }
  REXLOG_WARN("ReGPU: thread stacks ({}):\n{}", why ? why : "", AllThreadStacksText(24));
  regpu::LogState();
}

std::string HostCurrentStack(int max_frames) {
  return CurrentStackText(max_frames);
}

void HostSlowFrame(double ms) {
  static std::atomic<uint64_t> count{0};
  const uint64_t n = ++count;
  if (n <= 20 || n % 100 == 0) {
    REXLOG_WARN("ReGPU: slow frame {:.1f} ms (#{})", ms, n);
  }
}

void TerminateHandler() {
  std::string detail = "ReGPU active (revision " + std::string(ReGpuRevision()) +
                       ")\nReGPU currentStack:\n" + CurrentStackText(24);
  WriteAbortReport("std::terminate", detail.c_str());
  regpu::LogCrashContext();
  std::abort();
}

// ReGPU installs its own terminate logger lazily from the command processor
// (on its first draw-worker query), so the handler is put back whenever it
// has been replaced.
void EnsureTerminateHandler() {
  if (std::get_terminate() == &TerminateHandler) {
    return;
  }
  static std::atomic<bool> installed{false};
  std::set_terminate(&TerminateHandler);
  REXLOG_INFO("ReGPU: {} the BFBC2 std::terminate handler",
              installed.exchange(true) ? "reinstalled" : "installed");
}

// On the first swap after a VdInitializeRingBuffer: the command processor
// must be reading the new ring, so both pointers lie inside it. ReGPU's state
// dump in regpu.log adds the last packet's address.
void CheckNewRing(uint64_t swaps) {
  if (!g_ring_check_pending.exchange(false, std::memory_order_acq_rel)) {
    return;
  }
  std::lock_guard lock(g_ring_mutex);
  const uint32_t rptr = regpu::driver::ReadRegister(kCpRbRptr);
  const uint32_t wptr = regpu::driver::ReadRegister(kCpRbWptr);
  const uint32_t writeback = ReadPhysicalDword(g_rptr_writeback_physical);
  const bool inside = rptr < g_ring_dwords && wptr < g_ring_dwords;
  const auto message = fmt::format(
      "ReGPU: ring #{} first swap (#{} overall): ring {:08X} ({} dwords), rptr {} wptr {} "
      "writeback {}, callback {:08X} data {:08X}",
      g_ring_generation, swaps, g_ring_physical, g_ring_dwords, rptr, wptr,
      writeback, g_interrupt_callback, g_interrupt_data);
  if (inside) {
    REXLOG_INFO("{}", message);
  } else {
    REXLOG_ERROR("{}; a pointer is outside the ring", message);
  }
  regpu::LogState();
}

void HostOnSwap(uint64_t frame) {
  if (refresh_display_settings.exchange(false)) {
    const auto cap = rex::cvar::Query<bool>("d3d12_present_frame_limiter")
        ? uint32_t(std::lround(std::clamp(
              rex::cvar::Query<double>("d3d12_present_frame_limiter_fps"), 30.0, 1000.0)))
        : 1000u;
    regpu::SetFrameLimit(cap, rex::cvar::Query<bool>("vsync"));
    regpu::GetConfig().showFps = rex::cvar::Query<bool>("show_fps_counter");
    const int filter = std::clamp(rex::cvar::Query<int32_t>("anisotropic_override"), -1, 5);
    regpu::SetAnisotropy(filter < 0 ? -1 : filter < 2 ? 0 : 1 << (filter - 1));
  }
  const uint64_t n = g_swaps.fetch_add(1) + 1;
  // Swaps come from the command processor alone, so these need no lock.
  static auto last_time = std::chrono::steady_clock::now();
  static uint64_t last_vblanks = 0, last_cp = 0;
  CheckNewRing(n);
  if (n == 1) {
    REXLOG_INFO("ReGPU: first guest swap received (frame {}), preparing graphics", frame);
  } else if (n == 2) {
    // The first onSwap runs before PrecompileAll on this same thread.
    SetOnlineGraphicsPending(false);
    REXLOG_INFO("ReGPU: first swap finished, online startup enabled");
    last_time = std::chrono::steady_clock::now();
    last_vblanks = g_vblank_interrupts.load(std::memory_order_relaxed);
    last_cp = g_cp_interrupts.load(std::memory_order_relaxed);
  } else if (n % 600 == 0) {
    const auto now = std::chrono::steady_clock::now();
    const double seconds = std::chrono::duration<double>(now - last_time).count();
    const uint64_t vblanks = g_vblank_interrupts.load(std::memory_order_relaxed);
    const uint64_t cp = g_cp_interrupts.load(std::memory_order_relaxed);
    REXLOG_INFO("ReGPU: {} frames presented; last {:.1f} s: {:.1f} fps, vblank interrupts "
                "{:.1f} Hz, command-processor interrupts {:.1f} Hz",
                n, seconds, (n == 600 ? 598 : 600) / seconds, (vblanks - last_vblanks) / seconds,
                (cp - last_cp) / seconds);
    last_time = now;
    last_vblanks = vblanks;
    last_cp = cp;
  }
  EnsureTerminateHandler();
  const int32_t terminate_after = REXCVAR_GET(bfbc2_regpu_force_terminate_after_swaps);
  if (terminate_after > 0 && n == uint64_t(terminate_after)) {
    REXLOG_WARN("ReGPU: forcing std::terminate after {} frames "
                "(bfbc2_regpu_force_terminate_after_swaps)",
                n);
    std::terminate();
  }
}

// Logging ------------------------------------------------------------------

std::string ReGpuSwitchesInEffect() {
  std::string out;
  wchar_t* block = GetEnvironmentStringsW();
  if (!block) {
    return out;
  }
  for (const wchar_t* entry = block; *entry; entry += wcslen(entry) + 1) {
    if (_wcsnicmp(entry, L"REGPU_", 6) != 0) {
      continue;
    }
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, entry, -1, nullptr, 0, nullptr, nullptr);
    std::string text(size_t(std::max(bytes - 1, 0)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, entry, -1, text.data(), bytes, nullptr, nullptr);
    out += out.empty() ? text : " " + text;
  }
  FreeEnvironmentStringsW(block);
  return out.empty() ? "none" : out;
}

// ReGPU creates its device on the default adapter (D3D12CreateDevice with no
// adapter), which is DXGI adapter 0.
void DefaultAdapter(std::string& name, std::string& driver) {
  name = "unknown";
  driver = "unknown";
  Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
  Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) ||
      FAILED(factory->EnumAdapters1(0, &adapter))) {
    return;
  }
  DXGI_ADAPTER_DESC1 desc{};
  if (SUCCEEDED(adapter->GetDesc1(&desc))) {
    char text[128] = {};
    WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, text, sizeof(text), nullptr, nullptr);
    name = text;
  }
  LARGE_INTEGER version{};
  if (SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &version))) {
    const uint64_t v = uint64_t(version.QuadPart);
    driver = std::to_string(v >> 48) + "." + std::to_string((v >> 32) & 0xFFFF) + "." +
             std::to_string((v >> 16) & 0xFFFF) + "." + std::to_string(v & 0xFFFF);
  }
}

}  // namespace

const char* ReGpuRevision() {
  return BFBC2_REGPU_REVISION;
}

void ConfigureReGpuStaticShaderScan(const EffectivePackageView& package_view,
                                    const std::filesystem::path& game_data_root,
                                    std::string_view level_directory) {
  std::lock_guard lock(g_static_shader_mutex);
  g_static_shader_scope = StartupShaderScope();
  if (g_static_shader_scope == ShaderScope::Automatic) {
    g_static_shader_packages.reset();
    REXLOG_INFO("ReGPU: restoring recorded pipelines in the background, warming on level opens");
    return;
  }
  g_static_shader_packages = package_view;
  g_static_shader_shared_package =
      game_data_root / "dist" / "xenon" / "async" / "startup-00.fbrb";
  g_static_shader_level = FoldPackagePath(level_directory);
  // The package overlay defaults to SP_01 even when hosting multiplayer.
  // Select the shader database independently of the game's mounted aliases.
  auto map = rex::cvar::Query<std::string>("online_host_map");
  const bool joining = !rex::cvar::Query<std::string>("online_join").empty();
  if (map.empty() && joining)
    map = rex::cvar::Query<std::string>("online_join_map");
  if (!map.empty() && map.size() <= 32 &&
      map.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") ==
          std::string::npos) {
    const auto level = "levels/" + FoldPackagePath(map);
    if (package_view.Find(level + "/level-00.fbrb")) {
      g_static_shader_level = level;
    } else {
      REXLOG_WARN("ReGPU: no installed level package for {}, keeping {}", map,
                  g_static_shader_level);
    }
  }
  const auto label = g_static_shader_scope == ShaderScope::Multiplayer ? "installed multiplayer maps" :
                     g_static_shader_scope == ShaderScope::All ? "all installed maps" : "selected map";
  REXLOG_INFO("ReGPU: preparing shaders for {} (selected {})", label, g_static_shader_level);
}

ReGpuGraphicsSystem::ReGpuGraphicsSystem() {
  if (g_instance_exists.exchange(true)) {
    REX_FATAL("Only one ReGPU graphics system may exist");
  }
}

ReGpuGraphicsSystem::~ReGpuGraphicsSystem() {
  BeginShutdown();
  g_instance_exists.store(false);
}

X_STATUS ReGpuGraphicsSystem::SetupPresentation(rex::ui::WindowedAppContext*) {
  presentation_ready_ = true;
  return X_STATUS_SUCCESS;
}

X_STATUS ReGpuGraphicsSystem::SetupGuestGpu(rex::runtime::FunctionDispatcher* function_dispatcher,
                                            rex::system::KernelState* kernel_state) {
  if (started_) {
    return X_STATUS_SUCCESS;
  }
  auto* runtime = rex::Runtime::instance();
  auto* window = runtime ? runtime->display_window() : nullptr;
  void* hwnd = window ? window->GetNativeWindowHandle() : nullptr;
  if (!hwnd) {
    REXLOG_ERROR("ReGPU needs the host window, but none exists (headless launch?)");
    return X_STATUS_UNSUCCESSFUL;
  }

  int texture_gamma_error = 0;
  if (!ApplyReGpuTextureGammaDefault(texture_gamma_error)) {
    REXLOG_ERROR("ReGPU: cannot enable BFBC2's texture gamma policy (CRT error {})",
                 texture_gamma_error);
    return X_STATUS_UNSUCCESSFUL;
  }
  int settled_draw_error = 0;
  bool settled_skip_rollback = false;
  if (!ApplyReGpuNoSettledSkipDefault(settled_draw_error,
                                      settled_skip_rollback)) {
    REXLOG_ERROR(
        "ReGPU: cannot apply REGPU_NO_SETTLED_SKIP default (CRT error {})",
        settled_draw_error);
    return X_STATUS_UNSUCCESSFUL;
  }
  if (settled_skip_rollback) {
    REXLOG_INFO(
        "ReGPU: settled opaque draw skipping restored by explicit "
        "REGPU_NO_SETTLED_SKIP=0 rollback");
  }
  // A cold multiplayer level brings ~200 new shaders (0.3-1.5 s each in FXC plus the
  // driver's pipeline compile). Waiting on each one froze the join/loading screen.
  if (REXCVAR_GET(bfbc2_async_shaders)) {
    // SetSwitch, not _putenv_s: REGPU_ASYNC_SHADERS is a static switch that may
    // already have read the environment.
    if (!std::getenv("REGPU_ASYNC_SHADERS")) {
      regpu::driver::SetSwitch("REGPU_ASYNC_SHADERS", true);
    }
    if (!std::getenv("REGPU_ASYNC_PIPELINES")) {
      regpu::driver::SetSwitch("REGPU_ASYNC_PIPELINES", true);
    }
    REXLOG_INFO("ReGPU: asynchronous shader and pipeline compilation (draws appear when ready)");
  }

  g_memory = function_dispatcher->memory();
  g_dispatcher = function_dispatcher;
  g_kernel_state = kernel_state;
  g_threads =
      std::make_unique<std::vector<rex::system::object_ref<rex::system::XHostThread>>>();

  if (!g_memory->AddVirtualMappedRange(kGpuRegisterBase, 0xFFFF0000, 0x0000FFFF, nullptr,
                                       &ReadRegisterThunk, &WriteRegisterThunk)) {
    REXLOG_ERROR("ReGPU: cannot register the GPU MMIO range {:08X}", kGpuRegisterBase);
    return X_STATUS_UNSUCCESSFUL;
  }

  rex::system::X_VIDEO_MODE video_mode{};
  rex::kernel::xboxkrnl::VdQueryVideoMode(&video_mode);
  const uint32_t width = video_mode.display_width;
  const uint32_t height = video_mode.display_height;
  // The ReXGlue draw scale is relative to console pixels. ReGPU starts at
  // the requested display size. Multiplying both made 1440p at 2x run at 5K.
#if BFBC2_GRAPHICS_PACK
  constexpr uint32_t resolution_scale = 1;
#else
  const uint32_t resolution_scale =
      uint32_t(std::clamp(rex::cvar::Query<int32_t>("resolution_scale"), 1, 7));
#endif
  const uint32_t render_width = width * resolution_scale;
  const uint32_t render_height = height * resolution_scale;
  const double refresh_hz = float(video_mode.refresh_rate);
  const double configured_guest_vblank_hz =
      rex::cvar::Query<double>("bfbc2_regpu_guest_vblank_hz");
  // Splash and frontend use the video mode rate; gameplay uses ReGPU's own
  // cadence (twice the frame cap), since 60 Hz caps BC2 at 30 fps. See
  // Bfbc2RegpuSetGameplayVblank.
  const double guest_vblank_hz =
      configured_guest_vblank_hz > 0.0 ? configured_guest_vblank_hz : refresh_hz;
  g_menu_vblank_hz.store(guest_vblank_hz);
  g_gameplay_vblank_hz.store(configured_guest_vblank_hz > 0.0 ? configured_guest_vblank_hz : 0.0);
  g_gameplay_vblank.store(-1);

  const int filter = std::clamp(rex::cvar::Query<int32_t>("anisotropic_override"), -1, 5);
  if ((REXCVAR_GET(bfbc2_lean_fetch) || filter >= 0) && !std::getenv("REGPU_LEAN_FETCH")) {
    _putenv_s("REGPU_LEAN_FETCH", "1");
  }
  const bool lean = std::getenv("REGPU_LEAN_FETCH") != nullptr;
  if (REXCVAR_GET(bfbc2_optimize_shaders) && !std::getenv("REGPU_BC2_OPTIMIZE")) {
    _putenv_s("REGPU_BC2_OPTIMIZE", "1");
  }
  if (std::getenv("REGPU_BC2_OPTIMIZE")) {
    REXLOG_INFO("ReGPU: optimized shader compilation enabled. Initial preparation may take longer.");
  }
  const std::filesystem::path user_dir = runtime->cache_root() / "regpu" /
                                         BFBC2_REGPU_CACHE_REVISION /
                                         (lean ? "lean" : "full") /
                                         fmt::format("{:08X}", kTitleId);
  std::error_code error;
  std::filesystem::create_directories(user_dir, error);
  if (error) {
    REXLOG_ERROR("ReGPU: cannot create cache directory '{}': {}", user_dir.string(),
                 error.message());
    return X_STATUS_UNSUCCESSFUL;
  }

  regpu::Config& config = regpu::GetConfig();
  config.width = render_width;
  config.height = render_height;
  config.aspectW = 0;
  config.aspectH = 0;
  config.fullscreen = false;  // the host window owns fullscreen
  config.vsync = rex::cvar::Query<bool>("vsync");
  // ReXGlue's present limiter is the frame cap; without it, ReGPU's cap is
  // effectively off (it never goes under 30 fps).
  config.maxFps = rex::cvar::Query<bool>("d3d12_present_frame_limiter")
                      ? uint32_t(std::lround(std::clamp(
                            rex::cvar::Query<double>("d3d12_present_frame_limiter_fps"), 30.0,
                            1000.0)))
                      : 1000;
  using Upscaler = regpu::Config::Upscaler;
  const std::string scaler = REXCVAR_GET(bfbc2_upscaler);
  config.upscaler = scaler == "dlss" ? Upscaler::Dlss :
                    scaler == "fsr3" ? Upscaler::Fsr3 :
                    scaler == "fsr1" ? Upscaler::Fsr1 : Upscaler::Off;
  config.quality = uint32_t(REXCVAR_GET(bfbc2_upscale_quality));
#if BFBC2_GRAPHICS_PACK
  config.frameGeneration = REXCVAR_GET(bfbc2_frame_generation);
#if BFBC2_HAS_DXR
  config.rayEffects = uint32_t(REXCVAR_GET(bfbc2_ray_effects));
#else
  if (REXCVAR_GET(bfbc2_ray_effects)) REXLOG_WARN("BC2 built without DXR support");
#endif
  if ((config.frameGeneration || config.rayEffects) &&
      config.upscaler != Upscaler::Dlss && config.upscaler != Upscaler::Fsr3) {
    REXLOG_INFO("BC2 effects require temporal scene data. Using FSR 3 native AA.");
    config.upscaler = Upscaler::Fsr3;
    config.quality = 0;
  }
#endif
  if (config.upscaler == Upscaler::Fsr1 && !config.quality) {
    config.quality = 1;  // No native-AA mode for spatial FSR.
  }
  config.sharpness = float(REXCVAR_GET(bfbc2_upscale_sharpness));
  config.enhance = REXCVAR_GET(bfbc2_enhance);
  config.colorGrade = uint32_t(REXCVAR_GET(bfbc2_look));
  config.saturation = float(REXCVAR_GET(bfbc2_saturation));
  config.brightness = float(REXCVAR_GET(bfbc2_brightness));
  const int samples = REXCVAR_GET(bfbc2_msaa);
  config.msaa = config.upscaler == Upscaler::Off &&
                        (samples == 2 || samples == 4 || samples == 8)
                    ? uint32_t(samples) : 1u;
  regpu::SetAnisotropy(filter < 0 ? -1 : filter < 2 ? 0 : 1 << (filter - 1));
  config.showFps = rex::cvar::Query<bool>("show_fps_counter");
  REXLOG_INFO("ReGPU: requested {}, quality {}, scene scale {:.3f}, MSAA {}x, "
              "local contrast {}, lean fetch {}. See regpu.log for actual dispatch.",
              scaler, config.quality, config.SceneScale(), config.msaa, config.enhance, lean);
  config.uploadRingMB = 0;
  config.userDir = user_dir;
  config.windowTitle = L"Battlefield: Bad Company 2";
  config.hostWindow = hwnd;

  regpu::Host& host = regpu::GetHost();
  host.base = g_memory->virtual_membase();
  host.physicalSection = nullptr;  // the safe copy path
  host.alloc = &HostAlloc;
  host.createThread = &HostCreateThread;
  host.joinThreads = &HostJoinThreads;
  host.currentPcr = &HostCurrentPcr;
  host.guestCall = &HostGuestCall;
  host.interruptLockAcquire = &HostInterruptLockAcquire;
  host.interruptLockRelease = &HostInterruptLockRelease;
  // Diagnostics only: none of these change guest rendering.
  host.cpuUsage = &HostCpuUsage;
  host.onSwap = &HostOnSwap;
  host.logThreadStacks = &HostLogThreadStacks;
  host.currentStack = &HostCurrentStack;
  host.slowFrame = &HostSlowFrame;
  if (StartupShaderScope() == ShaderScope::Automatic) {
    host.levelSequence = []() -> uint64_t {
      return rex::filesystem::level_open_sequence.load(std::memory_order_relaxed);
    };
  } else {
    host.staticShaders = &HostStaticShaders;
  }
  host.bootScreen = &DrawReGpuBootScreen;
  // ReGPU evaluates its explicit diagnostic size list only when the host
  // callback is null, so let that opt-in override the BFBC2 policy.
  if (GetEnvironmentVariableW(L"REGPU_RESOLVE_WRITEBACK", nullptr, 0) == 0) {
    host.resolveWriteback = &HostResolveWriteback;
  }
  // Left unset until BFBC2 evidence asks for them: rewriteShader, onDraw,
  // clearBeforeDraw, pipelineSeed.

  std::string adapter, driver;
  DefaultAdapter(adapter, driver);
  REXLOG_INFO(
      "Graphics system: ReGPU {} (experimental, D3D12); adapter '{}', driver "
      "{}; output "
      "{}x{} at {}x scale (guest/host window {}x{}), vsync {}, frame cap {}, "
      "video refresh "
      "{:.2f} Hz, guest vblank {:.2f} Hz; cache '{}'; REGPU_* switches: {}",
      ReGpuRevision(), adapter, driver, render_width, render_height,
      resolution_scale, width, height, config.vsync ? "on" : "off",
      config.maxFps, refresh_hz, guest_vblank_hz, user_dir.string(),
      ReGpuSwitchesInEffect());

  g_swaps.store(0);
  SetOnlineGraphicsPending(true);
  regpu::Start();
  regpu::driver::SetRefreshRate(guest_vblank_hz);
  EnsureTerminateHandler();
  started_ = true;
  REXLOG_INFO("ReGPU started on the host window with stop-and-join lifecycle support");
  return X_STATUS_SUCCESS;
}

void ReGpuGraphicsSystem::InitializeRingBuffer(uint32_t ptr, uint32_t size_log2) {
  std::lock_guard lock(g_ring_mutex);
  REXLOG_INFO("ReGPU: VdInitializeRingBuffer({:08X}, {}) = {} bytes", ptr, size_log2,
              1u << (size_log2 + 3));
  if (g_ring_generation) {
    REXLOG_INFO("ReGPU: ring #{} ({:08X}, {} dwords) replaced after {} swaps: rptr {} wptr {} "
                "writeback {}",
                g_ring_generation, g_ring_physical, g_ring_dwords, g_swaps.load(),
                regpu::driver::ReadRegister(kCpRbRptr), regpu::driver::ReadRegister(kCpRbWptr),
                ReadPhysicalDword(g_rptr_writeback_physical));
    regpu::LogState();
  }
  regpu::driver::InitializeRingBuffer(ptr, size_log2);
  ++g_ring_generation;
  g_ring_physical = ptr;
  g_ring_dwords = (1u << (size_log2 + 3)) / 4;
  const uint32_t rptr = regpu::driver::ReadRegister(kCpRbRptr);
  const uint32_t wptr = regpu::driver::ReadRegister(kCpRbWptr);
  if (rptr || wptr) {
    REXLOG_ERROR("ReGPU: ring #{} starts with rptr {} wptr {}, not 0", g_ring_generation, rptr,
                 wptr);
  }
  g_ring_check_pending.store(true, std::memory_order_release);
}

void ReGpuGraphicsSystem::EnableReadPointerWriteBack(uint32_t ptr, uint32_t block_size_log2) {
  std::lock_guard lock(g_ring_mutex);
  REXLOG_INFO("ReGPU: VdEnableRingBufferRPtrWriteBack({:08X}, {}) for ring #{}, was {:08X}", ptr,
              block_size_log2, g_ring_generation, g_rptr_writeback_physical);
  regpu::driver::EnableReadPointerWriteBack(ptr, block_size_log2);
  g_rptr_writeback_physical = ptr & 0x1FFFFFFF;
}

void ReGpuGraphicsSystem::SetInterruptCallback(uint32_t callback, uint32_t user_data) {
  std::lock_guard lock(g_ring_mutex);
  REXLOG_INFO("ReGPU: VdSetGraphicsInterruptCallback({:08X}, {:08X}), was ({:08X}, {:08X})",
              callback, user_data, g_interrupt_callback, g_interrupt_data);
  regpu::driver::SetInterruptCallback(callback, user_data);
  g_interrupt_callback = callback;
  g_interrupt_data = user_data;
}

void ReGpuGraphicsSystem::InitializeShaderStorage(const std::filesystem::path&, uint32_t title_id,
                                                  bool) {
  if (title_id != kTitleId) {
    REXLOG_ERROR("ReGPU: title {:08X} is not BFBC2 ({:08X}); its caches are under the BFBC2 "
                 "directory",
                 title_id, kTitleId);
    return;
  }
  REXLOG_INFO("ReGPU: title {:08X} matches its cache directory", title_id);
}

void ReGpuGraphicsSystem::BeginShutdown() {
  if (!started_ || g_shutting_down.exchange(true, std::memory_order_acq_rel)) {
    return;
  }
  REXLOG_INFO("ReGPU: shutdown began after {} presented frames; stopping GPU work",
              g_swaps.load());
  g_gameplay_vblank.store(-2);
  regpu::Stop();
  regpu::GetHost() = {};
  g_memory = nullptr;
  g_dispatcher = nullptr;
  g_kernel_state = nullptr;
  started_ = false;
  REXLOG_INFO("ReGPU: stopped; caches saved and all guest threads joined");
}

void ReGpuGraphicsSystem::Shutdown() {
  BeginShutdown();
}

}  // namespace bfbc2

// Called by the gameplay modules (bfbc2_frame_timing.cpp) through
// GetProcAddress, since they are separate DLLs. ReXGlue-only builds lack it.
extern "C" __declspec(dllexport) void Bfbc2RegpuSetGameplayVblank(bool gameplay) {
  const int state = gameplay ? 1 : 0;
  int previous = bfbc2::g_gameplay_vblank.load();
  do {
    if (previous == -2 || previous == state) return;
  } while (!bfbc2::g_gameplay_vblank.compare_exchange_weak(previous, state));
  regpu::driver::SetRefreshRate(gameplay ? bfbc2::g_gameplay_vblank_hz.load()
                                         : bfbc2::g_menu_vblank_hz.load());
}
