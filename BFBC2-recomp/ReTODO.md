# ReGPU TODO

Last updated: 2026-11-10. Branch: `regpu-spike` (not merged to `main`).

This list tracks what to do next on the ReGPU experiment. It is drawn from
[ReGPUPlan.md](./docs/Implementation/ReGPUPlan.md), which is the reference
for every decision, contract, and gate below. The evidence and run logs go in
the plan; this file holds the order and the exit criteria. Update both when an
item changes, and delete items here once they are done.

## Where things stand

- The feasibility plan is written and audited. Pins: standalone ReGPU
  `3fc85761` (MIT, implementation source), PGR4-ReGPU `f9ee9401` (operational
  reference only), FH1-ReImagined PR 622 (GPL-3.0, behavioral reference only;
  do not copy code). Results below that explicitly name `57143cb7` are
  historical old-pin evidence and remain labeled that way.
- The 2026-11-10 mainline refresh is integrated. All 15 commits through
  `3fc857614b9d4db7f5e6e83bb03ce875f95e8b69` were reviewed. All 11 BFBC2
  ReGPU patches apply strictly in filename order; only the R16 patch and its
  dependent RGBA32F patch required rebasing. BFBC2 retains native
  `R16_UNORM` terrain precision over upstream's 8-bit fallback. The active
  cache namespace is
  `3fc857614b9d4db7f5e6e83bb03ce875f95e8b69-25d1d5f98690`.
- Settled opaque draws now wait by default through
  `REGPU_NO_SETTLED_SKIP=1`. Explicit `REGPU_NO_SETTLED_SKIP=0` is normalized
  to an unset upstream `LiveSwitch` and logged as the rollback. Focused
  environment/default tests and a bounded rollback route pass.
- Official ReXGlue `56cad34` is backported as
  `rexglue-physical-protect-range-validation.patch`. It preflights both
  physical protection ranges before one-shot callbacks. The shared-memory
  regression proves failed protection neither invalidates the cached page nor
  disarms its deferred write watch.
- R1 is done. The ARM64/Linux rejection check is deferred (see Deferred).
  `BFBC2_ENABLE_REGPU` (default off) in
  [cmake/bfbc2_regpu.cmake](./cmake/bfbc2_regpu.cmake) fetches ReGPU and the
  FidelityFX FSR 1 headers into `<build>/_deps`. `regpu_linkcheck` links in
  Debug and RelWithDebInfo. Setup is in
  [SdkSetup.md](./docs/Implementation/SdkSetup.md#optional-regpu-build).
  Results are under R1 in the plan.
- R2 is done except for a manual shutdown and overlay check (item 1).
  The SDK is re-pinned to the public `7eb0faf`; `Initialize-Sdk.ps1`
  applies every patch there, including
  `rexglue-graphics-system-abstraction.patch`. D3D12 and Vulkan SP_02
  launches against it are unchanged. Results are under R2 in the plan.
- R3 is done. `Start-ReGPUTest.ps1` runs SP_02 under ReGPU through the intro
  skip with 0 skipped draws in Debug and RelWithDebInfo; graceful close and
  forced terminate pass. Results are under R3 in the plan. The one visible
  defect (scene in the top-left of the frame only) was a 4x-MSAA clear of a
  1x half-resolution target. It is fixed by
  `patches/regpu-foreign-1x-msaa-view.patch`, which the build applies to the
  fetched ReGPU checkout (see R4 in the plan).
- The R4 continuation gate passes. ReGPU presents stable SP_02 gameplay,
  replaces Splash's drained ring with Game's with no stale pointer, and
  reports the same zero memory-export draws on SP_02 as the R0 census. A
  replacement with a packet in flight and ReGPU's export count on the normal
  sequence were not tested; both are R5 tasks in the plan. R5 remains blocked on the
  unfinished normalized digest/visual tolerance, captures, and baseline
  defect list.
- To build with ReGPU, use a separate build directory
  (`-B out/build/regpu-debug -DBFBC2_ENABLE_REGPU=ON`) with LLVM's `bin` and
  the Windows SDK's `fxc` folder on `PATH`.
- Existing pieces that R0 and R5 can reuse instead of rebuilding:
  - stick scripts (`src/bfbc2_stick_script.h`, `Start-GameplayTest.ps1
    -StickScript -StickScriptAfterIntroSeconds`) and the intro skip;
  - `-ReadbackResolve`, `-DisableTextureOverrides`, `-ResolutionScale`,
    `-NativeRenderMode off`, and `-TraceGpuFrameAfterIntroSeconds` on
    `Start-GameplayTest.ps1`;
  - the D3DX shader-container and microcode parser in
    `src/bfbc2_shader_database.{h,cpp}`;
  - the pass census in `src/bfbc2_pass_census.{h,cpp}`.
- The R0 memory-export census is done: no draw on the census routes
  exports, and no shader in any level's shader database can (results under
  R0 in the plan). Tools: `--memexport_census=true`
  (`rexglue-memexport-census.patch`) and
  `scripts/research/memexport_scan.py`. ReGPU's own count
  (`regpu-memexport-draw-count.patch`) is also 0 on SP_02.
