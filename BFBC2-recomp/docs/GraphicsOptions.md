# BC2 graphics and upscaling

Use **Bad Company 2 → Settings → Display → Renderer** in BF Recomp Launcher.
Exit the game before changing launcher settings. Saved settings take effect
on the next launch. ReXGlue remains the default.

| Feature | ReXGlue | ReGPU (experimental) |
| --- | --- | --- |
| API | Direct3D 12 or Vulkan | Direct3D 12 |
| Scaling | Bilinear, CAS, FSR 1 on the final picture | FSR 1, FSR 3 or DLSS before the HUD when a scene is detected |
| Anti-aliasing | Game MSAA handling and optional FXAA | 1×, 2×, 4× or 8× with scaling off, subject to device support |
| Image controls | Dithering, sharpening, texture filtering | Local contrast, six looks, brightness, saturation, texture filtering |
| Settings | Launcher and F1 | Launcher and F1 in an owned window above the game |
| Frame generation | Unavailable | AMD FidelityFX with DLSS or FSR 3 |
| Ray tracing | Unavailable | DXR 1.1 contact shadows and ambient occlusion |
| Texture replacements | Direct3D 12 | Unavailable |
| FPS overlay | Average and worst frame time, GPU waits, optional breakdown | Base FPS, upscaler, FG and DXR activity between shader compilation messages |

## Two starting points for 1440p

* **ReXGlue** — choose 1440p output and the **Fast** rendering preset.
  This requests 1× console rendering with FSR 1 on smaller images.
  **Balanced** restores 2× with bilinear presentation. **Sharp** uses
  2× with CAS. **Ultra** requests 3×. Changing only the output filter
  does not reduce the scene's draw resolution.
* **ReGPU** — choose 1440p output, **DLSS** and **Quality** on RTX.
  **Balanced** and **Performance** lower scene resolution further.
  **Native AA** requests DLAA with DLSS or native-scale AA with FSR 3.
  FSR 1 uses Quality for that option. Scene upscaling disables extra MSAA.
  ReGPU uses the output dimensions directly, independent of ReXGlue's
  draw scale. Its first launch may take longer while it caches shaders.

Turn on **Show FPS** to see the actual scaling path. ReGPU identifies
the end of the 3D scene from Xbox render-target copies. BC2 may have several
full-screen passes. The first one may be wrong for some levels or effects.
Motion vectors are reconstructed from matching draws. Watch for ghosting,
missing effects and HUD artifacts. The renderer can fall back to FSR 1
or native output on unsupported frames. The active method is shown after
dispatch, and `regpu.log` records initialization and fallback messages.
Look and picture adjustments affect the entire finished frame, including
the HUD. Stock at 1.0 brightness and saturation with contrast disabled
skips that pass.

## Vulkan and level loading

Choose **Display → Renderer → ReXGlue**, then **Graphics API → Vulkan**.
Existing renderer selections are preserved. ReGPU uses Direct3D 12.
The launcher build applies the ReXGlue SDK patch as well as the ReGPU
patches. A standalone SDK checkout needs the updated Initialize-Sdk script.

With **Performance → Vulkan pipelines → Background**, BC2 translates stored
shaders in parallel and queues stored pipelines separately from live draws.
The graphics thread still reads the cache and joins translation workers.
**Pipeline workers** controls concurrency. **Auto** uses half the logical
processors, up to eight. **Texture cache** sets soft and hard limits for
ReXGlue. Larger limits can help if textures are being evicted frequently.
Change worker count before launch or save it in **F1 → Graphics** and restart.

On clean shutdown BC2 saves the Vulkan driver's pipeline cache under
`cache/shaders`. Different GPU and driver versions use separate files.
The existing shader descriptions are retained. A first visit to a level can
still require new shaders, and asynchronous draws may skip an incomplete
frame. **Synchronous** is available for comparison.

Vulkan background mode and ReGPU Automatic both detect successful guest
opens of `level-00.fbrb`, including DLC and rotations, ignoring shared
archives. At the next swap, each gives stored pipelines a 1.5 second
loading budget and continues outstanding work in the background. A single
driver call, translation or disk read can extend this budget. This only
prepares work known to the cache. Gameplay can still encounter new variants.

