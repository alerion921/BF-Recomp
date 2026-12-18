# Launcher and in-game settings

BFBC2 Recomp separates settings that are consumed during startup from settings
that have been verified safe to change while the game is running.

## Launcher

Start the native Windows launcher from the same directory as the game
executable:

```powershell
.\out\build\win-amd64-debug\bfbc2_launcher.exe
```

The launcher is divided into four tabs:

- **General:** the extracted game folder. The selected folder must contain
  `Default.xex`.
- **Graphics:** Automatic, Direct3D 12, or Vulkan backend selection; base
  resolution; internal render scale; anisotropic filtering override;
  post-process AA; fullscreen and monitor selection; vertical synchronization;
  native guest 2x MSAA handling; local texture overrides; and the FPS counter.
- **Input & Audio:** XInput or SDL controller input, mouse-and-keyboard mode,
  relative mouse capture, and audio device buffer size.
- **Developer:** one-shot launch behavior described below.

The launcher saves the values from General, Graphics, and Input & Audio to
`bfbc2_recomp.toml` beside
`bfbc2_recomp.exe`, then starts that executable. It preserves unrelated TOML
keys so advanced settings can coexist with the curated launcher options. The
file is replaced atomically to avoid leaving a partially written
configuration.

Resolve readback is intentionally not exposed. The launcher always passes
`--readback_resolve=fast`; disabling resolve readback makes SP_01's 3D scene
nearly black while text and HUD overlays remain visible.

For a normal launch, the launcher passes
`--normal_frontend_settings=true`, `--readback_resolve=fast`, and a
one-second-flush `bfbc2_recomp.log` beside the executable. The persistent log
preserves the final runtime diagnostics if startup fails. The game reads a
private, in-memory copy of `XenonGameSettings.cfg` with
`Client.LoadMenu` enabled and the `Client.Level` and `Server.Level` test
overrides removed. All other settings are preserved, and the original file is
not modified. Fast resolve readback is required for SP_01's scene composition;
without it, the 3D scene is nearly black while text and HUD overlays remain
visible. A missing settings file is treated as an empty file; unreadable or
malformed files cause startup to fail with a diagnostic.

### One-shot Developer launches

Developer choices are read only when **Launch Game** is selected. **Save
Settings** ignores them, and they are never written to
`bfbc2_recomp.toml`.

The launch modes are:

- **Normal frontend:** the complete `Default.xex -> Splash.xex -> Game.xex`
  startup path.
- **Skip Splash:** loads `Game.xex` directly, then presents the normal
  frontend.
- **Direct campaign map:** loads one of the validated `SP_01` through `SP_04`
  maps directly through the stock single-player startup path.

Direct-map launches use a private, read-only, in-memory copy of
`XenonGameSettings.cfg`. The copy disables menu loading and selects the
requested client and server level. Comments, unrelated settings, line endings,
and any UTF-8 byte-order mark are preserved; the source file is never changed.
Automatic mission-intro skip is currently supported only for `SP_02` and
`SP_04`, so the control is disabled for `SP_01` and `SP_03`.

**Force windowed** overrides fullscreen for that launch only. Native renderer
`diagnostic`, `overlay`, and `static` modes are also one-shot and are primarily
meaningful on Direct3D 12; Vulkan yields those modes to emulation.

Renderer, resolution, fullscreen, monitor, controller-backend, and
audio-buffer changes require a new launch. Vertical synchronization and the
mouse-and-keyboard options also appear in the launcher so their initial values
can be selected before the game starts, even though they are safe to change
later.

Command-line arguments override saved configuration values. The deterministic
test scripts continue to pass explicit arguments and use isolated game-setting
snapshots where required. `--gameplay_test_settings_root`,
`--normal_frontend_settings`, and `--direct_campaign_settings_level` are
mutually exclusive; combining them fails explicitly instead of silently
choosing one settings source.

## In-game menu

Press **F1** to open or close the in-game settings menu. The menu contains
only curated settings whose ReXGlue cvars are marked for hot reload:

- **Video** includes vertical synchronization, the FPS counter, texture filtering,
  client frame timing, the Direct3D 12 presentation limit and a main menu limit.
- **Controls:** mouse-and-keyboard mode, mouse capture and sensitivity,
  controller vibration, and the standard keyboard/mouse bindings.
- **Audio:** mute.

Changes apply immediately and are saved automatically to
`bfbc2_recomp.toml`. If persistence fails, the runtime value is reverted and
the menu reports the error.

Opening the menu releases relative mouse capture. ReXGlue suppresses guest
gameplay input while ImGui owns keyboard or mouse input, then restores normal
input when the menu closes. The menu does not pause the game simulation.

### Frame timing

The Game and GameDlc hooks select the game's elapsed-time timer mode for
the main client when `bfbc2_realtime_frames` is enabled (the default).
The game still derives simulation ticks from its own clock. The server
job and the secondary clock keep their original modes. Disabling the setting
restores the original mode selection on the next client frame.

The existing `d3d12_present_frame_limiter` and
`d3d12_present_frame_limiter_fps` settings control presentation.
`bfbc2_menu_fps` adds a main menu ceiling of 30 FPS by default. Set it
to 60 for a faster menu or 0 to follow gameplay. Opening F1 during a match
does not switch to the main menu ceiling.

## Safety boundary

ReXGlue assigns each cvar one of three lifecycle states:

- **Hot reload:** may be changed by the in-game menu.
- **Requires restart:** may be saved by the launcher but is not changed in a
  running process.
- **Initialization only:** fixed before the affected subsystem is created.

The menu enforces this metadata independently of which controls it displays.
Unknown settings, commands, restart-required values, and initialization-only
values are rejected by the live-settings path. This prevents a future UI
change from accidentally mutating a renderer, window, input device, or audio
device setting after its subsystem has initialized.

## RecompLauncher

[`recomplauncher.json`](../../recomplauncher.json) lets
[RecompLauncher](https://recomplauncher.com) set the game up and start
`bfbc2_recomp.exe` directly, without `bfbc2_launcher.exe`. The build copies it
beside the executable. It needs no code changes:

- The player picks their extracted game folder. RecompLauncher checks it for
  `default.xex` with title ID `454108A8` and writes it to `game_data_root` in
  `bfbc2_recomp.toml`.
- Play passes the same `--normal_frontend_settings=true` and
  `--readback_resolve=fast` as the native launcher, plus
  `--user_data_root={data}`, so saves, profiles, texture overrides and caches
  stay in the game's `recompdata` folder rather than `Documents\bfbc2_recomp`.
- The launcher's General, Graphics, and Input & Audio settings appear on the
  game's page and are written to the same `bfbc2_recomp.toml` keys.
  Developer launches are not exposed.

Without RecompLauncher, nothing changes.