- The R0 guest-state and presented-frame digest tooling is done. The fixed
  profile records swaps 3000, 6000, and 9000. ReXGlue hashes the synchronized
  raw 8888 frontbuffer; ReGPU explicitly reports that digest as missing until
  it exposes a post-resolve observer.
- The R0 measurement report tooling is done. Each fixed-profile run writes an
  atomic, checkpointed `bfbc2-measurement-report-v1` JSON file with frame-time
  percentiles, per-role thread CPU, ReXGlue GPU/draw/resolve counters, observed
  upload components, DXGI process-memory peaks, and adapter/driver identity.
  Every unavailable metric has a reason instead of a fabricated zero. ReGPU
  explicitly marks counters that its current adapter API cannot expose as
  missing.
- The five-run ReXGlue RelWithDebInfo baseline is done on D3D12 and Vulkan
  with one executable. Timing noise and resource ranges are recorded under R0
  in the plan. The run exposed and fixed missing Vulkan resolve/deferred-copy
  counter writes. All raw guest-state and presented-frame hashes were unique;
  stable campaign/output metadata matched exactly, but allocation and dynamic
  state did not. R5 remains blocked until normalized state components and a
  measured visual tolerance replace exact monolithic-hash equality.
- The R0 visible-defect inventory is recorded in `KnownIssues.md`. It includes
  the existing intermittent mission-2 defects and the user-reported ReXGlue
  Vulkan failures where first-person weapons and rigged or skinned models can
  be absent. Those Vulkan defects are deferred rather than mixed into the
  ReGPU CPU pass.
- `patches/regpu-command-processor-wait.patch` replaces ReGPU's empty-ring
  `Sleep(0)` polling with a notified atomic wait. Three 60-second 1x runs
  averaged 12.821 command CPU ms/frame versus 32.723 with
  `REGPU_NO_CP_WAIT=1`, a 60.8% reduction at the same 30 FPS. The first run
  had a p99 outlier, so this is accepted exploratory CPU work, not a completed
  R6 gate. `REGPU_DIRECT_DYNAMIC=1` lowered CPU further but remains off because
  guest-buffer overwrite and visual correctness are unproven.
- The missing-but-collidable SP_02 terrain had two independent ReGPU format
  defects. `patches/regpu-r16-texture.patch` keeps its Xenos `k_16` heightmap
  as native `R16_UNORM`; `REGPU_NO_R16_TEXTURES=1` restores the missing
  geometry. The restored surface was then overexposed because standalone
  Xenos `k_5_6_5` decoded red and blue in BC endpoint order.
  `patches/regpu-texture-565-channel-order.patch` corrects only that standalone
  format; `REGPU_565_R_HIGH=1` restores the former byte order for A/B testing.
  A fresh patch-versioned shader cache and F12 capture now show the SP_02
  heightfield and snow detail with a dark weapon and correctly exposed HUD.
  The rollback capture is the exact red/blue inverse at the texture payload.
  `patches/regpu-texture-weights.patch` also implements the terrain shader's
  previously missing 1D/2D texture-weight queries, with
  `REGPU_NO_TEXTURE_WEIGHTS=1` as its rollback. Keep the R5 item open for
  broader levels, mips, collision, free play, and shutdown; the original SP_02
  geometry and exposure blockers are cleared, and the CPU optimizations remain
  cleared as causes.