The Vulkan gameplay cap uses the unlocked client clock. The menu uses the
lower enabled rate. V-Sync requests FIFO presentation and changing it in F1
recreates the Vulkan swapchain. A separate [vertex fetch patch](Implementation/KnownIssues.md#rexglue-vulkan-weapons-and-skinned-models)
addresses a dropped-draw path for weapons and skinned meshes. Visual
confirmation is pending. ReGPU's temporal effects remain Direct3D 12 only.

## ReGPU shader preparation

Set **Prepare shaders** under **Performance** in the launcher or **F1 → Graphics**
in the game. F1 changes take effect at the next launch.

| Setting | Preparation policy |
| --- | --- |
| Automatic (default) | Restore recorded pipelines incrementally, including motion variants. Sample loaded shader objects on a worker during startup and map transitions. Skip archive scans. |
| Selected map | Scan the hosted map, the advertised map when available, or the configured package level (normally SP_01) before play. |
| All multiplayer | Every multiplayer level in the active package manifest, even when opening the game without a server address. |
| All installed maps | Multiplayer and campaign levels in the active package manifest. |

The optional multiplayer scan includes mode variants, Onslaught, Vietnam and other installed DLC.
It skips common archives and deduplicates identical shaders across levels.
The multi-map index uses the active package revisions. BC2 rebuilds it when
the set changes or the index fails to load. The per-level prewarm script
continues to prepare just its requested cache group.

Budget extra time and disk space for explicit archive scans. A cold cache across
many levels could take hours and several GiB, especially with DLSS or FSR 3
motion shaders. The combined set has not been benchmarked. Hosting and joining
wait for the renderer to finish its first swap. Later launches reuse
compiled shaders and recorded pipelines. The game can still generate new
shader variants and pipeline combinations during play.

**Optimize shader bytecode** asks the Direct3D compiler to optimize
shaders, including replacements for standard cached bytecode. This can
take substantially longer on the first run and defaults to off.

**Shader compilation** (`bfbc2_async_shaders`, ReGPU) defaults to
Background. A draw whose shader or pipeline is still compiling is skipped,
and the object appears a moment later. With Wait, each draw blocks the
renderer. A cold multiplayer map has about 200 new shaders at 0.3-1.5 s each,
which froze the join screen. Explicit `REGPU_ASYNC_SHADERS` /
`REGPU_ASYNC_PIPELINES` environment values take precedence.

**Show FPS** reports base FPS before frame generation. **GPU** is the mean
time between GPU timestamps, which can include gaps between submissions.
**Build** measures time spent waiting for shaders or building and waiting
for pipelines on the rendering thread. **Max** is the slowest frame in
the last sampling window. The times overlap. The `BC2 timing` lines in
`regpu.log` also include fence waits, swaps, draw counts and new compiles.

## ReGPU effects and F1

Press **F1** to bring up the settings panel. **F1** or **Escape** closes
it. The panel takes keyboard and mouse focus and uses its own surface so
frame generation does not interpolate the controls. The game continues
running. Video controls such as V-Sync and the gameplay limit update on
the next swap. **F1 → Graphics** saves settings for the next game launch.

Both effects default to off. Use **DLSS → Quality** or **FSR 3 → Quality**
as a starting point. If you select Off or FSR 1, enabling either effect
requests FSR 3 Native AA for that session and disables extra MSAA. Your
saved upscaler selection remains intact. Effects require a successful
temporal pass with depth covering the entire render area.

* **Upscaling → Frame generation** uses the AMD FidelityFX Direct3D 12
  swap chain. **FG** indicates a recent successful interpolation callback.
  The number in the panel measures real game frames. Input and simulation
  still run at the base rate. Interpolation uses the final frame, including
  the HUD, so text and crosshairs may show artifacts. Loading screens and
  missing scene inputs can interrupt generation.
* **Graphics → Ray tracing** builds a view-space triangle mesh from the
  current depth image. The GPU traces rays against it before the HUD.
  **Contact shadows** uses a camera-relative light. **Ambient occlusion**
  traces four directions per pixel and can reduce base FPS. **Both** enables
  both passes. **DXR** indicates that the commands were recorded. Hidden
  geometry cannot cast shadows. Depth edges, thin objects and changes to
  the camera can cause missing or unstable shadows.

## Picture and Effects in BC2

BC2's **Picture** and **Effects** tabs (in the launcher and under **F1** in
the game) contain BC2's own NativeXRenderer controls and BC2 game settings.
They are saved in `bfbc2_recomp.toml` and are independent of BF1943 and Bad
Company 1's linked settings. Controls marked live apply while playing; the
rest apply after restarting BC2.

* **Picture**
  * **Field of view** widens the game's view without changing aim or scope
    zoom.
  * **Motion blur** and **Foreground blur** control BC2's own blur passes
    (`Render.BlurEnable` and `Render.ForegroundBlurEnable`). **Game** leaves the
    game's configured value unchanged.
  * **Shadows**, **High-quality shadows** and **Shadow distance** control BC2's
    world shadows (`Render.ShadowsEnable`, `Render.NiceShadowsEnable` and
    `WorldRender.ShadowmapViewDistance`). **Game** leaves the game's configured
    value unchanged. The game's normal shadow distance is about 100 to 150.
  * **Film grain** scales the grain from BC2's final color pass; 0 disables
    it and 1 restores the original strength.
  * **Midtone brightness** and **Shadow brightness** adjust the display
    gamma ramp without changing pure black or white.
  * **Texture detail bias** sharpens or softens scene textures. **Upscaler
    texture bias** adds extra bias when DLSS, DLAA or FSR 3.1 is active.
