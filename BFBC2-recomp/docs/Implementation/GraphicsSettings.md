# Graphics settings

These settings affect the current emulated Xenos renderer, not a native PC
port. The examples use PowerShell from the repository root and the debug build
described in [setup](./SdkSetup.md).

## Test a higher draw resolution

Start with the same mission, backend, and texture settings for each run. These
commands disable local texture replacements so the comparison isolates draw
scaling:

```powershell
# Baseline: one host pixel per guest pixel where the renderer supports it.
.\scripts\Start-GameplayTest.ps1 -Level SP_02 -GpuBackend d3d12 `
  -ResolutionScale 1 -DisableTextureOverrides -TimeoutSeconds 1800

# 2x in each dimension: nominally 2560x1440 for a 1280x720 guest target.
.\scripts\Start-GameplayTest.ps1 -Level SP_02 -GpuBackend d3d12 `
  -ResolutionScale 2 -DisableTextureOverrides -TimeoutSeconds 1800

# 3x in each dimension: nominally 3840x2160 for a 1280x720 guest target.
.\scripts\Start-GameplayTest.ps1 -Level SP_02 -GpuBackend d3d12 `
  -ResolutionScale 3 -DisableTextureOverrides -TimeoutSeconds 1800
```

Close one run before starting the next. The launcher reports its log path and
starts windowed with 30 FPS pacing; `-TimeoutSeconds 1800` permits a longer
manual session. Omit `-DisableTextureOverrides` in **both** runs to compare
with a local texture pack enabled instead.

The scale is per dimension, so 3x may require roughly nine times as many
pixels for scaled targets. It is not a guarantee that every render target or
effect is 3840x2160: the guest may use other target sizes, and some resolve or
presentation paths may remain unscaled. The backend may also reduce the
requested scale. In the D3D12 run log, check `D3D12 effective config:
draw_resolution_scale=...` and any scaling warnings. The startup
`D3D12Presenter: surface=...` line is the host presentation size, **not** the
internal rendering resolution.

The launcher accepts `-ResolutionScale` from 1 through 7. When explicitly
specified, it passes the shared and both per-axis scales so saved per-axis
configuration cannot override the request. The runtime applies environment
variables after command-line settings, so the launcher rejects conflicting
`REX_RESOLUTION_SCALE`, `REX_DRAW_RESOLUTION_SCALE_X`, and
`REX_DRAW_RESOLUTION_SCALE_Y` variables. With the option omitted, the
launcher preserves its previous behavior: it passes a shared 1x setting, but
saved per-axis settings or runtime environment variables may still override
it. Use `-ResolutionScale 1` for an explicit baseline.

Draw scaling is separate from changing the guest video mode or enlarging the
host window. A 3840x2160 internal target can be downsampled to a smaller
display, but a display below 3840x2160 cannot show all of those pixels at
native size simultaneously. Resize or maximize the game window after it opens
to use more of the screen; the presentation surface will resize, not prove
the size of the game's internal targets.

### ReGPU comparison scaling

`Start-ReGPUTest.ps1 -PerformanceProfile -ResolutionScale 1|2|4` uses the
same setting for the ReGPU comparison path. ReGPU does not expose a distinct
internal draw-scale field. The BFBC2 adapter therefore multiplies
`regpu::Config.width` and `height`, making ReGPU draw/output at 1280x720,
2560x1440, or 5120x2880 while the existing host window remains 1280x720.
This scales the whole ReGPU output path, including HUD and post-processing,
whereas ReXGlue's control scales guest draw targets. Treat it as the closest
available performance comparison rather than identical renderer semantics.

The ReGPU startup log records both sizes, for example `output 5120x2880 at 4x
scale (guest/host window 1280x720)`. Its renderer log must also say `scene at
100% of 5120x2880`; otherwise the requested trial is invalid. The fixed
performance profile and interpretation are documented in
[testing](./Testing.md#60-second-resolution-performance-profile).

On Windows with display scaling above 100%, the optional `-HighDpiAware`
switch requests a high-DPI compatibility layer for the game process:

```powershell
.\scripts\Start-GameplayTest.ps1 -Level SP_02 -GpuBackend d3d12 `
  -ResolutionScale 3 -HighDpiAware -DisableTextureOverrides -TimeoutSeconds 1800
```

