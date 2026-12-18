# Setup and SDK initialization

The project pins ReXGlue to Skate 3 Recomp's SDK fork. The commands below use
PowerShell from the repository root and the Windows AMD64 debug preset.

The project deliberately does not use official ReXGlue v0.12.0 yet: it lacks
the fork's native-output renderer interface that the BFBC2 native renderer
depends on. See
[Official SDK v0.12.0: not adopted](../UpstreamNotes.md#official-sdk-v0120-not-adopted).

## Known setup limitation

As of 2026-11-10, the complete SDK patch sequence applies cleanly to a fresh
pinned `7eb0faf` base. The full-path VFS patch was regenerated to apply after
the longest-match patch. The resulting tree matches the previously validated
SDK commit; see
[SDK reproducibility](./NativeRenderingPlan.md#sdk-reproducibility).

Rerunning the initializer on an already initialized SDK is still not
idempotent. It checks each patch in isolation, but later synthetic-input
packet-number changes overlap `rexglue-owned-synthetic-input.patch`, so that
earlier patch can fail both forward and reverse checks against the final tree.
Other final-tree overlaps have existed in earlier patch stacks as well. This
does not affect clean initialization, and a failed rerun applies no duplicate
patch. Do not reset an existing initialized SDK to work around it. See
[handoff.md](../../handoff.md) for earlier checks.

## Supported disc

The initial analysis is pinned to this Xbox 360 revision:

| Property | Value |
| --- | --- |
| Title | Battlefield: Bad Company 2 (USA, Korea) (En,Fr) |
| Image size | `7,838,695,424` bytes |
| SHA-256 | `A35879C8EB1AAEB3AB30EA9EDDB2966287DB7BD264F93E33C667093346A99FA2` |

You must provide your own legally obtained disc image. Other revisions require
separate function maps and validation.

## Prerequisites

- Git
- CMake 3.25 or newer
- Ninja
- Clang 18 or newer
- Visual Studio 2022 C++ build tools on Windows
- [`extract-xiso`](https://github.com/XboxDev/extract-xiso)

## Initialization

The [initializer](../../scripts/Initialize-Sdk.ps1) applies the project's
reproducible SDK patches, including codegen, dynamic-module, guest-thread
callback, precise scalar floating-point, and graphics changes.
The experimental texture-override patch follows the graphics memory and
readback patch in that sequence. The focused physical-protection range
validation patch follows the graphics memory/readback patch and runs before
the primary-ringbuffer handoff patch.

The Skate SDK currently references an ImGui docking commit that was removed by
an upstream history rewrite. The script uses a surviving docking revision from
the same snapshot date and reapplies the SDK's small font-rasterizer gamma patch
until the SDK fork updates its pin.

Initialize the pinned SDK and its dependencies:

```powershell
.\scripts\Initialize-Sdk.ps1
```

## Extract the disc

Extract the supported image into the ignored `game` directory:

```powershell
.\scripts\Extract-Game.ps1 `
  -IsoPath '.\Battlefield - Bad Company 2 (USA, Korea) (En,Fr).iso' `
  -ExtractXisoPath 'C:\path\to\extract-xiso.exe'
```

## Generate and build

Configure the project and run code generation:

```powershell
cmake --preset win-amd64-debug
cmake --build --preset win-amd64-debug --target bfbc2_recomp_codegen
```

Reconfigure after generation so CMake discovers the emitted source lists, then
build:

```powershell
cmake --preset win-amd64-debug
cmake --build --preset win-amd64-debug
```

Generated C++ remains local because it is derived from the user-supplied game
binary. See the [README](../../README.md#running) for launch instructions.

## Package a release

Build the `win-amd64-release` preset as above, from a Visual Studio x64
developer prompt, then package it:

```powershell
.\scripts\Package-Release.ps1 -Version 0.1.0
```

This writes `out\release\BFBC2Recomp-v0.1.0-Windows-x64.zip` with the game,
the launcher, their runtime DLLs, `recomplauncher.json` and the third-party
notices at the top. It never includes `bfbc2_recomp.toml`, logs, debug
symbols or game data. Attach the zip to a GitHub release tagged `v0.1.0`;
RecompLauncher installs from there.

## Optional ReGPU build

The experimental ReGPU graphics system
([plan](./ReGPUPlan.md)) is off by default. With `BFBC2_ENABLE_REGPU=OFF`,
nothing is fetched or built for it. It is supported only with the
`win-amd64-*` presets; other presets fail at configure time.

Additional prerequisites when it is on:

- The Windows Python launcher, so that `py -3` runs. ReGPU's build embeds its
  FSR 1 compute shaders with a Python script.
- `fxc.exe` from the Windows SDK on `PATH` for both configure and build, for
  example `C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64`. The
  configure error names the newest one it finds.
- Network access on the first configure of each build directory. CMake clones
  ReGPU `3fc85761` and a sparse checkout of the FidelityFX SDK v2.4.0 FSR 1
  headers (about 1 MB) into `<build>/_deps`. To use an existing FidelityFX
  tree, set `BFBC2_REGPU_FFX` to its `Kits/FidelityFX` folder.
- The ReGPU checkout in `<build>/_deps/regpu-src` belongs to the build. Its
  patch step resets it to the pin and applies every `patches/regpu-*.patch`
  in name order, so edits made there are lost. Change ReGPU through a patch;
  adding or editing one triggers the step on the next build.
- At run time, ReGPU compiles translated shaders through Microsoft's
  `d3dcompiler_47.dll` and loads it from beside the executable first. The
  Windows SDK ships a redistributable copy in `Redist\D3D\x64`.

ReGPU links `d3d12`, `dxgi`, `onecore`, `ws2_32`, `winmm`, and
`synchronization`. Use a separate build directory so the normal tree keeps
the option off:

```powershell
cmake --preset win-amd64-debug -B out/build/regpu-debug -DBFBC2_ENABLE_REGPU=ON
cmake --build out/build/regpu-debug --target regpu_linkcheck
```

The generated game translation units can exhaust memory at Ninja's default
parallelism in the optimized ReGPU build. If that occurs, resume the same
build with `cmake --build out\build\regpu-relwithdebinfo --parallel 2`;
completed objects are reused.

The pinned SDK predates ReXGlue's `rex/ppc/func.h`, so ReGPU builds with a
one-line compatibility header from `cmake/regpu_compat`.

See [Upstream notes](../UpstreamNotes.md) for the graphics patch's proposed
submission boundaries and upstream coordination.