* **Effects**
  * **Camera shake** scales the game's shake curves from blasts and hits.
  * **Ambient occlusion** adds contact shadows to the main 3D view, with
    radius, strength, fade-out luminance, resolution, denoise passes, denoise
    blur, animated grain and a toggle that spares the light of translucent
    effects.
  * **Shadow resolution** raises shadow map resolution above the render
    scale.
  * **Plant wind** controls BC2's overgrowth wind animation
    (`Overgrowth.WindEnable`). **Game** leaves the game's configured value
    unchanged.
  * **Fog thickness** scales BC2's weather fog density. 1.00 is the game's
    own, 0 disables fog.
  * **Clouds** controls BC2's weather cloud layers. **Game** leaves the
    weather's configured setting unchanged.
  * **Sky** controls BC2's weather skydome. **Game** leaves the weather's
    configured setting unchanged. Off also hides clouds because they share
    the weather pass.
  * **Sun brightness** scales BC2's weather sun intensity. 1.00 is the
    game's own and 0 disables the sun.
  * **Rain and snow** controls BC2's ambient precipitation emitters. Off stops
    ambient rain and snow emitters such as snowflakes, snow or rain mist and
    their cloud emitters; particles already in the air fade out. Switching
    back On may need a level reload. Scripted cutscene, impact and destruction
    snow or rain effects are not changed.

The fog, cloud, sky, sun and precipitation controls apply live in F1 and are
saved for the next launch from the launcher or F1.

The BC2 game-setting controls are written into the launch-time copy of
`XenonGameSettings.cfg`; changing them requires restarting BC2.

BC2 has blood effects of its own; `bfbc2_blood` (off, game, more) changes them.
It does not include BF1943 and BC1's HDR, ultrawide HUD, ray
tracing, or water and other atmosphere controls. Its fog, cloud, sky, sun and
ambient rain and snow controls affect BC2's own weather rendering.

## Comparison with BF1943 and Bad Company 1

BF1943 and Bad Company 1 share a Xenia Vulkan renderer and launcher
settings. BC2 uses different rendering code. Some settings rely on
recognizing specific game shaders, which even varies between 1943 and BC1.

| Launcher feature | BF1943 and BC1 | BC2 |
| --- | --- | --- |
| Upscaling | FSR, FSR 3, DLSS, Auto, CAS, Off | Choose the method directly on the appropriate renderer above |
| Frame generation | FSR 3.1 on Vulkan | FSR 3.1 frame generation on NativeXRenderer; DLSS frame generation on Direct3D 12 |
| Picture | Looks (Stock, Enhanced, Vivid, Toon, Noir, WW2), motion blur, HDR, sharpness and grain | Looks, FOV, motion blur and foreground blur, shadow toggle/quality/distance, film grain, brightness, sharpness and texture detail (NativeXRenderer and BC2 settings) |
| Camera and display | FOV, motion blur, HDR and ultrawide HUD controls | FOV and motion blur; HDR and ultrawide HUD have not been ported |
| Shadows and atmosphere | Shadow detail and distance, ambient occlusion, fog, clouds, light shafts and more | Ambient occlusion with its shape controls, shadow map resolution, BC2 shadow controls, plant wind, fog thickness, sky, clouds, sun brightness and an ambient rain and snow toggle; water, light shafts and other atmosphere controls have not been ported |

BC1 retains the game's world sun shadows because BF1943's ray tracing
uses different mesh shaders. It also hides BF1943's plant wind control.
The BC2 integration does not include those ray tracing shaders; its plant
wind control drives BC2's own overgrowth setting instead.

## Diagnosing uneven frames

With ReXGlue and Direct3D 12 use **F1 → Graphics**. The FPS overlay
reports mean and maximum complete frame intervals over the last second.
**Wait** covers GPU fence waits on the graphics thread for the latest
frame. It can overlap other work. **Detailed GPU timings** adds draw
and resolve information and has some overhead. **Log frame pacing**
records timing variation every 600 swaps.

**Reduce GPU waits** is on by default. In fast resolve mode, when the
previous copy is still queued, BC2 waits for that copy's fence. Newly
allocated, undersized or unsubmitted slots retain the existing fallback.
Turn the option off to compare. **Submit each command buffer** retains
the original submission frequency. Clearing it batches work and can
increase latency. The launcher also offers an optional one- or two-frame
DXGI presentation queue. These controls are independent of simulation
timing and the gameplay FPS limit.

## Build integration

Current launcher builds compile BC2 for ReXGlue with ReGPU disabled:
CMake forces `BFBC2_ENABLE_REGPU` off, and the launcher passes
`-DBFBC2_ENABLE_REGPU=OFF -DBFBC2_GRAPHICS_PACK=OFF`. ReGPU sources and
its Direct3D 12 effects remain in the tree for reference and older
experimental builds, but their settings are not active in current builds.
