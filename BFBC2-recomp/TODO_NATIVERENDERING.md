# Native Renderer TODO

Last updated: 2026-11-03. Branch: `native-render-sdk-patches` (not merged to
`main`).

This list tracks what to do next on the native renderer. It is drawn from
[handoff.md](./handoff.md) ("Native renderer track") and
[NativeRenderingPlan.md](./docs/Implementation/NativeRenderingPlan.md). The
evidence and run logs stay in those files; this file holds the order and the
exit criteria. Update both when an item changes.

## Where things stand

- Modes `off | diagnostic | overlay | static` (D3D12 only). Camera and frame
  boundary are coherent (command-swap observer). Placement and camera
  alignment are proven numerically (`clip_agree` N/N).
- The camera decoder handles the per-object layout and both world-to-clip
  layouts (`a632d64`). The third survey (SP_04 SnowStones walls,
  `out/runs/survey-20261103-101421-2316e254`) drew the native layer in all
  four captures. Wall placement matches the guest by eye.
- Two layered BuildingBlocks families are decoded and rendered: Walkway
  (PS 492/739) and Stones (PS 68/1004). Neither has been checked against a
  guest frame for texture placement, hue, or the Stones `1 - tex1` inversion.
- Strict `static` has never produced a native SP_02 frame. Undecoded layered
  props yield `substitute-material`.
- The native layer has no depth occlusion. It draws no terrain, characters,
  or dynamic objects.

## Next (in order)

### 1. Decode `BuildingBlocks_Main_SnowStones` (PS 63 / 751)

The survey shows the wrong stone texture on these walls. The guest stones
are large and high-contrast; the native ones are about a third of that size,
finer, and flatter. The shader's literals include the Walkway projection
scales (`-0.3, -0.15, 0.15`), so it is probably world-space triplanar, but
we currently draw it as single-layer `Dt_Stonewall_006` on the tiling UV.

- [ ] Disassemble PS 63 and 751 (`shader_database_survey.py --disasm`,
      `xenos_disasm`) and write the formula into the plan's "Layered
      material decode".
- [ ] Add the hashes to `FindLayeredPixelShaderModel`, the slots to
      `StaticMaterialModelSamplesSlot`, a model id and formula to
      `kStaticMeshShader`, and any vertex-layout check to
      `ResolveLayeredModel`.
- [ ] Bump `kCacheVersion` if the mesh decoder changes.
- [ ] **Done when:** replaying or re-shooting captures 2-4 of the third
      survey shows native stone scale and pattern matching the guest. Compare
      hue and pattern, not brightness, because the guest applies lighting and
      `colorScale`.

### 2. Verify the Walkway and Stones decode against a guest view

- [ ] Ask the user for a survey session at a decoded SP_04 cluster
      (`Start-SurveySession.ps1 -Level SP_04 -Target "-165,507,480"`; dense
      groups near (-153, 504, 473), (-150, 500, 455), (-181, 510, 478), and
      (-210, 520, 505)). Use `<csv>.materials` from
      `bfbc2_static_scene_test` to choose placements whose subsets are
      decoded.
- [ ] Check stone course orientation, snow-top width and blend, and the
      Stones `1 - tex1` inversion in the `guest`/`native` pairs.
- [ ] **Done when:** each decoded family has at least one guest/native pair
      recorded in the plan with a pass/fail per property.

### 3. Depth occlusion against the guest frame

Native walls currently draw through the ledge the player stands on and hide
nearer guest objects. That makes overlays hard to read, and it blocks any
pixel-level comparison.

- [ ] Design an SDK observer change that exposes the main-pass depth buffer,
      or the resolve of it, to the native renderer. Follow the SDK patch
      workflow in the handoff.
- [ ] Depth-test native draws against the guest depth in `overlay` (and
      optionally in `static`) with a tolerance for the near-plane and
      projection differences (native uses infinite-far, near 0.1).
- [ ] **Done when:** in survey captures, occluded wall parts and the ground
      under the player disappear in the native layer.

### 4. Decide how materials scale (user decision)

