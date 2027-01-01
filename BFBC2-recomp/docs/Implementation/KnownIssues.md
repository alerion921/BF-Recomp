# Known issues and investigations

Last updated: 2026-11-04

This page records current issues and fixes that still need broader validation.
See [Testing](./Testing.md) for reproduction and regression-test options.

## Friendly squad movement

Previously, friendly AI could shoot and follow some scripted waypoints but
would otherwise stall. Mission 2 reproduced the problem at its opening
`Follow squad` objective. The squad received nonempty formation routes, but
navigation could not resolve the graph points needed to follow them.

The graph loader receives the radius as a byte-swapped float whose intermediate
representation is a subnormal. The SDK's scalar flush-to-zero mode erased
those bits before the byte swap, reducing all five relevant graph search radii
from 15.0 to zero. The SDK patch now preserves scalar subnormals by default.

In a traced windowed mission-2 run with the fix, the five original graphs and
one subsequently loaded graph all received radius 15.0, and valid navigation
indices were observed for all three squad members. Independent position
samples over 60-62 seconds showed net displacements of approximately 49-52
game units; the user also observed the squad move. A second run with only the
position sampler, without the navigation probes, reproduced approximately
49-52 units of advance over 30-32 seconds. Later mission sequences still need
validation. No AI behavior or navigation state is forced.

An A/B run with the legacy scalar-flush option restored all five initial
search radii to zero. No recorded search resolved both indices, and over
42-44 seconds two members remained stationary while the third moved about
4.3 units.

The earlier stall also reproduced with mouse-and-keyboard mode disabled and
with synchronous GPU memexport readback. A bounded GPU-write trace found no
overlap with monitored formation data across approximately 363,000
notifications, with one skipped event; it did not cover all memory ranges.
Changing local pathfinding, disabling server jobs, and experimenting with bad
goal rejection, trace-line fallback, and search radii did not restore movement.
The `Order.` category for some of those settings was not verified, so those
commands may have been ignored.

## Campaign timing at high frame rates

Title Update 6 runs the unlocked campaign in whole simulation ticks. The
client and local server both pass a second time interval to physics on the
last tick of a frame. Previously only the client corrected this interval:
at 300 FPS the server could pass about 3.3 ms for a 33.3 ms tick. Both now
use the simulated duration when the render interval is shorter, including
frames with multiple ticks. This does not cap rendering or change multiplayer
server timing.

`[MatchPhysics] campaign server delta` logs the first correction. The
Operation Aurora weapon handoff and cliff sequence still need confirmation
from a checkpoint before each interaction. This timing change does not
force squad movement or advance objectives.

## Intermittent mission 2 rendering defects

Mission 2 still has intermittent black viewport regions, a missing first-person
weapon body, and a corrupted XM8 collectible image. The user also reports
transparency and overall image-quality problems. A corrupted collectible and
an intact weapon, or an intact collectible and a missing weapon, have been
observed separately. The causes and any connection to the AI issue are not
established.

### ReXGlue Vulkan weapons and skinned models

The reported Vulkan defect affects first-person weapons and skinned models.
The BC2 SDK patch now follows the shared BF1943 and BC1 Vulkan vertex path.
Both the residency request and the SPIR-V load mask the guest dword address
to the physical 512 MiB backing. Previously an aliased address could make
the residency request fail and discard the whole draw. Follow-up mini
fetches reuse the last full fetch's base, offset, size and endian mode.
Individual words outside the declared range return zero, including packed
bone indices and weights. The original fetch type checks remain enabled.

BC2's Vulkan vertex shaders with dynamic float constants also use the
BF1943/BC1 scalar MAXAs/MAXAsF address range of 0 through 255. Vector MAXA
retains signed addressing. The translator checks the final constant row
after adding the instruction's base, substitutes a safe index before the
load and returns zero for an invalid row. This covers relative reads of
animation matrices without changing static constants or pixel shaders.
The affected shader instructions occur in the Onslaught cache. The cache
does not record per-draw values or prove which meshes were affected.

Visual confirmation is pending. The first remapped descriptor on the
rendering thread logs `Vulkan vertex alias`. This indicates a remapped
buffer, without identifying which model used it. A useful comparison is the
same weapon and animated squad members before and after a map change.
The patch leaves Direct3D 12 unchanged. The intermittent mission 2 symptoms
described above may have other causes.

### Earlier investigation

