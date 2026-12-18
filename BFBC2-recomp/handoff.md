# BFBC2 Recomp Handoff

## Objective

Keep the stock `Default.xex -> Splash.xex -> Game.xex` startup authoritative,
use a persistent local profile, enter SP_01 through the real frontend, persist
the first campaign checkpoint, and restore it through Resume Campaign. Preserve
guest behavior and use bounded synthetic input only for verified menu actions
and guest-reported skippable scenes.

## Persistent normal campaign flow (validated 2026-11-03)

The end-to-end profile and checkpoint path now works:

- `scripts/Start-NormalCampaign.ps1` creates or reuses a stable local profile,
  keeps the normal three-XEX startup, and supports `manual`, `new_game`, and
  `continue` flows.
- Fresh and loaded profiles use the frontend's own UIMemCard setup. Fresh
  profiles become ready in state 3; loaded profiles settle in state 0 after a
  transient dialog. The automation requires three seconds of valid,
  dialog-free samples before sending menu input.
- New Campaign selects Normal difficulty with bounded, owned synthetic input.
  The startup Splash is skipped separately. In SP_01, Xbox Back is sent only
  for the verified `CS_03` scene while the guest reports it as skippable,
  unblocked, and actively playing. The unskippable `ZodiacDriver` scene is
  preserved.
- `-DriveToFirstCheckpoint` does not accept profile creation or an arbitrary
  save cycle. It first observes the verified `CS_03` in-mission milestone, then
  requires the associated save flag to return to idle. BFBC2 can raise that
  flag just before the cutscene input callback reports the milestone, so the
  gate correctly accepts an already-active save only after the milestone is
  observed.
- The completed checkpoint is represented by the 1,024,036-byte `PROF_SAVE`
  payload in the XContent profile container. No separate
  `SAVEDATA_CPOINT` host container was created in the validated path. Its
  absence is therefore not a checkpoint-failure oracle.
- The successful fresh-profile lifecycle is in
  `out/runs/normal-20261103-055240-4a66bd6b.log`. It ignored the initial
  profile save, observed `CS_03`, confirmed the skip, completed the following
  `PROF_SAVE`, published `checkpoint_saved`, and stopped only process 46992.
- Restarting with the same profile in
  `out/runs/normal-20261103-055747-a8eb0a35.log` loaded the saved campaign,
  selected Resume Campaign directly, and entered live Operation Aurora
  gameplay. Pressing Start opened the in-mission pause menu with
  `RESTART MISSION FROM LAST CHECKPOINT`, proving this was restored gameplay
  rather than a loading hang.

The post-checkpoint scene is rendered extremely dark in the current build.
Mouse/right-stick input changes the view, movement reaches the guest gamepad
object, and the pause menu works; treat the darkness as a rendering/lighting
issue, not as evidence that Resume failed.

The direct `userLogin` experiment remains disabled. It is unnecessary for the
working normal flow and still deadlocks after save enumeration when explicitly
enabled through `--auto_start_campaign_user_login`.

## Native renderer track (latest session, 2026-11-02, night)

This is a parallel track to the gameplay objective above. Work is on branch
`native-render-sdk-patches` (not merged to `main`). The plan, audit, and all
results are in
[NativeRenderingPlan.md](./docs/Implementation/NativeRenderingPlan.md); read
its "Implementation status and audit" section first, then "Draw-coverage
results", "Unplaced-match policy", "Strict static mode results", "Material
gate results", "Layered material decode", and "Layered material rendering".
Recent commits: `4dcecfa` (draw-coverage oracle), `d1f9777` (shared-signature
policy and strict `static` mode), `7cb62ea` (material gate), `4a099ca`
(shader-container parsing and the layered-material decode), and the commit
after `f043472` (layered material rendering). The latest session added
one SDK patch (synthetic stick input, below). On 2026-11-03, `a632d64`
added the world-to-clip camera decode (see part 3).

**Build note (2026-11-03):** if every debug build recompiles the whole SDK
(about 220 steps) and ninja prints `warning: premature end of file;
recovering`, `.ninja_deps` in `out/build/win-amd64-debug` is damaged: each
load drops every record after the damage, so no build's records persist
(`ninja -t deps <obj>` shows `STALE`). Fix: back up `.ninja_deps` and
`.ninja_log`, run `ninja -t recompact` in the build directory, and build
once more. The likely cause is a ninja process killed mid-write, so run
long builds in the background rather than under a short tool timeout.
`Re-running CMake` under `ninja -n` is a dry-run artifact, not the cause.

### Latest session, part 4: checkpoints and flycam/teleport (in progress)

The user asked for both: working checkpoints (start from the last one) and
a debug flycam or teleport. Neither works yet; the findings and tooling:

- **Tooling.** `--gameplay_dump_game_image=<file>` writes Game's loaded
  image (committed pages 0x82000000-0x84000000, gaps zeroed) once the
  frontend exists; `out/research/game-image.bin` and
  `out/research/game-strings.txt` exist locally (game-derived, ignored).
  `Start-GameplayTest.ps1 -ExtraSettings "Category.Property value"` appends
  lines to the isolated settings copy; `-ExtraArguments --cvar=value`
  appends launch arguments. The stick script takes `bt=<mask>` (XInput
  buttons, e.g. 64 = left thumb click). Settings categories are the
  settings struct name without `Settings`, e.g. `GameRender.` for
  `GameRenderSettings`.
- **No saves are ever written.** Saves would go to
  `Documentsfbc2_recomp\<xuid>\<title>\...`; nothing exists. User 0 is
  signed in (`-TraceUserProfile`: state 1, XUID set). New SDK patch
  [rexglue-xcontent-trace.patch](./patches/rexglue-xcontent-trace.patch)
  logs `[XContent]` create/close/enumerate/device/selector calls under the
  same `xam_user_profile_trace` cvar: an 80 s SP_04 run made **no** content
  or device calls.
- **Root cause (static analysis, partly confirmed).** Game's storage
  manager (vtable `0x82AF36F0`; holder `0x83CF1730`, instance at
  `0x83CF1738`) keeps the active storage user at `0x8364D67C`; slot 4
  `sub_8350E680(this, user)` sets it. Storage operations (eight callers of
  `sub_83518690`, which selects a device via `sub_83510330` ->
  `XamShowDeviceSelectorUI`) return early while it is -1. The manager is
  created by `sub_833385D0`, slot 3 of **UIMemCard** (vtable `0x82A994D8`,
  constructor `sub_83338460`, built by `sub_8333A7B8`), i.e. the menu's
  Press Start/memory-card flow, which `--auto_start_campaign` skips.
  Confirmed at runtime: the instance pointer stays null for 120 s.
- **Manager now created (uncommitted follow-up).** Slot 3's argument is
  `{name begin, end, capacity; EASTL map at +12}` (map root +24, count +32).
  It builds the creator descriptor `{allocator this+116, callback
  0x8331CF30, 0}` and a config that is just `strncpy(name, 66)`, which the
  manager copies to its +4 as a label. `auto_start_campaign_storage_user`
  (default true) now, on the guest main thread just before `newSP`, calls
  the stock factory `sub_8333A7B8`, runs slot 3 with an empty map and the
  name `auto_start_campaign_storage_name` (default `BFBC2`; the real
  frontend value is unknown), then slot 4 with user 0. Verified in
  `run-20261102-202006-b4f85889.log`: manager `0xD97E9A30`, active user
  -1 -> 0, SP_04 loads and the intro skip still confirms. No `[XContent]`
  calls in the opening, as expected before a checkpoint.
  `--gameplay_memcard_trace` hooks slot 3 and logs its argument; without
  `--auto_start_campaign` it also holds Start every 2 s. With
  `--skip_splash` the Game frontend stayed black and slot 3 never ran
  (`run-20261102-201630-10668233.log`), so the frontend's real name is
  still unknown.
- **Checkpoint passes are silent above storage too.** Three user runs past
  the first SP_04 checkpoint (`run-20261102-203447-26afc3f3.log`,
  `run-20261102-204922-e1a7c7dd.log`, `run-20261102-211215-94397594.log`):
  no `[XContent]` calls, no virtual call into any of the manager's 21
  slots (vtable dump in the session) or UIMemCard's listeners, and no
  message-manager post in category 2 or 3. `--gameplay_call_trace=ADDR,...`
  (new; `ADDR=2/3` filters on r4) hooks dispatcher-visible calls only;
  direct `bl` calls between generated functions are invisible to it.