- SP_02's blue snow atmosphere was a separate GPU-producer/vertex-consumer
  resolve defect. ReGPU retained the rotating 256x32 RGBA32F particle-lighting
  tables as host textures, while the later vertex fetch read their unchanged
  zero guest ranges. The BFBC2 host now requests immediate writeback only for
  full, one-sample colour resolves with that exact size and format;
  `REGPU_NO_GPU_VERTEX_RESOLVE_WRITEBACK=1` restores the zero-table behavior.
  A forward F12 capture found 6,100 nonzero finite lookup values and moved the
  final emitter's median blue/red ratio from 5.51 to 2.23 (ReXGlue: about
  2.0-2.4), but temporal A/B testing then exposed localized snow-cloud
  flashing several times per second. Disabling writeback stopped the flashing
  and restored the blue result; forcing copied vertex fetches did not stop it.
  The table's feedback texture fetch is deliberately linear even though Xenos
  resolve memory is tiled. ReGPU incorrectly reused the logical host image,
  while ReXGlue decoded the tiled guest bytes through that linear declaration.
  `patches/regpu-zzzz-resolve-fetch-layout.patch` now falls back to current
  written guest memory when those layouts disagree; its focused test, clean
  patch application, link check, and optimized build pass. The accepted
  optimized run `run-20261104-214721-b5082ea0` presented 1,717 frames; the
  user observed neutral snow with no localized flashing. Its F12 capture
  decoded the scalar feedback across all 256 columns, kept the capture frame
  at 0 skipped draws, and the final 20-second interval held 30.0 FPS. Keep
  R5/R6 open for other routes and uncapped CPU/GPU synchronization cost.
- The accepted snow capture exposed a separate rifle-scope material mismatch.
  Its opaque scope draw was already about five times brighter than ReXGlue
  before the glass overlay, so blending and tone mapping were not the cause.
  ReGPU's translated fetch path supports Xenos per-component gamma conversion,
  but upstream leaves that metadata disabled by default. An existing
  `REGPU_TEXTURE_GAMMA=1` F12 capture reduces the scope's post-glass HDR value
  from approximately `(0.194, 0.136, 0.263)` to
  `(0.051, 0.022, 0.042)`; ReXGlue produces approximately
  `(0.045, 0.027, 0.056)`. The BFBC2 adapter now enables that metadata policy
  by default while preserving an explicit `REGPU_TEXTURE_GAMMA=0` rollback.
  The first validation caught that Win32 `SetEnvironmentVariable` changed the
  logged environment but not the C-runtime environment read by ReGPU's
  `getenv`; all shader gamma masks remained zero. The final adapter uses
  `_putenv_s`, and the focused test covers both the process default and an
  explicit override. In `run-20261104-224648-49a28607`, capture
  `scope-regpu-gamma-crt-fixed-20261104-224648-14880e28_frame1127.rdc`
  carried gamma mask `0x7` on material slots 3, 5, and 6. Its post-glass lens
  value was `(0.0513, 0.0296, 0.0588)`, close to the ReXGlue oracle. The user
  accepted the dark scope and confirmed the snow remained neutral and stable.
  Frames 600, 1,200, and the captured frame had 0 skipped draws, and normal
  close stopped and joined ReGPU after 1,477 presented frames.