The current SDK patch fixes several independently verified shared-memory,
physical-alias watch, texture invalidation, vertex-buffer residency, resolve
readback, and fence defects. The corrupted collectible reproduced with an
earlier texture-watch fix, and an untraced run with the revised implementation
still had a missing weapon body. Two later untraced opening runs after the
physical-alias fix showed an intact collectible and visible weapon, but this
limited sampling does not establish a visual fix.

In a separate mission-2 comparison, disabling bindless D3D12 resources showed
magenta and green first-person weapon artifacts even with texture overrides
disabled. The corresponding default-bindless baseline did not show those
colors in the sampled frames. The cause is not established.

See [Rendering](../Rendering.md) and [handoff.md](../../handoff.md) for the
investigation and test limitations, and [Upstream notes](../UpstreamNotes.md)
for possible SDK submissions.

## ReGPU SP_02 terrain geometry and exposure (local fixes, broader validation pending)

The user observed that SP_02 heightmap terrain is not rendered under ReGPU
even though its collision remains active. Other world geometry, the
first-person weapon, and the HUD remain visible. This is a ReGPU correctness
blocker, not the ReXGlue Vulkan defect above.

The result reproduced in a three-way visual A/B on the same final
RelWithDebInfo executable:

- notified command-processor wait with `REGPU_DIRECT_DYNAMIC=1`;
- notified wait with direct dynamic disabled; and
- `REGPU_NO_CP_WAIT=1` with direct dynamic disabled, restoring the original
  command-processor polling behavior.

The sampled renderer summaries reported zero skipped draws, and the logs
contained no device removal, watchdog, or hang. Because the defect survives
both rollback switches, neither CPU optimization caused it. No game-derived
capture is committed; the user's screenshot remains test evidence only.

The baseline frame trace then isolated the terrain draw. Draw 1601 used vertex
shader `12cfdda38d68132d`, 1,536 triangle indices, and a 2048x2048 vertex
texture in slot 22 at physical address `0x0ED75000`. The fetch requested Xenos
format 24 (`k_16`), unsigned normalized data, but ReGPU did not support that
format and bound its white fallback. ReXGlue's texture mapping identifies the
native host format as `R16_UNORM`.

`patches/regpu-r16-texture.patch` adds two-byte Xenos `k_16` sizing and decode
support, preserves the data natively as `DXGI_FORMAT_R16_UNORM`, and copies it
with the existing tiling and endian handling. `REGPU_NO_R16_TEXTURES=1`
restores the old unsupported-format fallback for comparison.

In `regpu-20261104-102704-57bcc408`, the captured terrain fetch was bound as a
native 2048x2048 `16` texture instead of white and the heightfield was visible.
Flipping the rollback switch live removed the terrain; flipping it off restored
the terrain. Renderer summaries at frames 1200, 1800, and 2400 reported zero
skipped draws. This clears the identified format-24 geometry blocker.

The restored heightfield initially had a second defect: its HDR surface was
severely overexposed. Matched captures localized the difference to the terrain
pixel shader itself. ReXGlue produced approximately
`(5.485, 6.025, 7.537, 1)`, while ReGPU produced
`(21.350, 23.453, 29.336, 1)` before blending or tone mapping.

The active material's standalone Xenos `k_5_6_5` texture exposed the cause.
Xenos stores red in the low five bits, but ReGPU decoded it through a helper
whose high-bit-red interpretation is correct for BC color endpoints. The
standalone texture therefore had red and blue exchanged. The terrain shader's
sparse fetch swizzle routed that near-one blue value into a path multiplied by
four. A bounded replay with only those channels exchanged reduced the ReGPU
output to approximately `(5.337, 5.863, 7.334, 1)`, matching the ReXGlue
magnitude; the remaining difference was consistent with sub-texel UV
differences between separately captured frames.

`patches/regpu-texture-565-channel-order.patch` exchanges red and blue only
after standalone `k_5_6_5` decoding, without changing the BC endpoint helper.
`REGPU_565_R_HIGH=1` restores the former order for A/B testing. A fresh
RelWithDebInfo F12 capture from a patch-versioned shader cache shows the SP_02
heightfield and snow detail, a dark first-person weapon, and a correctly
exposed HUD at the established viewpoint. Raw array-element-44 payloads from
the default and rollback captures are exact red/blue inverses; green and alpha
are byte-identical. The rollback frame remained legible and changed scene
contrast rather than reproducing the earlier complete whiteout, so full
whiteout reproduction is capture-state dependent and is not the rollback
contract.