- **Message system.** `sub_82B7E338` returns the manager at `0x836510A0`
  (vtable `0x82A0101C`): slot 2 registers a listener for a category, slots 6
  and 7 post `(category r4, ...)` / `(category r4, message r5)`, and
  `sub_82B7D1C0` delivers through the listener's slot 1 `(this, category,
  type, message)`. Category 2 is storage (UIMemCard+100 handles types 0, 2,
  4, 6, 9 in `sub_8333A800`; it is registered: 3 listeners). The profile
  manager's handler `sub_82E587B0` takes category 2 results, category 3
  type 0 data blocks (posted at load from `sub_82D0C0xx`; a flag bit at
  message+64 makes it post a `PROF_SAVE` request) and category 43 queries.
- **Frontend commands** (handler `sub_82DE94B8`, names near `newSP` in the
  strings): `startPressed`, `querySavedGames`, `continueSP`,
  `startSavedSingleplayer`, `newSP` (`sub_82DCBA60(frontend,
  atoi(argument))`; the argument lands at request +16; auto start passes
  1), and a case calling `sub_82DCF548(frontend, string)`, likely the
  load/continue path. (Superseded by the lazy-device-selection finding
  below.) **Was next:** the likeliest missing gate is the device
  selection (and "continue without saving" choice) that `startPressed`
  drives through UIMemCard; find that case and either run it or call the
  manager's device-selection path (`sub_83510330`) after setting the user,
  then retest a checkpoint. Failing that, find ServerSaveEntity's save
  handler (type info near `0x83CF6BE8`) and the checkpoint gate there
  (`ServerSettings.DisableCheckpoints` is unset in the settings file).
- **Other ports' save handling** is summarised in
  [RecompProjects.md](./docs/RecompProjects.md#save-and-storage-device-survey).
  MW2's port seeds its memcard device table after init; our SDK's selector
  and device data already behave as titles expect.
- **Superseded (2026-11-03): the real frontend does reach the main menu.**
  `scripts/Start-NormalCampaign.ps1` goes through the stock title screen
  and menus to New Campaign and Resume Campaign
  (`normal-20261103-055240-4a66bd6b.log`, `normal-20261103-055747-a8eb0a35.log`;
  see "Persistent normal campaign flow" above). Those runs differ from the
  failing ones below in several ways: the isolated settings copy, an explicit
  signed-in profile (`--selected_user_profile`, `--user_profile_xuid`,
  `--user_profile_signed_in`), the SDK at `bd227f4`, and Start tapped only
  while Splash is active. Which of these made the difference is not
  established. The record of the 2026-11-02 runs follows.
- **(2026-11-02) The real frontend did not reach the main menu.** Without
  `--auto_start_campaign`, pressing Start on the title screen loads Game
  and then stays black: after one `XamUserGetXUID` the per-frame sign-in
  polling never starts (`run-20261102-212502-frontend.log`). With
  `--skip_splash` and no auto start the frontend loop runs (sign-in polling
  continues) but the screen is black and silent; `--guest_sampler` shows
  the main thread spinning in `sub_82B5E588`, the D3D GPU-progress poll
  (reads the ring read-pointer copy via device+10896, 5000 ms timeout),
  called from `sub_82B5A298` (`run-20261102-212909-skipsplash-sampler.log`).
  The menu's GPU work never completes. `--guest_sampler` also breaks splash
  movie playback (EA/Dolby movies replay; `run-20261102-212733-...`), so
  sample with `--skip_splash`.
- **Device selection is lazy (static).** `sub_83518690`, run first by all
  eight storage jobs (vtable-dispatched, no direct callers), compares the
  device object's device with the global record at `0x83CF1770` and, when
  none is chosen, calls `sub_83510330(devobj, size at 0x83CF1740, mode)`.
  That returns 13 while the storage user is -1, calls the selector
  (`0x82FA3BB0`) until it returns 997, polls the overlapped result, fails on
  device 0, and reads device data. Only storage-manager code
  (`sub_8350E5xx`-`sub_8351ACA0`) touches `0x83CF1740`-`0x83CF1800`, so
  nothing upstream checks for a selected device: preselecting one should not
  make a checkpoint save start.
- **Frontend save UI (static).** Command table at `0x82A2D900` (`{name,
  id}` pairs; dispatcher `sub_82F16AD0` switches on id-12 through
  `sub_82EFA558`'s map at this+0x41A10): `startPressed` 83, `continueSP`
  101, `memCardResponse` 109, `changeStorageDevice` 129, `doLastSavePoint`
  19, `saveSettings` 79, `numDialogs` 128 (stored at this+0x82C44).
  `sub_82EFAE40` (per-frame) raises `isSavingChanged` from byte
  this+0x42588 and from `sub_82EE8690` = component(this+0x41B2C) slot 10
  "saving" while `numDialogs` is 0; it sends `continueWOSaving` when that
  component's state (+136) is 4 or 7. `PROF_SAVE` users `sub_82EF3400`/
  `sub_82EF34C8` are profile-settings save/load through this+0x41B40, not
  checkpoints. **Next:** check at runtime under auto start whether the
  components at this+0x41B28/+0x41B2C exist (the frontend object is
  probably the UI singleton at `0x83CA2298`; verify the vtable) and what
  their state is; then find what drives `doLastSavePoint` and the
  checkpoint save into that component.
- **Done: the auto start now runs the frontend's own memcard setup.**
  `--gameplay_save_ui_trace` (launcher `-TraceSaveUi`, which also enables
  `--gameplay_memcard_trace`) hooks the frontend update `sub_82F211B8`.
  It confirmed the frontend is the UI singleton (`0xDE193C90`, vtable
  `0x82A31038`) and that +0x41B2C was null under auto start
  (`run-20261102-214131-saveui.log`). The setter is `sub_82F0D120(frontend)`
  (reached from `sub_82F14878`): unless `Client.IsBeta`, it assigns a factory
  UIMemCard to +0x41B2C and runs slot 3 with the wide name "BF : Bad Company
  2" (two variants, chosen by `sub_8331BB10`) and a two-entry map
  (`SAVEDATA_CPOINT`, `SAVEDATA_PROFILE`). The old hand-built setup (narrow
  `BFBC2`, empty map, component never attached) and
  `auto_start_campaign_storage_name` are gone; `CreateStorageManager` now
  calls `sub_82F0D120` on the singleton. Verified in
  `run-20261102-214815-117389ac.log`: map count 2, +41B2C = UIMemCard
  (state -1), storage user 0, SP_04 opening skip confirmed. A checkpoint
  pass is still to be tested.
- **Checkpoint still not written with only the memcard setup.** User run
  `run-20261102-215015-84552629.log`: died and used Restart From Last
  Checkpoint (works in memory), but no `[XContent]` call, no files, and
  UIMemCard state stayed -1.
- **The auto start can run the frontend's `userLogin` handler** (now
  opt-in, see below)
  (`sub_82F14878`, this = frontend+0x4196C): memcard setup
  (`sub_82F0D120`), `Settings/GameSettings` through the profile manager
  (this+468), flag +0x40C54, `sub_82F11E70` (queues the SAVEDATA_PROFILE
  request via `sub_833283E0`, size 0x10D000, type 4), `userLogin` event,
  frontend+0x82B4C = 1. Then `SetStorageUser(0)` on the same thread.
- **Missing generated function `0x8331CF30`** (the storage manager's creator
  callback, a storage-result name lookup): codegen split its 34 jump-table
  targets (`lis r11,0x82AA; addi r3,r11,X; blr` each; default `0x8331D174`)
  into functions and never emitted the dispatcher, so the first storage job
  was FATAL (lr `0x8350E018`, `run-20261102-220428-c66b4121.log`). Added as
  `PendingGameFunction8331CF30`, which decodes the target from the image.
- **First storage traffic ever** (`run-20261102-220758-5f39685e.log`):
  `XamShowDeviceSelectorUI` (user 0, type 1, flags 0x200) 15 times, device
  data for device 1 twice, enumerate saves on device 1, then SIGABRT: the
  `owning_thread == 0` assert in `RtlEnterCriticalSection` on the storage
  thread (guest frames unsymbolised), i.e. an uninitialised or corrupted
  critical section. Before that the profile manager queried
  `XamUserGetSigninState(user=-1)` (lr `0x82E25880`): it has no signed-in
  user index. Suspect the skipped `readyToLogin` (command 125) step, which
  likely records the controller before `userLogin`. Also unexplained: why
  the selector is called 15 times (the caller retries until 997).
- **`readyToLogin` (command 125)** only sets frontend+0x82BE1. The per-frame
  `sub_82DCB740` (frontend from the UI singleton, called from virtual
  `sub_82DD3AB0`) then signs a user in through `sub_82DC5F88(obj, user)`,
  either from a pending login (+0x82BE2 set, user at +0x82BE4, signed in)
  or a button press while the login component (+0x41B28, user at +36) has
  none. `sub_82DC5F88` gives the profile manager its user
  (`frontend+0x41B40` -> `sub_82E25A28`), sets the input and login
  components' user (`sub_8312B950`), notifies `sub_8331BAE0()`, fires the
  component's login event, clears 0x82BE1 and sets +0x843EC. Setting those
  flags under auto start did nothing in 10 s (`sub_82DCB740` apparently runs
  only on the title screen) and disturbed the startup (empty level global,
  hang), so it was removed. The profile manager still has user -1.
- **The `userLogin` path deadlocks after the save enumeration**, so it is
  now opt-in: `--auto_start_campaign_user_login` (default false). The
  default again calls only `sub_82F0D120` (SP_04 loads and plays,
  `run-20261102-222931-ebb6c009.log`). With the option on, runs hang
  (`run-20261102-221419-74de3b95.log`, `-221753-storage-sampler`,
  `-222158-queuelock`, `-222452-lockwatch`) or abort with the
  `RtlEnterCriticalSection` assert (`-220758-5f39685e`). Sampler: the main
  thread (frontend update `0x82EFAF04` -> UIMemCard slot 4 `0x8332DCF4` ->
  `sub_83515C90` -> `sub_835148B8`) and the storage worker (job
  `0x83518B24`... -> `sub_83516C60` -> `sub_83516BE0`) both block in
  `sub_82BDA7C0` (`RtlEnterCriticalSection` wrapper; count at cs+32,
  leave `sub_82BDA858`). Both lock (queue)+32; the main side's queue is
  this+144 of `sub_83515C90`'s this, which I assumed is the manager. The
  `--gameplay_save_ui_trace` watch of manager+0xB0 (that assumption) sees
  it change right as the worker is in `sub_83511A90` (the
  `XamContentCreateEnumerator` wrapper: user, device job+8, type 1/3, 1
  item, handle to a 312-byte stack struct cleared by `sub_83514308`), but
  the values (device id 1, status 0, abort byte 1) match the device
  object's fields, so manager+0xB0 is probably the device object and the
  deadlocked lock is still unidentified. **Next:** get `sub_83515C90`'s
  `this` and `sub_83516C60`'s r4 at runtime (both are direct calls, so
  read them from the stack or hook a dispatcher-visible caller), dump that
  lock while hung, and check who entered it without leaving; also check
  whether skipping `sub_82DC5F88` (profile manager user -1) is why.
- **Direct runs crash during the SP_04 load.** Launching the executable
  without the launcher (default settings, not the isolated copy) crashed
  twice at `bfbc2_recomp_Game.dll+0x166145E` after looking up
  `objects\weapons\unlock\ru_scope_reddot_kobra`, before and after the
  memcard change; launcher runs do not load that asset. Use the launcher.
- **Level checkpoints exist.** SP_04 has 20 `SaveEntityData` ("Last
  Checkpoint", file `SAVE_4163368501`) and `AlternateSpawnEntityData`
  ("New Player Position").
- **Engine debug features found in the strings.** Client:
  `DebugMenuOnLThumb`, `SpawnPoint`, `InvertFreeCamera`; camera types
  `FreeCamera`, `ToggleCamera`; Server: `IsGodMode`, `IsJesusMode`,
  `HasUnlimitedAmmo`, `RespawnOnDeathPosition`, `IsAiEnabled`;
  `GameRender.DebugRendererEnable`. SP_04 defines `DebugMenuItemEntity`
  section skips (Landing, Town, Race, Race 2, Race 3, Comm Base) whose
  `OnActivated` events stop the helicopter cutscene, open combat areas,
  clear the LZ, and so on. With `Client.DebugMenuOnLThumb true` and
  `GameRender.DebugRendererEnable true`, pressing left thumb (`bt=64`) in
  the helicopter showed nothing (runs `run-20261102-193851-d96a18d0.log`,
  `run-20261102-194107-5008d5f6.log`); the retail build may have stripped
  the menu UI. Untested: L3 on foot, `Client.SpawnPoint <name>`, and how
  `FreeCamera` is entered. Firing a debug item's `OnActivated` from code
  would be a real section skip.

### Latest session, part 3: manual survey mode (user-requested workflow)

Scripted navigation is slow, so the user offered to move to a spot in game
for diagnostics. **Use this before more stick scripting.** Ask the user to
run, for example:

```powershell
.\scripts\Start-SurveySession.ps1 -Level SP_04 -Target "-175,508,476" -TargetLabel "BuildingBlocks walls"
```

- A panel at the top left ([bfbc2_survey.cpp](./src/bfbc2_survey.cpp))
  shows the live main-pass eye, the target, distance, and how far to turn
  and look (math in [bfbc2_survey_math.h](./src/bfbc2_survey_math.h), unit
  test `bfbc2_survey_test`, turn sign checked against the SP_02 stick data).
- **F7** cycles the native layer: 50% overlay, game only, native opaque
  (`NativeRenderSystem::SetOverlayAlpha`). **F8** captures: logs
  `[Survey] capture=N token= eye= camera_z=`, dumps the next frame's
  constants (`FrameCapture::RequestConstantDump`) to
  `outout\runs\survey-<run>\constants-capture-N.bin`, then shows each view in
  turn with the panel hidden and logs `[Survey] shot capture=N view=V`.
  [Watch-SurveyCaptures.ps1](./scripts/Watch-SurveyCaptures.ps1) (started
  by the session script) saves `capture-N-overlay|guest|native.png`
  (1280x720 client area) in the same folder. The player must hold still
  for about 8 seconds. The session ends when the window is closed.
- Launcher: `Start-GameplayTest.ps1 -Survey [-SurveyTarget x,y,z]
  [-SurveyTargetLabel text]` (requires `-NativeRenderMode overlay`). Cvars:
  `bfbc2_survey`, `bfbc2_survey_target`, `bfbc2_survey_target_label`,
  `bfbc2_survey_output_dir`.
- **SDK patch** [rexglue-immediate-drawer-texture-release.patch](./patches/rexglue-immediate-drawer-texture-release.patch)
  (last in the initializer): the D3D12 and Vulkan immediate drawers
  compared an iterator invalidated by `pop_back()` when releasing the last
  deferred texture. The first ImGui panel in a debug build aborted with
  `deque iterators incompatible` (run `run-20261102-183432-51f71755.log`).
  The full patch sequence was re-verified against the working SDK.
- **First user survey** (`out/runs/survey-20261102-184522-1272d8b3`, two
  captures on foot near (-73, 526, 648)): both frames contain BuildingBlocks
  8-16 m ahead, but those use the `buildingblocks_concrete` shader set (one
  of the 8 concrete placements), so they draw the fallback checker. The
  large checker shapes are rocks and cliffs whose `SP04_CliffFace` texture
  format is unsupported. `bfbc2_static_scene_test ... <csv> sp_04` now also
  writes `<csv>.materials` (per-placement subset status, same row order) to
  find decoded placements. 187 SP_04 placements are decoded; the densest
  groups are near (-153, 504, 473), (-150, 500, 455), (-181, 510, 478), and
  (-210, 520, 505), about 200 m south-west of the user's spot. Next survey
  target: `-165,507,480`.
- **Second user survey** (`out/runs/survey-20261102-185333-551b8a88`,
  log `run-20261102-185333-551b8a88.log`, 6 captures at (-208..-210, 524,
  483..490), right at the SnowStones walls). The guest images show the
  walls clearly (rubble stone, white snow ledge on top, one horizontal
  band). **New blocker: main-pass camera detection fails in this area.**
  Most censuses log `main=-1 basis=none`; no draw group has a camera because
  no main-target draw carries the per-object layout with a view matrix in
  `c8-c11` (capture 1 dump: 344 main-target draws, 33 match W/WVP, 0 have a
  view). Only occasional frames (tokens 22800, 23400; 18 draws) decode, so
  the native overlay is empty in captures 1-3, 5, 6. Captures 1-3 also
  logged the same stale token 21010 because `latest_camera` keeps the last
  decoded frame. **Fixed (2026-11-03, uncommitted):** those draws carry
  world-to-clip rows plus the eye (c0-c3 + c4, or c4-c7 + c9);
  `DecodeXenosViewProjectionCameraConstants` decodes them, and `TargetOf`
  now ignores stencil bits so coverage still counts static draws. See the
  plan's "World-to-clip camera layouts". Replaying the six dumps gives one
  camera per frame in all of them.
- **Third user survey (2026-11-03, confirms the camera fix live)**:
  `out/runs/survey-20261103-101421-2316e254`, log
  `run-20261103-101421-2316e254.log`, built with the fix (uncommitted).
  Four captures, each with a distinct token: 1 (token 16606, eye
  (-184.60, 538.76, 523.68), above the town looking down), 2-4 (tokens
  19899, 20152, 20730, eyes about (-208..-215, 524, 483..490), at the
  SnowStones walls, the spot where the second survey failed). Replaying the
  dumps: 264, 140, 75, and 134 draws decoded, each frame one eye plus the
  near weapon pass; captures 2-4 have **zero** object-layout draws, so the
  old decoder would have given an empty native layer. The native layer drew
  in all four. 57 of 61 censuses had a main pass (misses: two at load and
  two 76-draw frames, tokens 8508 and 10214, probably a menu). The census
  after capture 1 placed 218 main draws with clip agreement 218/218.
- **Visual comparison (by eye, not measured):**
  - Placement matches: native wall tops and outer corners land on the guest
    walls (capture 4 top edge about y=185, right edge about x=995; capture
    2 wall top about y=275; capture 1 curved centre wall). The capture-3
    fallback cylinder sits on the guest's red barrel.
  - No depth occlusion: native walls run to the bottom of the frame through
    the ledge the player stands on and hide nearer guest objects (stairs in
    capture 4, gun, railing). The native layer neither draws terrain nor
    tests the guest depth, so buried and occluded wall parts show.
  - **SnowStones texture is wrong**: the guest walls show large,
    high-contrast rubble stones; the native ones are finer, flatter grey at
    roughly a third of the stone size (clearest in capture 4). This matches
    the plan's open item that `BuildingBlocks_Main_SnowStones` (pixel
    shaders 63 and 751) is drawn as single-layer `Dt_Stonewall_006` on the
    tiling UV but is probably world-space triplanar like Walkway.
  - Checker fallbacks remain for unsupported materials/textures (barrels in
    capture 3, rock/cliff blob in capture 1).
  - The earlier "native snow top too large and white" concern: on the
    capture-1 centre wall the white top looks about as wide as the guest's.
- **Next (recommended):** decode the SnowStones material (triplanar
  coordinates and layers) and compare against captures 2-4. Native depth
  occlusion against the guest depth would make overlays easier to read but
  does not block that.
- **Checkpoint question during this survey:** no evidence of a save. The
  log has no `[XContent]` or `PROF_SAVE` lines, but survey launches do not
  enable `xam_user_profile_trace`, so it could not show one. `PROF_SAVE` on
  disk was last modified 04:04:44 local, though the 05:56 normal-flow save
  cycle did not change that time either, so mtime is a weak signal. Survey
  launches use `--auto_start_campaign`, the path where checkpoint passes
  were silent before; persistent checkpoints work through
  `Start-NormalCampaign.ps1`. To check this path, add
  `-ExtraArguments --xam_user_profile_trace=true`.
- Capture 4 (token 22755) did draw natively. `2*overlay - guest` recovers
  the native layer (scratch script; noisy where the game moved). The native
  walls cover the same screen region as the guest walls and share the
  grey-stone/white-snow palette, but the native top surface looks larger
  and whiter than the guest's thin ledge, so placement height or the
  Walkway snow blend may be off. Not yet a verification.
- Verified end to end by an automated SP_04 session
  (`run-20261102-184028-a2cdf43c.log`): F7 cycled all three views, F8 wrote
  the dump (2001 draws) and three distinct screenshots, the window closed
  without an abort report.

### Latest session, part 2: SP_04 (more open level, user suggestion)

SP_02's start pocket cannot see the walls, so the session moved to SP_04,
which has 195 BuildingBlocks placements with the same SnowStones shaders.

- **Per-placement shader sets** (needed for SP_04):
  [bfbc2_static_scene.cpp](./src/bfbc2_static_scene.cpp)
  `ReadSpawnShaderSets` reads `Levels/<level>.dbx`:
  each `StaticModelGroupMemberData.SpawnDatas[]` entry has an `Enumeration`
  and a `MeshShaderSet`, and the group's `CompositeHavokAsset.Enums` array
  gives each placement's enumeration (parallel to `Assets`). The resolver
  restricts candidate shader sets to the named one (cache keyed by mesh and
  set). In SP_04 the BuildingBlocks meshes list 7 sets and several compile,
  so they were `shader-set-ambiguous` before. Now SP_04 resolves `20/63 (17
  layered, 5 decoded)` with 804 spawn shader sets; SP_02 is unchanged
  (`23/45 (15 layered, 5 decoded)`, 75 spawn sets). 8 SP_04 placements use
  the concrete set, whose subsets stay `diffuse-texture-ambiguous`.
- `bfbc2_static_scene_test <overlay> [csv] [level]` takes the level
  (default `sp_02`); the 3-group check applies only to SP_02. SP_04 overlay
  this session: `overlay-b75d93365378e071.fbrb` (SP_03:
  `overlay-5d55f645112ec265.fbrb`). Launching a level once builds its
  overlay. SP_03's blocks use jungle shaders (not decoded); SP_01 has none.
  Later levels are named `sp_005`... and do not fit `--campaign_level`.
- **SP_04 intro skip**: the opening is the in-engine cutscene `CS_26 -
  Intro` (skippable, same object layout as `CS_11`). `IntroSkipGate` and
  the launcher now skip it; `-StickScript` and GPU trace accept SP_02 or
  SP_04. `Start-NativeRenderingTest.ps1 -Level SP_04`. Verified: three
  windowed runs confirmed the skip about 58 s after the window appears.
- **SP_04 opening is a helicopter gunner ride** (eye about y=529-571). The
  camera decode and coverage work there (`clip_agree=54/54` in the first
  run). The walls (clusters near (-175, 508, 476) and (-220, 512, 476)) did
  not appear in any capture: the helicopter circles over the base around
  (-16..-80, 529, 742) facing +x for most of the ride and only turns to
  -z (toward the walls) about 94 s after the skip. The turret barely
  responds to the right stick (yaw unchanged, pitch about 0.8 degrees per
  300 ms pulse). In one run the gunner was killed (red death camera) about
  80 s after the skip while idle, which freezes the view.
- Runs: `run-20261102-180823-0572b927.log` (overlay, skip),
  `run-20261102-181149-ecf8fddf.log` (turret pulses, survived),
  `run-20261102-181459-d6ea6920.log` (died).

Verification: `bfbc2_recomp` builds; `bfbc2_static_scene_test` passes on
SP_02 and SP_04 overlays; `bfbc2_intro_skip_test` (now with SP_04),
`bfbc2_synthetic_input_test`, `bfbc2_scene_snapshot_test`,
`bfbc2_native_renderer_test`, and `bfbc2_draw_coverage_test` exit 0;
Pester 34 passed, 1 skipped.

### Latest session, part 1: scripted sticks; SP_02 guest view not reached

Goal was next step 1 (a guest view of the BuildingBlocks to check the
layered decode). The tooling works; the view was not obtained.

- **SDK patch** [rexglue-synthetic-stick-input.patch](./patches/rexglue-synthetic-stick-input.patch),
  last in [Initialize-Sdk.ps1](./scripts/Initialize-Sdk.ps1):
  `SyntheticInputStep` gains `thumb_lx/ly/rx/ry`; a nonzero axis replaces the
  device value. Verified per the SDK patch workflow: the full sequence
  applies to a fresh index from `HEAD` and matches the working SDK except the
  two gitlinks and a pre-existing whitespace-only difference in
  `virtual_file_system.cpp`; `git apply --check -R` passes.
- **Stick script**: `--gameplay_stick_script` and
  `--gameplay_stick_script_after_intro_ms` (parser in
  [bfbc2_stick_script.h](./src/bfbc2_stick_script.h), runner
  `RunStickScript` in [bfbc2_gameplay_test.cpp](./src/bfbc2_gameplay_test.cpp)).
  Launcher: `-StickScript "ly=32767@8000;@2000;rx=24000@300"
  -StickScriptAfterIntroSeconds 3` on both `Start-GameplayTest.ps1` and
  `Start-NativeRenderingTest.ps1`; it requires the SP_02 auto-skip. Steps are
  `axis=value[,axis=value]@ms`; `@ms` alone waits. The guest polls input
  many times per frame (6,000 polls lasted about one second), so each step
  is a maximal owned sequence cancelled by time, not a poll count.
- **Camera trace**: each `[Coverage]` census now also logs
  `eye=(x, y, z) camera_z=(...)` of the main pass. View forward is
  `-camera_z`. Use `-PassCensusInterval 30` to steer.
- **Calibration** (debug build, from the stuck point below): `rx=24000@200`
  turns about 4.6 degrees, `@300` about 6.2 degrees; `ry=-24000@200` pitches
  down about 3.3 degrees, `@300` about 5.5 degrees. Full deflection for 1 s
  turns about 180 degrees (strong acceleration). Positive `rx` turns right,
  negative `ry` looks down.
- **Finding (user-confirmed: the mission-2 start path is very
  constrained):** `ly=32767` from the start eye (243.37, 175.35, -148.45)
  walks about 17 units and stops at (233.76, 174.70, -162.97). Strafing
  left or right there does not move the player.
- From that point,
  `ly=32767@8000;@2000;rx=24000@300;@1500;rx=24000@300;@1500;rx=24000@300;@1500;rx=24000@300;@1500;rx=24000@200;@1500;ry=-24000@300;@1500;ry=-24000@300;@1500;ry=-24000@300;@1500;ry=-24000@200;@1500`
  aims at the wall cluster near (214, 159, -318), about 157 units away
  (`camera_z=(0.110, 0.118, 0.987)`, run
  `run-20261102-165914-196ae9bf.log`). In the 50% overlay the native walls
  are drawn over frosted tree canopy: **the guest's walls are hidden by the
  forest from every reachable start position**, so the decode is still
  unverified.

Verification: `bfbc2_recomp` and `bfbc2_synthetic_input_test` build;
`bfbc2_synthetic_input_test` (now with stick and parser checks) exits 0.
Pester `tests/Start-GameplayTest.Tests.ps1`: 34 passed, 1 skipped. A
`-StickScript` bad-syntax case was dropped from Pester because the
`ValidatePattern` rejection threw when the script was called directly but
not inside the Pester harness; the C++ parser rejects bad syntax and is
unit-tested. Other native unit tests were not re-run (no change to them).

### Previous session: layered material rendering

The two decoded BuildingBlocks families (Walkway and Stones) are now drawn
natively with their decoded albedo and occlusion. Details and numbers are in
the plan's "Layered material rendering".

Verification: `bfbc2_recomp` and the native unit tests build. All of
`bfbc2_draw_coverage_test`, `bfbc2_pass_census_test`,
`bfbc2_xenos_camera_test`, `bfbc2_scene_snapshot_test`,
`bfbc2_native_renderer_test`, `bfbc2_mesh_data_test`,
`bfbc2_native_content_test`, and `bfbc2_shader_database_test` exit 0.
`bfbc2_shader_database_test <Single.res>` passes its corpus checks, including
the Walkway lit-program hashes. `bfbc2_static_scene_test <overlay>` reports
`resolved 23/45 unique subset materials (15 layered, 5 decoded)` and lists the
layer textures by slot. Four SP_02 app runs (strict `static`, relaxed
`static`, `overlay`, `diagnostic`) are listed below. Pester was not run (no
launcher code changed).

What changed:

- **Recognition** in [bfbc2_static_scene.cpp](./src/bfbc2_static_scene.cpp)
  `ResolveLayeredModel`: every program of the subset's shader entry that
  samples a texture must hash (`HashXenonShaderCode`, FNV-1a of microcode and
  literals, in [bfbc2_shader_database.cpp](./src/bfbc2_shader_database.cpp))
  to one family in `FindLayeredPixelShaderModel`. The subset must have the
  32-byte layout, and the vertex declaration must have `FLOAT16_2` usage
  index 4 at offset 20 and index 6 at offset 28. Each sampled slot must name
  the same texture in every program and resolve. Otherwise the subset stays a
  layered substitute.
- **Data model** in [bfbc2_scene_snapshot.h](./src/bfbc2_scene_snapshot.h):
  `StaticMaterialModel`, `StaticSubsetMaterial::model` and `layer_textures`
  (slot 1-4), `decoded_layers()`. `substitute()` is false for a decoded
  layered subset.
- **Mesh**: `StaticMeshVertex::texcoord1` (offset 20 of the 32-byte layout).
  The native content cache is now version 2; the first run after this change
  logs `Removed invalid native content cache ... header does not match` for
  every old file and decodes again. That is expected once.
- **Renderer** in [bfbc2_native_renderer.cpp](./src/bfbc2_native_renderer.cpp):
  4-wide texture table (guest slots 1-4 at `t0-t3`), a second UV input,
  `MaterialConstants` = eye position (inverse of the guest view), model, and
  alpha. Both formulas are in `kStaticMeshShader`, with a flat face normal
  turned toward the eye. `CoveredTextureDecision` requires every layer.
  Startup loads the layer textures plus the base layer.

SP_02 runs (logs in `out\runs`):

- Strict `static` (`run-20261102-160154-bcb61f7f.log`): still `native=0`,
  yields `incomplete=748 substitute-material=752` at frame 1500. All 12
  textures uploaded with 0 failures. The remaining substitutes are the
  undecoded layered props.
- Relaxed `static -AllowSubstituteMaterials`
  (`run-20261102-160427-7e5733f1.log`): native from frame 792,
  `native=1057 streak=1009` at frame 1800; 70 draws per frame, 36 decoded
  layered. The capture shows horizontal stone courses on the block walls and
  white snow tops.
- `overlay -CoverageFilter` (`run-20261102-160708-f2589e81.log`): same draws.
  At the scripted viewpoint the guest's blocks are hidden behind the weapon,
  trees, and snow, so **placement, hue, and the Stones `1 - tex1` inversion
  are still unverified against a guest frame.**
- `diagnostic` (`run-20261102-160937-4c3efe03.log`): 492 draws (133 decoded
  layered), so the output-pass refactor works in that mode too.

New finding: `BuildingBlocks_Main_SnowStones` (pixel shaders 63/751) is
treated as single-layer, but its literals include the Walkway projection
scales `-0.3, -0.15, 0.15`. It is probably world-space triplanar, so its
tiling-UV draw is likely wrong. Disassemble it before relying on it.

**Open decision for the user / plan owner (unchanged).** Hand-decoding each
family into a native HLSL model works but grows with every prop (about 20
shaders for 13 meshes). The scalable alternative is to translate the guest's
own pixel shader microcode with the SDK's shader translator, which the plan
lists as out of scope ("general Xenos shader translation"). Ask before
choosing it. This session's hash-based recognition works with either
approach.

### Previous sessions (summary)

- `4a099ca` parsed Xbox 360 shader containers, mapped program texture slots
  to pixel-shader sampler registers (12,650 of 12,739 SP_02 records), and
  decoded the two BuildingBlocks families offline (plan, "Layered material
  decode"). Research tools: `shader_database_survey.py` and
  `xenos_disasm.cpp` in [scripts/research](./scripts/research).
- `7cb62ea` added the material gate (`kSubstituteMaterial`) and the layered
  classification. Strict SP_02 has yielded `substitute-material` from then
  on.

### Current state

- Modes: `bfbc2_native_render_mode=off|diagnostic|overlay|static`, default
  `off`, D3D12 only. `diagnostic` replaces the guest output. `overlay` keeps
  the emulated frame and blends the native static scene over it at 50%, as
  a guest-output post-processor. `static` is the strict mode (option 4,
  done): it replaces the output only for frames that pass every check and
  yields the rest to emulation.
- Frame boundary: the SDK observer patch adds a command-processor swap
  observer that runs before `IssueSwap`. One snapshot is published per
  command swap, so camera and presented frame are coherent. The renderer
  ignores any snapshot from another frame. `VdSwap` is recorded only as
  `guest_frame_token`.
- Camera: from BFBC2's per-object vertex constants (`c0-c3` world, `c4-c7`
  world-view-projection, `c8-c11` view, `c12` eye), read only from the
  main-scene pass selected by
  [bfbc2_pass_census.cpp](./src/bfbc2_pass_census.cpp). Only the view and
  the x/y projection scales come from the guest; depth uses a native
  infinite-far projection with near 0.1. `c188-c195` is zero in steady state.
- Draw coverage: [bfbc2_draw_coverage.cpp](./src/bfbc2_draw_coverage.cpp).
  Each LOD0-2 subset of a placed mesh has a signature (index count plus
  FNV-1a of its raw index bytes; 99 in SP_02). Matching draws are hashed in
  `FrameCapture::ObserveCoverage` and mapped to a placement by translation
  and rotation from either constant layout. The main pass spans every census
  group with the main target's key apart from the camera hash. Steady state
  from frame 900: 67 main-pass matches, 47 placed on 27 placements,
  `clip_agree=47/47`. **Placement and camera alignment is proven
  numerically.**
- Unplaced-match policy (step 1 of the last handoff, done): every unplaced
  main-pass match is logged as `[Coverage] token=N unplaced ...` with index
  count, translation, and nearest placement. All 20 in SP_02 are other meshes
  whose index data equals a placed subset's. The evidence per class is in the
  plan's "Unplaced-match policy" table, checked against the frame-1500 dump.
  At startup,
  [bfbc2_static_scene.cpp](./src/bfbc2_static_scene.cpp)
  `MarkSharedSignatures` hashes all 657 MeshData resources in the level
  archive (30 do not parse). It marks placed signatures that another mesh
  shares (`StaticDrawSignature::shared`; 6 of 99, on 10 subsets). Unplaced
  matches of shared signatures count as `main_ambiguous_draws` and do not
  block `main_pass_resolved()`. SP_02 now logs `main_ambiguous=20
  resolved=true`.
- Strict mode (step 2, done): `ClassifyStaticFrame` in
  [bfbc2_scene_snapshot.cpp](./src/bfbc2_scene_snapshot.cpp) returns one
  `StaticFrameDecision` per frame. `RenderStatic` in
  [bfbc2_native_renderer.cpp](./src/bfbc2_native_renderer.cpp) adds
  `assets-not-ready` and `renderer-error`, draws only the main-pass
  placements when native, and logs `[NativeStatic]` decision changes and a
  summary every 300 frames. Two SP_02 runs were native for every frame from
  command frame 793 to the timeout at frame 1800 (streaks of 1,008 and
  1,010). Every yield was `incomplete` (before frame 723 and during the
  771-792 transition). A screenshot showed the stone and BuildingBlocks on
  the cleared background with the fallback checker material.
- Level identity is inferred, not observed. A frame is native only if
  placed main-pass draws agree with this level's DBX placements, so another
  level yields as `no-placements`. A real observation was not possible in
  project code: the guest opens other levels' `level-00.fbrb` through
  symbolic links to the game device. Only the selected level's overlay goes
  through the project's cache device.
- Known gaps in `static`: substitute and undecoded layered materials reject
  a frame, so strict SP_02 frames yield `substitute-material` until every
  layered prop in the main pass is decoded. Only the two BuildingBlocks
  families are decoded (see the latest session above). Only static
  placements are drawn, without terrain, characters, or occlusion by
  geometry the native scene lacks. A placed match of a shared signature
  still counts as covering the placement.
- `diagnostic` and `overlay` use shared `BeginOutputPass`/`EndOutputPass`
  helpers. Both were re-run this session and draw.
- Shutdown (audit finding 7) is fixed on the BFBC2 side, but no window
  close has exercised it; all runs ended by launcher timeout.

### How to run and inspect

```powershell
cmake --build out/build/win-amd64-debug --target bfbc2_recomp
.\scripts\Start-NativeRenderingTest.ps1 -Mode static -PassCensusInterval 300 -TimeoutSeconds 140
.\scripts\Start-NativeRenderingTest.ps1 -Mode overlay -CoverageFilter -PassCensusInterval 300 -TimeoutSeconds 130
.\scripts\Start-NativeRenderingTest.ps1 -ConstantDumpFrame 1500 -TimeoutSeconds 130
```

- A timeout exception is the normal end of these runs. Read the printed log.
- `[PassCensus]` lines list per-frame passes; `*` marks the main pass.
- `[Coverage]` lines precede each census: totals (including
  `main_ambiguous`), per-group counts, then one `unplaced` line per
  unplaced main-pass match. A `shared=false` line is a required placement
  that the native scene lacks.
- `[NativeStatic]` lines appear only in `static` mode. The expected values
  for all of these are in
  [Testing](./docs/Implementation/Testing.md#strict-static-mode).
- Constant dumps go to `out\runs\constants-<run>.bin` (~20 MB, game-derived,
  keep local). Analyze them with
  [scripts/research](./scripts/research): `analyze_camera_layout.py`,
  `match_static_placements.py`, `analyze_main_target_placements.py` (clip
  agreement on the main target), and `dump_constants.py`. Run them with
  `python -I`; they need numpy. `out\runs\constants-20261102-104357-622d5472.bin`
  is a frame-1500 dump of the opening view. To see which draws share a world
  with a given translation, compare `c4-c6` (or `c0-c2`) column 3 across the
  1280-pitch main-target records; subsets of one object share the world
  matrix.
- `bfbc2_static_scene_test.exe <overlay.fbrb> [instances.csv]` prints the
  scene, the MeshData scan, and each placed subset whose signature is
  shared. The merged SP_02 level is the ~176 MB `overlay-*.fbrb` in
  `C:\Users\KENP\Documents\bfbc2_recomp\cache\bfbc2_package_overlays_v1`.
  It was `overlay-20dd2aacbecfbcf2.fbrb` this session; the name is a cache
  hash and can change. The scan takes under 3 seconds.
- Screenshots: no repository tool exists. Use `PrintWindow` (flags 3,
  after `SetProcessDPIAware`) on
  the `bfbc2_recomp` window from a PowerShell script started with
  `Start-Job` before the launcher. The 1280x720 output appears in the
  top-left of a 1920x1080 capture because of DPI scaling. The last two
  sessions waited for the window, then captured at 85 and 115 seconds after
  it appeared; frame ~1200 is about 85 seconds in. The script takes the
  output prefix and delays as arguments; crop to `0,0,1280,720` before
  viewing.
- Unit tests: `bfbc2_draw_coverage_test`, `bfbc2_pass_census_test`,
  `bfbc2_xenos_camera_test`, `bfbc2_scene_snapshot_test` (includes the strict
  classifier), `bfbc2_static_scene_test`, and `bfbc2_native_renderer_test`.
  `bfbc2_mesh_data_test` and `bfbc2_native_content_test` cover the mesh
  decoder and cache. Launcher: `Invoke-Pester
  tests/Start-GameplayTest.Tests.ps1` (32 passed, 1 skipped on Windows at
  `7cb62ea`; not re-run since, as no launcher code changed). All native unit
  tests passed at this session's commit.
- Shader database: extract it with `bfbc2_fbrb_test.exe <overlay.fbrb>
  --extract-entry Levels/SP_02/shaders/Single.res <out>\Single.res`, then
  `bfbc2_shader_database_test.exe <out>\Single.res` (corpus checks) and
  `python -I scripts\research\shader_database_survey.py <out>\Single.res
  BuildingBlocks_Straight_Mesh/ [--disasm <xenos_disasm.exe> --out <dir>]`.
  The survey matches entry names by substring; pixel shader, vertex shader,
  and parameter-block numbers are indices into the database and are only
  stable for this `Single.res`.
- `bfbc2_static_scene_test.exe` with no arguments prints usage and exits 2;
  it needs the overlay path.
- Synthetic input supports buttons, triggers, and (since the latest
  session) sticks. Script a viewpoint with `-StickScript`; see the latest
  session for syntax and calibration.

### SDK patch workflow

The SDK working tree under `third_party/rexglue-sdk` has all patches applied
(`git status` shows `m`); that is expected. Do not reset it. To change the
observer patch, which is last in the sequence:

1. Build a temporary index from `HEAD` and apply every earlier patch with
   `git apply --cached --ignore-space-change`, in the initializer's order.
2. Edit the working SDK files.
3. Regenerate the patch with `GIT_INDEX_FILE=<temp> git diff -- <files>`.
4. Verify by applying the full sequence to a fresh temporary index: only the
   `thirdparty/imgui` and `thirdparty/sdl3` gitlinks may differ. Then run
   `git apply --check -R` on the working tree.

The observer patch touches `command_processor.h/.cpp`,
`native_guest_renderer.h/.cpp`, `native_rhi.h`, and `xboxkrnl_video.cpp`.
The SDK's `counter_` is not a swap ordinal: it advanced by 3 per frame.

### Next steps (in order)

1. **Get a guest view of the BuildingBlocks to verify the decode.** Ask
   the user to run a survey session (part 3) to the SP_04 walls (or any
   spot where they can see them) and press F8; then compare the
   `guest` and `native` screenshots and use the constant dump. SP_04
   is the best candidate (see part 2). Without the user: hold the right trigger to fire
   during the helicopter ride so the gunner survives (`SyntheticInputStep`
   has `right_trigger`; add `rt=` to the stick script), capture after the
   helicopter turns toward -z (about skip +94 s) and after it lands on the
   rooftop, when the player is on foot near the walls. Otherwise, in SP_02:
   (a) ask the user for the mission-2 route
   and follow it with `-StickScript` (the squad moves about 50 units per
   minute; the route may lead past the walls), steering with the
   `[Coverage] eye=` log; (b) pick other decoded subsets that are visible
   from the start pocket; or (c) wait for the game to advance (it may
   unlock the path after the squad moves). Then take a guest-only image
   (`Start-GameplayTest.ps1 -Level SP_02` with the same stick script and no
   native mode) and a native-only image (`-Mode static
   -AllowSubstituteMaterials`) of the same view. Check stone course
   orientation, snow placement, and the Stones `1 - tex1` inversion.
   Compare hue and texture placement, not brightness (the guest multiplies
   by lighting and `colorScale`).
2. **Decide the scaling approach** (see "Open decision" above). Then decode
   the remaining opening-view blockers: razor-wire base (361/1558), Boulder
   (30/740, which also needs the `SP02_CliffFace_01_C` texture format), the
   sandbags (347, 1192, 1264, 1597), and recheck
   `BuildingBlocks_Main_SnowStones` (63/751). Use the research tools first.
   With hand-decoding, each family needs: its hashes in
   `FindLayeredPixelShaderModel`, its slots in
   `StaticMaterialModelSamplesSlot`, a model id and formula in
   `kStaticMeshShader`, and possibly a vertex-layout check in
   `ResolveLayeredModel`. Only after every main-pass prop is decoded can a
   strict SP_02 frame be native.
3. **Visible pixel alignment.** Placement and camera are proven; vertex
   decoding and visibility are not. Either compare native vertex positions
   with guest vertex data, or give the native frame emulated depth so
   occluded placements disappear. Both need vertex-fetch or depth access
   from an SDK observer change. Vertex-data hashing would also close the
   shared-signature gaps in the coverage policy.
4. **Observed level identity.** Inferred identity works for SP_02. A real
   check needs an SDK file-open observer, or a hook on Frostbite level
   load, recording the last `levels/*/level-00.fbrb` opened.
5. Then options 6-7: Frostbite hooks and SPIR-V/Vulkan. Measure the hashing
   cost in a release build. Debug runs advance exactly 300 command frames
   per 20 seconds with and without the oracle, which looks like a cap.

### Session gotchas

- Bash heredocs passed to Python mangled backslash escapes and PowerShell
  backticks, and long heredocs with apostrophes are rejected. Write scripts
  to the scratchpad as files instead.
- Source files are CRLF in the working tree and LF in the repository
  (autocrlf). Preserve the existing line endings when rewriting files.
  Python's `write_text` on Windows writes CRLF; use `read_bytes` and
  `write_bytes`. `sed -i` in Git Bash silently rewrote a CRLF file as LF.
- Analyzing a vertex shader from the database with the SDK asserts on its
  zero vfetch strides and opens a blocking assert dialog. Use
  `xenos_disasm <file> vertex`, which patches placeholder strides.
- Literal float registers in these pixel shaders end at `c251`: 16 literal
  floats are `c248-c251`.
- A test that runs a deliberately failing decode empties the decoded mesh;
  index `subsets[0]` only after a successful decode, or the debug STL aborts
  with exit code 3 and no message (seen in `bfbc2_mesh_data_test`).
- A build after touching headers can rebuild the whole SDK (about 240 steps,
  several minutes); run it in the background.

## Current verified state

- `Default.xex` loads `Game.xex` directly with `--skip_splash=true`.
- `--auto_start_campaign=true` schedules BFBC2's stock single-player startup
  routine (`0x82DCBA60`) on the guest main thread.
- Campaign startup reaches Frostbite `ServerLoad` and `ClientLoad` workers.
- The original weather null-pointer failure is fixed by reconstructing the
  level package as a common base plus the SP_01 delta.
- The runtime package cache mounts three SP_01 composites and reports:
  - 330 manifest sources.
  - 234 aliases.
  - 3 selected-level overlays.
  - 96 physical sources.
- The latest debug build succeeds after the package, target-closure, and
  dirty-disc diagnostic changes.
- No `bfbc2_recomp` process was left running when this handoff was written.

Rendered, controllable SP_01 gameplay has been confirmed by the user. No valid
60-second gameplay cadence measurement exists.

## Current targeted rendering investigation

- The user reports intermittent black viewport regions, a missing first-person
  weapon body, noisy XM8 collectible graphics, alpha/transparency defects, and
  poor image quality. Windowed SP_02 captures confirmed a noisy collectible
  with an intact weapon and, in a separate run, a correct collectible with a
  missing weapon. Some black captures retained the scope, HUD, and a narrow
  vertical strip of scenery. These symptoms and their possible relation to the
  prior AI bug remain unproven.
- The SDK's shared-memory validity refresh could retain or republish stale
  CPU-uploaded pages across cache clears and bitmap swaps. The fix copies the
  complete GPU-written validity bitmap and synchronizes validity paths using
  the global critical region. Refreshing now also notifies watches for
  discarded CPU-backed pages without discarding GPU-written pages. The
  optional `clear_memory_page_state` mode is false by default; these defects
  have not been tied to the popup.
- A physical cache watch could be requested before a guest alias was committed
  or writable; writes after the alias was allocated then escaped invalidation.
  A regression reproduced this before the fix. The SDK now retains pending
  watches and rearms them on allocation, recommit, or writable protection.
  Allocation alone preserves GPU-written data, including adjacent pages.
  Allocation, protection, release, and decommit updates hold the global lock
  across watch and page-table transitions. A failed host page-protection
  change terminates with a fatal error instead of leaving a writable page
  falsely marked as watched.
- Delayed `fast` resolve readback could use a previous mapped slot without
  checking that its GPU submission had completed. The policy now waits for
  the current slot when a previous one is unavailable, undersized, unmapped,
  or pending; `some` can skip rather than read a pending previous slot.
  In-flight buffers are not evicted. Vulkan invalidation failures are checked,
  and D3D12 queue-fence signaling uses the correct HRESULT semantics.
- Both backends cached vertex-buffer residency using unchanged fetch address
  and size, missing subsequent CPU writes. Per-draw requests now go through
  shared-memory validity checks even when the fetch constants are unchanged.
- Two texture-cache races were independently reproduced before fixing them.
  A CPU invalidation after shared-memory upload but before watch registration
  could leave a stale texture indefinitely. A separate invalidation between
  preparation and commit could cause an unloaded base or mip component to be
  marked up to date. Batched and standalone loads now register their watches
  before requesting a shared-memory snapshot, mark only prepared components
  current, and restore outdated state after a failure. A further regression
  showed that failures could otherwise leave a binding in sync until the next
  frame; they now also schedule a retry on the next draw. The focused
  regression covers both directions, multiple textures, batch fallback, and
  retry after upload or backend failures.
- `bfbc2_shared_memory_test`, `bfbc2_texture_invalidation_test`,
  `bfbc2_readback_policy_test`, `bfbc2_d3d12_fence_test`, and
  `PhysicalMemoryWatch.Tests.ps1` exercise these changes. Alias tests cover
  fixed, range, and automatic allocations; reserve, recommit, read-only and
  write-combined transitions; 4 KiB, 64 KiB, and 16 MiB guest pages;
  GPU-written neighbors; and heap scribbling. The Windows Pester test
  deliberately triggers a fatal protection error in a child process. The
  WARP fence test uses a real blocked queue and validates all 256 readback
  bytes; it tests shared helpers rather than the complete command processor.
  The other tests use controlled memory or policy test doubles. These are not
  end-to-end rendering tests.
- With the earlier locking-based texture-watch implementation, windowed D3D12
  [run-20261101-171654-c9e4f9d3.log](./out/runs/run-20261101-171654-c9e4f9d3.log)
  reached the auto-skipped SP_02 opening and reproduced the noisy popup while
  the weapon and scenery were visible. The same run showed squad movement.
  The launcher returned 0, but the log reported a `BaseHeap::Release` error
  during shutdown; this is not evidence of a clean shutdown.
- With the subsequent early-watch implementation, untraced
  [run-20261101-172908-6e5a81e1.log](./out/runs/run-20261101-172908-6e5a81e1.log)
  reached the auto-skipped opening and showed squad movement. The XM8 popup
  was intact while the player's weapon body was missing; the scope remained
  visible. The launcher returned 0, but stderr reported that the window-close
  watchdog terminated the process after a shutdown timeout, and the log
  recorded an indirect-ringbuffer failure.
- Before the texture fixes, separate single `fast`, `full`, and untiled D3D12
  runs showed a missing weapon. Other runs showed either the black viewport or
  a noisy popup. These intermittent observations cannot attribute the defects
  to a setting. Coarse 600-swap cadence logs around 67 ms include loading or
  intro activity and are not the required 60 seconds of active gameplay.
- `-GpuBackend` and `-ReadbackResolve` select comparison policies;
  `-DisableTiledSharedMemory` and `-UseFuzzyAlphaEpsilon` require explicit
  D3D12. Fuzzy alpha changes only alpha-test comparisons. The opt-in
  `-TraceGpuFrameAfterIntroSeconds` captures one game-derived local GPU frame
  after a confirmed SP_02 skip. Trace initialization snapshots and invalidates
  shared-memory pages and can perturb timing or rendering: one pre-fix run
  showed a black viewport just before capture and a normal image afterward,
  but the captured frame cannot be correlated precisely with those samples.
  In that trace, a 512x128 tiled DXT5 texture used by a draw with a full-window
  scissor was decoded locally from the trace's 64 KiB memory read and matched
  the XM8 collectible image. This identifies a candidate, not the source
  contents in a corrupted run. A separate fuzzy-alpha run timed out before
  reaching the opening, so no visual comparison was obtained.
  PIX event export and debug replay require Windows Developer Mode, which was
  not enabled.
- In untraced
  [run-20261101-173618-5911bdaa.log](./out/runs/run-20261101-173618-5911bdaa.log),
  one-second samples of the candidate XM8 source became known-good while the
  popup continued to show noise. A simple composited comparison correlated the
  screenshot with earlier noisy bytes at `0.6317`, versus `0.0456` for the
  good image. Samples were not atomic, and this does not identify which
  invalidation was missed.
- In the instrumented
  [run-20261101-174323-b49b8f69.log](./out/runs/run-20261101-174323-b49b8f69.log),
  the source became good before texture creation and upload; the popup was
  correct, but the viewport was largely black and the weapon body was missing.
  This run did not capture the missed invalidation from the noisy run.
- A non-traced `-RefreshSharedMemoryEachFrame` comparison showed a correct
  popup, visible weapon, and no black viewport in sampled frames. A subsequent
  default-mode control showed a correct popup and scenery but a missing weapon
  body. These are single observations of intermittent behavior; refresh is
  opt-in and not an established fix.
- After the physical-alias changes, untraced default-mode
  [run-20261101-180918-868e5e38.log](./out/runs/run-20261101-180918-868e5e38.log)
  and
  [run-20261101-181449-41e7f6fc.log](./out/runs/run-20261101-181449-41e7f6fc.log)
  confirmed the opening skips and showed an intact popup, visible weapon, and
  no black viewport in the sampled frames. Both closes required the watchdog
  and logged indirect-ringbuffer failures. These two opening runs neither
  prove a visual fix nor connect the alias defect to the XM8 corruption.
- The reproducible SDK patch is
  [rexglue-graphics-memory-and-readback.patch](./patches/rexglue-graphics-memory-and-readback.patch).
  An independently reconstructed isolated index verifies that it and the
  subsequent texture-override patch apply after the existing patches through
  the scalar patch and together match all 22 affected working SDK files. The
  graphics patch alone no longer reverse-checks against the working SDK after
  the texture patch modifies overlapping files. Full-initializer blockers
  described below remain; do not reset the dirty SDK to bypass them.
  The original `game/XenonGameSettings.cfg` hash remained
  `59195AD4AFADC26354391148FF5DF3ADF9E409AF45E319AB06E2419B22397701`.

## Latest mission-2 test and investigation status

- `scripts/Start-GameplayTest.ps1 -Level SP_02` starts a responsive native
  window and mounts an isolated copy of `game/XenonGameSettings.cfg`. It
  preserves all unrelated user settings and does not turn off later movies or
  cutscenes.
- The game uses Xbox Back/View, not Menu/Start, to skip the `CS_11` opening.
  A Back-only control test transitioned the scene, and four subsequent
  windowed runs confirmed the one-shot automatic skip without manual input,
  including a run with `--no-mnk_mode`.
  The input is limited to user 0, guarded by the recognized active scene,
  cancelled on a skip or timeout, and cannot clear another owner's sequence.
- `-KeepIntro` preserves the opening; `-TraceIntro` enables input and cutscene
  diagnostics. Only SP_02 is verified: SP_01 and other levels warn and retain
  their intros. With `-DisableMnkMode`, manual gameplay input requires a
  connected controller.
- The original settings file's SHA-256 remained
  `59195AD4AFADC26354391148FF5DF3ADF9E409AF45E319AB06E2419B22397701`.
  The SDK owned-input changes are reproduced by
  `patches/rexglue-owned-synthetic-input.patch`.
- **Before the scalar fix**, the friendly squad stalled after the automatic
  skip. In
  `out/runs/run-20261101-123619-1b2fbbb2.log`, all three members entered
  formation and each active navigation request changed its failure byte
  `+81` from 0 to 1 in `0x832324A8`. The filtered steering query at
  `0x8343F868` returned 0 for each member; its status object had byte `+953`
  equal to 0 and the controller configuration gate was 1. The query calls
  `0x8345D2B0` and a status fallback. Further `--no-mnk_mode` runs reproduced
  the steering result and plan failures for all three members.
- A filtered trace in `out/runs/run-20261101-125555-32f67c82.log` reached the
  navigation search at `0x83219E38`: it returned 1 for each squad member while
  leaving both point indices at `0xFFFFFFFF`. Twenty recorded searches covered
  all three members and reached the graph-query path; the shared volume array
  contained six entries, five marked active. Status tracing showed solver
  stage `4 -> 5` and reason `0 -> 1`. These
  observations do not establish whether an active volume contains either
  point or why resolution fails. No AI movement or navigation state is forced.
- Follow-up traces (`out/runs/run-20261101-132957-e7b4f931.log` and the four runs
  before it; all reproduce the same result) narrow the failure considerably:
  - The "unset index" result is not the point-not-located exit of `0x83219E38`.
    `0x832158E0` (point accepted by the volume lookup) returned 1 for both
    points, `0x8342E1E8` returned a polygon for each point, and
    `0x8342D200` confirmed containment. The six "volumes" are 100x100 nav tiles
    (words 6-9 are minX, maxX, minZ, maxZ; entry 5 is an empty sentinel); the
    squad's positions are inside tile 0 with matching Y ranges.
  - `0x83219E38` tail-calls `0x8342C380`. When `*source_index == -1` it calls
    `0x83422360`; if that returns 0 it still returns 1 with the index unset,
    which is the observed result.
  - `0x83422360` calls `0x834222E0` -> `0x83421A70` to find graph points in a
    box of half-size R around the position, where R is the maximum of
    `*(node+20)+56` over the actor's node list (`actor+64` links). The search
    state object (arg `r7`) ends with `+12 = 0` (no points) and `+20 = 4`
    (the global reason word at `0x83CD9344`, bit 4 = no candidates), and
    the source index is set to -1.
  - **Measured R is 0 for every node**, so the search box is degenerate (a
    single point) and cannot contain any graph point. The five graph objects
    (vtable `0x82ABB91C`, 60-byte elements built by `0x83429258`) have
    plausible data: counts 613/240/215/92/118, bounds that enclose the squad
    positions, `+56 = 0.0`. `0x83429258` initialises `+56` from the float at
    `0x82A00D50`, so a later writer must set the real radius.
  - At that point the intended radius and writer were unproven. Subsequent
    tracing identified the writer and nonzero input as described below.
  - The trace additions live in `TraceNavigationSearch` in
    `src/bfbc2_gameplay_test.cpp` (geometry, tile/cell/polygon replica,
    guest-function probes of `0x832158E0`/`0x8342E1E8`/`0x8342D200`, search
    state before/after, node list). They are read-only except that the probes
    call guest functions on a copied context.
- In `out/runs/run-20261101-135635-77d5cc55.log`, the post-load writer
  `0x83428738` ran on all five graph objects later used by the squad. Each
  first record supplied `0x00007041`, which becomes the float `15.0` after
  the writer's byte swap; the writer instead stored a zero radius and cleared
  the input field. The intermediate bit pattern is a float32 subnormal.
  The SDK's scalar FPSCR mode enables denormals-are-zero and flush-to-zero,
  so the generated float32-to-float64-to-float32 load/store loses those bits
  before the byte swap. A focused regression test reproduced the loss.
- The SDK patch now preserves scalar subnormals by default while retaining
  VMX flushing. `--ppc_scalar_flush_denormals=true` restores the previous
  performance-oriented scalar mode; `-FlushScalarDenormals` selects it for a
  launcher test and warns about the known navigation corruption. Precise mode
  may incur an audio or CPU cost that has not been measured. The patch is
  reproduced by `patches/rexglue-precise-scalar-fpu.patch`.
- The friendly-order trace now includes a bounded, read-only cross-thread
  position sampler independent of route cloning. Individual samples can be
  torn; the existing copied-context guest probes can still write guest memory.
- In the corrected traced run `out/runs/run-20261101-140728-c2103c65.log`,
  all five original graphs and a sixth subsequently loaded graph received
  radius 15.0. All three squad members produced searches with valid source
  and destination indices; one initial search still returned failure before
  succeeding on retry. Their sampled net displacements were 52.37, 51.09,
  and 48.79 game units over 62, 60, and 60 seconds respectively. The user
  also observed the AI move. This confirms the mission-2 opening advances,
  not that every later mission sequence is correct.
- A second run (`out/runs/run-20261101-141022-6ca1d976.log`) used only
  `-TraceFriendlyPositions`: the single transform hook and periodic reads,
  without the navigation or copied-context guest probes. The three members'
  net displacements were 52.37, 50.91, and 48.62 units over 32, 30, and 30
  seconds respectively. The original settings hash was unchanged. This is
  lightly instrumented rather than a completely uninstrumented confirmation.
- A controlled comparison with `-FlushScalarDenormals`
  (`out/runs/run-20261101-141213-15323993.log`) loaded the same five initial
  graph radii as 0.0. None of the 20 recorded navigation searches resolved
  both indices. Over 42-44 sampled seconds, two members stayed in place and
  the third moved 4.33 units. This verifies that the legacy option reaches the
  runtime and reproduces the original mission-2 failure.
- The final rebuilt default-mode smoke test
  (`out/runs/run-20261101-141434-62a04398.log`) again loaded all five initial
  radii as 15.0, confirmed the automatic intro skip, resolved indices for
  all three members, and observed each move more than 20 units.
- The first corrected traced run
  (`out/runs/run-20261101-140551-ae5c8908.log`) exposed a diagnostic bug: the
  graph-radius trace treated the float bits as a guest address and crashed
  when the radius became nonzero. The trace now reads the graph field directly;
  the later run above passed that point. On normal close it reported an
  indirect-ringbuffer error and a shutdown-watchdog message despite exit code
  0; those pre-existing shutdown symptoms are separate from the movement
  evidence.
- A bounded GPU-write trace of the monitored formation data recorded no
  overlaps in approximately 363,000 notifications, with one skipped event and
  no whole-memory invalidations. This does not rule out overlaps elsewhere or
  another shared cause of the intermittent half-black screen, missing weapon,
  and AI failure.
- In the user-provided screenshot from an earlier `--no-mnk_mode` run
  (`out/runs/run-20261101-123849-5e96784e.log`), the first-person weapon body
  is missing while the hands and an apparently detached scope remain visible.
  The weapon image at the top belongs to the XM8 S collectible notification;
  it is not the first-person weapon model. Terrain, squad members, crosshair,
  minimap, and ammo HUD are visible, and the half-black-screen symptom is not
  present in this frame. This narrows the observed symptom but does not
  establish its cause or a connection to the AI failure.
- Some normal test-window closes have triggered D3D12 aborts or a shutdown
  watchdog. An earlier traced run exited with code 3 after its window-close
  request; the corrected runs also reported indirect-ringbuffer errors or a
  shutdown watchdog despite exit code 0. Preserve `bfbc2_abort_report.txt`
  and distinguish these shutdown issues from the rendering defects and the
  mission-2 navigation failure.

## Broader floating-point investigation

- The existing `bfbc2_ppc_fpscr_test` passes on the current Windows x86-64
  build. The precise-scalar change is a runtime policy for initialized guest
  threads, not a navigation-specific workaround.
- An isolated probe called two actual generated Game functions from the
  current DLL with synthetic guest memory and the subnormal bit pattern
  `0x00007041`. In precise mode, the getter `0x82B543E8` returned the original
  bits, and the copier `0x82FC1308` preserved them in both its integer and
  floating-point copies. With legacy flushing, the getter and the copier's
  float-converted field became zero while the integer copy still contained
  `0x00007041`. A normal `1.0` field remained intact in both modes. This proves
  the old defect can affect Game code beyond navigation, but the tested data
  were synthetic and the functions' higher-level roles and real inputs are
  not established.
- A static scan found 52,003 generated scalar float-load conversions in 93
  Game C++ files. This is a count of conversion sites, not a count of failures.
  A separate Splash routine, `0x82E3DA00`, also converts float bit patterns
  before a byte swap and is susceptible to the navigation-style loss when its
  input has the affected pattern. Its execution and inputs have not been
  observed. Mission-2 tests bypass Splash, so this finding does not explain
  those graphics symptoms.
- Before the thread-initialization port, a distinct SDK gap existed:
  `ThreadState` zeroed the guest context, `XHostThread::Execute` did not
  initialize its FPSCR, and `XThread::Execute` delivered startup APCs before
  initialization. An isolated pre-fix probe used a real `XHostThread` and
  synthetic callbacks through both the ordinary and interrupt dispatcher
  paths. With the runtime CVar either false or true, both paths started with
  `fpu_csr=0`, `vmx_csr=0`, and `scalar_flush_denormals=false`. A synthetic
  scalar or VMX mode switch loaded zero into x86 MXCSR, unmasking FP
  exceptions and leaving VMX flush bits unset. The probe restored the native
  host CSR immediately after each deliberate switch. This verified the gap,
  not that a real gameplay callback had performed such a switch.
- Prior mission-2 logs show the GPU VSync and audio host workers and a
  registered GPU interrupt callback. The VSync and audio implementations can
  dispatch guest callbacks through host-thread contexts; the examined logs do
  not establish which callbacks executed floating-point instructions. The
  registered GPU callback and the directly inspected vblank callees use
  integer operations, but can dispatch further indirect callbacks. The local
  audio worker already remasks host FP exceptions after callbacks. Neither the
  host-thread gap nor the old scalar defect is proven to cause the missing
  weapon or black viewport.
- The local scalar-FPU patch now ports the thread-start approach from
  [Skate SDK PR #26](https://github.com/mchughalex/rexglue-skate3/pull/26):
  `XThread::Create` initializes the FPSCR before `Execute`, including startup
  APCs and `XHostThread` guest contexts. The scalar option is captured once per
  process to honor its restart-only lifecycle; BFBC2 retains its precise
  default. For host threads, the native CSR is restored before the host
  function starts. This is not a general save/restore around every guest
  callback. The separate `XThread::Restore` path remains unimplemented and
  does not execute guest code.
- The runtime-linked `bfbc2_thread_fpscr_test` failed on the pre-fix startup
  APC in both scalar modes and passes after the port. It exercises a real
  guest thread, a queued startup APC, ordinary and interrupt callbacks on a
  real `XHostThread`, actual subnormal conversions, scalar and VMX control
  bits, exception masking, native host control-state preservation, and
  restart-only policy consistency. In isolated runtime DLLs, removing host
  CSR restoration and making the policy dynamic caused the corresponding
  regression checks to fail. The existing scalar/VMX, intro-skip, and
  synthetic-input tests also passed, as did all 11 launcher Pester tests.
- In an isolated Git index based on the pinned SDK revision, the initializer's
  patches apply in order through the updated scalar patch, and its resulting
  `xthread.cpp` and `context.h` match the working SDK. A full initializer
  sequence has pre-existing blockers: the final VFS full-path patch repeats
  changes from the preceding status-code and longest-link patches, so neither
  its forward nor reverse check succeeds after those patches. Separately, on
  the current dirty SDK the handle-table/I/O patch fails both forward and
  reverse checks. These unrelated patch-packaging issues were not changed; a
  clean complete SDK initialization or an initializer rerun can fail.
- Windowed SP_02 comparisons used the same precise-scalar settings, automatic
  intro skip, and position sampler. In the
  [pre-port run](./out/runs/run-20261101-160659-16016c8e.log), the three
  members advanced 48.80, 52.38, and 51.09 units over 62-64 sampled seconds;
  two captures showed the weapon and scenery. In the
  [post-port run](./out/runs/run-20261101-162121-6ba18ebc.log), they advanced
  48.79, 52.37, and 51.09 units over 50-52 sampled seconds. Two captures 35
  seconds apart showed most of the viewport black and the weapon body missing
  while the scope, HUD, and a narrow strip of scenery remained visible. Around
  the first black capture, samples spanning six seconds showed all three
  members moving 14-17 units. The graphics issue is intermittent, so these
  individual runs establish neither causation nor a graphics fix.
- The pre-port window close exited with code 3 and an indirect-ringbuffer
  graphics error. The post-port launcher returned exit code 0 but the log
  reported `BaseHeap::Release failed because address is not a region start`
  during shutdown; neither is evidence of a clean shutdown. The original game
  settings hash was unchanged.

The sections below retain earlier investigation records. Their descriptions of
the runner, worktree, blockers, and next steps reflect the time they were
written; use the latest status above for the current situation.

## Milestone (session 2): SP_01 reached, user-confirmed playable

After the handle fix, the thunk seeding and a second Game codegen, the debug
build boots straight into SP_01. The user confirmed they could move, look around
and attack at the mission start (they did not leave the starting area).
`present-cadence` in `out/runs/long1.log` shows about 33.4 ms average between
swaps (about 30 FPS) with periodic spikes up to 200 ms, in a **debug** build.

Not yet proven: guest-output frame counter vs D3D12 presents, a 60-second
active-gameplay average in `RelWithDebInfo`, automated control proof, and
stability beyond the starting area.

### Playtest feedback (user, same build)

The following observations describe the older test runner. The current runner
uses an isolated settings snapshot and does not disable movies or cutscenes.

1. **Minor graphical issues: white flashes.** No related warnings in
   `out/runs/long1.log` (only the long-standing `dvd-prb`, `Default.xexp`,
   `Game.xexp`, XexGetProcedureAddress ordinal 2 lines). Leads, in order:
   - Test runs use `--readback_resolve=fast` (and `--resolution_scale=1`). Retry
     with the default resolve mode and compare; white frames are a classic
     missing/incorrect EDRAM resolve or render-target clear.
   - Check the D3D12 backend for fallback/"unsupported" counters or shader
     translation failures at the flash timestamps; capture with RenderDoc/PIX
     (frame with a flash) and see which pass outputs white.
   - Debug build only? Re-check in `RelWithDebInfo`.
2. **Could not progress after the first combat encounters: the scripted
   vignette to climb the cliff never activated.** Strongest suspect is our own
   test config: `scripts/Start-GameplayTest.ps1` writes
   `game/XenonGameSettings.cfg` with `Server.DisableCutscenes true` and
   `Client.DisableMovies true`. A scripted climb may be a cutscene-class
   sequence that the server then skips and never completes, leaving the
   objective stuck. Next experiment: run with only `Client.LoadMenu false`
   (remove `Server.DisableCutscenes`), then separately test movies. The
   settings file currently on disk is the 3-line test override; the runner
   refuses to overwrite it, so edit/remove it deliberately.
   Other candidates if that is not it: a trigger/volume or script event that
   depends on a missing recompiled function (watch for `Missing function` /
   `Unresolved branch`; none logged in this session), or a timing-dependent
   game-state callback. Capture a log with `--log_level=debug` limited to
   `krnl`/`core` around the encounter if config is not the cause.
   Note: a bypass of the historical intro is still wanted for automated tests,
   so keep a separate "full-fidelity" run mode for progression testing.

### Graphics settings investigation (static, from the Game image strings)

**Mechanism.** BFBC2 is Frostbite 1.x. `game/XenonGameSettings.cfg` is read by the
game's settings system as lines of `Category.Property value` (we already use
`Client.LoadMenu false`). The category is the registered settings struct name
without the `Settings` suffix (literal strings `StaticCull.Enable`,
`StaticCull.MergePassCount`, `Render.EdgeModelLodScale` confirm it). The cfg
file is read at launch, so changes need a restart. Also a Lua hook exists
(`dice.SettingsManager:globalApplySettings`) and `resetSettings/saveSettings`.
Everything below is **unverified at runtime** (names taken from the struct
property string tables; categories are inferred). Test each by adding the line
to the cfg and checking for a visible change.

| Want | Candidate setting(s) | Notes |
|---|---|---|
| Shadow distance | `WorldRender.ShadowmapViewDistance` | main shadow range |
| Shadow quality | `WorldRender.ShadowmapWidth`, `ShadowmapHeight`, `ShadowmapSliceCount`, `ShadowmapSliceSchemeWeight`, `ShadowmapFirstSliceScale`, `ShadowViewportScale`, `ShadowmapMinScreenArea` | cascade resolution/count |
| Shadows on/off | `WorldRender.ShadowmapsEnable`, `Render.ShadowsEnable`, `Render.NiceShadowsEnable` | |
| Terrain shadow range | weather/level data `LowResShadowViewDistanceMultiplier`, `ExtendedTerrainShadowsEnable` | level data, not cfg |
| Overall view distance | `Render.ViewDistance`, `Render.ForceFov`; weather data `WorldViewDistance` | |
| Mesh LOD | `Render.EdgeModelLodScale`, `Render.EdgeModelForceLod`, `Render.EdgeModelScreenAreaScale`, `Render.EdgeModelUseMainLodEnable` | dynamic/edge models |
| Terrain LOD | `VisualTerrain.GeometryLodScale`, `VisualTerrain.ForceGeometryLodLevel`, `VisualTerrain.ZPassDistance`, `VisualTerrain.PatchLodTransitionsEnable` | category prefix unverified (`VisualTerrain` vs `Terrain`) |
| Vegetation LOD | `Overgrowth.GlobalLodScale`, `UseMaxShadowLOD`, `HiLodEnable`, `AdaptiveLod*`, `LodBlendEnable`; `VisualTerrain.UndergrowthDensityScale` | `OvergrowthSettings` struct |
| Per-asset LOD distances | `LodDistance0-4` / `LodScale` are **asset data** inside the level bundles, not cfg settings | would need patching the package or hooking |
| Texture filtering | `ShaderSystem.MaxAnisotropy`, `MipmapBias`, `ForcePointFiltering`, `SimpleTexturesEnable`, `XenonTrilinearThreshold` | struct inferred from neighbouring strings |
| Texture size/quality | no obvious cfg setting; textures are streamed per-asset (mesh streaming: `MeshStreaming.PoolSize`, `MaxPendingLoadCount`) | host-side below |

**Host-side knobs (ReXGlue SDK cvars, command line):** `--resolution_scale`
(draw resolution scale), `--anisotropic_override`, `--draw_resolution_scale_x/y`,
`--native_2x_msaa`, `--texture_cache_memory_limit_soft/hard`,
`--present_fsr_*`. These apply to any game with no guest changes and are the
most reliable route for texture filtering/resolution.

**Not possible from the cfg:** Xbox 360 texture resolution baked into assets.
Raising it requires higher-res source data that does not exist on the disc.

**Experiment plan (needs a restart each):**
1. Baseline run, then add one candidate per run, e.g.
   `WorldRender.ShadowmapViewDistance 400`, and compare screenshots.
2. If a name is wrong the loader may log or silently ignore it. Check
   `out/runs/*.log` at debug level for settings messages; if nothing, use the
   Lua `dice.SettingsManager` path or hook `loadSettings` to dump the registered
   property table (this would give the authoritative list).
3. Prefer `--anisotropic_override=16` and `--resolution_scale=2` as safe first
   tests of the host-side route.

### Experiment results (cutscenes enabled, user playtest)

- Earlier playtests appeared darker with the default resolve-readback mode and
  better lit with `--readback_resolve=fast`; the launcher uses `fast`. These
  observations do not establish the underlying cause or prove that either
  policy fixes the later intermittent viewport and popup defects.
- **Enabling cutscenes/movies (config reduced to `Client.LoadMenu false`) did
  not fix the cliff vignette**, and the user reports no NPC appears on top of the
  cliff. So `Server.DisableCutscenes` is not the cause. The "more broken" look
  is probably the game now playing (or trying to play) its cutscene path.
- Log evidence (`out/runs/cutscenes-on-fast.log`): no failed opens, no short
  reads, no `Missing function`/`Unresolved branch`, no abort. Only 5 of the 17
  `dist/xenon/async/levels/sp_01/cutscene/c_*.fbrb` bundles were opened, plus
  `Output/Xenon/AI/Levels/SP_01/{Infantry,Vehicle}/PathData.hpd`. The game never
  *requested* the vignette's data, so the trigger is not firing rather than
  failing to load.
- Leading hypotheses (untested):
  1. Mission logic is waiting on an event we never deliver, most likely audio:
     BFBC2 SP progression is tied to dialogue/VO completion
     (`streaming_vo_en-00.fbrb` opened 16 times). Check that sound-finished
     notifications/XMA stream-complete callbacks reach the game.
  2. Kill/objective counting after the first encounter (AI death events).
  3. A host-timing dependency (timers, `KeWaitForSingleObjectEx` timeouts,
     vblank pacing) that stalls a server job.
  4. AI/pathfinding for the climbing NPC (PathData.hpd was loaded; navmesh use
     could still fail).
- Next diagnostics: run with `--log_level=debug` but filter out XMA noise; log
  `KeSetEvent`/notification traffic and `XamNotify` broadcasts around the
  encounter; attach LLDB when stuck and list the guest main/server thread stacks
  to see what they wait on; ask the user what happened right before (all enemies
  dead? any VO line or objective text?).

**Root cause of the blocked mission (user finding): the squad member stops
moving halfway through the mission.** If the player manually pushes them to the
vignette point the vignette plays and the mission continues. So the trigger,
script and cutscene data all work; the **squad AI movement/follow** stalls.
This supersedes hypotheses 1-3 above (audio/timing/kill counts); hypothesis 4
(AI pathfinding) is now the lead. Notes:
- `PathfindingSettings` exposes `SubgraphsToLoad`, `PathdataSectorOffsets`,
  `UseLocalPathfinding`, `AccidentDetection`: path data is loaded in sectors
  around the player from `GAME:\Output\Xenon\AI\Levels\SP_01\Infantry\PathData.hpd`
  (opened once per run). A stall could be a sector/subgraph not (re)loading,
  a failed async request, or a read that returns data the game rejects.
- Added an INFO trace `[PathData] read offset= len= got= status= path=` for
  every NtReadFile on `.hpd` files (`xboxkrnl_io.cpp`). Compare the read
  pattern when the squad moves vs. when it stalls (do reads stop? is the
  last offset the end of a sector?). `[HandleTrace]` logging was removed.
- Other suspects: Havok jobs (`Server.JobEnable`, SPU-style job emulation),
  fixed-timestep/frame pacing in the server AI update (the 30 FPS limiter),
  Havok raycast/collision differences blocking the squad member, animation
  or locomotion states not advancing.
- Cheap experiments: `Server.JobEnable false` in the cfg; run without
  `--d3d12_present_frame_limiter` to see if the AI is time-dependent; compare
  against holding the player still vs. moving fast (does the squad follow only
  while the player is within a range?).

**Squad-stall evidence (run `out/runs/squad-stall.log`, ~23:47-23:54):**
- 17 `[PathData]` reads in total, all `status=0 got==len`, sequential stream
  reads (offset -1). Infantry file is 10,473,228 bytes; only ~876 KB had been
  read when the squad stopped following (bursts at 23:47:17 start, 23:50:45
  big sector load of ~560 KB, then 23:52:07/30/32). No failed or short read, so
  path-data I/O is not the failure. The last read was ~2 minutes before the
  stall report, so the AI had stopped requesting new sectors, or never needed
  them.
- LLDB snapshot while stalled (`lldb --batch ... thread backtrace all`, 58
  threads, ~20 s, game survived): **no deadlock.** Guest main thread running
  (`sub_832DCB90` ... `sub_82010158`), job workers idle in the normal wait
  `sub_82FA4738`, others running `sub_831E0D48`, `sub_833FD0D8` (SIMD math,
  likely animation/physics) and `sub_830F2328`. The AI is alive but not
  advancing. Next: map those guest functions, then take 2-3 snapshots a few
  seconds apart to see whether the same functions repeat (a spin) or vary.
- Open question: does the NPC stop at the same place every run? If yes, it is
  deterministic (nav data / collision / trigger at that spot); if not, timing.

**Squad stall is deterministic** (user: stops at the same place every run, as
soon as he has no pre-scripted location to move to next). So scripted
`MoveTo` orders work, the free "follow the player" behaviour does not.
- Resource check: the reconstructed `levels/sp_01/level-00.fbrb` composite
  (`out/game-composite-concat-test`, 3 gzip members, 434 MB decompressed) contains
  `AI/Squads.dbx`, `AI/Formations.dbx`, `SquadBehaviours`, `FollowPlayerOrder`,
  `FollowPlayer` (OrderSettings) and `FollowLeaderIntoVehicle`. Names are in the
  bundle; **data bodies were not verified**. A missing-resource cause is less
  likely but not eliminated. (FbRB layout: `FbRB` + 4-byte size, then 3 gzip
  members; scan with `zlib.decompressobj(31)` in a loop.)
- So the failing part is probably code behaviour, not data. Hypotheses:
  1. Follow logic issues a *dynamic* path query to the player's position (scripted
     moves use pre-set nodes). A pathfinding query/A* step returns failure, e.g. a
     float/vector instruction mismatch in recompiled code (`vrsqrtefp`,
     `vrefp`, `fsel`, `fcfid`, compare/NaN handling) or Havok ray/collision
     query returning no hit.
  2. The follow order needs the player's velocity/position history, which depends
     on a timing source (`KeQueryPerformanceFrequency`, `KeQuerySystemTime`,
     tick/time-base) that is wrong or coarse.
  3. The order system waits on a notification/event that never fires.
- Next steps: (a) relaunch, wait at the stall, and take 3 LLDB snapshots 5 s apart
  (the game was closed before this could be done); identify guest functions that
  recur, then read their generated code for vector/float ops; (b) log
  `KeQueryPerformanceCounter`/time calls near the AI thread; (c) compare
  behaviour with `--d3d12_present_frame_limiter=false`; (d) try the cfg order
  settings (`Order.*` from `OrderSettings`) and `Server.JobEnable false`.

### Guest sampler (`--guest_sampler=true`, `--guest_sampler_window_seconds=10`)

Built in `src/bfbc2_gameplay_test.cpp`: a host thread samples every guest
thread's PPC stack (`ctx.lr` + 6 saved return addresses via the r1 back-chain) every
50 ms and logs, per window, `[Sampler] top n= thread= lr= c0= c1=` (top 30) and an
`[Sampler] inclusive addr:count ...` line (top 40). All guest reads go through
`ReadProcessMemory` because the first version crashed (access violation) reading
not-yet-committed stack pages. LLDB attach is no longer needed (it killed the game once on detach).
Report script (not committed): maps addresses to the nearest registered
`sub_xxxxxxxx` using `generated/game/bfbc2_recomp_init.cpp`.

**Result, run `out/runs/sampler2.log`** (follow vs stall, repeated with the player
moving in both states so player movement is not the difference):
- Present only when stalled: `sub_83401E88` (called from `sub_833F9BD8`),
  ~100-117 samples per 10 s window, continuous. While following it is absent or sporadic.
- Collapses when stalled: `sub_833E1BF8` (called from `sub_833E26E0` <-
  `sub_833E2AB8`), running on worker threads 6/8/9/10/11 at ~80 samples per window
  while following, ~8 or 0 when stalled. `sub_832A4F58` (<- `sub_832AC008`) and
  `sub_833FD0D8` show the same drop.
- Generated code: all of these are vector/float heavy (VMX `lvx128`/`stvx128`,
  `dcbt` prefetch, `fcfid`/`fdivs`, halfword grids), i.e. terrain/heightmap or
  mask/resample work, **not obviously AI**. `sub_83401E88` is a ~1000-line function
  that looks like a terrain-grid resample/bilinear step; `PathfindingSettings` has
  `PathfindingTerrainData`, so nav may depend on terrain data that fails to finish.
- Interpretation (unproven): when the squad member stops, something that normally
  completes (terrain/mask generation) is retried continuously, and the worker job
  `sub_833E1BF8` stops being scheduled. Could be the cause or a symptom.
- Next: log full 7-frame stacks for the top samples (find the thread entry and
  name thread 19); read `sub_833F9BD8`/`sub_83401E88` for loop conditions and
  inputs; try `VisualTerrain.*`/Undergrowth settings in the cfg to see whether the
  stall changes; compare vector-instruction semantics used in `sub_83401E88`
  (e.g. `vrefp`, `vctsxs`, `vpkd3d`, `vmaddfp`, rounding/NaN) with the SDK's
  `simde` implementations.

**Vector/atomic instruction audit (result: no bug found).** Instruction mix of the
stall-signature functions (`sub_83401E88`, `sub_833F9BD8`, `sub_833E1BF8`,
`sub_833E26E0`, `sub_832A4F58`) was reviewed against the SDK builders
(`third_party/rexglue-sdk/src/codegen/builders/{vector,memory}.cpp`):
- `generated/game` contains **zero** `REX_UNIMPLEMENTED` stubs.
- `vrefp` (exact divide, as Xenia), `vcfsx`/`vctsxs`/`vcsxwfp128`, `vminfp`,
  `vcmpgefp*`, `vupk{h,l}s{b,h}` (including the intentional `0x60` operand
  misidentification fixup), `lvlx/lvrx/stvlx/stvrx` (byte reversal handled
  correctly) and `vupkd3d128 ...,4` (NORMSHORT2, used to build a splat-of-1.0
  constant; checked lane by lane) all match the PowerPC/Xenia semantics.
- `mtmsrd`/`mfmsr` + `lwarx`/`stwcx.` in `sub_833E1BF8`/`sub_833E26E0` follow the
  Xenia convention (`mtmsrd r13` = enter the SDK global lock, other register =
  leave) with the `stwcx.` retried under that lock; not obviously wrong.
- Not yet reviewed: `vmsum4fp128` helper, `vrlimi128`, `vperm128/vpermwi128`,
  `vmaddcfp128`, `vcmpequw128.`, NaN/denormal flush behaviour (`enableFlushMode`).
So the recompiler is probably not the cause; the stall may be game-level state
(e.g. an order or navigation request that never completes) and the sampler
signature may be a symptom. Next: extend the sampler to log full 7-frame stacks
and thread names for the top entries, replay to the stall, and read the
parents of `sub_833F9BD8` to see which subsystem runs it.

### AI path data is Kynapse (Kynogon HPD); sector-load mapping

`game/Output/Xenon/AI/Levels/SP_01/Infantry/PathData.hpd` (10,473,228 bytes) starts
with the magic `Kynogon HPD` (Kynapse AI middleware, little-endian fields, 126
sectors). Layout (verified: `base + last.offset + last.size == file size`):
- Sector table at `0x9C`, stride `0x30`: `id` (0x101..0xD0B), 6 floats bounding box,
  `size`, `offset` (u32 LE, offset relative to a data blob), then two constants.
- Data blob base = `file_size - sum(sizes)` = 6204.
- `[PathData] read pos=` (added to `xboxkrnl_io.cpp`) logs the real file position, so
  reads can be mapped to sectors (reads are 512-byte aligned and cover 3-4 sectors).

Run `out/runs/hpd1.log` (stalled ~00:53:30): only **20 of 126 sectors** had been read
(indices 18-21, 25-29, 35-37, 45-48, 56-59), all reads `status=0`, and the last read
was 00:52:13, i.e. no new sector request around the stall. So sector streaming works
mechanically; whether the NPC's current position needs an unloaded sector is
unknown because player/NPC world coordinates are not available. The same read
sequence repeats across runs (deterministic).
- User finding: after the scripted climb and cutscene the squad still does **not**
  follow or move on their own; they only execute scripted movement.
- Cheap cfg experiments to try next (each needs a restart and ~6 min to reach the
  stall): `Pathfinding.UseLocalPathfinding` (try both true and false),
  `Pathfinding.SubgraphsToLoad` (raise it), `Server.JobEnable false`.
- Better data: log guest memory for the player/NPC positions, or find the Kynapse
  "query path" entry points and trace their return codes.

### cfg experiments (user-verified)

- **Mechanism confirmed:** `Render.ShadowsEnable false` in `game/XenonGameSettings.cfg`
  visibly turned shadows off. So `Category.Property value` lines work with the
  category = settings struct name minus `Settings`, and the graphics-settings
  table above is usable (names still individually unverified).
- `Pathfinding.UseLocalPathfinding true` and `false`: squad still stops at the same
  place both times (setting read but irrelevant to this stall).
- Next: `Server.JobEnable false`, then `Pathfinding.SubgraphsToLoad`.

### Clarified model of the stall (user, 01:26)

The squad member does **not** follow the player at any point: he walks a
pre-scripted path of checkpoint locations, and he stops when the scripted sequence
stops advancing (no next scripted destination), not because free-follow AI fails.
This supersedes the "follow behaviour is broken" framing. Consequences:
- Pathfinding/AI-planner experiments are unlikely to help. Negative results so far:
  `Pathfinding.UseLocalPathfinding` true/false and `Server.JobEnable false` (squad
  stopped at the same place each time).
- The thing to find is **what fires the next scripted order**: a level-logic
  event/trigger volume (player or NPC entering an area), a timer, a Lua/logic-graph
  node, or a dialogue/VO completion. Pushing him into the vignette area makes the
  vignette play, so entity-in-area detection works for the NPC; check the
  **player**-based triggers, timers and the event that should send him to the next
  checkpoint.
- Sampler stall signature decoded with full stacks (`out/runs/sampler3.log`):
  `sub_83401E88 < 833F9BD8 < 833F6BB0 < 833EC378 < 833EC4D0 < 833EC7B8 < 82BDB858`
  on thread 19 (~115 samples/10 s), i.e. a normal **job-queue task** (same entry
  `82BDB858` as other worker jobs), terrain/vector heavy, not AI. Likely a side
  effect of the game state after the sequence stalls, or an unrelated render/
  terrain job. Thread 10 runs `82B5E588 < 82B5A1D8 < 82B59488 < ... < 82B68AD0`.
- Questions for the user to check at the stall: Is there an objective marker or
  text? Does radio/VO dialogue stop playing at the stall? Does entering any area
  produce chatter? Does the original game make the squad wait for the player to
  reach a spot, or for dialogue to finish?

**Playtest detail (user, 01:30):** objective marker is present and audio/VO plays
fine. At the cliff the squad waits at the bottom until the **NPC** reaches a trigger
volume, then they drop a ladder to climb. From that segment on "all AI is broken":
they neither follow nor move on their own. The player **cannot** trigger the
vignette; the AI has to be pushed into the trigger volume. So the scripted order
"move to the trigger volume" is never carried out (or its completion is not
reported); VO/objectives still work. Not yet known whether enemy AI also stops moving
or fighting after this point, or whether a checkpoint/autosave occurs right before it.
Info-level log shows no storage/content/save calls and no failed imports around it.
Ideas to test, in order of cost:
1. Observe enemy AI after the first encounter (do they move/shoot?). If enemies
   also freeze, the whole AI update stopped (a stuck Kynapse/AI manager update, a
   lost job wake-up, or an event never signalled). If only the squad is affected,
   the scripted order is not being issued/accepted.
2. Check for a checkpoint/autosave before the stall (HUD icon). If present,
   trace `XamContent*`/`XamUser*` and `XamShowMessageBox` at debug level.
3. Debug-level kernel trace of event/semaphore signalling on the AI thread, to
   catch a lost wake-up (`KeSetEvent`, `NtReleaseSemaphore`, `KeWaitFor*` with
   timeouts) after the first encounter.
4. RelWithDebInfo build: a faster build will show whether the game logic is
   running behind real time (AI time-slicing) when the stall begins.

### Mission 2 start (fast repro) and the friendly-AI problem is general

- **Start another level:** `scripts/Start-GameplayTest.ps1 -Level SP_02`
  (or manually: cfg `Server.Level Levels/SP_02` +
  `Client.Level Levels/SP_02`, and `--campaign_level=SP_02`). The cfg lines are what
  select the level (verified: only `sp_02` paths are requested). `--campaign_level`
  selects the matching package overlay (`package_overlay_level`) and rewrites the
  `Levels/SP_01` literal at `0x82A1D66C`, but that literal is only a UI/flash name
  table entry, **not** the load selector (harmless, can be removed). The first
  attempt that only patched the literal loaded SP_01 files against the SP_02 overlay
  and the game exited silently. SP_02 loads in about 30 s and has its own
  `Output/Xenon/AI/Levels/sp_02/Infantry/PathData.hpd`.
- **Result:** in mission 2 the friendly AI also never moves or follows. So the bug is
  a general runtime issue (not mission-1 scripting, not the cliff). Enemies move and
  shoot normally; friendly NPCs shoot but do not move except along scripted
  checkpoints.
- **Cfg experiments that did NOT change it** (all in mission 1 or 2):
  `Pathfinding.UseLocalPathfinding` true/false, `Server.JobEnable false`,
  `Order.RejectBadGoals false`, `Order.UseTraceLineFallback true`,
  `Order.FindNearestSearchRadius 200`, `Order.FindNearestDistMax 200`. The `Order.`
  category name is unverified (struct `OrderSettings`); only `Render.ShadowsEnable`
  has been confirmed to work.
- **Key discriminator:** enemy AI moves; friendly squad AI does not move except for
  scripted waypoint orders. Candidates: the friendly follow/formation order path
  (`AI/Orders`, `AI/Formations`, `FollowPlayerOrder`), the player-as-squad-leader
  link (team/squad entity creation for the local player), or something in the
  player-controllable entity the follow order reads (position/velocity/orientation).
- **Ideas for the next session:**
  1. Verify cfg category names by dumping the registered settings (hook the
     `SettingsManager` registration or call `dice.SettingsManager` from Lua).
  2. Trace which orders the friendly squad gets: log calls into the order
     executor/`FollowPlayerOrder` (find via the vtable that references the
     `FollowPlayerOrder` string) and their return values.
  3. Check how the player becomes squad leader (`ServerSquadEntity`,
     `ServerTeamEntity`, `onSquadLeaderPromoted`) and whether a profile/user API
     (XamUserGetXUID/gamertag/`XamUserGetSigninState`) returns stub values that skip
     squad creation in single player.
  4. `--mnk_mode=true` is on for all runs; try without it in case friendly follow
     reads gamepad-derived state.

### Friendly-order diagnostics added after the mission-2 result

- `scripts/Start-GameplayTest.ps1` now accepts `-DisableMnkMode`,
  `-TraceUserProfile`, and `-TraceFriendlyOrders`. The combined mission-2 run is:
  `scripts/Start-GameplayTest.ps1 -Level SP_02 -DisableMnkMode
  -TraceUserProfile -TraceFriendlyOrders`. `-DisableMnkMode` explicitly passes
  CLI11's negated boolean form, `--no-mnk_mode`. The earlier conclusion that
  omission left MnK enabled was incorrect: `MnK input driver initialized` is an
  unconditional setup message even when `mnk_mode` is false. The friendly-order
  trace now logs the effective `mnk_mode` value to make the test conclusive.
- The user/profile trace is opt-in through `--xam_user_profile_trace=true` and
  logs results plus guest LR for `XamUserGetXUID`, `XamUserGetSigninState`,
  `XamUserGetSigninInfo`, gamertag/name, profile-setting reads, and sign-in UI.
  Duplicate sign-in-state polling is logged only on the first call, a state
  change, and every 300 calls.
- Static analysis found a direct discriminator for the friendly order path:
  `sub_831F4F48` adds `FollowPlayerOrder` when a per-squad state mode is 2 or 3,
  omits it for mode 1, and adds `FollowLeaderIntoVehicle` for mode 3.
  `--friendly_order_trace=true` hooks the indirect manager entry points
  `0x832278D0` (mode array at manager +192) and `0x8322A000` (+168), logging
  each state on first observation and whenever its mode changes. This should
  distinguish "the player/squad link never enables FollowPlayerOrder" from
  "FollowPlayerOrder is enabled but its executor does not move friendlies."
- The `OrderFollowPlayer` vtable is at `0x82A874E8`. Its unique virtual method
  `0x832089D0` has no direct callers, so the same trace replaces that dispatcher
  entry and logs first/change/periodic calls. The method only invokes the order
  receiver's movement slot when the target pointer at order `+48` is non-null;
  the trace records that target, receiver, owner, context, and result.
- The valid controller-only mission-2 run is
  `out\runs\sp02-controller-trace-20261101-010228.log`. It confirmed
  `effective mnk_mode=false`, while the user observed that all friendlies still
  stood in place at the start of the mission. The objective marker says
  `Follow squad`: the squad should lead the player along a scripted route, not
  follow the player. The first-person gun also disappeared in that run, leaving
  only the scope rendered. Subsequent mission-2 testing also showed an
  intermittently invisible gun and a black left side of the screen with the HUD
  still visible; a common cause with the AI issue remains possible but unproven.
- Only manager `0x832278D0` ran, once for each of three one-member objects, and
  all three states changed from mode 0 to mode 1 (slots 1, 2, and 0). Mode 1
  omits `FollowPlayerOrder`, and the `0x832089D0` follow executor was never
  called. This is useful negative evidence, but it is not proof of the root
  cause because `FollowPlayerOrder` may be intentionally absent while the
  player is told to follow the squad.
- Follow-up pointer tracing showed that resolver `0x831FCBB8` has a valid linked
  target for all three members. The immediate next target is instead the
  squad-led movement path: `SquadBehaviourMoveInFormation`, `OrderMoveTo`, and
  the scripted route order that should start the mission-2 advance.
- The same run reported local sign-in state 1 and a successful, nonzero XUID
  for user 0. Users 1-3 remained signed out. No other traced profile API was
  called, making a completely stubbed local profile unlikely to be the cause.

### Squad-led movement trace stopping point

- The mission-2 opening objective is `Follow squad`. The squad is expected to
  lead the player along its route, so the absence of `FollowPlayerOrder` is not
  sufficient evidence of a fault in this sequence.
- `friendly_order_trace` now also hooks the shared
  `OrderRandomWalk`/`OrderPatrol`/`OrderMoveTo` executor at `0x83208730`.
  No call reached that executor during the opening objective, including a
  30-second window after all three squad-member states initialized.
- Correction: `0x83229B08` constructs `SquadBehaviourAirCombat`, with vtable
  `0x82A88C24`; the prior trace mislabeled its two instances as formation
  behaviors. Filtering the shared member-update virtual `0x832172B8` to that
  vtable did not test real formation updates.
- The actual `SquadBehaviourMoveInFormation` vtable is `0x82A88024`; its name
  getter `0x8321FF58` returns the class name at `0x82A88048`. Its creator is
  `0x8322A538`, and its update method is `0x832278D0`, which was already observed
  on three one-member managers. Its score method is `0x8321B560`, and its
  member enter/exit methods are `0x8322EE58` and `0x8321B660`.
- The corrected controller-only run is
  `out\runs\sp02-corrected-formation-20261101-104213.log`. It observed all three
  members entering the real formation behavior with score 1, then at least 300
  manager updates each, without member exits, generic movement-executor calls,
  or calls to the `OrderMoveTo` factory. The run was stopped deliberately 30
  seconds after the third member initialized; the game settings hash was unchanged.
- Formation update also handles a separate route object obtained from resolver
  `+0x2c`, rather than necessarily creating `OrderMoveTo`. It compares that
  object's route with the member controller's current order and may install a
  cloned route. The trace now records those pointers, route-node counts, flags,
  and leader references for the observed resolver vtable `0x82A87530`. The
  route setter `0x831FE1E8` is also traced with its guest call site.
- The route capture
  `out\runs\sp02-formation-route-20261101-104728.log` found nonempty target
  routes for all three active members: 11, 7, and 6 nodes, with type 1 and
  enabled controllers. Their current route objects had the same initial node
  counts and changed pointers intermittently. That capture did not measure
  actor positions.
- Those target routes were installed through the resolver setter from guest
  return address `0x83208900`, inside the separate route-order executor
  `0x83208830`. The absence of calls to the generic executor `0x83208730` is
  therefore not evidence that the squad receives no movement route.
- The actor transform getter is `0x831B3348`; formation reads its returned
  transform's translation at `+0x30`. In
  `out\runs\sp02-position-baseline-20261101-105705.log`, the three members'
  maximum displacement from their first sample was approximately 4.328,
  0.008, and 0.452 game units. After ten seconds, the largest subsequent
  displacement was about 0.0003 units over the remaining 16-17 seconds. Samples
  were finite. One member therefore advances briefly, but all three then
  effectively stall in this observation.
- A comparable run with `readback_memexport=true` and
  `readback_memexport_fast=false` is
  `out\runs\sp02-position-memexport-20261101-105906.log`. It showed the same
  stall: after ten seconds, the largest subsequent displacement was about
  0.0003 units. Both runs used D3D12 and `readback_resolve=fast`. Single
  captured frames from each showed the weapon and scenery, but cannot exclude
  the reported intermittent defects. The memexport test does not establish
  whether relevant shaders actually used memexport.
- `out\runs\sp02-route-replacement-20261101-110638.log` captured a repeated
  replacement cycle for all three controllers. The formation manager installs
  a cloned route at `0x83227AF0`; `GoalMoveTo` then replaces it with an empty
  route at `0x83239480`. Before each subsequent clone, the target contained
  11, 7, or 6 nodes while the current route contained zero nodes.
- `GoalMoveTo`'s route-clearing method is `0x832393E8` (vtable `0x82A89684`).
  It clears when the counter at `member +0xA0` -> `+0x10` is greater than 5,
  or under a separate virtual-gate condition. The capture
  `out\runs\sp02-goal-clear-gate-20261101-110958.log` found the counter at 6
  for all three members when routes were cleared, so the first branch applies.
  Static code identifies an increment at `0x831C6B58`, reached from
  `0x832348E8` when a plan reports status 2; resets occur at `0x831C6B78`.
  The trace has not yet captured the individual failures or established why
  they occur. The reset loop may be a consequence of an earlier failure rather
  than the original cause.
- Both corrected runs used D3D12 with `readback_resolve=fast`. Their logs contain
  the existing XEX-ordinal and `dvd-prb` warnings but no new recorded GPU error.
  Visual corruption may still occur without a logged error, so these logs do
  not establish whether the rendering and movement symptoms share a cause.
- The prior capture later exited with a D3D12 device-loss abort on the graphics
  worker. The abort stack did not involve AI instrumentation, but the run should
  not be used as evidence beyond events logged before the device loss.
- The `OrderMoveTo` constructor at `0x83205A80` is called at `0x8321C190` from
  the type-gated factory starting at `0x8321C130`. The order's `+0x30` field is
  passed to the movement receiver as a pointer, not three inline coordinates.
  The earlier diagnostic read past the 0x38-byte allocation; it now logs only
  the target pointer.
- No behavior-forcing workaround or gameplay fix has been applied. The current
  investigation targets route availability and the formation manager's
  formation-specific movement gates.

### Lessons from the second codegen
- First codegen with 76 seeds took about 20 minutes (not 62). One seed,
  `0x83001388`, was a jump-table target inside the function at `0x830012D8` and
  produced `Unresolved branch from 0x830013F8 to 0x830012D8` (exit 3). Fix: drop
  seeds that follow a plain `b` and are longer than a 4-word thunk. Ten were
  dropped (`0x82C0C368 0x82C41CF0 0x82F991F8 0x82F9E4E0 0x82F9E658 0x82F9F1C4
  0x82FA899C 0x82FCD220 0x83001388 0x8351C6CC`); 66 stay seeded. If one of the
  dropped ones turns out to be a real function, bridge or re-seed it.
- A run ends cleanly in this state; exit 3 after seeding means check the
  `Unresolved branch` / `Missing function` FATAL line first.

### Next
1. Remove the `[HandleTrace]` INFO logging and fold SDK diagnostics into `patches/`.
2. Gameplay-proof automation: detect local player/camera, inject movement, frame diffs.
3. Walk beyond the starting area to find further missing functions or crashes.
4. `RelWithDebInfo` build, then the 60 s cadence measurement with separate
   guest-frame and present counters.

## Investigation log: stall / dirty-disc / exit code 3 (session 2)

Rule of thumb learned: the three symptoms below were **different bugs**, and
the exit-code-3 / silent-stall ones are now explained.

### Findings (all verified in logs or LLDB, not guesses)

1. **Silent stall = modal CRT assert dialog.** LLDB batch attach
   (`lldb --batch -o "process attach --pid N" -o "thread backtrace all" -o detach`,
   about 20 s, no `lldb-server` trouble) showed the guest main thread and three
   worker threads blocked in `MessageBoxW` <- `_wassert` <-
   `xeKeWaitForSingleObject` (`xboxkrnl_threading.cpp:826`, `assert_always`
   because `XObject::GetNativeObject` returned null) <-
   `RtlEnterCriticalSection` <- guest `sub_82BDA7C0`. In a debug build the
   assert is a modal dialog, so the process looks hung. The `GetNativeObject`
   `default:` case fires for an unsupported dispatch-header type. A diagnostic
   in `xobject.cpp` now logs type, guest address, thread and the 28 header
   bytes before asserting. **Not yet captured with the new diagnostic**
   (the handle bug below masked it), so the offending CS header is still
   unexplained. It was seen only in one LLDB capture, so it may be a
   consequence of the handle-reuse bug (a closed/recycled object).
2. **Exit code 3 = `REX_FATAL` for an unregistered indirect call target**
   (`InvalidFunctionTrap` -> abort), not a CRT assert. Earlier runs lost the
   FATAL line to log rotation. Confirmed with the new abort report plus log:
   `Call to invalid or unregistered function at guest address 0x82EB2928`.
3. **Dirty-disc = NtClose double-close + immediate handle reuse.**
   `Dirty-disc guest context` gave caller `sub_82BC1710` (a file stream
   position query, calls `NtQueryInformationFile` class 14). New warnings
   showed `[NtQueryInformationFile] INVALID_HANDLE handle=0xf80000c8 class=14
   other_type=2`. `[HandleTrace]` showed:
   - thread 15 closes file handle `0xf80000c8`, reopens
     `GAME:\dist\xenon\async\ondemand_sounds-00.fbrb`, which receives the same
     value `0xf80000c8`;
   - thread 6 then runs a stale cleanup batch (`c8`, `314`, `318`, `31c`) and
     closes `0xf80000c8` again, destroying the new file;
   - the next query on thread 15 hits an Event that took the slot.
   Root cause: guest closes the same handle twice and
   `ObjectTable::FindFreeSlot` always reuses the lowest free slot immediately
   (`last_free_entry_` was never advanced after allocation).
   **Fix applied:** `ObjectTable::AddHandle` now allocates round-robin
   (`src/system/util/object_table.cpp`). After it, 6/6 runs had no dirty-disc
   and no INVALID_HANDLE, and loading progressed far enough to hit missing
   function targets instead.

### Newly found missing guest functions (temporary bridges)

Hit one at a time via `Missing function 0x... words: ...` (raw big-endian words
dumped by `InvalidFunctionTrap`, patch in `rexglue-gameplay-diagnostics.patch`).
Each is seeded in `config/game_functions.toml` and bridged in
`src/bfbc2_gameplay_test.cpp` until the next Game codegen run:

| Address | What it is |
|---|---|
| `0x82EB2928` | vtable thunk, tail-calls slot +0x18 of object at `[this+4]+288` |
| `0x82EB2940` | vtable thunk, picks `[x+544]`/`[x+548]` from bit 7 of byte `[x+276]`, tail-calls slot +0x1C |
| `0x83053CC8` | arg-shift thunk -> `0x834ECFE0` |
| `0x83053CE0` | arg-shift thunk -> `0x834ED090` |

Plus the five older ones listed under blocker 3 below. **More are likely**:
codegen's function discovery misses tiny tail-branch thunks following a
discovered function (padding word `00000000` then the next function). Every new
miss costs one ~3-4 minute run, so batch work: after the next miss, scan the
neighbours of the fault address for the same pattern and seed them all, then
run the 62-minute codegen once rather than bridging indefinitely.

A fifth miss, `0x83053CB8` (`mr r11,r3; mr r3,r4; addi r4,r11,16; b 0x834ED1F0`),
was hit right after the first four. Instead of continuing one-per-run, an offline
scan of the Game image found likely further misses:

- Image dump: `C:\Users\KENP\.copilot\session-state\b0994f26-eb22-4e87-854d-5c87dc373e84\files\game-xex-dump\Game_82A00000_01400000.bin`
  (base `0x82A00000`, size `0x1400000`, big-endian).
- Method: find 4-byte-aligned big-endian words **in data** whose value lies in
  the registered code range, is not a registered function (`generated/game/bfbc2_recomp_init.cpp`)
  and is not already seeded. These are vtable / adjustor-thunk entries that
  codegen never saw. 432 hits; 115 follow a terminator (`blr`/`bctr`/`b`/padding).
  Filtered to short (<= 8 words), 8-byte-aligned, no `bl`, not in the import
  stub area (`>= 0x8353E000`) and not the register save/restore helpers
  (`0x82F8B000-0x82F8C700`): **76 addresses were appended to
  `config/game_functions.toml`** (after `0x831887F8`).
- Script lived in the session scratchpad (not committed). Re-create it from the
  description above if more misses appear. False positives (jump-table targets
  that were seeded as functions) are possible; if codegen or a later run
  misbehaves around a newly seeded address, check that first.
- The Game codegen was started in the background right after seeding
  (`out/runs/codegen.log`, ~62 minutes). **After it finishes:** regenerate
  (`cmake --preset win-amd64-debug`), rebuild `bfbc2_recomp`, then rerun the
  campaign. The temporary bridges in `src/bfbc2_gameplay_test.cpp` are guarded by
  `!dispatcher->GetFunction(addr)`, so they become inert automatically once the
  generated versions exist; remove them only after an equivalence run passes.

### Tooling added this session

- `src/main.cpp`: SIGABRT / `std::terminate` / CRT-assert hooks write
  `bfbc2_abort_report.txt` (reason, assert text, symbolized native stack) and
  exit 3. Preserve the repo-root report when investigating a failure.
- `scripts/Start-GameplayTest.ps1`: unique `out/runs/run-<ts>.log`, redirected
  stdout/stderr, rotation warning, prints abort report, classifies exit code
  (timeout / abort=3 / exit 1 / access violation). The current runner uses an
  isolated settings snapshot instead of `-UseExistingMatchingOverride`.
- SDK diagnostics (all intentionally dirty in `third_party/rexglue-sdk`):
  `xobject.cpp` (GetNativeObject header dump), `xboxkrnl_io_info.cpp` (warn on
  Query/SetInformationFile failures), `xboxkrnl_io.cpp` (warn on short/failed
  NtReadFile and `[HandleTrace] create`), `xboxkrnl_ob.cpp` (`[HandleTrace]
  close` with object type), `function_dispatcher.cpp` (missing-function word
  dump), `object_table.cpp` (round-robin fix, **keep**).
  **TODO:** fold these into `patches/*.patch`; the `[HandleTrace]` INFO lines
  are noisy and should be demoted to trace/debug or removed once stable.

### Areas still worth investigating

- Run time: from "campaign executed" to the next fault takes about 3.5 minutes.
  Something in `ServerLoad`/`ClientLoad` is slow (debug build, heavy logging, or
  waits). Profile once the load completes.
- Why the guest double-closes handle `0xf80000c8`: thread 6's cleanup batch
  holds a stale file handle. Round-robin allocation hides it; if a hardware
  trace is ever available, compare handle numbering. Also consider whether
  NtClose should return an error code the guest relies on.
- The `GetNativeObject` unsupported-type assert (finding 1) if it recurs.
- Build is **debug**: asserts become modal dialogs. Consider
  `_CrtSetReportMode(_CRT_ASSERT, 0)` or an abort-on-assert switch in test runs
  so failures exit instead of hanging.

## Earlier blockers (historical)

### 1. Intermittent dirty-disc failure during `ClientLoad`

The run captured in `out/abort-capture.log` reached:

- Campaign callback execution.
- `ServerLoad`.
- `ClientLoad`.
- `XamShowDirtyDiscErrorUI` approximately two seconds after `ClientLoad`
  started.

Relevant final events:

```text
20:55:06.287 SetThreadName(24, ClientLoad)
20:55:08.250 XamShowDirtyDiscErrorUI called! user_index=0
20:55:08.250 This indicates a disc/file read error
```

That process returned exit code `1`. Standard output and standard error were
empty. The only logged failed `NtCreateFile` before the level load was the
long-standing writable probe for `GAME:\dvd-prb`; no level archive open failure
was logged.

`XamShowDirtyDiscErrorUI` is reached through guest wrapper
`sub_82FA3BE0`. There are ten generated callers. The exact caller was not
captured in this run.

An SDK diagnostic was added to log the guest thread, LR, SP, and four PPC stack
return addresses when `XamShowDirtyDiscErrorUI` is called:

- `third_party/rexglue-sdk/src/kernel/xam/xam_ui.cpp`
- `patches/rexglue-gameplay-diagnostics.patch`

The diagnostic build succeeded, but the next run did not reproduce the
dirty-disc call.

### 2. Unlogged exit code 3 after `ClientLoad`

The next run is in:

- `out/dirty-disc-context.1.log`
- `out/dirty-disc-context.log`

The log rotated at approximately 5 MiB because debug-level XMA messages are
extremely noisy. This run reached:

```text
20:58:15.088 SetThreadName(23, ServerLoad)
20:58:30.006 SetThreadName(24, ClientLoad)
20:58:32.894 BroadcastNotification(id=0xa000003, data=0)
```

The process continued emitting only XMA debug messages and then returned exit
code `3`. It did not log:

- `XamShowDirtyDiscErrorUI`.
- `REX_FATAL`.
- An unregistered indirect target.
- An assertion message.
- A shutdown or window-close path.

Standard output and standard error were empty, and no matching new Windows
Application Error / WER event was found.

On Windows, ReXGlue's `std::abort()` paths return code `3`, so this status is
consistent with a fatal assertion or terminate path. However, the exact abort
site is not yet proven. Single-argument `assert_true` calls currently use the
CRT `assert` macro and may abort without going through the ReXGlue logger.

Earlier runs did create WER access-violation reports in
`bfbc2_recomp_Game.dll` at module offset `0x16604EE`. Those reports were from
earlier overlay experiments around 20:22 and 20:31 and are not evidence for the
latest exit-code-3 run.

### 3. Five confirmed targets still use temporary host bridges

The completed Game codegen batch successfully generated and registered
`0x831887F8`. Runtime logs report 54,638 registered Game functions.

Five targets were discovered after that batch. They are seeded in
`config/game_functions.toml` and have disassembly-backed temporary
implementations in `src/bfbc2_gameplay_test.cpp`, but they are not present in
`generated/game` yet:

- `0x82C6F590`
- `0x82E02108`
- `0x82EAFC18`
- `0x82EB0558`
- `0x82EB0AC8`

Do not remove these bridges until a new Game codegen run contains all five
functions and a runtime equivalence test passes.

## Package-overlay validation

The permanent runtime cache is byte-for-byte identical to the known manual
concatenated-gzip composites in
`out/game-composite-concat-test/dist/xenon/levels/sp_01`.

| Archive | Runtime cache file | Size | SHA-256 | Equal |
|---|---|---:|---|---|
| `level-00.fbrb` | `overlay-c43ac3447f4b4080.fbrb` | 211,700,803 | `2DD4696AD786402A1399D184A01174BF484E73D2D73572438EB6240B4947D22F` | Yes |
| `loader-00.fbrb` | `overlay-896b1bd903293ef9.fbrb` | 1,562,542 | `005FD1A948A6744994421B0853E9F29E4DB4793DDAB73479F7021D4189FEBFF9` | Yes |
| `ingame-00.fbrb` | `overlay-79a5d9408ff1e9b0.fbrb` | 4,257,453 | `1FD010055EE576199B4DCE13444A046371484F244109628D590B7EF1C78AB6C8` | Yes |

This rules out a byte-generation difference between the permanent cache and
the known manual composite. It does not yet rule out:

- A missing logical resource inside the otherwise valid composite.
- A read, seek, EOF, or async-I/O semantic mismatch.
- A race in package/resource loading.
- A guest failure unrelated to package I/O.

The cache is under:

```text
%USERPROFILE%\Documents\bfbc2_recomp\cache\bfbc2_package_overlays_v1
```

## Important implementation details

### Package semantics

- `package.mft` contains 330 sources and 429 targets.
- SP_01 archives are deltas over `levels/sp_common`.
- Manifest targets are applied in reverse:
  1. Add common active entries.
  2. Apply SP_01 active replacements.
  3. Apply SP_01 tombstones as deletions.
- Payload offsets refer to the concatenated uncompressed payload address space.
- Original gzip payload members are concatenated without recompressing.
- Only the selected level, defaulting to `levels/sp_01`, is materialized to
  avoid many gigabytes of repeated common-level data.

### Direct campaign startup

- Startup function: `0x82DCBA60`.
- UI singleton slot: `0x83CA2298`.
- Startup argument: `r4 = 1`.
- The callback is queued after Game initializes and delivered from a guest
  kernel boundary on the main guest thread.

### Supported disc

- Size: `7,838,695,424` bytes.
- SHA-256:
  `A35879C8EB1AAEB3AB30EA9EDDB2966287DB7BD264F93E33C667093346A99FA2`.

Do not commit files from `game/`, generated proprietary code, extracted
archives, or the disc image.

## Worktree state

No new commit was created during this continuation.

Root changes include:

- Modified:
  - `CMakeLists.txt`
  - `config/game_functions.toml`
  - `docs/Architecture.md`
  - `docs/FileFormats.md`
  - `scripts/Initialize-Sdk.ps1`
  - `scripts/Start-GameplayTest.ps1`
  - `src/bfbc2_gameplay_test.cpp`
  - `src/main.cpp`
- New:
  - `patches/rexglue-gameplay-diagnostics.patch`
  - `patches/rexglue-sdl-miniz-apis.patch`
  - `patches/rexglue-vfs-full-path-symbolic-link.patch`
  - `patches/rexglue-vfs-longest-symbolic-link.patch`
  - `patches/rexglue-vfs-status-codes.patch`
  - `src/bfbc2_gzip.cpp`
  - `src/bfbc2_gzip.h`
  - `src/bfbc2_package_manifest.cpp`
  - `src/bfbc2_package_manifest.h`

`third_party/rexglue-sdk` is intentionally dirty with root-managed runtime,
codegen, VFS, thread-callback, and diagnostics changes. Its nested ImGui and SDL
submodules are also dirty. Do not reset, clean, or check out the SDK tree.

Committed baseline:

- `c1f43fc` - Bootstrap BFBC2 recomp runtime
- `736e386` - Document BFBC2 recomp architecture
- `3643b35` - Advance direct campaign bring-up
- `04d5534` - Document Skate 3 recomp lessons

## Earlier ordered next steps (historical)

### 1. Capture the exit-code-3 origin

Do this before changing package logic again.

1. Use an info-level run or suppress repetitive XMA debug messages so the main
   log does not rotate.
2. Add a diagnostic path for single-argument ReXGlue assertions so every failed
   assertion records its expression, file, and line before aborting.
3. If logging still does not identify the site, launch normally and attach
   LLDB shortly after `ClientLoad` begins. Break on:
   - `abort`
   - `std::terminate`
   - `rex::FatalError`
   - ReXGlue assertion-failure helpers
4. Capture the native stack, current guest thread, `PPCContext`, guest LR, SP,
   and `last_indirect_target`.
5. Avoid leaving LLDB attached for the whole load. Long-lived attachment has
   previously destabilized `lldb-server`.

LLVM tools are installed under:

```text
C:\Program Files\LLVM\bin
```

### 2. Diagnose dirty-disc only if it recurs

1. Confirm the new `Dirty-disc guest context` line is emitted.
2. Map the first caller outside `sub_82FA3BE0` to the generated Game function.
3. Record the last unsuccessful or short:
   - `NtCreateFile`
   - `NtReadFile`
   - seek/query operation
4. Include the host/VFS path associated with the file handle.
5. Fix the exact I/O or missing-resource cause; do not bypass the dirty-disc
   path.

### 3. Finalize the five pending generated targets

Run:

```powershell
$env:PATH = "C:\Program Files\LLVM\bin;$env:PATH"
cmake --build --preset win-amd64-debug --target bfbc2_recomp_codegen --parallel
cmake --preset win-amd64-debug
cmake --build --preset win-amd64-debug --target bfbc2_recomp --parallel
```

The previous full Game codegen took approximately 62 minutes.

After generation:

1. Verify all five `sub_<address>` functions appear in declarations,
   initialization, registration, and generated code.
2. Remove only the corresponding temporary functions and registrations from
   `src/bfbc2_gameplay_test.cpp`.
3. Rebuild.
4. Repeat the original-root campaign test and prove equivalent or better
   behavior.

### 4. Harden the gameplay runner

At that point, `scripts/Start-GameplayTest.ps1` still needed to:

- Pass a unique `--log_file`.
- Redirect stdout and stderr to unique files.
- Report rotated logs.
- Distinguish timeout termination, guest exit, abort, access violation, and
  normal shutdown.
- Preserve exact-PID timeout handling.
- Continue protecting user-owned `XenonGameSettings.cfg`.

### 5. Reach and prove gameplay

After the load failure is fixed:

1. Preserve required SP_01 initialization.
2. Bypass only the historical title/cutscene sequence.
3. Detect an authoritative local player and gameplay camera.
4. Inject a bounded movement/look sequence.
5. Capture frame-difference evidence showing control of the 3D world.

### 6. Measure and tune cadence

1. Add separate counters for:
   - Guest output frames.
   - Successful D3D12 presents.
2. Build `RelWithDebInfo`.
3. Run 60 active gameplay seconds.
4. Require each average to be between 29 and 31 FPS.
5. Tune only after classifying the limiter as CPU, GPU, wait, or double-pacing.

## Useful logs and artifacts

- `out/abort-capture.log` - run that reproduced dirty-disc during
  `ClientLoad`.
- `out/dirty-disc-context.1.log` and
  `out/dirty-disc-context.log` - rotated exit-code-3 run.
- `out/target-closure-04.log` - last recorded missing target
  `0x82C6F590`.
- `out/target-closure-05.log` - first run with all five current temporary
  bridges.
- `out/target-closure-05-debug.log` - debug run before the latest diagnostics.
- `out/game-composite-concat-test` - known manual composite mirror.
- `%USERPROFILE%\Documents\bfbc2_recomp\cache\bfbc2_package_overlays_v1` -
  permanent runtime overlay cache.

Session-only screenshots and the Game image dump are under:

```text
C:\Users\KENP\.copilot\session-state\b0994f26-eb22-4e87-854d-5c87dc373e84\files
```

The most recent partial visual captures are
`bfbc2-before-exit3.png` and `bfbc2-exit3-visible.png`. They are diagnostic
evidence only and do not prove controllable gameplay.
