# Handoff: far ground, lighting, sky, and vehicle controls (21 Dec 2026)

Written by Claude for whoever continues (ChatGPT/Codex). Nothing here is committed; Kristian commits.
Read the "Rules" section before changing anything.

## Rules from Kristian (keep these)
- Do not build or run the game; Kristian builds and tests, then reports back. Never commit.
- "We only want things we are certain of." No speculative debug code; small, bounded logs only when needed.
- Terrain textures up close were fixed by Kristian (commit add35f4, `SyncResolveMarkedRange`). Do not touch that.
- Smoke/dust/sand/snow flicker: the cause is the particle light table's memory order, see "22 Dec, 21:15" at the end. (The D530
  ring copy is no longer used for BC2.)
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

### HUD and fonts, first step (Claude, 21 Dec evening): sharp text (BF1943 Reborn's D200, fonts part)
- BC2's fonts are the same system as 1943's: `Output/xenon/Fonts/<lang>/<name>_texture.res` in
  `dist/xenon/build_overlay-00.fbrb`, format 10 (8 bit), tiled, behind a 0x40 RES wrapper + 0x5C header (verified by
  untiling us/font2: clean glyphs). 9 atlases for us.
- NXR: `native_x_renderer::SetTextureUpscaler(fn)` (include/native_x_renderer/native_x_renderer.h); `guest_textures.cpp`
  calls it once per data for a tiled k_8 2D single-mip texture and registers the copy with
  `TextureReplacements::AddGrey` (RGBA8 with the coverage in all four components, mips on the CPU); k_8 textures may
  now take replacements (their host swizzle is RRRR).
- Game: `src/bfbc2_sharp_text.cpp/.h` (exe; Catmull-Rom 2-4x by screen height, edge re-sharpened, as Reborn's);
  `main.cpp` calls `bfbc2::sharp_text::Install(game_root)` after pc_text. Setting `bfbc2_sharp_text` (true).
  Log: `BC2 sharp text: N of the game's font textures known`, then one line per font drawn from a copy.
- Next (not done): the icon atlases (Reborn's UpscaleRgba/UpscaleImage need their HD-pack patcher path, which this
  NXR lacks); world markers (name tags, arrows, objective icons) with `bfbc2_fov` above 0 may be placed with the
  game's unwidened projection (Reborn fov.cpp / D166 kPoint); a HUD scale option (Reborn D167). Need screenshots.

### FPS and HUD (Claude, 21 Dec ~18:00)
- FPS at about 100 on the 16:43 map: 2100-2200 draws a frame, GPU only 2.3-2.7 ms, renderer thread 5.5-6.3 ms CPU a
  frame (about 2.9 us a draw), the command processor waiting 6.5-7.9 ms a frame for it (D142 signals). The renderer
  thread is the limit. **`native_x_renderer.record_thread` now defaults to true** (settings.h; BF1943 Reborn ships it
  on): the DiligentCore calls go to their own thread (D154, about 40 % of the renderer thread's work in its notes).
  False = as before.
- HUD: our NXR has none of Reborn's D166/D167 machinery (ClassifyHudDraw, SetHudScale, NoteHudMarker; about 1000 lines
  in their draw.cpp 3384-3470 and 8800-9050). Reborn's HUD scale leaves world markers at the game's size on purpose;
  Kristian wants name tags and markers smaller too, so a marker scale about each marker's own point is needed.
  Added a bounded survey (`native_x_renderer.hud_log`, default true, 96 lines a run): `[nxr-hud] vs .. ps .. prim ..
  vertices .. copies .. | stride N: (x,y)... | cN=(...)` for each kind of 2D draw after BC2's composite
  (ps 1944D8806C47E5B2). It shows whether BC2's HUD is Reborn-style inline quads placed by constants.
- BC2's UI config classes in game_03: UIHudConfig {TaggedVehicleCrosshair, Revive/Medicbox/Ammobox/Grenade
  DistanceThreshold, Outer/InnerNametagRadius, NametagHealthVisibleForAll, Nametags (UINametag {MinSize, Icon}),
  MaxOrderIconDistance}, UIMinimapConfig, UITextureAtlasData. No global scale field found.