The investigation also found that ReGPU returned zero for Xenos
`getWeights1D` and `getWeights2D`. The generic
`patches/regpu-texture-weights.patch` implementation uses the source
coordinates, texture dimensions, instruction offsets, and Xenos rounding
offset; `REGPU_NO_TEXTURE_WEIGHTS=1` restores the old zero result. This fixes
an independent filtering semantic and was not the approximately fourfold
exposure cause. `patches/regpu-rgba32f-texture.patch` is retained as a generic
native-format improvement with `REGPU_NO_RGBA32F_TEXTURES=1`; it removed valid
fallbacks but did not change terrain exposure.

Because local translator patches can change cached shader bytecode without
changing the pinned upstream commit, the runtime cache namespace now includes
a short hash of the translation-affecting `patches/regpu-*.patch` stack. This
prevents a new translator patch set from silently reusing stale shaders. The
backward-compatible storage-format patch is excluded so it can migrate that
namespace in place. Broader levels, mips, collision, free play, and shutdown
still need validation. No game-derived capture is committed.

## ReGPU SP_02 snow-atmosphere lighting (SP_02 validated, broader routes pending)

The SP_02 snow atmosphere remained substantially bluer under ReGPU after the
terrain fixes. Matched ReGPU and ReXGlue captures localized the first
meaningful difference to the final particle emitter. The guest vertex and
pixel shaders, constants, and ReGPU translation were not the cause: replaying
ReXGlue's four vertex-fetch streams through ReGPU's translated vertex shader
produced the neutral ReXGlue-like result.

The decisive `vf93` lighting lookup was instead 131,072 zero bytes in two
ReGPU captures. Disabling direct vertex fetch still copied the same zero
guest range, ruling out stale zero-copy aliasing. ReGPU's trace then showed a
same-frame, full 256x32 RGBA32F resolve to that exact guest address:
`256 * 32 * 16` is 131,072 bytes. ReGPU kept the resolve as a host texture for
later texture fetches, but vertex fetches read guest memory, so they saw the
unchanged zero table. ReXGlue writes its equivalent resolve to guest memory.

The BFBC2 ReGPU host now requests immediate guest writeback only for full,
one-sample colour resolves with that exact size and format. The three
rotating lookup addresses remain dynamic; the policy does not hard-code
them. `REGPU_NO_GPU_VERTEX_RESOLVE_WRITEBACK=1` restores the former behavior.
An explicit upstream `REGPU_RESOLVE_WRITEBACK=WxH,...` diagnostic list takes
precedence when set.

A forward-facing F12 capture from the optimized build confirmed the static
colour correction, but not temporal stability.
The fetched table contained 6,100 nonzero finite values in `[0,1]`; all 8,192
texels replicated the scalar across RGBA and retained a zero tail, matching
the ReXGlue table's structure. The final emitter's median RGB changed from
approximately `(0.186, 0.398, 1.025)` to `(0.390, 0.516, 0.870)`, moving its
blue/red ratio from 5.51 to 2.23; matched ReXGlue samples were approximately
2.0-2.4. Terrain, weapon, HUD, and forward camera remained intact.

Longer observation exposed a separate temporal regression: localized snow
clouds flashed several times per second. A writeback-disabled A/B was stable
but blue, while `REGPU_NO_DIRECT_FETCH=1` retained both the corrected colour
and the flashing. Both runs had zero skipped draws, excluding shader
compilation and zero-copy vertex coherence.

The corrected capture then exposed the layout error before the particle draw.
The lookup update samples its previous value through a texture fetch declared
linear, although Xenos resolve destinations are tiled. ReGPU returned the
logical host resolve directly, with active scalar texels spread through rows
0-29 and columns 0-31. ReXGlue instead decoded the tiled guest bytes through
the linear fetch, spreading the corresponding input through rows 0-4 and
columns 0-255. This is an intentional memory reinterpretation that the host
resolve shortcut cannot preserve.

`patches/regpu-zzzz-resolve-fetch-layout.patch` records which resolve serial
was actually written to guest memory. When a current written resolve is later
fetched as linear data, ReGPU now rejects the logical host shortcut and uses
the normal guest-memory texture path, which honors the declared layout.
`REGPU_NO_RESOLVE_LAYOUT_FALLBACK=1` restores the former shortcut for A/B.
The focused layout test, clean patch reapplication, `regpu_linkcheck`, and
optimized game build pass.

