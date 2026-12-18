# BFBC2 ReGPU Feasibility and Integration Plan

Last updated: 2026-11-10

Status: implemented, default-off experimental track. ReXGlue D3D12/Vulkan
remains the default renderer and visual oracle. This plan does not replace the
[native rendering plan](./NativeRenderingPlan.md), whose long-term purpose is
to remove Xenos emulation through Frostbite-specific scene reconstruction.

Related documents:

- [Rendering](../Rendering.md)
- [Recompilation project survey](../RecompProjects.md#regpu-and-gpu-performance-survey)
- [Native rendering vertical-slice plan](./NativeRenderingPlan.md)
- [Graphics settings and resolution scaling](./GraphicsSettings.md)
- [Gameplay and regression testing](./Testing.md)
- [Known issues and investigations](./KnownIssues.md)

## Decision

ReGPU is a credible feasibility target because current standalone ReGPU has an
explicit ReXGlue guest ABI and FH1-ReImagined has demonstrated a working
ReXGlue host adapter. It is not a native Frostbite renderer: it still consumes
the Xenos PM4 stream, translates Xenos shaders, models EDRAM, and preserves
guest-visible GPU behavior.

The approved experiment is therefore:

1. Keep the existing ReXGlue D3D12 and Vulkan paths unchanged and available.
2. Add ReGPU only behind a Windows AMD64 build option and startup-only
   selection, both off by default.
3. Time-box host integration (R1-R4) and the first stable SP_02 gameplay frame
   to ten working days. The R0 baseline runs in parallel, outside the
   time-box, because it builds the digest/census tooling and baselines needed
   by later gates.
4. Continue only when correctness and measured performance gates pass.
5. Evaluate spatial and temporal upscaling only after base rendering parity.

Do not migrate BFBC2 from ReXGlue to XenonRecomp. ReGPU's ReXGlue ABI removes
the only renderer-related reason to take on that runtime migration.

## Reference hierarchy and provenance

### Game-agnostic implementation

The implementation source of truth is
[zer0ducksgiven/ReGPU `3fc85761`](https://github.com/zer0ducksgiven/ReGPU/tree/3fc857614b9d4db7f5e6e83bb03ce875f95e8b69)
(MIT):

- [`CMakeLists.txt`](https://github.com/zer0ducksgiven/ReGPU/blob/3fc857614b9d4db7f5e6e83bb03ce875f95e8b69/CMakeLists.txt)
  defines `REGPU_GUEST_ABI=rexglue`, optional FSR 3 and DLSS builds, and the
  Clang/D3D12 requirements.
- [`include/regpu/regpu.h`](https://github.com/zer0ducksgiven/ReGPU/blob/3fc857614b9d4db7f5e6e83bb03ce875f95e8b69/include/regpu/regpu.h)
  defines the renderer configuration and host callback contract.
- [`include/regpu/driver.h`](https://github.com/zer0ducksgiven/ReGPU/blob/3fc857614b9d4db7f5e6e83bb03ce875f95e8b69/include/regpu/driver.h)
  is the ReXGlue-facing bridge for ring setup, interrupts, refresh rate, live
  switches, and register MMIO.
- [`src/gpu/renderer.cpp`](https://github.com/zer0ducksgiven/ReGPU/blob/3fc857614b9d4db7f5e6e83bb03ce875f95e8b69/src/gpu/renderer.cpp)
  implements D3D12 rendering, resolves, texture caching, frame pacing, and the
  temporal-input reconstruction.
- [`src/gpu/hlsl.cpp`](https://github.com/zer0ducksgiven/ReGPU/blob/3fc857614b9d4db7f5e6e83bb03ce875f95e8b69/src/gpu/hlsl.cpp)
  contains the game-agnostic Xenos-to-HLSL translator and records unsupported
  memory exports.
- [`src/gpu/fsr3.cpp`](https://github.com/zer0ducksgiven/ReGPU/blob/3fc857614b9d4db7f5e6e83bb03ce875f95e8b69/src/gpu/fsr3.cpp)
  and [`src/gpu/dlss.cpp`](https://github.com/zer0ducksgiven/ReGPU/blob/3fc857614b9d4db7f5e6e83bb03ce875f95e8b69/src/gpu/dlss.cpp)
  show the optional temporal-upscaler inputs and vendor runtime boundaries.

Pin this exact standalone revision. Do not begin from a title-vendored fork.
It was the repository head when the mainline refresh was reviewed on
2026-11-10. Dated results below that name `57143cb7` remain historical
evidence from the prior pin; they have not been relabeled as new-pin results.

The [native rendering plan](./NativeRenderingPlan.md#reference-and-licensing-boundary)
records older ReGPU `5924641b` and PGR4-ReGPU `752dcff7` revisions as
algorithm references for its own delivery. Those pins do not govern this plan,
and these pins do not govern that one.

### PGR4 operational reference

[PGR4-ReGPU `f9ee9401`](https://github.com/zer0ducksgiven/PGR4-ReGPU/tree/f9ee9401f738e9f30d6e16e97c6b43a19356454c)
is the primary title-integration reference:

- [`src/regpu_host.cpp`](https://github.com/zer0ducksgiven/PGR4-ReGPU/blob/f9ee9401f738e9f30d6e16e97c6b43a19356454c/src/regpu_host.cpp)
  configures ReGPU, fills the host callback table, starts cache precompilation,
  and enables measured title-specific switches.
- [`thirdparty/ReGPU`](https://github.com/zer0ducksgiven/PGR4-ReGPU/tree/f9ee9401f738e9f30d6e16e97c6b43a19356454c/thirdparty/ReGPU)
  is PGR4's modified renderer copy, not the same source as standalone ReGPU.
- The current integration uses a 256 MiB upload ring because PGR4 menus can
  issue about 5,000 draws per frame.
- Draw workers, early fences, asynchronous command-list splits, lean fetch,
  and direct dynamic buffers are enabled only with PGR4-specific evidence.
- PGR4's fork introduced the 1 GiB texture budget, texture-pool fixes, and
  truthful-fence work. The reviewed standalone `3fc85761` now contains the
  generic texture-budget/eviction and fence/interrupt changes, but
  title-coupled policies and measurements still must not be copied.
- PGR4 forwards ReGPU's interrupt-lock callbacks to a real guest interrupt
  lock. BFBC2's no-op choice below is a deliberate divergence.
- PGR4 currently disables its normal FSR 1 selection because menus were drawn
  at conflicting scales. It does not ship the optional FSR 3 or DLSS builds.

Use PGR4 to identify integration responsibilities and validation hazards.
Do not copy its pipeline seed, shader hashes, fence policy, cache budget,
environment defaults, or gameplay hooks into BFBC2.

### ReXGlue adapter reference

FH1-ReImagined's merged
[ReGPU plugin](https://github.com/FH1-ReImagined/ForzaHorizon1-ReImagined/pull/622)
proves that the ReGPU host contract can be implemented on ReXGlue. That
repository is GPL-3.0, so its adapter is behavioral reference only unless this
project deliberately accepts the license obligation. Implement BFBC2's host
bridge against ReGPU's MIT API and BFBC2's own ReXGlue interfaces.

### Mainline refresh, 2026-11-10

BFBC2 moved from `57143cb79e8dd4de7b776c70867313cd0b1862f2` to
`3fc857614b9d4db7f5e6e83bb03ce875f95e8b69` after reviewing all 15
intervening commits. The adopted upstream work includes:

- texture eviction, free-block splitting, a default 1 GiB texture budget,
  category memory reporting, and `REGPU_TEXTURE_BUDGET_MB` /
  `REGPU_NO_TEXTURE_EVICT` controls;
- host-GPU-complete fences, interrupt handling that no longer waits behind
  those fences, worker-recorded occlusion queries, compile-thread wakeups for
  parked shaders, and explicit pipeline-creation failures;
- texture LOD modes, depth-only/color-surface interaction, upstream `k_16`
  fallback support, gamma-signed plain-resolve fetches, compressed-cube
  resolve exclusion, smaller vertex copies, and command replay at each new
  view;
- runtime fullscreen/MSAA setters; and
- the Xenia-derived routine provenance and BSD-3-Clause notice added by the
  new tip.

All 11 BFBC2 ReGPU patches apply strictly, in filename order, to a fresh
Windows checkout at the new pin. Nine patches are byte-identical to their
old-pin versions. The R16 patch was rebased over upstream's new `k_16`
entries while deliberately retaining BFBC2's native two-byte
`DXGI_FORMAT_R16_UNORM` path and full terrain-height precision; upstream's
rounded 16-to-8 decoder remains only the fallback. The dependent RGBA32F
patch was rebased over that table. The new translation-affecting patch hash
produces cache namespace
`3fc857614b9d4db7f5e6e83bb03ce875f95e8b69-25d1d5f98690`.

BFBC2 also defaults `REGPU_NO_SETTLED_SKIP` to `1`, so an opaque draw first
encountered after the game is settled waits for its shader/pipeline rather
than leaving a transient hole. `REGPU_NO_SETTLED_SKIP=0` is the explicit
rollback. ReGPU's `LiveSwitch` treats every nonempty value, including `0`, as
enabled, so the adapter removes that value from ReGPU's environment and logs
the normalization. This policy does not disable the intentional first-use
skip path for alpha-blended effects.

Separately, official ReXGlue commit
[`56cad34`](https://github.com/rexglue/rexglue-sdk/commit/56cad34b44557890ae4991cffe7aaa92432bb245)
was adapted to the pinned Skate SDK as
[`rexglue-physical-protect-range-validation.patch`](../../patches/rexglue-physical-protect-range-validation.patch).
It validates both the translated parent range and physical alias before
one-shot write-watch callbacks fire. The older SDK needs an additional
`PhysicalHeap` friendship. A failed cross-region protection regression proves
that the cached page remains valid and its deferred watch remains armed.
The [upstream notes](../UpstreamNotes.md#regpu-integration-upstream-candidates)
classify every remaining ReGPU patch as a focused PR, design issue, local
diagnostic, or title policy; no upstream artifact was opened in this pass.

## Findings that drive this plan

### ReGPU can shorten full-frame bring-up

If BFBC2's command stream is compatible, ReGPU attempts the complete guest
frame without first reconstructing terrain, characters, vehicles, destruction,
water, vegetation, particles, lighting, and UI. This could produce useful
performance and compatibility evidence much sooner than broad native-scene
coverage.

It does not remove Xenos emulation and is D3D12-only. A successful ReGPU path
would be an additional compatibility stack, not completion of the native
renderer or Vulkan parity.

### The host bridge is bounded

BFBC2 already uses Clang and C++23 on Windows. ReGPU checks only that the
compiler ID matches Clang and uses GNU-style flags, so the presets' `clang++`
driver is compatible even though ReGPU's error text names clang-cl. The
remaining host work is:

- abstract the `Vd*` ring and interrupt calls away from ReXGlue's concrete
  `GraphicsSystem`;
- forward the GPU register MMIO range to `regpu::driver`;
- provide guest allocation, `XHostThread`, PCR, and interrupt-dispatch
  callbacks;
- pass the existing host window, cache root, output settings, and refresh rate;
- keep ReGPU mutually exclusive with ReXGlue's native RHI, draw observers,
  texture overrides, and native renderer; and
- preserve Default.xex, Splash.xex, and Game.xex ring-buffer replacement.

Standalone ReGPU already resets the read and write pointers and increments a
ring generation under its ring mutex when a title installs a new ring. BFBC2's
own ring handoff fix lives in ReXGlue's command processor
([rexglue-primary-ringbuffer-handoff.patch](../../patches/rexglue-primary-ringbuffer-handoff.patch))
and does not apply to ReGPU. BFBC2 must still verify ReGPU's behavior across
its actual Splash-to-Game transition.

ReXApp creates the host window after `SetupPresentation` and calls
`Runtime::set_display_window` just before `Runtime::Setup`. The adapter
therefore calls `regpu::Start` from `SetupGuestGpu`, when the window handle is
available. `ReXApp::OnPreSetup` already lets a consumer substitute
`RuntimeConfig::graphics`; the SDK work is removing the unchecked casts, not
adding an injection point.

### In-tree linking has process-wide side effects

ReGPU is a static library that assumes it owns the process:

- The first `driver::SetRefreshRate` call installs a process-wide
  `std::set_terminate` handler, replacing the handler that writes BFBC2's
  abort report ([main.cpp](../../src/main.cpp)).
- Fatal renderer errors call `std::abort()`.
- Live switches are process-wide `REGPU_*` environment variables, some read
  when the library loads. An ambient variable left from another ReGPU title
  silently changes behavior.
- `REGPU_DEBUG` starts a loopback TCP control server, by default on port
  7341, for `tools/regpuctl.py`.
- Its own presenter window exits the process on `WM_CLOSE`. With
  `Config::hostWindow` set, the host owns window messages, but
  `regpu::SetWindowSize` can still resize the host window.
- Runtime shader compilation uses `fxc` through `d3dcompiler_47.dll`.
- The build requires the `py -3` launcher, which generates the FSR 1 header,
  and the FidelityFX headers even when upscaling is off. It links `onecore`,
  `ws2_32`, `winmm`, and `synchronization`.

The adapter must contain or explicitly accept each of these.

### ReXGlue-only tooling is unavailable under ReGPU

ReGPU has no ReXGlue provider, presenter, or ImGui path. When it is selected:

- the Escape runtime-settings menu, the F8 survey dialog used by
  `Start-SurveySession.ps1`, the F2/F3 overlays, and the console overlay are
  unavailable;
- presenter frame statistics and cadence logging are replaced by ReGPU's
  `onSwap`, `slowFrame`, and `cpuUsage` callbacks;
- the gameplay test's one-frame GPU trace and friendly-GPU-memory watch
  require the ReXGlue D3D12 command processor and report themselves
  unavailable; and
- the native renderer, draw observers, and texture overrides cannot run.

Oracle data that depends on these tools must come from ReXGlue runs.

### Correctness risks are title-specific

- ReGPU detects vertex-shader `eA`/`eM` memory exports but drops their writes.
  BFBC2 must prove that no required gameplay or rendering consumer depends on
  them.
- Resolves remain on the host GPU unless the host explicitly requests
  immediate or deferred guest-memory writeback. BFBC2 now requests immediate
  writeback for the traced full 256x32 RGBA32F particle-lighting table, which a
  later vertex fetch consumes from guest memory. Its temporal feedback also
  reinterprets the tiled resolve through a linear texture fetch; the local
  resolve-layout patch routes that fetch through current written guest memory
  instead of the logical host image. The bounded SP_02 temporal validation
  passed; broader-route policies for other resolve consumers remain open.
- Large texture sources use a sampled content hash unless full hashing is
  forced. This can conflict with BFBC2's existing stale-texture defects.
- Upstream ReGPU translates Xenos per-component texture gamma but leaves its
  runtime metadata mask opt-in. BFBC2's rifle-scope material is a proven user:
  the opaque draw is about five times brighter than ReXGlue with the mask
  disabled, while an existing `REGPU_TEXTURE_GAMMA=1` capture brings the
  post-glass HDR result close to the oracle. The BFBC2 adapter now supplies
  that value by default while preserving `REGPU_TEXTURE_GAMMA=0` as a
  rollback. It uses `_putenv_s`, not only the Win32 environment API, because
  ReGPU reads the C-runtime environment through `getenv`.
- Upstream can skip first-use alpha-blended draws and, once the game is
  settled, opaque draws while their shaders or pipelines compile. BFBC2 keeps
  blended-effect behavior but defaults `REGPU_NO_SETTLED_SKIP=1` to make
  settled opaque draws wait. An explicit `0` restores upstream behavior
  through the adapter normalization described above.
- With `bfbc2_async_shaders`, `regpu-zzzzzzzz-bc2-async-screen-passes.patch`
  still makes screen passes (tonemap, exposure, bloom) wait for their
  shaders. Skipping BC2's luminance pass left the adapted exposure dark.
- Fence timing that improves overlap can allow the title to overwrite memory
  before the host GPU consumes it. PGR4 needed overwrite tracing and a revised
  truthful-fence path.
- Upstream ReGPU has no complete stop-and-join API. BFBC2 now carries a local
  lifecycle patch with public `Stop()` and a host `joinThreads` callback. Its
  automated headless test joins the command processor, interrupt, vblank, and
  optional debug/log threads, and an optimized SP_02 normal close joined the
  live renderer and guest workers before BFBC2 released runtime state. Other
  integrations must implement `joinThreads` before they can safely release
  guest runtime state.
- No Frostbite title has established shader, EDRAM, resolve, or temporal
  compatibility.

### Temporal inputs exist, but the boundary is heuristic

ReGPU can provide depth, Halton jitter, reconstructed per-draw motion, history
reset, and scene color to FSR 3 or DLSS. Its default scene boundary is the
first complete full-width 1280x720 color resolve. Frostbite's deferred frame
may contain multiple full-resolution intermediate resolves, so temporal
upscaling requires a BFBC2 resolve census and likely a new explicit
title-supplied boundary hook.

The inspected FSR 3 path is super resolution, not frame generation.

## Goals

- Build standalone ReGPU against BFBC2's ReXGlue ABI without changing normal
  builds.
- Select ReGPU only at process startup and report the active graphics system.
- Render Default/Splash/Game transitions and a deterministic SP_02 frame.
- Record every unsupported shader, memory export, resolve writeback, skipped
  draw, device loss, and title-specific workaround.
- Establish paired ReXGlue D3D12, ReXGlue Vulkan, and ReGPU performance data.
- Decide with evidence whether ReGPU merits a maintained optional backend.
- If base parity succeeds, determine whether spatial FSR, FSR 3, or DLSS can
  receive valid BFBC2 inputs.

## Non-goals

- Replacing ReXGlue as the default graphics system.
- Migrating the recompilation runtime to XenonRecomp.
- Claiming that ReGPU removes Xenos emulation.
- Vulkan, Linux, ARM64, macOS, Steam Deck, or vkd3d-proton support.
- Running the existing BFBC2 native renderer on ReGPU.
- Importing PGR4 shaders, pipeline seeds, title hooks, or settings.
- Enabling asynchronous draw skipping as a correctness fallback.
- FSR frame generation, DLSS frame generation, or shipping vendor runtimes in
  the initial spike.
- Suppressing errors or falling back to ReXGlue after guest execution begins.
- ImGui overlays, the runtime-settings menu, or the survey dialog under ReGPU
  during the spike.

## Proposed architecture

```text
Startup setting: bfbc2_gpu_system=rexglue|regpu
                         |
             +-----------+-----------+
             |                       |
             v                       v
   Existing ReXGlue GraphicsSystem   BFBC2 ReGPU adapter
      D3D12 or Vulkan provider         IGraphicsSystem
             |                       |
             |              regpu::Config + regpu::Host
             |                       |
             |              regpu::driver Vd*/MMIO bridge
             |                       |
             |              standalone game-agnostic ReGPU
             |                       |
             +-----------+-----------+
                         |
                    host window
```

For the feasibility spike, link the adapter and ReGPU in-tree. BFBC2 already
has `RuntimeConfig::graphics`, so a dynamic GPU-plugin ABI is unnecessary for
the first result. Consider a separate `rexgpu-regpu.dll` only after the
backend passes the continuation gates and isolation has a measured benefit.

Proposed project-owned files:

- `src/bfbc2_regpu_graphics_system.h`
- `src/bfbc2_regpu_graphics_system.cpp`
- `src/bfbc2_regpu_settings.h`
- `src/bfbc2_regpu_settings.cpp`
- `tests/bfbc2_regpu_settings_test.cpp`
- `scripts/Start-ReGPUTest.ps1`
- `patches/rexglue-graphics-system-abstraction.patch`

Proposed dependency and cache locations:

- The pinned standalone MIT revision, fetched by
  [`cmake/bfbc2_regpu.cmake`](../../cmake/bfbc2_regpu.cmake) into
  `<build>/_deps/regpu-src` only when `BFBC2_ENABLE_REGPU=ON`. A
  `third_party/ReGPU` submodule was rejected because submodule initialization
  would download it for normal builds.
- FidelityFX SDK v2.4.0 (`7539ae8b`), sparse-fetched into
  `<build>/_deps/fidelityfx-src` with only the FSR 1 shader headers and the
  license. ReGPU does not name a FidelityFX version; v2.0.0 through v2.4.0 all
  have the layout it checks, and v2.4.0 was chosen as the newest.
- `cache/regpu/<ReGPU revision>-<translation patch hash>/<title id>/` for
  ReGPU-owned shader and pipeline caches.

Do not share cache files with ReXGlue or between incompatible ReGPU revisions.

## Configuration contract

Build-time:

- `BFBC2_ENABLE_REGPU=OFF` by default.
- Supported only on Windows AMD64 with Clang and D3D12. Enabling it for any
  other preset, including `win-arm64-*` and Linux, fails at configure time.
- Configure ReGPU with `REGPU_GUEST_ABI=rexglue`.
- Set `REGPU_REXGLUE_DIR` to the pinned SDK tree, which provides
  `include/rex/ppc/context.h`.
- Set `REGPU_FFX` to the exact FidelityFX `Kits/FidelityFX` folder expected by
  ReGPU's FSR 1 shader build. ReGPU requires it even with upscaling off.
- Require the Windows `py -3` launcher when ReGPU is enabled.
- Keep `REGPU_FSR3=OFF` and `REGPU_DLSS=OFF` until the temporal phase.

Startup:

- `bfbc2_gpu_system=rexglue` by default.
- `bfbc2_gpu_system=regpu` is rejected explicitly when ReGPU is not compiled.
- ReGPU requires or internally selects `gpu_backend=d3d12`; Vulkan is rejected.
- The dedicated test script selects ReGPU without changing saved player
  settings.
- The dedicated test script clears ambient `REGPU_*` environment variables
  before launch and sets only switches it names. `REGPU_DEBUG` requires an
  explicit script switch.
- Until R10, only the dedicated test script selects ReGPU. The normal
  launcher, including its Developer tab, does not expose it.

Runtime:

- Output resolution, fullscreen/window ownership, vsync, frame cap, cache
  root, and title are copied into `regpu::Config` before `regpu::Start`.
- `regpu::Start` runs from the adapter's `SetupGuestGpu`, after the host
  window exists.
- `Config::enhance=false`, `msaa=1`, `aspectW=aspectH=0`, and
  `upscaler=Off` during base bring-up. `uploadRingMB` stays at ReGPU's
  default until BFBC2 measurements justify a change.
- Keep upstream's 1 GiB texture budget provisionally. Measure BFBC2 streaming
  and eviction before setting a title-specific `REGPU_TEXTURE_BUDGET_MB`;
  `REGPU_NO_TEXTURE_EVICT` is diagnostic only.
- The active renderer, ReGPU revision, adapter, driver, output size, and
  every `REGPU_*` switch in effect are logged once.
- After the first `driver::SetRefreshRate` call, the adapter reinstalls a
  `std::terminate` handler that writes BFBC2's abort report and appends
  ReGPU's `currentStack` output.
- A ReGPU initialization failure is fatal for that launch. It must not be
  reported as success or switch graphics systems after guest execution starts.

## Host adapter contract

The adapter must provide:

| ReGPU input | BFBC2/ReXGlue source |
| --- | --- |
| `Host::base` | `Memory::virtual_membase()` |
| `Host::physicalSection` | `nullptr` initially; use the safe copy path |
| virtual allocation | `Memory::SystemHeapAlloc` |
| physical allocation | the 64 KiB physical heap with reserve and commit |
| guest-capable thread | `XHostThread` with the current `PPCContext` |
| current PCR | `XThread::GetCurrentThread()->pcr_ptr()` |
| guest interrupt call | `FunctionDispatcher::ExecuteInterrupt` with the `ThreadState` of the `XHostThread` that owns the `PPCContext` ReGPU passes |
| interrupt lock callbacks | no locking, because `ExecuteInterrupt` holds the global critical region; `interruptLockAcquire(cpu)` calls `XThread::SetActiveCpu(cpu)` to match ReXGlue's dispatch |
| shutdown gate | an adapter flag, set when shutdown begins, that turns `guestCall` and new guest-thread work into logged no-ops |
| register MMIO | `regpu::driver::ReadRegister` and `WriteRegister` |
| ring and interrupt exports | the corresponding `regpu::driver` functions |
| refresh rate | `VdQueryVideoMode` forwarded to `SetRefreshRate` |
| output window | `Runtime::display_window()->GetNativeWindowHandle()` |
| cache root | a ReGPU-specific child of `Runtime::cache_root()` |

Optional callbacks start disabled and are added only with evidence:

- `resolveWriteback`
- `rewriteShader`
- `onDraw`
- `clearBeforeDraw`
- `staticShaders`
- `pipelineSeed`

These diagnostic callbacks may be enabled immediately because they do not
change guest rendering behavior:

- `onSwap` for frame timing;
- `slowFrame`, `logThreadStacks`, and `currentStack` for the R4 watchdog and
  crash reports; and
- `cpuUsage` for R6 per-thread CPU measurement.

`bootScreen` is added with the R7 warm-up progress UI.

## ReXGlue abstraction work

Create one reproducible SDK patch rather than editing the submodule without a
patch record.

The patch must:

1. Add ring setup, read-pointer writeback, interrupt callback, and shader
   storage operations to `IGraphicsSystem`, with implementations in the
   existing `GraphicsSystem`.
2. Change `xboxkrnl_video.cpp` to call the interface instead of casting to
   the concrete `GraphicsSystem`.
3. Remove or guard the concrete casts in `ReXApp` used for provider,
   presenter, overlays, and shader-cache initialization.
4. Define `has_presentation()` and `SetupPresentation` for a graphics system
   that presents without a ReXGlue provider or presenter. Injection already
   works through `ReXApp::OnPreSetup`; ReGPU presents into the host window
   that ReXApp creates after `SetupPresentation`.
5. Preserve existing D3D12 and Vulkan behavior and test the stock path with
   ReGPU disabled.

Prefer interface methods or checked `dynamic_cast` over unchecked casts.
Do not make ReGPU types visible from the SDK.

## Phased work plan

### R0. Establish the oracle and measurement baseline

R0 runs in parallel with R1-R4 and is outside the ten-day time-box. Its
memory-export census must finish before the R4 gate is evaluated.

Tasks:

- Define a measurement profile separate from `Start-GameplayTest.ps1`'s
  defaults, which pace D3D12 at 30 FPS through the D3D12-only present limiter
  and host-clock vblank pacing:
  - no present limiter, and the same vsync and frame-cap policy on every
    backend, mapped to `Config::vsync` and `Config::maxFps` for ReGPU;
  - `resolution_scale=1` with no per-axis draw scale, matching ReGPU's fixed
    1280x720 render base;
  - `-DisableTextureOverrides` and native rendering off; and
  - a recorded `readback_resolve` mode.
- Define a fixed SP_02 input route with a stick script after the confirmed
  intro skip, rather than manual play.
- Add a guest-state digest over a named set of tracked guest state at fixed
  swap indices, plus a presented-frame digest.
- Run the route at least five times per ReXGlue backend in RelWithDebInfo.
  Report run-to-run noise for every timing field.
- Record adapter and driver, output size, frame count, median/p95/p99 frame
  time, per-thread CPU for the command processor, its workers, and the game
  thread, GPU time, draw and resolve counts, upload traffic, and peak
  dedicated/shared memory.
- Capture the full-screen resolve sequence, fences, queries, and CPU reads of
  resolved ranges.
- Complete a memory-export census on ReXGlue: count draws with `eA`/`eM`
  exports per shader, identify the destination ranges, and trace whether the
  CPU or a later draw consumes them.
- Record visual defects.

Gate:

- ReXGlue repeat runs produce identical guest-state digests at the chosen
  checkpoints. If they do not, the nondeterminism is characterized and the R5
  digest gate is restated against a measured tolerance before R5 starts.
- Measurement fields are populated; missing data is reported as missing, not
  zero.
- The memory-export census names every exporting shader and either a consumer
  or the evidence that none exists.
- Captures contain enough information to define the first ReGPU writeback and
  scene-boundary hypotheses.

R0 progress (2026-11-04). The measurement profile, fixed route, digest and
measurement-report tooling, five-run timing baselines, and memory-export
census are done. The raw digests were not repeatable, so their normalized R5
gate and resolve/CPU-read captures remain open. The visible baseline defects
are inventoried; fixing them is outside R0.

- Measurement profile and route. `Start-GameplayTest.ps1
  -MeasurementProfile -GpuBackend d3d12|vulkan` is the ReXGlue entry point;
  `Start-ReGPUTest.ps1 -MeasurementProfile` applies the same profile to
  ReGPU. Unless an executable/build directory is explicit, both select their
  RelWithDebInfo build. Normal `Start-GameplayTest.ps1` defaults are unchanged.
  The profile fixes:
  - windowed SP_02 with the confirmed one-shot intro skip;
  - vsync off, no D3D12 present limiter, no
    `vblank_no_vsync_use_present_limiter`, and host-clock vblank pacing;
  - ReXGlue's normal no-vsync guest cadence of 1,000 Hz, matched under ReGPU
    with the opt-in `bfbc2_regpu_guest_vblank_hz=1000` override (the ReGPU
    frame cap is effectively off at 1,000);
  - `resolution_scale=1` and both per-axis scales pinned to 1, native rendering
    off, texture overrides off, `readback_resolve=fast`, and mouse/keyboard
    input off.
  Profile-managed cvars and route settings cannot be replaced through
  `-ExtraArguments`; ambient `REX_*` values for those cvars are rejected
  because the runtime applies environment values after command-line values.
- The committed route starts three seconds after the confirmed skip. It holds
  full forward for 8 seconds, settles for 2 seconds, then uses the calibrated
  right-yaw and downward-pitch pulses from the native-rendering survey:
  `ly=32767@8000;@2000;rx=24000@300;@1500;rx=24000@300;@1500;rx=24000@300;@1500;rx=24000@300;@1500;rx=24000@200;@1500;ry=-24000@300;@1500;ry=-24000@300;@1500;ry=-24000@300;@1500;ry=-24000@200;@1500`.
  No manual input or connected controller input belongs in a measurement run.
  The required five-run ReXGlue baselines are recorded below.

- Visible baseline defects. `KnownIssues.md` remains the detailed inventory.
  In addition to the intermittent mission-2 black regions, missing
  first-person weapon body, corrupted collectible, transparency, and image
  quality reports, the user reports that the ReXGlue Vulkan path can omit
  first-person weapons and rigged or skinned models. The Vulkan-specific
  failures are recorded and deferred. They are not attributed to ReGPU,
  which is D3D12-only, and no Vulkan rendering fix was attempted during the
  CPU work.

- Measurement reporting. Every profile run owns a unique
  `out/runs/measurement-<run-id>.json` report with schema
  `bfbc2-measurement-report-v1`. The runtime writes it atomically at startup
  and every digest checkpoint. Startup and intermediate reports have
  `complete:false`; swap 9000 has `complete:true`. The launcher enables the
  D3D12 and Vulkan GPU timestamp buckets, allows 420 seconds by default, and
  stops only the launched process after reading the complete final report.
  A natural exit without a complete report, invalid JSON, or a timeout is an
  error.

  Every metric object has `status:"ok"` and its value fields, or
  `status:"missing"` and a reason. Available zero counts remain valid zeroes;
  unavailable values are never represented as zero. The report contains:
  - backend, final/current swap, wall time, observed output dimensions,
    adapter names, and driver versions;
  - guest `VdSwap` frame count and mean/median/p95/p99/maximum wall-frame
    milliseconds, plus average FPS and explicit reciprocal frame-time FPS
    equivalents. The first frame establishes the clock baseline, so a
    complete 9000-swap run normally has 8999 timing samples. Percentiles use
    linear interpolation between ordered samples;
  - cumulative Windows kernel-plus-user CPU seconds and average wall-time
    percent for the command processor, its matching worker threads, and the
    structurally identified main guest thread, with per-thread details;
  - mean ReXGlue command-processor GPU milliseconds and the number of
    completed timestamp samples, plus cumulative draw and render-target
    resolve counts;
  - observed texture-upload and deferred-buffer-copy bytes. Total upload
    traffic remains explicitly `missing` because ReXGlue has no counter for
    shared-memory upload bytes; and
  - peak per-process DXGI local and non-local usage, reported as dedicated
    and shared bytes and summed over enumerated adapters.

  ReGPU exposes no command-swap performance-counter observer through the
  current adapter API. Its GPU time, draw, resolve, and upload metrics
  therefore carry explicit missing reasons, while frame timing, thread CPU,
  output, adapter/driver, and DXGI memory remain available. A worker role is
  also missing when no matching worker thread is observed rather than being
  reported as zero CPU.

  Debug plumbing checks populated ReXGlue D3D12 GPU/draw/resolve metrics at
  swap 120 (`run-20261103-222127-010c9790`) and command/game-thread CPU at
  swap 30 (`run-20261103-222353-c65b5029`). ReGPU populated CPU and memory
  and marked its unexposed counters missing
  (`run-20261103-222623-b9ac00e9`). Vulkan's startup query results had not
  drained by swap 120, but a swap-600 run produced 74 GPU timestamp samples
  and exercised every ReXGlue report field with its intended status
  (`run-20261103-223038-4ee4c475`).

  The first full Vulkan baseline exposed two false zeroes: the generic
  resolve-call and deferred-buffer-copy-byte counters were written only by
  D3D12. [rexglue-vulkan-measurement-counters.patch](../../patches/rexglue-vulkan-measurement-counters.patch)
  now increments them at the equivalent Vulkan operations. A swap-600 smoke
  run reported 600 resolves and 2,351,624,174 deferred-copy bytes
  (`run-20261103-234200-14b3aefa`). The patch applies after the complete
  preceding SDK patch sequence in a clean `7eb0faf` worktree, and the
  RelWithDebInfo application rebuild passed.

- Five-run ReXGlue baseline (2026-11-03 through 2026-11-04). All ten accepted
  runs used the same `win-amd64-relwithdebinfo` executable, SHA-256
  `7319F066B5FA11FF2507929E0BA8FCAA1B4025743E0089A776BE843FCA805087`,
  1280x720 output, warm caches, and the fixed profile above. The DXGI adapter
  list and drivers were NVIDIA GeForce RTX 5070 `32.0.16.1742`, AMD
  Radeon(TM) Graphics `32.0.21043.5001`, and Microsoft Basic Render Driver
  `10.0.26100.9711`; the ReXGlue render backends selected the NVIDIA adapter.
  Every accepted run completed 9000 swaps and produced 8999 frame-time
  samples.

  Accepted D3D12 run IDs:
  `20261103-234336-4de11d19`, `20261103-234856-3ca85a84`,
  `20261103-235956-529e40b5`, `20261104-000515-6b31e259`, and
  `20261104-001029-a18fc6cc`.

  Accepted Vulkan run IDs:
  `20261104-001549-92c88f4c`, `20261104-002108-46917925`,
  `20261104-002629-810f7a59`, `20261104-003149-5673b398`, and
  `20261104-003711-d65e8b71`.

  Noise below is the sample standard deviation and coefficient of variation
  (CV) across the five complete runs. Min-max is also retained so tail
  excursions are not hidden by the mean.

  | Backend | Timing field | Mean | Min-max | Sample SD | CV |
  |---|---|---:|---:|---:|---:|
  | D3D12 | Wall time (s) | 309.004 | 304.692-312.080 | 3.808 | 1.232% |
  | D3D12 | Frame median (ms) | 33.423 | 33.288-33.532 | 0.121 | 0.363% |
  | D3D12 | Frame p95 (ms) | 37.905 | 36.206-39.209 | 1.551 | 4.092% |
  | D3D12 | Frame p99 (ms) | 53.172 | 47.221-58.703 | 4.881 | 9.179% |
  | D3D12 | GPU mean (ms) | 17.523 | 15.538-19.426 | 1.857 | 10.595% |
  | D3D12 | Command CPU (s) | 173.850 | 157.906-193.172 | 16.497 | 9.489% |
  | D3D12 | Command CPU (% wall) | 56.224 | 51.825-61.977 | 4.775 | 8.493% |
  | D3D12 | Game CPU (s) | 207.884 | 192.531-224.266 | 14.488 | 6.969% |
  | D3D12 | Game CPU (% wall) | 67.243 | 63.128-71.953 | 3.992 | 5.937% |
  | Vulkan | Wall time (s) | 309.796 | 305.919-317.637 | 4.727 | 1.526% |
  | Vulkan | Frame median (ms) | 33.314 | 33.270-33.391 | 0.049 | 0.146% |
  | Vulkan | Frame p95 (ms) | 38.701 | 36.624-45.091 | 3.611 | 9.331% |
  | Vulkan | Frame p99 (ms) | 57.808 | 48.737-68.883 | 8.111 | 14.031% |
  | Vulkan | GPU mean (ms) | 19.230 | 17.832-21.274 | 1.417 | 7.367% |
  | Vulkan | Command CPU (s) | 194.431 | 179.062-218.844 | 15.670 | 8.060% |
  | Vulkan | Command CPU (% wall) | 62.749 | 58.474-70.668 | 4.795 | 7.641% |
  | Vulkan | Game CPU (s) | 210.538 | 197.188-226.281 | 12.515 | 5.944% |
  | Vulkan | Game CPU (% wall) | 67.941 | 64.393-73.070 | 3.495 | 5.144% |

  Non-timing fields were populated as follows. Byte ranges are raw report
  values, not estimated allocations.

  | Backend | GPU samples | Draws | Resolves | Texture bytes observed | Deferred-copy bytes observed | Peak dedicated bytes | Peak shared bytes |
  |---|---:|---:|---:|---:|---:|---:|---:|
  | D3D12 | 8,999 | 22,779,198-26,422,614 | 246,766-246,932 | 448,050,981,376-448,466,684,416 | 354,013,050,880-355,044,153,344 | 913,575,936-924,585,984 | 246,792,192-263,569,408 |
  | Vulkan | 8,460-8,486 | 24,916,671-25,053,826 | 246,183-246,908 | 447,031,511,552-448,294,259,200 | 353,218,228,206-354,751,483,886 | 859,938,816-862,035,968 | 300,408,832-324,526,080 |

  No matching command-processor worker thread was created in any run, so that
  role is consistently `missing`. Complete upload traffic is also
  consistently `missing` because shared-memory upload bytes are not counted;
  the two observed components above remain available. Every other required
  measurement field is `ok`.

  Digest repeatability failed in a structured way. At swaps 3000, 6000, and
  9000, both the guest-state and presented-frame hashes were 5/5 unique on
  each backend. The campaign level, Game UI root (`0xDE193C90`), frontbuffer
  (`0x1F488000`), dimensions, and format were identical. The serialized
  simulation-clock root varied across three D3D12 and four Vulkan addresses,
  and hashes still differed among runs sharing an address, proving both
  allocation-layout and dynamic simulation/render divergence. Because SHA-256
  is all-or-nothing, these results do not define a defensible numeric hash
  tolerance. Exact raw-hash equality is therefore not an R5 acceptance gate.
  R5 remains blocked until the digest is versioned into normalized component
  fields (excluding allocation-address identity) and the upcoming captures
  establish a visual comparison metric and measured tolerance. Stable
  campaign/output metadata remains exact.

- Digest tooling. The profile enables `bfbc2_measurement_digest`, fixes
  `bfbc2_measurement_digest_checkpoints=3000,6000,9000`, and leaves
  `native_render_force_resolve_readback_max_length=0` except when the digest
  service arms it internally. The authoritative backend-neutral boundary is
  `VdSwap`, after its 64-dword packet is complete. A versioned byte stream
  contains:
  - the swap index, command-buffer address, frontbuffer-fetch address,
    frontbuffer address, dimensions, and format;
  - the 256-byte `VdSwap` packet and 24-byte frontbuffer-fetch header, which
    identify the submitted GPU boundary and displayed surface;
  - the 16-byte campaign-level string, which proves the same mission is
    active;
  - the Game UI singleton pointer and first 128 object bytes, which capture
    the stable gameplay/UI root while detecting allocation-layout drift; and
  - the simulation-clock singleton pointer and first 128 object bytes, which
    capture named temporal state rather than a host timestamp.
  Integers have an explicit serialization order; raw guest ranges retain
  their guest bytes. An unreadable range or null singleton reports the
  guest-state digest as `missing` with its named reason, never as zero-filled
  state.

  On ReXGlue, one swap before each checkpoint the service requests up to
  4 MiB of synchronous resolve readback. At the command-swap observer it
  hashes the raw synchronized 1280x720 8888 frontbuffer source
  (3,686,400 bytes), not a PNG, window capture, or post-composition image, and
  immediately restores the readback limit to zero. Guest and command swap
  indices must match. ReGPU currently has no equivalent post-resolve observer,
  so it emits `presented_frame_sha256=missing` with that reason while still
  producing the guest-state digest.

  `bfbc2_measurement_digest_test` covers checkpoint parsing and ordering,
  frame-format/size bounds, deterministic serialization, and sensitivity to
  every named field. `Initialize-Sdk.ps1` reapplied the full patch series from
  a clean SDK pin, and Debug and RelWithDebInfo builds passed. Short
  checkpoint-600 smoke runs populated both hashes on ReXGlue D3D12
  (`run-20261103-220310-2edd2227`) and Vulkan
  (`run-20261103-220402-68a9c41e`). ReGPU populated the guest-state hash and
  explicitly marked the presented hash missing
  (`run-20261103-220500-fda2702f`). These are plumbing checks, not the required
  five-run determinism baseline at the fixed checkpoints. The baseline above
  shows why the current monolithic hashes are diagnostics rather than an
  acceptance oracle.

- Census tooling. With `--memexport_census=true`,
  [rexglue-memexport-census.patch](../../patches/rexglue-memexport-census.patch)
  (default off; D3D12 and Vulkan) records every draw after shader analysis,
  before any later step that can drop it. For each draw whose vertex or pixel
  shader writes `eM`, it logs the shader pair and the destination ranges from
  the stream constants. It also keeps those ranges and flags any later draw
  whose vertex fetches, index buffer, or texture fetches (base and mips)
  overlap one, with the consumer shader and how many draws and swaps later
  it read. Every 600 swaps it logs the window and total counts, including
  how many distinct vertex and pixel shaders were analysed. A full table
  is logged every 3,000 swaps and at shutdown. CPU reads of exported ranges
  are not traced, because no export was found to trace. Draws dropped
  before `IssueDraw` (viz-query survey draws with `kill_pix_post_hi_z`) are
  not counted. ReXGlue drops those draws too, exports included.
- Static scan. [memexport_scan.py](../../scripts/research/memexport_scan.py)
  checks every vertex and pixel shader in a `Single.res` for an
  `alloc export` (memory) control-flow instruction or an ALU export to `eA`
  or `eM0-4`, using the control-flow bound of ReXGlue's analysis. As a
  decoder check, every vertex shader must have a position alloc and every
  pixel shader a colour alloc. Over all 34 shader databases in the game
  (every SP and MP level plus `Scenes/UIBackground`; SP_02 has 845 vertex
  and 1,922 pixel shaders, the 2,767 containers of R5's census): **0
  exporting shaders**, and the decoder check found no shader without its
  alloc.
- Runtime, ReXGlue (win-amd64-debug, NVIDIA GeForce RTX 5070, driver
  32.0.16.1742, default `Start-GameplayTest.ps1` profile):
  - D3D12 SP_02 (`run-20261103-204740-b3442e64`, CS_11 skip, 300 s):
    8,400 swaps, about 19.5 million draws, **0 exporting draws**.
  - Vulkan SP_02 (`run-20261103-211252-0987b5b0`, 300 s): 8,400 swaps,
    about 13.8 million draws by swap 6,000, 198 distinct vertex and 361
    distinct pixel shaders analysed, **0 exporting draws**.
  - D3D12 normal sequence (`normal-20261103-205642-eb2fb4b8`,
    `Start-NormalCampaign.ps1 -Flow new_game`, 420 s): Splash, the
    frontend, new campaign, the SP_01 load, the CS_03 skip, and SP_01
    gameplay. 12,000 swaps, about 27 million draws, **0 exporting draws**.
- Result. BFBC2 issues no memory exports on the census routes, and no
  shader in any level's shader database can write one. No exporting shader
  was found, so there is no consumer to name. The static scan does not
  cover shaders built into the executables. The runtime census covers
  those only on the routes above, and R5 repeats it on each validated
  level.

### R1. Pin dependencies and prove the isolated build

Tasks:

- Add the default-off CMake option and pinned standalone ReGPU dependency.
- Pin or reproducibly fetch the required FidelityFX source.
- Build ReGPU's link-check target with the ReXGlue guest ABI.
- Add licenses and exact revisions to the third-party notices.
- Record the `py -3`, FidelityFX header, and `d3dcompiler_47.dll` requirements
  in [SDK setup](./SdkSetup.md).
- Verify that ordinary BFBC2 builds do not download, compile, link, or package
  ReGPU when the option is off.

Gate:

- `win-amd64-debug` and `win-amd64-relwithdebinfo` build with ReGPU on.
- Enabling ReGPU on a `win-arm64-*` or Linux preset fails at configure time
  with an explicit message.
- A clean normal build with ReGPU off has unchanged targets and runtime files.
- No game-derived shaders, captures, or pipeline data enter source control.

R1 results (2026-11-03, Clang 23.1.3, CMake 4.4.4, Windows SDK 10.0.26100).
The R1-R4 time-box started with R1 on 2026-11-03 and ends after
2026-11-16, the tenth working day.

- `regpu_linkcheck` links in `win-amd64-debug` and
  `win-amd64-relwithdebinfo` build directories with ReGPU on, with no
  unresolved symbols. The FSR 1 shader header is generated through `py -3`
  and `fxc`. The full `bfbc2_recomp` build with ReGPU on is deferred to R3,
  because nothing links ReGPU before the adapter exists.
- The pinned SDK lacks `rex/ppc/func.h`, which ReGPU includes for
  `REX_FUNC`. A one-line compatibility header in `cmake/regpu_compat`
  forwards to `rex/ppc/context.h`, so ReGPU builds without modification.
- With the option off, reconfiguring `win-amd64-debug` produced the same
  build-target list as before the change, and nothing ReGPU-related appears
  under `_deps`.
- The ARM64 and Linux rejections are implemented but unverified. On this x64
  host, x64 Clang fails CMake's compiler check for `win-arm64-*` before the
  project runs, and Linux presets do not configure on Windows. Verifying them
  was deferred on 2026-11-03 until an ARM64 Windows or Linux host is used;
  it does not block any gate.
- `fxc` must be on `PATH`, because ReGPU's embed script calls it by name. The
  configure step checks this and names the newest Windows SDK copy it finds.

### R2. Generalize the ReXGlue graphics-system boundary

Tasks:

- Implement and apply the SDK abstraction patch described above.
- Add focused SDK tests with a minimal fake `IGraphicsSystem`.
- Exercise D3D12 and Vulkan startup, overlays, shader storage, and shutdown.
- Update the SDK initialization script to apply the new patch reproducibly.

Gate:

- No unchecked cast from an injected `IGraphicsSystem` to `GraphicsSystem`
  remains on the ReGPU-reachable path.
- Existing D3D12 and Vulkan tests and deterministic launches remain unchanged.
- Reapplying all SDK patches to the pinned clean SDK succeeds.

R2 progress (2026-11-03, Clang 23.1.3; SDK pin `f2523cf`, re-pinned to
`7eb0faf` below).

- [rexglue-graphics-system-abstraction.patch](../../patches/rexglue-graphics-system-abstraction.patch)
  adds `InitializeRingBuffer`, `EnableReadPointerWriteBack`,
  `SetInterruptCallback`, and `InitializeShaderStorage` to `IGraphicsSystem`
  as pure virtual methods, plus `provider()` and `presenter()` getters that
  return null by default. `GraphicsSystem` marks its existing methods
  `override`. The `static_cast`s in `xboxkrnl_video.cpp` (three) and
  `ReXApp` (three) are gone. No other SDK cast to `GraphicsSystem` remains;
  BFBC2's two in `bfbc2_gameplay_test.cpp` are checked `dynamic_cast`s.
  `trace_dump` and `trace_viewer` are not on the ReGPU path.
- `tests/unit/system/graphics_interface_test.cpp` injects a fake system with
  no provider or presenter: 4 test cases, 31 assertions pass.
- The rest of the SDK unit suite has failures outside this patch: 11 failed
  cases in codegen templates, migration scan, and cvar config, and the
  `[dispatcher]` tests hold a static `Memory`, so any later test that builds
  a `Memory` trips `assert_zero(active_memory_)` in `xmemory.cpp` and blocks
  on the CRT assert dialog. Run the suite as `"~[dispatcher]"` and
  `"[dispatcher]"` separately.
- Game launches against the patched SDK (pin `f2523cf` plus this patch,
  `win-amd64-debug`, default `Start-GameplayTest.ps1` profile, `-Level SP_02
  -TimeoutSeconds 150`): D3D12 (`run-20261103-182824-9bffeac5`) and Vulkan
  (`run-20261103-183110-f0439bb4`) both initialized shader storage,
  confirmed the CS_11 intro skip, and presented a steady 33.33 ms cadence
  until the timeout, which is how this script ends a run. The only error line,
  `GetProcAddress(001): ordinal out of bounds`, also appears in pre-patch
  runs. Another BFBC2 instance ran during the Vulkan launch, so its loading
  cadence is not a timing result. Graceful shutdown was not exercised (the
  script kills the process at timeout).
- SDK pin. `Initialize-Sdk.ps1` threw on `f2523cf` because that pin already
  committed the patch series, and later patches rewrite hunks of
  `rexglue-owned-synthetic-input.patch`, `rexglue-synthetic-stick-input.patch`,
  and `rexglue-graphics-memory-and-readback.patch`, so neither the forward nor
  the reverse check passes. The pin and its parents `adac1ef` and `bd227f4`
  were also not on the fork's remote, and its nested `imgui` and `sdl3`
  gitlinks pointed at local-only commits. Corrected on 2026-11-03, as for
  `f0facd0` in the
  [native-rendering plan](./NativeRenderingPlan.md#sdk-reproducibility):
  - The pin's changes that no patch reproduced are now
    [rexglue-silent-audio-pacing.patch](../../patches/rexglue-silent-audio-pacing.patch)
    and
    [rexglue-synthetic-input-packet-numbers.patch](../../patches/rexglue-synthetic-input-packet-numbers.patch),
    applied after the XContent trace patch.
  - `7eb0faf` plus the full series, including the abstraction patch, matches
    `f2523cf` plus the abstraction patch for every SDK file.
  - The submodule is re-pinned to the public `7eb0faf`. The local SDK
    checkout keeps `f2523cf` on branch `bfbc2-baked-f2523cf`.
  - `Initialize-Sdk.ps1` applies every patch on `7eb0faf` with exit code 0.
  - `win-amd64-debug` rebuilt on the re-pinned SDK
    (`rexglue-v0.8.2.94-dev.g7eb0faf`); a D3D12 SP_02 smoke launch
    (`run-20261103-183651-e134a314`) matched the earlier D3D12 run.

### R3. Implement the BFBC2 ReGPU host adapter

Tasks:

- Implement memory, thread, PCR, interrupt, MMIO, refresh, cache, and window
  callbacks.
- Register the ReGPU MMIO range `0x7FC80000-0x7FC8FFFF`.
- Route `VdSetGraphicsInterruptCallback`, `VdInitializeRingBuffer`, and
  `VdEnableRingBufferRPtrWriteBack` through the interface.
- Add the startup selector and dedicated test script, including the
  environment scrub.
- Disable BFBC2 native-renderer and texture-override registration when ReGPU
  is selected, with an explicit log explaining why.
- Implement the shutdown gate and the abort-report handler described above.
- Log callback failures and allocation errors with the requested size,
  alignment, and address class.

Gate:

- ReGPU starts on BFBC2's existing host window and receives MMIO and ring
  traffic.
- Default.xex reaches its first swap without a device error or silent draw
  skip.
- Closing the process saves caches, makes no guest call after shutdown begins,
  and does not introduce a new unhandled exception, while the missing ReGPU
  stop API remains explicitly logged.
- A forced `std::terminate` still writes BFBC2's abort report.

R3 progress (2026-11-03; ReGPU `57143cb7`, SDK `7eb0faf` plus patches,
`out/build/regpu-debug` Debug, NVIDIA GeForce RTX 5070, driver
32.0.16.1742, 1280x720 windowed, vsync off, frame cap 30 from the
`Start-GameplayTest.ps1` present limiter, guest refresh 60 Hz, no `REGPU_*`
switches except `REGPU_LOG_DIR`).

- Adapter: [bfbc2_regpu_graphics_system.cpp](../../src/bfbc2_regpu_graphics_system.cpp)
  follows the host adapter contract. Host threads are `XHostThread`s;
  `guestCall` checks that the `PPCContext` belongs to the calling thread's
  `ThreadState` before `ExecuteInterrupt`. Physical allocations use the
  64 KiB physical heap and virtual ones `SystemHeapAlloc`.
  `bfbc2_gpu_system` is resolved in `OnPreSetup` by
  [bfbc2_regpu_settings.cpp](../../src/bfbc2_regpu_settings.cpp), which
  rejects ReGPU when not compiled, with `gpu_backend=vulkan`, and with a
  native-renderer mode other than `off`.
  [Start-ReGPUTest.ps1](../../scripts/Start-ReGPUTest.ps1) wraps
  `Start-GameplayTest.ps1`.
- Cache directory: ReGPU fixes `Config::userDir` at `regpu::Start`, before
  the module and its title ID load, so the adapter uses BFBC2's title ID
  (`454108A8`) and `InitializeShaderStorage` checks the real one (it matched).
- Terminate handler: ReGPU installs its own `std::terminate` logger lazily
  from the command processor, after `SetRefreshRate`. The adapter installs
  its handler after `SetRefreshRate` and reinstalls it on any `onSwap` that
  finds it replaced (seen once per run, at the first frame).
- Shutdown: `Bfbc2RecompApp::OnShutdown` closes the gate and calls
  `regpu::SaveCaches` before the window is destroyed. After that, the first
  `currentPcr` call (the first guest-memory access of an interrupt
  dispatch) parks its thread, `guestCall`, `alloc`, and `createThread`
  become logged no-ops, and the thread objects are never released.
- SP_02 (`--skip_splash`): Game.xex set the interrupt callback, ring
  (`1FB212C0`, 32 KiB), and read-pointer writeback, presented its first
  frame 0.4 s later, and passed the CS_11 intro skip. ReGPU's log reports
  0 skipped draws at every 600-frame mark (frame 2400: 2,496 draws, 784
  shaders, 611 pipelines). The cold run
  (`run-20261103-185819-a382e63b`) compiled shaders in the background and
  took 107 s for its first 600 frames; with warm caches
  (`run-20261103-190112-2f8c924e`), 600 frames took 21 s.
- Visible defect (screenshot at 100 s, warm run): the scene fills only the
  top-left ~75% of the frame, and a flat pale band covers the right and
  bottom. Fixed in R4: a 4x-MSAA clear of a 1x half-resolution target (see
  R4, "Frame defect").
- Graceful close (`WM_CLOSE` at 100 s, `run-20261103-190112-2f8c924e`): the
  gate closed after 2,777 frames, the caches were saved (`pipelines.bin`
  152 MB, `pipelines.manifest`, `shadercache/`), the vblank interrupt thread
  parked on its next dispatch, and the process exited with code 0 and no
  abort report. The one error line,
  `BaseHeap::Release failed because address is not a region start`, also
  appears in earlier ReXGlue-only runs.
- Forced terminate (`-ForceTerminateAfterFrames 300`,
  `run-20261103-190326-a3de50f3`): exit code 3; `bfbc2_abort_report.txt`
  got a `std::terminate` entry with the ReGPU revision and `currentStack`,
  then the SIGABRT entry.
- Normal sequence (`-NormalSequence`, `run-20261103-190350-28c70b7b`):
  Default.xex makes no `Vd*` calls; Splash.xex set up the ring and presented
  from 2.8 s with 0 skipped draws. It stayed on the attract video for 150 s
  because the script does not press Start on the title screen, so the
  Splash-to-Game handoff was not reached. R4 needs a Start press there.
- Default build (`win-amd64-debug`, ReGPU off): no ReGPU fetch or DLL copy;
  `--bfbc2_gpu_system=regpu` stops in `OnPreSetup` with "needs a build
  configured with -DBFBC2_ENABLE_REGPU=ON".
- RelWithDebInfo (`out/build/regpu-relwithdebinfo`, same profile,
  `run-20261103-191507-ba569756`, warm caches): the full executable builds
  and links. SP_02 passed the CS_11 intro skip and held the 30 fps cap from
  the first 600-frame mark (frame 600 at 21.9 s, frame 4200 at 141.9 s) with
  0 skipped draws at every mark (about 2,500 draws, 809 shaders, 614
  pipelines, 291 textures at frame 4200). The startup line
  `OpenExistingHeapFromFileMapping failed 80070057; trying the view address`
  appears in every ReGPU run, Debug included, and ReGPU falls back to the
  view address.
- ReXGlue after the abort-report move out of `main.cpp`
  (`win-amd64-debug`, default `Start-GameplayTest.ps1` profile, `-Level SP_02
  -TimeoutSeconds 150`): D3D12 (`run-20261103-190842-6a391ff5`) and Vulkan
  (`run-20261103-191140-b210f06f`) both initialized shader storage, confirmed
  the CS_11 intro skip, and presented a 33.3-33.4 ms cadence until the
  timeout, as in R2. The D3D12 run overlapped the RelWithDebInfo build, so its
  jitter is not a timing result. The Vulkan run logged 304
  `TryGetPipelineCreationArgumentsForDescription failed:
  {vertex,pixel}_shader_not_found` errors, all within 4 ms during the
  pipeline-storage preload, then `Created 174 graphics pipelines from Vulkan
  storage (174 requested)`; none came after the preload. The cause is stale
  storage, not this change: the pipeline file (`454108A8.fbo.vk.xpso`)
  references shaders missing from `454108A8.xsh`, which were written by the
  two overlapping R2 Vulkan launches (see R2) and killed at timeout. The
  missing pipelines are recreated on demand.

### R4. Prove the executable and ring-buffer lifecycle

Tasks:

- Run Default.xex, Splash.xex, and Game.xex in the normal sequence.
- Verify each ring base, size, read pointer, write pointer, generation, and
  interrupt callback transition.
- Verify guest vblank pacing and read-pointer writeback.
- Add a watchdog that reports the last ring packet, wait reason, callback, and
  renderer state before declaring a hang. Use ReGPU's `slowFrame` and
  `logThreadStacks` callbacks for its renderer-side evidence.
- Run the title screen, loading transition, and deterministic SP_02 launch.

Ten-day continuation gate:

- The game reaches one stable, correctly presented SP_02 gameplay frame.
- Splash-to-Game ring replacement succeeds without stale packets.
- The completed R0 memory-export census shows no required consumer, and
  ReGPU's export counts on the same route match it.
- Failures are bounded to named shader, resolve, texture, or synchronization
  cases.

If this gate fails at the end of ten working days, park ReGPU and retain the
logs as research evidence.

R4 progress (2026-11-03, day 1; ReGPU `57143cb7`, SDK `7eb0faf` plus
patches, `out/build/regpu-debug` Debug, NVIDIA GeForce RTX 5070, driver
32.0.16.1742, 1280x720 windowed, vsync off, frame cap 30, guest refresh
60 Hz, no `REGPU_*` switches except `REGPU_LOG_DIR` unless named).

- Normal sequence. `Start-ReGPUTest.ps1 -NormalSequence` now runs
  `Start-NormalCampaign.ps1 -Flow new_game`. It taps Start only while
  Splash.xex is active, picks New Campaign and Normal, and skips SP_01's
  opening CS_03 once it is reported skippable. Saves go to a throwaway
  profile in the run's `regpu-*` folder. `-DriveToFirstCheckpoint` passes
  through. Runs: `normal-20261103-191933-18d84c30` (cold SP_01 caches, 300 s)
  and `normal-20261103-193026-b5406889` (420 s). Both went through the title
  screen, frontend, difficulty select, the frontend-to-SP_01 load, and the
  CS_03 skip. SP_01 gameplay then held 30 fps with about 3,800 draws a frame
  and 0 skipped from frame 7200 to the timeout (frame 10800).
- Ring lifecycle. The adapter now logs every `Vd*` transition with its
  previous value, and its own ring generation. On each new ring it checks
  that ReGPU zeroed `CP_RB_RPTR` and `CP_RB_WPTR`. On the first swap after
  each ring it checks that both pointers lie inside the new ring, and calls
  `regpu::LogState`. In `normal-20261103-193026-b5406889`:
  - Ring #1 (Splash): callback `82E28190`/`40101980`, ring `1FC9D000`
    (8,192 dwords), writeback `1FC9C03C`. First swap: rptr 34, wptr 67,
    writeback 34.
  - Splash cleared the callback (`00000000`), then Game set `82B5A4F0`/
    `D7031700`, ring `1FB212C0`, and writeback `1FCA603C`.
  - Ring #1 was drained when it was replaced after 683 swaps: rptr = wptr =
    writeback = 77.
  - Ring #2 started at rptr = wptr = 0. Its first swap (#684 overall, 6 ms
    later) had rptr 28, wptr 55, writeback 28, and Game's callback. No
    pointer left the new ring. ReGPU's "last packet" is the packet it is
    executing, in an indirect buffer outside the ring, so it does not show
    which ring is in use.
  - With no packet in flight, ReGPU's generation check (a packet that spans
    the replacement is dropped and its `rptr` is not carried over) was not
    exercised.
- Vblank pacing and writeback. The adapter counts guest interrupt dispatches
  by source and logs their rates every 600 swaps. SP_02
  (`run-20261103-194321-ae3ccbee`): after the first window (cold start and
  intro, 28.0 fps), every window read 30.0 fps, 60.0 Hz vblank, and 90.0 Hz
  command-processor interrupts. Interrupts raised and handled matched in
  every `LogState`. The read-pointer writeback equaled `CP_RB_RPTR` at every
  check (34, 77, 28, 12, 28).
- Hang watchdog. ReGPU's own watchdog (`hang: no VdSwap for 10 s`, and
  `hang: waiting 20 s on shader`) calls the adapter's `logThreadStacks`. That
  now logs a `hang report` line with the ring generation, base, size,
  pointers, writeback, interrupt callback and data, and swap count. It then
  logs every thread's stack, then `regpu::LogState` (last packet, wait
  reason, interrupts, draws). `slowFrame` is logged for the first 20 slow
  frames and every 100th after that; none fired in these runs. Both runs hit
  "no swap for 10 s" once or twice during the frontend-to-SP_01 load (rptr
  and wptr advancing, waiting on nothing), and the cold run also hit "20 s on
  shader". Swaps resumed each time, so these are slow loads, not hangs.
- Deterministic SP_02 launch (`run-20261103-194321-ae3ccbee`): CS_11 intro
  skip, 0 skipped draws through frame 4200.
- Skipped draw, classified (`REGPU_LOG_SKIPS=1`,
  `regpu-20261103-193758-d943e0bc`; `REGPU_TRACE_DRAWS=1200`,
  `regpu-20261103-194044-963c4773`). Exactly one draw per frame was skipped,
  in frames 940-1539 (about 20 s, in the frontend after Game loads): a line
  list (primitive 2, 8 indices, `vs 29dbcfe3c8ff629d ps 73e288fd1a235eb9`,
  full-screen scissor). ReGPU's index expansion has no line primitives. The
  same shader pair also issues an empty triangle list in that frame. What
  the four lines draw is not yet known; that belongs to R5. No other skips in
  any R4 run.
- `VdPersistDisplay` allocation, classified. In both normal-sequence runs,
  each title's startup logs `BaseHeap::AllocFixed failed to alloc range from
  host` / `PhysicalHeap::Alloc unable to pin physical memory`, then
  `MmFreePhysicalMemory type=0x1 addr=0x0` and `BaseHeap::Release: Attempt to
  free 0!`. These come right after Splash's and Game's ring setup.
  ReXGlue's `VdPersistDisplay` commits a 64-byte `kMemoryProtectNoAccess`
  block in the 16 KiB physical heap for the title to free. The failure
  appears only after ReGPU has opened its D3D12 heap over the 512 MB guest
  physical view (`OpenExistingHeapFromAddress1`). It is absent in direct
  SP_02 runs, where Game's call comes before that mapping, and absent in
  every ReXGlue run. The export still returns 1 with a null pointer, and the
  guest's free of 0 only logs. Classified as harmless. The cause is inferred
  from timing and call order, not traced to a `GetLastError` code. If it
  needs silencing, an SDK patch could allocate that block read-write.
- Frame defect, fixed (`regpu-20261103-195921-af2fd8d2` before,
  `regpu-20261103-200419-41ef20fe` after, `regpu-20261103-201029-549ea6dd`
  A/B; each a warm SP_02 run with `REGPU_CAPTURE_AT=90`, which writes
  `frame.png`, every resolve, and the frame's draw trace).
  - Resolve and present rectangles are not the cause. All 29 resolves of the
    traced frame have full-surface guest rectangles, and ReGPU maps each 1:1
    (scale 1.000). The frontbuffer resolve is 1280x720 to `1F488000`, the
    address in that frame's `VdSwap` packet. ReGPU presents only a
    frontbuffer resolved at exactly 1280x720, and it ignores the packet's
    width and height. The guest command stream is the same on both backends,
    so ReXGlue receives the same rectangles. Its presenter uses the
    packet's address and its 1280x720 size.
  - The depth resolve covers the whole frame, and the weapon and HUD draw
    everywhere. Only the far scene was replaced, by the 640x360
    half-resolution atmosphere target (EDRAM colour base `5A0`, surface
    `0A000280`, depth `710`). Its colour resolve (`0BC38000` in that run) was
    black in the top-left 320x176 and stale everywhere else.
  - Cause: the game clears that target in two texture-less rectangle-list
    draws (`prim 8`, `vte 300`, colour mask F, blend `00010001`). The first
    is a 1x strip, rows 352-360 at pitch 640. The second is (0,0)-(320,176)
    through a 4x view of the same base (surface `05020140`: pitch 320, MSAA
    4x), which covers the same EDRAM samples as 640x352 at 1x. ReGPU scales
    such rectangles from the view's layout to the surface's
    (`ForeignNativeMsaa`), but only when the surface itself is MSAA. Its
    other 1x case requires colour mask 0, for depth clears. So the 4x clear
    covered one quarter. ReXGlue's EDRAM emulation is sample-accurate across
    views and is not affected.
  - Fix: [`patches/regpu-foreign-1x-msaa-view.patch`](../../patches/regpu-foreign-1x-msaa-view.patch)
    also maps an MSAA view onto a 1x surface. `REGPU_NO_FOREIGN_1X=1` turns
    it off for A/B. With the fix, the target is fully cleared and the
    scene covers the whole frame (frame 2690: 2,499 draws, 0 skipped). With
    the switch on, the quarter-frame defect returns. RelWithDebInfo
    (`regpu-20261103-201303-7b81eca0`) is also correct (frame 2701, 0
    skipped). ReGPU patches are applied
    to the fetched checkout by `cmake/bfbc2_regpu_patch.cmake`, as
    FetchContent's patch step. It resets the checkout to the pin, removes
    untracked outputs from earlier patches, and applies every
    `patches/regpu-*.patch` in name order. It reruns when a patch changes, so
    an existing build directory picks the patch up on its next configure.
    The clean step is required because `git reset --hard` alone leaves files
    added by an earlier patch and makes reapplication fail. The fix is generic,
    not BFBC2-specific, and is a candidate for upstream.
  - ReXGlue D3D12 oracle (`run-20261103-200656-82b241ae`, same profile, client
    area at 100 s): the same view and coverage. ReXGlue's image has
    stronger haze over the far scene. That is not a pixel comparison: the
    window size and frame differ. A later matched investigation classified
    the difference as the missing 256x32 RGBA32F particle-lighting writeback
    recorded under R5 below.
- Memory-export counts compared with the R0 census.
  [`patches/regpu-memexport-draw-count.patch`](../../patches/regpu-memexport-draw-count.patch)
  counts draws whose vertex shader ReGPU flags as memory-exporting
  (`info.memExport`: an ALU write to `eA` or `eM0-4`; ReGPU drops those
  writes). It logs the first such draw, and every 600 frames the total,
  zero included, with the number of distinct exporting shaders. It only
  logs, so it has no A/B switch. On the deterministic SP_02 launch
  (`regpu-20261103-210712-f300c557`, Debug, 300 s): 8,400 frames, about
  2,500 draws a frame, 0 skipped, **0 memory-exporting draws**, which
  matches the R0 census. ReGPU does not flag pixel-shader exports at all.
  Its translator ignores export registers above 3 in pixel shaders. The R0
  census and static scan found none, so this does not matter for BFBC2,
  but it is a generic gap to report upstream.
- Continuation gate decision (2026-11-03, day 1): **pass**. The fixed
  4x-view/1x-surface clear produces a stable, full-frame SP_02 scene with no
  skipped draws; Splash's ring, drained when it was replaced, gives way to
  Game's zeroed ring with no stale pointer; and ReGPU's zero exporting draws
  on SP_02 match the completed R0 census. Two parts were not exercised.
  With no packet in flight at the handoff, ReGPU's drop of a packet that
  spans the replacement was not tested. ReGPU's export count was compared
  only on SP_02, not on the census's normal-sequence route. R5 covers both
  (see below). The former haze difference is classified; its static colour
  correction and resolved-fetch follow-up are locally implemented and passed
  bounded SP_02 temporal acceptance. The frontend-only line-list skip remains
  a named R5 case. The classified
  `VdPersistDisplay` allocation log does not affect the guest or the presented
  SP_02 frame.
  R5 must not begin until the remaining R0 repeat baselines, reporting,
  captures, and defect classification are complete.

### R5. Establish BFBC2 rendering correctness

Tasks:

- Extract the microcode from the 2,767 shader containers in SP_02's
  `Levels/SP_02/shaders/Single.res` and run it through ReGPU's translator
  without committing game data; classify every failure. The containers wrap
  the microcode in a D3DX header, as described in
  [file formats](../FileFormats.md). Repeat the census for each additional
  level as it is validated.
- Compare draw, index, shader, target, and resolve counts with the ReXGlue
  oracle under the R0 measurement profile.
- Start with full texture hashing for correctness. Enable sampled hashing only
  after an A/B proves no stale content.
- Trace which resolved ranges the CPU reads and implement the narrowest
  `resolveWriteback` policy. Immediate writeback requires proof that the guest
  cannot tolerate deferred data. SP_02 now has one proven GPU consumer:
  a same-frame vertex fetch reads a rotating 256x32 RGBA32F particle-lighting
  resolve. ReGPU's host-resident texture cannot satisfy that raw fetch, so the
  BFBC2 host requests immediate writeback only for a full, one-sample colour
  resolve of that exact size and format. The rollback switch is
  `REGPU_NO_GPU_VERTEX_RESOLVE_WRITEBACK=1`. The same table is also sampled as
  a linear feedback texture even though resolve storage is tiled.
  [`patches/regpu-zzzz-resolve-fetch-layout.patch`](../../patches/regpu-zzzz-resolve-fetch-layout.patch)
  uses guest memory after a current writeback when that layout differs from
  the logical host resolve; `REGPU_NO_RESOLVE_LAYOUT_FALLBACK=1` restores the
  former host shortcut for A/B.
- Extend the R0 memory-export census to every validated level; stop the
  experiment if a required export cannot be implemented correctly. Compare
  ReGPU's export count (`regpu-memexport-draw-count.patch`) with the census
  on the normal sequence too, not only SP_02.
- Exercise a ring replacement with a packet in flight, or show from the
  guest's `VdInitializeRingBuffer` call order that BFBC2 always drains the
  ring first. The R4 handoff was drained, so ReGPU's drop of a spanning
  packet was not tested.
- Explain the D3D12 draw-count spread before using draw counts as a gate:
  across the five R0 runs, D3D12 drew 22.8-26.4 million draws (about 15%)
  against Vulkan's 24.9-25.1 million. The counter rolls over once per guest
  swap, so the spread is real behavior, not double counting.
- Add exact, revision-gated shader rewrites only after a failing shader and
  the intended console behavior are both established.
- Keep the traced SP_02 heightmap fixes gated by
  `REGPU_NO_R16_TEXTURES=1`, `REGPU_565_R_HIGH=1`, and
  `REGPU_NO_TEXTURE_WEIGHTS=1`. Validate native Xenos `k_16` sampling,
  standalone `k_5_6_5` channel semantics, and 1D/2D texture weights across
  levels, mips, collision, and shutdown. Upstream `3fc85761` now has an
  8-bit `k_16` fallback, but BFBC2 intentionally retains native R16 upload so
  terrain heightmaps do not lose precision. The missing geometry reproduced
  with both CPU optimization switches rolled back, so do not treat it as an
  R6 regression.
- Validate the 256x32 RGBA32F writeback and resolved-fetch layout fix on
  broader routes, and measure its uncapped synchronization cost under R6. The
  first optimized SP_02 capture populated the
  formerly zero table, moved the final particle emitter's median blue/red
  ratio from 5.51 to 2.23 (ReXGlue: about 2.0-2.4), and held the 30 FPS cap
  after loading. Longer observation found localized flashing; writeback
  rollback stopped it but restored blue snow, while copied vertex fetches did
  not stop it. Capture analysis traced the regression to bypassing a deliberate
  tiled-memory/linear-fetch reinterpretation. The focused fix is built and
  tested. In `run-20261104-214721-b5082ea0`, the user observed neutral snow
  with no flashing over the bounded forward-facing route. The frame-1,251 F12
  capture decoded the scalar feedback across all 256 columns, and ReGPU
  reported 0 skipped draws at its corresponding frame 1,252, 30.0 FPS over
  the last 20-second interval, and clean stop-and-join after 1,717 frames.
- Keep BFBC2's Xenos per-component texture gamma metadata enabled. The scope
  material is the proven case: without the metadata its opaque draw is about
  five times brighter than ReXGlue before glass blending; with
  `REGPU_TEXTURE_GAMMA=1`, an existing ReGPU capture's post-glass HDR value is
  close to the ReXGlue reference. The adapter supplies `1` only when the
  process has no explicit override, so `REGPU_TEXTURE_GAMMA=0` remains the
  rollback. This changes per-draw texture constants, not translated shader
  bytecode or pipeline compatibility. The accepted corrected run
  `run-20261104-224648-49a28607` set gamma mask `0x7` on scope material slots
  3, 5, and 6. Its post-glass lens value was
  `(0.0513, 0.0296, 0.0588)`, close to ReXGlue's
  `(0.0447, 0.0274, 0.0560)`. The user accepted the scope and confirmed the
  snow remained neutral and stable; sampled and captured frames had 0 skipped
  draws and normal close joined every ReGPU worker.
- Keep ReGPU shader and pipeline caches namespaced by both the pinned upstream
  revision and the applied patch-stack hash. A translator patch must not reuse
  bytecode produced by an older local patch set.
- Validate title, menus, loading, SP_01, SP_02, first-person weapon, HUD,
  transparency, collectibles, and shutdown.

Gate:

- No unreported draw, shader, resolve, query, fence, or memory-export omission.
- The fixed SP_02 route completes at least twice, and its guest-state digests
  match the R0 ReXGlue checkpoints exactly or within the tolerance R0
  established.
- Paired captures meet the project's visual acceptance method or every
  remaining difference is classified and explicitly accepted for the spike.
- No renderer workaround is enabled solely because PGR4 enables it.

### R6. Measure and tune performance

Tasks:

- Compare warm-cache ReXGlue D3D12, ReXGlue Vulkan, and ReGPU on the same
  RelWithDebInfo route, output resolution, and R0 measurement profile, with at
  least five runs per backend.
- Record median, p95, p99, and worst frame time; total GPU-emulation CPU; game
  CPU; GPU time; upload/hash time; cache misses; skipped work; and peak memory.
  Total GPU-emulation CPU is the command processor plus every thread that does
  its work: ReXGlue's command-processor and worker threads, or ReGPU's command
  processor, draw, translation, and interrupt threads as reported by
  `Host::cpuUsage`.
- A/B one optimization at a time.
- Evaluate PGR4-derived ideas only after their preconditions are reproduced:
  draw thread, draw workers, early fences, truthful fences, asynchronous
  splits, lean fetch, direct dynamic buffers, texture eviction, and PGO.
- Add overwrite tracing before changing fence completion semantics.
- Derive upload-ring and texture-cache budgets from BFBC2 measurements, not
  PGR4's 256 MiB and 1 GiB values.

Continuation gate:

- Zero device removals and zero newly skipped required draws over five fixed
  runs and a ten-minute free-play run.
- At least 15% lower total GPU-emulation CPU time and at least 10% better p99
  frame time than the best ReXGlue backend for each metric, with no median
  regression above 3%. Each difference must exceed the measured run-to-run
  noise.
- No accepted optimization changes frame/state digests or paired captures.

What the R0 baseline means for this gate (2026-11-04 audit):

- The median cannot show a renderer change. BFBC2 paces itself at 30 fps,
  so under the uncapped R0 profile the median frame was 33.3 ms on both
  backends (CV 0.15-0.36%). The 3% median check only catches a backend
  that falls below 30 fps.
- The p99 check is near the noise floor. Across five runs, p99 had a CV of
  9.2% on D3D12 and 14.0% on Vulkan, so a 10% gain is about one standard
  deviation. Five runs per backend are unlikely to show it above noise.
  Before R6 starts, either raise the run count until the 10% difference is
  resolvable, or measure p99 over the route only, after loading.
- So the CPU criterion is the one that can decide this gate. Total
  GPU-emulation CPU (CV 8.1-9.5% on the command processor) has room for a
  15% difference to clear noise. Report it per frame as well as in total.
- Frame times and CPU in the R0 report start at process launch and include
  startup, the intro skip, and loading. Peak memory is the highest of
  samples taken every 120 swaps, not a true peak. The separate performance
  profile below uses the same sampler but resets it after swap 1800.

#### Exploratory resolution sweep (2026-11-04)

This is a bounded D3D12 comparison requested before R6, not the R6 gate. It
uses three trials per renderer and scale rather than five, omits Vulkan and
free play, and does not resolve R5 correctness. Each run uses the fixed SP_02
route, starts a fresh measurement window after swap 1800, and samples exactly
60 wall-clock seconds. No device removal, timeout, watchdog, or out-of-memory
event occurred in the 18 accepted trials.

The compared RelWithDebInfo executables were:

- ReXGlue D3D12:
  `140764D8FB96FD146CB49E2BA4DA952D4FEA043434E60C1EC9D867FDF8CB6C4F`.
- ReGPU:
  `70854BBB070835EE37306CD3EA92C140815EAE1B65CB731EAA9F9613C4F5C04D`.

All runs used the NVIDIA GeForce RTX 5070, driver `32.0.16.1742`, with a
1280x720 host window. ReXGlue's effective draw scales were 1x1, 2x2, and 4x4.
ReGPU has no separate internal-scale control, so the adapter configured its
whole drawing/output resolution to 1280x720, 2560x1440, or 5120x2880 while
retaining the 1280x720 host window. ReGPU's renderer logged a 100% scene at
each configured size. This is the closest available equivalent, but it is not
identical to ReXGlue's draw-target-only scale.

| Renderer | Scale | Mean FPS (min-max; CV) | Later two FPS | Mean p99 ms (CV) | Worst observed ms |
|---|---:|---:|---:|---:|---:|
| ReXGlue D3D12 | 1x | 29.835 (29.806-29.876; 0.12%) | 29.815 | 39.598 (1.49%) | 74.02 |
| ReGPU | 1x | 29.982 (29.913-30.018; 0.20%) | 30.016 | 38.100 (1.81%) | 251.74 |
| ReXGlue D3D12 | 2x | 28.086 (24.714-29.796; 10.40%) | 29.772 | 53.528 (41.54%) | 99.96 |
| ReGPU | 2x | 30.017 (30.017-30.018; 0.00%) | 30.017 | 37.909 (0.28%) | 54.98 |
| ReXGlue D3D12 | 4x | 19.976 (19.737-20.107; 1.04%) | 19.911 | 56.873 (2.76%) | 75.34 |
| ReGPU | 4x | 29.972 (29.931-30.014; 0.14%) | 29.973 | 40.184 (10.47%) | 60.45 |

`Later two FPS` isolates the two trials after the first configuration-specific
launch. This matters at 2x: the first ReXGlue run loaded 1,189 stored
pipelines, populated the scale-specific cache to 1,223, and averaged only
24.714 FPS; the later two averaged 29.772 FPS. ReGPU's first 1x run similarly
grew its manifest from 605 to 645 pipelines and contains the isolated
251.74 ms worst frame. The all-three means remain reported rather than silently
discarding either cold-cache effect.

| Renderer | Scale | Command CPU ms/frame (mean core %) | Game CPU ms/frame | GPU mean ms | Dedicated/shared MiB |
|---|---:|---:|---:|---:|---:|
| ReXGlue D3D12 | 1x | 22.580 (67.33%) | 25.423 | 19.257 | 873.3 / 199.0 |
| ReGPU | 1x | 32.543 (97.56%) | 8.019 | missing | 1080.2 / 561.9 |
| ReXGlue D3D12 | 2x | 26.296 (73.56%) | 28.957 | 27.292 | 2720.6 / 197.1 |
| ReGPU | 2x | 32.486 (97.50%) | 8.019 | missing | 1746.5 / 572.5 |
| ReXGlue D3D12 | 4x | 25.498 (50.90%) | 48.697 | 45.316 | 7520.7 / 194.8 |
| ReGPU | 4x | 32.720 (98.04%) | 8.828 | missing | 4529.8 / 615.2 |

Interpretation:

- At 1x, both renderers sustain the game's 30 FPS cap. The 0.5% mean-FPS
  difference is not meaningful.
- At warm 2x, both still sustain the cap: the later-two difference is 0.8%.
  ReGPU is much more consistent across all three runs, but the cold ReXGlue
  outlier makes the three-run 6.9% mean advantage too noisy to claim as a
  steady-state renderer gain.
- At 4x, the result is clear: ReGPU sustains 29.972 FPS while ReXGlue averages
  19.976 FPS, a 50.0% increase. ReGPU's mean p99 is 29.3% lower. ReXGlue's
  45.316 ms mean GPU time is already beyond the 33.3 ms frame budget.
- ReGPU pays more command-processor CPU per rendered frame: +44.1% at 1x,
  +23.5% at 2x, and +28.3% at 4x. It therefore does not demonstrate R6's
  required 15% GPU-emulation CPU reduction. Its much lower measured game
  thread CPU is recorded separately and must not be relabeled as renderer
  CPU.
- ReGPU uses more dedicated and shared memory at 1x, but substantially less
  dedicated memory at 2x and 4x. ReXGlue reaches about 7.35 GiB dedicated at
  4x versus ReGPU's 4.42 GiB. ReGPU host GPU time remains unavailable, so the
  amount of 4x GPU headroom cannot be quantified from this report.

Accepted run IDs:

- ReXGlue 1x: `20261104-015845-b81c5ac2`,
  `20261104-022338-125414a2`, `20261104-023437-b4b9ddb9`.
- ReGPU 1x: `20261104-020104-f0690555`,
  `20261104-021655-3db7504e`, `20261104-022804-3e2b0d2e`.
- ReXGlue 2x: `20261104-020324-a56afe48`,
  `20261104-021451-355e4a83`, `20261104-022600-7ad28cef`.
- ReGPU 2x: `20261104-020539-ae15fa4c`,
  `20261104-022136-a487fedb`, `20261104-023235-f4fdfa3b`.
- ReXGlue 4x: `20261104-020742-d405ce01`,
  `20261104-021901-1a734469`, `20261104-023006-58277b92`.
- ReGPU 4x: `20261104-021010-efd0c3f5`,
  `20261104-021247-a9b223af`, `20261104-023641-cc7753a1`.

#### Command-processor CPU investigation (2026-11-04)

This is another bounded R6 diagnostic, not the formal gate. All runs used the
same 60-second 1x performance profile, `REGPU_PERF=1`, ReGPU `57143cb7`, and
the NVIDIA GeForce RTX 5070 with driver `32.0.16.1742`. The adapter identity
is retained from the reports rather than relabeling the measured device as a
4070. `REGPU_PERF` adds instrumentation overhead, so every A/B below enables
it.

The initial run (`20261104-094759-2dd382df`) attributed only 6.095 ms/frame to
renderer draw preparation, but the host report charged 32.325 ms/frame and
97.02% of one core to the command processor. ReGPU's own profiler explained
the difference: the processor spent 61.2% of the measured window on an empty
ring while `Sleep(0)` polling still consumed the core.

[`patches/regpu-command-processor-wait.patch`](../../patches/regpu-command-processor-wait.patch)
adds a release/acquire ring doorbell. The command processor samples it before
the guest write pointer and blocks with `atomic::wait` only when the ring is
still empty. Guest write-pointer writes and ring initialization advance and
notify the doorbell. `REGPU_NO_CP_WAIT=1` restores the old polling path for an
immediate rollback. The patch changes no packet, draw, fence, or renderer
semantics.

| Configuration | Trials | Mean FPS | Mean p95 ms | Mean p99 ms | Worst ms | Command CPU ms/frame | Mean core |
|---|---:|---:|---:|---:|---:|---:|---:|
| Pre-patch polling | 1 | 30.021 | 37.168 | 51.505 | 75.01 | 32.325 | 97.02% |
| Patched, `REGPU_NO_CP_WAIT=1` | 1 | 30.020 | 36.029 | 52.791 | 62.21 | 32.723 | 98.22% |
| Patched notified wait | 3 | 30.012 | 36.266 | 57.943 | 80.60 | 12.821 | 38.47% |
| Notified wait plus `REGPU_DIRECT_DYNAMIC=1` | 1 | 30.016 | 36.630 | 52.220 | 66.33 | 11.411 | 34.25% |

The notified wait reduces command CPU by 60.8% against the same-binary
rollback while preserving the 30 FPS mean and median. Its p99 values were
68.612, 52.760, and 52.458 ms: the first run contains an isolated tail
outlier, while the other two match the 52.791 ms rollback. This limited set
does not establish a p99 improvement. No run logged a device removal,
watchdog, timeout, out-of-memory event, or nonzero skipped-draw count.

Accepted notified-wait report IDs are
`20261104-095541-380c0425`, `20261104-100023-f65b4d05`, and
`20261104-100242-739da59c`. The rollback report is
`20261104-095803-3c9d95bd`. Those four runs used executable SHA-256
`FD0DC801E1E2D05DF224C8D366B24F05D8130F0D28FE3E7A146BD9FDD5C1F78F`;
the final rebuild after renaming only the rollback switch to
`REGPU_NO_CP_WAIT` has SHA-256
`3A7C07AA98A575ABE225B79AE658FAEE1CDABFBC3C9D3AA3A376FBE625CA6AD2`.
No fourth notified-wait trial was run, preserving the three-trial limit.

The separate direct-dynamic A/B explains the available GPU-offload headroom.
Before the wait patch, `REGPU_DIRECT_DYNAMIC=1` reduced renderer draw
preparation from 6.095 to 4.181 ms/frame, fetch preparation from 2.092 to
0.308 ms/frame, hashing from 30.793 to 1.700 MiB/frame, and copies from
20.344 to 0.300 MiB/frame. GPU time was unchanged at about 31.77 ms/frame,
but total command CPU did not fall because empty-ring polling consumed the
saved time. On top of the notified wait
(`20261104-100506-34f2ae42`), direct dynamic lowered command CPU another
11.0%, from the 12.821 ms/frame three-run mean to 11.411 ms/frame.

Direct dynamic remains rejected as a default. It allows the NVIDIA GPU to read
changing guest buffers without ReGPU's protective hash/copy snapshot, and
this route has no post-resolve observer or overwrite trace with which to prove
that the guest cannot modify a buffer before GPU consumption. Zero device
errors and stable timing are not visual correctness evidence.

The subsequent manual visual check found a separate R5 blocker: SP_02
heightmap terrain was absent while its collision remained active. The same
defect reproduced with direct dynamic enabled
(`20261104-101215-e6ad9f52`), with direct dynamic disabled and the notified
wait enabled (`20261104-101651-8e18044d`), and with both optimizations rolled
back through `REGPU_NO_CP_WAIT=1`
(`20261104-101825-73de5c65`). Sampled renderer summaries had zero skipped
draws, with no device removal, watchdog, or hang. The A/B therefore clears
both CPU changes as the cause but does not make direct dynamic safe: its
independent overwrite risk remains unproven.

The baseline debug capture classified the terrain failure. Draw 1601 used
vertex shader `12cfdda38d68132d`, pixel shader `8be0d4632b7d3122`, 1,536
triangle indices, and vertex sampler 22. Its 2048x2048 linear texture at
physical `0x0ED75000` requested Xenos format 24 (`k_16`) with unsigned
normalized sampling. ReGPU rejected that unsupported format and supplied
white, which made the sampled height reach its maximum. ReXGlue's D3D12
mapping and format table independently identify the data as 16 bits per texel
and `R16_UNORM`.

`patches/regpu-r16-texture.patch` adds `k_16` sizing, diagnostic decode, and a
native `DXGI_FORMAT_R16_UNORM` upload through ReGPU's existing tiled/linear
copy and endian-swap path. It preserves all 16 height bits rather than
quantizing to RGBA8. `REGPU_NO_R16_TEXTURES=1` restores the old white fallback
for an exact A/B.

The first patched run (`regpu-20261104-102704-57bcc408`, executable SHA-256
`E4D2E993B693E5DE91885559A5FFB20432E46FDD286B04A55457A648AE30FF98`)
rendered the heightfield. Its frame capture bound the same slot-22 texture as
native `16` instead of white. Flipping the rollback live removed the terrain
and flipping it off restored the terrain. Frame summaries at 1200, 1800, and
2400 reported zero skipped draws. The specific format-24 blocker is fixed; R5
still requires broader level, mip, collision, free-play, and shutdown coverage
before a correctness or performance gate can pass.

Restoring the geometry exposed a separate HDR defect: terrain was present but
almost completely white. Matched ReXGlue and ReGPU captures at the established
SP_02 viewpoint localized the error to the terrain pixel shader output, before
blending, EDRAM resolve, or tone mapping. ReXGlue event 5189 produced
approximately `(5.48495, 6.02522, 7.53667, 1)` at pixel `(640,300)`;
ReGPU event 5727 produced approximately
`(21.3498, 23.4528, 29.3360, 1)`.

Bounded replacement-shader probes found the first divergent material value
immediately after the slot-1 texture fetch. ReGPU sampled approximately
`(0, 0.933787, 0.970028, 1)`, while ReXGlue kept the near-one value in red and
blue at zero. The sparse destination swizzle then put ReGPU's blue value into
the shader path multiplied by `4.0`, explaining the observed magnitude.
Whole-resource comparison established that standalone Xenos `k_5_6_5` stores
red in the low five bits, while ReGPU decoded it through the high-bit-red
`Rgb565` helper used correctly by BC endpoints.

`patches/regpu-texture-565-channel-order.patch` now exchanges red and blue
only in the standalone `k_5_6_5` decode case. It does not change the shared BC
endpoint helper. `REGPU_565_R_HIGH=1` restores the former order. A replay-only
channel correction reduced the same ReGPU pixel to approximately
`(5.33744, 5.86319, 7.33399, 1)`. Direct UV probes showed that the remaining
difference came from the separately captured frames sampling about 0.4 and
0.8 texel apart in the two active coordinates, not another renderer defect.

A fresh optimized F12 capture from the patch-versioned cache shows the SP_02
heightfield and snow detail with a dark first-person weapon and correctly
exposed HUD. The warmed-cache run was
`run-20261104-165726-5d36dd32` with executable SHA-256
`B9F9AA87399C6786F091D16294EDE7F0307A7C71B71763B421DFF63CA57270EA`.
A default-versus-`REGPU_565_R_HIGH=1` payload comparison on the active
512x512 array element is an exact red/blue inverse, with green and alpha
byte-identical. The rollback frame remained legible and changed scene
contrast rather than reproducing the earlier complete whiteout, so the
verified rollback contract is the former channel order; complete-whiteout
reproduction is capture-state dependent. No game-derived capture is
committed.

The same investigation found an independent translator omission:
`getWeights1D` and `getWeights2D` returned zero.
`patches/regpu-texture-weights.patch` computes the weights from the source
coordinates, texture dimensions, instruction offsets, and Xenos coordinate
rounding offset. `REGPU_NO_TEXTURE_WEIGHTS=1` restores the former zero result.
This fixes filtering semantics but was not the approximately fourfold terrain
exposure cause. `patches/regpu-rgba32f-texture.patch` is retained as a generic
native RGBA32F improvement, gated by `REGPU_NO_RGBA32F_TEXTURES=1`; removing
those legitimate fallbacks did not affect the exposure.

The ReGPU user cache had been namespaced only by upstream revision
`57143cb7`, which allowed local translator patches to reuse older cached
bytecode. CMake hashes the complete sorted patch chain for the fetch step and
uses the first 12 hexadecimal digits of the translation-affecting subset to
suffix the cache revision. The verified build uses cache namespace
`57143cb79e8dd4de7b776c70867313cd0b1862f2-56620eb73999`. The backward-
compatible storage-format patch is excluded from only the cache hash so it can
atomically migrate the existing namespace. The stop-and-join patch is also
excluded because it changes no translation, pipeline state, or cache format.
Translator and renderer patches still force a fresh shader and pipeline
warm-up.

#### Mainline refresh smoke validation (2026-11-10)

This validates the new pin and rollback contract; it is not the five-run R6
gate. The optimized build completed with two Ninja jobs after default
parallelism exhausted memory while compiling generated game sources. Focused
settings, shared-memory, link, cache, resolve-layout, lifecycle, debug/async
lifecycle, and launcher tests passed.

All three 60-second SP_02 reports used the NVIDIA GeForce RTX 5070, driver
`32.0.16.1742`, at 1280x720:

| Policy/cache | Report ID | Mean ms | p99 ms | Command CPU ms/frame | Dedicated/shared peak MiB |
|---|---|---:|---:|---:|---:|
| Default, cold namespace | `20261110-214926-4eb43ec6` | 44.033 | 46.244 | 16.587 | 1121.52 / 565.72 |
| Default, warm namespace | `20261110-215550-4f30d753` | 33.322 | 41.891 | 10.743 | 1083.20 / 564.72 |
| `REGPU_NO_SETTLED_SKIP=0` rollback | `20261110-220451-9454159e` | 33.334 | 41.648 | 12.240 | 1082.89 / 563.34 |

The cold run loaded no pipeline library or manifest and compiled 2,727 static
shaders in 197.2 seconds. That first-use delay caused the intro-skip window to
expire and produced a 6.529-second maximum frame inside the measured window;
the complete report still reached swap 9000. The warm run loaded a
203,967,312-byte pipeline library, rebuilt 840 manifest pipelines, found 2,612
scanned shaders with none left to compile, and sustained the 30 FPS route.
The rollback run logged that explicit `0` was normalized and omitted from
ReGPU's effective switch list, then completed with comparable warm timing.

Two fresh isolated-profile Default -> Splash -> Game runs reached the verified
SP_01 `CS_03` milestone and completed its `PROF_SAVE` cycle:

- `normal-20261110-215811-1e84061a` replaced Splash ring #1 after 707 swaps
  with equal read/write/writeback pointers and presented from Game ring #2
  immediately. It emitted two 10-second no-swap diagnostics. The first stack
  had the command processor in `WaitHoldingImpl` while many background shaders
  took up to 11.4 seconds to compile; the second stack was inside the D3D12
  driver during pipeline creation. Both waits recovered and the checkpoint
  was saved.
- `normal-20261110-220829-d971875c` used another fresh isolated profile,
  replaced the drained ring after 712 swaps, reached the same checkpoint, and
  emitted no no-swap diagnostic. The first run's warnings are therefore
  recorded as recovered first-use compilation pauses, not a permanent hang,
  but they are not erased from the acceptance record.

Both normal runs reported one generic skipped draw in the sampled frame-1200
and frame-1800 summaries, then zero in later sampled gameplay frames. Source
audit confirms that this `skippedThisFrame` counter is separate from the
shader/pipeline wait counter affected by `REGPU_NO_SETTLED_SKIP`; the exact
generic reason was not traced. Do not describe the result as "zero skipped
draws," and do not infer that the one draw was a settled opaque pipeline skip.
No run contained a device-removal, fatal, shader/pipeline failure, cache
failure, assertion, or out-of-memory diagnostic.

The first normal run reported 171 MiB in 274 textures and two texture heaps,
with 1,821 MiB total renderer video memory, 317 MiB resolved textures,
15 MiB spares, and 6 MiB cubes. No texture eviction was observed. This bounded
route is not enough to replace upstream's 1 GiB default with a BFBC2-specific
budget.

Manual terrain/collision/free-play and paired 565, snow, scope, HUD,
transparency, weapon, and particle captures remain open. So do the ten-minute
texture-streaming route, resize/fullscreen/MSAA coverage, and AMD/Intel
hardware checks. They were deliberately deferred from this integration pass.

The formal R6 gate remains untested. It still needs the required warm-cache
backend set and repeat count, full ReGPU worker CPU accounting, correctness
acceptance, and the ten-minute free-play check.

If ReGPU does not clear this gate, keep the measured generic optimizations as
ReXGlue research and do not maintain a second backend.

### R7. Add shader and pipeline warm-up

Tasks:

- Build BFBC2's static shader list from the user's local shader database.
- Save only hashes, translated cache data, and non-game pipeline state.
- Record a BFBC2 pipeline manifest during validated play; never import PGR4's
  manifest.
- Compile behind a bounded progress UI, through ReGPU's `bootScreen`
  callback, with cancellation and explicit errors.
- Make cache files atomic and revisioned.

Gate:

- A killed first boot cannot leave a success-shaped partial cache.
- A warm run has no shader or pipeline compilation on the measured route.
- First-boot duration and disk use are reported before the feature is exposed.

Implementation evidence, 2026-11-04:

- BFBC2 supplies ReGPU's `Host::staticShaders` callback from the effective
  active-level `shaders/Single.res` plus the shared startup UI database. The
  scanner uses the existing FBRB and shader-database parsers, converts parsed
  host-order words back to the byte order ReGPU expects, and deduplicates with
  ReGPU's shader hash. The SP_02 scan found 2,826 containers, 2,727 unique
  shaders, two databases, and zero malformed containers. No shader bytes or
  hashes are committed.
- In the fresh patch namespace
  `57143cb79e8dd4de7b776c70867313cd0b1862f2-56620eb73999`, the level database
  prepared in 2.7 seconds and compiled 2,726 shaders in 171.7 seconds. The
  shared database contains 59 containers but only one additional unique
  shader; adding it to the already warm level cache took 0.1 seconds.
- `patches/regpu-z-atomic-shader-cache.patch` writes both normal and optimized
  DXBC through unique temporary files and publishes them with rename. Cache
  loads require a complete DXBC header whose declared size matches the file;
  invalid entries are removed and recompiled. The final cache contained no
  temporary or invalid DXBC files.
- `patches/regpu-zz-shader-cache-optimization.patch` adds a versioned cache
  envelope with kind, algorithm, uncompressed and stored lengths, and a
  64-bit checksum. Balanced mode uses Windows XPRESS-Huffman for DXBC and
  pipeline-library data; maximum mode uses LZMS. Publication uses a unique
  same-directory temporary file and `MoveFileEx(..., REPLACE_EXISTING |
  WRITE_THROUGH)`. The old raw format remains readable. Migration publishes
  and validates the replacement before deleting the legacy file, and corrupt
  compressed entries are diagnosed, removed, and rebuilt.
- The persisted profiles are `off`, `balanced`, and `maximum`. With no marker
  or environment override, balanced is on. It retains fast
  `D3DCOMPILE_SKIP_OPTIMIZATION`, the pipeline library, and a 256 MiB
  compressed pipeline-file cap. Maximum uses optimization level 1, writes
  only optimized `.o.dxbc.rgc` entries, and disables the persistent pipeline
  library. `REGPU_SHADER_CACHE_PROFILE` selects and persists a profile;
  normal launches read `shader-cache.profile`.
- Optimized prewarm writes an atomic key inventory per level. Pruning keeps
  the union of every valid level inventory, the current runtime manifest, and
  every shader key touched in the current session. An empty, malformed,
  missing during read, or unreadable inventory aborts the prune without
  deleting uncertain entries. Synthetic integration fixtures confirmed that
  a key referenced by another inventory survives while an unreferenced key is
  removed. A second warm run pruned zero entries, proving startup-created
  shader keys no longer churn.
- The final 60-second warm run prepared both databases in 2.8 seconds and
  reported zero static shaders to compile. ReGPU loaded the 200,107,122-byte
  pipeline library and rebuilt all 815 manifest pipelines in 0.4 seconds
  before gameplay. Before storage optimization, the route added no DXBC,
  microcode, manifest line, or byte: the cache remained at 3,315 files,
  including 2,437 DXBC and 875 recorded microcode files, totaling 497,630,476
  bytes.
- The balanced in-place migration completed without a compiler or cache
  error. The final cache is 196,138,702 bytes (187.05 MiB), down 301,491,774
  bytes / 287.52 MiB / 60.6%. Its 2,437 compressed DXBC files occupy
  41,282,369 bytes (39.37 MiB); `pipelines.bin.rgc` occupies 153,824,822 bytes
  (146.70 MiB), versus the 200,107,122-byte raw library. It has no raw DXBC,
  raw pipeline library, or temporary file. The focused cache test covers
  balanced and maximum round trips, legacy raw reads, atomic replacement,
  wrong-kind rejection, truncation, checksum corruption, and deletion.
- `REGPU_NO_STATIC_SHADERS=1` bypasses the static scan for rollback testing.
  `pipelineSeed` remains unset: the local manifest covers states observed on
  this machine, but unseen vertex variants or blend, depth, and other pipeline
  combinations on broader routes can still compile on first use and be warm
  only on the next launch. `bootScreen` also remains unset; ReGPU's native
  progress overlay is used. Those two items and broader-route validation keep
  the full R7 phase open even though the SP_02 warm-route gate passes.
- `scripts/Start-ReGPUPrewarm.ps1` exposes the same compiler before gameplay.
  The default prewarms one selected level with balanced cache optimization;
  `-OptimizeShaderCache:$false` selects raw storage and
  `-ShaderCacheOptimization Maximum` selects the expensive minimum-disk
  profile. `-AllLevels` discovers 33 physical playable level packages and
  excludes the two shared-only packages. Each launch selects the package
  overlay without scheduling a campaign, requires the core log to report at
  least one valid database and zero malformed containers, waits for ReGPU's
  terminal static-shader result, verifies profile/inventory/prune evidence,
  checks for compiler/cache-write failures, and stops only the process it
  launched. Atomic publication makes launcher-level interruption resumable.
- After migration, the end-to-end warm balanced SP_02 prewarm completed at
  ReGPU time 5.4 seconds: 875 manifest shaders and 815 pipelines were ready in
  0.6 seconds, database preparation took 3.3 seconds, and zero shaders
  compiled. The process stopped automatically, and a second run left all
  3,317 files and 196,138,702 bytes unchanged. The full maximum-profile cold
  duration is intentionally unmeasured because it can take hours.
  `-AllLevels` discovery is tested, but a full cold 33-level time/disk run has
  not been performed.
- The final RelWithDebInfo executable SHA-256 is
  `D30C929A6D37B3FDF9C7A222FF819808F40B85C3149D2E2BE9D5D67E458F4904`.
  `regpu_cache_test`, `bfbc2_shader_database_test`, and `bfbc2_fbrb_test`
  passed. The launcher suite completed with 56 Pester tests passed, zero
  failed, and one skipped. The persistent patch reverse-check,
  `git diff --check`, cache namespace check, no-legacy/no-temporary-file
  check, and no-running-process check also passed.

### R8. Add spatial upscaling

Tasks:

- Validate FSR 1 at 720p-to-1440p and 720p-to-4K.
- Confirm whether HUD and menus are rendered once and at the intended scale.
- Test resize, fullscreen transitions, aspect ratios, and fallback to native
  output.

Gate:

- No duplicate or incorrectly scaled menus/HUD.
- Output dimensions and sharpening are deterministic across resize.
- FSR 1 off remains bitwise equivalent to the accepted base ReGPU path where
  the capture method permits it.

### R9. Prototype FSR 3 and DLSS super resolution

Tasks:

- Add an explicit BFBC2 scene-resolve classifier or a small upstream ReGPU
  host hook; do not rely on the first full-screen resolve.
- Validate depth orientation and range, render size, jitter sign, reset events,
  frame time, exposure, and HUD composition.
- Measure motion coverage for camera, characters, vehicles, weapons,
  particles, foliage, and destruction.
- Count draws without motion variants and classify their visual effect.
- Add reactive/transparency handling if the selected API and content require
  it.
- Enable FSR 3 and DLSS in separate builds with explicit runtime-availability
  errors and native-resolution fallback.
- Review FidelityFX and NVIDIA SDK/runtime redistribution requirements before
  packaging.

Gate:

- No history use across loading, camera cuts, resize, death/respawn, or level
  transitions.
- No systematic ghosting on the validated moving-object corpus.
- HUD and menus remain sharp and are composed once.
- Unavailable DLSS produces an explicit fallback notification, not a black
  frame or a reported DLSS success.
- This phase remains super resolution only. Frame generation requires a
  separate approved plan.

### R10. Production hardening, if approved

Tasks:

- Add a real ReGPU stop-and-join lifecycle upstream or locally with tests.
  The local implementation, automated validation, and bounded gameplay close
  are complete.
- Decide whether to retain in-tree linking or move to a versioned GPU plugin.
- Add launcher Developer-tab selection and diagnostics. This is the first
  phase that exposes ReGPU outside the dedicated test script.
- Decide whether the `REGPU_DEBUG` control server remains available, and how
  it is gated.
- Test NVIDIA, AMD, Intel, resize, multi-monitor, device removal, cache
  corruption, low-memory behavior, and installer upgrades.
  AMD, Intel, and other-CPU testing is deferred by explicit request because
  no such systems are available; this does not block finishing the local
  lifecycle item.
- Document support boundaries and recovery to the default ReXGlue backend.

Gate:

- Clean shutdown without relying on process termination.
- No change to normal ReXGlue installation, launch, or settings when ReGPU is
  absent.
- Packaging includes every required notice and redistributable, including a
  decision on `d3dcompiler_47.dll`, and no user-owned game data.

R10 item 1 progress (2026-11-04):

- [`regpu-zzz-stop-lifecycle.patch`](../../patches/regpu-zzz-stop-lifecycle.patch)
  adds idempotent public `regpu::Stop()` and `Host::joinThreads`. Stop first
  rejects new work and wakes the command processor, interrupt, atomic-wait,
  condition-variable, socket, and timed-sleep paths. It then joins BFBC2's
  host-created guest threads before quiescing renderer queues and releasing
  presentation state.
- Detached long-lived workers are retained and joined: vblank, optional draw
  translation and performance logging, pending fence writes, frame
  composition, texture prehash, shader scan/compile/optimization, pipeline
  build/save, command-list replay, draw-piece workers, presenter, debug
  listener/clients, and optional asynchronous logging. Queues whose output is
  persistent drain; speculative compile/optimization queues may cancel work
  that has not started.
- BFBC2's adapter no longer parks interrupt threads forever. Its
  `HostJoinThreads` waits on every `XHostThread`, releases the references while
  guest runtime state is valid, and only then clears host callbacks and
  ReXGlue pointers.
- `regpu_lifecycle_test` starts the actual command-processor and interrupt
  loops through a fake host, verifies that two guest threads are created and
  joined, calls `Stop()` twice, and exits cleanly. The same test passes with
  `REGPU_DEBUG=1` and `REGPU_LOG_ASYNC=1`. `regpu_linkcheck` and the optimized
  `bfbc2_recomp` target build successfully.
- `bfbc2_regpu_patch.cmake` now removes stale untracked patch outputs before
  reapplying the series. A full configure reapplication and rebuild succeeds.
  The lifecycle patch is cache-neutral, preserving namespace
  `57143cb79e8dd4de7b776c70867313cd0b1862f2-56620eb73999`.
- Runtime acceptance passed in `run-20261104-210154-006b17ad` with ReGPU log
  `regpu-20261104-210154-1fa6b85f`. After 1,676 presented frames and about
  64 seconds, `WM_CLOSE` began shutdown, both guest threads joined in 13 ms,
  ReGPU reported every worker joined after about 269 ms, caches saved, and the
  process exited normally. There was no parked-thread message, post-gate
  callback, shutdown watchdog, or lingering ReGPU worker. The subsequent
  `BaseHeap::Release failed because address is not a region start` line occurred
  after `game.xex` unload and is the same documented ReXGlue-only baseline; it
  is not evidence of a ReGPU lifecycle failure.

## Dependency order

```text
R0 baseline, digests, memexport census ---+--------------+
                                          |              |
R1 dependency build ----+                 v              v
                        +--> R3 host adapter --> R4 gate --> R5 correctness
R2 SDK abstraction -----+                                          |
                                                                   +--> R6 performance
                                                                   +--> R7 warm-up
                                                                           |
                                                    R6 + R7 + R5 ----------+--> R8 FSR 1
                                                                           |
                                                    R8 + temporal census --+--> R9 FSR 3/DLSS
                                                                           |
                                                    accepted R6-R9 --------+--> R10 hardening
```

R0, R1, and R2 may proceed in parallel. The R4 gate needs R0's memory-export
census; R5 and R6 need R0's digests and measurement profile. No optimization,
cache seed, or upscaler phase may bypass R5.

## Validation matrix

| Area | Required checks |
| --- | --- |
| Build off | Existing Windows AMD64, Windows ARM64, and Linux configurations do not fetch or build ReGPU |
| Build on | Windows AMD64 Debug and RelWithDebInfo; ReGPU link check; notices present; explicit configure error on ARM64 and Linux |
| SDK | Fake injected graphics system; stock D3D12/Vulkan setup, overlays, cache init, shutdown |
| Host callbacks | Allocation success/failure, alignment, thread context, PCR, active CPU, interrupt dispatch, MMIO |
| Process hygiene | Ambient `REGPU_*` variables cleared; switches logged; debug server off by default; abort report preserved; no guest call after shutdown begins |
| Lifecycle | Default, Splash, Game ring replacement; title, loading, SP_01, SP_02, shutdown |
| Correctness | Shader census, draw/resolve counts, memexport, writeback, fences, queries, texture changes |
| Performance | R0 measurement profile, uncapped and identical across backends; fixed warm-cache route; at least five repeats with reported noise; ten-minute free play |
| Upscaling | Native, FSR 1, FSR 3, DLSS/DLAA; resize, camera cut, HUD, unavailable runtime |
| Hardware | NVIDIA first; AMD and Intel before broader exposure; record exact adapter and driver. Unavailable AMD, Intel, and other-CPU coverage is currently deferred |

## Failure and fallback policy

- ReGPU is selected only at startup.
- Setup failure terminates that launch with an actionable error.
- There is no mid-frame or mid-session renderer switch.
- A dropped draw, failed shader, missing memory export, or forced placeholder is
  counted as a failure until explicitly classified.
- ReXGlue remains available on the next launch and is never modified by ReGPU
  cache or settings.
- Experimental relaxations are named, logged, and excluded from acceptance
  measurements.

## Effort estimate

Assuming one developer familiar with the current SDK fork:

- R1-R4, host integration and first gameplay frame: up to ten working days.
- R0, measurement profile, digest tooling, baselines, and memory-export
  census: in parallel with R1-R4 and outside the time-box. Re-estimate it once
  ReXGlue run-to-run determinism has been measured.
- R5-R7, bounded SP_02 correctness, performance, and cache warm-up: two to six
  additional weeks if the first gate succeeds.
- R8-R9, validated spatial and temporal super resolution: two to six
  additional weeks after base parity, depending on Frostbite's resolve
  boundary and motion coverage.
- R10 and broad campaign support: potentially months. Estimate again only
  after SP_01-SP_04 evidence exists.

The experiment is successful even if it is parked, provided it produces a
reproducible compatibility report, measured bottlenecks, and clearly bounded
reasons not to maintain ReGPU.
