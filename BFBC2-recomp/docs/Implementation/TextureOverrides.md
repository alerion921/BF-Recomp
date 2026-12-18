# Local PC texture overrides

The experimental D3D12 texture-override path can use selected, larger PC
textures in the Xbox recomp without changing either game installation or guest
texture memory. It is a small pilot, not automatic game-wide replacement.

You need your own legally obtained PC installation and extracted Xbox game,
Python 3.10 or newer, and a separate checkout of the BC2 Blender plugin
containing `bc2_frostbite_importer\core`. The plugin is GPL-3.0-or-later; it
is not bundled here. Generated packs contain game data and must remain local.
Review the plugin's license and any distribution obligations before
redistributing the adapter or plugin; this project makes no legal
determination.

## Export a local pack

From the repository root, adjust the source paths as needed. This example
uses the default Windows user-data location and selects the seven mission-2
textures used in the local pilot:

```powershell
$userData = Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'bfbc2_recomp'
$pack = Join-Path $userData 'mods\textures'

python -B .\scripts\Export-PcTextures.py `
  --pc-root 'C:\path\to\Battlefield Bad Company 2' `
  --xbox-root "$PWD\game" `
  --plugin-root 'C:\path\to\BC2_Blender' `
  --output $pack `
  --asset 'Characters/US/US_Textures/Camo_Snow_1.res' `
  --asset 'Vegetation/Snow/Textures/Bark_2.res' `
  --asset 'Vegetation/Snow/Textures/Bark_1_SNOW.res' `
  --asset 'Vegetation/Snow/Textures/Bark_3.res' `
  --asset 'Terrains/SP_02/Textures/SP02_TreeGround.res' `
  --asset 'Textures/Terrain/Forest/Moss_03_C.res' `
  --asset 'Terrains/SP_02/Textures/SP02_Gravel_dirt_C.res'
```

For the locally tested game versions, each selected PC texture has twice the
width and height of its Xbox counterpart. The exporter reports the dimensions
it finds and rejects unsupported or incompatible pairs.

The exporter uses the mission-2 bundle by default; `--bundle` selects another
manifest source, and each `--asset` names an explicitly chosen resource in
that bundle. At most 16 textures may be selected. It reads the effective PC
and Xbox archive overlays, rejects ambiguous Xbox base identities in that
bundle, and writes a versioned manifest and DDS files. Output must be outside
the game installations and plugin checkout. Existing output files are never
overwritten: use a new empty directory when regenerating a pack.

The runtime logs its resolved `User data` directory. Its automatic search path
is that directory's `mods\textures` subdirectory, which may differ from the
example if `user_data_root` is configured or Windows redirects Documents. A
missing default directory is normal and leaves the original textures in use.

## Run and compare

Restart the game after adding or changing a pack; it is loaded once at startup.
The normal executable accepts `--no-texture_overrides` to disable discovery.
When overrides are enabled, `--texture_override_directory="C:\path\to\pack"`
selects another directory; pass `--texture_overrides=true` as well if a saved
configuration disabled the feature. The repeatable mission-2 launcher provides
equivalent switches:

```powershell
.\scripts\Start-GameplayTest.ps1 -Level SP_02 -GpuBackend d3d12
.\scripts\Start-GameplayTest.ps1 -Level SP_02 -GpuBackend d3d12 `
  -DisableTextureOverrides
.\scripts\Start-GameplayTest.ps1 -Level SP_02 -GpuBackend d3d12 `
  -TextureOverrideDirectory $pack
```

The first command discovers a pack in the default user-data location, the
second uses the original textures, and the third uses the selected directory.
The run log reports loaded entries, matches, and replacement bindings.
Invalid packs or failed uploads are reported and fall back to the original
textures. Vulkan reports that overrides are unsupported when a pack is
requested and uses the original textures.

## Current limits

- The exporter supports larger, aspect-matched, power-of-two upscales of
  128-aligned 2D BC1 textures, with complete PC mip chains and the supported
  grouped Xbox mip layout. PC dimensions are limited to 2048 pixels per axis.
- A live match requires the Xbox base and complete mip allocation to have the
  exported sizes and SHA-256 hashes, to be CPU-backed and resident, and not to
  have been GPU-written. CPU or GPU changes invalidate the match. The match
  does not depend on a fixed guest address.
- Replacements are skipped for unsupported fetch settings or shaders,
  including vertex sampling, explicit or computed-LOD queries, register
  gradients, coordinate offsets, signed views, and scaled resolves. The
  original texture remains available for those draws.
- Uniqueness is checked within the selected effective bundle, not across the
  entire game. Identical bytes reused elsewhere could still share an identity.
  File names and BC1 format alone do not prove material, color-space, alpha,
  or normal-map semantics; select assets cautiously.

## Verification

- As an additional one-time check on the local seven-texture pilot, a
  read-only scan of 630 Xbox `.fbrb` files under the extracted `dist\xenon`
  directory examined 4,671 texture entries and found no other resource paths
  with the same base identities. This does not extend the exporter's
  guarantee to other installations or future data.
- A mission-2 D3D12 test matched and bound multiple selected textures. A
  synthetic high-contrast pack visibly changed gameplay pixels; it contained
  no PC artwork. This demonstrates the replacement path, not a general
  image-quality improvement or a fix for the existing rendering defects.
- In a separate launch, a seven-entry PC pack was discovered automatically
  under the resolved user-data directory and all seven entries bound. One
  warm-cache startup logged 29 ms to load the pack; this excludes later GPU
  uploads and is not a representative performance benchmark. A Vulkan startup
  reported the unsupported-pack warning and original-texture fallback.
- An overrides-disabled bindful run also showed magenta and green weapon
  artifacts. The synthetic-marker comparison cannot by itself attribute all
  such weapon discoloration to the replacement path; the existing rendering
  issue remains under investigation.

## Performance observations

- In one enabled/disabled pair, successive 600-present averages were
  67.13/67.28 ms with the pack and 67.07/66.78 ms without it. These paced,
  startup and early-gameplay samples are not a reliable measurement of
  frame-time overhead.
- A separate instrumented pair recorded four post-intro 120-frame windows.
  Average frame wall times were 66.663-66.668 ms enabled and
  66.661-66.676 ms disabled; timed GPU-bucket sums were 2.050-2.154 ms and
  2.106-2.163 ms respectively. The frame pacing, instrumentation, and
  substantial untimed GPU span prevent a reliable overhead conclusion.
- For the seven-texture pilot, the BC1 mip payloads total 1,747,768
  bytes. On an NVIDIA GeForce RTX 5070, D3D12 allocation queries reported
  1,900,544 bytes for the replacement textures and 2,097,152 bytes for their
  upload buffers. The upload buffers are retained until the texture cache is
  cleared. These figures exclude other CPU, driver, and descriptor overhead
  and are not measurements of actual resident memory.
  For a combined 3x run and guest/host memory limitations, see
  [graphics memory and safety](./GraphicsSettings.md#memory-and-safety).
See [Testing](./Testing.md) for focused regression tests and the existing
test-window shutdown limitation.