The optimized acceptance run `run-20261104-214721-b5082ea0` used the
forward-facing SP_02 route with no rollback switches and closed normally after
1,717 presented frames. The user observed neutral snow with no localized
flashing. The local F12 capture
`snow-regpu-layout-fixed-20261104-214721-41cf2155_frame1251.rdc` confirms the
new path independently: the replicated scalar feedback has 1,546 nonzero
texels spanning columns 0-255 and rows 0-6, rather than the old logical host
image's columns 0-31 and rows 0-29. Its final emitter had 98 particles and a
median blue/red ratio of 1.74 in that unmatched moment. ReGPU reported 0
skipped draws at frames 600, 1,200, and the captured frame 1,252, held 30.0
FPS over the last 20-second interval, joined both guest threads, and stopped
cleanly.

The synchronous path performs three small writebacks per active frame. After
loading, both capture runs remained at the 30 FPS cap. This does not measure
uncapped GPU/CPU overlap or formal R6 CPU cost. Broader routes and that
performance assessment remain open. No game-derived capture is committed.

## ReGPU rifle-scope brightness (SP_02 validated, broader routes pending)

The accepted SP_02 snow capture showed the first-person rifle scope much
brighter and bluer than ReXGlue. Pixel history localized the difference to
the opaque scope material: before the glass overlay, ReGPU produced
approximately `(0.112, 0.153, 0.288, 1)` at the lens while the matching
ReXGlue draw produced `(0.020, 0.030, 0.058, 1)`. Glass blending and the
final tone map therefore only preserved an existing material-input error.

ReGPU's translated texture fetches can honor the Xenos per-component gamma
metadata, but upstream leaves that behavior opt-in. The existing
`REGPU_TEXTURE_GAMMA=1` F12 capture is the direct A/B: its post-glass scope
value is approximately `(0.051, 0.022, 0.042)`, close to ReXGlue's
`(0.045, 0.027, 0.056)` and far below the no-gamma ReGPU value
`(0.194, 0.136, 0.263)`.

The BFBC2 adapter now supplies `REGPU_TEXTURE_GAMMA=1` before ReGPU starts
unless the process explicitly sets the variable. This enables conversion only
for texture components marked gamma by the guest fetch metadata; it is not a
shader-specific colour clamp. Set `REGPU_TEXTURE_GAMMA=0` for the old path.
The adapter uses `_putenv_s` because ReGPU reads through the C runtime's
`getenv`; the first attempted validation used only the Win32 environment API,
which made the log show `1` while the captured shader masks remained zero.
The focused settings test now exercises the actual process default and
explicit override.

The corrected bounded run `run-20261104-224648-49a28607` captured gamma mask
`0x7` on scope texture slots 3, 5, and 6. The opaque lens ended at
approximately `(0.024, 0.032, 0.062, 1)` and the glass overlay left
`(0.0513, 0.0296, 0.0588)`, close to the ReXGlue oracle. The user accepted
the dark scope and confirmed that snow stayed neutral and stable. ReGPU
reported 0 skipped draws at frames 600, 1,200, and captured frame 1,128, then
joined both guest threads and every worker after 1,477 presented frames.
Broader routes remain part of R5.

## ReGPU first-boot shader cache cost and broader-route coverage