- ReGPU now scans the active level and shared startup UI shader databases
  before releasing its first-swap hold. SP_02 supplies 2,826 containers and
  2,727 unique shaders with no malformed entries. The cold level scan compiled
  2,726 shaders in 171.7 seconds; adding the one unique shared shader took
  another 0.1 seconds. The final warm run prepared the databases in 2.8
  seconds, compiled zero shaders, rebuilt 815 recorded pipelines in 0.4
  seconds, and added no cache or manifest entries during the 60-second route.
  The original local cache was 497,630,476 bytes with 2,437 DXBC files and
  875 recorded microcode files. Default-on balanced optimization now stores
  checksum-protected compressed DXBC and pipeline data, atomically migrates
  legacy files in place, records per-level inventories, and safely prunes
  orphan DXBC. SP_02 is now 196,138,702 bytes (187.05 MiB), down 60.6%, with
  no temporary files. Maximum mode instead keeps only optimized DXBC and
  disables the persistent pipeline library; its full cold duration remains
  unmeasured. Keep R7 open for the host `bootScreen`, a reviewed BFBC2
  pipeline seed, and broader-route coverage; the SP_02 shader-compilation
  stutter is cleared on a warm cache.
- `scripts/Start-ReGPUPrewarm.ps1` moves that first-use wait out of gameplay.
  Its default `-Level SP_02` mode selects the package overlay without starting
  a campaign and stops after the terminal static-shader result plus validated
  scanner evidence. `-AllLevels` discovers 33 playable level packages while
  excluding `mp_common` and `sp_common`; it is intentionally explicit because
  a cold all-level cache can take hours and several GiB. The warm SP_02
  end-to-end balanced check completed in 5.4 seconds and did not change any
  cache count or byte. `-OptimizeShaderCache:$false` selects legacy storage;
  `-ShaderCacheOptimization Maximum` selects the expensive minimum-disk
  profile. The cache unit test and scanner/parser tests pass; the launcher
  suite has 56 passed, 0 failed, and 1 skipped.

## Rules for every item

- ReXGlue D3D12/Vulkan stays the default and the oracle. With
  `BFBC2_ENABLE_REGPU=OFF`, normal builds must not fetch, compile, link, or
  package ReGPU.
- Never copy PGR4 seeds, shader hashes, fence policy, budgets, environment
  defaults, or hooks. Never copy FH1-ReImagined adapter code.
- Never commit game-derived shaders, captures, or pipeline data.
- SDK changes go through a patch in `patches/` applied by
  `scripts/Initialize-Sdk.ps1`, never as untracked submodule edits.
- ReGPU changes go through a `patches/regpu-*.patch`, which the build
  applies to the fetched checkout (`cmake/bfbc2_regpu_patch.cmake`). Keep each
  one generic and switchable (a named `REGPU_*` A/B switch) so it can go upstream.
  A patch that only adds logging and changes no rendering or timing needs no
  switch; say so in the plan (as for `regpu-memexport-draw-count.patch`).
  Edits made directly in `<build>/_deps/regpu-src` are lost on the next patch
  step.
- A dropped draw, failed shader, missing memory export, or placeholder counts
  as a failure until it is classified in the plan.
- Record adapter, driver, preset, and ReGPU revision with every result.

## Time-box

R1-R4 plus the first stable SP_02 gameplay frame have **ten working days**.

Started 2026-11-03 with R1. Deadline: end of 2026-11-16 (tenth working day).

R0 runs in parallel and is outside the time-box, but its memory-export
census must be finished before the R4 gate is evaluated.

## Next (in order)

R1-R3 are done apart from item 1's manual check. R4's lifecycle work, the
frame-defect fix, the export-count comparison, and the continuation gate are
done (results under R4 in the plan). Continue the parallel R0 baseline before
starting R5.

### 1. R2: SDK graphics-system abstraction patch

Create `patches/rexglue-graphics-system-abstraction.patch`. See the plan's
"ReXGlue abstraction work".

- [x] Add ring setup, read-pointer writeback, interrupt callback, and shader
      storage operations to `IGraphicsSystem`; implement them in the existing
      `GraphicsSystem`.
- [x] Make `xboxkrnl_video.cpp` call the interface instead of casting to
      `GraphicsSystem`.
- [x] Remove or guard (checked `dynamic_cast` or interface method) the
      concrete casts in `ReXApp` for provider, presenter, overlays, and
      shader-cache setup.
