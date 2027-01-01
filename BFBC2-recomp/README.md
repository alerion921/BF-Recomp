# Battlefield: Bad Company 2 Recomp

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

A native PC recompilation of the Xbox 360 version of Battlefield: Bad
Company 2, built with the ReXGlue runtime and native-rendering interfaces
used by [Skate 3 Recomp](https://github.com/mchughalex/skate3recomp).

This repository contains no game code or assets. You must provide your own
legally obtained disc image. Extracted assets and generated recompilation output
are intentionally ignored by Git.

> [!NOTE]
> **Why the Xbox 360 version?**
>
> Bad Company 2 already shipped on PC, so why recompile the console release
> instead?
>
> 1. **Portability.** Static recompilation turns the game's PowerPC code into
>    portable C++ that runs on a host runtime. The PC release is a Windows
>    x86 binary tied to Windows and Direct3D, and there is no source code to
>    port it from. Going through the console version gives a path to other
>    operating systems and CPU architectures.
> 2. **Input mapping.** The original game exposes per-seat actions. The PC
>    vehicle controls write these actions directly from keyboard and mouse input.
> 3. **Existing frameworks did much of the heavy lifting.** ReXGlue provides
>    the PowerPC recompiler, the Xbox 360 kernel and the Xenos GPU emulation.
>    [Skate 3 Recomp](https://github.com/mchughalex/skate3recomp) provided
>    the native-rendering interfaces. Nothing comparable exists for turning
>    an x86 PC binary into a portable, modifiable codebase.
>
> Further reasons:
>
> - **A fixed hardware target.** Every Xbox 360 has the same CPU, GPU, memory
>   layout and kernel interface, so the runtime matches one well-documented
>   machine rather than many PC configurations.
> - **A codebase you can change.** The recompiled output is ordinary C++ with
>   hooks. Fixes, higher resolutions, texture replacements and new renderers
>   are added as source changes and runtime settings, not by patching a
>   shipped executable.

## Status

The campaign is playable: multiple single-player levels have been played
through without issues.

- Rendering uses ReXGlue's emulated Xenos pipeline with D3D12 and Vulkan
  backends.
- ReGPU is an experimental Direct3D 12 alternative with DLSS, FSR,
  AMD frame generation and DXR contact shadows and ambient occlusion.
  The default ReXGlue renderer supports local PC texture replacements on
  Direct3D 12. The native static renderer is a separate diagnostic.
- Not every level and setting combination has been tested. Remaining
  rough edges, such as errors when the game shuts down, are tracked in
  [Known issues and investigations](docs/Implementation/KnownIssues.md).

## Setup

See the [setup guide](docs/Implementation/SdkSetup.md) for the supported disc,
prerequisites, extraction, code generation, and Windows build steps.

The SDK patch series applies cleanly to a fresh checkout, but rerunning the
initializer on an already initialized SDK is not supported. See the
[setup limitation](docs/Implementation/SdkSetup.md#known-setup-limitation).

## Running

Start the player-facing launcher:

```powershell
.\Start-Launcher.bat
```

The batch file starts
`.\out\build\win-amd64-debug\bfbc2_launcher.exe`. Choose the extracted game
folder containing `Default.xex`, configure the General, Graphics, and Input &
Audio tabs, and select **Launch Game**. Settings are saved in
`bfbc2_recomp.toml` beside the executable. The Graphics tab includes backend,
resolution, render scale, texture filtering, post-process AA, native guest 2x
MSAA, local texture overrides, fullscreen/display, vertical sync, and FPS
counter controls.

The Developer tab provides one-shot Normal frontend, Skip Splash, and direct
`SP_01` through `SP_04` launches. It can skip supported `SP_02`/`SP_04`
mission intros, force a window, or enable native-renderer diagnostic modes.
Developer choices are not saved. Direct-map settings are overlaid in memory
without changing `game\XenonGameSettings.cfg`.

The launcher uses a menu-enabled, in-memory copy of `XenonGameSettings.cfg`.
It removes any test-level overrides from that copy without changing the
original file. It also enables fast resolve readback, which is required for
SP_01's rendered scene rather than only its text and HUD overlays.

Press **F1** while the game is running to open the in-game settings menu.
On ReGPU the same controls open in an owned panel over the game. Video,
controls and audio settings save as you change them. Changes under
**ReGPU → Graphics** take effect on the next launch. Opening settings
does not pause the simulation.
See [Launcher and in-game settings](docs/Implementation/LauncherAndRuntimeSettings.md)
for the complete startup/runtime split.

Under **F1 → Video**, **Unlock gameplay FPS** uses the game's elapsed-time
clock for client frames. It defaults to on. The Direct3D 12 gameplay limit
sets a ceiling on presentation while the simulation keeps its original tick
rate. The main menu defaults to 30 FPS. Choose 60 FPS or **Follow gameplay**
to change it. Turn off **Unlock gameplay FPS** to restore console timing.

Bad Company 2's **F1 → Picture** and **F1 → Effects** hold its own
NativeXRenderer controls: field of view, film grain, midtone and shadow
brightness, texture detail, ambient occlusion and shadow resolution. They
are saved in BC2's config and do not change the shared BF1943 or Bad
Company 1 settings.

See [Graphics and upscaling](docs/GraphicsOptions.md) for the differences
between ReXGlue and ReGPU, the 1440p presets, and how to read the FPS overlay.

Focus the game window and press Enter at the title screen. Mouse capture uses
native relative motion on Win32 and SDL and releases automatically when the
window loses focus or a host overlay takes input. Mouse-and-keyboard mode and
capture are enabled by default in the launcher and by both campaign test
scripts.

Open **F1 > Controls** to change the PC layout. Click a key to replace it,
right-click to remove it, or use **+** to add an alternative. Vehicle and
helicopter movement bindings are independent. Shared seat and camera keys
change across the vehicle tabs.

Campaign prompts use the first key assigned to the action under **Controls**.
For example, Crouch shows Ctrl by default, while Look around uses the mouse.
Binoculars use **Binoculars / special equipment**, not the multiplayer Spot key.

| Action | Default |
| --- | --- |
| Move, sprint, crouch | WASD, Shift, Ctrl or C |
| Jump or deploy parachute | Space |
| Use, enter or leave a vehicle | E |
| Fire, aim or detonate, melee | Left, right, middle mouse |
| Reload, throw grenade | R, F |
| Switch weapon | Mouse wheel, 1 or 2 |
| Primary and secondary gadgets | 3 and 4 |
| Spot or give an order, scoreboard, campaign binoculars | Tap Q, hold Tab, 5 |
| Pause, confirm, back | Escape, Enter, Backspace |
| Drive, aim turret | WASD, mouse |
| Helicopter altitude, yaw, roll and pitch | W/S, A/D, mouse X/Y |
| UAV altitude on supported layouts | R/F |
| Vehicle fire or horn, secondary action | Left and right mouse |
| Vehicle camera, snap view, zoom | C, V, Z |
| Seek driver, passenger or gunner | 1, 2, 3 |
| Cycle available seats | 4 or 5 |

Under **Controls > Menu shortcuts**, assign primary and alternate keyboard keys
or reset just the menu bindings. Prompts show the first bound key.
By default, use arrows or WASD to navigate menus, Enter or Space to confirm, Escape
or Backspace to return, and Q/E to change tabs. Click a row to select it,
right-click to go back, or scroll with the wheel. R, Y and F activate
the additional actions shown on each page. Gameplay bindings are separate.
When **Enter battle** appears after loading, use Confirm (Enter or Space by
default) or click it. During play, Pause / menu (default Escape) opens the
menu on foot or in a vehicle. On the deploy and kit screens, Change focus /
match menu (default Tab) opens it and Back (default Escape) goes back.

The live scoreboard shows dead players in red until they revive or respawn.
While holding the scoreboard key, right-click to free the mouse, click a
player and choose **Add as friend** to save them to your local friends list.
Right-click again to return to aiming.
Round results keep their normal colors. In Rush and Squad Rush the attacker
or defender banner plays only at the start of your first deployment each round.

The multiplayer death screen keeps the game's own tips. If a custom map
provides no tip or shows a placeholder, the PC HUD rotates through available
objective, mode and squad advice from the installed game. Rush and Squad Rush
use the player's attacking or defending role for objective tips. If the mode
or role is unknown, the HUD skips advice that depends on it.

The native gameplay input hooks cover the base game, Update 3 and Title
Update 6. The PC menu bridge targets Title Update 6.

**1:1 infantry mouse aim** is enabled by default. Use mouse capture for raw
relative movement. At `mnk_sensitivity = 1.0`, each mouse count turns the view
by 0.07 degrees on foot. `mnk_ads_linked = true` (the default) keeps the same
turn distance when zoomed. With it off, `mnk_ads_sensitivity` is used while
aiming, on the same scale.
`mnk_invert_y` reverses vertical movement. The game still applies its own
pitch limits. Vehicles always use native keyboard
and mouse input. Helicopters use W/S for altitude, A/D for yaw and mouse
movement for pitch and roll.

Use `--mnk_sensitivity=<value>` to tune look speed. Bindings are cvars such as
`--keybind_b=E,C` and accept comma-separated alternatives. Mouse button names
are `LMB`, `RMB`, `MMB`, `Mouse4`, and `Mouse5`.

For direct launches, automation, or troubleshooting, the equivalent normal
flow is:

```powershell
.\out\build\win-amd64-debug\bfbc2_recomp.exe `
  --game_data_root="$PWD\game" `
  --normal_frontend_settings `
  --readback_resolve=fast `
  --mnk_mode `
  --mnk_capture_mouse
```

For the repeatable mission-2 campaign test, use:

```powershell
.\scripts\Start-GameplayTest.ps1 -Level SP_02
```

This starts windowed, uses an isolated settings snapshot, and automatically
skips the recognized mission-2 intro. See [Gameplay testing](docs/Implementation/Testing.md)
for other launch and diagnostic options.

To run the incomplete native static-rendering diagnostic:

```powershell
.\scripts\Start-NativeRenderingTest.ps1 -TimeoutSeconds 100
```

This mode is for renderer bring-up, not normal play or performance claims.

## Documentation

- [Setup and SDK initialization](docs/Implementation/SdkSetup.md)
- [Gameplay and regression testing](docs/Implementation/Testing.md)
- [Graphics settings and resolution scaling](docs/Implementation/GraphicsSettings.md)
- [Launcher and in-game settings](docs/Implementation/LauncherAndRuntimeSettings.md)
- [Local PC texture overrides](docs/Implementation/TextureOverrides.md)
- [ReGPU feasibility and integration plan](docs/Implementation/ReGPUPlan.md)
- [Known issues](docs/Implementation/KnownIssues.md)
- [Architecture](docs/Architecture.md) | [Rendering](docs/Rendering.md) |
  [File formats](docs/FileFormats.md) | [Networking](docs/Networking.md)
- [Upstream SDK notes](docs/UpstreamNotes.md) |
  [Recompilation project survey](docs/RecompProjects.md)
