# BC2 migration to ReXGlue 0.15.0

The SDK is pinned to 0a5135fadf3befbf7782a7417cef68c730c5b443. Treat this as a migration baseline. Keep a working 0.8 installation separate until gameplay and multiplayer are confirmed. Avoid comparing the new guest FPS readout to the old generated frame count.

## Review of the original change list

Paths below are relative to BFBC2-recomp unless otherwise indicated. Source names omit the src/bfbc2_ prefix.

| Files | Result of static review |
| --- | --- |
| CMakeLists.txt, generated/rexglue.cmake (deleted), bfbc2_recomp_manifest.toml | 0.15 uses rexglue_project and per-module sources.cmake. The previous generated helper is obsolete. The executable can use the patched Xenos drivers or NativeXRenderer when included in the build. |
| scripts/Initialize-Sdk.ps1, Launcher/lib/games.js, Launcher/toolchain.json | The launcher and setup script use patches/rexglue-sdk.json for the SDK pin and patch order. Keep the toolchain pin in sync on upgrades. |
| config/dlc/83200e28.toml, connect_name.cpp | The generated calls pass the PPC context. The hook adds back the red zone before using the guest stack. The name fits the 16-byte field. |
| frontend_settings.cpp and .h, package_manifest.cpp and .h | The provider supplies the in-memory settings file. Package overlays use the 0.15 filesystem. The generated registry supplies the DLC entry identifier. Check both campaign and Onslaught. |
| online.cpp and .h | Integrated with the title lifecycle. A local profile alone cannot establish multiplayer compatibility. |
| frame_timing.cpp, mouse_look.cpp | Both generated game modules need the timing and aim calls. The menu limiter is separate from the SDK frame limiter. Raw aim consumes deltas once. No runtime finding yet on movement judder. |
| live_settings.cpp, settings_dialog.cpp and .h, settings_access.h, src/rex/cvar.h, src/rex/logging.h | Compatibility code maps old settings to registered names. The launcher handles flat and nested TOML. F2 reports frame timing and available driver statistics. |
| src/rex/crypto/sha256.h | Uses Windows BCrypt for digest operations. Windows is the reviewed platform. |
| frame_capture.cpp, gameplay_test.cpp, measurement_digest.cpp, native_renderer.cpp, survey.cpp and .h | Partial conversions still depend on retired interfaces. Excluded those tools and the dependent measurement report from the standard build. Their standalone targets still require a port. |
| migration-api.txt (repo root in the screenshot) | Reference material only. It is not a build input. |

The launcher maps legacy keys to the 0.15 configuration. Under BC2 → Folders → BC2 save profile, choose a previous PROF_SAVE to import it into the Desktop installation. Keep a backup until checkpoint loading works with the selected profile.

## Removed SDK patch inventory

All 45 old patches failed individual applicability checks on the pinned SDK. A failed check can also mean that a prerequisite changed or that upstream implemented similar behavior. It cannot establish whether a change is still necessary. Names below omit the rexglue- prefix and .patch extension. The SDL and ImGui dependency patches remain separate. The prompt-width patch keeps wrapped SDK error messages readable.