- [x] Define `has_presentation()` / `SetupPresentation` for a graphics system
      with no ReXGlue provider or presenter. Injection already works through
      `ReXApp::OnPreSetup` replacing `RuntimeConfig::graphics`; do not add a
      new injection point. No ReGPU types in the SDK.
- [x] Add focused SDK tests with a minimal fake `IGraphicsSystem`.
- [x] Add the patch to `scripts/Initialize-Sdk.ps1` in the right order
      relative to `rexglue-primary-ringbuffer-handoff.patch` and the other
      graphics patches.
- [x] Rebuild `win-amd64-debug` against the patched SDK, then run one
      deterministic `Start-GameplayTest.ps1 -Level SP_02` launch each with
      `-GpuBackend d3d12` and `-GpuBackend vulkan`.
- [x] Fix `Initialize-Sdk.ps1` on the local pin: the submodule is re-pinned
      to the public `7eb0faf`, the pin's unpatched audio and `xam_input`
      changes are now patches, and the script applies the whole series.
- [ ] Check graceful shutdown and the overlays on both backends: launch
      normally, open and close the overlays, close the window, and confirm
      a clean exit with no abort report. The scripted launches end by killing
      the process at the timeout, so they don't test this.
- [ ] **Done when:** no unchecked cast from an injected `IGraphicsSystem` to
      `GraphicsSystem` remains on the ReGPU-reachable path; D3D12 and Vulkan
      startup, overlays, shader storage, and shutdown are unchanged (existing
      tests plus a deterministic `Start-GameplayTest.ps1` launch per backend);
      reapplying all patches to a clean pinned SDK succeeds. If the full SDK
      rebuilds every time, run `ninja -t recompact`.

### 2. R0: oracle and measurement baseline (parallel, outside time-box)

- [x] Define the measurement profile as a separate mode or script, not by
      changing `Start-GameplayTest.ps1` defaults: no present limiter
      (`--vblank_no_vsync_use_present_limiter` off), identical vsync and frame
      cap on every backend, `resolution_scale=1` with no per-axis scale,
      `-DisableTextureOverrides`, native rendering off, recorded
      `readback_resolve` mode.
- [x] Define a fixed SP_02 route as a committed stick script that starts
      after the confirmed intro skip.
- [x] Add a guest-state digest over a named set of guest state at fixed swap
      indices, and a presented-frame digest. Write down which state is in the
      set and why.
- [x] Add reporting for frame count, median/p95/p99 frame time, per-thread
      CPU (command processor, its workers, game thread), GPU time, draw and
      resolve counts, upload traffic, and peak dedicated/shared memory.
      Missing values are reported as missing, not zero.
- [x] Run the route at least five times on ReXGlue D3D12 and five on Vulkan
      in RelWithDebInfo. Report run-to-run noise for every timing field.
- [ ] Capture the full-screen resolve sequence, fences, queries, and CPU
      reads of resolved ranges (start from `-TraceGpuFrameAfterIntroSeconds`).
- [x] Memory-export census on ReXGlue: per shader, count draws with
      `eA`/`eM` exports, find the destination ranges, and trace whether the CPU
      or a later draw reads them. Result: 0 exporting draws on D3D12 and
      Vulkan SP_02 and on the D3D12 normal sequence (frontend through SP_01),
      and 0 exporting shaders across all 34 shader databases. CPU reads were
      not traced because there are no exports to trace.
- [x] Record visible defects of the ReXGlue baseline. The inventory is in
      `docs/Implementation/KnownIssues.md`; the ReXGlue Vulkan baseline can
      omit first-person weapons and rigged or skinned models, and those
      rendering fixes are explicitly deferred.
- [ ] **Done when:** repeat runs give identical guest-state digests at the
      checkpoints, or the nondeterminism is characterized and a tolerance is
      written into the plan's R5 gate; every measurement field is populated
      or marked missing; every exporting shader has a named consumer or
      evidence that none exists; captures support a first writeback policy and
      scene-boundary hypothesis. Then re-estimate R0's effort in the plan.

### 3. R4: executable and ring lifecycle (ten-day gate)

