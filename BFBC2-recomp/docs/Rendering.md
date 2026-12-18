# Rendering

Last verified: 2026-11-02

This document describes the emulated reference renderer and the first
BFBC2-specific native diagnostic slice using ReXGlue's
`NativeGuestOutputRenderer` and native RHI.

Related documents:

- [Architecture](./Architecture.md)
- [File formats](./FileFormats.md)
- [Native rendering vertical-slice plan](./Implementation/NativeRenderingPlan.md)
- [ReGPU feasibility and integration plan](./Implementation/ReGPUPlan.md)
- [Known issues and investigations](./Implementation/KnownIssues.md)
- [Graphics settings and resolution scaling](./Implementation/GraphicsSettings.md)
- [Local PC texture overrides](./Implementation/TextureOverrides.md)
- [Networking](./Networking.md)
- [Upstream SDK graphics notes](./UpstreamNotes.md)
- [Xbox 360 recompilation project survey](./RecompProjects.md)

## Current paths

The normal path remains ReXGlue's emulated Xenos pipeline:

```text
Frostbite guest rendering code
          |
          v
Xbox 360 PM4 packets, shaders, resolves, and memory exports
          |
          v
ReXGlue Xenos command processor
          |
          +------------------+
          |                  |
          v                  v
       D3D12             Vulkan
          |                  |
          +--------+---------+
                   |
                   v
            host presentation
```

The title screen, menus, loading, and unsupported gameplay content continue to
depend on this path. It remains the visual and guest-state oracle.

Project-owned code also registers an optional diagnostic renderer controlled
by `bfbc2_native_render_mode=off|diagnostic|overlay|static`. The default is
`off`. `overlay` keeps the emulated output and blends the native static
scene over it at 50% opacity once the frame's scene is ready. It is the
mode for checking alignment. `diagnostic` replaces the output. `static` is
the strict mode: it replaces the output only for frames that pass every
check, and yields the rest to emulation. All three modes currently:

- Accepts only the verified `Game.xex` SHA-256
  `d42a913aeb1ae6ff1251d7b4913c8bba046426912a8a9c058f43bd0ec8d27b31`.
- Publishes one immutable scene snapshot per command-processor swap. The swap
  is observed on the command-processor thread, after that frame's draws and
  immediately before the native renderer runs for it, so the camera and the
  replaced frame are coherent. The guest `VdSwap` count is recorded
  separately as a guest-state token.
- Groups each frame's draws by render target, viewport, and camera. It takes
  the camera from the main-scene pass: the largest pass with a decoded
  camera, color writes, and depth testing, preferring the frontbuffer-width
  target. A frame without such a pass has no camera.
- Decodes the camera from BFBC2's per-object vertex constants: `c0-c3`
  object-to-world, `c4-c7` object-to-clip, `c8-c11` world-to-view, and
  `c12` eye position. The view and x/y projection scales come from the
  guest. Depth uses a native infinite-far projection, because the guest
  varies its depth mapping between the weapon pass, the scene pass, and
  individual objects. The `c188-c195` block decodes only in the first
  gameplay frames and is a fallback.
- Reconstructs 285 SP_02 rigid instances from three static groups using
  16 unique meshes.
