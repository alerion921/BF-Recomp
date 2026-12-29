// NativeXRenderer - see include/native_x_renderer/native_x_renderer.h.
//
// This file owns the hook dispatch: the game's hooks (hooks.h) call detail::Enter/Leave around the
// original function while a feature is on, and the features (trace.cpp, observer.cpp) see every call
// with whether it is nested in another hooked call, and the end of every frame.

#include <native_x_renderer/hooks.h>
#include <native_x_renderer/native_x_renderer.h>

#include <rex/logging/log_category.h>

#include <atomic>
#include <memory>
#include <string>
#include <string_view>

#include "internal.h"
#include "settings.h"
#include "observer.h"
#include "renderer.h"
#include "state.h"
#include "trace.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif


namespace native_x_renderer {
namespace internal {

uint32_t CurrentThreadId() {
#ifdef _WIN32
  return GetCurrentThreadId();
#else
  return 0;
#endif
}

}  // namespace internal

namespace {

bool g_trace = false;
bool g_observer = false;
bool g_renderer = false;
// The setters followed lean (D140): with the renderer alone.
bool g_lean = false;
// The guest GPU state, for the observer and the renderer (state.h).
std::unique_ptr<StateTracker> g_tracker;
std::atomic<uint32_t> g_frame{0};
std::atomic<uint32_t> g_render_thread{0};  // the thread that presents
thread_local int t_depth = 0;
// Whether this thread's outermost call, and so the calls nested in it, goes to the state tracker and the
// renderer: a device call, or a call that writes into the device's command buffer (kPackets). The others
// (Lock, Unlock, the cache flush) are only traced: games make them from other threads too, while the
// render thread is inside a device call, and the tracker's call stack is not shared between threads (D61).
thread_local bool t_tracked = false;
// This thread's outermost call is a setter followed lean (D140): its device and where its packets would start.
thread_local bool t_lean = false;
thread_local uint32_t t_lean_device = 0, t_lean_begin = 0;

// Recorded command buffers (DeviceLayout::recording_flags/recording_mask): the device of this thread's
// outermost recording call, and its write pointer at entry (the observer learns where the recorded buffers are).
const Profile* g_profile = nullptr;
uint32_t g_recording_flags = kUnknown;
uint8_t g_recording_mask = 0;
uint32_t g_command_buffer_write = kUnknown;
thread_local uint32_t t_recording_device = 0, t_recording_start = 0;

bool Recording(const internal::CallInfo& info, const PPCContext& ctx, const uint8_t* base) {
  if (!info.device || g_recording_flags == kUnknown || !g_recording_mask) return false;
  const uint32_t device = ctx.r3.u32;
  return device && (base[device + g_recording_flags] & g_recording_mask);
}

SurfaceSnapshot ReadSurfaceSnapshot(const uint8_t* base, uint32_t object, const ObjectLayout& layout) {
  SurfaceSnapshot s;
  if (!object || layout.surface_info == kUnknown || layout.surface_color_depth_info == kUnknown ||
      layout.surface_size == kUnknown) {
    return s;
  }
  s.object = object;
  s.surface_info = internal::Load32(base, object + layout.surface_info);
  s.info = internal::Load32(base, object + layout.surface_color_depth_info);
  uint32_t size = internal::Load32(base, object + layout.surface_size);
  s.width = layout.surface_width_minus_one.Get(size) + 1;
  s.height = layout.surface_height_minus_one.Get(size) + 1;
  return s;
}

}  // namespace

namespace internal {
GuestContext& Guest() {
  static GuestContext guest;
  return guest;
}
}  // namespace internal

// The commit the library was built from, as `git describe` named it when the build was configured (CMakeLists.txt);
// empty when the source is not a git checkout (a copy inside another repository).
#ifndef NATIVE_X_RENDERER_REVISION
#define NATIVE_X_RENDERER_REVISION ""
#endif

const char* Describe() {
  static const std::string text = [] {
    const std::string revision = NATIVE_X_RENDERER_REVISION;
    return std::string("NativeXRenderer ") + kVersionString + (revision.empty() ? "" : " (" + revision + ")") +
           ": gpu.driver = native draws with NativeXRenderer; trace and observer";
  }();
  return text.c_str();
}

const char* CallName(Call call) {
  return size_t(call) < kCallCount ? internal::Info(call).name : "?";
}

bool internal::Start(const Profile& profile, GpuHooks* graphics, void* native_window,
                     const std::filesystem::path& cache_root) {
  REXLOG_INFO("[native_x_renderer] profile: {} (XDK {})", profile.game, profile.xdk_version);
  g_profile = &profile;
  g_recording_flags = profile.device.recording_flags;
  g_recording_mask = profile.device.recording_mask;
  g_command_buffer_write = profile.device.command_buffer_write;
  g_trace = trace::Initialize(profile);
  g_observer = observer::Initialize(profile, graphics);
  g_renderer = renderer::Initialize(profile, graphics, native_window, cache_root);
  if (g_observer || g_renderer) g_tracker = std::make_unique<StateTracker>(profile);
  // The observer's verification wants every call; the renderer only those that changed what the tracker models.
  // The observer reads the tracker's register file; the renderer applies the tracker's records on its own thread.
  if (g_tracker) {
    g_tracker->set_skip_empty_calls(!g_observer);
    g_tracker->set_apply_locally(g_observer);
    g_tracker->set_keep_record(g_renderer);
  }
  g_lean = g_renderer && !g_trace && !g_observer && GetSettings().lean_setters.Get();
  detail::g_hooks_active = g_trace || g_observer || g_renderer;
  return g_renderer;
}

void internal::Stop() {
  detail::g_hooks_active = false;
  if (g_renderer) renderer::DetachTitle();
}

bool Renders() { return g_renderer; }

float LoadingProgress() { return renderer::LoadingProgress(); }

ShaderWork GetShaderWork() { return renderer::GetShaderWork(); }
void SetShaderRush(bool on) { renderer::SetShaderRush(on); }
void HoldPipelineCache(bool hold) { renderer::HoldPipelineCache(hold); }

double AspectFactor() { return g_renderer ? renderer::AspectFactor() : 1.0; }

void SetGameAspectBox(bool on) {
  if (g_renderer) renderer::SetGameAspectBox(on);
}

void BeginView(const float* scene_view_projection) {
  if (g_renderer) renderer::BeginView(scene_view_projection);
}

void EndViewGeometry() {
  if (g_renderer) renderer::EndViewGeometry();
}

void ResetTemporalHistory() {
  if (g_renderer) renderer::ResetTemporalHistory();
}

void SetMainActivity(bool on) {
  if (g_renderer) renderer::SetMainActivity(on);
}

namespace detail {

bool g_hooks_active = false;

void Enter(Call call, PPCContext& ctx, uint8_t* base) {
  const internal::CallInfo& info = internal::Info(call);
  const bool outermost = t_depth == 0;
  const bool recording = outermost && Recording(info, ctx, base);
  if (outermost && !recording && g_tracker && (info.device || (info.flags & internal::kPackets))) {
    // A game that commits its inline draws itself (an inlined EndVertices, D77): the draw its last BeginVertices
    // tracked is handed on as an EndVertices before the next device call, if the game committed it.
    if (const TrackedCall* tracked = g_tracker->TakeCommittedInlineDraw(base)) {
      uint64_t r3 = ctx.r3.u64;
      ctx.r3.u64 = tracked->device;
      if (g_trace) {
        trace::OnEnter(Call::kEndVertices, ctx, base, false, false);
        trace::OnLeave(Call::kEndVertices, ctx, base);
      }
      if (g_observer) observer::OnLeave(*tracked, *g_tracker);
      if (g_renderer) {
        renderer::OnEnter(Call::kEndVertices, ctx, base, false);
        renderer::OnLeave(*tracked, *g_tracker, ctx, base);
      }
      ctx.r3.u64 = r3;
    }
  }
  bool nested = t_depth++ > 0;
  if (!nested) {
    if (g_renderer && call == Call::kSetPixelShaderConstantF && GetSettings().dump_resolves.Get()) {
      const uint32_t dbg_start = ctx.r4.u32, dbg_count = ctx.r6.u32;
      if (dbg_start <= 3 && dbg_start + dbg_count > 3 && dbg_count < 64 && ctx.r5.u32) {
        static uint64_t dbg_seen[64]; static int dbg_count_seen = 0;
        const uint64_t dbg_key = (uint64_t(uint32_t(ctx.lr)) << 32) ^ (uint64_t(dbg_start) << 8) ^ dbg_count;
        bool dbg_found = false;
        for (int i = 0; i < dbg_count_seen; ++i) if (dbg_seen[i] == dbg_key) { dbg_found = true; break; }
        if (!dbg_found && dbg_count_seen < 64) {
          dbg_seen[dbg_count_seen++] = dbg_key;
          const uint32_t off = (3 - dbg_start) * 16;
          const float dbg_c0 = internal::LoadFloat(base, ctx.r5.u32 + off);
          uint32_t dbg_chain[8] = {};
          dbg_chain[0] = uint32_t(ctx.lr);
          if (ctx.r1.u32 >= 0x70000000u && ctx.r1.u32 < 0x80000000u) {
            uint32_t dbg_sp = internal::Load32(base, ctx.r1.u32);
            for (int dbg_i = 1; dbg_i < 8; ++dbg_i) {
              if (dbg_sp < 0x70000000u || dbg_sp >= 0x80000000u || (dbg_sp & 3)) break;
              dbg_chain[dbg_i] = internal::Load32(base, dbg_sp - 8);
              uint32_t dbg_next = internal::Load32(base, dbg_sp);
              if (dbg_next <= dbg_sp || dbg_next - dbg_sp > 0x20000u) break;
              dbg_sp = dbg_next;
            }
          }
          if (dbg_count == 1 && dbg_start == 3) {
            REXLOG_INFO("[nxr-rdbg4] psconst lr={:#x} start={} count={} c3=({},{},{},{}) ptr={:#x} sp={:#x} chain={:x},{:x},{:x},{:x},{:x},{:x},{:x},{:x}",
                        uint32_t(ctx.lr), dbg_start, dbg_count, dbg_c0,
                        internal::LoadFloat(base, ctx.r5.u32 + off + 4),
                        internal::LoadFloat(base, ctx.r5.u32 + off + 8),
                        internal::LoadFloat(base, ctx.r5.u32 + off + 12), ctx.r5.u32, ctx.r1.u32,
                        dbg_chain[0], dbg_chain[1], dbg_chain[2], dbg_chain[3], dbg_chain[4], dbg_chain[5],
                        dbg_chain[6], dbg_chain[7]);
          } else {
          REXLOG_INFO("[nxr-rdbg4] psconst lr={:#x} start={} count={} c3=({},{},{},{}) ptr={:#x}",
                      uint32_t(ctx.lr), dbg_start, dbg_count,
                      dbg_c0, internal::LoadFloat(base, ctx.r5.u32 + off + 4),
                      internal::LoadFloat(base, ctx.r5.u32 + off + 8), internal::LoadFloat(base, ctx.r5.u32 + off + 12),
                      ctx.r5.u32);
          }
        }
      }
    }
    t_tracked = (info.device || (info.flags & internal::kPackets)) && !recording;
    // A recorded command buffer call on another thread: its packets are noted when it returns, not tracked.
    t_recording_device = recording && g_command_buffer_write != kUnknown ? ctx.r3.u32 : 0;
    if (t_recording_device) t_recording_start = internal::Load32(base, t_recording_device + g_command_buffer_write);
    // D140: a setter with the renderer alone: where its packets would start, nothing else.
    if (g_lean && t_tracked && (info.flags & internal::kSetter) && g_tracker) {
      t_lean = true;
      t_lean_device = ctx.r3.u32;
      t_lean_begin = g_tracker->EnterLean(t_lean_device, base);
      return;
    }
  } else if (t_lean) {
    // A call inside the lean setter (a segment change in its reservation): the setter becomes a tracked call first.
    t_lean = false;
    g_tracker->PromoteLean(t_lean_device, t_lean_begin);
  }
  if (g_trace) {
    uint32_t render = g_render_thread.load(std::memory_order_relaxed);
    trace::OnEnter(call, ctx, base, nested, render && render != internal::CurrentThreadId());
  }
  // D171: a texture the GPU resolved into, locked by the game on the thread that draws: copied back into guest memory
  // before the lock returns.
  if (!nested && call == Call::kTextureLock && g_renderer &&
      g_render_thread.load(std::memory_order_relaxed) == internal::CurrentThreadId()) {
    renderer::OnTextureLock(ctx, base);
  }
  // D192: an occlusion query read by the game on the thread that draws: answered with its use's own count.
  if (!nested && call == Call::kQueryGetData && g_renderer &&
      g_render_thread.load(std::memory_order_relaxed) == internal::CurrentThreadId()) {
    renderer::OnQueryGetDataEnter(ctx);
  }
  if (!t_tracked) return;
  if (g_tracker && !nested && (info.flags & internal::kReplay)) {
    g_tracker->ExpectReplay([&ctx, base](const TrackedCall& draw) {
      if (g_observer) observer::OnLeave(draw, *g_tracker);
      if (g_renderer) renderer::OnLeave(draw, *g_tracker, ctx, base);
    });
  }
  if (g_tracker) g_tracker->Enter(call, ctx.r3.u32, base, nested);
  if (g_renderer) renderer::OnEnter(call, ctx, base, nested);
}

void Leave(Call call, PPCContext& ctx, uint8_t* base) {
  bool nested = --t_depth > 0;
  const internal::CallInfo& info = internal::Info(call);
  if (!nested && call == Call::kQueryGetData && g_renderer) renderer::OnQueryGetDataLeave(ctx, base);  // D192
  if (!nested && t_lean) {
    // D140: nothing to do unless the setter wrote packets; then they are read as a tracked call's.
    t_lean = false;
    if (const TrackedCall* tracked = g_tracker->LeaveLean(call, t_lean_device, t_lean_begin, base)) {
      if (g_renderer) renderer::OnLeave(*tracked, *g_tracker, ctx, base);
    }
    return;
  }
  if (g_trace) trace::OnLeave(call, ctx, base);
  if (!nested && t_recording_device) {
    // The write pointer holds the last dword written: the call's packets are (start, end].
    const uint32_t start = t_recording_start + 4, end =
        internal::Load32(base, t_recording_device + g_command_buffer_write) + 4;
    if (g_observer) observer::OnRecorded(start, end);
    if ((info.flags & internal::kDraw) && end > start && end - start < 0x10000 && g_profile) {
      // The surfaces this draw renders into, for its replay at RunCommandBuffer.
      const DeviceLayout& d = g_profile->device;
      std::array<SurfaceSnapshot, 5> surfaces{};
      if (d.render_targets != kUnknown && d.depth_stencil != kUnknown) {
        for (uint32_t i = 0; i < 5; ++i) {
          const uint32_t object =
              internal::Load32(base, t_recording_device + (i < 4 ? d.render_targets + 4 * i : d.depth_stencil));
          surfaces[i] = ReadSurfaceSnapshot(base, object, g_profile->objects);
        }
      }
      NoteRecordedDraw(internal::GpuAddress(start), internal::GpuAddress(end - 4) + 4, surfaces);
    }
    t_recording_device = 0;
  }
  if (g_tracker && t_tracked && (info.flags & internal::kReplay) && !nested) {
    // A recorded command buffer run: each recorded draw goes on as a draw of its own, in order, then the call.
    const TrackedCall* tracked = g_tracker->LeaveReplay(call, base, nested, [&](const TrackedCall& draw) {
      if (g_observer) observer::OnLeave(draw, *g_tracker);
      if (g_renderer) renderer::OnLeave(draw, *g_tracker, ctx, base);
    });
    if (tracked) {
      if (g_observer) observer::OnLeave(*tracked, *g_tracker);
      if (g_renderer) renderer::OnLeave(*tracked, *g_tracker, ctx, base);
    }
  } else if (g_tracker && t_tracked) {
    if (const TrackedCall* tracked = g_tracker->Leave(call, base, nested)) {
      if (g_observer) observer::OnLeave(*tracked, *g_tracker);
      if (g_renderer) renderer::OnLeave(*tracked, *g_tracker, ctx, base);
    }
  }
  if ((info.flags & internal::kFrameEnd) && !nested) {
    g_render_thread.store(internal::CurrentThreadId(), std::memory_order_relaxed);
    uint32_t frame = g_frame.fetch_add(1, std::memory_order_relaxed) + 1;
    if (g_trace) trace::OnFrameEnd(frame);
    if (g_observer) observer::OnFrameEnd(frame);
    if (g_renderer) renderer::OnFrameEnd(frame);
  }
}

}  // namespace detail

}  // namespace native_x_renderer