- [x] Run Default.xex -> Splash.xex -> Game.xex in the normal sequence:
      `Start-ReGPUTest.ps1 -NormalSequence` runs `Start-NormalCampaign.ps1
      -Flow new_game` (Start tapped on Splash, new SP_01 campaign, throwaway
      profile).
- [x] Log and verify each ring base, size, read/write pointer, generation, and
      interrupt-callback transition, including ReGPU's reset on the real
      Splash-to-Game handoff.
- [x] Verify guest vblank pacing and read-pointer writeback.
- [x] Hang watchdog: ReGPU's own watchdog calls the adapter's
      `logThreadStacks`, which adds a `hang report` line (ring, pointers,
      writeback, callback) to the thread stacks and `LogState`.
- [x] Run the title screen, the loading transition, and the deterministic
      SP_02 launch.
- [x] Classify the one skipped frontend draw (a line list, primitive 2) and
      the `VdPersistDisplay` allocation error. Both are in the plan under R4.
- [x] Fix the scene filling only the top-left of the frame (R3). The
      resolve and present rectangles were correct. The cause was a 4x-view
      clear of the 1x 640x360 atmosphere target, fixed by a ReGPU patch.
      Debug and RelWithDebInfo SP_02 frames now match ReXGlue's coverage.
- [x] Compare ReGPU's memory-export counts on the route with the R0 census.
      `regpu-memexport-draw-count.patch` logs ReGPU's count: 0 in 8,400
      SP_02 frames, matching the census. ReGPU does not detect pixel-shader
      exports at all (none exist in BFBC2).
- [x] **Gate (by the deadline above):** one stable, correctly presented SP_02
      gameplay frame; Splash-to-Game ring replacement with no stale packets;
      R0 census shows no required export consumer and ReGPU's counts match it;
      remaining failures are bounded to named shader, resolve, texture, or
      synchronization cases.
- [ ] **If the gate fails:** park ReGPU, keep the logs as evidence, write the
      outcome into the plan, and stop. Do not start R5.

## Later phases (only after the R4 gate passes)

Each phase's tasks and gate are in the plan. Expand them here when the phase
before them is done.

- **R5 correctness** (needs the rest of R0: normalized digest fields with a
  measured tolerance, the resolve captures, and the baseline defect list):
  translator census of the
  2,767 SP_02 `Single.res` shader containers (reuse the shader-database
  parser; commit no game data), draw/resolve count comparison with the oracle,
  full texture hashing first, broader validation of the traced 256x32 RGBA32F
  `resolveWriteback` policy and the native `k_16`, standalone `k_5_6_5`, and
  texture-weight fixes, per-level export census, validation of title through
  SP_02 and shutdown. Two fresh-profile new-pin normal sequences reached and
  saved the first SP_01 checkpoint. Their sampled frame-1200/frame-1800
  summaries each contained one generic skipped draw; this is not ReGPU's
  separate pipeline-wait counter, but its exact reason was not traced, so keep
  it as an explicit caveat.
- **R6 performance**: five runs per backend under the R0 profile; pass needs
  at least 15% less GPU-emulation CPU and 10% better p99 than the best
  ReXGlue backend, no median regression above 3%, all above noise. If it
  fails, keep generic findings as ReXGlue research and stop maintaining
  ReGPU. Read the plan's R6 note on the R0 baseline first: the 30 fps game
  pacing hides renderer gains in the median, five runs cannot resolve a
  10% p99 gain, so the CPU criterion decides the gate. A separate three-run,
  60-second exploratory D3D12 scale sweep is now recorded under R6: 1x is
  capped/tied, warm 2x is capped/tied, and ReGPU holds 29.972 FPS at 4x
  versus ReXGlue's 19.976 FPS, but ReGPU uses 23-44% more command CPU per
  frame with its original empty-ring polling. A later 1x diagnostic replaces
  that polling with a notified wait and cuts command CPU by 60.8%; it does not
  start or clear the formal R6 gate because full worker accounting,
  correctness, five-run backend comparisons, stable p99 evidence, and free
  play remain outstanding. The new-pin smoke reports are
  `20261110-214926-4eb43ec6` (cold),
  `20261110-215550-4f30d753` (warm), and
  `20261110-220451-9454159e` (settled-skip rollback). Warm default and rollback
  both sustained about 30 FPS with p99 41.891 and 41.648 ms. The first SP_01
  normal sequence emitted two recovered 10-second compilation/pipeline waits;
  a second fresh-profile sequence completed without either warning. Neither
  result clears the ten-minute streaming or formal performance gate.
