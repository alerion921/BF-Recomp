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