ReGPU Automatic restores recorded pipelines in the background and prepares
shaders on level opens. Scanning the startup UI and entire map archives is
now opt-in through [Prepare shaders](../GraphicsOptions.md#regpu-shader-preparation).
Compilation time, disk use and warm startup time for the optional combined
set with temporal shaders have not been measured.

In the earlier single-level SP_02 measurements, a
fresh level cache took 171.7 seconds to compile 2,726 shaders; the shared
database contributed one additional unique shader. Before cache optimization,
the final warmed cache used 497,630,476 bytes. The default balanced profile
atomically migrated it to 196,138,702 bytes (187.05 MiB), a 60.6% reduction,
without changing the cache namespace. The single-level run read and parsed
both databases. The verified warm prewarm completed in 5.4 seconds,
compiled no shader, and did not change the cache file count or byte total.

Run `scripts/Start-ReGPUPrewarm.ps1 -Level SP_02` to pay this cost before
gameplay. The launcher selects the requested package overlay, does not start a
campaign, validates the scanner result, and stops after ReGPU reports the
terminal static-shader result. `-AllLevels` discovers 33 playable package
levels, but its full cold duration and disk use have not been measured; expect
hours and potentially several GiB. The launcher deliberately excludes
`mp_common` and `sp_common`, which are shared package deltas rather than
independent shader databases.

Balanced optimization remains a local working cache, not redistributable
content. It retains a 146.70 MiB driver-specific pipeline library because
removing it would trade disk space for pipeline rebuilds on every launch.
`-ShaderCacheOptimization Maximum` makes that trade explicitly and also
recompiles DXBC with the slow optimizer; a full maximum-profile SP_02 or
all-level duration has not been measured and may take hours.

The static databases cannot enumerate every vertex-fetch patch or every
blend, depth, render-target, and other pipeline-state combination that the
game may construct. ReGPU rebuilds the 815 pipeline states already in the
local manifest before gameplay, but an untested route can still discover a
new runtime variant or pipeline and warm it only for the next launch. No
reviewed BFBC2 pipeline seed is committed. Use
`REGPU_NO_STATIC_SHADERS=1` only for a rollback A/B against runtime discovery.

Shader-cache DXBC and pipeline files are checksum-protected, written under
unique temporary names, and atomically replaced. A load rejects and removes a
truncated file, checksum mismatch, wrong cache kind, unsupported version, or
DXBC whose declared size differs from its actual size, so terminating a first
boot cannot leave a partial entry that is accepted as warm. Per-level
inventories protect shared entries during pruning; invalid inventories abort
the prune rather than deleting uncertain data.

## High-resolution and texture memory pressure

Increasing host draw scale and using PC texture replacements can substantially
increase GPU and host-memory pressure even though the emulated Xbox physical
heap remains 512 MiB. A short 3x mission-2 run with seven replacements and
experimental terrain, vegetation, and shadow settings reached gameplay, but
logged an existing shutdown error. It does not establish safety for longer
sessions, larger packs, other levels, or fragmented guest allocations.
See [memory measurements and safety limits](./GraphicsSettings.md#memory-and-safety)
before increasing these settings.

The SDK has a separate, untested failure-path risk: if a physical parent
allocation succeeds but pinning its guest alias fails, the allocation paths
return without rolling back the parent operation. The source has TODOs for
this case; it has not been reproduced under the graphics workload. A safe
rollback must distinguish new reservations from pre-existing committed
allocations.

## Windows high-DPI presentation

The current executable's window is DPI-unaware. On a 3440x1440 display at
150% scaling, Windows reported 96 DPI for the game window versus 144 DPI for
the system. A maximized test used a 2293x889 presentation surface, which
Windows then scaled for display.

The opt-in launcher switch `-HighDpiAware` requests a process-only Windows
compatibility layer. One mission-2 run reported a per-monitor-aware 144-DPI
window and a 3440x1334 maximized presentation surface. This is an experimental
workaround, not a fix for missing textures or a change to internal draw
resolution; input, multi-monitor, and longer gameplay behavior remain
unvalidated. See [Graphics settings](./GraphicsSettings.md).

## Test-window shutdown

Some normal test-window closes log a D3D12 indirect-ringbuffer error, report
a `BaseHeap::Release` error, or trigger the shutdown watchdog. Closing short
configuration probes during startup also produced access violations. The
launcher can report exit code 0 despite shutdown errors, so a zero exit alone
does not establish a clean shutdown. A connection to the gameplay or rendering
defects has not been established.

ReGPU now has a local stop-and-join implementation whose deterministic
headless tests pass, including its host-created command-processor and interrupt
threads plus optional debug and asynchronous-log workers. The bounded
optimized SP_02 close (`run-20261104-210154-006b17ad`) also passed: both guest
threads and every ReGPU worker joined, caches saved, and no post-gate callback,
parked thread, or shutdown watchdog appeared. The later
`BaseHeap::Release failed because address is not a region start` line follows
module unload and also occurs in earlier ReXGlue-only runs; it remains a
separate baseline shutdown issue rather than a lingering ReGPU-thread failure.

## SDK initialization

SDK initialization currently has patch conflicts on clean and existing dirty
SDK trees. See the [setup limitation](./SdkSetup.md#known-setup-limitation)
before rerunning the initializer; do not reset an existing dirty SDK to work
around it.
