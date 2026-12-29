# Architecture

Last verified: 2026-11-02

This document describes the current BFBC2 recompilation architecture, the
boundaries between project-owned code and ReXGlue, and the intended direction
for asset tooling, networking, and native rendering.

Related documents:

- [File formats and Blender importer roadmap](./FileFormats.md)
- [Gameplay and regression testing](./Implementation/Testing.md)
- [Networking](./Networking.md)
- [Rendering](./Rendering.md)
- [Xbox 360 recompilation project survey](./RecompProjects.md)

## Goals

- Recompile the Xbox 360 executables into native host code without shipping
  copyrighted game code or assets.
- Preserve the original executable and module lifecycle closely enough that
  guest behavior remains a reliable reference.
- Use ReXGlue's emulated Xenos path as the correctness baseline.
- Introduce native rendering incrementally, with a live fallback to emulated
  output.
- Keep reusable Frostbite 1.5 asset knowledge outside generated recompilation
  output so it can later support tools such as a Blender importer.

## System overview

```text
User-provided Xbox 360 files
          |
          v
   ReXGlue code generation
          |
          +--------------------+--------------------+
          |                    |                    |
          v                    v                    v
 Default.xex C++       Splash.xex C++       Game.xex C++
 linked into host      shared library        shared library
          |                    |                    |
          +--------------------+--------------------+
                               |
                               v
                 bfbc2_recomp host executable
                               |
             +-----------------+-----------------+
             |                 |                 |
             v                 v                 v
        ReXGlue kernel     Xenos graphics    audio/input/UI
        and dispatcher     emulation         host systems
```

The authoritative topology is declared in
[`bfbc2_recomp_manifest.toml`](../bfbc2_recomp_manifest.toml):

- `Default.xex` is the process entrypoint.
- `Splash.xex` is a dynamically loaded guest module.
- `Game.xex` is a dynamically loaded guest module.

`Splash.xex` and `Game.xex` intentionally reuse the same preferred image
address. They are alternatives in sequence, not simultaneously resident
modules.

## Build-time pipeline

1. The user extracts a supported disc into the ignored `game/` directory.
2. ReXGlue reads the project manifest and each module's supplemental function
   configuration.
3. Codegen decodes PPC instructions, discovers functions, lowers supported
   runtime operations, and emits C++.
4. Default's generated C++ is linked into `bfbc2_recomp`.
5. Splash and Game are built as host shared libraries exporting
   `ReXModule_Register`.
6. Generated module-registry code tells `KernelState` which guest path maps to
   which host library.

Generated C++ is derived from user-provided binaries and is not source material
for distribution. Project-owned configuration, SDK patches, and documentation
remain in the repository.

## Runtime startup

`Bfbc2RecompApp` derives from `rex::ReXApp`. Startup proceeds through the
following phases:

1. Resolve game, user-data, cache, and configuration paths.
2. Create the host window and select a graphics backend.
3. Construct the ReXGlue runtime and its memory, kernel, graphics, audio, and
   input systems.
4. Register the generated Splash and Game module descriptors.
5. Load `game:\Default.xex`.
6. Create and resume the main guest thread.

The extracted game directory is mounted into the guest virtual filesystem.
Guest paths such as `game:\dist\xenon\...` are resolved through that mount
rather than translated directly by project code.

Before the guest starts, BFBC2's package layer parses the pinned `package.mft`
revision and validates every target file. Missing logical sources with one
target become exact VFS aliases. Multi-target sources under the selected level
are Frostbite archive overlays: the common target is the base, while the
level-specific target replaces entries and removes inherited entries through
tombstones.

Merged archive metadata and the original gzip payload members are materialized
under the ReXGlue cache root and exposed through a read-only host-path device.
Cache keys include the merged metadata plus source sizes and modification
times. The extracted game directory remains untouched.

## Executable lifecycle

The normal flow is:

```text
Default.xex
  -> XexLoadImage("Splash.xex")
  -> Splash DLL_PROCESS_ATTACH
  -> invoke Splash export 1
  -> title screen and Start input
  -> Splash DLL_PROCESS_DETACH
  -> unregister Splash functions and destroy its dispatcher table
  -> XexLoadImage("Game.xex")
  -> Game DLL_PROCESS_ATTACH
  -> invoke Game export 1
```