### 21 Dec ~18:10 (Claude)
- Record thread confirmed on (log: `record thread (D154): on`, 24 % of a core; renderer thread 47 -> 39 %). FPS only
  about 100 -> 110: the command processor still waits about 5.8 ms a frame at 2 signals for the renderer, and BC2
  draws about 2300 draws a frame (Reborn's 1943 about 840 at about 3.5 us each). Next FPS step: profile the renderer's
  per-draw CPU cost (not done).
- Shadows "stopping": checked: no steady pass skipped (D126 count 0), object smoothing leaves 0 objects alone (the
  shadow pass's second update gets the same blend). Not found; needs a description or a clip.
- Sharp text: `bfbc2_sharp_text_strength` (0..1, default 0.45: edge gain 1.3 at scale 2; Reborn's was 1.7 and looked
  rough on BC2's small HUD text).
- **HUD survey results (BC2's 2D layer):** inline quads in local pixel units placed by vertex constants, as 1943's:
  text vs 1C7F6FDB320CF824 / ps FA31CE97682E5DF1 (glyph quads, stride 16); shapes and panels vs BCFA50F3EA22BAE7
  (stride 8, ps 90AC5F14E9463FB2 or none); a centred icon vs 36821E5A79089F68 (-19..19 x -16..16: the objective
  diamond); unit quads (-1..1) vs 3AD91AC329562B35 and 21DD70E4B611FA93; full screen layers vs 962547C8BB566F8B
  (0..1280 x 0..720). The survey now prints each draw's first 6 used vertex constants from the register file (it
  printed none before: `vertex_constants_` is only kept with temporal AA or object motion).
- Plan for HUD/marker scale: as Reborn's D166/D167, the draw's viewport scaled about an anchor (edge/corner for panels,
  the element's own centre for world markers and their distance text), the anchor from the element's placed extent.

### FPS work, step 1: measure (Claude, 21 Dec ~18:30). HUD on hold by Kristian's call (logs kept).
- `src/bfbc2_profiler.cpp/.h`: BF1943 Reborn's sampling profiler (dev_profiler.cpp) ported: `[bfbc2] bfbc2_profile =
  "60,20"` samples every thread using 5 %+ of a core, about 1000 times a second, from 60 s after start for 20 s, and
  logs `BC2 profile: <thread> (N% busy): <top functions>` and the callers of its waits. Off when empty.
- CMakeLists.txt: `add_link_options("LINKER:/MAP")` (every module writes a linker map beside it in the build folder;
  no PDBs are made) so module+offset samples can be named; `winmm` linked for the 1 ms timer.
- Why: at about 110 FPS neither the renderer thread (39 %) nor the record thread (24 %) is saturated, the GPU is 2.5 ms;
  the time is likely the game's render thread (2300 draws through the capture hooks) and the waits between threads.

### FPS, step 2: the profile's answer (Claude, 21 Dec ~18:45)
Profile (bfbc2_profile "180,30", 135 FPS, map files resolved with a small script, `$HOME/mapres.py` in Claude's shell):
- **Main XThread 91 % busy**; about 45 % of it in TU6 `sub_83004DD0` (a scan for the lowest entry of a table, unoptimised
  code) called from `sub_82D1E8B8`'s loop: `do { sub_83001c70(sched, 1); } while (!sub_830026c8(this+0xd10))`, a poll
  until a handle completes. The game's main thread is waiting, by polling, not working.
- Everyone else waits too: JobManager threads 70-75 % in waits, GPU Commands 90 % waiting, record thread 74 %.
- **NativeXRenderer thread: 27 % of its time in `CommandQueueVkImpl::WaitForIdle`** (resolved from
  native_x_renderer.map): a whole GPU drain, every frame. Its callers: `ReadBackResolved` (the 1x1 luminance every frame,
  the undergrowth masks when they change), `ExecuteReadBack` (8_8_8_8 locks), a debug dump. While it drains, the game's
  signals wait (D142) and the main thread polls.
- Also found: DiligentCore warned 3 times a frame ("bound as render target and will be unset", 21916 lines) from the
  GPU mirror write's commit; fixed by unbinding first.
Changed (NXR renderer.cpp/settings.h, unbuilt):
- `native_x_renderer.async_luminance` (true): `QueueAsyncLuminance` copies the luminance into a staging texture of its own
  and signals a fence (both queued, no wait); `DeliverAsyncLuminance`, at the next luminance resolve, maps each copy whose
  fence passed and writes it into guest memory as ReadBackResolved does (on the record thread, in order). The game's
  thread no longer waits at that resolve (`GameWaitsForResolve`: the masks only). The CPU reads its exposure a frame
  late. false = as before.
- Next if FPS is still short: the masks' read back the same way (Reborn hotfix 0.4.8.11 ReadBackStart/Done/Take, with
  the command processor's next signal gated on it), and `sub_83004DD0`'s poll (Reborn's job-wait changes, PERFORMANCE.md).

### 18:45 test of async_luminance (Kristian)
- FPS 200-300 (was 110-135). Profile run 243: the main thread's poll (sub_83004DD0) down from ~45 % to ~20 %; no
  WaitForIdle in the renderer's top entries.
- NEW with this build: big translucent spikes in the sky (look like smoke particles with bad vertex data), on Arica
  and in the kit-selection background. Only behaviour change in the build: async_luminance. Test 1:
  `async_luminance = false`. If the spikes go: the game running ahead of the GPU (no longer blocked at the luminance
  each frame) exposes a race; the fix to try is Reborn's D620: gate the command processor's next signal on the queued
  copy (WaitReadBacks) instead of delivering a frame late.
- Guard added (unbuilt): a queued luminance copy older than 2 frames is dropped, not written (memory may be reused
  after a map change; the log showed 0x15af1000 reallocated right after a luminance resolve).
- Kit selection: red/green checker blocks over the lower right (the soldier preview's area). Unknown age; asked.
- Dark gun: only in shade (lit fine in sun). The user's toml has `shadow_lift = 0.0` (console gamma table as is;
  default 1.0 compensates its dark shadows). Live setting: try 0.5-1.0.

### 18:55: the luminance read back done as BF1943 Reborn's hotfix 0.4.8.11 (D620), replacing the "frame late" version
Kristian: "do it like bf1943 does, adapted". The frame-late version (no gate) let the game run past the GPU; spikes
followed. Now (NXR renderer.cpp, commands.h/.cpp, settings.h; backups in Claude's shell `$HOME/bak/d620/`):
- `QueueLuminanceReadBack`: copy into a staging texture of its own + fence, queued with the draws, context flushed,
  record batch handed over. Pending list on the renderer's thread; (command, fence value) list shared with the gate.
- `CompleteLuminanceReadBacks`: after each command and as the queue's idle work (new `CommandQueue::SetIdleWork`, 0.25
  ms naps while some are pending, as Reborn): fence passed -> a record-thread operation writes the texel into guest
  memory (`WriteLuminance`, as ReadBackResolved, only where it differs) and tells the gate; then the renderer's thread
  re-Touches the resolve if not resolved again since.
- `WaitLuminanceReadBacks(tag)` in both signal gates after WaitGate/WaitIdle (max 2 s, logged once): the game's next
  signal waits until the value is in memory, so it reads the same value at the same point as with the old wait.
- The game's thread no longer waits at the resolve itself (GameWaitsForResolve), only with the renderer's own thread.
- The earlier 2-frame drop guard is gone (not needed: the gate keeps order).
Not ported: Reborn's D630 (GPU kept 1 frame behind while read backs come; for weak hardware).

### 19:05: Reborn's D630 ported (device.h/.cpp, settings.h, renderer.cpp; backups in $HOME/bak/d620/)
- `native_x_renderer.read_back_frames_in_flight` (1): for 120 frames after a queued luminance read back, both of
  Present's waits (WaitForFramesInFlight on the record thread, WaitForExpectedFrames on the renderer's) keep the GPU at
  most 1 frame behind instead of 2 (`Device::FramesInFlight`). The copy then has less GPU work ahead of it and the
  game's wait at its next signal is shorter. Reborn measured it on an RTX 4070 Ti: FPS 79.4 -> 80.6, slowest 1 %
  28.4 -> 21.9 ms. 0 = off.
- Checked and NOT ported (Reborn PERFORMANCE.md): job-wait yield/wake (#1, #7) and job-thread 5 ms waits (#3) only
  save CPU on PCs with spare cores (Reborn: same FPS on 16 threads); the timer-thread spin (#2) is already gone in
  SDK 0.15 (condition variable). No Reborn decision about shadows that stop (theirs are look changes: turned and
  cloud shadows).

### 20:10: particles stepped with the ticks (BF1943 Reborn's bf_effects_tick), new
Kristian at 300 FPS: explosions/flames "super speedy", flicker on burning wrecks and smoke (Valparaiso), some effects
slow. Log: 270-300 client frames, 30.0 simulation ticks a second.
- TU6 call chain found (game_03 disassembly, Claude's `$HOME/unxex/up.py` caller walk): client frame sub_82C093E8 ->
  sub_82CE92D8 -> `bl sub_82F73948` at 0x82CE93D8 (manager = client+0x5C, r5 = (client+0x9C)->+4, r6 camera, f1 frame
  time; returns a job stored at *r29, waited at 82C09974 only when non-zero). No-manager path: sub_831FCBE8(r5, 1) at
  82CE93E4; the manager makes the same call (82F73A74, r28 = r5). Same shape as Reborn's sub_82739138 / sub_825CFEE8.
- New `src/bfbc2_effects_tick.cpp` (GameDlc, TU6 only, CMakeLists next to psrestored hooks), midasm hook
  `Bfbc2EffectsTick` at 0x82CE93D8 (ctx, jump_address_on_true 0x82CE93DC) in config/dlc/83201ac8.toml, cvar
  `bfbc2_effects_tick` (main.cpp, on). On frames without a tick (Bfbc2ClientStep's TickFrame, which runs earlier in the
  same frame; only while `active`, i.e. a match with fill-in frames): call sub_831FCBE8(r5,1), return job 0. On tick
  frames: the manager steps with the time accumulated since its last step. Max hold 0.25 s. Backups: $HOME/bak/fxtick/.
- Still open: kit-selection screen's right ~40 % garbage (menu only); Arica's far high mountains see-through/untextured.

### 20:30: kit-screen noise and Arica's see-through mountains: investigated, no fix yet (log 245, 19:44-19:59)
Kit screen (Onslaught, screenshot 19:45:51): the noise is 4x4-guest-pixel blocks (DXT-like) with the terrain's
shading still visible through it: the terrain's colour texture, not the scene target. Ruled out with the log:
- skipped draws (D101/D28): 0 skipped in the windows around 19:45:51;
- D171 lock read backs: none in the run; memexport: no warning;
- the "reads guest memory a resolve had written" lines (0xf328000, 0xf340000): the next map's own textures at memory
  the last map's 64x64 resolves used (invalidated at 19:50:37, the match's end): expected;
- Kristian's SyncResolveMarkedRange covers the GPU mirror writes too (every resolve's Touch -> ResolveWritten marks
  the pages).
Mountains: D263 leaves zero-width depth ranges alone and only touches opaque depth-writing terrain draws.
Next: when each first appeared (before ce5959b?), whether the noise is the same each time / stays.

## 22 December: from Xbox to PC menus (Claude; syntax-checked, not built or run)

- **PC menus** (exe, drawn with the overlay; cvar `bfbc2_start_menu`, on): `bfbc2_start_menu.h/.cpp`.
  - `StartMenu`: over the game's main menu, and from the first picture on when `skip_splash` skips the intro. Background:
    the game's own menu videos (`Output/xenon/movies/introtransitions/*.res`, Bink 'i'; decoder `bfbc2_bink.*`, cut
    from FFmpeg, LGPL header kept) on a thread. Progress: `native_x_renderer::LoadingProgress()`, then the UI's updates.
    A choice made while loading is kept and carried out when the game's main menu is ready.
  - `PauseMenu`: the in-game menu (Escape / the bound menu key), a panel over the left half with the game's six entries,
    the objective and counts; the engine's map stays at the right.
  - `bfbc2_options_screen.*`: F1, Options in both menus and the game's options pages. Shift+F1: the old window.
  - `bfbc2_game_font.*` (Eurostile from font2/font3) and `bfbc2_game_text.*` (English texts by key from
    `language_english_normal.bin`; hash: h = c + 33 * h from 0xFFFFFFFF; the DLC's archive goes over the disc's).
- **Game side** (`bfbc2_game_ui.cpp`, GameDlc TU6 only): hook of the UI flush sub_82E98258; reads and steers the Flash
  menus (native keys, mouse, wheel) and fills `UiBridge` (`bfbc2_ui_bridge.h`, exported by the exe as `Bfbc2UiBridge`).
  The in-game page ('start' of mcMenu) is hidden with the game's own `_root.setMenuFade(0)` / `menuFader.setFade`;
  it works on behind the panel. Opened by a controller it stays visible. cvar `bfbc2_menu_mouse` (on).
- **Black screen at the start**: 14 of 17 s was the renderer's analysis of the stored shaders, each written to
  `out/ucode_dump` by a leftover debug dump (since 86c7600). Dump removed (NXR shaders.cpp), the pipeline cache is read
  on its own thread and `renderer::LoadingFrame` presents the overlay meanwhile (draw.cpp, renderer.cpp).
- The game's own pages still used, with mouse and keys: squads, scoreboard, collectables, deploy/kit, stats, unlocks,
  server/friend pages, and all its questions (dialogs).

### Every page in the PC design (keyboard and mouse only; syntax-checked, layout previewed outside the game)
- `bfbc2_game_pages.*` (GameDlc): reads each page of the game's from its scripts' data (extern arrays, lists' `_data`,
  `gridData`) into a text sheet; the format is described in the header. `bfbc2_apt.h`: the access to the Flash scripts.
- `bfbc2_page_view.*` (exe): draws the sheets (lists, tables, grids, panels, tabs, prompts, dialogs) and publishes
  what can be clicked (`UiBridge::hits`); `bfbc2_game_ui.cpp` (ClickPage, StepClick, StepTab) carries clicks out.
- The game's page works on behind: in the main menu it is covered by the menu video, in a level hidden with
  setMenuFade. Between two pages the video stays (1.5 s), so the old look does not flash. Dialogs are drawn over ours.
- The licence and the account form are ours as well since 22 Dec (forms, see below).
  A page that is not known is shown as the game has it and named in the log once ("[GameUI] the page '...'").
- The cvars bfbc2_start_menu and bfbc2_menu_mouse are gone: the PC menus are always on.

### In-match pages, one look, pictures, shader step (syntax-checked, layout previewed; not yet run in the game)
- Why the old in-match menus showed: `_page_menu` / `_page_hud` are on `_root`, not on `_root.mcMenu`.
- One look: `look::` in `bfbc2_menu_stage.*` holds sizes, colours, title, rows, tabs and key prompts. Every menu draws
  from it (start menu, Esc menu, pages, options, dialogs). Change the look there only.
- Loading, briefing and end-of-round (`loading_mp.res` / `loading_sp.res`) are pages too: Loading, Briefing, RoundStats,
  RoundUnlocks, RoundTeam in `bfbc2_game_pages.cpp`.
- PS Restored server browser: rows are `extern.psr_r0..5`, open is `psr_active` / `psr_paused`. Do not read psr_a,
  psr_close, psr_open, psr_cancel, psr_cycle, psr_dirty, psr_confirm, psr_discard, psr_pause: reading them acts.
  A must be pressed once: a repeated A joined the first server.
- Pictures: `bfbc2_game_images.*` reads `ondemand_awards-00.fbrb` of the game and the DLC on a worker thread.
- In the game's texts character 0xBD is a new line.
- Shader step: `src/454108A8.pipelines.list` (hashes and states only, no shader code) is embedded. On the first start,
  or with a new driver, NXR finds those shaders in the player's own files (`bfbc2_shader_archives.*`,
  `pipeline_list.cpp`) and compiles them while the start menu shows the progress (`StartMenu::UpdateShaders`,
  `DrawShaders`). The list was made from one player's cache (3356 shaders, 3502 pipelines); shaders not in it still
  compile while playing. To see the step again, rename `userdata/cache/native_x_renderer`.

### Own pages, hosting, files without the launcher (22 Dec; syntax-checked and previewed, NOT yet built or run)
- `bfbc2_form.*`: rows, buttons, choices, text fields and tables on the stage, with keyboard and mouse. Every new page
  uses it. A text field sets PlatformImeData.WantTextInput: the SDK's window gives characters only then.
- `bfbc2_pc_pages.*`: servers, host game, friends, my profile, game files, the quit question. They open from the start
  menu; `RuntimeSettingsDialog::DrawStart` connects them. The old ImGui "Private Game" window is gone.
- Servers: the PS Restored tab shows the plugin's own list from guest memory (D = 0x93015144, `ReadServers` in
  `bfbc2_game_ui.cpp`); its browser has to be open behind (entry id "psr-browse"). A join sets the plugin's first row
  to that server and presses A once. The players' tab is the master server's list plus the LAN beacon (UDP 19432).
- PS Restored's list only has its own servers: no way was found to put a hosted match on it.
- Hosting: `bfbc2_host.*` (plan, start and stop of the server process), `bfbc2_server.cpp` in GameDlc (game side),
  `OnlineMode::HostMatch / JoinServer / StartServices` in `bfbc2_online.cpp`.
  In the background = this exe with `--bfbc2.server=true`, null GPU, no window; folder Games/bfbc2/server
  (plan.txt, status.txt, userdata); it ends by the event Local\\bfbc2-recomp-server-stop.
  sub_82C035E8 r4=1 = dedicated; sub_82D8B3D0 params+44 = 1 (local backend); sub_82C4C3D8 = next map;
  sub_82E35010 / sub_82E35148 = tickets. The simulation stays at 30 steps a second; Server.OutgoingFrequency is offered.
  Time of day is sun/fog/clouds/sky of the PC program, sent in the beacon ("sky=dusk"), not a game setting.
- PS Restored's live data: POST https://psrestored.online/api/rpc/bfbc2/live with {} (what the site's own page asks):
  every server with map, round, time, tickets and players (score, kills, deaths), and the ranks of who is online.
  `LiveFeed` in `bfbc2_net_list.*` asks at most every 10 s, only while the servers or friends page is open; without it
  the site's page is read (same data inside), then the plugin's list alone. Platforms there: psn, rpcn, xbl.
- Ping: the time of a TCP connection to the plugin's service address (31.58.58.141:80), the same for all servers.
- Friends: Games/bfbc2/friends.txt; records and ranks from psrestored.online/bfbc2/players/<platform>/<name>, once a run.
  Rank pictures are the game's own: /awards/images/ranks/r001 to r050.
- Icon: src/bfbc2.ico (from BFBC2.png) through src/bfbc2.rc.in; SDL takes the program's first icon for the window.
- Files: `bfbc2_install.*` (ISO, folders, packages, archives, plugin). Checked by the section digests that CMake reads
  from generated/*/bfbc2_recomp_init.cpp. Without default.xex/game.xex the page comes before the game
  (`ChooseFiles` in main.cpp, `pregame.cpp` in NativeXRenderer) and the program restarts afterwards.
- Name: Games/bfbc2/player.txt (name, and the launcher's name at that time). The profile ID stays.
- Start without the launcher: `SettleInstallation` in main.cpp sets the launcher's folders, name, ID and sign-in.
- Options: settings with * are used after a restart; `bfbc2_renderer` chooses the renderer. Use full setting names
  (ui.fullscreen), each old name logs a line.
- Collectables freeze: a weapon's data was asked for each tile at each poll; now cached (`WeaponLook`).

## Round 6 (22 Dec 2026, 11:44)
- Freeze at the start menu ("Preparing graphics", 74 %): FOUND with the hang report of log 258, see the end of this list. What was seen first: Everything stops within 1.2 s after "[GameUI] the game's menu has the keyboard and mouse". Ruled out: menu drawing (replayed at 1440p), stale objects, module mismatch, socket close locks, abort. Next step: `bfbc2_hang_report.txt` beside the log (Ctrl+F12, or by itself after 6 s without an interface update in the menu: StartHangWatch).
- `look::Hint` + `MenuHint` (bfbc2_menu_stage.cpp): the box at the bottom right with what the entry under the pointer does, else the chosen one, on all PC menus. New entries need a line in kHints.
- Host page: "Round starts with" and the start button had the same id; fixed.
- GitHub zip: asked for, on hold until everything works.
- The freeze was a deadlock in the SDK: InputSystem::GetState holds its mutex while SDL3InputDriver::State::Pump waited for the UI thread (RunOnUIThread); the UI thread waited for the same mutex in ReleaseUIBlock (SyncOverlayBlock, when a question of the game's takes the keys from our menu). Pump now posts and does not wait: patches/rexglue-v015-input-pump-no-wait.patch (in rexglue-sdk.json; the local SDK has it, its stamp is updated). It also saves the game's thread a wait for the UI thread at each controller read.
- Mouse in the sub menus (12:04): ImGui's WantCaptureMouse was set by our page window over the whole screen, so the SDK kept moves, clicks and the wheel from the input system that bfbc2_game_ui.cpp reads. BeginScreen(..., mouse) has NoMouseInputs now for the game's pages and for our menus under a question. bridge.mouse_x/y: the pointer until it moves on a page that just opened.

### Round 7 (Claude, 22 Dec, from his 12:09 and 12:13 messages; unbuilt)
- `bfbc2_apt.h`: `Int` (sub_833EAE70 makes a whole number), `Set` (sub_834163F8, the interpreter's SetMember) and `Hide`
  (a clip's `_alpha`). Game image base for reading game_03 data: 0x82A00000.
- In-game menu in multiplayer: a row is chosen with the page's own functions (`selectItem`, then `menuCommon.buttondown`)
  instead of posted keys: a posted key goes through the listeners of every movie, and an "event eater" of a closed
  question takes it. A question in a level is answered with its own `buttondown`/`buttonright` for the same reason.
- `MenusOpen()`: with a question of the game's up, only the old window and a form keep the input; before, our server
  page or options kept it and the question could not be answered.
- The game's own question box is hidden (`dice.Dialog.dialogClip._alpha` 0): ours always stands for it.
- Deploy page: buttons "Deploy" and "Loadout". Kit page: `loadout` sheet, `PageView::DrawLoadout`, columns as the game's.
- HUD: `bfbc2_game_hud.cpp` (reads extern and hides ammoBar, grenades, squad, mapInfo1*) and `bfbc2_hud_view.cpp` (draws).
  Setting `bfbc2_hud` (true), in the options under Display. The map's picture is the game's. In Rush and Squad Deathmatch
  the head over the map is still the game's own. Squad kits: 0 assault, 1 engineer, 2 recon, 4 medic (weaponicon.swf).
- Main menu: Vietnam is a heading of its own (the game only has it when it is installed); Game files opens its page.
- Extras: `PcPages::DrawCredits` (BFBC2 Remastered by Alerion, BFBC2-Recomp by Tzeentchnet, Battlefield 1943 Reborn by TekRantGaming; the buttons open their GitHub pages).

### Round 11 (Claude, 22 Dec, 15:52 messages; syntax-checked and previewed, unbuilt)
- **Crosshairs on foot, hit marker, damage arrows** are ours: `bfbc2_crosshair.*` draws, `PollSight` (bfbc2_game_hud.cpp, at each
  visit to the scripts, about 80 times a second) reads. The hud_crosshair movie keeps an object per id in `crossHairs`;
  `TakeCrosshairs` sets `frameId` to 'none' (the knife's frame, without a clip) and `useDot` to 0 for those in `kCrosshairs`, marks
  the list with `pcLook` and calls `changeWeapon`. The scripts go on. Spread: extern.chScale * 0.3 from the middle, as the movie's;
  aimed: chZA; `ReadSight` follows the class dice.CrossHair. With `bfbc2_hud` off all of it is given back.
- Hits: the frame of the movie's `hit` clip (uCHit). Kills: a new first row in `deathLocalMessage` with an enemy in it
  (multiplayer only). Damage: extern.dmg and vdmg, [turn, percent, frame] for each.
- **Options > Crosshair** with a live picture: style, shotguns' circle, colour, opacity, length, thickness, edge, dot, spread; red
  dot's colour; hit marker's style, colours, size, time (`bfbc2_crosshair*`, `bfbc2_hitmarker*`).
- **Scopes and vehicles** keep the game's sights; their atlas (menu/hud_crosshair_textures, two versions by hash, same layout) is
  drawn anew at 4 times the size by `bfbc2_sight_atlas.*`. The .inl was measured from the atlas; each part stays at its place.
  `bfbc2_sight_own_color`, `bfbc2_sight_color`: the movie's `properties.color` and `glowColor`.
- **Subtitles, the campaign's opening names, saving and screenshot notes, "paused", a mission's bar, the gadget overlay**:
  `UiBridge::Extra` (`PollExtra`), drawn whatever the HUD's layer is. The tip with the detonator (HUD_CTX_NO_C4 has no text in the
  game): "No charge placed".
- New sources in CMakeLists.txt: bfbc2_crosshair.cpp, bfbc2_sight_atlas.cpp.
- To look at in the game: crosshair gone with an unknown weapon id (it then keeps the game's), both hit markers at once, subtitles
  in cutscenes. Later (16:19): cruise, heal and laserbomb are ours too. The black bars are the game's: plain black boxes.

### Round 10 (Claude, 22 Dec, 15:32 message; syntax-checked and previewed, unbuilt)
- **The rest of the HUD is ours** (bfbc2_game_hud.cpp reads, bfbc2_hud_view.cpp draws, the game's clips are hidden): vehicles
  (extern.vMapId, vehHealth, vehEntries; names in `VehicleName`), Squad Deathmatch (tdmScore), hints (`_root.hintData`: text and
  InputNodeType), things to pick up, weapon notices (`types.ctxtip`), missile lock (`locka`), awards and finds, server and
  mission messages, last man, revived, counters, rush's opening words, co-op's time, victory and defeat, hardcore's head without
  a map, the campaign's objectives, death and map frame.
- **Vietnam** has the same clips, frames and names (compared: hudlayer_shared, goldrush, tdm, flagcapture of Update 3 and of
  dlc/454108A800000003); its own heads are hidden, its vehicles and weapons named, its icon atlas was drawn in round 8.
- **Keys on foot**: the pad's Back and Y have several actions each; now every one has a key (`bfbc2_fkey_*`): Q spot, Tab
  scoreboard, 5 special equipment, 1 primary, 2 sidearm, wheel next. 1 and 2 press EiaSwitchPrimaryWeapon until extern.sw (the
  weapon's place, 0 and 1; `g_weapon_slot`) is the one asked for: the server simulates input bits, so a weapon cannot be set.
  `keybind_back` and `keybind_y` get all of their keys (`ShareKeys`) for prompts, menus and the pad.
- **Menus**: rows of dice.Menu are chosen with `selectItem`, other lists by all steps at once, a tab by its number and one RB.
- A level's page that has just come up is hidden until ours is read (it showed the game's own for a moment).
- Still the game's: reticles, damage arrows, subtitles, credits, the tip about a charge to detonate.

### Round 9 (Claude, 22 Dec, 15:11 to 15:20 messages; syntax-checked and previewed, unbuilt)
- **Jagged distance numbers and other text of the game's**: with `native_x_renderer.sharpness` set (1.0 in the user's config) NIS
  sharpened the finished picture at native size, HUD text included. For BC2 it now sharpens the finished scene's copy, right after
  the antialiasing and before the HUD (`g_scene_sharpening`, NXR renderer.cpp); presenting needs no pass of its own then. Log:
  `scaling of the 3D picture, before the HUD: 2560x1440 into 2560x1440 with NVIDIA Image Scaling: NVSharpen`. With another
  scaling filter, no antialiasing, or a window of another size it is as before.
- **Killer screen**: `extern.killScreenInfo`, `extern.gameTip` -> `UiBridge::Hud::Killer`, drawn by `Killer` (bfbc2_hud_view.cpp).
  The game's is a clip without a name in mcS: `Apt::ChildWith` walks a clip's display list and finds it by what is in it.
- **Who killed whom, the own kills, the points**: ours (`Kills`, `Points`), the game's clips hidden.
- **Rush head, arm and disarm prompt with its bar**: ours. **Key caps** (bfbc2_pc_ui.cpp): the menus' light caps at 3 times the size.
- **`bfbc2_prompt_size`** (Video, Match display): ours, and the game's own hint, interaction pictures, award, pickup and player
  messages through their clips' scale (`Resize`, bfbc2_game_hud.cpp).
- **Loadout page**: a click sets the slot and the weapon at once (`Nav::slots`, ClickPage), no steps of the d-pad.
- **End of round**: its tabs came twice (`Tabs` now leaves a page that gave its own).

### Round 8 (Claude, 22 Dec, 12:34 to 15:05 messages; syntax-checked and previewed, unbuilt)
- **Icons of the map and the world**: the game's atlas `menu/minimap/icons0` (three versions: disc, Update 3, Vietnam's
  `icons_nam0`; known by the XXH3 of their data, `icons::Hash`) is drawn anew by `bfbc2_icon_atlas.cpp` (shapes as distance
  functions, no picture of the game's), each icon at its own place (`bfbc2_icon_atlas.inl`, made from `icons_data.dbx`).
  `bfbc2_icons.cpp` draws it on a worker whenever a colour or the mode changes and hands it to NXR
  (`ReplaceTexture(hash, name, w, h, pixels)`, new; order blue, green, red, alpha: how the host holds an 8_8_8_8 texture).
  Log when it is on the screen: `texture C9E04044605EACED: drawn with the match's icons`.
- Conquest's enemy/own flag and Rush's bomb to attack/defend are the same two pictures in the atlas; which colours they get
  follows `UiBridge::conquest` (gameModeID).
- Colours: `bfbc2_color_*` (RRGGBB), options > Video > Match display; the HUD uses them too.
- **Icon size** (`bfbc2_icon_size`): `SizeIcons` in `bfbc2_game_hud.cpp` changes Width (+92) and Height (+100) of the game's
  UIAnimatedTextureGroup list (HUD object +0x275A4, list +4; count at list+24, pointers at list+28; Icon at +96) from a
  hook on sub_82D98BA0, which draws the marks each frame. Not for the radar waves and health bars.
- Kit page: class signs, the class' words (KIT_*_DESC) while the kit column is chosen.
- **Patch notes** (`bfbc2_news.*`): the 5 latest commits over all branches from api.github.com (3 requests a start with two
  branches; 60 an hour are allowed), beside the main menu.
- **Frame rate** (`bfbc2_fps_view.*`): `show_fps_counter` + `bfbc2_fps_detail` (minimal, simple, advanced); Advanced shows as
  Simple while a menu is open. Options > Video > Frame rate has everything about it.
- **Program keys** (`keybinds::kProgramActions`, `bfbc2_key_*`): F1 options, Shift+F1 old window, F2 frame rate, F9 matches,
  F8 profiler for 20 s (`profiler::Now`), Ctrl+F12 hang report; all in options > Controls. No fixed F key is left.
- Every setting of the launcher (recomplauncher.json) was compared with the options screen: all are there.

## Round 12 (22 Dec, 17:07-17:27 requests; unbuilt, syntax-checked, backups `$HOME/bak/round12`)
- **Seats.** Every gunner and passenger entry has the soldier's input layout (DefaultSoldierInput), so the layout alone does
  not say what a seat is. `ReadSeat` (bfbc2_vehicle_input.cpp, TU6) reads it from the player as sub_82D5EC18 does: players =
  [0x8368C070+44], player [+180]; +2920 what he controls, [+2900]-4 his soldier (other = wheel or mounted gun), +2912/+2916
  vehicle/seat with his own weapon, +2924 seat at a wheel or gun; vehicle +124/+128 its entries, entry +440 who sits there.
  Mounted: the mouse is the right stick for yaw, pitch and roll; RMB = zoom for gunners. Own weapon: as on foot plus seat keys.
- **Helicopter:** A/D also wrote EiaStrafe, which the pad reads from the pitch's stick: they pitched as well. Fixed by node.
- **Looking about where nothing aims** (campaign intro): mouse as right stick, keys stay the pad's.
- **bfbc2_vehicle_fov** (0 = the game's): the +30 of bfbc2_fov also widened tank interiors, so their sight got small.
- **Controls page** after strategywiki's PC list: sidearm 1, primary 2, seats 1-5 (`bfbc2_vkey_seat_1..5`, replace the role
  keys), sections per kind of vehicle, fixed mouse rows. `bfbc2_pc_layout_v3` gives back gadget keys 3/4/6 once.
- **Hints and prompts** take their keys from that page: `KeyOf(text, input, place)` in bfbc2_hud_view.cpp, `Hud::place`.
- **Joining:** "Starting game" stays away while the map's page is up; the squad answer is a choice, Enter enters
  (`LoadingKey`, bfbc2_game_ui.cpp); at 1 s left the chosen answer is sent.
- **Campaign pause menu:** igm_sp's page also has a clip `menu_main` (no entries); the menu is `spmenu`. That is why only
  Options (ours) and Resume did anything. Confirmations say Yes/No.
- **Text fields:** caret, selection, copy/cut/paste (`TypeInto`, `look::LineEdit`). `look::Busy`: box while a page loads.
- HUD: seats that the vehicle does not have are left out, long names fit, Onslaught's old map frame (tick marks) hidden.
- **Profile (log 263):** Main XThread 97-98 % busy in a match, 42 % of it sub_83004DD0, the job search it polls while
  it waits for the frame's jobs; JobManager3 78-88 % busy, flat (draw submission). New `bfbc2_job_scan.cpp`: that search
  native, the game's own function only when there is a job. Next target if needed: cost per draw on JobManager3.

## Giving the game to others (22 Dec, 17:35)
- `src/bfbc2_starter.cpp` (CMake target bfbc2_starter -> `out/build/win-amd64-release/starter/bfbc2_recomp.exe`): the program that others
  get. Win32 + D3D11 + ImGui with our Stage/Form look, static runtime, no generated code. Game files page: disc, updates/DLC, "Make the
  game ready" runs `data\Setup\node.exe setup.js <data> --pipe` (its lines: top of the .cpp) in a job object; when `app\version.txt` equals
  `data\Setup\version.txt` the game is ready (see 20:05 below). A long or OneDrive path: works in
  `<drive>:\BFBC2-Remastered`. It sets BFBC2_STARTER for the game, whose Game files page then has "Add them to the game" (install::OpenStarter).
- `Launcher\setup.js`: the launcher's recipe without the launcher. Drops locks of a stopped run, gives new or changed source files
  the present time (zip times are another PC's; Ninja goes by them), skips packages that are in already, writes `app\version.txt`.
- `Make-Release.bat` (untested on Windows) -> `Ship\Release` + `Ship\BFBC2-Remastered.zip`: starter, READ ME, `data\` with the source by an
  allow list, node.exe (nodejs.org, signature checked, kept in Tools\node), files.txt/version.txt; checks for game files and translated
  code, neutral icon. Never ship `Games\bfbc2\app`: Game/GameDlc/Splash DLLs and the exe hold translated EA code.
- Bad Company 2 no longer needs `bf1943-recomp` (22 Dec, 18:10): its four Python tools are in `BFBC2-recomp\tools`, AMD's and NVIDIA's
  files in `BFBC2-recomp\third_party` (fidelityfx kept in Git; dlss and fidelityfx_fg ignored, the build downloads them). Only the
  launcher's Battlefield 1943 and Bad Company 1 entries still use that folder.
- `ensureDiligent` (Launcher\lib\games.js) downloads the pinned DiligentCore; before, a clean PC could not build.
- Later: ship our own parts prebuilt, so that only the game's code is compiled on the player's PC. No full build on a clean PC was tried yet.
- Disc: only `Battlefield - Bad Company 2 (Europe) (En,Ja,Fr,De,Es,It,Pl,Ru) (Limited Edition).iso`; USA and Korea do not work (Kristian, 18:11).
  `Launcher\lib\identify.js` compares the section digests of default/game/splash.xex when the file is chosen; the texts name the disc.
- 22 Dec, 19:23: a fresh install drew with Direct3D 12 at 720p (`config.new` in recomplauncher.json was from before NativeXRenderer): old icons, 31 fps.
  Now `src/bfbc2_standard_settings.cpp` sets Kristian's own settings (his toml of 22 Dec) as the standard under the settings file, for
  every start and for "reset" in the options: not the controls (keys, mouse and aiming sensitivity) and not his 1440p (the display's own).
  `config.new` and the `defaults` in recomplauncher.json have the same: keep both alike. writeToml takes Direct3D 12 out of a toml with the old start.
- 22 Dec, 20:05: NativeXRenderer is the only renderer. main.cpp locks gpu.driver to "native" (unless "null"); the Direct3D 12 and
  DLSS-for-DX12 settings are gone from the options, recomplauncher.json and the launcher. The SDK's d3d12/vulkan modules still build, unused.
- The starter opens on its page always: a line per part (disc, Update 3, Title Update 6, plugin, other DLC, the game itself) as they are
  installed (`LookAt`), and "All good, ready to play". `--play` (the desktop shortcut) goes straight into the game; Shift stops that.
- 22 Dec, 20:09: hit and kill markers count the game's own events (hooks of sub_82EA5290 "uCHit" and sub_82EA6C40 in bfbc2_game_hud.cpp),
  not the movies' clips: a kill row takes 24 movie frames and the next waits for it. The kill still comes from the server's message.
- `extern.gameTip` draws a new tip at every read (sub_82D6B338): read once for each death.
- Kill marker: always in multiplayer; in the campaign only with `bfbc2_hitmarker_kills_campaign` (off; Options > Crosshair).
- 22 Dec, 20:45, menus. The plugin's browser in the main menu has no Back button: `CloseBrowser` (bfbc2_game_ui.cpp) calls its own script
  (`onKeypress('buttonright')` on the main menu's page; in a level `psrToggle` of action 4). The servers' page stays until it is closed.
  A page that ours does not have yet stays covered for 20 s (`UiBridge::hidden`: only Back goes to the game). Backups: VM `~/bak/oldui`.
- Vietnam's music goes with the game's "mod" (`changeMod`; sub_82D90D10 starts the music again at every change). `UiBridge::menu_mod` follows
  our heading; MenuHandlerHook (bfbc2_online.cpp) drops the game's own changes meanwhile.
- Options: R / "DEFAULT (THIS PAGE)" = `ResetPage` (the Controls page asks once more). The game's own options: `kGameDefaults`, from
  Settings/GameSettings.dbx on the disc.
- Loading page: `bfbc2_level_movie.*` plays the level's own Bink movie (`levels/<id>/loader-00.fbrb`, the entry that starts with "BIK"); the id
  comes from a hook of sub_82D85470 (`pages::LoadingLevel`). Round results have a "next" line: the picture awards/images/levels/<id>.

## 22 Dec, 21:15: sand, snow, mist, smoke and fire flicker (Claude; syntax-checked, NOT built or run)
Kristian: flicker on every map, on the first join too, also with the game at 30 FPS. So not the frame rate.
- The game (TU6): `EmitterQuadWPR`, vtable 0x82A4C250. Three slots of 116 bytes from +424, slot = frame number % 3
  (sub_82F79730 the light pass, sub_82F7E708 the build, created in sub_82F7D4F0): +520 the 256x32 light target, +524 a
  vertex buffer over its memory, +528 particle positions, +532 each particle's index in the frame before (9000 or more:
  new), +536 a **linear** texture (0x1A22AAA6) made at the light target's own address (82F7E398).
- Pixel shader 5FAA7A041DB0CA2C (psDrawParticleVertexShadowsCascadedBoxMethod): light = 0.8 x last + 0.2 x shadow now;
  last = the slot before's +536 at (index % 256, index / 256), point sampled.
- Resolves always write tiled. A linear texture over that memory gives the texels in memory order. NXR bound the host image
  as it was, so 8188 of 8192 lookups gave another particle's light. Same fault, same proof as in
  docs/Implementation/KnownIssues.md ("ReGPU SP_02 snow-atmosphere lighting"; there
  regpu-zzzz-resolve-fetch-layout.patch). BF1943 reads its table as vertices, so Reborn has no fix for it.
- Fix: after each such resolve `Blitter::WriteLinearOrder` puts the texels in memory order into a 256x32 texture
  (`ResolvedTexture::LinearTexture`, at the guest's size at every render scale); `Textures::FindView` gives it to fetches
  that are not tiled (`ReadsLinearOrder`). Log once: "[nxr-particles] last light read in memory order". D530's ring copy is
  skipped for this table: the game already goes from slot to slot.
- draw.cpp: the pass's weights (c250.w 0.8, c247.y 0.025, per frame at 30 FPS) follow the time since the last pass.
- "Turbo speed": the effect clock ran in all three joins of log 009 (33.3 ms steps) and every other per-frame effect update
  in sub_82CE92D8 uses elapsed time. The light changed at every rendered frame, which is the likely cause of that look.

## 22 Dec, 21:40: buildings and trees missing for a moment (Claude; syntax-checked, NOT built or run)
- Cause (log 009): a scene draw whose shaders or pipeline are not ready is left out (D28). 2735 draws were, in 24 periods of play;
  1734 of them about 20:42:37. The two installs had made 1333 pipelines that src/454108A8.pipelines.list did not have. No GPU
  occlusion queries in the whole session, so not those.
- Each level's Shaders/Single.res ends with a table of every vertex + pixel shader pair of that level: after the last container
  12 bytes, a count, then 48 bytes each (16 key, state code, mask, hash, 0, vertex index, pixel index, ?, ?). About 2500
  distinct pairs a level.
- The list was made again: 4831 pipelines seen in play + the 5000 likeliest for the multiplayer maps of DLC 454108A800000003 (pairs
  from the tables; vertex layouts and states learned from play). Test: made from the old list only, 5000 guesses had 60 % of
  the new pipelines of that evening.
- 22:10: plus 4000 for the 13 campaign levels (files/dist/xenon, sp_*): 13832 in all, all 10316 shaders rebuild from the game's
  files. Less certain: half of the campaign's vertex shaders were never seen drawn. To make it exact: play the campaign, then make
  the list again from userdata/cache/native_x_renderer/454108A8.pipelines.
- shaders.cpp, device.cpp: 4 translation and 6 compile threads with 16 hardware threads or more (Reborn's D128; were 2 and 4).
- It goes into an existing storage at the next start (another list id) and is compiled in the menu ("COMPILING SHADERS").
- draw.cpp/renderer.cpp: Reborn's D266, `native_x_renderer.scene_pipeline_wait_ms` (4): scene draws wait up to 4 ms a frame.

## 23 Dec, 00:00: Kristian's list of 22:37 (Claude; syntax-checked, not built or run)
Read from the test install's logs 010-015 and its profile run (log 015, 185 fps, 5.43 ms).
- **Rename = locked out.** PS Restored knows a player by name + profile id + console.key together. Each name now has its
  own id and key: `install::UsePlayer` (`players.txt`; `userdata/plugins/454108A8/keys/player <name>.key`), the newest
  save goes along (old one in `save-backups`). My profile: names on this PC, "Bring this name's console.key". A refused
  login says why (`bfbc2_page_view.cpp` DrawDialog, keys DIALOG_LOGIN_FAILED*).
- **"Kicked to the old menu"** was the client waiting for a server that never answered: client_phase 2 (state is not
  FrontEnd) with the old main menu behind, for up to 90 s (Client.LoadingTimeout). Now covered the whole time, ESC leaves,
  20 s limit for a chosen server (45 s from an online page), left with `_root.fscommandProxy('doExitLevel')`, then the server page with a note.
  A main menu without its keys gets them again (`menuMC.defaultAllMapping`). UiBridge: joining, online_page, level_known,
  give_up, loading_level. In a level the pages are polled at every step while it loads and 8 s after (Onslaught flash).
- **Controls:** a cross behind each key removes it. **Sliders:** the game's own had 16 places (6.7 %), now 1 %; ours that act at once go by
  the smallest number they show.
- **Kill marker:** the kill message comes behind the server's others. `KillWatch` (`bfbc2_game_hud.cpp`): an enemy whose
  soldier dies within 120 ms of our "uCHit" is ours; the later message is then swallowed.
- **Scoreboard key:** native input keeps the pad's Back from the movies, so it is opened directly (`mcMenu.gotoPageMenu
  ('lightboard')`, `g_score_key`). **Kit/deploy page:** prompts "Match menu" (Tab) and "Options".
- **Popups:** fades run with the picture (`SmoothFades`, `bfbc2_hud_view.cpp`).
- **Far ground:** `VisualTerrain.OccludedEnable false` (main.cpp): ground pieces beyond OccludedMinDistance were left out
  by the coarse occlusion picture.
- **FPS:** `NoteRecordedDraw` had one lock for all five recording threads (8-10 % of each): now one for each 64 KB of
  command memory (NXR state.cpp). `sub_83004DD0` (job scheduler) is native as a whole (`bfbc2_job_scan.cpp`).
  The main thread waits 36 % of its time in sub_82D1E8B8 for the frame's jobs: the jobs are the limit now.
- **Open:** shadows "move too aggressively" (nothing found: which shadows, when?). Vietnam's minimap: frame `mmFrame`
  (x 94-264, y 471-670) with a strip at y 490-530, and textures nam_MiniMapOverlayCircle / nam_MinimapCompass, so probably round;
  where the engine puts it is not known (UIMinimapConfig not found in the packages): needs a screenshot.
- Tools in the VM: `raw.py` (true addresses; xr.py's are off behind jump tables), `sym4.py` (profile addresses of the
  TESTED GameDlc.dll to function names), `nxd.py` (same for native_x_renderer.dll).

## 23 Dec: Kristian's list of 23:10 (Claude; syntax-checked, NOT built or run)
- **console.key**: `MakeKey` in `bfbc2_install.cpp` writes 128 random bits (BCryptGenRandom) as 32 hex digits + newline for a name without a
  key. The plugin's own key depended on the time base alone (XeCryptRandom gives 0xFD bytes). 454108A8 is the title id, the same for all.
- **Particles flicker on the second map**: cause NOT proven. Same map (MP_006CQ) was fine as a session's first and flickered as its second, with
  the same renderer counters. Two things differ from a first map: the memory is not zero, and old light tables are still there. So: (1)
  `kLinearOrderShader` turns NaN/Inf into 0, or they would live on in "0.8 x last"; (2) `Textures::FindView` gives the last-light fetch
  (`ReadsParticleLight`) the newest table (`ResolvedTextures::ParticleLight`) when it leads to none of the last 4 frames. Log, once per
  address: "[nxr-particles] last light asked for at ...: the newest table | not a table of the last frames ...". That line tells which it was.
  Also `bfbc2_precipitation.cpp`: emitters are looked at again each time, their addresses are used again by the next level.
- **Freeze in the campaign (log 016)**: no frame after 22:52:03, the moment the pipeline cache (1.38 GB) began to be saved. Not proven either.
  The save now waits for the menu (`native_x_renderer::HoldPipelineCache`, set in `icons::Update` from client_phase). The hang watch also
  watches levels (25 s without a client frame, up to 3 reports) -> bfbc2_hang_report.txt beside the log.
- **Icon letters and name tags** (TU6): sub_82D98BA0 draws the marks (240 bytes each; layout above `IsPlayerTag` in `bfbc2_game_hud.cpp`).
  Words go through sub_82D7D420 / sub_82D7D510, whose object has the pixel-to-screen matrix at +48: `ScaledWords` changes it for one text.
  82E99D50 = icons with a letter on the map. `bfbc2_name_size` (names + health bars), icon size from 0.3.
- **Onslaught kills**: names KILL_KIT0-4 are texts of the game (`SoldierName`). **"the text"** rows of the first credits are left out.
- **Vietnam**: round map and its head are the game's own again (`own_map`); its words get brighter colours (`BrightVietnam`).
- **Names**: the starter is `BFBC2Remastered.exe` (CMake OUTPUT_NAME, Make-Release.bat; it deletes an old bfbc2_recomp.exe beside it and renews the
  shortcut). The game under data\Games\bfbc2\app stays bfbc2_recomp.exe (Launcher/lib/games.js and the starter look for it). Window title: ui.title, locked in main.cpp.
- **Boats in slow motion (open)**: the campaign steps Havok once a frame with the real frame time (832D5E18 -> 832CDE60; only the debris world
  gets the smoothed time, 832CDC90). Not found: what in the hull's water forces (HullFloatPhysics) counts frames.
- **23:47, login refused** (log 019): SettleInstallation locked user_profile_xuid to "" for a name from player.txt, so the real id could not be set
  ("is locked") and the game signed in as B13EBABEBABEBABE. The id is now locked once. The key was never changed.
- **23:50, crash on joining** (log 020, read of 0x4 in the sub_82D98BA0 hook): `WatchKills` asked players for their side by the soldier's
  interface (+60, function 4). A player has it as a number at +0x30 (sub_82D59958). Every multiplayer match would have crashed.

## 23 Dec: Kristian's list of 00:39 / 07:38 (Claude; syntax-checked, pages previewed, NOT built or run)
- **Host in the background loaded forever** (logs 025/026): a dedicated server never loads what only the player's side loads: `async/startup`
  (ClientMain's constructor sub_82C02D28) and `<level>/loader` (the loading page, sub_82D72918). Seen as failed loose reads of mp_template.dbx,
  mp_awards.dbx and levels\mp_008.dbx. `bfbc2_server.cpp` loads them (sub_82B90820): the first before sub_82BE2530, the second before
  sub_82CDC680. Its log says "[Server] ... is loaded" and "the level is ready"; status.txt says "playing" only after that (Join is off until then).
- **PS Restored first** (Kristian, 08:09-08:18): friends, online play and its server list go through PS Restored alone. It has no known way to list a server of a
  player (site, plugin 3.0, updates page: nothing). BF1943 Reborn does not use it. The game sends invitations through Xbox Live, not PS Restored: no invitations are built.
- **Master server**: only for hosted games, only after Yes to the question at the start of one (`PcPages::Question` -> `StartHosting(listed)`). `host::kUsualMaster` =
  127.0.0.1:27787 (Kristian's own, C:\Program Files\Alerions-Master-Server; it knows bfbc2: beacon BBC2, UDP 19432; its api.php is used as it is). `MasterField`
  shows how it answers (`net::Link`); a dedicated server writes master.txt ("listed" or the reason) -> `ServerState::listing`. dankelsoft.dk is gone from the game
  (Launcher/lib/servers.js still has it as its default). Added servers (IP or domain, port): Games\bfbc2\servers.txt, tab Players' matches.
- **The dedicated server never signs in to PS Restored**: --bfbc2.psrestored=false, name Server, its own user folder.
- **Friends**: `Page::kTogether` (own list; join the friend's server or another of PS Restored's). `Page::kCompare` is the leaderboards' friends view: Tab on the game's
  leaderboard opens it (`LoadingKey`), Enter puts two records side by side; records from PS Restored's site. Enter on the global board: the game's isCompare is shown
  as a second list (`Leaderboards`), Escape leaves it.
- **Clan tag**: the crash was XStringVerify, which the SDK answers without a result: sub_82D68328 is replaced. My profile sets the tag with the game's
  two messages (`SendClanTag`, from sub_82D733E0) while signed in; UiBridge::clan_now/clan_want.
- **Profile page**: laid out anew; `PcPages::Question` (any page); `install::ForgetPlayer` (key and save go to save-backups\names), `KeyFor` (an
  imported key goes to the name in the field; before, it replaced the key of whoever was playing); a typed name is looked up on PS Restored first.
- **Texts**: `game_text::Rename`: EA Online / Xbox LIVE -> PS Restored, Xbox 360 console -> PC (our pages; what the game draws itself is unchanged).
- **Hit marker**: "uCHit" waits for the server (HUD compares soldier +0x94, +0x90). Now sub_82CF1388 (a client bullet's contact: body at +0x20, entity at
  +0x0C, class 83D18780 = ClientSoldierEntity) counts at once, and the fall of a soldier that was struck within 0.7 s is a kill. Side: +0x3C fn 4.
- **Old scoreboard**: mcMenu is hidden (_alpha 0) before its page opens until 250 ms after it is gone.
- **Vietnam map**: mapInfo1_NAM and its hardcore twin hidden, our head stands over the ring (y 430); `bfbc2_compass.*` makes nam_MinimapCompass
  (nam_common/ingame-00.fbrb, DXT5 tiled, XXH3 BD849D2598F8282D) larger and sharp at the start, from the player's files.
- **Options**: tab UI (Match display, Frame rate display), aim assist gone, FOV shown as 55 + extra (55-110). `Bfbc2CameraFov` fades the extra out
  from 55 to 25 degrees: a scope has the console's zoom.
- **Campaign freeze: OPEN.** The report of 00:15 was overwritten by the next run; reports are kept now (bfbc2_hang_report.1-4.txt). Stops 16-17 s after
  the cut to black behind the boat scene (logs 016, 023), client frames and all.
- **Hair with white marks: OPEN**, nothing looked at but the list; needs the mission and a picture.
- **Alerion refused again (08:53, log 030)**: same profile id in both installations, but the test one made its own key for the name (23 Dec 00:05 local); PS Restored
  last saw Alerion about when the project installation was last online. So: the project's console.key has to be brought over. After the refusal's box My profile
  now opens by itself with the key button chosen (`UiBridge::login_refused`, `PcPages::refused_`). Syntax-checked, NOT built.

## 23 Dec 2026, 09:01-09:40: own servers (syntax-checked and the pages drawn, NOT built)

- **Crash on joining ONS_MP_002**: see the next section; the guard that was put in first (`CheckedUnlocks`) is out again.
- **Host page**: "Who can join" for the background too (Only me: `hosting.only_here`, the socket stays on 127.0.0.1, no beacon, no list). Onslaught: 4 players at most.
- **Master servers**: Games\bfbc2\masters.txt, `Page::kMasters` (add, edit, delete, status), arrows on the host page and Players' matches; `Plan::master` "none" = none.
- **60 updates a second** (`bfbc2_tick_rate.cpp`, only for own servers; `UiBridge::tick_rate`, 0 everywhere else, PS Restored included). The steps come from Game.MaxFps
  (sub_82CD2AF8); the switch uses the game's own timer reset sub_82CCCB80. Corrected as in BF1943 Reborn: movement share, jump, weapon lag and springs, recoil, turret
  push, send rate. Not carried over: getting out of water (their sub_8252FB10) and the input queue's lengths (their net_rate.cpp). The beacon says |hz=60, the
  announce v=pc-60hz; who joins takes it. An older build joining a 60 server stays at 30: wrong speed for him.
- **Mouse**: `mnk_ads_linked` (on): aiming turns as far as not aiming. Off: `mnk_ads_sensitivity`, now a value on the mouse sensitivity's scale (it was multiplied with it).
- **LAN / online** in Players' matches (column WHERE): `Match::lan` (private address), `Match::online` (public address, or the beacon's |on=1, which a host adds when the
  master server answered "local":false). The LAN answer and the public entry of one server become one row, joined by the inside address. Kristian's master server
  maps this PC to his public address (app/config.php) and asks the server from inside, so "online" there does not prove that the router lets others in.
  master.txt: "listed" / "listed in the network".

## 23 Dec 2026, 10:31-11:20 (syntax-checked, NOT built)

- **Crash of every match hosted "in this game"** (logs 015, 032, 036): our host page set Game.MaxPlayerCount. ClientMain's constructor makes the player's side's
  network objects by it when the program starts (82C031A4 -> sub_82D11F30: one a player, one more for each eight), the server its own when the match starts
  (82D6A50C -> sub_82C1ECD0). Another number moves every object after them: garbage is read (unlock bits, an entity id that nobody knows -> sub_82DBEF10 on null).
  Never set it. Network.MaxClientCount alone is the limit of who gets in (BF1943 Reborn's frame_rate.cpp says the same).
- **Background server never ready** (logs 026, 037): with a dedicated server sub_82C27030 loads the level's bundles only when the command line has "dedicated"
  (sub_82BB14E8 at 82C27388); without it the level's .dbx was looked for, which no disc has. The option is answered with yes there. NOT proven further than that.
- **Scopes**: `ZoomShare` (bfbc2_mouse_look.cpp): the turn times tan(view / 2) / tan(view without aiming / 2), from Bfbc2CameraFov.
- **Restart**: `install::Restart`: the new run starts at once and waits (BFBC2_WAIT_FOR) for this one, which ends itself after 5 s at the latest.
- **Refused name**: `install::LookForKeys` goes through the fixed drives for other installations' userdata; My profile offers each key that differs (Yes: taken,
  restart). Kristian's Alerion belongs to the console.key of the project's own installation (signed in with it on 22 Dec, its logs).

## 23 Dec: Kristian's list of 10:58 (Claude; syntax-checked, NOT built or run)
- **Campaign freeze in the water**: proven from bfbc2_hang_report.txt (main thread 100 %, inside sub_82DDE260+0x421, the branch for a slice
  of time that is used only partly). The loop ended on `sum >= frame time`; the sum could stay one rounding step below. Hook
  `Bfbc2MoveTimeUsed` (82DDE38C TU6, 82DDD4D4 Update 3; bfbc2_frame_timing.cpp) makes the sum the frame's time there.
- **Scope sensitivity**: `ZoomShare` goes by the game's own fields of view (55, 15 in a sniper's scope), not the setting's, with the later
  Battlefields' 133 % coefficient: 0.29 where it was 0.09 (and 1 before that).
- **Going back to a name**: the test install's "player alerion.key" was made on 23 Dec; the project's older console.key is the one PS Restored
  knew. The run was restarted 0.7 s before the search for it ended. Now `install::FindKeys` runs when an old name is chosen, the page waits
  for it, and an older key is offered before the restart. `KeyRefused` keeps a copy of a refused key ("player x.refusedN.key"): tried last.
- **Reflections**: the world's cubemap (128 a side, sub_833C35C0) gets its smaller, softened levels from sub_82F0C6A8, a Resolve per level and
  face. The renderer skipped every resolve with a level, so rough surfaces had the sharpest one. Cubes now have levels
  (`ResolvedTexture::LevelWritten`, `CubeView` shows only the finished ones); 2D textures are as before. May also be the white edges in
  the hair at night (not proven). Setting `bfbc2_reflections`: off (black cube), game, fine (WorldRender.ReflectionCubemapSize 256).
- **Blood**: the game has it (FX/Impacts/Character, on all maps and in the campaign), nearly black and small. `bfbc2_blood` off/game/more:
  `bfbc2_blood.cpp` changes size, colour and age of those emitters when sub_82F5EE28 files their settings (TU6 only).
- **Smoke flickers more after rejoining: cause NOT found.** Log 038: second match, light tables all found, 0 invalidated, same counters.
  Nothing changed for it.

## 23 Dec: Kristian's list of 11:31 (Claude; syntax-checked, NOT built or run)
- Confirmed by him: scope sensitivity, name change, blood, reflections, no freeze after the boat. Still open: white hair, smoke after rejoining.
- **Campaign too fast / jittery**: log 043 has 200-297 aim updates a second there and 30 in a match. The campaign ran one step per drawn frame
  (client+0xD0 == 0 -> r26 in sub_82C093E8; server+0x1E -> r29 in sub_82D701F0). Now both take a match's path, 30 whole steps a second:
  `Bfbc2CampaignSteps` (82C0A0FC, decides once a frame: state 3 "Ingame", not paused, at most 3 steps) and `Bfbc2StepPath` (82C0947C, 82D70350).
  The smoothing between steps, the effects' clock and the mouse prediction follow from it. Update 3's addresses: 82C0A3BC, 82C0973C, 82D705E8.
- **Keys**: `WatchKeys` looks at the bound keys in every drawn frame, `StepKeys` gives each change to the game for at least one step: a short
  press between two steps was lost, and letting go between two quick ones too.
- **Kill mark in the campaign**: its enemies are no players. `WatchSoldiers` reads the client's list of ClientSoldierEntity (83D18780). In a match the
  mark waits for the enemy's fall or the server's message; the log now has "[HitMarker] a kill, by ..., N ms after the bullet hit" (24 lines).
- **Names at the start of mission 1**: read from the list's own rows (`fields.crlist._data`, SP01_CREDITS_...), not from its text boxes.
- 11:45: **Camera shake at 0 still shook**: the slider only scales the blast curves. Two settings of their own now (`bfbc2_camera_shake.cpp`):
  `bfbc2_head_bob` answers 0 for the profile's hidden `CameraBobbing` (sub_82DE10D0), `bfbc2_turn_tilt` gives the turning tilt no speed
  (sub_82DDA6A8). Both off in the standard settings. NOT built or run. Log 044 shows the campaign at 30 steps; its kill marks work.
- 11:46: **Crash in sp_01** (log 044): guest physical memory full, then a read of 0x4 in sub_82B628D0. The only run with 256x256 reflection cubes
  (setting "fine"), and the only one with failed allocations. "fine" is gone.
- 11:57: **Kill mark in Onslaught, sometimes a second late** (log 045: 2 of 4 by the enemy's fall, 2 by the server's message ~1040 ms after the
  bullet, itself ~900 ms after the fall). `WatchKills` knew players by their place in the list, and lost track when one left it. By their object now,
  and `WatchSoldiers` (the list of soldiers, as in the campaign) runs in every mode beside it. The marks are drawn without a crosshair too. NOT built or run.
- 12:07: **Onslaught, more settings** (syntax-checked, NOT built or run). The game's two pages that make a match go through the online service, untouched.
  The host page has two more rows with Onslaught maps: difficulty (`UiBridge::hosting.difficulty`, written to the server's +0x60 before
  sub_82D79C40; 3-6 = Ons_Casual, Ons_Normal, Ons_Hard, Ons_Hardcore of AI/Difficulty in mp2_common, picked by sub_82C879E8; Normal is the standard)
  and the enemies' health (sub_82CAD5E8, only soldiers of the computer's). Ways there: "Host with more settings" under Onslaught in the main menu, and
  "More settings" (Tab or a click) on the create pages, which leaves the page first. The multiplayer maps chosen before come back with Host game.
- 12:10: **Kill mark still "desynced"** (log 046: 104 and 339 ms after the bullet by the fall; the server's message 750-830 ms after the fall). The
  update of a soldier is read by sub_82E8C6D8 and goes through sub_82E8C458 into the buffer that smooths movement; health (+0x20, a raw float) and the number
  of who hurt him last (+0x28; the server's +0x178) are in it. The mark now comes there, for own kills only, so a team mate's last shot gives none;
  a hit that only the server saw is marked there too. Falls told this way are not marked again (`Settled`). The log says "by the server's update".
  Score and kill feed still wait for the server's message. If it must be faster than the way to the server and back: the client's bullet
  computes the server's damage itself (sub_82CD7058 at 82CF1810), but a server that disagrees would make a false kill mark. NOT done.
- 12:31: **Smoke, dust and trees flicker from the second map on: cause FOUND, in the code** (log 047, syntax-checked, NOT built or run). At a level's end the
  game releases its memory. `ResolvedTextures::ApplyInvalidations` found the resolves' data there unchanged ("kept", 176 of them at 12:30:14) and
  called ResolveWritten: pages valid and watched. But released memory cannot be watched (SDK `EnableAccessCallbacks`: not committed, nothing
  armed, and Alloc arms nothing), so the pages stayed valid with no watch. The next level's dynamic vertex data there was never uploaded, only by
  `CheckGeometryRange`, one page in 128 frames: flicker. A session's first map has no such pages. Now a kept texture is `unsettled`: its pages are
  the game's again, and `StillThere` compares and watches when it is asked for (not in the first 8 frames). And `CheckGeometryRange` sets the
  watch again when it finds a page that lost it ("[nxr-geometry] the write watch of ... was lost": should not appear any more).
- 12:27: kill marks by the server's update: 24-90 ms after the bullet (log 047); the message comes 1000 ms after the kill, always.
- Next, asked at 12:33: bots in own hosted matches, all normal maps and modes, both kinds of hosting.

## 23 Dec, 12:44: bots in own hosted matches (Claude; RESEARCH ONLY, no code yet). TU6 addresses, read from the image
Wanted: all normal maps and modes, hosted in this game and in the background. Never on PS Restored's servers.
- **How others do it**: Project Phoenix (PC, github, PolyForm Noncommercial: learn from it, copy no code) makes the engine's own AI players, drives them through the AI's
  input path and has its own navigation grid (rays against the server's physics, A*). Notes from its changelog: an AI player is deleted when its soldier dies;
  Interact is skipped for AI players, an M-COM must be used directly; clients may leave AI players out of the scoreboard; survey time per tick must be limited.
  Napisal's mod: the campaign's AI on multiplayer maps. JeffMolenaar's repository: a setup shell without the method.
- **The engine's own AI spawner** sub_82E50708 (ServerSoldierSpawnEntity, Onslaught): player = sub_82C2E048(players, 0); soldier = sub_82CAB488(SoldierEntityData);
  sub_82C171B0(player, squad); sub_82C11860(player, team); sub_82C0BA38(player, 1) (player+0xC5D, "is AI"); sub_82C24250(players, player, name);
  sub_82C21250(player, soldier); sub_82CBB5C0 (health). players = [sub_82C11398() + 0x2C]: +4 most, +0x58/+0x5C begin/end of the list, +0x6C by number.
- **A real player's way**, better for kits: create + name sub_82C2FA88(players, 0, name); kit sub_82C1C678(player, kit id, unlock list, index) -> player+0xC14
  (data, by id through sub_82C453D8), +0xC18 unlocks; spawn sub_82C1C788(player, spawn point id or 0 = the team's own) -> sub_82C0D240 -> sub_82E55070.
- **AI on**: sub_82C2F630 starts it (sub_82C97810, sub_82C97250, sub_82C85488) only if [server+0x64]+0x3AE (LevelData.HasAI) and Server.IsAiEnabled. HasAI is 1 in
  Onslaught's levels, 0 in the others.
- **Data is there for every map**: AI/Behaviours, Orders, Formations, Animations, Pathfinding/*, Squads, Vehicles in mp_common; Settings (default behaviour and senses),
  Weapons, Difficulty in each disc map's update bundle, in mp2_common (BC1 maps, sp maps) and nam_common (Vietnam).
- **Walking**: Kynapse, needs ai/levels/<map>/infantry/pathdata.hpd (and vehicle/). Only Onslaught (002, 004, 005, 008) and the campaign have one. ONS_MP_002 has
  MP_002's own terrain, so its file should fit MP_002; same for 004, 005, 008 and probably sp_02 / sp_005 for MP_SP_002* / MP_SP_005* (NOT checked). All
  others need navigation of our own: rays against the server's physics, A*, then MoveTo orders without path finding from point to point.
- **Orders**: MoveTo, HoldGround, SearchAndDestroy, Patrol, FollowPlayer; ServerOrderEntity (class 83D14840, vtable near 82A0B0E0, ctor sub_82C7C5C8 or sub_82C7C610);
  data has UsePathFinding. The path file's loader: 8309B404 in sub_83096510.
- **Still to find**: the ids of the kits a team has, how an order object is given to one soldier, what the loader does without a file, a ray against the
  server's physics, flags and M-COMs.
- **12:52, decided by Kristian: use Phoenix' own code** (its license allows it, noncommercial, with its terms along). Its planner is in third_party/phoenix (not in the
  build yet): nav.c needs only a ray callback. Its docs/ENGINE-NOTES.md has the PC server's functions; the same ones here (PC -> TU6):
  context 19C4CC0 -> sub_82C11398(): +4 rays, +0xC frame, +0x2C players, +0x30 level (+0x78 -> +4 teams, +8 spawns);
  allocate 64CDF0 -> 82C2E048; register 63A660 -> 82C24250; setTeam 614460 -> 82C11860; setAI 5F97E0 -> 82C0BA38; setSquad 61C0A0 -> 82C171B0; selectKit
  625670 -> 82C1C678; selectedSpawn 6257A0 -> 82C1C788 (never 0 for the spawn id); resource by id 6CCF00 -> 82C453D8; ray 741510 -> 82CDE460 ([context+4],
  name, 1, from, to, hit, 0, 0), as sub_82C2D798 calls it. Player: team +0x30, squad +0x34, number +0x64, input +0xB18, soldier +0xB3C, spawn +0xC10,
  kit +0xC14, unlocks +0xC18, AI +0xC5D. Kits: team data +0x20, a list of SoldierAsset (+0x50 the soldier's data; PC offsets, NOT checked here).
  Still to match: ready 614E10, input constructor/attach/push, setAiming 7D0700, the soldier's step (vtable +0x110 / +0x11C on PC), onKilled's delete for AI, interact 7D98B0.
- Phoenix' release zip has surveyed grids (.nav) for the maps; its release page cannot be reached from Claude's side. Same world, so they should fit (NOT checked).

## 23 Dec, afternoon: bots in own hosted matches (WRITTEN, syntax-checked, NOT built, NOT run)

- src/bfbc2_bots.cpp (GameDlc, TU6 only; runs only while UiBridge::hosting.on and hosting.bots > 0, never on PS Restored's servers, never in Onslaught or the campaign).
  Settings: Plan.bots (each side is filled up to so many, people count; 0/2/4/6/8/10, default 8) and Plan.bot_skill (0-3), two rows on the Host game page, plan.txt "bots" and "bot_skill".
- third_party/phoenix/nav.c is library bfbc2_walking (CMakeLists.txt, enable_language(C)); notice in THIRD_PARTY_NOTICES.txt; Make-Release.bat takes the folder along (not routes).
  The walking map of each map is made once with rays while people play and kept in Games\bfbc2\walking\<MAP>.nav. Until then bots walk straight at their goal.
- Matched since the notes above (PC -> TU6): ready 614E10 -> 82C11B50; input ctor 724D10 -> 82CCF0B0 (0x148 bytes, states of 0xA0), push 724E30 -> 82CCF1F8, attach: player +0xB38;
  onKilled -> 82CC4B70 and 82CC5E58, both leaveGame 82C2D788 + deletePlayer 82C1F008 (skipped for ours by the caller's address); soldier's step vt+0x108 82CA2818; character step 832D5480;
  setPlayer 82CC2AC0 (body +0x120: +0xDD moved by the AI, +0xDE stepped by a connection); interact 82E13CD0, the players' way to it 82C2D0F8; unlock bits player +0x70; interaction type data +0xAC (2 arm, 3 disarm).
  Classes for the entity lists: flags 83D18340 (owner +0x7C, in use +0xAD, locked data +0x13A), interactions 83D16FD0. A team's spawn points: spawn manager +0x10 + 16*team.
  Ray 82CDE460's 7th argument: 8 leaves soldiers out (832CCBA0), 0x20 the group bodies (832AF020); 0x10 (their bodies) and 2 (water, for bullets) are ASSUMED from who uses them.
- (The section below replaces this version.)
- What to read in the log: lines with [Bots] (comes for team, a kit for team, is in the match at, the walking map).

## 23 Dec, later: bots, second version (WRITTEN, syntax-checked, NOT built, NOT run)
- src/bfbc2_bots.cpp is rewritten. A bot is a normal player without a connection now (+0xC5D = 0; 1 only while it is made): points, awards, medkits, use, change of seat are the
  game's own then. Signed up as sub_82BF7408 does it: 82C2E048, team, input, name 82C24250, squad 82C171B0, ids 82C0B780/82C0B7B0 (0xE000BFBC2....), tag 82C1E7A0, points 82C5AB78.
  Gone as a connection is: 82C2D788, 0.4 s later 82C5AD80 + 82C1F008. [context+0x4C] (keeper of people's points) is 0 during the two calls of points.
- Hooks: 82C33A18 (step), 82CC2AC0 (body +0xDE = 0), 82CAD530 (0 for ours: input is read each step), 82BF26A0/82BF1A68/82BDF4D8 (nothing without a connection). The old ones on
  82C2D788/82C1F008 are gone, the game does not delete them at death any more.
- Numbers: hosting.players (new, = Players at most) counts people and bots; two places of the program and one on each side (table 83634B14) always stay free, so nobody waits for
  a bot to go. Too many: a bot leaves at once (dead first, else far from people); a person gone: another one comes after 4-11 s. Same people from map to map (g_who).
- Names/tags/ranks: MakeName, MakeWho (45 % with a tag, 6 tags a map), rank 1-50 mostly low, set again when 82C56FB8 forgets it (KeepRank).
- Kits (Objects/Soldiers): place 2 rocket/mine/defibrillator/mortar, or the launcher that belongs to the rifle (else the last upgrade, C4, is there), place 5 ammo/medkit/power
  tool/sensor. In the hands: 82CA09B8([soldier+0x2B0], place, 1). First version looked for "_snp_": the names have "_sni_". Mortar and C4 are not used.
- Vehicles: class 83D15150, names data+0xC (KindOf has all of the game's), in 82C2CEA8, allowed 82CAE5D0, out 82C2A668. A gun's axes: seat [vehicle+0x90][i], weapons +0xFC, which
  +0xF4, part +0x24/+0x28 -> base+0x50*(n+1)+0x40*i. All guns: Roll turns (+ to a smaller heading), Pitch raises. They drive cars and tanks on nav's drive map, ride along in
  everything, man guns; boats and helicopters are not steered by them. Drive map only when the walking map AND its check of stairs are done.
- Host page: "Players at most (bots too)".

## 23 Dec, 13:38: first run of the bots (logs 049, 050 of the test install), three faults, fixed (NOT built, NOT run)
- They came and went all the time, were on the other side, and spawned at the other side's places: 82E0D750 -> 82C2E588 gives everybody who comes in a side, on these levels the other
  one than he had, 30 ms after the kit and the place were chosen. So one side was always short of bots. sub_82C2AB88 now does nothing for ours. After one leaves nobody comes for 3 s.
- They stood still: player +0xB44 is the vehicle he sits in, 0 on foot (82C1E7F0; +0xB54 is what he steers), Live() took it for the soldier and gave empty input always.
- The person's name was empty: his game answers the server's question with {account's number, letters} (82C38768 -> sub_82BF7690), and with a number those letters are his name.
  bfbc2_server.cpp puts the profile's name there (connection +0x8C0, sent by bfbc2_connect_name.cpp), only on own servers; the log says what the answer had.

## 23 Dec, 13:53: the test install did not update (EBUSY on app\bfbc2_recomp.exe)
- The background server of the last match was still running from that file. Asked: closing the game stops the server too. It gets the game's process number (--bfbc2.server_for) and
  ends when that process does, also after a crash (WatchForStop). Quit question: "Your server in the background stops too.", the third button is gone.
- The starter asks a running server to stop before it makes the game (StopServer); Launcher/lib/games.js tries the copy 10 times and then says in words what is running. NOT built.

## 23 Dec, 14:15: bots fly, steer boats, use C4 and the mortar, leave flags that are theirs (WRITTEN, syntax-checked, NOT built, NOT run)
- 14:04 build confirmed by Kristian (names, sides, points, vehicles). Flicker (particles) and the kill marker are closed; white marks in hair stay open.
- Flags: an own flag is no goal unless an enemy is within 40 m of it (Threatened). As soon as a flag is its side's a bot goes on (0.2-1.5 s). While it takes one it walks around in
  it and looks around. Every bot on its way to a place makes that place 25 m dearer for the others. All flags own: before the flag nearest to the next enemy, on his side.
- C4: weapon -> +0x10 its firing; +8 data, [+0x40]+0x24 FireLogicType (4 = fltDetonatedFiring, sub_82CABC38). +0x3C state (2 idle), +0x7C in it, +0xA6 "the detonator is in the hand",
  set when it is taken out (82CB00B8). Input: fire = PrimaryFire +0x4C (with +0xA6: detonates), ReloadInputAction +0x8C = EiaZoom: throws one, then +0xA6 is set again.
  Bots (Blast): beside a slow or standing enemy vehicle, two at tanks and helicopters, else one; 11 m away; fire. Half of the recons keep C4, the other half take the mortar.
- Mortar (CallShells): held 3 s (MaxHoldTime 2.6, it fires by itself then, states 13-15 of 82CAF260), target 45-300 m in sight, sky over it, no friend within 14 m, 50-80 s between.
- Helicopters (Fly, from Phoenix' heli_brain): seat 0. 83297438 takes throttle less brake for the lift. Two per side; an empty one is left to people for 20 s first. Three losses of
  control of one kind in a level: that kind is left alone. Rockets by the gun's own axes (GunOf seat 0). Guests without a gun are set down 35-65 m before the goal.
- Boats (Steer): rays for water (0x18 stops at it, 0x1A goes through), 13 headings every 0.35 s, ashore within 85 m of the goal. Three per side, only when it helps (GoesByWater).
- Falling faster than 9 m/s: parachute (action 17).

## 23 Dec, 14:39: map packs as DLC (WRITTEN, syntax-checked, NOT built, NOT run)
- For the maps of C:\Users\krist\Desktop\Battlefield Map Conversion Tool (BF1943 and BFBC1 maps, 10). Installed on the Game files page like DLC (folder or zip of pack_loose/pack_dlc),
  kept in Games\bfbc2\maps\<pack>\{pack.json, levels\<MAP>}, NOT in dlc: the game's own content and PS Restored's side know nothing of it. Format: src/bfbc2_map_packs.h.
- How the game finds them: Default.xex sub_82011400(record, path, launcher, mode, 1) reads a package.mft; mode 2 is the running package's, whose BundleSource/BundleTarget lines count
  (82011088 -> 82010FD8: hash lists that grow, at most 16 targets a source). The hook in main.cpp reads GAME:\map_packs.mft (cache\bfbc2_map_packs) with mode 2 after it. "game:" is
  /data/dist/xenon/, linked to the pack's files. Targets as Oasis has them: own, package:levels/mp2_common, game:levels/mp_common ("base": "none": own only).
- Launcher/lib/dlc.js has the same rules (tried with a small made-up pack in node). A file "off" in a pack switches it off. Host page: from map_packs::Maps() through InstalledLevels.
- NOT the link's: the converted levels have no shaders. Oasis has Levels/BC1_Oasis_CQ/shaders.dbx and Shaders/Single.res (9 MB) in its level bundle, all its materials' programs; the tool drops
  the 1.0 database (version 117, the game wants 120) and writes none. The level bundle also lacks the _description.dbx that Oasis has in both level and loader. Expect a crash or no ground
  until the tool makes these.

## 23 Dec, 16:10: first test of Wake Island crashed while loading; converted data fixed

Log 054: access violation in TU6 82BBAA80 <- 82FDA3F8 (reads a `Wave` resource): BF1943's sound files have the 1.0 layout.
Every other resource type was then compared between files both games ship. Fixed in the **Map Conversion Tool**
(`bfconvert/payloads.py`, `waves.py`, `havok.py`, `shader_merge.py`, `bc2_content.py`; rules are at the top of each file):

- `Wave`: other header, XMA frames laid out again (one packet a block). 426 sounds come out equal to BC2's own files.
- `HavokPhysicsData`: Havok 4.6.1 -> 5.5.0. Field offsets are from the hkClass tables in both programs.
- `RigidMeshSet` (+1 byte a LOD), `TerrainHeightfield` (+4 bytes at 0x28), `WeatherSystem` (0x46 -> 0x48).
- What BC2 ships itself (soldiers, weapons, vehicles, animations, effects, sounds, AI, teams) is no longer replaced by the
  1.0 version: 1579 references of BC2's kits led nowhere before, none now. Vehicle entries use BC2's input maps.
- The level's shader database also gets BC2's programs for soldiers, weapons, vehicles and effects (from Oasis).

In the recomp (not built yet):

- `bfbc2_map_packs.cpp/.h`, `bfbc2_install.cpp`, `Launcher/lib/dlc.js`: a pack can have `streaming_sounds-00.fbrb` (ambience,
  music). It is added as one more BundleTarget of the game's own streaming_sounds-00.fbrb.
- `bfbc2_starter.cpp`: start page button "Add a map pack (folder)".
- `bfbc2_pc_pages.cpp`: host page filters "Battlefield 1943" and "Bad Company 1".

Not tested in the game. Aeroplanes (Corsair, Zero) have no pilot seat: their entry type has no counterpart in BC2.

16:30, second test (log 056): "Disc Read Error" while loading: `levels/<map>/vo/en-00.fbrb` was not in the packs' bundle list.
`bfbc2_map_packs.cpp` now lists the voice bundles of all 7 languages with the targets Oasis has (mp2_common, mp_common). The list
then has the same 11 bundles for a map as the official one. Not built yet; the pack itself did not change.

## 23 Dec, 18:30: third test (logs 058, 059) ran out of memory; Map Conversion Tool only, no recomp change

- Cause: a converted map kept all of mp_common + mp2_common beside its own files: 684 MB, 476 MB of it textures, meshes and sounds. The console's memory for those is 512 MB: a texture of
  720 KB got none and the copy went to address 0. Official maps switch off 5000-7000 shared files with "deleted" entries.
- Fixed: `cook.py` + `rules/bc2_core.json`: only what the map reaches and what every official map has. Now 280-370 MB (official 290-352).
- Also new in the converter: match rules from Oasis (1943 = Conquest, Bad Company = Rush), teams, spawns, flags/crates, announcements (`gamemode.py`); vehicle seats, animations and input,
  pilot seats of the aeroplanes, bomber of the air raid (`tidy.py`); particles (`emitters.py`, `atlas.py`); hits, steps and damage on 1.0 materials (`materials.py`); sound wiring (`soundgraph.py`).
- Checked by reading the files as the game stacks them: no missing instance, no missing texture of a material, no missing streamed sound; 23 unit tests pass. NOT run in the game.
- To test: add `output\pack_loose` again on Game files, restart the game. No build.
- Not ported: 1943's own soldiers and hand weapons, radar dish, repair stations, jeep radio and horn.

## 23 Dec, 20:00: 1943's soldiers and weapons in the converted maps; Wake Island hung on the loading page (recomp syntax-checked, NOT built, NOT run)

- Hang (log 061): the terrain names two undergrowth meshes that were not in the pack. The first request fails and leaves the resource marked as "not loaded yet"; the second one waits for that mark for ever
  (sub_82BA54B0, flag 0x20 at +0x25). The converter took models from 1943's shared archive without their data. Fixed for all maps, and its validator now reports it. Bad Company's maps lacked the wall
  materials of the houses (`*_matmaskmesh_lod0_data`) for the same reason.
- Converter: soldiers, kits, 17 hand weapons, engine sounds, radio (D-pad left, key 3), radar dish, flags, repair stations; the MEC's uniforms on Final Ignition. See its README, 16 and 17. No horn.
- Recomp: `bfbc2_map_packs.*`, `bfbc2_install.cpp`, `Launcher/lib/dlc.js`: a pack can have `async/weapon/bf1943_*-00.fbrb`; they are linked beside the game's own and listed in map_packs.mft.
  `bfbc2_pack_weapons.h`: names and pictures for weapons that the game's list (menu/shared_config) does not know. `bfbc2_bots.cpp`: bots know those weapons' use (rocket, launcher, C4, repair).
- To test: build BC2, add `output\pack_loose` again on Game files, restart the game.
- Open: Kristian reports missing pieces of ground on Bad Company maps. The terrain's files are complete and laid out as Oasis'; a picture of the place is needed.

## 23 Dec, 21:05: Wake Island crash and invisible weapon, other pictures under BFBC2's names, weapon pictures (recomp syntax-checked, NOT built, NOT run)

- Crash while loading (log 064, sub_82D14918 reads the Mesh of a StaticModelEntityData, null + 0x39): 1943 keeps the payload of
  a few meshes in the level's archive and their description in levels-common. The converter took what it had by name only and
  missed the other half (trenches/straight_18m, cliff_01, cliff_02, fill_tree, godray02). `importer.py` `lacks()`; the validator
  now has an error for an object whose model is in no bundle. The user confirmed at 20:46 that Wake Island loads.
- Hands without a weapon (first kit, M1 Garand): m1garand_mesh was in the level (1943's) AND in BFBC2's async/weapon/m1garand
  bundle. No official level has anything a weapon bundle has. `BFBC2Base.with_weapons`, `kits.LENT`. Likely, not confirmed.
- Textures of the same name but another picture (edgemodels_occlusion = the edges of broken walls, watertile_t01_c = Wake's
  water, normal maps in another format): the level's own programs now use the source's under another name of the same length
  (`shader_merge.rename_textures`). Possible reason for the "number texture" on breaking walls and the too blue water; not confirmed.
- Air raid bomb gets the trail of the fighters' bombs, Coral Sea's 24 road decals without a spline are off, minimap editor lists empty.
- Weapon pictures: `pictures.py` draws 1943's weapons from their models; they are in async/weapon/bf1943_pictures-00.fbrb (stored
  uncompressed, installed with the weapon bundles, not in the game's list). Recomp: `Pack.pictures`, `pack_weapons::Picture`.
  Blades and grenades have ids of their own now (US_LongKnife, Shingunto, US_Bayonet, JAP_Bayonet, US_Pineapple, JAP_Type97).
- Open: voices (Japanese, MEC), jeep horn, missing ground pieces on the BFBC1 maps (terrain files are complete; needs a screenshot).

## 23 Dec, 22:00: voices, jeep horn, ground on the BFBC1 maps (recomp: one line in bfbc2_bots.cpp, syntax-checked, NOT built; nothing run)

- Voices (converter `voices.py`): the Japanese and MEC kits had the Russian voice lists. Copies of those lists now have the lines of
  `voai_jp_*` (18 shouts, all that BFBC2 has in Japanese) and `VOMP_MEC*`; calls without a line of their own are silent.
- Horn (converter `horns.py`): BFBC2 has no horn component. On the two jeeps (Willys, Kurogane) the horn is a weapon of the
  driver's seat: fire button, a copy of the jeep's own gun with the horn's sound, no damage, no effects. Bots do not use it (`GunOf`).
- To test: build BC2, add `output\pack_loose` again on Game files, restart the game.

## 23 Dec, 22:35: Kristian's tests of 21:45-22:06 (logs 069, 070) (renderer and bots syntax-checked, NOT built; nothing run)

Renderer (`third_party/native_x_renderer/src`):
- **Gray patches / missing ground (1943 and BFBC1 maps)**: `pipelines.cpp` `Ready`. A pixel shader with more than 16 samplers gives its pipeline a
  layout of its own (D131), and there the vertex shader's textures were looked for under the translator's names only; they have the places'
  names. The ground's height map was not set, so those tiles were flat, at height 0. BFBC2's own ground never has more than 16.
- **Iwo Jima stands still** (cause NOT found): a luminance read back that the GPU never finished; each later signal waited 2 s for it.
  `WaitLuminanceReadBacks` now waits for one only once, and the warning says how far the GPU is. If it happens again: that line first.
Converter:
- **Long guns invisible, soldiers deformed**: meshes got BFBC2's bone numbers after their mesh sets, which are how it knows them, so never
  (40 meshes on Wake, 13 on Final Ignition). Sets are last now.
- **Green/purple reflections and water**: skies without a mask had `PcbmMultiplyAddAlpha`; all of BFBC2's MP maps without one have `PcbmAdd`.
  Fits the data, seen by nobody yet.
- **Letters on breaking walls and windows**: the debug font. BFBC2's depth programs have only the textures they read, from place 0 on; 1.0's had
  the cut-out's mask in place 3-6 (`shader_merge.compact_depth_programs`).
- **Coral Sea, one team dies at the start**: combat areas had Team1/UseTeamRestriction from a Rush level; neutral now, on all maps.
- **Death camera under the map**: the donor's camera places; now the source's view (`gamemode._flow`).
- 20 sounds from 1943's `async/ondemand_sounds` (shells) that the log missed.
- To test: build BC2 (renderer changed), add `output\pack_loose` again on Game files, restart.

## 23 Dec, late: Kristian's test of 22:45 (log 072): sky, water/gun colours, Coral Sea, small maps (Map Conversion Tool only; no recomp or renderer change, nothing run)
- **Sky gray, water and guns green/purple: one cause.** The game draws the sky dome with the vertex layout that the level's shader database gives under the name "Environment" (0x833C6390, lookup 0x24). The merge kept the 1.0 game's layout there (363f9859) while the programs are BFBC2's (layout fc3e8b21): 0 of 8 programs fit, so the dome was never drawn, neither in the picture nor in the live reflection cube, which kept what was in memory. All ten maps had it. Now BFBC2's layout wins for every name that is not a mesh (`shader_merge.merge`); 8 of 8 fit in all maps, no other engine name lacks a program.
- PcbmAdd was a wrong guess; it stays for skies without a cloud picture (their Trancparency is 0).
- Ascension, End of the Line and Over and Out had moving volumetric clouds: they get mp_004's or mp_007's cloud picture with its mask, as strong as their own sky is bright (`tidy._bc1_clouds`).
- **Small maps of BFBC1**: the converter used the loading screen's map picture. `minimap.py` draws the 2048 m picture from the old map's models (houses, roads, trees) and ground picture. u = 0.5 - x/2048, v = 0.5 - z/2048, checked with spawns of mp_004 and Wake Island.
- **Coral Sea**: 1.0 has four combat areas (two on each carrier) and 3 s to return; every BFBC2 level has one. Now one area just inside the surrounding one, 10 s (`tidy._one_area`). That BFBC2 takes a soldier in one of several as outside is concluded from the log and this difference, not read in the code.


## 27 Dec: BF3 maps, green sea, flicker, invisible soldiers (recomp syntax-checked, NOT built; nothing run)

Recomp:
- `src/main.cpp`: `Occlusion.Enable false` in `GameGraphicsSettingsDirectives`. The occlusion picture belongs to a tick's camera, the drawn view lies between ticks, so things at the edge were hidden for a frame. Costs some FPS. The log shows no skipped draws, so it is not the shaders.
- `src/bfbc2_pc_pages.cpp` (`kKinds`) and `src/bfbc2_map_packs.cpp` (`NameOf`): filter "Battlefield 3" in Host game.
- `src/bfbc2_effects_tick.cpp`: ChatGPT's reader hook removed. `src/bfbc2_bots.cpp` and `config/dlc/83201ac8.toml`: vehicle health and carrier boats.

Map Conversion Tool (both packs must be installed again):
- BF3: see its `docs/BF3.md`. The main fault was that every object was written to one spot.
- 1943 sea maps: the sea is drawn as a lake with 1943's own shader; `shader_merge.replace_lakes` gives it BC2's lake shader from Oasis.
- Invisible soldiers: some MEC and Russian parts came from BC2's campaign library, whose lower detail levels have no shader programs. `armory.py` now takes BFBC1's own parts first.

Still open: shadows (109), white marks in hair (130), collision for BF3 objects.

## 28 Dec: Karkand, flicker, FPS (syntax-checked, NOT built or run by Claude)
- `src/bfbc2_occlusion.cpp`: crash on Onslaught Valparaiso (log 144). The job for broken walls' edges tests against the occlusion picture whenever its own setting says so, also with no picture (address 0). Now: no picture, nothing hidden.
- `src/bfbc2_big_maps.cpp`: size limits. +0x70 of an object is the part of the picture below which it is left out, only for the player's own view. Objects that never move (sub_831F8740) and those that name no size are kept twice as long. Small far objects cast no shadow (`ShadowTooSmall`): the game has no limit for that.
- `draw.cpp`: the sky is a dome of 0.9 of the view distance (vertex programs of EnvironmentMain), so it covered far hills and trees. Only two of its pixel programs were drawn behind everything (Arica, Atacama); now all are. Whether that is the whole flicker is NOT proven.
- F8 profile: now by function, and what the other threads do while the main thread waits. It also turns on `native_x_renderer.gap_log`: `[nxr-gaps]` names draws that a single frame lacks. None there but a visible flicker: look at the drawing, not at what the game leaves out.
- Log 145 (Karkand, 77 FPS): main thread about 60 % in the job search, called from sub_82D1E8B8, sub_82C093E8 and sub_82C09E00 (waits); renderer 6.7 ms a frame; GPU 1.9 ms.
- BF3 maps: BF3's `<terrain>.visual` names the plants and stones of each ground layer (`ground.scattered`); see `ground.tend` in the Map Conversion Tool. Trees scattered that way (Kharg layer 2, Damavand layer 8) are still missing.
- **Log 146, two profiles**: 39 % of the main thread waits for the drawing (its job stood still at the renderer's queue: 4096 commands, 11000 draws a frame; now `CommandQueue::kSlots` 16384), 28 % for the search for visible objects. `src/bfbc2_cull.cpp`: that search (sub_833A7B80) native; with gap_log on it also logs `[Cull]` objects missing for one search and why. Next for FPS: leave out what houses hide (converted maps have no occluders).
- **Rush bots**: `All(kInteractionClass)` was always empty, since GameInteractionEntity says it is in no class list (virtual +0x3C). Bots took the two bases for flags and stood there. `bfbc2_bots.cpp` now notes these entities as they come and go (sub_831FC1C8, sub_831F7150). `[Bots] Rush active` must be in the log now. Rockets and launchers aim ahead of a moving vehicle, and are also used while a flag is held.
- Converter, `modes.place_rush`: vehicles that wait more than 60 m behind the soldiers' places are put next to them; several spawners of a base use different places.
- **Log 147 (77-83 FPS, no build or run by Claude after it)**: Object distance did nothing: nearly all map objects name no size (-1), which means WorldRender.MinScreenArea (Game.cfg: 0.015), and the code took -1 for "never left out". Now:
  - `bfbc2_big_maps.cpp`: -1 follows Object distance (setting now `bfbc2_object_range`, 0.5 to 2, so that a value chosen while it did nothing is forgotten). The shadow rule now applies to these objects too (smaller than 0.04 of the distance casts none). A first try to read the mesh in `sub_82CE5EA0` crashed (log 149: those classes have no mesh at +0xF4) and is gone.
  - Map Converter, the real reason for -1: a RigidMeshSet (`.res`) names its LOD settings, and the game looks them up by that name, not by the DBX reference. `build_rigid_mesh_set` always wrote DefaultMeshLodSettings (-1). Now it names Battlefield 3's (`bf3lodsettings_*`, at least 0.015). Reckoned for Karkand: 20 to 28 % fewer draws in view. Needs new conversions of all BF3 maps. `sub_82CEB528` has a guard in case the settings are not found.
  - `guest_memory.cpp` CheckGeometryRange: pages that were the same 60 times are looked at every fourth frame (was 20 MB hashed a frame, 2 of 10 ms).
  - `bfbc2_cull.cpp`: what is certainly too small is dropped before the game's slow function (`SizeRule`, `bfbc2_cull.h`).
  - `bfbc2_tick_blend.h` `StillThings`: 6900 objects a frame that stand still no longer go through BlendStore.
  - Flicker: size is measured on the part inside the picture, so mouse turns made objects near the limit miss single frames (550 of 1500 searches). What was seen stays 12 frames when too small, 3 frames when the view leaves it; same for the level's own trees (hooks `sub_831F7690`, `sub_831F6E98`). Whether that is all of the flicker is not known: look for `[Cull] ... missing for one search` in the next F8 profile.
  - Next for FPS: houses hiding what is behind them (converted maps bring no occluder meshes, and Occlusion.Enable is off because its picture is a tick's); the replay of recorded command buffers is one job that the main thread waits for.

## 28 Dec, 13:30: log 150 (Karkand Rush, 11 minutes, 163 FPS average; what follows is syntax-checked, NOT built or run)
- **Crash after 11 minutes**: `sub_82F5E508` asks an effect for its place that could not be made (0 in its slot, but counted as used). `src/bfbc2_effect_pool.cpp` frees such slots.
- **Flicker of the whole picture, every map**: cause NOT found. No frame of the profiles lacked all of its draws. `native_x_renderer/src/flicker.cpp` (always on, silent) goes by the game's own brightness texel: a frame whose value jumps and comes back is logged as `[nxr-flicker]` with its passes and those of the frames before and after. Nothing logged although it was seen: look after the brightness is measured (tone mapping, present).
- **Bots**: defenders did defuse once (13:27:58, armed again 13:29:18). Now they go on to a live charge past enemies, half of them guard closer (4 to 9 m), and `[Bots] Rush: a charge is live ...` says how far the defenders are. Knife: also on window panes above a sill, up to three strikes.
- **Destruction, next**: BC2 puts all pieces of a house into ONE object (PartComponentData, PartLinkData, ManyPartsDestroyedPercentage: collapse); mp_001 has 15649 parts in 2117 objects. The converter makes an object of each piece and stops at 4000, so trees, bushes, concrete and decor stay whole. Formats decoded:
  - `_havok.res` head: u32 parts, u32 parts, name hash each, u32 parts, 6 floats each, u16 0, u8 how many different materials, u8 the highest of them, and when there is more than one a u8 for each part; then u32 1, u32 materials, their hashes. A mesh subpart belongs to the part in its row's word 8; body h of small objects is a `hkpListShape` of one convex shape for each part (word 2 of it the part).
  - `RigidMeshSet` for several parts, after a LOD's box and data size: the parts (hash, "lod0|name", box, 12 floats), then 32 bytes for each subset, a bit for each part in it, then a text (billboard shader; the "extra zero byte").
  - Open: how a vertex names its part (vertex element and the shader programs for it).

## 28 Dec, afternoon: log 151, houses of parts, glass, 1943 sea (syntax-checked and checked in memory, NOT built or run by Claude)
- **Flicker (confirmed fixed by Kristian)**: a kReplay call that ran into a new command-buffer segment lost its recorded draws (180-206 a frame). `StateTracker::Enter` replays them now (`ExpectReplay`). The detector (`flicker.*`) and the `gap_log` setting are gone; the two files lie in `_to_delete`.
- **Crash after a while (logs 150, 151, sub_82F5E508)**: a particle whose Havok body is not in the level's `EmitterSystem.dbx` made the game read past its list. `bfbc2_effect_pool.cpp` lets it fly without a body; the converter now lists them all (`emitters.list_bodies`, for BF3, 1943 and BC1 maps).
- **BF3 objects break in parts**: one BC2 composite mesh each (MeshData type 2, `CompositeMeshSet`; formats in `bf3/bc2_mesh.py`). Rule of BC2 (sub_82E4BBF0): a part whose top state has 100000 health or more is the ruin; when more of the walls are gone than `DestroyRuinPartPercentage`, the house falls (sub_82E39DA8). `Network.MaxGhostCount` is 8192 (GameSettings.cfg): `breakup.MOST` = 6100.
- **Glass on BF3 maps** had the cockpits' glass, which cannot be seen on a window. Now `Shaders/BF3/WindowGlass`: the pixel programs of House_07_12x12's glass with the cockpit's vertex programs (`MaterialLibrary._with_glass`).
- **1943 sea** (the green spot has another cause, see "evening" below): back to 1943's own programs. Some green came from point lights: 1943's program knows no `pointLightRadius0`, and yellow light on blue water is green (calculated with the program itself). `shader_merge.unlit_lakes` gives the sea the program without a light. Not confirmed in the game yet.

## 28 Dec, evening: logs 154, 156, 157 (syntax-checked, small checks in memory, NOT built or run by Claude)
- **Karkand Conquest ended right after loading (log 157, sub_82F0E780)**: the flags and flag poles had no shader programs. All BF3 levels are built on `bc1_oasis_gr`, a Rush level, which has none; two poles in sight are drawn together (sub_82EE04B0) and the game reads the draw that was never made (mesh part +76, made by sub_82EE8F40 only when the program is found). `gameplay.MORE_SHADERS` now also lends from `bc1_oasis_cq` (flags, poles, mine sign, Cobra, jet ski, mounts) and the beech splinters from `bc1_harvest_day_gr`. `convert._check_programs` lists meshes without programs in the conversion's statistics and warns.
- **Karkand Rush ended after 50 s (log 156, sub_82E0CE78)**: a soldier's contact with a part of a body led to something that is no object. A body's list of what its parts belong to: +100/+108 (movable, sub_832A8BD8) or +72/+76 (fixed, sub_832A71D8); neither look-up checks anything. WHY the entry was bad is not known. `bfbc2_map_guards.cpp` takes such a part for the body itself, which is what the game puts there for parts of nothing in particular, and logs `[Maps] part ...` with the numbers.
- **Coral Sea ended at the first spawn (log 154, sub_82CCFBD8)**: a sound area of a single point; guarded in `bfbc2_map_guards.cpp`, which also skips pieces without a program.
- **Ascension stood still for seconds (log 157, 15:41)**: `scene_pipeline_wait_ms` was -1, so each new thing's program was waited for, one after the other: 4.4 s in one frame when the next part of the Rush map came into view. Now 8 ms a frame; what is not ready shows up a moment later.
- **Green spot on the 1943 maps: NOT solved.** The point-light explanation above was not the cause of the spot. It is also on the gun, at a fixed direction near the horizon, as large as one texel of a small level of the live reflection cube (128x128, eight levels; softened by the game in sub_82F0C6A8). The programs that draw the sky into the cube give no green with the maps' values. `LogCube` in `renderer.cpp` writes the least and most of every level and face once for each cube (`[nxr-cube]`): read it in the next log of a 1943 map, then fix and remove it.
- **Kits**: every class of Bad Company 1 and 1943 now has a weapon at 1 (pistol, or the tracer dart gun), a blade and grenades; BC1 also ammo box (assault), AT mines (demolition), C4 (recon, specialist), motion sensor (specialist). `kits.KITS`, `kits._BC1_FILL`.

## 28 Dec, night: Battlefield 3's weapons, weapon sets on every map (syntax-checked, made in memory, NOT built or run by Claude)
- **Map Conversion Tool, `bfconvert/bf3/weapons.py`**: 58 weapons and four classes a side from the BF3 disc (level XP1_001 has them all). DICE kept both games' weapons alike: metres, one bone a part, parts apart in the model, and a list of transforms that joins them (BF3 `Mesh3pTransforms`, BC2 `CutsceneWeaponTransforms`). M416, M9, AEK-971, AN-94, SV98, MP443, Type 88 and others lie on BC2's to the millimetre.
  - Each weapon is a copy of a BC2 weapon of its kind (`LIKE`, `WEAPONS`): BC2's animations, sounds and damage; BF3's model, texture, rate of fire and magazine. Trigger on trigger, then `lift` brings the sights to the height the aiming animation looks along. A part goes to the bone of BC2's part with the same job. A weapon whose sights are off when aiming: change its `lift`; whose part flies about: `still`, or the numbers in `LIKE`.
  - Drawn with the Thompson's programs (one texture, in every level's database); the copies with BF3's textures are in `BF3_Weapons/Shaders/Single.res` inside the armory file. `bfbc2_armory.cpp` (`kArmoryPrograms`) merges that into the level's database.
  - Textures 512, made 1.9 times as bright (`_LIGHT`): BF3 paints weapons half as bright as BC2. Everybody has them from the start (`_FREE`: they stand on an unlock that needs no rank).
  - Left out: Javelin, Stinger, Igla (BC2 has no weapon that locks on), BF3's own attachments, sounds and gadgets.
- **Sets**: `armory.SETS` has `bf3`; `all` ends with BF3's four classes (24 kits; 20 without the disc). `armory.VERSION` must go up when a change should reach sets that are made already (`output/armory`).
- **They come by themselves now**: `bf3-convert` and `package` make the sets once (`cli._made_armory`) and put them, with `async/weapon/bf3_*`, beside the maps. Before, somebody had to run `bfconvert armory` first, so no installed pack had them.
- **Recomp**: set number 6 `bf3` (`bfbc2_kits.h`), names and pictures in `bfbc2_pack_weapons.h` (`FindBf3`, same table as the tool's), Host game "Battlefield 3". The newest armory file of all packs is used.

## 28 December, later: every DLC with its own weapons

BFBC2 is the one game; Bad Company 1, Battlefield 1943 and Battlefield 3 are DLCs of it (Vietnam comes with Update 3).

- **Packs.** Each pack has only its own set and `bc2-00.fbrb` (the teams, 13 KB). Building one reads no other DLC's files. The stamp that `package` looked for was gone since the BF3 weapons, so it made every set again for each pack; now each DLC has its own `armory.json` in the converter's `output/armory/<game>`.
- **All of them** (`bfbc2_armory.cpp`, `AllArmoryFiles`): the overlay reads one armory file per installed DLC instead of `all-00.fbrb`. Compared byte for byte: the single sets together are what `all` was, except the teams' kit lists, which `ExpandAllTeamKits` now joins from the DLCs' own team documents (so Bad Company's MEC army stays MEC). Order as before: BC2 8, BC1 5, 1943 3, Vietnam 4, BF3 4; DLCs that are not installed are left out. A set counts only when a map of its game is installed too, because its shaders come from there. Old overlays are not reused (logic number 22 for `all`; the other sets keep theirs).
- **Kit rows** (`bfbc2_kits.h`, `RowOfAll`): each combination has another number of kits, so the number tells which row is whose. 20 and 24 give what they gave.
- **Joining.** The LAN/beacon answer has a new field `wc=<DLCs>.<hash of the documents>`. Who joins makes exactly the host's set (`armory::Limit`), also when he has more DLCs, and is told when he lacks one or has another version. Nothing of PS Restored changed: its servers are joined with the map's own weapons as always.
- **Not covered**: a match found only on a master server's list, whose beacon does not answer, says nothing about its weapons (as before).

## 28 December, 18:51: Strike at Karkand (Rush) with the weapons of every DLC crashed (log 158)

- **Cause**: the console's 512 MB were full when the match began (first level with all four DLCs' weapons: 448 MB of files; 428 had gone well). The shadow maps and the objects' command buffers got no memory: read of 0x4 in sub_82B628D0.
- **Fixed** in `bfbc2_graphics_memory.cpp` (new): the game's general allocator takes physical blocks first and falls back to VirtualAlloc when there are none (sub_82B75AD0, its own code). Its physical blocks now end at 416 MB in use, so the last 96 MB are for textures, shadow maps and streamed weapons. XMA data from ordinary memory is copied to a physical block for the decoder (sub_8322F1F0). `[Memory]` in the log says when it switched.
- **BF3 weapons were not installed**: the launcher (`Launcher/lib/dlc.js`) took only `bf1943_` and `bfbc1_` bundles from a pack ("23 maps, 0 weapons" in the log). It takes `bf3_` too now; the pack has to be installed again.
- Known waste, not needed for this: a BF3 map's shader database still has some 660 materials of objects of its donor map (about 2.5 MB), and the terrain's materials keep Oasis' ground textures (about 4 MB).

## 28 December, 19:33: Karkand Rush with all weapons loads and plays; crash after six minutes (log 160)

- The memory switch came at 415 MB; no failed allocations. All 59 BF3 bundles are installed.
- **Crash after six minutes**: a bullet hit a part of a body whose material number was 0xFFFFFF; sub_832ACA08 looked that up in the body's table without a check. Both look-ups of a part's material (sub_832ACA08, sub_832ABC88) are guarded in `bfbc2_map_guards.cpp` now and give the usual material; `[Maps] part ... has no material` in the log names the body, to find out which object of the map it is.
- **Weapons twice in the list**: BFBC2 lists what a class starts with by itself (its own kits leave it out of WeaponUnlocks); the BF3 classes named it there too. Fixed in the converter's `bf3/weapons.py`; the BF3 pack has to be built again.
- **Bots** took BF3 weapons already. Their classes now mostly take their own rifles instead of the submachine guns that everybody has, and may keep the starting weapon.
- BF3's classes still wear BFBC2's soldiers; BF3's own characters are not converted.

## 28 Dec, 19:46: Valparaiso Onslaught crash, sights of BF3's weapons, kit texts (syntax-checked, NOT built or run by Claude)
- **Crash on ONS_MP_002 with all weapons** (log 162): `sub_82EDE040` drew a mesh in a look (variation) that is not there and read address 0. The mesh object has its looks at +80 (20 bytes each, list at +4) and their number at +78; what is drawn names the look at +9. `bfbc2_map_guards.cpp` (`Look`, `Draw`) checks it for `sub_82EDE040`, `sub_82EDDE78`, `sub_82EE1328` and `sub_82EDE338`: first look instead, or not drawn. Which mesh it was is not known; the log now names it: `[Maps] the mesh '...' has no look N`.
- **BF3 weapons shot above their sights** (AKS-74U 2.5 mm low over 0.6 m): `lift` of 23 weapons measured again, now on the tip of the front sight against that of the BC2 weapon whose aiming animation they use. The muzzle flash also follows the height of the barrel now (`_muzzle`, `_firing`), before only its length. BF3's weapons have to be made again (not the maps).
- **Kit page**: keys inside the list of what a class carries (ABBR_Defib, ABBR_DTN-4) become words (`FieldText`); BF3's classes have their own descriptions (`kits::DescriptionKey`).
- **Green water**: Coral Sea is right, Wake Island is not. `LogCube` never wrote anything because the cube is drawn only a few times after loading; it now reads it 120 frames after the last time. Difference in the maps' weather: Coral Sea has sun `Gain` 0, no cloud layer and `HorizontalCoefficients` 0; Wake (`sunny_day`) 1.6, clouds, and G -0.241 / B 0.052.

## 28 Dec, 21:32: green on Wake, orange stars and static on Sharqi (syntax-checked, NOT built or run by Claude)
- **Green on Wake Island: measured** (log 164, `[nxr-cube]`): in the live reflection cube only the last host column and row of the faces hold -32 for red and blue and up to 16 for green. At render scale 2 the faces are drawn half a guest pixel short, so those pixels keep what the EDRAM held before; the smaller levels spread it into the spot. `Blitter::Options::cube_edge` (`blit.cpp` `kColorBody`, set in `renderer.cpp`) takes them from the column and row before, and no colour of a cube is below 0. If the next log still has values below 0 or above ~2 in a 1943 cube, the cause is another one; else remove `LogCube`.
- **Orange stars on Sharqi Peninsula**: BF3's `lightcone_on_mesh`, the cone of light below a wall lamp, drawn solid. `convert.py` `_ONLY_LIGHT` leaves out all models that are only light, glare, haze or far smoke (cones, sunbeams, lens flares, light planes, clouds, smoke). Those maps must be converted again.
- **Static on Sharqi**: cause not proven. At 21:32:30 the game's own mix began to hold samples that are no numbers, as in logs 128, 152, 160 and 161 (always maps or weapons of other games). `bfbc2_sound_guards.cpp` checks volumes, pitches, filters and effect settings on their way into XAudio2 and logs who sent a bad one (`[Audio] a sound asks for ... (from X)`). Setting `apu.peak_limit` 8 silences what is far too loud. Not excluded: the XMA copies in `bfbc2_graphics_memory.cpp`.

## 28 Dec, 21:52: the static on Sharqi (converter; NOT run by Claude)
- The game mixes its world sounds with EA's `rw::audio::core`, not with XAudio2 (that is only the way out): `bfbc2_sound_guards.cpp` sees little of it.
- **Found in the data**: `modes.place_rush` moved every `AreaGeometryEntityData` within 45 m of a donor M-COM station with it, or dropped it with a base the map has not. Those are also the points of the rings in which ambient sounds live. On the rush of MP_007, MP_012, XP1_002, XP1_003, XP1_004 and XP5_002 `bc1_oasis_ambient_area_village_water_01` lost its outer ring (`OuterGeometry` empty) while its inner one was stretched across the match. Karkand (four bases) kept it. How the game computes the fade without it was not found in the code; the match with the map that has static is the evidence.
- **Fix**: `gameplay.one_ambience`: one ambience (`bc1_oasis_ambient_area_base_01`) with two rings of 3 km around the whole map, for all modes; the donor's other fourteen go. The rush maps must be converted again.

## 29 Dec, 06:37: weapon keys and native vehicle aim (not built, not tested)

`bfbc2_vehicle_input.cpp`:

- Numbers choose a weapon (`ChooseWeapon`). The game evaluates `DefaultWeaponSwitching` in `sub_82CB0298` (called by
  `sub_82CB3BA0(switcher, input, may switch)`): rising edge only, forgotten while running or firing and for
  `SwitchToGadgetCooldownTime` (1 s) after a gadget. The keys now read the soldier's switcher (soldier +588: +332 place,
  +344 cooldown; list +608) and press the action until the weapon is in the hands. The cooldown is cleared only where
  this machine runs the match (`UiBridge::hosting`).
- Turrets (`Turn`, `Curve`): the pad's `InputCurveData` (`sub_82CD9678`, client and server) and `ChildRotationBodyData`
  (`sub_82C68E60`, step `sub_832CD500`) are read from the seat's own data and undone, so one mouse count is
  0.07 degrees x foot sensitivity x vehicle sensitivity, up to the vehicle's own acceleration and speed. Only the input
  that is sent changes, nothing in the vehicle. Defaults of the two sliders are 1.0 now.
- Helicopters and UAVs keep the spring stick. A seat whose turret the game does not describe that way keeps the old path.
- Log: `[NativeInput] seat curve: ...` and `[NativeInput] input N turns a part of the vehicle at up to ...`.

## 29 Dec, 11:42: sound gone, stairs (not built, not tested)

- The BF3 pack in the test install was converted 28 Dec 18:44-19:24 UTC, before the converter's fixes of 20:59
  (`_ONLY_LIGHT`, `one_ambience`): it still has `334_lightcone_on_mesh` and 15 sound areas. It has to be converted again.
- Sound (`bfbc2_sound_guards.cpp`): the mix gets no numbers inside `rw::audio::core`, before XAudio2 (none of the guards
  there ever fired). Every plug-in of that library (records from 0x8363D808: process, name, size, create) is now looked at:
  its float settings before (`+16`: kind 0x7FF7FFF1, value), its samples after (mixer `+28`); what is no sound is emptied
  and the plug-in's memory cleared. Log: `[Audio] <plug-in> makes samples that are no sound` / `is given no number`.
  The first such line names where it comes from. Affects every map, campaign not (GameDlc only).
- Bots (`bfbc2_bots.cpp`, `Approach`): 21 m around each Rush station are surveyed from the station outwards in 60 cm
  places with the game's rays (stairs, doors, headroom); every place knows the next one. Coarse map only as far as the edge.
  Log: `[Bots] the way to the station at ...: N places from .. to .. m, K of them to the outside`. K = 0: no way on foot.
- Confirmed by the user: AKS-74U, Wake Island water, Valparaiso Onslaught.

## 29 Dec, 12:03: flamethrower, falling houses, glass, terrain wall, LMG sights (not built, not converted, not tested)

- Sound confirmed fixed (log 167: `Pan2D1`). Orange cones: gone in the level converted 10:55 UTC, but the installed pack
  came from `output/packages/bf3-dlc` of the evening before. `gui/main.js` now rebuilds built packs after converting.
- Flamethrower damage (`bfbc2_armory.cpp`): Vietnam's levels know five materials that no other map's `Materials_Xenon`
  has (FireBullets, Small_explosion_fire, Bullet_Vietnam_Sniper, SoldierBody/Head_Vietnam). Unknown = Default. The "all"
  and "vietnam" overlays now give them names of the map (MedKit, Bullet, SoldierBody/Head). Vietnam's maps are untouched.
  Overlay versions 23 / 22. Log: `[Armory] <level>: N of Vietnam's own materials ...`.
- Flame at the muzzle (`bfbc2_fov.cpp`, TU6 only): sub_82DEDC28 has the ratio of the picture's and the weapon's field of
  view for first-person effects, from the game's own 55 degrees; now times how much wider the picture is
  (`g_aim_motion.wider`). sub_82D00248 (client bullet: real start, shown start) moves the own bullets' shown start likewise.
- Falling houses (converter `bf3/breakup.py`, `bc2_mesh._blast_node`): the small blasts had 15 damage as
  `Rocket_explosion`, which does nothing to walls, wood and metal below 80-100 (`DamageProtectionThreshold`), so only
  glass went. Now `MissileHeavy` (threshold 2): 6 from a wall, 50 from a house; decor has 5 health, large pieces 45.
  Crates, tarps, lamps etc. in a house that can fall become `_in` copies with that health. Sharqi: 622 left in the air -> 13.
- Glass (`bf3/bc2_materials.py`): a pane covers 2 x dirt.r^2 (linear) + mask.g + (1-N.V)^3.5; stock dirt gave 0.08. Own
  texture `Textures/BF3/Dt_WindowDirt` (stock dirt x 1.37) gives 0.35.
- Terrain (`bf3/terrain.py`): a tile and its quarter can have the same height range, chunks went to the wrong one. Now
  compared with the coarsest tile. Was wrong on XP1_003, XP1_002, MP_007, MP_017, MP_018, MP_003, XP5_003.
- LMG sights (`bf3/weapons.py`): new `tilt`; M249, PKP, M240B, M60E4, Type 88, MG36, L85A2.
- Open: two trees on Sharqi glow yellow (parktree, all of one kind and size, cause not found).
