# Gameplay and regression testing

Run the following PowerShell commands from the repository root after
[setup](./SdkSetup.md). For the current issues and investigation
results, see [Known issues](./KnownIssues.md).

## Direct Game startup

Enable **Skip intro** in the launcher's **Advanced → Startup** section or
request it on the command line for the supported XEX revision.

```powershell
.\out\build\win-amd64-debug\bfbc2_recomp.exe `
  --title.game_root="$PWD\game" `
  --bfbc2.skip_splash=true
```

With the setting off, check that `splash.xex` registers normally. With it
on, look for `[SkipIntro]` and the subsequent game module registration.
For a DLC installation, confirm the selected `game.xex#…` variant matches
the package reported at startup and open a DLC map. The mount number can
vary. A fallback warning indicates the game retained the normal intro.
See [Architecture](../Architecture.md#optional-intro-skip) for the startup sequence.

## Persistent normal campaign flow

Use the normal launcher when testing profiles, menus, checkpoints, or Continue.
Unlike the direct Game test, this keeps the stock
`Default.xex -> Splash.xex -> Game.xex` startup and drives the real frontend.
The player-facing launcher enables the same menu settings using an in-memory
copy; it does not change `game\XenonGameSettings.cfg`. Direct manual launches
can request this behavior with `--normal_frontend_settings`.
`--gameplay_test_settings_root`, `--normal_frontend_settings`, and
`--direct_campaign_settings_level` must not be combined.

The player-facing launcher and `Start-NormalCampaign.ps1` also select
`--readback_resolve=fast`. SP_01 requires resolve readback for its scene
composition; disabling it leaves the scene nearly black while text and HUD
overlays continue to render.

Create a persistent profile, start New Campaign on Normal, safely skip the
verified skippable SP_01 scene, and stop after the first persisted checkpoint:

```powershell
$profile = Join-Path $env:TEMP "bfbc2-normal-player"
.\scripts\Start-NormalCampaign.ps1 `
  -ProfileRoot $profile `
  -Flow new_game `
  -DriveToFirstCheckpoint `
  -TimeoutSeconds 900 `
  -TraceUserProfile `
  -TraceSaveUi
```

The launcher ignores the earlier profile-creation save. It accepts the
checkpoint only after observing the verified `CS_03` in-mission milestone and
the associated save cycle returning to idle. It then publishes
`checkpoint_saved` and stops only the exact process it launched.

Restart through the normal frontend and select Resume Campaign with the same
profile:

```powershell
.\scripts\Start-NormalCampaign.ps1 `
  -ProfileRoot $profile `
  -Flow continue `
  -TimeoutSeconds 600 `
  -TraceUserProfile `
  -TraceSaveUi
```

The Continue launcher remains attached while the game is running. Close the
game normally after testing; reaching the timeout is reported as a failure and
the launcher stops only its own process.

The normal and direct-game launchers enable both `--mnk_mode` and
`--mnk_capture_mouse` by default. Relative mouse capture is released on focus
loss and while host overlays own input. Pass `-DisableMnkMode` to disable both
settings and use a physical controller.

The profile descriptor is stored under `-ProfileRoot`. When that switch is
explicit and `-UserDataRoot` is omitted, XContent data is stored under
`<ProfileRoot>\user-data`. Without an explicit profile root, the launcher uses
`Documents\bfbc2_recomp\profiles\<ProfileId>` and the normal shared
`Documents\bfbc2_recomp` user-data root. An existing descriptor must match any
explicit `-ProfileName` or `-ProfileXuid`; malformed or conflicting profiles
fail closed.

The validated BFBC2 checkpoint is persisted inside the `PROF_SAVE` XContent
container. A separate `SAVEDATA_CPOINT` directory is not expected for this
path. Resume visibility alone is not the acceptance test: confirm that Resume
enters live gameplay, then press Start and verify the in-mission pause menu
offers `RESTART MISSION FROM LAST CHECKPOINT`.

By default, the launcher skips Splash and sends Xbox Back only while the SP_01
`CS_03` guest object reports that it is skippable, unblocked, and playing. It
does not skip the unskippable `ZodiacDriver` scene. Use
`-KeepSkippableVideos` to preserve both Splash and `CS_03`.
`-DriveToFirstCheckpoint` is valid only with `-Flow new_game`.

## Launcher Developer modes

The native launcher's **Developer** tab provides one-shot controls without
persisting them to `bfbc2_recomp.toml`:

- **Normal frontend** keeps the complete Splash and frontend sequence.
- **Skip Splash** opens the normal frontend without running `Splash.xex`.
- **Direct campaign map** starts validated map `SP_01`, `SP_02`, `SP_03`, or
  `SP_04` through the stock single-player startup path.
- **Automatically skip supported intro** is available for `SP_02` and `SP_04`.
- **Force windowed** and native renderer `diagnostic`, `overlay`, or `static`
  mode affect only the current launch.

Direct-map mode transforms `XenonGameSettings.cfg` in memory and leaves the
source file unchanged. Its command-line equivalent for an SP_02 test is:

```powershell
.\out\build\win-amd64-debug\bfbc2_recomp.exe `
  --direct_campaign_settings_level=SP_02 `
  --campaign_level=SP_02 `
  --skip_splash `
  --auto_start_campaign `
  --auto_skip_mission_intro `
  --readback_resolve=fast `
  --no-fullscreen
```

The Developer tab is intended for interactive checks. Continue using
`Start-GameplayTest.ps1` for deterministic automation, isolated physical
settings snapshots, timeouts, traces, and scripted input.

## Repeatable mission-2 test

```powershell
.\scripts\Start-GameplayTest.ps1 -Level SP_02
```

The launcher:

- Copies any existing `game\XenonGameSettings.cfg` into an isolated test
  snapshot, adjusts its level and menu settings, and leaves the original intact.
- Starts in a window and skips the recognized mission-2 opening once using
  Xbox Back/View. Later cutscenes and movies are not disabled by the test.
- Enables `--skip_splash` and `--auto_start_campaign`.
- Enables keyboard/controller emulation and relative mouse capture unless
  `-DisableMnkMode` is present.
- Preserves scalar floating-point subnormals, independently of saved runtime
  configuration.
- Requests a shared native draw scale with 30 FPS pacing and presenter
  cadence logging; saved per-axis or environment settings can override the
  scale unless `-ResolutionScale` is explicitly supplied.
- Waits for the game process and removes only its own unchanged snapshot.

The automatic skip is verified only for `SP_02`. Other levels, including the
default `SP_01`, retain their intros and produce a warning. Use `-KeepIntro` to
preserve the mission-2 intro, or `-TraceIntro` to log cutscene/input events. The
launcher preserves any movie or cutscene disabling already present in the
original settings and warns about it. A busy synthetic-input queue or an
unconfirmed skip is reported in the run log rather than retried indefinitely.

Close the game normally to let the launcher complete; its default timeout is
300 seconds.

## Friendly-squad diagnostics

To omit the mouse-and-keyboard driver and trace the local profile and squad
movement:

```powershell
.\scripts\Start-GameplayTest.ps1 `
  -Level SP_02 `
  -DisableMnkMode `
  -TraceUserProfile `
  -TraceFriendlyOrders
```

`-DisableMnkMode` explicitly passes CLI11's negated boolean forms,
`--no-mnk_mode` and `--no-mnk_capture_mouse`, so configuration cannot silently
re-enable either setting. A connected controller is needed for manual gameplay
input; the automatic opening skip was also verified with mouse-and-keyboard
mode disabled. The trace switches are opt-in and leave normal runs unchanged.
The formation position sampler reads guest memory periodically from another
thread, so individual samples may be torn. Some additional navigation probes
invoke guest functions on copied contexts and may still write guest memory.

To sample squad movement without the additional navigation probes, use
`-TraceFriendlyPositions` instead of `-TraceFriendlyOrders`.

## Renderer comparisons

For controlled 1x, 2x, and nominal 4K 3x draw-scale examples, and for the
distinctions between internal resolution, guest video mode, and window size,
see [Graphics settings](./GraphicsSettings.md). On Windows,
`-HighDpiAware` optionally requests a process-only high-DPI compatibility
layer; leave it consistent across comparisons.

`-GpuBackend d3d12|vulkan` and `-ReadbackResolve none|fast|some|full|auto`
select the backend and readback policy; the launcher defaults to `fast`.
`-DisableTiledSharedMemory`, `-DisableBindlessResources`, and
`-UseFuzzyAlphaEpsilon` require an explicit D3D12 backend. The latter changes
alpha-test comparisons, not general transparency.

For local PC texture packs and the `-DisableTextureOverrides` and
`-TextureOverrideDirectory` comparison switches, see
[Local PC texture overrides](./TextureOverrides.md).
With a default pack present, compare a normal D3D12 mission-2 run against
`-DisableTextureOverrides`. Check the run logs for loaded and bound
replacements; the disabled run should not load the pack. A zero launcher exit
alone does not establish a clean shutdown; see [Known issues](./KnownIssues.md#test-window-shutdown).

## ReGPU lifecycle

The ReGPU-enabled optimized build provides two deterministic lifecycle checks:

```powershell
cmake --build out\build\regpu-relwithdebinfo --target regpu_linkcheck regpu_lifecycle_test
.\out\build\regpu-relwithdebinfo\_deps\regpu-build\regpu_lifecycle_test.exe
```

`regpu_lifecycle_test` runs headless, starts the actual ReGPU command-processor
and interrupt loops through a fake host, verifies both host-created threads are
joined, and calls `regpu::Stop()` twice. It must exit 0 and log
`lifecycle: all ReGPU threads joined`. Exercise the optional owned threads with:

```powershell
$env:REGPU_DEBUG = '1'
$env:REGPU_DEBUG_PORT = '47341'
$env:REGPU_LOG_ASYNC = '1'
.\out\build\regpu-relwithdebinfo\_deps\regpu-build\regpu_lifecycle_test.exe
```

For in-game acceptance, close an optimized ReGPU run normally rather than
terminating it. Require the BFBC2 log to report that guest threads joined and
ReGPU stopped with caches saved. Reject parked-thread messages, callbacks after
the shutdown gate, shutdown-watchdog output, or a `BaseHeap::Release` error
caused by a lingering ReGPU thread. Exit code 0 alone is insufficient.

The accepted optimized SP_02 run is `run-20261104-210154-006b17ad`, with
ReGPU log `regpu-20261104-210154-1fa6b85f`. `WM_CLOSE` was accepted after about
64 seconds and 1,676 presented frames. The log reports
`ReGPU: joined 2 guest thread(s)`, `lifecycle: all ReGPU threads joined`, and
`ReGPU: stopped; caches saved and all guest threads joined`; shutdown completed
in about 269 ms and the launcher returned success. No parked thread, post-gate
callback, or watchdog was logged. A later `BaseHeap::Release failed because
address is not a region start` line follows `game.xex` unload and matches
earlier ReXGlue-only runs, so it is not classified as a lingering ReGPU-thread
failure.

`-RefreshSharedMemoryEachFrame` is an opt-in comparison that discards
CPU-backed GPU-memory cache entries each frame; it may change rendering or
timing and is not an established fix. `-TraceGpuFrameAfterIntroSeconds 12`
captures one local GPU trace after the confirmed SP_02 skip. The trace contains
game-derived data and snapshots and invalidates shared-memory state, so it can
change the behavior being observed.

For an isolated game-settings comparison and physical-memory tracing:

```powershell
.\scripts\Start-GameplayTest.ps1 -Level SP_02 -GpuBackend d3d12 `
  -ResolutionScale 1 -GameSettingsPath "$env:TEMP\bfbc2-graphics-test.cfg" `
  -TraceGuestMemory
```

Create the settings file first as described in
[Xbox game settings](./GraphicsSettings.md#xbox-game-settings-lod-and-shadows).
The alternate file replaces, rather than merges with, the original settings
source. `-TraceGuestMemory` logs sampled guest physical reservations every
10 seconds and warns below 32 MiB free; it cannot prevent allocation failure
or detect fragmentation. `REX_GUEST_PHYSICAL_MEMORY_TRACE` is applied after
command-line settings, so the launcher rejects values that would disable an
explicit tracing request. If the switch is omitted, the environment can
still enable tracing. For direct executable launches, use
`--guest_physical_memory_trace=true`.

## ReGPU mainline integration smoke

The adapter defaults `REGPU_NO_SETTLED_SKIP` to `1` before ReGPU starts.
This makes settled opaque draws wait for first-use shader/pipeline work.
Alpha-blended effects retain upstream's skippable behavior. ReGPU's
`LiveSwitch` treats any nonempty value as enabled, so an explicit rollback
must be passed as `REGPU_NO_SETTLED_SKIP=0`; the adapter removes it from the
environment seen by ReGPU and logs:

```text
settled opaque draw skipping restored by explicit REGPU_NO_SETTLED_SKIP=0 rollback
```

Exercise the default, rollback, and real module transition with:

```powershell
.\scripts\Start-ReGPUTest.ps1 -PerformanceProfile -ResolutionScale 1
.\scripts\Start-ReGPUTest.ps1 -PerformanceProfile -ResolutionScale 1 `
  -ReGPUSwitch 'REGPU_NO_SETTLED_SKIP=0'
.\scripts\Start-ReGPUTest.ps1 -NormalSequence -DriveToFirstCheckpoint `
  -TimeoutSeconds 900
```

The 2026-11-10 new-pin reports are
`measurement-20261110-214926-4eb43ec6.json` (cold),
`measurement-20261110-215550-4f30d753.json` (warm), and
`measurement-20261110-220451-9454159e.json` (rollback). The warm default and
rollback runs completed at about 30 FPS with p99 41.891 and 41.648 ms. The
cold namespace compiled 2,727 static shaders in 197.2 seconds; its startup
delay caused the intro skip to expire, so do not use that run as warm-route
timing.

Two fresh isolated-profile normal sequences reached the verified SP_01
`CS_03` milestone and completed its `PROF_SAVE` cycle:
`normal-20261110-215811-1e84061a` and
`normal-20261110-220829-d971875c`. The first emitted two recovered 10-second
no-swap diagnostics while the command processor waited for shader/pipeline
creation. The second emitted none. Both sampled one generic skipped draw in
frame 1200 and frame 1800, then zero in later gameplay summaries. That
generic counter is not ReGPU's pipeline-wait counter, but the exact skip
reason was not traced; report it as an open caveat rather than claiming zero
skipped draws.

These are bounded integration checks, not the formal correctness/performance
gate. The ten-minute texture-streaming run, paired visual captures, and
broader resize/fullscreen/MSAA and hardware coverage remain manual.

## ReGPU R0 measurement profile

Use the opt-in measurement mode for ReGPU-plan baseline and performance runs.
It does not change `Start-GameplayTest.ps1`'s normal 30 FPS test defaults.

```powershell
.\scripts\Start-GameplayTest.ps1 -MeasurementProfile -GpuBackend d3d12
.\scripts\Start-GameplayTest.ps1 -MeasurementProfile -GpuBackend vulkan
.\scripts\Start-ReGPUTest.ps1 -MeasurementProfile
```

Unless a build or executable is explicit, the mode selects the matching
RelWithDebInfo build. It fixes SP_02, the confirmed intro skip, the committed
stick route, 1x shared and per-axis draw scale, `readback_resolve=fast`, native
rendering off, texture overrides off, and mouse/keyboard input off. Vsync and
the D3D12 present limiter are disabled. ReXGlue's 1,000 Hz no-vsync guest
cadence is selected explicitly for ReGPU as well, so pacing policy does not
silently differ between graphics systems. The launcher rejects ambient
`REX_*` values that could override a profile-managed cvar.

At swaps 3000, 6000, and 9000, `[Measurement]` lines record a guest-state
SHA-256 over the campaign name, Game UI and simulation-clock singleton roots,
the completed `VdSwap` packet, and frontbuffer metadata. ReXGlue also hashes
the synchronized raw 1280x720 8888 frontbuffer source after temporarily
forcing resolve readback for that checkpoint. ReGPU has no post-resolve
observer yet, so it records the presented-frame digest as `missing` with that
reason rather than fabricating a value.

Each run also writes an atomic
`out\runs\measurement-<timestamp>-<run-id>.json` file using the
`bfbc2-measurement-report-v1` schema. It is a partial report at startup and
swaps 3000 and 6000, then has `complete:true` at swap 9000. The launcher stops
only the process it started after observing that final report, and uses a
420-second safety timeout unless one is specified.

The report includes output and requested render-resolution identity; the
measurement-window start, target duration, and measured frame count; mean,
median, p95, p99, and maximum frame time; average FPS and reciprocal
frame-time FPS equivalents; command-processor, worker, and game-thread CPU
including milliseconds per measured frame; mean GPU time and timestamp sample
count; draw and resolve totals; upload components; and peak dedicated/shared
process memory plus adapter/driver identity. Each metric is either
`status:"ok"` or `status:"missing"` with a reason. ReXGlue's complete upload
total is missing because shared-memory upload bytes are not counted, though
its observed texture and deferred-copy components are retained. ReGPU's GPU,
draw, resolve, and upload counters are missing because its current adapter API
does not expose them. An unobserved worker thread is missing rather than zero
CPU. Vulkan timestamp results may be absent at very early startup checkpoints;
the fixed route's final checkpoint is well after query warm-up.

Do not provide manual or connected-controller input during a run. The backend,
adapter, driver, profile, route, and effective ReGPU cadence are written to the
launcher/runtime logs. Run each ReXGlue backend at least five times with the
same executable, output setup, and warm-cache state. Report the mean, min-max,
sample standard deviation, and coefficient of variation for every timing
field. The 2026-11-04 reference set and its executable hash are recorded under
R0 in
[the ReGPU plan](./ReGPUPlan.md#r0-establish-the-oracle-and-measurement-baseline).
Its raw guest-state and presented-frame hashes are not repeatable: use them as
diagnostic fingerprints, not as a tolerant similarity metric. Stable
campaign/output metadata remains exact, and R5 stays blocked until normalized
state components and a measured visual tolerance replace monolithic SHA
equality.

## 60-second resolution performance profile

Use the performance profile for a short, steady-state comparison after the
fixed route has finished:

```powershell
.\scripts\Start-GameplayTest.ps1 -PerformanceProfile -GpuBackend d3d12 `
  -ResolutionScale 1
.\scripts\Start-GameplayTest.ps1 -PerformanceProfile -GpuBackend d3d12 `
  -ResolutionScale 2
.\scripts\Start-GameplayTest.ps1 -PerformanceProfile -GpuBackend d3d12 `
  -ResolutionScale 4

.\scripts\Start-ReGPUTest.ps1 -PerformanceProfile -ResolutionScale 1
.\scripts\Start-ReGPUTest.ps1 -PerformanceProfile -ResolutionScale 2
.\scripts\Start-ReGPUTest.ps1 -PerformanceProfile -ResolutionScale 4
```

The profile keeps the R0 route, RelWithDebInfo default, pacing, input,
readback, and override settings, but permits only 1x, 2x, or 4x. It starts
collecting after guest swap 1800 and completes after 60 measured wall-clock
seconds. Startup, loading, and the scripted camera route are therefore outside
the reported window. Swap 9000 remains only a safety digest checkpoint; the
duration-complete atomic report normally stops the process near swap 3600 at
30 FPS. The report's absolute `frame_count` may consequently be below
`final_swap`; use `measurement_window.measured_frame_count` for the measured
sample.

ReXGlue applies the scale to its internal draw targets while retaining the
1280x720 presentation window. ReGPU has no separate internal-scale API, so
the adapter maps the same request to `regpu::Config.width` and `height`. This
scales ReGPU's complete drawing/output path to 1280x720, 2560x1440, or
5120x2880 while the host window remains 1280x720. The comparison is the
closest available equivalent, but the two scale controls are not strictly
identical. Verify ReXGlue's `D3D12 effective config:
draw_resolution_scale=...` line and ReGPU's `Graphics system: ReGPU ... output
... at ... scale` plus `scene at 100% of ...` lines before accepting a run.

The three-trial 2026-11-04 D3D12/ReGPU sweep, executable hashes, run IDs, and
results are recorded in
[the ReGPU plan](./ReGPUPlan.md#exploratory-resolution-sweep-2026-11-04).
It is a bounded comparison, not the formal R6 gate.

For ReGPU's internal CPU-stage diagnostics, add `REGPU_PERF=1` through the
launcher rather than setting ambient variables:

```powershell
.\scripts\Start-ReGPUTest.ps1 -PerformanceProfile -ResolutionScale 1 `
  -ReGPUSwitch "REGPU_PERF=1"
```

The BFBC2 ReGPU patch stack normally blocks the command processor when its
ring is empty. Add `REGPU_NO_CP_WAIT=1` to the same `-ReGPUSwitch` array only
for a rollback A/B against the former `Sleep(0)` polling behavior.
`REGPU_NO_R16_TEXTURES=1` restores the old unsupported-format fallback for
Xenos `k_16` textures; use it only to A/B the native R16 terrain fix.
`REGPU_565_R_HIGH=1` restores ReGPU's former high-bit-red interpretation for
standalone Xenos `k_5_6_5` textures; use it only to A/B the corrected red/blue
channel order. `REGPU_NO_TEXTURE_WEIGHTS=1` restores the former zero result for
1D/2D texture-weight queries. `REGPU_NO_RGBA32F_TEXTURES=1` restores the
unsupported-format fallback for native Xenos RGBA32F textures.
`REGPU_NO_GPU_VERTEX_RESOLVE_WRITEBACK=1` disables BFBC2's immediate
writeback of the full 256x32 RGBA32F particle-lighting resolve. The rollback
leaves its later vertex-fetch range zero and restores the overly blue SP_02
snow atmosphere. ReGPU's explicit `REGPU_RESOLVE_WRITEBACK=WxH,...`
diagnostic list takes precedence over this host policy when supplied.
`REGPU_NO_RESOLVE_LAYOUT_FALLBACK=1` restores ReGPU's former direct host-image
shortcut when a current tiled resolve is deliberately fetched as linear data.
Use it only for an A/B of the snow-feedback layout fix; with writeback active,
the accepted path decodes the authoritative guest bytes according to the
fetch declaration.
The BFBC2 adapter also defaults `REGPU_TEXTURE_GAMMA` to `1`, which honors
the guest fetch metadata's per-component gamma flags and corrects the
first-person rifle-scope material. Supply `REGPU_TEXTURE_GAMMA=0` only for a
rollback A/B against the former overly bright scope. Because the translated
shader already contains both branches, this switch does not require a fresh
shader or pipeline cache.
The adapter must apply this default through `_putenv_s`: ReGPU reads the C
runtime environment with `getenv`, and `SetEnvironmentVariable` alone can make
the host log show `1` while leaving every shader gamma mask zero. Build and
run `bfbc2_regpu_settings_test` to cover both the real process default and an
explicit `0` override.
The accepted corrected run `run-20261104-224648-49a28607` captured mask
`0x7` on scope slots 3, 5, and 6. Its post-glass lens value was
`(0.0513, 0.0296, 0.0588)`, versus ReXGlue's
`(0.0447, 0.0274, 0.0560)`. The user accepted the dark scope and confirmed
neutral, stable snow. Frames 600, 1,200, and captured frame 1,128 had 0
skipped draws, and normal close joined every ReGPU worker after 1,477 frames.
The accepted optimized SP_02 run `run-20261104-214721-b5082ea0` used no
rollback switches. The user observed neutral snow with no localized flashing;
the F12 capture's scalar feedback spanned all 256 columns, frames 600, 1,200,
and captured frame 1,252 reported 0 skipped draws, the last 20-second interval
held 30.0 FPS, and normal close joined both ReGPU guest threads.
`REGPU_DIRECT_DYNAMIC=1` is an unsafe diagnostic, not an accepted default: it
lets the GPU read changing guest buffers directly and can race a guest
overwrite. Use it only with explicit visual and overwrite validation.

The ReGPU cache directory includes a short hash of the translation-affecting
`patches/regpu-*.patch` stack. Changing one of those patches therefore creates
a fresh shader/pipeline namespace instead of silently reusing bytecode from
the pinned upstream revision's previous local patch set. The backward-
compatible cache-format patch is deliberately excluded from that hash so it
can atomically migrate the preceding raw cache in place.

ReGPU also scans the active level and shared startup UI shader databases
behind its first-swap progress hold. The first launch of a new patch namespace
can take several minutes. Pay that cost before gameplay with the dedicated
prewarm launcher:

```powershell
# One level; SP_02 is the default.
.\scripts\Start-ReGPUPrewarm.ps1 -Level SP_02

# Disable the default lossless cache optimization and restore raw storage.
.\scripts\Start-ReGPUPrewarm.ps1 -Level SP_02 -OptimizeShaderCache:$false

# Smallest cache; can take hours and rebuilds pipeline states on every launch.
.\scripts\Start-ReGPUPrewarm.ps1 -Level SP_02 `
  -ShaderCacheOptimization Maximum

# Print the selected package levels without launching.
.\scripts\Start-ReGPUPrewarm.ps1 -AllLevels -ListOnly

# Explicitly prewarm every discovered playable package level.
.\scripts\Start-ReGPUPrewarm.ps1 -AllLevels
```

The one-level mode selects the requested package overlay without scheduling a
campaign. It requires a valid scanner result with zero malformed containers,
waits for the terminal `static shaders` result, rejects compiler and cache
write failures, and stops only its launched process. The default timeout is
900 seconds per level. `-AllLevels` currently discovers 33 packages and
excludes `mp_common` and `sp_common`; a cold run can take hours, so it is
never implied by the default command.

`-OptimizeShaderCache` defaults to `$true` with the `Balanced` profile.
Balanced storage uses checksum-protected XPRESS-Huffman files
(`*.dxbc.rgc` and `pipelines.bin.rgc`), keeps the fast unoptimized runtime
compiler and persistent pipeline library, and caps the compressed pipeline
file at 256 MiB. Existing raw entries are read, validated, compressed through
unique temporary files, atomically published, and only then removed. A plain
`shader-cache.profile` marker persists the selection for normal launches.
Set `REGPU_PIPELINE_CACHE_MAX_MB=0` for an unlimited pipeline file or another
integer MiB limit for diagnostics.

`Maximum` uses the slower D3D optimizer, keeps only optimized
`*.o.dxbc.rgc`, uses LZMS storage, and disables the persistent pipeline
library. It is an explicit disk-minimization mode, not the normal performance
profile. Switching back to `Balanced` reuses valid optimized bytecode and
restores pipeline persistence as states are rebuilt. The explicit opt-out
uses legacy raw files while retaining read compatibility with compressed
entries during migration.

Each optimized level writes an atomic inventory under
`shadercache/inventories/`. The final selected level prunes DXBC keys absent
from every level inventory, the current runtime manifest, and the set touched
in the current session; shared and startup-created keys are retained. A
missing, empty, malformed, or unreadable inventory aborts pruning without
deleting cache entries. Do not pass
`REGPU_NO_PRECOMPILE`, `REGPU_NO_STATIC_SHADERS`, or
`REGPU_OPTIMIZE_SHADERS` to the prewarm launcher. The profile, inventory, and
prune environment variables are launcher-owned as well.

Use a normal second launch with `REGPU_PERF=1` to verify the resulting warm
gameplay path:

```powershell
.\scripts\Start-ReGPUTest.ps1 `
  -BuildDirectory out\build\regpu-relwithdebinfo `
  -Level SP_02 -TimeoutSeconds 60 `
  -ReGPUSwitch "REGPU_PERF=1"
```

For the validated balanced SP_02 cache, expect the core log to report two databases,
2,826 containers, 2,727 unique shaders, and zero malformed containers. The
ReGPU log should report `0 to compile` after database preparation and should
rebuild the recorded manifest pipelines before gameplay. Compare the counts
of `.dxbc.rgc`, `.ucode`, temporary files, and `pipelines.manifest` lines
before and after the route; a fully warm measured route should not change
them. The measured migration reduced the local cache from 497,630,476 bytes
(474.58 MiB) to 196,138,702 bytes (187.05 MiB), a 60.6% reduction. The final
cache has 2,437 compressed DXBC files totaling 39.37 MiB and a 146.70 MiB
compressed pipeline library. A second prewarm completed at ReGPU time
5.4 seconds with no file-count or byte change.
`REGPU_NO_STATIC_SHADERS=1` skips the database scan and static precompile for
rollback testing. It does not disable normal first-use shader or pipeline
discovery.

## Native static-renderer smoke test

The native renderer is default-off. Run the D3D12 diagnostic slice with the
dedicated launcher:

```powershell
.\scripts\Start-NativeRenderingTest.ps1 `
  -BuildPreset win-amd64-debug `
  -GpuBackend d3d12 `
  -ResolutionScale 1 `
  -TimeoutSeconds 100
```

This selects SP_02, disables local texture overrides, preserves the complete
emulated draw stream, and passes
`--bfbc2_native_render_mode=diagnostic`. A bounded timeout is reported as a
PowerShell exception after the process is cleaned up; inspect the printed log
path rather than treating the timeout alone as a rendering failure.

For the current supported corpus, a successful 1280x720 run should report:

- 16 prepared static meshes.
- 9 GPU textures and 0 texture fallbacks.
- 285 native static instances in 492 color draws.
- 259 textured draws, 233 diagnostic-fallback draws, and 283 skipped
  depth-only instance-subsets.
- The expected SP_02 material census: 23 textured, 15 depth-only, and 7
  fallback unique subset definitions.

Also verify that the log contains no D3D12 shader, descriptor, resource-state,
validation, or device-loss errors. The known missing-host-audio-device message
is unrelated to this renderer. Diagnostic mode is not a performance test:
emulated rendering is still executed in full, so presenter cadence does not
measure an isolated native path.

The renderer supports only D3D12 at this stage. A Vulkan diagnostic request
must yield to emulation and does not establish Vulkan native parity.

Add `-Mode overlay` to keep the emulated output and blend the native scene
over it. The log reports `BFBC2 overlay rendered ... for command frame N`
once. The overlay has no emulated depth and no visibility culling, so
placements the game culls or occludes still show through terrain. Judge
alignment only on objects that the emulated frame actually shows.

### Pass census and constant dump

Two opt-in diagnostics support camera and pass identification. Both require
the native diagnostic mode:

```powershell
.\scripts\Start-NativeRenderingTest.ps1 `
  -PassCensusInterval 300 `
  -ConstantDumpFrame 1500 `
  -TimeoutSeconds 140
```

- `-PassCensusInterval N` logs `[PassCensus]` lines every N command frames.
  It also logs whenever the selected main-scene target changes, up to 32
  times. Each group line reports one render target, viewport, and camera
  combination. The main pass is marked `*`.
- `-ConstantDumpFrame N` writes every draw of command frame N to
  `out\runs\constants-<run>.bin`. Each record has 24 header words (registers
  and shader hashes, in the order written by `FrameCapture::OnGuestDraw`)
  followed by all 512 float4 constants. A 2,513-draw SP_02 frame is about
  20 MB. Dumps contain game-derived data and must stay local.

On the 2026-11-02 SP_02 runs, the camera appears at command frame 719. From
frame 789 onward every census frame selects a main pass with a camera. A
correct run reports the main pass on the 1280-pitch `000C0000`/`000102D0`
target, with projection scale `(1.3547, 2.4083)`. The log must contain no
`stale snapshot` warning.

### Draw coverage

Draw coverage runs whenever native rendering is enabled. With
`-PassCensusInterval`, every census also logs two `[Coverage]` lines: the
totals, then placed/matched draws per census group. Add `-CoverageFilter` to
draw only the placements that the guest drew in its main color pass that
frame:

```powershell
.\scripts\Start-NativeRenderingTest.ps1 -Mode overlay -CoverageFilter `
  -PassCensusInterval 300 -TimeoutSeconds 130
```

On the 2026-11-02 SP_02 runs, startup logged `indexed 99 subset signatures
for 285 placements; 6 are shared with other meshes among 657 scanned (30
unparsed)`. From command frame 900 the steady state was:

- About 680 candidate draws hashed. 209 matched a placed mesh and 156 of
  those were placed, covering 102 of 285 placements across all passes.
- `main_matched=67 main_placed=47 main_placements=27`. These draws are in a
  main-target group without a decodable per-object camera, not in the `*`
  group.
- `clip_agree=47/47`, with a maximum relative error near `2.5e-06`. Treat
  any disagreement as a camera or placement regression.
- `main_ambiguous=20 resolved=true`. The 20 main-pass matches that map to
  no placement all have signatures that other level meshes share. Each
  census logs them as `[Coverage] token=N unplaced ... shared=true`, with
  the nearest placement of a mesh with that signature. Any `shared=false`
  line is a required placement that the native scene lacks. See
  [draw-coverage results](./NativeRenderingPlan.md#draw-coverage-results).

With `-CoverageFilter`, the overlay log line ends with `(coverage filter,
285 placed)` and reports only the drawn placements. Filtered placements still
show through foreground terrain, because the overlay has no emulated depth.

### Strict static mode

`-Mode static` replaces the guest output with the placements the guest drew
in its main pass, cleared to a dark background, and only for frames that
pass every check. Otherwise the whole frame yields to emulation:

```powershell
.\scripts\Start-NativeRenderingTest.ps1 -Mode static -PassCensusInterval 300 `
  -TimeoutSeconds 140
```

`[NativeStatic]` lines log each change of decision (up to 64) and a summary
every 300 frames: `frames`, `native`, the current and longest consecutive
native streak, and yields per reason. The reasons are `no-snapshot`,
`incomplete` (no main-pass camera), `no-coverage`, `unresolved-coverage`,
`no-placements`, `clip-disagreement`, `substitute-material`,
`assets-not-ready`, and `renderer-error`. `substitute-material` means a
drawn placement has an unresolved or layered material, or a covered texture
failed to load. The summary also reports `substituted`, the native frames
drawn with substitute materials.

`-AllowSubstituteMaterials` (`Start-GameplayTest.ps1
-NativeRenderAllowSubstituteMaterials`, static mode only) is a diagnostic
relaxation: it renders `substitute-material` frames with the base layer or
the fallback checker, and counts them in `substituted`. The startup log
reports `classified 23/45 unique color subsets (15 layered, 5 decoded) for
12 textures` for SP_02, then one `BFBC2 static material:` line with the
candidate textures for each ambiguous subset. Decoded layered subsets are
rendered with their model and do not count as substitutes; the first native
frame logs `70 draws (36 decoded layered, 20 textured, 14 fallback, ...)`.
Strict SP_02 runs still yield `substitute-material` for the other layered
props. See
[layered material rendering](./NativeRenderingPlan.md#layered-material-rendering).

Since the material gate, strict SP_02 runs are never native: at frame 1800
the summary reads `native=0` with `incomplete=744 substitute-material=1056`.
With `-AllowSubstituteMaterials`, frames from 797 are native
(`native=1054 substituted=1054 streak=1004`). See
[material gate results](./NativeRenderingPlan.md#material-gate-results).
The paragraph below describes the runs before the gate.

On the two 2026-11-02 SP_02 runs, every frame before command frame 723
yielded as `incomplete`. Frames 723-770 were native, and the level
transition at 771-792 yielded as `incomplete`. From 793 every frame was
native: at timeout (frame 1800), `native=1056 streak=1008` and
`native=1060 streak=1010`, with `incomplete` the only yield reason. The
first native log line reports `32 native static instances in 70 draws` for
command frame 723. The steady state draws 27 placements. About half of the
draws use the diagnostic fallback material.

## Floating-point behavior

The default runtime mode preserves scalar PPC subnormals on initialized guest
threads; VMX flushing on those threads is unchanged. For comparative testing
only, `-FlushScalarDenormals` restores the SDK's faster scalar flush-to-zero
mode and warns because it reproduces the mission-2 navigation radius
corruption. A normal executable launch can select the same legacy mode with
`--ppc_scalar_flush_denormals=true`. Preserving subnormals may affect audio or
CPU performance; that tradeoff has not yet been measured for BFBC2.

The SDK patch also initializes FPSCR before startup APCs and prepares guest
contexts for callbacks on `XHostThread` workers, including audio and graphics
workers. It restores the native host control state before the host function
starts; it does not add save/restore around every guest callback. The graphics
defects still reproduced after this change, and their cause remains unknown.

## Focused regression tests

```powershell
cmake --build out\build\win-amd64-debug --target bfbc2_ppc_fpscr_test bfbc2_thread_fpscr_test bfbc2_shared_memory_test bfbc2_texture_invalidation_test bfbc2_readback_policy_test bfbc2_d3d12_fence_test bfbc2_texture_override_test bfbc2_d3d12_texture_override_test bfbc2_guest_memory_test bfbc2_measurement_digest_test
cmake --build out\build\regpu-relwithdebinfo --target bfbc2_regpu_settings_test regpu_cache_test regpu_resolve_layout_test regpu_lifecycle_test
.\out\build\win-amd64-debug\bfbc2_ppc_fpscr_test.exe
.\out\build\win-amd64-debug\bfbc2_thread_fpscr_test.exe --no-ppc_scalar_flush_denormals
.\out\build\win-amd64-debug\bfbc2_thread_fpscr_test.exe --ppc_scalar_flush_denormals=true
.\out\build\win-amd64-debug\bfbc2_shared_memory_test.exe
.\out\build\win-amd64-debug\bfbc2_shared_memory_test.exe --exercise-fixed-heap-bounds
.\out\build\win-amd64-debug\bfbc2_texture_invalidation_test.exe
.\out\build\win-amd64-debug\bfbc2_readback_policy_test.exe
.\out\build\win-amd64-debug\bfbc2_d3d12_fence_test.exe
.\out\build\win-amd64-debug\bfbc2_texture_override_test.exe
.\out\build\win-amd64-debug\bfbc2_d3d12_texture_override_test.exe
.\out\build\win-amd64-debug\bfbc2_guest_memory_test.exe
.\out\build\win-amd64-debug\bfbc2_measurement_digest_test.exe
.\out\build\regpu-relwithdebinfo\bfbc2_regpu_settings_test.exe
.\out\build\regpu-relwithdebinfo\_deps\regpu-build\regpu_cache_test.exe
.\out\build\regpu-relwithdebinfo\_deps\regpu-build\regpu_resolve_layout_test.exe
.\out\build\regpu-relwithdebinfo\_deps\regpu-build\regpu_lifecycle_test.exe
python -B -m unittest discover -s tests -p test_pc_texture_export.py
Invoke-Pester .\tests\Start-GameplayTest.Tests.ps1
Invoke-Pester .\tests\Start-ReGPUPrewarm.Tests.ps1
Invoke-Pester .\tests\PhysicalMemoryWatch.Tests.ps1
```

Native content, scene, camera, and format coverage:

```powershell
cmake --build --preset win-amd64-debug --target `
  bfbc2_fbrb_test `
  bfbc2_xenon_texture_test `
  bfbc2_native_content_test `
  bfbc2_scene_snapshot_test `
  bfbc2_shader_database_test `
  bfbc2_static_scene_test `
  bfbc2_xenos_camera_test `
  bfbc2_pass_census_test `
  bfbc2_draw_coverage_test
.\out\build\win-amd64-debug\bfbc2_fbrb_test.exe
.\out\build\win-amd64-debug\bfbc2_xenon_texture_test.exe
.\out\build\win-amd64-debug\bfbc2_native_content_test.exe
.\out\build\win-amd64-debug\bfbc2_scene_snapshot_test.exe
.\out\build\win-amd64-debug\bfbc2_shader_database_test.exe
.\out\build\win-amd64-debug\bfbc2_xenos_camera_test.exe
.\out\build\win-amd64-debug\bfbc2_pass_census_test.exe
.\out\build\win-amd64-debug\bfbc2_draw_coverage_test.exe
```

The camera test covers both decoders. For the per-object layout, it checks a
non-uniformly scaled object and a guest depth mapping that differs from the
native one. It checks that the native view-projection preserves screen
position and view depth, and it rejects projective object rows, a
mismatched eye, a scaled view, off-axis projection, and left-handed
projection. The census test covers grouping, bounds, and main-pass
selection. Selection must reject depth-only shadow, half-resolution,
first-person weapon, and post-processing passes, and must not select a pass
without a camera. The coverage test covers index signatures across LODs;
placement selection by mesh, translation, and rotation; both constant
layouts; clip agreement that ignores the depth row; a main pass split
across census groups; descriptions of unplaced matches; and shared
signatures counting as ambiguous rather than unresolved. The snapshot test
covers every strict static-frame decision.

`bfbc2_static_scene_test.exe` also prints how many MeshData resources it
scanned and lists each placed subset whose index data another mesh shares.
SP_02 lists 10 subsets with 6 distinct signatures.

`bfbc2_shader_database_test.exe [Single.res]` optionally validates a
user-extracted real shader database after its synthetic malformed-input,
cross-reference, shader-container, and parameter-texture tests. Extract it
with `bfbc2_fbrb_test.exe <overlay.fbrb> --extract-entry
Levels/SP_02/shaders/Single.res <output>`. On SP_02 it parses all 2,767
shader containers and 6,628 vertex elements and reports `12650 program
texture slots are sampler registers, 89 are not sampled`.

`python -I scripts\research\memexport_scan.py <Single.res>...` reports any
shader that can write a memory export (`eA`/`eM`) and exits 1 if one does.
`bfbc2_fbrb_test.exe game\dist --find-entry shaders/single.res` lists every
shader database to extract. Keep the extracted files out of the repository.
For the runtime counterpart, pass `-ExtraArguments '--memexport_census=true'`
to `Start-GameplayTest.ps1` and read the `memexport census` lines in the run
log.
`bfbc2_static_scene_test.exe
<merged-level-00.fbrb>` validates the effective SP_02 cache overlay printed by
the launcher and emits the per-subset material census. An optional second
argument writes every loaded instance's mesh path and 16 transform values to
a CSV file, for comparison with constant dumps. Game-derived inputs and
captures must remain local.

The floating-point tests cover the graph-radius bit pattern, scalar and VMX
policies, startup APCs, guest-thread startup, ordinary and interrupt callbacks,
native host control-state preservation, and the restart-only scalar setting.
Run the thread test in both modes as separate processes.
The graphics tests cover deferred physical-alias watches, preservation of
GPU-written pages, shared-memory invalidation and vertex-fetch residency,
batched and standalone texture invalidation, readback policy, and D3D12 fence
signaling using a real WARP queue. On Windows, the physical-watch Pester test
intentionally triggers a fatal host-protection error in a child process. These
are focused regressions, not complete GPU-draw or visual integration tests.
The shared-memory suite also attempts a protection range that crosses into an
uncommitted page and proves the failed call neither invalidates the already
cached physical page nor disarms its deferred write watch.
The shared-memory test also checks valid fixed allocations at the heap boundary
and rejects ranges beyond it. Its focused heap-bounds selector intentionally
logs errors for invalid requests.
The override tests cover pack validation, source identity, shader eligibility,
CPU-backed snapshots, and D3D12 WARP upload and sampling; they do not
instantiate the complete production texture cache. The guest-memory test
covers snapshot arithmetic, invalid page counts, and the warning boundary.

## Bring-up order

1. Keep expanding rendered, controllable campaign coverage through the
   emulated Xenos oracle.
2. Expand the native static decoder beyond the current 285 SP_02 rigid
   placements, then add terrain and environment content.
3. Add hash-verified SPIR-V and Vulkan parity for the current scene.
4. Capture paired emulated/native reference frames and quantify visual
   differences before expanding dynamic scene, effects, and UI composition.
5. Benchmark fixed workloads only after parity, then suppress only emulated
   pass classes proven redundant and guest-state invariant.