- Measures draw coverage. Guest draws are matched to placed meshes by a hash
  of their index data, and to placements by world transform. Each snapshot
  records which placements the guest drew in its main color pass.
  `bfbc2_native_render_coverage_filter=true` draws only those. Signatures
  whose index data other level meshes share are marked at startup, and
  unplaced draws of them are ambiguous rather than unresolved. See
  [draw-coverage results](./Implementation/NativeRenderingPlan.md#draw-coverage-results).
- Draws the supported scene on D3D12 with indexed geometry, a D32 depth
  target, BC1/BC2/BC3 diffuse textures, and explicit diagnostic fallbacks.
- Preserves the complete emulated draw stream. No emulated pass is suppressed.
- Yields on unsupported backends; Vulkan parity is not implemented.

When the current frame's snapshot has a camera and the static meshes are
resident, the diagnostic renderer clears and replaces the guest output with
its native static scene. A snapshot from another frame is ignored.
Before that point it draws only its diagnostic marker over the emulated
output. It is a bring-up tool, not a complete gameplay renderer.

`static` replaces the output only when the frame has this command frame's
snapshot and a main-pass camera, its main-pass coverage is resolved, at
least one placement was drawn, every placed draw agrees with the native
clip transform, and the assets are resident. It then draws only the
main-pass placements. Every other frame yields to emulation and is counted
under one reason in `[NativeStatic]` log lines. In SP_02, every frame from
command frame 793 was native. See
[strict static mode results](./Implementation/NativeRenderingPlan.md#strict-static-mode-results).
Substitute materials do not yet reject a frame.

The validated SP_02 material census is 23 textured, 15 depth-only, and 7
explicit fallback subset definitions. Nine unique diffuse textures back the
23 textured definitions. A 1280x720 smoke run produced 492 color draws:
259 sampled a native texture, 233 used diagnostic fallback color, and 283
per-instance depth-only duplicates were skipped.

The deterministic campaign test reaches rendered, controllable gameplay in
SP_01 and the SP_02 opening. The latter runs in a window and automatically
skips the recognized opening without disabling later cutscenes.

The `gpu_backend` setting accepts `auto`, `d3d12`, or `vulkan`. On Windows,
`auto` prefers D3D12 and falls back to another compiled backend if setup fails.
The D3D12 smoke test selected the NVIDIA GeForce RTX 5070 through the
high-performance DXGI adapter path.

### Performance status

The native diagnostic slice is not currently a performance optimization. It
runs after the full emulated Xenos stream and adds native decode, upload, and
draw work. A sampled diagnostic cadence of roughly 67 ms per presentation is
not an isolated renderer benchmark and must not be interpreted as a native
speedup. Performance gains become plausible only after visual and guest-state
parity allow selected emulated passes to be suppressed. Fixed-frame paired
measurements are required before making that change or claiming an
improvement.

### Optional texture overrides

The emulated D3D12 path can experimentally match selected guest BC1 textures
to a locally generated pack and bind larger PC textures as separate host
resources. The guest texture memory and original installations are unchanged.
Unsupported matches use the original textures; Vulkan also uses originals and
reports unsupported overrides when a pack is requested. This pilot is not
the planned native renderer and is not known to fix the existing visual
defects. See
[Local PC texture overrides](./Implementation/TextureOverrides.md) for
matching restrictions, tests, and setup.

## Mission-2 rendering investigation

The user reports transparency problems, a missing first-person weapon, a
pixelated XM8 collectible, black regions of the viewport, and poor overall
image quality. Windowed D3D12 captures at native scale confirmed that the
symptoms are intermittent: one run showed a corrupted collectible with the
weapon present, while another showed a correct collectible and a missing
weapon body. Some black-viewport captures retained the scope, HUD, and a
vertical strip of scenery. These observations do not prove a common cause or
a link to the earlier friendly-AI failure.

The local SDK graphics patch addresses separate correctness defects:

- Shared-memory validity refresh could keep stale CPU-uploaded pages across
  cache clears or bitmap swaps. Validity checks and updates now use the global
  critical region. Refreshing also notifies texture watches for discarded
  CPU-backed pages while retaining GPU-written pages.
- A physical page could be cached before one of its guest aliases was
  allocated or made writable. Its watch was previously skipped, so a later
  write through that alias could leave the cached data stale. Watches are now
  deferred until the alias becomes writable; creating the alias alone does
  not discard GPU-written data. A host failure to change watch protection is
  fatal rather than silently continuing with an unwatched writable page.
- A delayed resolve readback could use a previous buffer before its submission
  completed, or evict an in-flight buffer. Fast readback now waits for an
  appropriate slot when necessary, and both backends retain in-flight buffers.
  Vulkan also checks mapped-memory invalidation; D3D12 handles queue-fence
  signaling results correctly.
- Both backends could reuse vertex-buffer residency solely from unchanged
  fetch constants, missing later guest writes. Each draw now requests the
  relevant ranges through shared-memory validity tracking.
- Guest writes could arrive between taking a texture snapshot and registering
  its invalidation watch. Batched and standalone texture loads now register
  watches before requesting the shared-memory snapshot. Failed loads return
  their components to an outdated state and schedule a retry on the next draw.
  Only the base and mip components actually prepared are marked up to date; a
  different component invalidated after preparation remains pending.

Focused regressions exercise these behaviors. The texture regression
reproduced both lost-invalidation cases before their fixes and covers base,
mips, batch fallback, and retry. The physical-alias regression reproduced a
missed write before its fix and now covers 4 KiB, 64 KiB, and 16 MiB guest
pages, allocation and protection transitions, adjacent GPU-written pages,
and debug heap scribbling. A separate Windows child-process test checks the
fatal protection-failure path. The fence regression uses a real D3D12 WARP
queue; the tests do not reproduce the full GPU drawing path.

The XM8 popup appeared as noise with an earlier texture-watch implementation.
In an untraced run, live guest-memory samples of its candidate texture changed
to the known-good image while screenshots continued to show noise resembling
earlier samples. This suggests stale displayed data, but the samples are not
atomic and do not identify the missed invalidation. An instrumented run later
uploaded good source bytes and showed the correct popup while the viewport was
largely black and the weapon body was missing.

After the physical-alias fix, two untraced default D3D12 opening runs showed a
correct popup and visible weapon without a black viewport in the sampled
frames. The opening skips were confirmed, but both closes triggered the
shutdown watchdog and indirect-ringbuffer errors. These limited observations
do not prove that any particular defect is visually resolved, or that the
alias regression caused the XM8 corruption. The reported visual defects
remain open.

Single D3D12 comparisons using `fast` versus `full` resolve readback and tiled
versus untiled shared memory did not establish a cause. The launcher exposes
these options for controlled comparisons without changing the saved game
settings. Its D3D12-only fuzzy-alpha option changes alpha-test comparisons
within an epsilon of `0.001`; it is not a general alpha-blending fix.
`-RefreshSharedMemoryEachFrame` is another opt-in comparison. One earlier
refresh run showed a correct popup and weapon, while a subsequent default run
showed a correct popup but missing weapon body. These single observations do
not establish that refreshing fixes either symptom.

The opt-in post-intro GPU trace is saved locally under `out/runs`. Its
initialization snapshots and invalidates shared-memory state, so it may alter
the image or timing. In one run a black viewport was visible just before the
capture and the image was normal afterward; this does not establish which
frame the trace captured or why the image changed. A 512x128 DXT5 texture
read in that trace decodes to the correct XM8 image. That establishes the
identity of a candidate source texture, not the contents of the source during
a corrupted run. A fuzzy-alpha comparison timed out before reaching gameplay,
so it yielded no visual result. PIX replay and event-list export on this
machine require Windows Developer Mode and have not been used. Traces and
captures contain game-derived data and should remain local.

## Why emulation remains the oracle

The emulated path provides:

- Original guest draw order.
- Xenos shader behavior.
- Resolve and render-target behavior.
- Menus, videos, UI, and loading screens.
- A visual and timing reference for native work.

Native rendering must not replace the reference path globally before it can
identify a supported scene and reproduce it correctly.

## Native guest-output interface

ReXGlue invokes a registered renderer with
`NativeGuestOutputRenderContext`:

| Field | Meaning |
| --- | --- |
| Backend | D3D12 or Vulkan |
| Guest output size | Dimensions of the title output image |
| Display size | Host presentation dimensions |
| `nrhi::Device` | Long-lived resource/pipeline device |
| `nrhi::Cmd` | Frame-scoped command recorder |
| Guest-output texture | Presenter-owned destination |

The callback returns:

- `true` when it produced the frame.
- `false` when ReXGlue should use or retain emulated output.

The guest-output texture enters in `kGuestOutput` or initial `kCommon` state and
must be returned to `kGuestOutput` before a successful callback returns.

## Native RHI capabilities

The current abstraction supports:

- D3D12 and Vulkan backends.
- Default, upload, and readback buffers.
- 2D, cube, and 3D textures.
- BC1 through BC5 plus common uncompressed and HDR formats.
- Render targets and D32 depth.
- Texture views and swizzles.
- Constant buffers, buffer SRVs, root constants, and texture tables.
- Runtime HLSL compilation on D3D12.
- Prebuilt SPIR-V on Vulkan.
- Graphics pipelines, vertex/index buffers, draw and indexed draw.
- Copies, explicit texture barriers, and readback.
- Submission counters and deferred destruction.
- GPU profile regions for scene passes.

Important contracts:

- Buffer offsets and copy row pitches are 256-byte aligned.
- Placed texture subresources are 512-byte aligned.
- Device creation/destruction/mapping operations are thread-safe as documented.
- Pipeline, view, shader, and command recording operations are render-thread
  only.
- `nrhi::Cmd` is valid only during the native render callback.
- Resource destruction is deferred against the submission timeline.

## Skate 3 reference architecture

BFBC2 pins the exact ReXGlue SDK revision used by the surveyed Skate 3 Recomp
source. The reusable native-output callback, RHI, D3D12 shader-bytecode cache,
Vulkan support, presenter cadence diagnostics, and emulated-pass suppression
infrastructure are already available.

Skate's project-owned renderer is a title-specific capture and reconstruction
layer:

```text
Guest engine hooks
        |
        v
Per-frame submission and constant capture
        |
        v
Host scene snapshot at guest Swap
        |
        v
NativeGuestOutputRenderer callback
        |
        v
ReXGlue nrhi and guest-output texture
```

Important lessons adopted for BFBC2:

- Reach stable emulated gameplay before native renderer work.
- Build bounded capture and A/B comparison tools first.
- Separate guest-thread scene capture from render-thread GPU submission.
- Return `false` for every unsupported or incomplete frame.
- Implement D3D12 first, then move shared rendering through `nrhi` to Vulkan.
- Port verified material families rather than attempting a universal Xenos
  shader translator.
- Compile/cache HLSL on D3D12 and use offline SPIR-V on Vulkan.
- Suppress emulated passes only after their side effects are understood.
- Measure guest frame production separately from host presentation.

The surveyed Skate implementation contains tens of thousands of lines of
game-specific mesh, entity, palette, material, UI, video, and editor handling.
Those parts do not transfer to Frostbite. See
[RecompProjects](./RecompProjects.md) for the full survey and adaptation
boundary.

## Intended BFBC2 renderer shape

```text
Guest state and traced Frostbite submissions
                   |
                   v
          BFBC2 scene extractor
          - frame/camera state
          - visible instances
          - terrain and water
          - lights and atmosphere
          - animation/destruction state
                   |
                   v
          Native content cache
          - MeshData decode
          - Xenon texture decode
          - material approximation
          - GPU resources/lifetimes
                   |
                   v
          BFBC2 native renderer
          - shadow/depth
          - opaque/transparent
          - terrain/water/vegetation
          - lighting/post effects
                   |
                   v
             ReXGlue nrhi
                   |
                   v
           guest-output texture
```

The asset decoder should consume the neutral structures described in
[FileFormats](./FileFormats.md), not Blender-specific objects.

## Renderer registration

Project-owned startup now:

1. Construct a BFBC2 renderer after runtime paths are known.
2. Register its callback with `SetNativeGuestOutputRenderer`.
3. Keep renderer state in the callback's `user_data`.
4. Unregister before destroying resources.
5. Yield with `false` whenever the current state is unsupported.

Registration is default-off and revision checked. Callback unregistration
happens while `user_data` is still valid. The SDK does not wait for callbacks
that loaded the renderer before removal. BFBC2 serializes those callbacks only
partially, through its render mutex; see finding 7 in the
[renderer audit](./Implementation/NativeRenderingPlan.md#findings).

Do not store frame-scoped `nrhi::Cmd` pointers or presenter-owned texture
pointers beyond their documented lifetime.

## Emulated fallback policy

Fallback is a product requirement, not only a debugging feature.

The native renderer should yield for:

- Startup states it cannot classify.
- Unsupported menus or overlays.
- Video playback.
- Loading screens.
- Missing/corrupt native assets.
- Renderer errors.
- Any scene where visual state would be materially incomplete.

Fallback must remain available per frame. A native renderer should never turn a
recoverable missing asset into a black frame or process termination.

## Emulated-pass suppression

ReXGlue contains infrastructure that can suppress selected emulated draws and
resolves while a native renderer is actively replacing frames. This is a
performance optimization developed around Skate 3 behavior.

It must not be enabled blindly for BFBC2.

Before suppressing any pass:

- Identify its render-target dimensions and purpose.
- Determine whether it writes guest memory consumed by game logic or the native
  renderer.
- Preserve memory exports, fences, queries, and command parsing.
- Verify menus and loading transitions.
- Compare with and without suppression across captures.

Until those requirements are met, execute the complete emulated stream even
when prototyping a native overlay.

## Data acquisition strategies

Native rendering needs both static assets and dynamic frame state.

### Static data

- FbRB and DBX asset graph.
- MeshData.
- Xenon textures.
- Terrain, water, and vegetation.
- Material/shader metadata.
- Skeletons and animation metadata.

### Dynamic data

- Camera/view/projection state.
- Instance transforms and visibility.
- Animation pose.
- Destruction and composite-part state.
- Dynamic lights.
- Particle/effect state.
- Weather/time-of-day state.
- UI and post-process state.

Potential observation points:

- Frostbite scene submission functions in recompiled Game code.
- Xenos register and constant updates.
- Draw packets and vertex/index bindings.
- Render-target and resolve boundaries.
- Guest object/asset-manager structures after formats are understood.

Prefer stable Frostbite-level hooks over reconstructing the complete scene from
low-level draws, but use low-level captures to validate every hook.

## Material strategy

The first native material system should be descriptive rather than a Xenon
shader translator:

1. Resolve mesh shader-set and texture references through DBX.
2. Classify common opaque, alpha-tested, transparent, terrain, water, and
   vegetation materials.
3. Map known texture semantics to a small native shader family.
4. Preserve unknown parameters for diagnostics.
5. Fall back when a material class is unsupported.

Xenon shader microcode can remain an emulated-reference input. Translating all
microcode is not required for the first native scene.

## Coordinate and geometry validation

Public PC tools contain multiple coordinate and winding workarounds. The native
renderer and Blender importer should share one tested transform policy:

- Define Frostbite world handedness and up axis.
- Define Blender and nrhi conversion matrices explicitly.
- Validate against known map landmarks.
- Check front-face winding after conversion.
- Compare bounding boxes with guest draw data.
- Preserve source transforms for diagnostics.

Do not bury axis swaps in individual resource decoders.

## Implementation phases

### Phase 0: instrumentation

Status: implemented for the supported SP_02 diagnostic slice.

- Reach a rendered, controllable campaign frame through emulation using the
  deterministic gameplay-test launcher.
- Capture frame boundaries, cameras, render targets, and draw counts.
- Add deterministic scene/frame identifiers.
- Establish reference screenshots and GPU captures.
- Record guest gameplay-swap cadence separately from presenter cadence.

### Phase 1: content cache

Status: initial rigid-mesh and BC-texture slice implemented.

- Integrate read-only FbRB/DBX indexing.
- Decode one rigid MeshData asset.
- Decode one Xenon texture.
- Upload through `nrhi::Device`.
- Validate lifetimes and cache eviction.

### Phase 2: native diagnostic overlay

Status: implemented on D3D12; Vulkan remains pending.

- Register a renderer that copies or annotates emulated output.
- Exercise guest-output state transitions.
- Verify D3D12 and Vulkan.
- Yield cleanly when disabled.

### Phase 3: static scene

Status: partially implemented for 285 SP_02 rigid instances. Depth and
conservative diffuse materials are active; culling, lighting, terrain, and
most placements remain pending.

- Reconstruct camera and static instance transforms.
- Draw unlit rigid meshes.
- Add depth, culling, and basic materials.
- Compare silhouettes against emulation.

### Phase 4: terrain and environment

- Heightfields and material layers.
- Water.
- Vegetation.
- Sky and weather approximation.

### Phase 5: dynamic scene

- Skinned meshes.
- Vehicles and characters.
- Destruction/composite parts.
- Dynamic lights and shadows.

### Phase 6: effects and composition

- Particles.
- Decals and soot.
- Ambient occlusion.
- Reflections and volumetrics where justified.
- Bloom, tone mapping, and color grading.

### Phase 7: hybrid UI

- Keep native 3D output while replaying or compositing guest UI.
- Fall back for unsupported frontend states.
- Validate video, pause, loading, and multiplayer overlays.

### Phase 8: suppression and optimization

- Suppress only measured redundant emulated passes.
- Stream and evict content by submission timeline.
- Parallelize CPU decoding.
- Cache shader bytecode.
- Add GPU-stage attribution and performance budgets.

## Testing matrix

Every native milestone should cover:

| Dimension | Cases |
| --- | --- |
| Backend | D3D12, Vulkan |
| Output | 720p reference, scaled output, resize |
| State | Splash, loading, menu, gameplay, pause, video |
| Content | Indoor, outdoor, terrain, water, vegetation, destruction |
| Transition | Native-to-emulated and emulated-to-native |
| Failure | Missing asset, failed shader, failed allocation |

Acceptance requires:

- No guest-state change when native rendering is toggled.
- Correct resource states on callback exit.
- No use-after-submit or early destruction.
- Frame-by-frame fallback without a restart.
- Visual comparisons against emulated output.
- No backend-specific assumptions in shared scene code.

## Debugging and metrics

Track:

- Native and emulated frame classification.
- Assets requested, resident, pending, and evicted.
- Decode/upload bytes per frame.
- Draw counts by pass/material.
- GPU profile regions.
- Fallback reason.
- Missing resource and material types.

Avoid unbounded per-draw logs. Use capture windows and counters so rendering
diagnostics do not change timing enough to hide synchronization bugs.

## Near-term completion criteria

Before calling the renderer "native":

- A BFBC2 callback is registered through the public native-output interface.
- At least one real in-game scene is reconstructed from game state and assets.
- Both D3D12 and Vulkan produce the same scene structure.
- Menus and unsupported frames fall back correctly.
- Emulated rendering can be re-enabled live for comparison.

The current diagnostic slice meets the callback and first real-scene criteria
on D3D12, but not Vulkan parity, general scene coverage, live hybrid UI, or
native/emulated visual parity. It must not yet be described as a replacement
renderer, and emulated-pass suppression remains disabled.
