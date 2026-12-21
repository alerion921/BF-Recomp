# Handoff: far ground, lighting, sky, and vehicle controls (21 Dec 2026)

Written by Claude for whoever continues (ChatGPT/Codex). Nothing here is committed; Kristian commits.
Read the "Rules" section before changing anything.

## Rules from Kristian (keep these)
- Do not build or run the game; Kristian builds and tests, then reports back. Never commit.
- "We only want things we are certain of." No speculative debug code; small, bounded logs only when needed.
- Terrain textures up close were fixed by Kristian (commit add35f4, `SyncResolveMarkedRange`). Do not touch that.
- Smoke/dust flicker is fixed (D530 ring copy in NXR renderer.cpp). Leave it.
- Never share or print console.key. Qoder data in C:\Users\krist\.qoder is read-only, never `.auth`.

## Paths
- Game project: `BFBC2-recomp/` (sources `src/`, hooks `config/dlc/83201ac8.toml` = TU6 game_03.xex, `83200e28.toml` = MPU3).
- Renderer (NativeXRenderer, Vulkan via DiligentCore): `BFBC2-recomp/third_party/native_x_renderer/src/`.
- SDK: `SDK/rexglue-sdk/` is reset to the pinned commit by the launcher on each SDK change, then
  `BFBC2-recomp/patches/rexglue-sdk.json` patches are applied in order. **Edit the SDK only through patches.**
- Reference project: BF1943 Reborn. Its build is on the Desktop (BF1943-Reborn-0.4.8.12-windows-x64); its source
  was read from its public repository: renderer notes in `bf/third_party/native-x-renderer/docs/decisions.md`, game
  side in `bf/src/` (D-numbers below are from those notes unless marked "our").
- Log of the last run: `Games/bfbc2/logs/game.log`. Config: `Games/bfbc2/app/bfbc2_recomp.toml`.

## SDK patch rule (cost one failed build)
The launcher first runs ONE `git apply --check` with all patches at once. In check mode git tests each patch file
against the untouched pinned tree, not stacked. So every patch must apply both to the pristine pinned SDK AND after
the earlier patches. Make patches with `git diff` (git format, `diff --git` headers), with context lines that no
earlier patch changes. Verify: `git archive <pinned commit>` into a scratch repo, run the combined check, then apply
each patch in order.

## Status of the work in this session

### 1. Quad predication in the shader translator (done, in Kristian's build of 13:56, did NOT fix the popping)
- New SDK patch `patches/rexglue-v015-quad-predication.patch` (last in rexglue-sdk.json): port of BF1943's D264.
  A predicated exec/instruction with a computed-LOD texture fetch runs for the whole 2x2 quad and keeps each pixel's
  writes only where its predicate holds (MaskedStore); predicated jumps over code predicated the other way are taken
  only when the whole quad takes them. Also masks the set-LOD/gradient stores (BF1943 did not).
- NXR `shaders.cpp` turns it on for every pixel shader: `native_x_renderer.quad_predication` (default true).
- Result: ground "looked better from the heli", distance popping still there. Correct either way; keep unless a
  test shows harm.

### 2. Vehicle controls (rewritten, NOT yet tested)
File `BFBC2-recomp/src/bfbc2_vehicle_input.cpp`. Facts confirmed from game_03.xex code:
- Mapper update `sub_82CCC088`; its vtable at 0x82A0FD70: +0x0C update, +0x10 lookup `sub_82CC88C8` ->
  `sub_82C7E818(mapper+0xC+4, concept)`: returns `&array[concept]`, 16 bytes per concept = a vector of u32
  InputNodeTypes {begin, end, capacity, ?}, or 0 past the end. `sub_82C7E848` walks it skipping 46 (Undefined).
- Earlier code read the record's words as the node -> every concept looked like node 0 -> seat always "driver",
  helicopter turned by A/D (WASD), seat keys pressed Change seat forever (back and forth). Now fixed to read the list.
- Helicopter pilot = roll read from LeftThumbX (Xbox layout: roll left stick X, yaw/pitch right stick, RT/LT up/down).
  Then: mouse X -> roll, mouse Y -> pitch (spring stick, BF1943 style), A/D -> yaw, W/S -> throttle/brake.
- Log line per new seat layout: `[NativeInput] seat layout: <role>; concept:input 0:13 1:16 ...` (max 24/run).
  Use it to verify roles: driver, passenger, gunner, pilot, on foot.
- Seat keys 1/2/3 press Change seat until the role matches (max 6 presses). PC BC2 uses 1-5 per seat; may need a
  per-seat-index approach later.