Dynamic module loading has four host-side parts:

1. Map and decode the XEX image into guest memory.
2. Load the corresponding native shared library.
3. Allocate a per-module guest function-dispatch table and thunk reserve.
4. Call `ReXModule_Register` to bind guest addresses to recompiled host
   functions.

Unload must reverse all four parts. In particular, the runtime retains the
exact normalized module-registry key selected at load time. Reconstructing the
key from `UserModule::path()` is incorrect because that path has already been
resolved to an Xbox device path.

Host library unloading is deferred until runtime teardown. Guest functions and
their dispatcher allocation are removed immediately, but deferring the native
`FreeLibrary`/`dlclose` prevents a thread from returning into unmapped host
code.

## Current memory map

| Module | Guest image range | Executable code range | Generated mappings |
| --- | --- | --- | ---: |
| Default | `0x82000000-0x820D0000` | `0x82010000-0x8201B9FC` | 350 |
| Splash | `0x82A00000-0x83150000` | `0x82DD0000-0x83061320` | 6,941 |
| Game | `0x82A00000-0x83E00000` | `0x82B50000-0x835F9710` | 54,608 |

The Splash code range includes both its normal `.text` section and the
executable `BINK` section. Function-table sizing therefore spans every
executable section rather than assuming a single `.text` section.

The shared Splash/Game base is valid only because Splash is fully unregistered
before Game initializes its function table.

## Function dispatch

Recompiled code still uses guest virtual addresses as its ABI:

- `PPCContext` contains guest registers and condition state.
- Guest memory remains big-endian.
- Direct calls may become native C++ calls.
- Indirect calls resolve through `FunctionDispatcher`.
- Kernel imports are registered as guest-callable thunks.
- Each module receives its own function table and thunk reserve.

The entrypoint module remains registered for the lifetime of the title.
Dynamic module registrations are recorded independently so their function
slots and thunk pools can be removed without disturbing Default.

Some guest behavior cannot be represented by a normal native call/return
sequence. Splash's and Game's `setjmp` and `longjmp` addresses are configured
explicitly so ReXGlue can lower them to host nonlocal-jump support. Game also
seeds indirect-only adapter and callback entries that have no discoverable
direct call path.

## Optional intro skip

**BC2 → Settings → Advanced → Startup → Skip intro** defaults to Off.
The launcher saves `bfbc2.skip_splash`. Keep all three disc XEX files in
the build so normal startup and fallback remain available.

With the option enabled, `Default.xex` still runs. The hook on its launcher
constructor (`sub_82010940`) checks the caller and initial launcher state.
For an installed DLC update it sets local slot 0 and runs Default's package
scan (`sub_820115C0`) synchronously before the first module lookup.
The scan supplies the mounted executable path. The hook then selects stage 1
through `sub_820103B0`. Default's normal resolver (`sub_82010428`) selects
the mounted update or the disc game for a base installation.

An unrecognized startup layout or a missing expected DLC path leaves the
splash stage selected. A failed scan releases its manifest state first.
The launcher still requires a build containing the installed DLC module.

`--auto_start_campaign` adds a second explicit test step after Game initializes:

1. Wait for Game's function table and frontend singleton.
2. Register exact temporary implementations for confirmed function-discovery
   seeds that have not yet been regenerated.
3. Queue the stock `newSP` routine at guest address `0x82DCBA60`.
4. Execute it on the main guest thread at a kernel safe point.

The stock routine reads the configured `Client.Level`, constructs the normal
type-3 frontend request, starts the local server path, and initiates campaign
loading. It is not a host-side replacement for Frostbite's loading logic.

The monitor and its shutdown behavior live in
`src/bfbc2_gameplay_test.cpp`, separate from the host entrypoint. ReXGlue's
guest-thread callback queue is distinct from Xbox user APCs: it executes host
work at a guest kernel boundary without changing the alertable-wait rules for
normal guest APC delivery.

`scripts/Start-GameplayTest.ps1` owns the matching test environment. It copies
any existing game settings into an isolated per-run snapshot, adjusts its menu
and level settings, waits for the launched process, and removes the snapshot
only if its bytes remain unchanged. The original settings remain untouched.

## Host subsystems

### Kernel and platform API

ReXGlue provides Xbox kernel and XAM exports, guest object handles, threads,
events, files, sockets, timing, and memory services. Implementations range from
complete host translations to compatibility shims and explicit stubs.