| Old patches | 0.15 disposition |
| --- | --- |
| `migration-scan-exclusions`, `overlapping-module-codegen`, `conditional-ctr-and-code-sections`, `dynamic-module-unload`, `guest-thread-callback` | 0.15 has its own code generator, module registry and title lifecycle. Old scan exclusions, branch cases, callbacks and unload behavior have no parity check. |
| `gameplay-diagnostics`, `user-profile-trace`, `handle-table-and-io-diagnostics`, `xcontent-trace`, `memexport-census` | Custom tracing and diagnostics are outside the playable target. |
| `owned-synthetic-input`, `synthetic-stick-input`, `synthetic-input-packet-numbers` | Legacy synthetic controller injection and packet handling are outside the playable target. These were used by the automation harness. |
| `precise-scalar-fpu` | Scalar floating point behavior remains unverified. |
| `graphics-memory-and-readback`, `physical-protect-range-validation`, `primary-ringbuffer-handoff` | BC2 requests full resolve readback on ReXGlue Vulkan and fast on DX12. Explicit gpu.xenos.readback_resolve values take precedence. The ring-handoff patch resets writeback on the GPU worker. The old memory protection changes are absent. |
| `texture-overrides` | The custom texture replacement path is unavailable. |
| `vfs-status-codes`, `vfs-longest-symbolic-link`, `vfs-full-path-symbolic-link` | 0.15 has longest-link resolution and mount providers. The package-links patch checks each resolved file against its actual parent so that a game path can point into the DLC cache. Check package aliases and file status behavior on both disc and DLC. |
| `native-render-observers`, `vulkan-measurement-counters`, `immediate-drawer-texture-release`, `graphics-system-abstraction` | Using the stock GPU and UI instead of the custom renderer, observers and Vulkan counters. Resource lifetime equivalence is unverified. |
| `relative-mouse-input`, `mnk-pc-controls`, `mnk-raw-look` | Adapted in BC2 using the SDK keyboard pad, pointer locking and raw infantry deltas. Check ADS, vehicles, WASD and focus changes. |
| `runtime-settings-lifecycle` | Adapted F1 to settings constraints and the 0.15 registry. Check changes in both directions across a restart. |
| `silent-audio-pacing` | The silent audio pacing change has no replacement in this patch set. |
| `dlc-module-variant` | Ported as rexglue-v015-bc2-dlc-variant.patch. Mount content roots without the trailing separator so the parent lookup for game.xex succeeds. Try the entry-specific Game DLL before the generic one and retain SDK image validation. |
| `xbox-live-emulation` | Partial replacement in rexglue-v015-bc2-local-profile.patch. The launcher supplies a local name and ID. The previous session and networking emulation is incomplete. |
| `socket-byte-order` | The SDK has socket byte-order conversions. Verify LAN discovery, host and join with two clients. |
| `bc2-resolve-pacing`, `bc2-level-pipelines`, `bc2-frame-cadence`, `bc2-dx12-stalls`, `bc2-dx12-prewarm` | The menu-timing and dx12-map-warmup patches cover startup, menu pacing and DX12 warmup. The old level selection, stall mitigation and gameplay cadence changes have partial coverage. |
| `bc2-vulkan-vertex-fetch`, `bc2-vulkan-vertex-constants`, `bc2-vulkan-baseline`, `bc2-vulkan-presentation` | The vulkan-vertices and vulkan-temporal patches adapt vertex handling and presentation. Check weapons, kit icons and HUD with and without upscaling. |
| `bc2-vulkan-upscalers`, `bc2-frame-generation`, `bc2-dx12-dlss` | The dx12-temporal and vulkan-temporal patches connect the drivers to src/graphics. Build-time shader and SDK setup lives in cmake/bc2_graphics.cmake. |

## Timing and renderer behavior

The app records startup, menu and gameplay as transient state. The SDK limits startup presents, then the BC2 client loop paces the menu. The 30 and 60 FPS presets use the video clock for guest vblanks in those two phases even when host V-Sync is off. F2 distinguishes the requested cap from fresh guest frames. A wait message means there are too few fresh frames to calculate an interval.

The patched ReXGlue DX12 and Vulkan drivers integrate NVIDIA DLSS and DLSS Frame Generation. Vulkan also integrates DLAA, FSR 3 upscaling, FSR 3 Native AA and FSR frame generation. Camera-derived motion is approximate. Check F2 for runtime activation.

For blue or black scenes compare the same view with upscaling and frame generation off. On ReXGlue Vulkan check the active readback in F1 → Graphics. Full waits for the current GPU result and can reduce throughput. For a one-run override use --gpu.xenos.readback_resolve=full.

NativeXRenderer copies BC2's final 1×1 RGBA16F luminance value into guest memory before the game thread continues. Capture logs show texture format 29 (EXPAND), which the renderer stores as four half-floats. The 256×32 RGBA32F resolve is separate. The Vulkan readback patch binds each scaled source range separately and samples the pixel center on small HDR tiles. This keeps 3× scaling from depending on a single descriptor spanning 4.5 GiB.

For diagnosis, compare the NativeXRenderer log entries containing `BC2 1x1 RGBA16F` and `BC2 composite c3` as lighting changes. ReXGlue logs `BC2 Vulkan composite c3` for the same shader. The shader hash comes from the captured BC2 final color pass. Other variants may lack this diagnostic. Enable --native_x_renderer.dump_resolves=true only for detailed captures. The dumps stall the GPU and write raw frames and shader listings to disk.

## Rebuild and verification order

1. From the repository root, run Build-Launcher.bat and open the resulting BF Recomp Launcher.exe. Choose Bad Company 2 and Install & Build. That path handles the SDK patches automatically.
2. Use Direct3D 12 first. Confirm a new campaign after difficulty selection, a checkpoint reload, the 30 FPS menu limit and the gameplay cap. Check F1 persistence and F2.
3. Check mouse aim, WASD, ADS, alt-tab and controller input. Compare movement with the same frame cap and map.
4. Check the DLC Game DLL, Onslaught host and join, profile name and server discovery. Repeat visual checks with Vulkan separately.
