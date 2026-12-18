# BFBC2 Native Rendering Vertical-Slice Plan

Last updated: 2026-11-02

> This is the approved implementation plan captured before the native
> rendering work began. Sections after
> [Implementation status and audit](#implementation-status-and-audit)
> intentionally retain their original future tense and proposed file layout.
> See [Rendering](../Rendering.md) for validated coverage and smoke-run
> results.

## Implementation status and audit

Audited: 2026-11-02, against commits `3b2aa8d` (renderer) and `f08cdd3`
(documentation). Updated the same day after the camera-pass census
([results](#camera-pass-census-results)), which resolved findings 1, 2,
and 7 and part of finding 3. Updated again after the draw-coverage oracle
([results](#draw-coverage-results)), which measures finding 5, and after
the strict static mode ([results](#strict-static-mode-results)), which
addresses option 4, and after the material gate
([results](#material-gate-results)), which addresses option 8. The
[layered material decode](#layered-material-decode) maps texture slots and
two BuildingBlocks material shaders offline, and
[layered material rendering](#layered-material-rendering) draws them.

The format, DBX, MeshData, texture, and content-store layers are bounded and
covered by focused tests. The largest gaps are in frame capture and frame
classification. Those layers diverged from this plan, and that divergence is
the source of most of the risks below.

### Todo status

| # | Todo | Status | Notes |
| --- | --- | --- | --- |
| 1 | Contracts and capture criteria | Mostly done | `Game.xex` SHA-256 check exists. Modes are `off`, `diagnostic`, `overlay`, and `static`. `static` classifies every frame and yields with one of eight stable reasons. Level identity is inferred from coverage, not observed. |
| 2 | External provenance | Partial | Code derives from `mathewsbinny/bfbc2-tool-suite` (MIT, recorded in `THIRD_PARTY_NOTICES.txt`), which this plan did not anticipate. The upstream origin of its Xenon untile algorithm is unverified. |
| 3 | Emulated SP_02 baseline | Mostly done | The draw observer reports render-target, viewport, shader, and index-buffer identity. An opt-in per-pass census and a one-frame constant dump identify the main-scene, shadow, half-resolution, and post passes and the camera layout. Resolve and texture-fetch identity are not captured. |
| 4 | Diagnostic launch mode | Done | `Start-NativeRenderingTest.ps1`, with launcher tests for explicit opt-in and invalid modes. |
| 5 | Lifecycle shell | Done (D3D12) | Registration, unregistration with callback drain, and output transitions. The diagnostic pattern replaces, rather than overlays, the output. |
| 6 | Frame capture and publication | Deviated | Snapshots are published at a command-processor swap that is ordered with draws. The camera comes from the main-scene pass's per-object constants `c0-c12`. Static instances still come from level DBX data rather than Frostbite hooks. See findings 3-5. |
| 7 | Runtime format core | Done | FbRB, DBX, and gzip layers in flat `src/bfbc2_*` files rather than `src/formats/`. |
| 8 | Static asset subset | Partial | Rigid MeshData and BC1/BC2/BC3 textures. BC5 and some mesh declarations are reported as unsupported. |
| 9 | Fence-gated content store | Mostly done | Bounded workers, versioned derived cache, and decoded/archive eviction. GPU resources are never evicted. See finding 6. |
| 10 | D3D12 static slice | Partial | `static` draws only the placements the guest drew in its main pass, and yields any frame with an unresolved required placement or a substitute or layered material (`substitute-material`). Two decoded BuildingBlocks layered materials are rendered; the other layered props are not, so no strict SP_02 frame is native. |
| 11 | Fallback, diagnostics, A/B | Started | An `overlay` mode blends the native scene over the emulated output. Per-frame draw coverage and clip agreement are logged. `static` counts yields per reason and the longest native streak. The opt-in `bfbc2_native_render_allow_substitute_materials` relaxation renders substitute frames anyway and counts them as `substituted`. Unresolved materials are logged with their candidate textures. There is still no live toggle or paired capture. |
| 12 | Vulkan parity | Not started | HLSL is embedded as strings; no SPIR-V generation. |
| 13 | Validation and documentation | Partial | Format and store unit tests exist. Camera decoding, main-pass selection, draw coverage, and the strict frame classifier have unit tests. Renderer tests cover only mode parsing, and nothing tests the observer-to-snapshot path except smoke runs. |
| 14 | Measurement and optimization | Not started | Correctly deferred. |

[Rendering](../Rendering.md#implementation-phases) uses a separate Phase 0-8
roadmap. Phases 0-3 correspond to todos 3-10 above; later phases extend
beyond this vertical slice.

### Deviations from the confirmed decisions

- **Scene source.** Static instances are parsed once at startup from every
  `StaticModelGroupEntity_*` group in the selected `level-00.fbrb` overlay
  ([static scene](../../src/bfbc2_static_scene.cpp)). This was a reasonable
  bring-up shortcut, but it carries no runtime level identity, visibility,
  LOD, or destruction state.
- **Camera source.** The camera is decoded from shader constants observed per
  draw, not from a Frostbite view hook. Only the view and x/y projection
  scales come from the guest; depth uses a native projection. See
  [camera-pass census results](#camera-pass-census-results).
- **Modes.** The planned `sp02_static` mode exists as `static`. It yields
  unless the frame is complete and its coverage is resolved; see
  [strict static mode results](#strict-static-mode-results). `diagnostic`
  still returns `true` on every D3D12 frame.
- **Fallback policy.** `diagnostic` and `overlay` still substitute a
  diagnostic color for unresolved materials and draw only the base layer of
  layered materials. Strict `static` enforces the runtime gate: it yields
  `substitute-material` for any such frame, and
  `bfbc2_native_render_allow_substitute_materials` is the explicit,
  counted diagnostic relaxation. See
  [material gate results](#material-gate-results).
- **Repository layout and shaders.** Flat `src/` files, inline HLSL, no
  `game_functions.toml` capture targets, and no shader-generation tooling.
- **SDK changes.** The observer APIs were first committed directly into the SDK
  submodule as an unpublished commit (`f0facd0`). This has been corrected; see
  [SDK reproducibility](#sdk-reproducibility).

### Findings

1. **Resolved: frame boundary and camera are not coherent.**
   `NotifyGuestFrameBoundary`
   runs on the guest thread in `VdSwap`. The draw observer runs on the
   command-processor thread, which lags the guest. The camera recorded at
   token N is whatever the command processor last decoded, possibly mid-frame
   N-1. The presenter later reads `latest()`, which may not correspond to the
   frame it replaces. This undermines every A/B gate that ties captures to one
   scene token.
   *Resolution:* the SDK patch adds a command-swap observer. It runs on the
   command-processor thread when the `VdSwap` packet executes, before
   `IssueSwap` invokes the native renderer for the same frame. Snapshots are
   published there, with `frame_token` counting command swaps and
   `guest_frame_token` recording the `VdSwap` count. The renderer ignores any
   snapshot whose token differs from the current command frame. No stale
   snapshot occurred in the SP_02 validation runs.
2. **Resolved: the camera may come from any pass.**
   [`FrameCapture::OnGuestDraw`](../../src/bfbc2_frame_capture.cpp) keeps the
   last `c188-c195` value that decodes as an orthonormal camera with a
   full-rank view-projection. Shadow cascades, reflections, and the
   first-person weapon pass (different field of view and near plane) can all
   pass that test. `surface_pitch` is available but unused.
   *Resolution:* draws are grouped by render target, viewport, and camera
   identity in each command frame. The camera is taken only from the
   main-scene pass ([results](#camera-pass-census-results)). The census
   also showed that `c188-c195` is zero in steady-state gameplay. The old
   decoder had latched a value from the first gameplay frames and reused it
   forever.
3. **Partly resolved: no frame is ever classified as unsupported.**
   `cached_camera_` is never cleared, so after the first camera every snapshot
   is `kComplete`, including menus, pause, loading, and cutscenes. The static
   list is published every frame from startup data.
   *Status:* the camera is now per frame. A frame without a main-scene pass
   with a camera publishes `kMissingCamera`, as SP_02 transition frame 767 did.
   Menus and cutscenes that render a perspective scene with this layout
   would still be `kComplete`. `static` mode also requires resolved
   main-pass coverage with at least one placement whose clip rows agree.
   A menu, cutscene, or other level that draws none of this level's
   placements therefore yields as `no-placements`. Level identity is still
   inferred this way rather than observed.
4. **The diagnostic marker replaces the output.** Before a scene is ready,
   the renderer draws an opaque full-screen triangle and returns `true`, so
   emulated output is not visible underneath it.
5. **Omissions are only counted.** Unresolved placements and unsupported meshes
   are counted at startup, but a frame missing them still returns `true`.
   *Status:* each snapshot now carries the frame's draw coverage. Main-pass
   draws of placed meshes that map to no placement are counted, and
   `StaticCoverage::main_pass_resolved()` reports whether there were none,
   ignoring signatures that other level meshes share. Draws of meshes with
   no native placement remain invisible to the oracle. `static` mode
   rejects unresolved frames.
6. **Transient failures become terminal.** `kQueueFull` and `kStopped` in
   `CommitStaticMeshes` and the per-frame mesh census set
   `static_render_failed` permanently. The plan treats queue pressure as
   retryable. It is latent today (25 assets, 256-entry queue).
7. **Resolved in BFBC2: unregistration does not drain in-flight callbacks.**
   `SetNativeGuestOutputRenderer(nullptr, ...)` only swaps two atomics; it does
   not wait for a presenter callback that already loaded the renderer
   pointer. `NativeRenderSystem::Shutdown` relies on `render_mutex`, but it
   writes `mode_ = kOff` after releasing that mutex. A late callback that takes
   the mutex inside that window sees `kDiagnostic` with a null device. It then
   recreates GPU resources that are never released, and it can run after the
   system is destroyed. This has not been reproduced. Set the mode inside
   the lock, and add a draining unregistration to the SDK; see
   [Upstream notes](../UpstreamNotes.md#native-render-frame-and-draw-observers).
   *Resolution:* `Shutdown` now takes the render mutex and sets the mode off
   immediately after unregistering. This waits for an in-flight callback and
   makes any later one yield before the capture, content store, and GPU state
   are released. The renderer object outlives the graphics system, so a late
   callback cannot run on freed state. A draining SDK API was deliberately not
   added, because `OnShutdown` can run while guest and command-processor
   threads are still terminating. Shutdown through a window close has not been
   re-run since the change; the validation runs ended at their timeout.

Smaller items:

- Vertex and index buffers use the upload heap, so the GPU reads them over the
  bus.
- Instance-to-mesh and subset-to-material lookups are linear string
  comparisons on every frame. They can be resolved to indices once because the
  instance list is fixed.
- The device-mismatch error logs on every frame.
- `kCacheVersion` must be bumped manually on any decoder change, or stale
  decodes are served from the derived cache.
- `LoadStaticScene` reads the full level payload synchronously at startup, and
  the content store reads it again.
- Back-face culling is disabled and textures use `_UNORM` formats. Winding and
  color space have not been checked against emulated output.

### Investigation options

In recommended order:

1. **SDK reproducibility.** Done; see below.
2. **Done: camera-pass census and coherent boundary.** Over one command-processor
   frame, log each distinct (`c188` hash, `surface_pitch`, `index_count`)
   group to identify which passes write those constants and in what order.
   Then latch the camera only from the main-scene render target. Add a
   command-processor-side swap observer that is ordered with draws, use it as
   the camera and presentation boundary, and keep `VdSwap` as the guest-state
   token. Do this before other visual work; every comparison depends on it.
3. **Done: overlay mode.** Blend native depth edges or a 50% tint over
   emulated output instead of replacing it. Camera, axis, transform, and
   winding errors become visible immediately without readback. See
   [overlay results](#overlay-and-placement-results).
4. **Done: minimal classifier and strict mode.** Add a strict `static` mode beside
   `diagnostic` that returns `false` when the camera was not latched this
   frame, the main-scene pass is absent, the level identity does not match, or
   coverage (option 5) is below 100%. Level identity could come from a VFS-open
   observation of `levels/*/level-00.fbrb`. See
   [strict static mode results](#strict-static-mode-results). Level identity
   is inferred from coverage, because the guest opens other levels' archives
   through symbolic links to the game device, outside project code.
5. **Done: draw-stream coverage oracle.** Match guest draws to native
   subsets by index data, and map them to placements by world transform, to
   report required versus drawn instances per frame. This makes the
   100%-instance gate measurable without Frostbite hooks. See
   [draw-coverage results](#draw-coverage-results). Vertex-fetch addresses
   were not needed.
6. **Frostbite hooks.** Trace the guest code that writes the camera constants
   back to view setup, and trace static-model-group creation and visibility.
   Only these make todo 6 achievable as planned, including destruction state.
7. **Vulkan preparation.** Move shaders to `.hlsl` files and add SPIR-V
   generation with source, entry, and macro hash checks (todo 12).
8. **Done: material coverage.** Break down the 7 fallback definitions and 233
   fallback draws by `StaticMaterialFallbackReason` to find the dominant
   resolver gap. See [material gate results](#material-gate-results). The
   remaining gap is layered materials, which need the pixel shader's
   texture-to-layer mapping.

Options 6-8 can proceed in parallel now that option 4 is done. The
coverage filter and `static` mode draw only what the guest draws. They
cannot yet hide what the guest's depth test rejects.

### Camera-pass census results

Collected on 2026-11-02 from three windowed SP_02 D3D12 runs at 1280x720.
These runs were the census runs, the constant dump of command frame 1500,
and a validation run with the new decoder. See
[Testing](./Testing.md#pass-census-and-constant-dump) for the options. The
command-frame tokens repeated within about five frames between runs.

Steady-state frames contain about 2,510 draws in about 50 groups:

| Target (pitch, color, depth) | Draws | Indices | Role (inferred) |
| --- | --- | --- | --- |
| 1280, `000C0000`, `000102D0` | 1,240 | 851,256 | Main scene, weapon, and later scene-target passes |
| 1040, `000C0000`, none | 761 | 399,293 | Depth-only (color mask 0) on a 1024x1024 viewport; same vertex shader as the next row; likely shadow maps |
| 1040, none, none | 271 | 68,345 | Depth-only, same viewport and pass as the previous row |
| 640, `000505A0`, `00010710` | 56 | 30,764 | Half-resolution pass |
| 1280, none, `000002D0` | 153 | 978 | Full-screen and post passes |

Smaller groups at pitches of 80-640 form a mip-chain-like sequence of
single-quad draws. The roles in the table are inferred from targets and
viewports, not traced to Frostbite code.

Camera findings:

- In steady state, `c188-c195` are zero for main-pass draws. They decode as
  a camera only in the first gameplay frames; this run's first such frame
  was 835.
- 310 of 824 main-target geometry draws use a per-object layout: `c0-c3`
  object-to-world, `c4-c7` object-to-clip, `c8-c11` world-to-view, and
  `c12` eye position, each as rows applied to column vectors. 271 of those
  agree on one view-projection within 1e-3. In 295, `c8-c11` maps the eye
  in `c12` to the origin.
- Every layout draw shares the same view and x/y projection scales
  (1.3547, 2.4083). That is a 45-degree vertical field of view at 16:9, and
  it applies to the weapon as well. The draws differ only in depth mapping.
  The weapon cluster uses near 0.1 with a short far range, the scene cluster
  uses a separate range, and some single objects have their own depth
  offset. The guest depth range is therefore not a usable native
  projection. The decoder keeps the guest view and x/y scales and builds a
  native right-handed infinite-far projection with near 0.1. This matches
  what the old `c188-c195` decoder produced in the first frames.
- With the new decoder, a camera appears at command frame 719. From frame
  789 onward every census frame selects the main pass: about 295 draws and
  363,000 indices on the 1280-pitch target, with the camera at the player's
  eye.
- The SDK command processor's `counter_` advanced by 3 per command swap, so
  it is not a swap ordinal. Guest and command tokens remained equal, except
  that the guest led by one at token 600.

Open questions: the census does not prove that this view is the one used for
the visible main image. That is the purpose of option 3. It also does not
cover menus, cutscenes, vehicles, or scoped views.

### Overlay and placement results

`bfbc2_native_render_mode=overlay` registers a guest-output post-processor
instead of the output renderer, so the emulated frame is always written.
When the current command frame's snapshot has a camera and the static meshes
are resident, it blends the native static scene over that frame at 50%
opacity with its own depth buffer. Otherwise it draws nothing.

A windowed SP_02 overlay run on 2026-11-02 first drew the scene at command
frame 727. The emulated image stayed visible underneath. Some native objects
appeared over terrain where the emulated image shows none. Offline checks
against the frame-1500 constant dump showed that this is a visibility
difference, not a camera or placement error:

- 114 of the 285 DBX placements match world transforms that the game
  uploads in its shadow pass (`c4-c6` rows), within 0.05 units. Their
  rotations equal the DBX matrices transposed, which is the expected
  convention difference. These include 58 of 67 BuildingBlocks and 40 of 119
  Stones. Level-data placements and the decoded camera therefore share one
  world space.
- Projecting the placement origins with the decoded camera lands them on the
  native draws in the capture. The nearest visible stone is about 18 units
  away; sandbags, razor wire, and building blocks are 100-140 units away in
  the valley.
- For every matched mesh, the shadow-pass index buffer appears in no
  main-pass draw in that frame. *Correction:* this does not mean that the
  main pass skips these meshes. The main pass draws them from another LOD
  and therefore another index buffer, in a main-target group that the census
  keys separately; see [draw-coverage results](#draw-coverage-results).

Pixel alignment against a visible emulated object is still unproven. The
coverage oracle has since shown numerically that the native placement and
camera reproduce the guest's object-to-clip transform for every placed
main-pass draw.

### Draw-coverage results

Collected on 2026-11-02 from three windowed SP_02 D3D12 overlay runs with
the oracle, plus an offline check of the earlier frame-1500 constant dump.

How it works:

- At load, every subset of LOD0-2 of each placed mesh gets a signature: its
  index count and an FNV-1a hash of its raw big-endian index bytes. The 285
  SP_02 placements yield 99 distinct signatures.
- For each 16-bit indexed draw whose index count matches a signature, the
  frame capture hashes the index bytes at `index_buffer_address` in guest
  physical memory. Equal hashes confirmed that BFBC2 uploads MeshData index
  data unchanged.
- A matched draw maps to a placement of a mesh with that signature when one
  of two constant layouts gives that placement's translation (within 0.05)
  and rotation (within 0.01). In the main per-object layout, `c0-c2` are
  world rows and `c4-c7` object-to-clip. In the shadow pass and the second
  main-target group, `c4-c6` are world rows and `c0-c3` object-to-clip.
- The main pass is every census group whose key equals the selected main
  pass apart from the camera hash. For each placed main-pass draw, the
  guest's object-to-clip x, y, and w rows are compared with the DBX placement
  times the snapshot's native view-projection.

Results from the opening view, steady state from command frame 900:

| Measure | Value |
| --- | --- |
| Hashed candidate draws | about 680 |
| Matched a placed mesh / placed (all passes) | 209 / 156 |
| Placements drawn in any pass | 102 of 285 |
| Main-pass matched / placed | 67 / 47 |
| Main-pass placements | 27 |
| Clip agreement (placed main-pass draws) | 47 of 47, max relative error 2.6e-6 |

- All main-pass matches were in a 472-draw group on the main 1280-pitch
  target. That group has the same render state as the selected main pass
  (`*`), and its draws interleave with it, but it has no decodable
  per-object camera. It is group 14 in the run logs; its placed draws are
  BuildingBlocks, RazorWire_stand, and Stones meshes.
- Native placement and camera therefore land placed geometry on the guest's
  clip coordinates to within float precision. Remaining pixel differences
  can come only from vertex decoding or visibility.
- Matching on translation alone placed 56 main-pass draws; adding the
  rotation check placed 47. The offline dump explains the 9 rejected
  draws: they sit at a BuildingBlocks Corner placement's origin but are
  yawed 90 or 180 degrees from it, with only 6, 33, or 75 indices. Short
  index buffers, such as a 6-index quad, are byte-identical across many
  meshes, so a signature alone cannot distinguish them.
- 20 main-pass matches are unplaced. All 20 are draws of other meshes
  whose index data equals a placed subset's; see
  [unplaced-match policy](#unplaced-match-policy).
- The filtered overlay draws 27-35 placements instead of 285. Those it
  draws still appear over foreground snow and the weapon, because the
  guest's depth test hides them and the overlay has no emulated depth.
- Hashing runs on every frame while native rendering is enabled. The census
  interval was exactly 20.0 seconds per 300 command frames both before and
  after the oracle. That looks like a frame cap, so it does not bound the
  hashing cost, which has not been measured.

### Unplaced-match policy

Each unplaced main-pass match is now logged with its index count, world
translation, and the nearest placement of a mesh with its signature. In the
SP_02 steady state, the 20 unplaced draws were:

| Draws | Indices | Nearest placement | Evidence in the frame-1500 dump |
| --- | --- | --- | --- |
| 9 | 6 | Straight or Corner origin, yawed 90 or 180 degrees | The placed object's 12- and 30-index subsets are drawn there with the placement's own yaw; the quad is a separate draw with another yaw |
| 4 | 6 | Exactly 10.0 or 12.5 units from a Straight placement, same rotation | A lone draw: no other main-target draw uses that world |
| 4 | 6 | 5-11 units away, rotated about 100 degrees | Drawn with 24- and 102-index subsets at the same world, which match no placed signature |
| 2 | 24 | 78 units from the only Block_Walls placement | Real worlds (clip error about 1e-7), drawn with a 33-index subset that matches no placed signature |
| 1 | 30 | 590 units from the only TelephonePole placement | `c0-c2` has scale (1.14, 2.36, 1.34) and does not reproduce the clip rows, so it is not a world transform |

None looks like an omitted placement of a placed mesh: subsets of one object
share one world transform, and no draw here shares a world with the rest of
a placed mesh. The startup scan below confirms that every one of these
signatures also occurs in another level mesh. The four lone quads are the
weakest case; they could be single-subset meshes or a LOD that draws only
one quad.

Policy: at startup, every MeshData resource in the level archive (657 in
SP_02, 30 of which do not parse) is hashed per subset. A placed signature
that occurs in another mesh, placed or not, is marked
`StaticDrawSignature::shared` (6 of 99 in SP_02, on 10 subsets). An unplaced
main-pass match with a shared signature counts as
`StaticCoverage::main_ambiguous_draws` and does not block
`main_pass_resolved()`. An unplaced match with an unshared signature still
does. All 20 unplaced SP_02 draws are shared, so steady-state frames are
resolved.

Limits: a placed match of a shared signature still counts as covering that
placement, even if the draw came from another mesh at the same transform.
The 30 unparsed resources and meshes outside the level archive are not
checked for sharing. Hashing vertex data would remove both limits but needs
vertex-fetch addresses from an SDK observer change.

### Strict static mode results

`bfbc2_native_render_mode=static` registers the output renderer, like
`diagnostic`. For each presented frame, `ClassifyStaticFrame` returns one
decision. The frame is native only if all of the following hold:

1. The snapshot was published for this command frame.
2. The snapshot has a main-pass camera.
3. Coverage was collected.
4. Main-pass coverage is resolved, as above.
5. At least one placement was drawn in the main pass.
6. Every placed main-pass draw was clip-checked and agreed.
7. All static assets are resident.

The native frame draws only the main-pass placements, with depth, over a
cleared background. Any other frame returns `false` and is shown emulated.

Two windowed SP_02 D3D12 runs on 2026-11-02 gave the same result:

- Frames 1-722 yielded as `incomplete`. Frames 723-770 were native. The
  transition at 771-792 yielded as `incomplete`. From 793, every frame was
  native until the 1800-frame timeout: a streak of 1,008 and 1,010 frames,
  well over the 300-frame runtime gate.
- No frame yielded for coverage, clip agreement, or assets.
- A capture at 120 seconds showed the near stone and the BuildingBlocks
  stack on the cleared background, drawn with the fallback checker
  material.

This does not meet the full runtime gate. Only static placements are drawn,
so terrain, characters, and effects are absent. The scene is not occluded by
geometry that the guest draws but the native scene lacks. Substitute
materials now reject a frame; see below.

### Material gate results

The 7 fallback definitions in the first strict runs were 5
`diffuse-texture-missing`, 1 `diffuse-texture-ambiguous` (the SP_02
Boulder), and 1 `shader-entry-missing` (TreeStump bark). Two resolver
findings changed the classification:

- **`Dt_` textures are color.** The scorer rejected every `Dt_` texture as a
  detail map, but `Dt_RazorWire` is the razor wire's only texture, and
  decoded `Dt_Stonewall_*` mips average a neutral grey. `Dt_` now ranks below
  a mesh's own color map instead of being rejected.
- **`OcRGB` and `Oc_RGB` textures are masks.** `BuildingBlocks_OcRGB`
  averages (155, 0, 53) and `Sandbags_OcRGB` (155, 0, 0). Shader entries show
  the BFBC2 prop material: an occlusion and layer-weight texture blends
  several tiled `Dt_` layers, often with a `_TRASH/Snow/Snow_Trash_01_C`
  overlay gated by `Snow_TrashMask_01`. The old scorer preferred `_OcRGB`, so
  most "textured" subsets were drawn with the mask (magenta block tops).

`ClassifyTexture` now separates color candidates from layer masks (a `Msk_` prefix,
a `/_MASK/` directory, `mask` or `decal` in the name, or an `_OcRGB`,
`_Oc_RGB`, or `_Oc` suffix) and other maps. A subset with
a layer mask or more than one color candidate is `layered`; its best base
layer is drawn in `diagnostic`, `overlay`, and relaxed `static`. SP_02 now
logs `classified 23/45 unique color subsets (15 layered)`: 8 single-layer,
15 layered, 6 `diffuse-texture-ambiguous` (all layered), 1
`shader-entry-missing`, and 15 depth-only.

`ClassifyStaticFrame` returns `substitute-material` when a main-pass
placement has an untextured, non-depth-only subset or a layered subset.
`RenderStatic` also yields it when a covered texture failed to decode or
upload, and `assets-not-ready` while one is still loading.

Two windowed SP_02 D3D12 runs on 2026-11-02 (140 seconds each):

- Strict `static`: 0 native frames. At frame 1800,
  `incomplete=744 substitute-material=1056`. Every frame from 723 on,
  except the 772-793 transition, yielded `substitute-material`.
- With `-AllowSubstituteMaterials`: native from frame 797 to the timeout,
  `native=1054 substituted=1054 streak=1004`. A capture showed the
  BuildingBlocks with grey stonewall sides and snow tops (no magenta) and
  the Boulder as the green fallback checker.

No strict SP_02 frame can be native until layered materials are rendered.
The shader database's parameter blocks list only a slot index and path per
texture, with no sampler or parameter names, so the layer and channel
mapping must come from the Xenon pixel shader or the guest's per-draw
texture-fetch constants. The next section decodes it from the pixel shader.

### Layered material decode

Done offline on 2026-11-02, without SDK patches.
[`ParseXenonShaderCode`](../../src/bfbc2_shader_database.cpp) splits a
shader into its constant table, literal constants, and microcode, and
`ParseShaderParameterTextures` reads a parameter block's texture table by
slot (layouts in [FileFormats](../FileFormats.md#materials-and-shaders)).
[`shader_database_survey.py`](../../scripts/research/shader_database_survey.py)
prints them per entry, and
[`xenos_disasm.cpp`](../../scripts/research/xenos_disasm.cpp) disassembles
the microcode with the SDK's `Shader::AnalyzeUcode`.

**Slot mapping.** A program's texture slot is its pixel shader's sampler
register, which the microcode fetches as the texture fetch constant of the
same index. This holds for 12,650 of 12,739 SP_02 program texture records;
the rest are not sampled by that variant. The guest's per-draw fetch
constants are not needed for this.

**Interpolators.** Vertex shader 639 (BuildingBlocks) writes `o3` = world
position (`c4-c6`, the world matrix), `o4` = normalized world normal, `o5` =
the occlusion UV set, and `o0-o2` = three shadow-cascade coordinates. Its
inputs are vertex `TEXCOORD` indices 0 (position), 1 (normal), and 4. Vertex
shader 151 also reads index 6 and writes `o5` = (index 6, index 4). Index 6
is the 32-byte vertex's offset-28 UV (what the rigid decoder reads as UV);
index 4 is offset 20.

**Each entry has a depth-only program and two lit programs.** The lit
programs differ only in lighting (the second adds `pointLightPos0`,
`pointLightColor0`, and `pointLightRadius0`); the albedo math is identical.
The shared output is `albedo * occlusion * colorScale * lighting`, where
lighting is hemisphere ambient plus a shadowed key light. Shadows and
lighting are out of scope, so a native model renders `albedo * occlusion`.

`BuildingBlocks_Walkway_SnowStones` (pixel shaders 492 and 739; textures
slot 1 `Dt_Stonewall_006`, 2 `SP04_SnowRough3_C`, 3 `BuildingBlocks_OcRGB`),
with `p` the world position and `n` the world normal:

```text
stone = lerp(tex1(p.zy * (0.15, -0.15)), tex1(p.xy * (-0.3, -0.15)), |n.z|)
a     = tex2(p.xz * 0.09)
b     = tex2(p.xz * 0.4)
snow  = b + 0.447 * (2 * a * b - b)
albedo    = lerp(stone, 1.5 * snow, n.y)       (n.y is not clamped)
occlusion = tex3(uv4).r * 0.5 + 0.5
```

`BuildingBlocks_Stones_SnowStones` (pixel shaders 68 and 1004; slot 1
`Dt_Stonewall_002`, 2 `Snow_Trash_01_C`, 3 `BuildingBlocks_OcRGB`, 4
`Msk_Generic`), with `uv6` the tiling UV:

```text
weight    = tex3(uv4).r * tex4(uv6 * 0.19).r
albedo    = lerp(1 - tex1(uv6), 1.2 * tex2(uv6 * 2), weight)
occlusion = tex3(uv4).r * 0.5 + 0.5
```

The `1 - tex1` is in the microcode (`add r1, -r1, c251.y` covers the stone
color fetched into `r1.yzw`); it has not been compared with a guest frame.
`BuildingBlocks_Main_SnowStones` (pixel shaders 63 and 751) samples only
`Dt_Stonewall_006` and its normal map, so it is single-layer. Only red of
`OcRGB` is read by these shaders.

**Scale of the remaining work.** The 13 placed SP_02 meshes use about 20
distinct lit pixel shaders. Several are larger graphs: the razor-wire base
(pixel shader 361) samples five material textures plus the reflection cube
map, and the sandbags (347, 1192, 1264, 1597) five. Hand-decoding each
family into a native model is reliable but grows with every new prop.
Translating the guest's own pixel shader with the SDK's shader translator
would scale, but it is "general Xenos shader translation", which this plan
lists as out of scope. That is a decision for the plan owner.

### Layered material rendering

The two decoded BuildingBlocks families are rendered natively since
2026-11-02. No SDK patch changed.

- **Recognition.** `HashXenonShaderCode` is FNV-1a over a shader's microcode
  dwords and literal float bits. `FindLayeredPixelShaderModel` maps the four
  lit pixel shaders to a `StaticMaterialModel`: Walkway `0xdf1c7f553809eb9b`
  (SP_02 index 492) and `0xd5051113766ad344` (739); Stones
  `0x4fa71422f985ee30` (68) and `0xcf7ced2126fcf22a` (1004). The resolver
  accepts a layered subset only if every program of its entry that samples a
  texture hashes to one family, the subset's vertex stride is 32, and the
  program's vertex declaration has `FLOAT16_2` usage index 4 at offset 20
  and index 6 at offset 28. Each sampled slot (1-3, plus 4 for Stones) must
  name the same texture in every program and resolve to one `XenonTexture`.
  Anything else stays a layered substitute.
- **Mesh.** `StaticMeshVertex::texcoord1` is the offset-20 set of the 32-byte
  layout. The native content cache is now version 2 (7 floats per vertex);
  version 1 files are removed and decoded again on first use.
- **Renderer.** The texture table is 4 wide (guest slots 1-4 at `t0-t3`, the
  white fallback in unused entries). `MaterialConstants` carries the eye
  position (from the inverse of the guest view), the model, and the output
  alpha. The pixel shader implements both formulas above and outputs
  `albedo * occlusion`. The normal is the face normal from
  `cross(ddx(p), ddy(p))`, turned toward the eye. In the relaxed modes a
  decoded subset whose layers are not all resident draws its base layer.
  Strict `static` waits for every layer (`assets-not-ready`) and yields
  `substitute-material` if one failed.
- **World space.** The mesh decoder uses the identity coordinate policy and
  coverage already proved that the DBX transforms match the guest's world
  matrices, so native world positions equal the guest's.

SP_02 results (2026-11-02, windowed D3D12):

- `bfbc2_static_scene_test` and the startup log report
  `classified 23/45 unique color subsets (15 layered, 5 decoded) for 12
  textures`: three Walkway subsets (`Block_Ground`, `Corner_Ground`,
  `Straight_Ground`) and two Stones subsets (`Corner_Bricks`,
  `Straight_Bricks`). All 12 textures decoded and uploaded with no failures.
- Strict `static` (log `out\runs\run-20261102-160154-bcb61f7f.log`):
  still `native=0`, `incomplete=748 substitute-material=752` at frame 1500.
  The remaining substitutes are the undecoded layered props (Boulder, razor
  wire, sandbags, and others).
- Relaxed `static -AllowSubstituteMaterials`
  (`run-20261102-160427-7e5733f1.log`): native from frame 792,
  `native=1057 streak=1009` at frame 1800. The first native frame drew 70
  draws: 36 decoded layered, 20 textured, 14 fallback. The capture shows
  the blocks with horizontal stone courses on the walls and white snow on
  the tops.
- `overlay -CoverageFilter` (`run-20261102-160708-f2589e81.log`) drew the
  same 70 draws. At the scripted viewpoint the guest's blocks are behind
  the weapon, trees, and snow, so the capture cannot confirm texture
  placement, hue, or the Stones `1 - tex1` inversion.
- `diagnostic` (`run-20261102-160937-4c3efe03.log`) drew 492 draws (133
  decoded layered, 179 textured, 180 fallback), which also confirms the
  output-pass refactor.

`BuildingBlocks_Main_SnowStones` (pixel shaders 63 and 751) is still drawn
as a single-layer `Dt_Stonewall_006` on the tiling UV. Its literals include
`-0.3, -0.15, 0.15`, the Walkway stone projection scales, so it is probably
world-space triplanar too and is then drawn with the wrong coordinates.

### Guest view attempt

On 2026-11-02 the SDK gained synthetic stick input
([rexglue-synthetic-stick-input.patch](../../patches/rexglue-synthetic-stick-input.patch))
and the launchers gained `-StickScript` to walk and aim after the SP_02
intro skip. The mission-2 start pocket is closed: the player stops about 17
units from the start at (233.76, 174.70, -162.97). Aimed from there at the
wall cluster near (214, 159, -318), the guest's walls are hidden behind the
forest, so the layered decode is still unverified against a guest frame.
Details and calibration are in the handoff.

SP_04 places 195 BuildingBlocks with the same SnowStones shaders. Its
meshes list several compiled shader sets, so the resolver now honors each
placement's `MeshShaderSet` from `StaticModelGroupMemberData.SpawnDatas`,
matched through the group havok asset's `Enums` array. SP_04 then resolves
5 decoded subsets, like SP_02. The SP_04 opening (`CS_26 - Intro`) is
skipped automatically; its helicopter ride has not yet shown the walls.

### World-to-clip camera layouts

At the SP_04 SnowStones walls (survey `survey-20261102-185333-551b8a88`)
most frames had no main pass, because no main-target draw used the per-object
layout (c8-c11 view, c12 eye). A search of every register window in the six
dumps for a matrix that splits into the capture-4 projection and a rigid
view found two more layouts, both carrying world-to-clip rows and the eye:

| Layout | World-to-clip | Eye | Example vertex shaders |
| --- | --- | --- | --- |
| A | c0-c3 | c4.xyz | `BA255752A90AEE0E`, `774B76EF88B3F90A`, `8D409C5AC74EBA62` |
| B | c4-c7 (c0-c3 a translation, c8 = 78) | c9.xyz | `AFC60441E8A3DB1F`, `40F9BEF0C3D3E737` |

The same eye is also in c257-c259. Object-to-clip rows of translated
objects split into a rigid view too, but their eye is relative to the
object and appears in no register. So
`DecodeXenosViewProjectionCameraConstants` splits the rows (x/y scales from
rows 0-1, view z from -row 3, row 2 limited to view z plus a constant,
right-handed) and requires the split eye to equal the eye constant within
1e-4 relative. True matches agree within 1e-7. Every non-match is off by
at least 1.0. A zero eye constant is rejected: camera-relative draws (VS
`1B3661449FBDE057`, no translation) would otherwise match it. The eye bits
are identical in layouts A, B, and the object layout, so the census camera
identity is now the eye words, the x/y scales, and the forward axis
(1e-3). All three layouts share one group.

Replaying the six dumps through the decoders: captures 1-3, 5, and 6 went
from 0 decoded main-target draws to 72-273, each frame with one world
camera plus the near weapon pass (x scale 2.0993). Capture 4 decodes 18
object-layout and 168 world-to-clip draws with the same eye.

With the camera decoded, the largest camera group in the SP_04 helicopter
ride became the terrain pass (VS `3AF26F1C38732B57`, `RB_DEPTHCONTROL`
`00708667`), whose depth control differs from the static models'
(`00700766`) only in stencil bits. Coverage then counted no static draws as
main. `TargetOf` now ignores stencil state (keeps z enable, z write, and
zfunc), so both count. Run `run-20261103-094309-c8386d11.log` against the
pre-change `run-20261102-180823-0572b927.log`: every census after the skip
has a main pass (before, about half had `main=-1`), with clip agreement
128/128, 92/92, 19/19, and 27/27. During the load (token 713) the guest
draws with a parked camera at (9999, 9999, 9999). That eye is in the
constants, so it is a real guest camera, not a false decode.

### SDK reproducibility

The renderer originally required SDK commit `f0facd0`. That commit was not on
any remote branch, and its observer changes were not stored in `patches/`, so
a fresh clone could not initialize the submodule. Its nested `imgui` and
`sdl3` gitlinks also pointed at local-only commits containing the existing
ImGui and SDL patches.

Correction made on 2026-11-02:

- Rebuilt the patch sequence from `7eb0faf` and confirmed that the result
  matches the `f0facd0` tree for every SDK file. The nested gitlinks
  intentionally remain at the `7eb0faf` values that the initializer expects.
- Added
  [rexglue-native-render-observers.patch](../../patches/rexglue-native-render-observers.patch).
  It adds the guest frame-boundary and draw observers, their D3D12/Vulkan and
  `VdSwap` call sites, and `nrhi::kTexturePlacementAlignment`.
- Regenerated
  [rexglue-vfs-full-path-symbolic-link.patch](../../patches/rexglue-vfs-full-path-symbolic-link.patch)
  to apply after the longest-match patch. It previously failed on a clean base
  because it was cut from a cumulative tree.
- Folded the `.hpd` read-position log into
  [rexglue-handle-table-and-io-diagnostics.patch](../../patches/rexglue-handle-table-and-io-diagnostics.patch).
- Re-pinned the submodule to `7eb0faf`. The local SDK checkout keeps
  `f0facd0` on branch `bfbc2-baked-f0facd0` for comparison.

See [Upstream notes](../UpstreamNotes.md#native-renderer-and-vfs-patches) for
which of these are upstream candidates.

## Problem and proposed approach

BFBC2 currently presents frames through ReXGlue's emulated Xenos command
processor. The project needs a Frostbite-aware native renderer without losing
the emulated path as its correctness oracle or breaking Default/Splash/Game
module lifecycle behavior.

The first delivery will add an explicitly selected diagnostic mode to the
existing `bfbc2_recomp.exe`. In that mode, BFBC2 will:

1. Observe a deterministic SP_02 frame through bounded emulated-GPU and
   Frostbite-level capture.
2. Publish an immutable, revision-checked scene snapshot at the guest frame
   boundary.
3. Resolve user-owned FbRB/DBX/MeshData/XenonTexture content at runtime into a
   neutral asset model and a local derived cache.
4. Draw a complete supported subset of depth-tested, textured static geometry
   through ReXGlue's `NativeGuestOutputRenderer` and `nrhi`.
5. Return `false` for every unsupported, incomplete, pending, or failed frame
   so the existing emulated image remains visible.
6. Bring the path up on D3D12 first, then require Vulkan parity before the
   vertical slice is complete.

This is a title-native scene renderer, not a replacement Xenos command
processor. ReGPU is an MIT-licensed behavioral and algorithmic reference, not
the renderer integration boundary. The separate, default-off
[ReGPU feasibility plan](./ReGPUPlan.md) does not change this delivery or its
acceptance gates.

## Confirmed decisions

- Architecture: Frostbite-specific scene reconstruction through ReXGlue's
  native guest-output callback and native RHI.
- Delivery boundary: renderer foundation plus one repeatable SP_02 static-scene
  vertical slice.
- Runtime isolation: the existing executable with a dedicated diagnostic launch
  profile; normal launches keep native rendering off.
- Asset path: runtime decode from the user's mounted game data, with bounded
  local derived caches and no required conversion step.
- Visual target: correct camera plus depth-tested, textured static geometry.
- Backend order: D3D12 first, followed by a Vulkan parity gate.
- External reuse: selective source reuse is allowed only from the standalone
  MIT-licensed ReGPU repository after provenance and notice review.
- Emulated draw/resolve suppression: out of scope and disabled throughout this
  delivery.
- Performance: keep the first delivery correctness-first, then run a separate
  measured optimization phase after Vulkan parity. That phase will verify the
  selected discrete adapter and suppress only emulated passes proven to have no
  required guest-visible side effects.

## Current-state findings

- BFBC2 pins ReXGlue commit
  `7eb0faf7787f5e01333c228b8e3f03c32f7295ea`, the same base surveyed in Skate 3
  Recomp. `NativeGuestOutputRenderer`, D3D12/Vulkan `nrhi`, submission counters,
  deferred destruction, shader bytecode caching, and presenter integration are
  already available.
- Project-owned source does not yet register a native renderer.
- The deterministic SP_02 launcher, one-frame GPU trace, D3D12 diagnostics,
  package-overlay materialization, gzip support, and transactional
  `FunctionDispatcher` hook patterns provide useful foundations.
- FbRB structure and selected MeshData/XenonTexture fields are documented, but
  the reusable format/runtime library and DBX resolver do not yet exist.
- `nrhi` is sufficient for this slice: one color target, D32 depth, 16-bit
  indices, triangle lists/strips, BC1-BC5 and selected uncompressed textures,
  explicit barriers, and bounded texture tables. Any newly discovered need
  must be demonstrated by the captured SP_02 subset before extending the SDK.
- ReXGlue already requests the high-performance adapter on Windows, asks DXGI
  for `DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE` on D3D12, and prefers discrete
  Vulkan devices when feature support is otherwise comparable. The native path
  uses the same selected device and queue; it does not activate a second GPU.

## Reference and licensing boundary

Reference revisions:

- Skate 3 Recomp:
  `f6e0ae87fdfecbadb5c1e36c55d66a744187a3cd`
- PGR4-ReGPU:
  `752dcff78fe4bf1ca0f2e9f49597d6669dddd777`
- ReGPU:
  `5924641be58ed9ad7baefc54d44f40e61c9323cc`

Rules:

- Skate 3 Recomp has no verified repository-wide license grant. Its
  application code, shaders, hook tables, and title-specific glue remain
  reference-only.
- PGR4-ReGPU had no repository-wide license grant at the reference revision
  above. It added an MIT `LICENSE` on 2026-11-02 (commit `4166b2d`); see the
  [survey](../RecompProjects.md#licensing). Code from revisions at or after that
  commit follows the same MIT reuse rule as standalone ReGPU, which needs a
  recorded post-license revision. PGR4-specific hooks and glue remain
  reference-only because they are title-specific.
- Standalone ReGPU has an MIT license. Reuse must be isolated to a specific
  function or algorithm, record source path/commit, retain the MIT copyright
  and permission notice, and be covered by BFBC2-owned tests.
- ReGPU texture-address code has a stated relationship to Xenia. Prefer an
  independently implemented, specification/test-driven decoder. If any related
  code is reused, resolve provenance and retain every applicable BSD/MIT notice.
- Do not vendor ReGPU or add a ReGPU backend in this delivery. Any optional
  command-stream backend work belongs to the separate
  [ReGPU feasibility plan](./ReGPUPlan.md).
- Do not commit extracted archives, decoded assets, captures, generated guest
  code, or game-derived golden images.

## Target architecture

```text
SP_02 deterministic launch
          |
          v
Bounded emulated-frame capture -----> local diagnostic artifacts
          |
          v
Revision-checked Frostbite hooks
  - frame boundary and camera
  - static submissions and transforms
  - stable asset/material identity
          |
          v
Immutable FrameScene snapshot
          |
          +-----------------------------+
          |                             |
          v                             v
Runtime content source             Frame classifier
  FbRB/package overlay               complete / pending /
  DBX references                     unsupported / failed
  MeshData/XenonTexture                    |
          |                                |
          v                                |
Neutral assets and derived cache           |
          |                                |
          v                                |
Fence-gated native content store <---------+
          |
          v
BFBC2 native renderer
  depth + opaque textured static pass
          |
          v
ReXGlue nrhi -> D3D12, then Vulkan
          |
          v
guest-output texture
```

### Runtime state model

The renderer will expose an explicit mode such as:

- `off`: default; no callback registration or capture overhead.
- `diagnostic`: callback/resource-transition test pattern and instrumentation.
- `sp02_static`: the supported vertical slice.

Only the dedicated native-render launcher selects a non-off mode. The native
callback returns `true` only in `sp02_static` when the current snapshot is
classified as complete and all required resources and pipelines are resident.
All other states return `false`.

Transient conditions such as assets still decoding remain retryable and emit
bounded status counters. Corrupt assets, hook revision mismatches, shader
compile failures, and allocation failures are logged explicitly, attach a
stable fallback reason, and disable the affected native path rather than
producing a success-shaped black or partial frame.

### Threading and ownership

- `Bfbc2RecompApp` owns one `NativeRenderSystem`.
- Guest hooks only capture bounded POD data and publish a
  `shared_ptr<const FrameScene>` at the authoritative guest frame boundary.
- The render callback never retains `nrhi::Cmd` or the presenter-owned output
  texture beyond the callback.
- Decode workers may parse and prepare upload buffers, but render-thread-only
  views, shaders, layouts, pipelines, and command recording remain in the
  callback.
- Upload regions and evicted resources are gated by
  `CurrentSubmission`/`CompletedSubmission`; no frame-modulo reuse assumption
  is allowed.
- Shutdown unregisters the callback first, rolls back guest hooks, stops and
  joins workers, then releases renderer state through deferred destruction.

## Planned repository surfaces

Existing files to change:

- `CMakeLists.txt`: add reusable format/render libraries, shader-generation
  steps, and focused test targets.
- `src/bfbc2_recomp_app.h` and `src/main.cpp`: own, initialize, register,
  unregister, and shut down the native-render system.
- `config/game_functions.toml`: add only capture targets proven necessary for
  the supported executable revision.
- `scripts/Start-GameplayTest.ps1`: expose reusable native-render arguments
  without changing its normal defaults.
- `docs/Architecture.md`, `docs/Rendering.md`, `docs/FileFormats.md`,
  `docs/RecompProjects.md`, and `docs/Implementation/Testing.md`: document the
  implemented boundary, invocation, fallback behavior, validation, and
  licensing conclusions.
- `patches/` and `scripts/Initialize-Sdk.ps1`: only if a bounded, backend-neutral
  capture observer cannot be implemented with existing ReXGlue diagnostics.
  Any SDK change must remain a reproducible patch and have focused tests.

New project-owned components:

- `src/formats/`: endian-safe binary reader, reusable FbRB index/payload layer,
  minimal DBX object/reference resolver, neutral rigid MeshData model, Xenon
  texture metadata/untile decoder, and one coordinate-transform policy.
- `src/rendering/`: diagnostic mode/configuration, hook transaction, frame
  capture, immutable scene types, frame classifier, runtime content source,
  native content store, renderer, and bounded metrics.
- `src/rendering/shaders/`: shared HLSL for the diagnostic and textured-static
  passes.
- `scripts/Start-NativeRenderingTest.ps1`: thin deterministic SP_02 launch
  profile over the existing gameplay-test path.
- `scripts/Compile-NativeShaders.ps1` or an equivalent CMake helper: generate
  and verify Vulkan SPIR-V from the same HLSL/entry/macro tuple used by D3D12.
- `scripts/Measure-NativeRendering.ps1`: follow-up benchmark profile that fixes
  route, backend, adapter, resolution, settings, warm-up, sample count, and
  output schema.
- Focused C++ and PowerShell tests under `tests/`.
- `THIRD_PARTY_NOTICES.txt` only if standalone ReGPU code is actually copied;
  otherwise document it as a reference without implying code reuse.

## Todos and dependencies

### 1. Freezing contracts and capture criteria

Define the renderer modes, lifecycle, snapshot schema, supported SP_02
classification, fallback reason taxonomy, metrics, local artifact layout, and
acceptance capture procedure. Record executable/content revision checks before
introducing hard-coded hook addresses.

This todo has no implementation prerequisite.

### 2. Auditing external provenance

Record the exact external revisions and per-file license status. For every
candidate ReGPU helper, decide between independent implementation and MIT reuse,
then specify required notices before code is introduced. Explicitly reject
unlicensed Skate application source and PGR4-ReGPU source from revisions
before its 2026-11-02 MIT license.

This todo is independent and blocks any externally derived implementation.

### 3. Capturing the emulated SP_02 baseline

Use the existing deterministic launcher and one-frame GPU trace to capture a
bounded target frame: guest swap identity, camera candidates, draw count,
render targets/resolves, shader identities, constants, texture fetches, and
vertex/index bindings. Add only the smallest structured ReXGlue observer needed
when existing trace output is insufficient. Captures stay under `out/runs`.

This todo is independent of renderer implementation and supplies evidence for
hook selection and `nrhi` capability decisions.

### 4. Adding the isolated diagnostic launch mode

Add the default-off renderer mode and a thin
`Start-NativeRenderingTest.ps1` profile that fixes SP_02, backend, window,
settings snapshot, and renderer mode. Extend launcher tests for argument
validation, cleanup, and proof that normal gameplay launches do not enable the
renderer.

Depends on todo 1.

### 5. Building the native-render lifecycle shell

Introduce `NativeRenderSystem`, app ownership, callback registration, explicit
unregistration, shader-cache path configuration, shutdown ordering, and a
D3D12 diagnostic test pattern. Exercise the exact output transition
`kGuestOutput -> kRenderTarget -> kGuestOutput`; return `false` on every setup
or pipeline failure.

Depends on todos 1 and 4.

### 6. Implementing bounded frame capture and publication

Correlate the emulated baseline with Frostbite functions, then add a
revision-checked transactional hook table. Capture camera, frame token, static
rigid submissions, transforms, and stable asset/material identity. Copy all
render-thread-required dynamic values into an immutable snapshot and publish it
only at the proven guest frame boundary. Roll back all hooks if any target is
missing or cannot be replaced.

Depends on todo 3.

### 7. Extracting the reusable runtime format core

Refactor the FbRB parsing currently hidden in package-overlay implementation
into a bounds-checked library without changing overlay behavior. Add minimal
DBX traversal and reference resolution sufficient for captured static assets.
Keep neutral structures independent of the renderer and Blender. Use synthetic
fixtures plus optional user-local corpus tests.

Depends on todo 2.

### 8. Decoding the static asset subset

Implement rigid 16-bit-index MeshData and the texture formats actually observed
in the target capture, including endian conversion, swizzle, tiling, packed
mips, and strict bounds validation. Centralize coordinate handedness, up axis,
winding, and UV policy. Unsupported declarations and formats are explicit
results, not approximations.

Depends on todos 3 and 7.

### 9. Building the fence-gated content store

Resolve content through the active package-overlay/VFS view, key assets by
revision/path/type/payload identity, decode on bounded workers, and commit
uploads in the render callback. Add local derived-cache versioning and
corruption handling. Create texture views and pipelines only on the render
thread, and gate upload-region reuse and eviction by completed submissions.

Depends on todos 5 and 8.

### 10. Rendering the D3D12 static vertical slice

Convert the published camera and static instances into a render list, allocate
depth at output size, upload transform/material constants, and issue the opaque
textured pass through `nrhi`. Render every required static instance in the
declared supported subset or reject the whole frame. Keep lighting, shadows,
terrain-specific blending, vegetation, water, dynamics, and UI out of this
slice.

Depends on todos 6 and 9.

### 11. Hardening fallback, diagnostics, and A/B comparison

Add bounded counters and one stable reason for every yielded frame; expose
snapshot age, required/resident/unsupported assets, draw counts, submission
lag, and active backend. Add live diagnostic/native/emulated selection and
paired captures tied to the same published scene token. Verify that the full
emulated stream still runs and that toggling display paths does not mutate
guest state.

Depends on todos 5, 6, and 10.

### 12. Adding Vulkan shader and renderer parity

Generate committed or build-produced SPIR-V from the same HLSL variant
identity, store a source/entry/macro hash, and fail validation on stale blobs.
Run the same scene/content code through Vulkan, fixing shared abstractions
rather than branching title logic by backend. Validate non-coherent memory,
render-pass closure on fallback, resize recreation, and deferred destruction.

Depends on todo 10.

### 13. Completing validation and documentation

Run focused unit/integration tests, D3D12 WARP checks where applicable, D3D12
and Vulkan validation layers, deterministic SP_02 runs, resize/scaled-output
cases, failure injection, and normal-launch regression checks. Update the
architecture, rendering, formats, testing, upstream, and project-survey
documentation. Add third-party notices only for code actually reused.

Depends on todos 2, 11, and 12.

### 14. Measuring and optimizing the mature native path

After the cross-backend vertical slice is complete, verify and record the active
adapter, then benchmark emulated, native-with-full-emulation, and candidate
suppressed modes on the same deterministic route. Record guest and presenter
cadence, CPU frame cost, per-stage GPU time, draw counts, upload traffic,
fallbacks, peak dedicated/shared GPU memory, and optional power telemetry.

Classify emulated passes by render target, resolve, memory export, query, fence,
and later guest read. Suppress one proven-redundant class at a time behind an
explicit experimental setting. Retain a suppression rule only when guest-state
digests, scene-submission digests, visual parity, transitions, and failure
fallback remain valid. Do not attempt multi-GPU rendering; both native and
emulated paths continue to use the one selected ReXGlue device.

Depends on todo 13. This is a follow-up and does not block the correctness
vertical slice.

## Dependency summary

```text
contracts -> diagnostic mode -> lifecycle shell
baseline capture -> frame hooks
provenance -> format core
baseline + format core -> asset decoders
lifecycle + decoders -> content store
frame hooks + content store -> D3D12 static slice
D3D12 slice -> fallback/A-B hardening
D3D12 slice -> Vulkan parity
provenance + hardening + Vulkan parity -> final validation/docs
final validation/docs -> measured adapter/performance optimization
```

## Verification and acceptance gates

### Automated tests

- Synthetic FbRB/DBX/MeshData/texture fixtures cover valid input, truncation,
  overflow, bad offsets, bad counts, unsupported declarations, endian
  conversion, swizzle, tiling, and mip bounds.
- Package-overlay tests prove the refactor produces byte-identical logical
  archive behavior for existing generated fixtures.
- Hook-transaction tests prove all-or-nothing install and rollback.
- Snapshot tests prove monotonic frame tokens, immutable publication, stale
  rejection, and shutdown without a live callback.
- Classifier tests cover off, startup, Splash, loading, video/menu, pending
  assets, unsupported format/material, pipeline failure, supported SP_02, and
  stale snapshot states.
- Content-store tests cover cache-key invalidation, bounded queues, failed
  decode retry policy, submission-gated upload reuse, eviction, resize, and
  cancellation.
- Shader tooling tests fail when SPIR-V does not match the HLSL source,
  entrypoint, and macro hash.
- Launcher tests prove the native mode is explicit and that temporary settings
  and artifacts follow existing cleanup guarantees.

### Runtime gates

- A normal launch registers no native callback and preserves current rendering
  and gameplay behavior.
- Diagnostic D3D12 mode renders a test pattern with valid resource transitions,
  resize behavior, and no D3D12 validation errors.
- The target SP_02 snapshot renders 100% of its declared required static
  instances after warm-up; zero required instances are silently omitted or
  substituted.
- Any missing required instance, asset, shader, view, pipeline, or camera value
  yields the complete frame to emulation.
- Once resident, the target scene remains native for 300 consecutive guest
  frame tokens without fallback, stale-scene reuse, unbounded queue growth, or
  resource-lifetime errors.
- D3D12 and Vulkan produce identical scene-submission digests. With MSAA,
  post-processing, and nondeterministic effects disabled, at least 99% of
  compared output pixels differ by no more than 2/255 per color channel, with
  no pixel differing by more than 8/255.
- Switching native/emulated display for a captured scene leaves the guest frame
  token, tracked guest-state digest, and gameplay-swap cadence unchanged.
- 720p, scaled output, window resize, missing local cache, corrupt cache entry,
  shader failure, allocation failure, and shutdown all produce explicit,
  non-black outcomes.
- Emulated-pass suppression remains disabled and no wide-output behavior is
  introduced.

### Follow-up performance gates

- The benchmark artifact records the adapter name, vendor/device IDs, backend,
  driver, renderer mode, resolution, settings, and content revision. Automatic
  selection must resolve to the intended discrete GPU; the explicit
  `d3d12_adapter` and `vulkan_device` paths are tested as overrides.
- Each comparison uses the same deterministic SP_02 route, three runs of at
  least 600 post-warm-up guest frame tokens per mode, and identical capture
  instrumentation.
- A suppression candidate is retained only if it has zero additional
  fallbacks, identical guest-state and scene-submission digests, and still
  passes the cross-backend pixel threshold.
- A candidate must reduce median GPU frame time by at least 5% or by more than
  the measured run-to-run noise, without regressing p95 CPU frame time or guest
  frame cadence by more than 5%. Results are reported even when no candidate
  meets this bar.
- Suppression and default native enablement remain experimental until the same
  checks pass on representative indoor, outdoor, terrain, water, vegetation,
  destruction, menu, pause, loading, and video transitions.

## Out of scope for the first delivery

- ReGPU as a graphics-system replacement or alternate command processor.
- Native menus, HUD, video, loading screens, or hybrid UI composition.
- Skinned meshes, characters, vehicles, destruction, particles, decals, and
  dynamic lights.
- Terrain layer blending, water, vegetation, atmosphere, shadows, SSAO,
  reflections, volumetrics, bloom, and final color grading.
- General Xenos shader translation.
- Emulated-pass suppression, ultrawide output, performance optimization, or
  enabling native rendering by default within the first delivery. Suppression
  and performance work are tracked by the post-parity follow-up above.

These remain later milestones after the static slice proves capture,
asset-resolution, fallback, lifetime, and cross-backend correctness.