This is an experimental presentation workaround, not a draw-scale setting.
Use it consistently in both runs when comparing 1x and 3x. The launcher
retains other process compatibility layers and restores its environment
immediately after starting the game; it does not change Windows settings.
Window, input, and multi-monitor behavior need further testing.

### Local 3x observation

On 2026-11-01, mission 2 was tested with D3D12 and texture overrides disabled
on an RTX 5070. The logs reported effective scales of 1x1 and 3x3 for the
corresponding runs. In one 3x gameplay frame, a debugger showed a 1280x720
guest swap source, a 3840x2160 scaled source texture, and a 3840x2160 guest
output. This measures that swap path, not every intermediate render target.

The game window was DPI-unaware at 96 DPI on a desktop using 144 DPI. In an
uninstrumented 3x run, its presentation surface changed from 1280x720 to
2293x889 after maximizing on the tested 3440x1440 desktop. With
`-HighDpiAware`, another 3x run reported a per-monitor-aware 144-DPI window
and a maximized 3440x1334 presentation surface. The 3x scale was confirmed
in that run's log, but its internal target dimensions were not separately
debugger-measured.

Both uninstrumented 3x runs reached gameplay and the launcher returned zero
after closing, but each logged a `BaseHeap::Release` error. The 1x baseline
also reported the existing shutdown watchdog and indirect-ringbuffer errors.
The instrumented run exited with `STATUS_DEBUGGER_INACTIVE` after the
debugger detached; that exit does not establish a normal gameplay failure.
Short saved-configuration probes closed during startup also produced access
violations in three runs. No sustained performance or image-quality claim is
established by these samples. See [test-window shutdown](./KnownIssues.md#test-window-shutdown).

## Xbox game settings: LOD and shadows

The Xbox configuration archive contains game settings separate from the host
renderer flags below. These are experimental observations for the supported
Xbox executable, not PC `settings.ini` options:

| Xbox setting | Observed baseline and test | Evidence and limitations |
| --- | --- | --- |
| `VisualTerrain.GeometryLodScale` | 200 to 250 | Both observed objects contained 250; the game read one and copied the value into another structure. |
| `WorldRender.ShadowmapViewDistance` | 100 to 150 | Two of three observed objects contained 150; the game read one of them for a calculation. The third remained at 100. |
| `Overgrowth.GlobalLodScale` | 1.0 to 1.5 | The game read the changed value, multiplied it by another factor, and stored the result. `Overgrowth.HiLodEnable` remained false. |

The reads were observed after the mission-2 intro in a separate, instrumented
1x run without texture replacements. A second terrain object had no observed
read during the short watch; that does not prove it is unused. These traces
show that the game processes the changed values, but do not establish which
draws are affected, the shadow-distance units, or whether larger numbers
increase visible detail or shadow distance. They are test values, not
recommended quality presets. The parser can also create tables for unknown
categories, so a successful launch after adding a line is not proof that the
game uses it.

The stock Xbox configuration also lists the following controls. Their effects
when changed have not been verified:

| Stock setting | Xbox configuration value |
| --- | --- |
| `Overgrowth.HiLodEnable` | `false` |
| `VisualTerrain.UndergrowthEnable`, `VisualTerrain.UndergrowthCellSideCount` | `true`, `7` |
| `VisualTerrain.UndergrowthCastShadowsEnable` | `1` |
| `WorldRender.MinScreenArea`, `WorldRender.MaxPointLightCount` | `0.015`, `1` |
| `Render.ShadowsEnable`, `Render.NiceShadowsEnable` | `true`, `1` |
| `Render.SkipMipmapCount` | `0` |
| `Render.DecalsEnable`, `Render.BlurEnable`, `Render.ForegroundBlurEnable` | `1`, `1`, `1` |

Names such as `WorldViewDistance` and `LodDistanceScale` occur in weather asset
metadata, but have not been established as ordinary settings-file controls.
Do not assume options from the PC executable or unrelated games work here.

### Try the observed values in an isolated file

Copy the current settings to a new file, or create an empty file if the original
does not exist. Edit the copy and ensure it contains only one assignment for
each value under test:

```powershell
$testSettings = Join-Path $env:TEMP "bfbc2-graphics-test.cfg"
Copy-Item -LiteralPath .\game\XenonGameSettings.cfg -Destination $testSettings
notepad $testSettings
```

For example, add these **unproven** test values to the copy:

```text
VisualTerrain.GeometryLodScale 250
WorldRender.ShadowmapViewDistance 150
Overgrowth.GlobalLodScale 1.5
```

Then start with 1x and change one variable at a time before trying 2x or 3x:

```powershell
.\scripts\Start-GameplayTest.ps1 -Level SP_02 -GpuBackend d3d12 `
  -ResolutionScale 1 -HighDpiAware -GameSettingsPath $testSettings `
  -TraceGuestMemory -TimeoutSeconds 1800
```

`-GameSettingsPath` **replaces** the source for the launcher's temporary
snapshot; it does not merge with `game\XenonGameSettings.cfg`. The launcher
adjusts the snapshot's level and menu entries, preserves the source, and
prints the run-log path. A default local PC texture pack is used on D3D12 if
installed; use `-DisableTextureOverrides` for a no-pack comparison and check
the log for replacements actually bound. See [texture overrides](./TextureOverrides.md).

### Memory and safety

`-TraceGuestMemory` logs the Xbox physical heap's reserved and unreserved
bytes every 10 seconds. It warns when sampled free space falls below 32 MiB.
This is a diagnostic heuristic, **not** an allocation guard: it can miss
short-lived peaks, and fragmented free space can cause allocations to fail
well before the warning. It does not measure host RAM, GPU memory, or the
driver's process budget. Monitor those separately and stop testing on memory
warnings, allocation failures, or sustained stalls.

The emulated physical heap is 512 MiB. Scaled host render targets and local
PC texture replacements also consume host and GPU resources; they do not
expand that guest heap. The SDK's default texture-cache soft and hard
thresholds are 2,048 and 4,096 MiB, plus 128 MiB per additional scale-area
unit. At 3x3 this is 3,072/5,120 MiB. These are eviction thresholds for
tracked textures, not total VRAM limits: in-flight textures and other D3D12
resources can exceed them. If preparing a PC replacement fails, the current
override path logs the error and retains the original texture binding; that
fallback cannot prevent failures elsewhere when the GPU is exhausted.
The local SDK also rejects fixed allocations that extend beyond a heap's page
table; this fixes an allocator bounds error, not memory exhaustion.

On 2026-11-01, before the allocator bounds fix, a short mission-2 D3D12 test
on an RTX 5070 combined effective 3x3 scaling, the three experimental values
above, and a seven-texture local PC pack. All seven replacements were bound;
after the intro skip the run remained responsive for roughly 79 seconds with
some movement. The planned
automated traversal stopped early when the window lost focus. The smallest
sampled guest physical free space was **157.6 MiB**. Per-process samples peaked
at **4,789.4 MiB dedicated GPU memory**, **249.2 MiB shared GPU memory**, and
**6,412 MiB private host memory**. System-wide GPU free memory reached
**1,033 MiB** on the 12,227 MiB card while other applications also used it.

A separate short 1x run without replacements and with baseline game settings
also sampled a minimum of 157.6 MiB guest free and peaked at 896.9 MiB
dedicated GPU memory. The runs changed several variables and did not follow
exactly the same path, so they do not isolate the cost of the settings or
textures. The combined run logged a `BaseHeap::Release` error on shutdown; the
baseline hit the existing shutdown watchdog. These samples do not establish
safe operation for longer play, other levels, larger texture packs, higher
settings, other GPUs, or fragmented guest memory. A later combined-run
present-cadence window averaged 66.67 ms per swap; performance at these
settings is not guaranteed. The instrumented 1x read-watch run also aborted
on the existing indirect-buffer assertion during shutdown; the debugger may
have affected timing.

After the allocator fix, a separate 2x smoke test with the same three values
and seven-texture pack reached gameplay and remained responsive for about
31 seconds after the intro skip. It sampled at least 156.2 MiB of guest
physical free space and peaked at 2,707.1 MiB dedicated GPU memory. Closing
the window again logged an indirect-ringbuffer error and triggered the
shutdown watchdog. A post-fix 3x run was not repeated because other
applications had reduced the available GPU headroom.

## Other available controls

These are runtime flags for a normal executable launch. They are listed as
options to compare **after** testing draw resolution, not as fixes for the
known rendering defects.

| Setting | Example | Effect and limitations |
| --- | --- | --- |
| Texture filtering | `--anisotropic_override=5` | Overrides eligible textures at 16x. Values are `-1` no override, `0` off, `1` 1x, `2` 2x, `3` 4x, `4` 8x, `5` 16x; the value is not the sample count. |
| Post-process antialiasing | `--swap_post_effect=fxaa` | Accepts `none`, `fxaa`, or `fxaa_extreme`; this filters the output and may soften it. |
| Guest 2x MSAA handling | `--native_2x_msaa` | Enables native handling when the guest requests 2x MSAA; it does not force the game to request it. Use `--no-native_2x_msaa` for a comparison. |
| Presentation filter | `--present_effect=bilinear` | Controls presentation, not scene resolution. The currently tested build has FidelityFX disabled, so CAS and FSR are not available in that build. |
| Synchronization and FPS | `--vsync`, `--show_fps_counter` | Vsync affects presentation timing; the counter reports guest FPS. Neither changes the game assets or draw resolution. |
| Backend | `--gpu_backend=d3d12` | Selects `d3d12`, `vulkan`, or `auto`. Texture overrides currently work only on D3D12. |
| Local texture pack | `--no-texture_overrides` | Disables optional PC texture replacements independently of draw scale. See [texture overrides](./TextureOverrides.md). |

For example, to try 16x anisotropic filtering during the normal startup flow:

```powershell
.\out\build\win-amd64-debug\bfbc2_recomp.exe `
  --game_data_root="$PWD\game" --mnk_mode --mnk_capture_mouse --anisotropic_override=5
```

To try FXAA instead, replace the last flag with `--swap_post_effect=fxaa`.
Keep other settings fixed when comparing; the runtime environment can override
command-line flags.

## Guest mode and window size

`--resolution=4k` is a preset for the **guest video mode and startup window**;
it is not equivalent to `-ResolutionScale 3`. For example:

```powershell
.\out\build\win-amd64-debug\bfbc2_recomp.exe `
  --game_data_root="$PWD\game" --mnk_mode --mnk_capture_mouse --no-fullscreen --resolution=4k `
  --resolution_scale=1 --draw_resolution_scale_x=1 --draw_resolution_scale_y=1
```

Absent overriding video-mode or window settings, this requests a 3840x2160
guest mode and startup window with 1x draw scaling; game support and
performance at that mode have not been established. The three scale flags
prevent saved per-axis settings from overriding the 1x request, but runtime
environment variables still take precedence. Combining a 4K guest mode with
a draw scale above 1 can request substantially more than 4K for some targets.

`--window_width` and `--window_height` specify the startup window in logical
pixels, while `--video_mode_width` and `--video_mode_height` specify the mode
reported to the guest. They are not fully independent in the current SDK:
when a video-mode value equals its default, a non-default window dimension
can also be used as the corresponding guest dimension. Explicitly passing
the default 1280x720 video-mode values does not prevent that fallback.
Non-default video-mode values can likewise affect the initial window size.
Prefer resizing the window after startup for the first scaling comparison.

Readback, tiled-memory, bindless, and fuzzy-alpha switches are diagnostic
comparisons, not general graphics-quality settings; see
[Renderer comparisons](./Testing.md#renderer-comparisons).

## BC2 weather and ambient precipitation hooks

The weather controls in [GraphicsOptions](../GraphicsOptions.md) use guest hooks
implemented in `src/bfbc2_weather.cpp` and `src/bfbc2_precipitation.cpp`. Title
Update 6 addresses and their Multiplayer Update 3 and base-game counterparts are
listed in `config/dlc/83201ac8.toml`, `config/dlc/83200e28.toml` and
`config/game_functions.toml`.

* **Fog:** the weather renderer update reads `DynamicFogData.Density` from the
  active fog object (`Fog+0x80`) and stores it into its render parameters at
  `+0xf0` (`0x833C1260` in TU6). `Bfbc2WeatherFogDensity` scales that value.
  Weather draw tests `WeatherState.ApplyFog` (`0x833C25E0`); when the fog setting
  is zero, `Bfbc2WeatherFogApply` clears that flag as well. SP02's gameplay
  weather states use a density of `0.1`; the bundled default state uses `0`.
* **Clouds:** weather draw gates its volumetric cloud path on
  `WeatherSystem+0x2e` (`0x833C1918` in TU6). `Bfbc2WeatherClouds` overrides the
  loaded gate byte.
* **Sky:** weather dispatch gates draw entries on `WeatherSystem+0x2d`
  (`0x833C2EF0` in TU6). `Bfbc2WeatherSky` overrides that byte; this covers the
  weather draw entries, so disabling sky also hides clouds.
* **Sun:** the active `DynamicSunData` at `WeatherState+0x60` has `Color`
  (`+0x20`), `Direction` (`+0x30`), `Theta` (`+0x40`), `Gain` (`+0x44`), `Phi`
  (`+0x48`) and `Size` (`+0x4c`). The weather renderer update splats `Gain`
  into `v10` at `0x833C121C` (TU6, after `vspltw v10,v11,0`) and multiplies
  `Color` by it; `Bfbc2WeatherSunUpdate` scales that splatted gain. Weather
  draw merges `Color` and `Gain` into the uploaded sun constant `v1` at
  `0x833C234C` (TU6, after `vrlimi128 v1,v11,3,2`); `Bfbc2WeatherSunDraw`
  scales that gain lane. Both hooks only change the loaded vector.
* **Ambient precipitation:** emitter wrapper lookup (`0x82F70088` in TU6) reads
  the definition Name string at definition `+0xb8`. `Bfbc2EmitterLookup` tags
  wrappers whose full name has an ambient path or `em_amb_` basename and whose
  basename contains `_snow` or `_rain`; non-ambient effects and scripted
  `cutscene`, `satcrash`, `impact` and `destruction` names are excluded. When
  precipitation is off, `Bfbc2EmitterCreated` and `Bfbc2EmitterUpdate` clear
  spawning bit `0x20` of emitter byte `+0xd0`, and `Bfbc2EmitterRender` clears
  it from the loaded render flags. The game's own expiry logic uses the same
  bit, so cleanup, update and lifetime continue normally. Scripted and
  non-ambient snow/rain effects are outside this filter.

The three hook files only read the settings cvars
(`bfbc2.bfbc2_fog`, `bfbc2.bfbc2_clouds`, `bfbc2.bfbc2_sky`,
`bfbc2.bfbc2_sun`, `bfbc2.bfbc2_precipitation`) and do not modify
`XenonGameSettings.cfg`.