Hand-decoding works but grows with every prop: about 20 lit pixel shaders
for 13 SP_02 meshes, and some take five textures plus a cube map. The
alternative is to translate the guest pixel-shader microcode with the SDK's
shader translator. The plan currently lists that as out of scope ("general
Xenos shader translation").

- [ ] Ask the user to choose: keep hand-decoding, or switch to translating
      guest microcode. Hash-based recognition works with either.
- [ ] Record the decision in the plan's "Confirmed decisions".

### 5. Clear the remaining material and texture blockers

Only after every main-pass prop is decoded can a strict frame be native.

- [ ] SP_02 opening-view props: razor-wire base (PS 361/1558), Boulder
      (30/740), sandbags (347, 1192, 1264, 1597).
- [ ] Unsupported texture formats: `SP02_CliffFace_01_C` and
      `SP04_CliffFace`, which currently draw the checker on rocks and cliffs.
      Find their formats and add decoding.
- [ ] `buildingblocks_concrete` shader set (8 SP_04 placements):
      `diffuse-texture-ambiguous`.
- [ ] Barrels and other checker fallbacks seen in survey capture 3.
- [ ] **Done when:** strict `static` logs `native>0` on SP_02 without
      `-AllowSubstituteMaterials`.

## Later

### 6. Observed level identity

Today level identity is inferred from coverage. To observe it, add an SDK
file-open observer or a Frostbite level-load hook that records the last
`levels/*/level-00.fbrb` opened. Note that the guest opens other levels'
archives through symbolic links to the game device.

### 7. Frostbite hooks (plan option 6)

Trace the guest code that writes the camera constants back to its view
setup. Also trace static-model-group creation and visibility. These hooks
are the only route to LOD, visibility, and destruction state, and they would
replace the startup DBX scene.

### 8. Vertex-level alignment and shared-signature gaps

Compare native vertex positions with guest vertex fetch data. Hashing guest
vertex data would also resolve the coverage policy's shared-signature cases
(a placed match of a shared signature currently counts as coverage).

### 9. Vulkan parity (plan todo 12)

Move the inline HLSL to `.hlsl` files and add SPIR-V generation with source,
entry, and macro hash checks. Then add a Vulkan renderer path.

### 10. Measurement (plan todo 14)

Measure the coverage-hashing cost in a release build. Debug runs advance
exactly 300 command frames per 20 s with and without the oracle, which looks
like a cap; confirm what imposes it.

## Hardening and cleanup

- [ ] Plan finding 6: `kQueueFull` and `kStopped` in `CommitStaticMeshes`
      and the mesh census permanently set `static_render_failed`. Make them
      retryable.
- [ ] Plan finding 4: before a scene is ready, `diagnostic` draws an opaque
      marker and returns `true`, which hides the emulated output.
- [ ] Survey `latest_camera` keeps the last decoded frame, so a capture with
      no camera reports a stale token (seen as 21010 in the second survey).
      Clear the camera per frame, or flag it as stale in the survey log.
- [ ] Classify the 76-draw census frames without a main pass (tokens 8508
      and 10214 in the third survey). These are probably a menu; confirm
      that they yield.
- [ ] Shutdown: one automated survey run closed its window without an abort
      report (`run-20261102-184028-a2cdf43c.log`). Repeat this in `static`
      mode and record the result in plan finding 7.
- [ ] Move vertex and index buffers from the upload heap to default-heap
      resources.
- [ ] Resolve the per-frame instance-to-mesh and subset-to-material string
      lookups to indices at startup.
- [ ] Throttle the per-frame device-mismatch log.
- [ ] Derive `kCacheVersion` from the decoder, or add a test, so a decoder
      change cannot serve stale cache entries.
- [ ] Avoid reading the level payload twice (`LoadStaticScene` and the
      content store).
- [ ] Check winding (back-face culling is disabled) and color space (`_UNORM`
      vs sRGB) against the emulated output.
- [ ] Tests: renderer tests cover only mode parsing, and only smoke runs
      cover the observer-to-snapshot path. Add a test that replays a
      constant dump into a snapshot.
- [ ] Docs: update the plan's "Last updated" date and its todo table (todo 6
      now covers the world-to-clip layouts).
- [ ] Decide when to merge `native-render-sdk-patches` into `main`.

## Not native-renderer work (kept elsewhere)

The emulated path has its own issues, tracked in the handoff: the very dark
post-checkpoint scene in SP_01, the intermittent black viewport, the missing
weapon body, and XM8 popup noise. Do not attribute them to the native layer;
it is off by default.
