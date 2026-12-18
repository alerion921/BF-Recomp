# Xbox 360 Recompilation Project Survey

Last verified: 2026-11-10

This document records implementation patterns from other Xbox 360 native
recompilation projects that are applicable to Battlefield: Bad Company 2.
Each survey separates reusable runtime infrastructure from title-specific
reverse engineering.

Related documents:

- [Architecture](./Architecture.md)
- [Rendering](./Rendering.md)
- [File formats and Blender importer roadmap](./FileFormats.md)

## Evaluation criteria

Projects are evaluated for:

- Build, manifest, and code-generation organization.
- Host application lifecycle.
- ReXGlue or other runtime modifications.
- Dynamic XEX handling.
- Emulated and native rendering integration.
- Shader analysis, compilation, and caching.
- Frame pacing and performance measurement.
- Input, audio, filesystem, and platform integration.
- Deterministic bring-up and regression-testing techniques.
- Handling of user-owned game data and generated code.

## Skate 3 Recomp

Surveyed revisions:

- [Skate 3 Recomp `f6e0ae87`](https://github.com/mchughalex/skate3recomp/tree/f6e0ae87fdfecbadb5c1e36c55d66a744187a3cd)
- [Skate ReXGlue fork `7eb0faf`](https://github.com/mchughalex/rexglue-skate3/tree/7eb0faf7787f5e01333c228b8e3f03c32f7295ea)
- [Skate 3 Recomp v2.0.2](https://github.com/mchughalex/skate3recomp/releases/tag/v2.0.2)

BFBC2 already pins the same ReXGlue fork and exact SDK revision as the surveyed
Skate 3 source. The native guest-output interface, native RHI, shader cache,
presenter cadence diagnostics, input backends, audio system, and platform
fixes are therefore already present in BFBC2's dependency.

### Project scale and maturity

At the surveyed revision, Skate 3 Recomp had:

- 227 source commits and nine releases.
- About 36,000 native-render-related source lines, excluding generated
  SPIR-V.
- About 4,000 HLSL lines.
- 47 guest-function overrides feeding native rendering.
- About 140 commits touching the native-render implementation.
- 1,750 retail and 1,727 Title Update 3 explicit function-boundary entries,
  plus 139 for EAWebKit.

The native renderer was developed after the emulated game was already
operational. Its history progressed from capture tools, to a first D3D12
geometry pass, to materials and special modes, then to the common RHI and
Vulkan. This is a useful sequencing model; the resulting renderer is not a
drop-in replacement for another title's renderer.

The v2.0.0 release reports more than twice the frame rate at about one quarter
of the GPU power draw versus the emulated renderer, with a larger uplift on
Apple Silicon. These are project-reported figures rather than BFBC2
performance expectations.

### Runtime and code generation

Skate's host follows the normal `rex::ReXApp` lifecycle:

1. Resolve portable or per-user paths.
2. Install game data and the supported title update when needed.
3. Construct the runtime and host presentation.
4. Register title-specific settings, input gating, and debug UI.
5. Register the separately generated EAWebKit module.
6. Launch the guest.

Its build has separate code-generation manifests for the main XEX and
EAWebKit. Retail and Title Update 3 use separate function maps, and the
build extracts XEXP patches from the user's title-update package before
code generation.

Useful BFBC2 implications:

- Keep each supported executable revision tied to its own hashes, manifest,
  and function configuration.
- Continue generating each dynamic XEX separately.
- Preserve explicit `setjmp`/`longjmp` metadata.
- Fail code generation when a revision-specific patch anchor no longer
  matches.
- Do not treat generated C++ as distributable project source.

BFBC2's Default/Splash/Game lifecycle is more complex than Skate's main
XEX plus EAWebKit arrangement because Splash and Game dynamically replace
one another at the same guest image base. Skate's registration pattern is
useful prior art but does not replace BFBC2's dynamic module manager.

### Native renderer architecture

Skate's title-specific native path is:

```text
Guest engine hooks
  - mesh and sorted-list submissions
  - transforms and bone palettes
  - shader constants and texture bindings
  - 2D, video, photo, and editor state
          |
          v
Per-frame capture records
          |
          v
Host FrameScene construction at guest Swap
          |
          v
Published scene snapshot
          |
          v
NativeGuestOutputRenderer callback
          |
          v
ReXGlue nrhi
          |
          +------------------+
          |                  |
          v                  v
       D3D12              Vulkan
```

The renderer callback returns `true` only when it produced a complete native
frame. Returning `false` yields to or retains emulated Xenos output. A sticky
pipeline failure also falls back to emulation, and a live renderer toggle
allows immediate A/B comparison.

The reusable framework is implemented by ReXGlue:

- [`NativeGuestOutputRenderer`](https://github.com/mchughalex/rexglue-skate3/blob/7eb0faf7787f5e01333c228b8e3f03c32f7295ea/include/rex/graphics/native_guest_renderer.h)
- [`native_rhi`](https://github.com/mchughalex/rexglue-skate3/blob/7eb0faf7787f5e01333c228b8e3f03c32f7295ea/include/rex/graphics/native_rhi.h)

The non-reusable portion is the Skate scene reconstruction: its guest
addresses, object layouts, mesh and palette extraction, material
classification, photo/editor handling, and HLSL ports. BFBC2 needs an
equivalent Frostbite-specific layer.

### Shader strategy

Skate does not use a general Xenos-to-native material translator. It:

1. Captures guest shader microcode, constants, textures, and draw state.
2. Disassembles microcode with ReXGlue's shader analyzer.
3. Reconstructs important material behavior in project-owned HLSL.
4. Validates native output against the emulated renderer and offline captures.
5. Groups known materials into a bounded set of native shader families.

On D3D12, embedded HLSL is compiled at runtime and its DXBC is cached by a
content-derived key. Vulkan uses offline-compiled SPIR-V for the same HLSL
entry points and variants.

BFBC2 should use the same process while taking advantage of Frostbite
DBX/material metadata and similarities with the PC data. Unknown materials
must remain diagnosable and fall back rather than silently rendering as a
plausible but incorrect substitute.

### Deterministic bring-up

Skate's demo-path component is one of the most directly useful patterns. It:

- Hooks named frontend state transitions.
- Completes the intro movie at the title's own movie-update point.
- Injects synthetic controller input.
- Waits for an explicit guest gameplay-presence value.
- Runs scripted input after gameplay settles.
- Stops its worker thread cleanly during shutdown.

BFBC2 now follows the same separation:

- `src/bfbc2_gameplay_test.cpp` owns the test-only campaign monitor and stock
  single-player startup call.
- `scripts/Start-GameplayTest.ps1` owns the temporary
  `XenonGameSettings.cfg`, refuses to overwrite an existing override, waits
  for the game process, and removes only an unchanged file that it created.
- The launcher enables Splash/menu/movie bypass, native-resolution emulation,
  30 FPS pacing, and presenter cadence logging.

BFBC2 still needs an authoritative gameplay-state signal and a scripted
movement/look verification sequence. Process liveness, loading threads, and
video playback are not sufficient proof that gameplay has been reached.

### Debugging and parity tools

Skate's native-render development uses:

- Live native/emulated switching and a visible active-renderer indicator.
- Paired native/emulated screenshots.
- Bounded draw, constant-bank, buffer, and guest-memory captures.
- Offline Xenos microcode disassembly.
- Frame-scoped scene-ring history.
- Synthetic camera motion and animation-pose signal recording.
- Per-stage CPU and GPU timings.
- Content fingerprints and bounded GPU-resource caches.

BFBC2 should add these incrementally. The first useful deliverable is a
bounded emulated-frame capture containing frame boundaries, render targets,
draws, shader identities, constants, texture fetches, and vertex/index
bindings. A complete debug overlay is not required before the first capture.

### Frame pacing

Skate distinguishes:

- Guest frame production at the title's Swap boundary.
- Emulated/native GPU work.
- Host presenter cadence.
- Display refresh and VRR behavior.

Its title-specific limiter uses an absolute schedule so sleep error does not
accumulate. BFBC2 targets 30 FPS, so validation must independently measure
guest gameplay swaps and host presents. A presenter reporting 30 updates per
second does not prove that gameplay, camera, or simulation state advanced 30
times.

### Input, audio, and platform support

Most portable behavior is supplied by the shared ReXGlue fork:

- XInput and SDL controller backends.
- Mouse/keyboard controller emulation.
- Audio and XMA host systems.
- D3D12, Vulkan, and MoltenVK support.
- Settings, keybind, profile, content-device, and portable-path support.

Skate's project layer mainly adds title-specific UI, installer behavior,
input gating, and automation. It does not provide a separate renderer-neutral
audio or networking implementation for BFBC2 to adopt.

### Licensing and content boundary

The ReXGlue fork used by both projects carries its permissive license in the
[SDK repository](https://github.com/mchughalex/rexglue-skate3/blob/7eb0faf7787f5e01333c228b8e3f03c32f7295ea/LICENSE).
BFBC2 directly uses and modifies that SDK under those terms.

A dependency's license does not automatically set the license of unrelated
application-owned source. The surveyed Skate application revision did not
contain a separate root license file, so BFBC2 directly reuses SDK interfaces
and independently implements the applicable architecture and title-specific
behavior rather than copying Skate's game-specific source.

Both projects keep retail executable data, assets, generated recompilation
output, DLC, and title-update payloads out of source control. Installer and
tooling code operates on files supplied by the user.

### Adopted and deferred patterns

Adopted now:

- Exact Skate ReXGlue fork and SDK revision.
- Reproducible SDK patches.
- Separate deterministic gameplay-test component.
- Safe temporary test-settings launcher.
- Guest-thread safe-point scheduling for the stock campaign call.
- Presenter cadence logging during the 30 FPS gameplay test.
- Per-revision code-generation configuration.

Adopt after rendered gameplay is stable:

- Bounded guest draw/state capture.
- Live native/emulated toggle and renderer indicator.
- Paired A/B screenshots.
- D3D12-first native diagnostic output.
- BFBC2 material-family HLSL and D3D12 shader caching.
- Offline SPIR-V and Vulkan after D3D12 correctness.
- Emulated-pass suppression only after per-pass validation.

Do not transfer directly:

- Skate guest addresses and structure offsets.
- Skate mesh, palette, entity, or frontend hooks.
- Skate material classifications and shader implementations.
- Skate-specific suppression pitch rules.
- Skate's assumptions about a single main executable and EAWebKit.

## ReGPU and GPU performance survey

Reassessed: 2026-11-10. Question: is ReGPU a viable or easier way to get
better performance and modern upscaling than ReXGlue's emulated Xenos path?

**Decision: keep ReXGlue D3D12/Vulkan and the
[native rendering plan](./Implementation/NativeRenderingPlan.md) as the
default path and visual oracle, but treat ReGPU as a credible, optional,
default-off feasibility target.** A public ReXGlue adapter now exists, so the
host integration is no longer hypothetical. ReGPU still translates the Xenos
command stream and emulates Xenos-visible behavior; it may be a faster route
to a complete experimental frame and temporal upscaling, but it does not meet
the stricter goal of eliminating GPU emulation. Migrating BFBC2 from ReXGlue
to XenonRecomp is not justified. The implementation sequence and acceptance
gates are defined in the
[ReGPU feasibility and integration plan](./Implementation/ReGPUPlan.md).

Surveyed revisions:

- [ReGPU `3fc85761`](https://github.com/zer0ducksgiven/ReGPU/tree/3fc857614b9d4db7f5e6e83bb03ce875f95e8b69).
- [PGR4-ReGPU `f9ee9401`](https://github.com/zer0ducksgiven/PGR4-ReGPU/tree/f9ee9401f738e9f30d6e16e97c6b43a19356454c),
  which vendors ReGPU under `thirdparty/ReGPU`.
- [ForzaHorizon1-ReImagined `2cb90efc`](https://github.com/FH1-ReImagined/ForzaHorizon1-ReImagined/tree/2cb90efca311f539eda2f76b56d4e4b4ea6091e0),
  including its merged, off-by-default
  [ReGPU plugin](https://github.com/FH1-ReImagined/ForzaHorizon1-ReImagined/pull/622)
  and [ReGPU fork `f4a685bf`](https://github.com/FH1-ReImagined/ReGPU/tree/f4a685bf2dc45fbbb22f5eaebdb37963781627bc).
- [RecompiledHaloReach `329148bb`](https://github.com/Dyotson/RecompiledHaloReach/tree/329148bb156e0710bcf7f89ced1044461ea7f18f)
  (ReXGlue).
- [pgr4-native `89705a9b`](https://github.com/safzanpirani/pgr4-native/tree/89705a9bef1a6e23ffcbde1a5d064c5eb4254dec)
  (ReXGlue).

The 15 standalone ReGPU commits reviewed between the former BFBC2 pin
`57143cb7` and `3fc85761` move several previously title-vendored ideas into
mainline: bounded texture residency with a default 1 GiB budget, texture-heap
reuse, host-GPU-complete fences without interrupt-thread stalls, worker-safe
occlusion queries, shader-worker wakeups, LOD fixes, upstream `k_16` fallback
support, resolve/cubemap fixes, and runtime fullscreen/MSAA setters. The tip
also documents Xenia-derived routines and carries Xenia's BSD-3-Clause notice.
BFBC2 rebased its complete 11-patch stack and retains a native `R16_UNORM`
path because its terrain heightmap needs all 16 bits.

### What ReGPU is and is not

ReGPU replaces ReXGlue's implementation of the Xbox 360 GPU; it does not
remove the emulated GPU abstraction. It consumes the guest PM4 ring, translates
Xenos microcode to HLSL compiled with `fxc`, models EDRAM surfaces, resolves,
MSAA and texture formats, and presents through D3D12. It is a command-stream
renderer, not a Frostbite scene renderer. It therefore competes with
ReXGlue's D3D12/Vulkan Xenos backends, not with BFBC2's scene-reconstruction
renderer.

That distinction creates a useful trade-off:

- If BFBC2's command stream is compatible, ReGPU can attempt the whole frame
  without first reconstructing terrain, characters, vehicles, destruction,
  particles, lighting, and UI as native scene data.
- It remains dependent on Xenos shader translation, EDRAM emulation, guest
  synchronization, resolve semantics, and title-specific compatibility work.
- It is Windows and D3D12 feature-level 12_0 only. It does not advance the
  Vulkan-parity milestone or the strict no-Xenos-emulation goal.
- It assumes a 1280x720 guest render base, which matches current BFBC2
  captures, but can draw and present at other host output resolutions.

Design points relevant to performance:

- Draw recording and translation workers, early or truthful fence modes, and
  asynchronous command-list splits.
- Command-stream lookahead, static shader scanning, disk caches, runtime
  vertex-shader variants, and a title-supplied pipeline seed.
- GPU-resident resolves with immediate or deferred guest-memory writeback only
  when the title requires it.
- Sampled change detection and optional direct reads from mapped physical
  memory to reduce upload work.
- Title-specific shader rewriting, per-draw constants, resolve policy, and
  live compatibility switches without putting title rules in the generic
  translator.

Recent project-reported measurements include:

- PGR4's worker and early-fence changes: about 116 to 155-158 fps on one
  Ryzen 5800X starting grid. Asynchronous list splits report about another
  10%, with p99 frame time from 12.6 to 9.2 ms.
- FH1's ReGPU adapter reports 98-100 to 106-108 fps from its draw thread on
  one replayed 5800X/RTX 4070 drive, and 99.3 to 105.5 fps from a
  profile-guided plugin build.
- A later FH1 comparison described ReGPU as smoother in the first part of a
  drive but about 93 fps versus about 108 fps for its Vulkan path. FH1 is
  consequently investigating pipeline seeding in ReXGlue rather than treating
  ReGPU as an automatic average-frame-rate win.

These are title- and machine-specific reports, not BFBC2 expectations.
Standalone `3fc85761` now includes the generic 1 GiB texture budget, eviction,
texture-pool, and truthful-fence/interrupt work that first appeared in related
title integrations. PGR4 still has title-coupled policies and measurements,
while standalone has changes not necessarily present in its vendored copy.
Results from one tree must not be attributed to the other.

### ReXGlue hosting is now proven

Current ReGPU has an explicit `REGPU_GUEST_ABI=rexglue` build. In that mode
ReXGlue retains the `Vd*` exports and ReGPU exposes `regpu::driver` entry
points for:

- interrupt callback and ring-buffer setup;
- read-pointer writeback and ring replacement;
- register MMIO;
- refresh-rate pacing; and
- live renderer switches.

The public ReGPU README still describes XenonRecomp ports as the supported
target, but the ReXGlue path is exercised by FH1-ReImagined's optional
`rexgpu-regpu.dll`. Its adapter provides concrete prior art for:

- a ReXGlue `IGraphicsSystem` GPU plugin and D3D12-only selection;
- guest virtual and physical allocation;
- ReXGlue `XHostThread` creation with a `PPCContext`;
- guest interrupt dispatch through `FunctionDispatcher::ExecuteInterrupt`;
- GPU-register MMIO forwarding;
- presentation into ReXGlue's existing host window;
- cache-root, frame-limit, refresh-rate, and graphics-menu integration;
- static shader scanning, a boot-time pipeline seed, and title shader hooks;
  and
- title-specific resolve writeback.

FH1 keeps the plugin off by default. Its merged smoke report reached the intro
and held approximately 60 fps, but a cold cache spent about 169 seconds
without presenting before recovering. The plugin cannot stop ReGPU's worker
threads cleanly; shutdown only saves caches and relies on process exit. Its
vkd3d-proton experiment also hung the GPU after a few frames. These are
acceptable constraints for a Windows-only feasibility spike, not for a
default production backend.

### Constraints for BFBC2

- **Backend.** D3D12 only. The native rendering plan requires Vulkan parity.
- **Memory exports.** Vertex-shader `eA`/`eM` exports are detected but their
  memory writes are dropped. BFBC2's stream includes memory exports, so a
  bounded dependency trace is an early go/no-go gate. A required CPU or GPU
  consumer cannot be repaired with a presentation-only workaround.
- **Texture changes.** Large sources are hashed every 64th dword plus the
  ends unless full hashing is forced. Current ReGPU rechecks active textures
  every frame by default, but a sampled hash can still miss a change. This
  intersects the stale-texture defects investigated in
  [Rendering](./Rendering.md#mission-2-rendering-investigation).
- **Resolve writeback.** Resolves remain on the host GPU unless the host asks
  for immediate or deferred guest-memory writeback. FH1 needed its own policy;
  BFBC2 needs a traced policy rather than copying another title's rules.
- **Fences, queries, and lifetime.** PGR4's recent exploded-geometry fix moved
  fences back behind real host GPU completion; the generic fence, interrupt,
  and worker-recorded query pieces are now in standalone ReGPU. BFBC2 must
  still validate ownership and overwrite timing, read pointers, and
  Splash-to-Game ring replacement.
- **First-use draw policy.** Upstream can skip alpha-blended draws and settled
  opaque draws while their shaders or pipelines build. BFBC2 defaults
  `REGPU_NO_SETTLED_SKIP=1`, retaining blended-effect skips while making
  settled opaque draws wait. Explicit `0` is normalized to an unset upstream
  switch because ReGPU treats every nonempty value as enabled.
- **Texture budget.** Mainline defaults to 1 GiB and supports
  `REGPU_TEXTURE_BUDGET_MB` and `REGPU_NO_TEXTURE_EVICT`. BFBC2 keeps that
  default provisionally; one bounded SP_01 sequence used 169-171 MiB of
  ordinary textures with no eviction, which is not a streaming budget study.
- **Coverage.** Proven on Forza Motorsport 2, Forza Motorsport 4, and PGR4.
  FH1 now proves ReXGlue hosting, but no Frostbite title has been tested.
- **Pinned SDK gap.** BFBC2's `IGraphicsSystem` exposes only lifecycle methods.
  Its video exports and `ReXApp` cast injected systems to the concrete
  ReXGlue `GraphicsSystem`. FH1 uses a newer GPU-plugin ABI whose interface
  includes ring, interrupt, and shader-storage operations. BFBC2 must port the
  minimum abstraction changes or build an equivalent in-tree adapter; the
  current object cannot safely be swapped.
- **Physical-memory path.** FH1 could not provide ReGPU a file-mapping handle,
  so it used the existing mapped address when possible and otherwise copied.
  BFBC2 should begin with the safe copy path and measure before attempting
  zero-copy integration.
- **What would be unavailable.** ReGPU does not provide ReXGlue's graphics
  provider, native RHI, guest-output callback, draw observers, texture
  overrides, Vulkan backend, or ImGui presentation path. The current native
  renderer cannot simply run on top of it. ReGPU must be a mutually exclusive
  startup backend, while the existing paths remain intact.

### Temporal upscaling status

Standalone ReGPU now contains spatial FSR 1 and optional FSR 3 and DLSS
builds. The temporal implementation has real inputs rather than the synthetic
inputs in ReXGlue's experimental temporal presenter:

- A Halton sequence jitters the main-view vertex positions.
- Each main-view draw can use generated shader variants. The vertex shader is
  run again with the prior frame's vertex constants, and the pixel shader
  writes previous-minus-current clip motion to an `RG16F` target.
- Draw history is matched heuristically by the shader pair, indexed-draw
  address/state, first vertex fetch, and occurrence. A changed order, a
  missing prior draw, a shader variant that is not ready, or a generated HLSL
  shape ReGPU cannot patch produces missing or reset motion.
- Depth is copied from the EDRAM depth target as scene tiles resolve.
- The scene color is upscaled before later post-processing and HUD draws.
  FSR 3 and DLSS receive color, depth, motion, jitter, frame time, and reset.

The implementation is promising, not BFBC2-ready:

- ReGPU ends the scene at the first full-width, full-height 1280x720 color
  resolve. Frostbite's deferred frame may have multiple full-resolution
  intermediate resolves, so BFBC2 needs a resolve census and likely an
  explicit title hook for the correct scene/HUD boundary.
- Point and rectangle draws do not get reconstructed previous positions, and
  transparent, disocclusion, reactive-mask, exposure, and particle quality
  have not been established for BFBC2.
- FSR 3 uses generic camera near/far/FOV guesses. The inspected path is super
  resolution only, not FSR frame generation.
- DLSS uses auto exposure, low-resolution motion vectors, and a custom project
  identifier. NVIDIA SDK access, runtime redistribution, and shipping
  requirements remain separate work.
- Current PGR4 builds disable their advertised FSR 1 path because menus were
  drawn at two scales; their launcher does not include FSR 3 or DLSS. FH1's
  optional ReGPU plugin exposes FSR 1 only. Standalone source capability is
  therefore not evidence of shipping temporal quality.

### ReXGlue performance evidence

None of these measurements are from BFBC2.

- **ForzaHorizon1-ReImagined** (`docs/perf.md`): races were bound by the
  emulated GPU's command-processor thread. RecompiledHaloReach SDK patches
  0028-0032 raised a seven-car race from about 41.5 to 59.7 fps, at a 60 fps
  cap. Patches 0036, 0038, and 0039 raised a race at 144 Hz from 72.8 to
  97.2 fps. The project also adapted ReGPU's lookahead as a ReXGlue
  pipeline-lookahead patch.
- **RecompiledHaloReach** (`docs/sdk_patches.md`) documents each patch.
  Patches that are not specific to Vulkan:

  | Patch | Change |
  | --- | --- |
  | 0029 | Type-0 register writes as ranges; −30% command-processor CPU per draw |
  | 0030 | `WAIT_REG_MEM` wakes on the guest vblank instead of sleeping 1 ms |
  | 0031 | Already-valid shared-memory requests skip the global lock |
  | 0032 | An unchanged fetch-constant rewrite keeps its bindings |
  | 0039 | `clear_memory_page_state` off by default; the pinned Skate fork already defaults it off |

  Patch 0028 is Linux-specific.
- **pgr4-native** (`docs/pgr4-perf-plan.md`): a native D3D-hook renderer took
  6.99 ms per frame against 7.94 ms for ReXGlue's Xenos path, 12.6% less,
  because game code dominated the frame. Enabling the recompiler's
  register-as-local options cut 17.9% on their own.

### Applying this to BFBC2

- No valid BFBC2 performance baseline exists yet. The recorded 66.67 ms per
  swap equals a 15 fps vblank multiple. The launchers default to the
  `win-amd64-debug` preset.
- [bfbc2_recomp_manifest.toml](../bfbc2_recomp_manifest.toml) enables none of
  the register-as-local code-generation options that the pinned SDK supports
  (`cr_as_local`, `non_volatile_as_local`, and related options).
- The vertex-buffer residency fix in
  [rexglue-graphics-memory-and-readback.patch](../patches/rexglue-graphics-memory-and-readback.patch)
  requests shared-memory ranges under the global lock on every draw. Reach
  0031 targets the same cost for pages that are already valid.

### Recommended bounded spike

The lowest-risk strategy is to improve ReXGlue where measurements justify it,
continue the native scene renderer for the long-term no-emulation goal, and
test ReGPU as a third, isolated startup backend. Do not replace the SDK fork
or stop the current native work based on source inspection alone.

1. Measure the deterministic SP_02 route on a Release or RelWithDebInfo
   build. Record per-thread CPU for the command processor, game main thread,
   and render thread, plus GPU time and draw counts.
2. A/B the register-as-local code-generation options.
3. Port the applicable Reach patches one at a time with A/B runs, pairing
   0031 with the BFBC2 residency fix.
4. In parallel, time-box a ReGPU host spike to ten working days:
   - add a default-off build option and startup selection;
   - port only the minimum newer ReXGlue GPU-plugin interface needed to remove
     the concrete casts;
   - wire memory, guest threads, interrupts, MMIO, refresh rate, cache root,
     and the existing host window using the FH1 adapter as behavioral
     reference, not copied GPL source;
   - prove Splash, title, loading, Game.xex ring replacement, one rendered
     gameplay frame, resize, and process shutdown; and
   - record every failed shader, dropped memexport, forced writeback, skipped
     draw, device error, and title-specific switch.
5. Continue only if that spike reaches the deterministic SP_02 route with
   stable frame digests, no required memory export missing, bounded title
   fixes, and no guest-state regression. Then spend a separate two-to-six
   weeks on visual parity, resolve/readback rules, cache warm-up, and paired
   ReXGlue performance captures.
6. Attempt temporal FSR or DLSS only after the correct scene resolve, depth,
   motion coverage, jitter, resets, exposure, and HUD boundary are proven.
   Add an explicit scene-boundary hook rather than accepting the first
   full-screen resolve by assumption.

Park the experiment if it cannot survive the Splash-to-Game transition or
produce a stable gameplay frame within the time box, if gameplay depends on
the dropped memory exports, or if its measured frame time does not improve on
ReXGlue enough to justify a second compatibility stack. A successful first
frame would reduce uncertainty, not establish campaign-wide readiness; a
shippable optional backend could still require months of title-specific
correctness and cache work.

### Licensing

- ReGPU, the FH1 ReGPU fork, and current PGR4-ReGPU are MIT. Copied code must
  retain the notice, as the
  [native rendering plan](./Implementation/NativeRenderingPlan.md#reference-and-licensing-boundary)
  requires.
- ReGPU `3fc85761` identifies gamma conversion, texture tiling, and packed-mip
  offset routines derived from Xenia. Xenia is BSD-3-Clause; BFBC2 retains
  that notice in `THIRD_PARTY_NOTICES.txt`.
- RecompiledHaloReach and pgr4-native are MIT.
- ForzaHorizon1-ReImagined is GPL-3.0. Treat its adapter as behavioral
  reference unless this project's licensing deliberately accepts that
  obligation; implement the host bridge against ReGPU's MIT API and ReXGlue's
  own interfaces.
- FidelityFX and NVIDIA NGX have their own SDK, binary, notice, and
  redistribution requirements. Review the exact versions before enabling or
  shipping FSR 3 or DLSS.

## Vulkan and native GPU survey

Surveyed 2026-11-03:

- [IzunaRecomp `0bc9638c`](https://github.com/YaibaKamikaze/IzunaRecomp/tree/0bc9638cb4d2956b69b7b4801a02315c335d27be),
  including its [native graphics system](https://github.com/YaibaKamikaze/IzunaRecomp/blob/0bc9638cb4d2956b69b7b4801a02315c335d27be/src/native/izuna_gpu.h),
  [Direct3D hooks](https://github.com/YaibaKamikaze/IzunaRecomp/blob/0bc9638cb4d2956b69b7b4801a02315c335d27be/src/native/d3d_trace.cpp),
  and [shader cache](https://github.com/YaibaKamikaze/IzunaRecomp/blob/0bc9638cb4d2956b69b7b4801a02315c335d27be/src/native/shader_cache.h).
- [Pinyon Shift `9494adad`](https://github.com/arcanite24/pinyon-shift/tree/9494adadef6a73b340d204f29cfa75d711b78c6a),
  including its [renderer description](https://github.com/arcanite24/pinyon-shift/blob/9494adadef6a73b340d204f29cfa75d711b78c6a/site/pages/renderer.md)
  and [upscaling backlog](https://github.com/arcanite24/pinyon-shift/blob/9494adadef6a73b340d204f29cfa75d711b78c6a/docs/UPSCALING_BACKLOG.md).
  Its pinned renderer dependency is
  [ShiftGlue `8e32080b`](https://github.com/arcanite24/shiftglue-sdk/tree/8e32080bfa4383b0bb7402a0f5289e4308de4383).

This is research, not a change to the approved
[native-rendering plan](./Implementation/NativeRenderingPlan.md).
In particular, that plan currently excludes general Xenos shader translation;
choosing a different architecture needs an explicit decision.

### Three different meanings of native Vulkan

| Path | GPU-facing work | Relevance to BFBC2 |
| --- | --- | --- |
| Current BFBC2 Vulkan | ReXGlue interprets the guest Xenos command stream and submits the translated work to the host GPU through Vulkan. | This already uses the physical GPU. Switching backends alone does not remove Xenos emulation. |
| IzunaRecomp | Hooks title-specific Xbox Direct3D calls, translates the game's shaders, and implements guest-visible GPU synchronization in a custom graphics system. Its current system does not consume the GPU command stream. | Closest to the goal of moving away from the emulated GPU, but its addresses, device layouts, and resource behavior are specific to Ninja Gaiden II. |
| Pinyon Shift | A title-specific Vulkan executor still decodes PM4 packets and retains Xenia-derived state, texture, and shader translation. It replaces other parts of the general emulated render path. | Useful for a bounded command census and upscaler integration, but it is not the same architecture as eliminating the command processor. |

Izuna's transition was incremental: its
[renderer history](https://github.com/YaibaKamikaze/IzunaRecomp/blob/0bc9638cb4d2956b69b7b4801a02315c335d27be/docs/NATIVE_RENDERER.md)
describes an earlier hybrid phase that kept the emulator for synchronization;
the current graphics-system header describes the later no-command-stream
implementation. Neither state should be inferred from the other.

Pinyon Shift reports FSR 2, FSR 3, and Windows DLSS support in its
[0.6.1 release notes](https://github.com/arcanite24/pinyon-shift/blob/9494adadef6a73b340d204f29cfa75d711b78c6a/docs/releases/0.6.1.md).
Its [Vulkan DLSS provider](https://github.com/arcanite24/shiftglue-sdk/blob/8e32080bfa4383b0bb7402a0f5289e4308de4383/src/ui/vulkan/vulkan_dlss_upscaler.cpp)
uses NVIDIA NGX and requests the necessary Vulkan extensions before device
creation. Its [camera code](https://github.com/arcanite24/shiftglue-sdk/blob/8e32080bfa4383b0bb7402a0f5289e4308de4383/src/graphics/vulkan/fh1_camera.cpp)
reconstructs depth and camera and object motion for that game. The
upscaling backlog also describes jitter and a HUD-less input; exposure and
other quality work remain open. These are useful patterns, not BFBC2-ready
camera, HUD, or motion-vector implementations. Super resolution and frame
generation are separate features.

### BFBC2 integration constraints

- The existing [native renderer](../src/bfbc2_native_renderer.cpp) rejects
  Vulkan, supplies inline HLSL, and deliberately leaves emulated draws enabled.
  The Vulkan native RHI requires SPIR-V. Its static-scene reconstruction is
  still incomplete and does not draw terrain, characters, or dynamic objects;
  see the [current TODO](../TODO_NATIVERENDERING.md).
- `RuntimeConfig::graphics` and `OnPreSetup` provide an injection point, but
  the pinned SDK's [video exports](../third_party/rexglue-sdk/src/kernel/xboxkrnl/xboxkrnl_video.cpp)
  cast the injected object to the concrete emulated `GraphicsSystem` for
  interrupt and ring-buffer calls. An unrelated `IGraphicsSystem` is therefore
  not a safe drop-in replacement. The abstraction or those call paths must be
  adapted, and guest-visible fences, callbacks, vblank, resolves, readbacks,
  memory exports, and Splash-to-Game ring-buffer handoff must be preserved.
  Izuna also patches its SDK; replacing BFBC2's fork wholesale would lose or
  conflict with project-specific fixes.
- BFBC2 already parses a locally extracted SP_02 shader database containing
  2,767 shader containers; see [shader database testing](./Implementation/Testing.md).
  This is a useful corpus for a translator spike, not evidence that all
  observed game shaders translate or render correctly. The existing
  [handoff](../handoff.md) records zero-stride vertex-fetch issues in the
  SDK analyzer. Game-derived shaders and traces must remain local.
- The configured Windows Debug build has Vulkan enabled but
  `REXGLUE_ENABLE_FIDELITYFX=OFF`. The SDK contains spatial FSR presentation
  code, but this build's `present_effect` exposes only bilinear. When
  FidelityFX is enabled with both backends on Windows, its `auto` backend
  selects D3D12; a Vulkan runtime evaluation must select
  `REXGLUE_FIDELITYFX_BACKEND=vk` and verify the resulting backend.
- The SDK's experimental temporal FSR dispatch currently binds the same
  color image as depth and motion, supplies zero jitter, and resets history
  every frame. It warns about synthetic inputs. Enabling that path is not a
  valid FSR 2/3 integration or a shortcut to DLSS.
- The local hardware probe enumerated an RTX 5070 and an integrated AMD GPU,
  not the requested RTX 4070. The Vulkan provider scores features and device
  type during automatic selection, so record the actual selected adapter.
  No BFBC2 Vulkan gameplay or RTX 4070 performance test was run for this
  survey.

### Proposed next steps

1. Establish a Release or RelWithDebInfo baseline for the same deterministic
   SP_02 route on both existing backends. Record the adapter and driver,
   resolution, pacing, game and command-processor CPU time, GPU time,
   frametime distribution, and visual defects. Use the existing
   [performance gates](./Implementation/NativeRenderingPlan.md#follow-up-performance-gates)
   where applicable; Debug timings are not a performance baseline.
2. Inventory BFBC2's Direct3D entry points and inlined state writes, plus
   observed shader, draw, resolve, resource, synchronization, and readback
   behavior across Splash, menus, loading, and gameplay. Keep the existing
   emulated path as the oracle. Measure shader translation and SPIR-V
   compilation coverage on the locally extracted corpus, including the
   vertex-fetch cases, and report every unsupported case.
3. If the inventory supports an Izuna-style route, prototype a separate,
   startup-selected and default-off graphics system. First prove a title
   screen with correct resource lifetimes, fences, interrupts, and swap;
   preserve the existing renderer as a startup fallback. Do not suppress
   emulated work until the replacement preserves guest-visible state and
   renders the complete scoped frame without unreported omissions.
4. Spatial FSR can be evaluated independently on the existing Vulkan output,
   with its effect on the already-composited HUD documented. For temporal FSR
   or DLSS, first supply correctly synchronized scene color, depth, camera and
   moving-object motion, jitter, exposure handling, reset events, and a
   suitable HUD composition boundary. Validate provider availability,
   licensing, resize and shutdown behavior, and fallback explicitly.

Izuna's project code and its XenosRecomp fork are MIT-licensed; ShiftGlue's
root licence is BSD-3-Clause. Check the relevant file provenance and
third-party notices before copying code or distributing vendor runtimes.

## Save and storage-device survey

Surveyed 2026-11-02 while investigating why BFBC2 checkpoints never save.
No surveyed port is a Frostbite title, and none needed to unblock a save that
never reached storage. The shared lesson is that a title saves only after its
own memory-card code has a storage device on record, and that choice is
normally made in the Press Start flow.

| Project | Finding |
|---|---|
| [MW2 recompiled](https://github.com/PaulCombal/mw2-recompiled/blob/HEAD/docs/saves.md) | The memcard code keeps one device word per controller; zero means "nobody chose" and puts the selector in front of the player. The console remembers the choice in the profile, so the port hooks `Memcard_InitializeSystem` and fills empty entries with device 1. `XamShowDeviceSelectorUI` must return `ERROR_IO_PENDING`; any other result, success included, is "the player refused". The title refuses to save if `XamContentGetDeviceData` reports too little free space. Create-always and truncate must empty the package first. |
| [SSF2T HD Remix](https://github.com/saulob/ssf2t-hd-remix-recompiled/blob/HEAD/docs/save-and-achievements.md) | No project code: the stock frontend calls the device selector, and ReXGlue's content manager handles the rest. |
| [Ridge Racer 6](https://github.com/Sirhalo23/RidgeRacer6-Recompilation/blob/HEAD/docs/SDK-NOTES.md) | ReXGlue answers an open of a missing package with `ERROR_PATH_NOT_FOUND`; RR6 accepts only `ERROR_FUNCTION_FAILED` (0x65B) as "no save yet" and treats anything else as a broken device. |
| [DPRecomp](https://github.com/LittleBitUA/DPRecomp/blob/HEAD/docs/CHANGELOG.md) | The save routine treats every error except "device not connected" and "write protected" as "not finished yet" and polls forever. |
| Dead Rising 2 (`docs/gotchas.md`) | The storage-device-selector path ran only in captures whose drive went through the frontend. |
| Skate 3, Army of Two, Forza Horizon | No save gating work: Army of Two's content-manager changes overlay DLC files; Forza Horizon's work is its own encrypted save format. |

BFBC2's SDK already writes device 1 from the selector, returns
`ERROR_IO_PENDING` through `xeXamDispatchHeadless`, and reports 3 GB free on
the dummy hard disk. The RR6 error-code mismatch may matter once BFBC2 reaches
storage. Unlike MW2, BFBC2 selects a device lazily inside each storage
operation, so preselecting one does not by itself make a save start; see the
[handoff](../handoff.md).

## Next survey

The next project survey should test these conclusions against another Xbox 360
recompilation with multiple dynamic XEX modules. The graphics surveys above
include racing titles, Skate, and Izuna, but their title-specific behavior
must not be assumed to apply to Frostbite.