### 3. Far ground popping, lighting "messed up", sky maybe missing, darker in vehicles (OPEN)
Ruled out, with evidence from game.log (13:56 run):
- No renderer errors; every draw drawn (about 1570/frame, 0 failed, 0 placeholders, 0 waiting for pipelines).
- Our ambient occlusion is off (`ao = 'off'`).
- No GPU occlusion queries are used by BC2 (0 begun every summary).
- The FOV hook (0x82DE5C74) only feeds the main view (and 0x82DE5CCC the scope's second view); no cube map cameras.
- CPU mask read-back (grass/debris placement) is synchronous: the game thread waits, so no stale masks.
- `FoldLayerJumps` (NXR shaders.cpp) is sound: it only removes `(!p0) jmp` over code that is all predicated on p0
  and cannot change p0 for the pixels that jumped.

Leads, best first:
A. **Depth partitions with a gap (BF1943 D263).** Frostbite 1943 draws the world in 3 depth partitions (own
   projection and viewport depth range each: 0.1-7.478 m, 7.480-21.34 m, 21.34-6000 m); a gap between them showed the
   sky through the ground. If BC2 does the same, a gap at the far boundary = ground "teleporting" at distance, and if
   the sky is also missing, whatever is behind shows. **Added a bounded log** in NXR `draw.cpp` (DrawInternal, after
   the viewport is set): `[nxr-partition] depth range A to B first used by vs ... ps ...` (max 16 lines a run).
   If several ranges appear whose ends do not meet exactly, implement D263: for opaque depth-writing ground draws,
   widen the viewport depth range past the inner bound by ~0.5% of the bound and scale NDC z so the stored depth is
   unchanged (BF1943's code is not in their current tree, only the note). Not for blended draws.
B. **FOV slider at +30 (`[bfbc2] bfbc2_fov = 30.0`).** Ours adds flat degrees in `src/bfbc2_fov.cpp`
   (Bfbc2CameraFov). PS Restored's FOV option patches 0x82DE5C74 AND 0x82C50028 (a matrix-building function near the
   weapon view code); we do only the first. BF1943 (`bf/src/fov.cpp`) maps in tangent space
   (out = 2 atan(k tan(in/2)), k = tan(chosen/2)/tan(default/2)) so zoom and narrow vehicle views keep their ratio.
   Test with 0 first. If that changes the sky/lighting, find what 0x82C50028 does.
C. **Shallow-angle texture filtering.** "Better from the heli" = steeper view angle. Config has
   `[gpu] anisotropic_override = -1` (game's own, likely low) and `texture_lod_bias = -0.35`,
   `upscaler_lod_bias = -0.51` (sharper mips shimmer at distance). Test with 16x and 0 bias.
D. **Renderer vs game.** Switch the launcher's renderer to "Direct3D 12 (fallback)". If the sky and lighting are right
   there, it is NXR; if not, it is a game-side hook (FOV, smoothing, PS Restored).
E. Per-draw shader specialization (NXR D146): `native_x_renderer.specialize = false` as a test.

## Tests for Kristian (one at a time, screenshot of the same view each time)
Edit `Games/bfbc2/app/bfbc2_recomp.toml`:
1. `[bfbc2]` `bfbc2_fov = 0.0`
2. `[gpu]` `anisotropic_override = 5` and `[native_x_renderer]` `texture_lod_bias = 0.0`, `upscaler_lod_bias = 0.0`
3. Launcher renderer: Direct3D 12 (fallback)
4. `[native_x_renderer]` `specialize = false`
5. `[native_x_renderer]` `quad_predication = false`
And send the `[nxr-partition]` and `[NativeInput] seat layout` lines from `Games/bfbc2/logs/game.log`.

## Other open items (older)
- Missing player textures (need a screenshot).
- Custom PC main menu, F1 settings screen, skip intro movies (paused).
- Explosions not drawing (in progress earlier), self-hosted FESL server (pending).

---
## Update 21 Dec 2026, evening (Claude)
Kristian's report: vehicle controls OK, colours OK, lighting OK. Still: some smoke flickers (not on every map), some
moving dirt/fog/dust flickers, some ground flickers. New asks: HUD/fonts at the right size (text, bomb markers,
flags, name tags of spotted players, arrows above heads, HUD scaling) and more FPS.

### Found in the 16:06 log
- **BC2 draws the world in three depth partitions**, reversed depth (from the new `[nxr-partition]` log):
  near 1.0 to 0.0133152, middle 0.0133197 to 0.0046358, far 0.0046363 to 0.0. The ranges overlap slightly in depth;
  whether the projections leave a gap in distance (BF1943's D263) is not known yet. The far world gets only 0.0046 of
  the range. Two main 1280x720 depth targets exist at EDRAM base 720: guest format 1 (D24FS8, host D32F) and format 0
  (D24S8, host D24 unorm). Which one the partitions use is not logged yet: worth checking for far z-fighting.
- Ruled out for the ground: per-draw jitter (only with temporal AA/upscalers; SMAA is on); position invariance and
  NoContraction are already in the SDK translator.
- **FPS:** frame interval 6.18 ms average (about 162 FPS), 1 % low 137 FPS; GPU 3.95 ms; renderer CPU 4.09 ms on its
  thread; the command processor waits 3.69 ms a frame at about 4.9 signals. So the game and renderer threads wait on
  each other; the GPU is not the limit.

### Changed (NXR, unbuilt, unverified)
1. `renderer.cpp`: `NeedsImmediateReadBack` split. `CpuReadsResolve` (1x1 luminance, the 64x64 undergrowth masks)
   is what the game's thread now waits for in `CaptureResolve` (`g_queue.WaitIdle()`). The 256x32 particle-light
   buffer is still read back on the render thread, but the game no longer waits for it: only the GPU reads it, as
   vertices (BF1943 D140/D530). This removes one full queue and GPU drain per frame. If smoke regresses, return
   `NeedsImmediateReadBack(c)` from `CaptureResolve` again.
2. **D140 for any float resolve read as vertices** (moving dust/fog/smoke on other maps): `targets.h/.cpp`
   `ResolvedTexture::vertex_data` and `ResolvedTextures::VertexSource(start, length)`; `draw.cpp` marks a
   k_32_32_32_32_FLOAT 2D resolve, valid and resolved this or last frame, whose memory a draw's vertex fetch
   overlaps, and logs it once: `a draw (vs ...) reads the WxH float resolve at 0x... as vertices`; `renderer.cpp`
   ExecuteResolve reads such resolves back (`ReadBackResolved`, then `MirrorReadBack`). The D530 ring copy stays
   only for 256x32 (two systems with same-size buffers must never be merged).
3. `draw.cpp`: the bounded `[nxr-partition]` log (16 lines a run).

### Next for FPS (not done)
- `ReadBackResolved` does `CopyTexture` + `WaitForIdle` + map on the render thread: a full GPU drain each time
  (particle light every frame, luminance every frame, masks when cells change). BF1943 writes GPU-only data into the
  mirror with a compute pass instead (`Blitter::WriteToMirror`, D140): no stall. Porting that for the particle light
  and the D140 resolves would remove the remaining per-frame drain.
- Find what the other ~4 command-processor waits per frame are (D142 signals) and whether any can be spared.
- Renderer CPU 4.09 ms for about 1450 draws (2.8 us/draw): per-draw work; D146 specialization is on for every draw.

### HUD and fonts (not started)
Need a screenshot to know what is wrong. Likely relevant: with `bfbc2_fov` above 0, the game may project world
markers (name tags, arrows, bomb and flag icons) with its own field of view while the view is widened, so they
land in the wrong place; BF1943 handles this in `bf/src/fov.cpp` (HudMode::kPoint, "places the HUD draw where the
widened 3D view shows that point"). Text size at 2x render scale: check how 2D HUD draws are scaled (NXR D43
aspect box / scale).

### Later the same evening (Claude, with the full BF1943 Reborn source at Desktop\Battlefield-1943-Reborn-main)
All in NXR, unbuilt (no DiligentCore headers in Claude's environment, so not even syntax-checked):
4. **D263 ported (ground seams at the depth partition bounds).** BC2's partition bounds are depth 0.0133 and 0.00464,
   i.e. 7.5 m and 21.6 m with depth = 0.1/distance, the same as BF1943. `draw.cpp`: `PartitionOverlap` and
   `TerrainDraw` (vertex shader's only texture is a 2D k_16/k_16_FLOAT/k_32_FLOAT one: the heightmap, as BC2's
   A3DE0120414D58A8 reads tf22); applied to depth-writing, non-blended terrain draws, both to the viewport depth range
   and to the NDC z scale/offset in `FillSystemConstants`. Setting `native_x_renderer.partition_overlap` (0.005; 0 off).
   Log: `D263: terrain draws (vs ...) overlap their depth partitions` once per shader.
5. **GPU mirror write (FPS).** `blit.h/.cpp`: `Blitter::WriteToMirror` and its compute shader copied verbatim from
   BF1943's blit.cpp. `renderer.cpp` ExecuteResolve: resolves only the GPU reads (the 256x32 particle light, and
   D140 vertex-data resolves) are written into the mirror by that compute pass, queued with `Record` in order with the
   draws, instead of `ReadBackResolved` (CopyTexture + WaitForIdle + map). The D530 ring copy runs on the GPU too
   (CopyTexture into the other buffers' textures + WriteToMirror at their addresses). Setting
   `native_x_renderer.mirror_write_gpu` (true; false = the old read back). Log once: `D140: the 256x32 resolve at ...
   written into the mirror on the GPU, no wait`. `ResolvedTextures::memory()` added.
Remaining per-frame stall: the 1x1 luminance read back (the game's CPU reads it; the game thread waits, the GPU
drains). BF1943's hotfix 0.4.8.11 has `Blitter::ReadBackStart/ReadBackDone/ReadBackTake` (async CPU read back) for
its masks; using it for BC2's luminance and masks would mean the CPU reads a value a frame late. Not done.