See [Networking](./Networking.md) for the current network subset.

### Graphics

Guest Xenos commands are interpreted by ReXGlue and executed through the
selected D3D12 or Vulkan backend. That remains the normal and reference path.
The project also has a default-off, revision-checked
`NativeGuestOutputRenderer` diagnostic. Its initial D3D12-only SP_02 slice
publishes one immutable snapshot per command-processor swap, with the camera
taken from that frame's main-scene pass and the static scene,
uploads rigid meshes and BC diffuse textures through native RHI, and replaces
the guest output only after the required snapshot and mesh state are complete.
The complete emulated command stream is still executed.

See [Rendering](./Rendering.md) for current coverage and the remaining
native-render transition.

### Assets

The guest reads the original Xbox 360 archives through the virtual filesystem.
The native diagnostic renderer independently indexes effective package
overlays, lazily decodes selected FbRB/DBX/MeshData/XenonTexture resources on
worker threads, and publishes immutable cache results to the render thread.
It does not modify guest memory or original archives.

An optional offline exporter also uses the separately provided BC2 Blender
plugin to prepare selected PC texture replacements. The experimental emulated
D3D12 path may bind a matching replacement as a separate host texture. Vulkan
uses the original textures. Texture overrides are separate from the native
content cache.

The archive and resource research intended for future runtime decoding and a
Blender importer is documented in [FileFormats](./FileFormats.md). See
[Local PC texture overrides](./Implementation/TextureOverrides.md) for the
pilot's requirements and limitations.

## Threads

A typical run contains:

- The host UI thread.
- The main guest thread running recompiled Default/Splash/Game code.
- GPU command and vertical-sync host threads.
- Audio worker and XMA decoder threads.
- Kernel dispatch and title-created guest worker threads.

Module attach/detach callbacks run outside the kernel global lock when they may
execute guest code. Registry mutation and module-list updates are then
performed under the lock.

## Ownership boundaries

| Area | Source of truth |
| --- | --- |
| Module topology | `bfbc2_recomp_manifest.toml` |
| Manual branch/nonlocal-jump targets | `config/*.toml` |
| App-specific launch and deterministic test behavior | `src/` and `scripts/` |
| Reusable runtime behavior | `third_party/rexglue-sdk/` plus reproducible patches |
| Generated guest code | `generated/` |
| User-owned game data | ignored `game/` directory |
| Format and subsystem research | `docs/` |

Changes to ReXGlue required by BFBC2 are stored as patches and applied by
`scripts/Initialize-Sdk.ps1`. This keeps the pinned SDK reproducible while the
changes are evaluated for possible upstreaming.

## Current status

Status updated: 2026-11-01.

Verified:

- Default launches Splash.
- The title screen renders through the emulated graphics path.
- Start input reaches the launcher handoff.
- Splash unregisters cleanly.
- Game maps at the reused base and registers 54,608 functions.
- `--skip_splash` reaches the same Game initialization path directly.
- Direct Game startup passes the early Lua/CRT bootstrap and initializes the
  GPU interrupt callback.
- `--auto_start_campaign` executes the stock single-player request on the main
  guest thread.
- Frostbite creates `ServerLoad`, read-ahead I/O, and read-ahead decompression
  workers, proving that real campaign loading begins.
- SP_01 and the SP_02 opening reach rendered, controllable gameplay through
  the emulated renderer.

Not yet complete:

- Indirect-call coverage and gameplay behavior across further campaign
  sequences need validation.
- Actual gameplay cadence at 30 FPS has not been validated over 60 active
  seconds.
- No BFBC2 native scene renderer is registered.
- Network service, matchmaking, and online identity behavior are not
  implemented.
- Asset decoding is research/tooling work rather than a runtime subsystem.

## Design rules

- Preserve the original module lifecycle unless a test option is explicit.
- Keep deterministic test automation separate from normal startup behavior.
- Do not disable overlap or validation checks globally.
- Treat emulated output as the rendering oracle until native parity is
  measured.
- Keep platform-neutral asset structure separate from Xenon/PC payload
  decoding.
- Default networking to offline and require explicit user opt-in before
  contacting any external service.
- Never ship proprietary game assets, generated guest code, service secrets,
  or copyrighted data samples.