- **R7 warm-up (SP_02 shader phase passes)**: the BFBC2-only active-level and
  shared-UI static list, automatic local pipeline manifest, and atomic
  revisioned caches are implemented. Balanced lossless cache optimization is
  default-on and reduced the measured cache by 60.6% without warm-cache
  growth. The measured warm route has no new shader or pipeline entries. A
  host `bootScreen`, reviewed BFBC2 pipeline seed, maximum-profile timing, and
  broader-route validation remain.
- **R8 FSR 1**, then **R9 FSR 3/DLSS super resolution** (explicit BFBC2
  scene-resolve boundary, not the first full-screen resolve; no frame
  generation).
- **R10 hardening**, approved:
  - [x] Item 1, real stop-and-join: implementation and deterministic tests are
        complete in `regpu-zzz-stop-lifecycle.patch`. `regpu::Stop()` wakes
        and joins ReGPU's guest, GPU, renderer, presenter, debug, scan, and log
        workers; BFBC2 waits for and releases its `XHostThread` objects instead
        of parking them until process exit. The optimized target, public API
        link check, headless lifecycle test, optional debug/async-log paths,
        and clean patch reapplication pass. The approved optimized SP_02 close
        (`run-20261104-210154-006b17ad`) joined both guest threads and every
        ReGPU worker, saved caches, and exited after `WM_CLOSE`; no parked
        thread, post-gate callback, or shutdown watchdog appeared. The lone
        post-module-unload `BaseHeap::Release` line matches the documented
        ReXGlue-only baseline and was not produced by a lingering ReGPU thread.
  - [ ] Plugin decision.
  - [ ] Launcher Developer-tab exposure.
  - [ ] `REGPU_DEBUG` policy.
  - [ ] Hardware/failure matrix. AMD, Intel, and other-CPU coverage is
        explicitly deferred because those systems are unavailable; continue
        local NVIDIA/CPU validation.
  - [ ] Packaging, notices, support/recovery documentation, and the
        `d3dcompiler_47.dll` decision.

## Deferred

### Mainline-refresh manual acceptance

- [ ] Run at least ten minutes of texture-streaming/free-play coverage before
      changing upstream's provisional 1 GiB texture budget.
- [ ] Repeat terrain/collision/free-play visual checks and paired 565, snow,
      scope gamma, HUD, transparency, weapon, and particle captures at the new
      pin.
- [ ] Exercise broader resize, fullscreen, MSAA, and AMD/Intel hardware
      coverage. These gates were explicitly deferred from the bounded
      2026-11-10 integration pass.

### R1: verify the non-AMD64 rejection

Deferred on 2026-11-03: no ARM64 Windows or Linux host is in use. It does
not block any gate.

- [ ] On an ARM64 Windows host, configure a `win-arm64-*` preset with
      `-DBFBC2_ENABLE_REGPU=ON` and confirm the `BFBC2_ENABLE_REGPU is
      supported only on Windows AMD64` error. On a Linux host, do the same
      with a `linux-*` preset. (On an x64 Windows host, the ARM64 preset fails
      in CMake's compiler check before the project's own check runs.)
- [ ] **Done when:** both messages are recorded under R1 in the plan.

## Not ReGPU work

Existing ReXGlue rendering defects (tracked in the handoff and
[KnownIssues.md](./docs/Implementation/KnownIssues.md)) and the native
renderer ([TODO_NATIVERENDERING.md](./TODO_NATIVERENDERING.md)) are separate
tracks. Record ReXGlue defects in the R0 baseline, but do not fix them here.
