<p align="center"><img src="BFBC2.png" width="112" alt=""></p>
<h1 align="center">BFBC2 Remastered</h1>
<p align="center">
  <strong><a href="https://github.com/alerion921/BF-Recomp/releases/download/Release/BFBC2-Remastered.zip">Download for Windows x64</a></strong>
  &nbsp; | &nbsp; <a href="https://github.com/alerion921/BF-Recomp/releases/tag/Release">Release notes</a>
  &nbsp; | &nbsp; <a href="#requirements">Requirements</a>
  &nbsp; | &nbsp; <a href="#installation">Installation</a>
  &nbsp; | &nbsp; <a href="#features">Features</a>
  &nbsp; | &nbsp; <a href="#custom-maps">Custom maps</a>
</p>

**BFBC2 Remastered** brings the Xbox 360 version of *Battlefield: Bad Company 2* to Windows. Play the campaign, run a local Rush match with bots, or host a server for friends with your own maps, rules and progression.

This unofficial project uses ReXGlue to recompile the game on your PC from your own disc. It adds a new PC interface, native mouse and keyboard controls and a Vulkan renderer. It is not a mod for the original PC release.

## Requirements

> [!IMPORTANT]
> **You need your own legally obtained European Limited Edition of Battlefield: Bad Company 2 for Xbox 360.**
> Use a disc image (`.iso`) or the complete extracted disc folder containing `default.xex`. The US and Korean discs and the PC version do not work. The download does not include the game, updates or DLC.

| Before you start | What you need |
| --- | --- |
| PC | Windows 10 or 11 (64-bit), a GPU and driver supporting **Vulkan 1.3** |
| Storage | About **30 GB free** in a writable local folder, plus space for extra maps |
| First installation | Internet access for the build tools and dependencies. Allow **1-2 hours** or longer, depending on your PC and connection. |

### Which files do I need?

| I want to play... | What to add to the base game |
| --- | --- |
| Campaign | Nothing else. You can add multiplayer later. |
| Local matches with bots, player-hosted multiplayer or Onslaught | **Multiplayer Update 3** and **Title Update 6** |
| [PS Restored](https://psrestored.online/bfbc2) servers | Both updates above and the **PS Restored plugin** (`psrestored-bfbc2.xex`) from PS Restored |
| Custom maps | The multiplayer files above for player-hosted matches, plus the **same map pack** as the host. You do not need the PS Restored plugin. |

**Multiplayer Update 3** is package `454108A800000003` (about 1.7 GB), sometimes labelled *Update #4* or *VIP Map Pack 7*. It includes Updates 1 and 2. **Title Update 6** is a separate file, `tu00000007_00000000` (about 13 MB).

## Installation

1. Download **[BFBC2-Remastered.zip](https://github.com/alerion921/BF-Recomp/releases/download/Release/BFBC2-Remastered.zip)** from the release assets, not GitHub's *Source code* archive.
2. Extract the **entire ZIP** to its own folder, for example `C:\Games\BFBC2`. Keep `BFBC2Remastered.exe` and `data` together.
3. Open **BFBC2Remastered.exe**. Select **Choose ISO** and pick your `.iso` or the `default.xex` inside your extracted disc. Keep the other extracted files in place.
4. For multiplayer, use **Updates & DLC > Add files** to select your updates, DLC and any plugin. Use **Map packs > Add folders** for optional maps. You can queue everything at once.
5. Check the queue and select **Install game**. Setup downloads the tools and builds the game locally. If prompted, select **Get Visual C++ runtime** and install Microsoft's x64 runtime.
6. Select **Play**. **Create desktop shortcut** lets you skip the launcher when the game is up to date.

### Your first match

| To play... | In the main menu |
| --- | --- |
| Solo with bots | Open **Host game**. Set **Host type** to **In game** and **Access** to **Local only**. Pick a Conquest or Rush map, set **Bot fill per team** and **Bot skill**, then choose **Start the match**. |
| With friends | Choose **Allow others** when hosting. Friends can open **Multiplayer > Server browser > Players' matches** and add your server address or select it from a shared master server. |
| On PS Restored | Enable **PS Restored** in the gameplay options and use **Multiplayer > Server browser > PS Restored**. Accept the compatibility restart if prompted. Player-hosted matches have a separate list. |

**Hosting without restarting:** Remastered supports up to 64 slots **including** bots. If you're in PS Restored compatibility mode, choose **Host game > Allow others > Start dedicated server** to host in the background without changing your saved host type. To play on that server yourself, switch back to Remastered mode. The server stays up during the compatibility restart.

**Console crossplay:** The [PS Restored setup guide](https://psrestored.online/bfbc2/play) gives `31.58.58.145` as a PS3 DNS resolver, not a master server address. The plugin lets you join PS Restored matches. It doesn't register your server with them. Matching maps and weapons alone won't let PS3 or Xbox 360 players join a Remastered host: the original 24-slot and Remastered 64-slot network layouts differ, even if you set a lower player limit.

**Default controls:** `F1` opens options, `Esc` pauses or goes back, `Enter` confirms, `Tab` shows the scoreboard and `M` opens the map. Change **Menu shortcuts** independently of infantry and vehicle bindings under **Controls**.

**Add a friend:** Hold the scoreboard key, right-click to free the mouse, click a player, then choose **Add as friend**. This saves the name on your PC without sending a friend request.

**Squads with bots:** In hosted two-team matches, the first human in a squad takes the lead. Later arrivals don't replace them. If the leader leaves, the longest-serving remaining human takes over. Everyone can spot, but only the leader can issue objective orders.

**Conquest orders:** Aim at a flag and press **Communicate / spot** (`Q` by default). Your squad's bots attack a neutral or enemy flag until it's fully captured, then move on to the next available flag. Mark a friendly flag to defend it for 45 seconds. A new mark replaces the previous order.

**Hosted Conquest:** Without a player order, two teammates can finish an uncontested neutral flag and three can take an enemy flag. Later arrivals push the next open flag. Nearby infantry and a ground vehicle respond to lost flags when available. Drivers keep their vehicles during the push, and bots favor team spawns near the fight without spawning right beside enemies when a safer option is available.

**Hosted bot roles:** In Conquest, Rush and Squad Rush, bots not needed on the flag or bomb rotate between hunting nearby opponents, patrolling approaches and watching from cover. Rush attackers send a small group to plant, and defenders prioritize a designated defuser when a charge is live. In four-team Squad Deathmatch, bots hunt opponents instead of following leftover map objectives.

## Features

| Play and host | What you can do |
| --- | --- |
| Campaign and multiplayer | Play single-player missions, Conquest, Rush, Squad Rush, Squad Deathmatch, Vietnam and up to four-player Onslaught co-op with the relevant content installed. |
| Bots | Fill teams with infantry and vehicle bots, choose from four skill levels or play infantry only. Onslaught uses its own enemies, difficulty and health settings. |
| Hosting | Run an in-game or dedicated server. Build a rotation of up to 32 maps. Configure up to 64 slots including bots in supported modes, or up to 16 in squad modes. Actual capacity depends on the mode and engine. |
| Match rules | Set tickets or kills, starting player count, Hardcore, friendly fire, destruction, spotting, time of day, weapon sets and network update rate. The 60 Hz option is experimental. |
| Progression | Earn ranks and gear on each host, adjust or pause XP, or unlock all gear for a session without losing saved ranks. |
| Friends and servers | Browse live player lists and scores, join friends, compare profiles, connect by address or use a master server. Admins can change maps, adjust bots, move players, kick and ban. |

| PC features | What you can customize |
| --- | --- |
| Controls | Rebind menus, infantry, ground vehicles, helicopters and UAVs. Tune aiming, gunner and vehicle sensitivity separately, and choose hold or toggle for aim and crouch. |
| Menus and HUD | Use mouse-driven menus, a redesigned map and scoreboard, red text for dead players, and mode-specific tips. Change team colors, icon and prompt sizes, crosshairs and hit markers. |
| Discord Rich Presence | Show your menu, campaign or match activity, mode, map and elapsed time in the Discord desktop app. On by default. Turn it off under **Options > Gameplay > Start and online** without restarting. No player names, server names or addresses are shared. |
| Display and camera | Use ultrawide displays, windowed or fullscreen mode, unlocked frame rates, separate menu and match limits, V-Sync and an FPS display. Adjust infantry and vehicle FOV, head bob and camera shake. |
| Graphics | Tune render scale, shadows, ambient occlusion, textures, sharpening, film grain, blur and weather. Choose SMAA, FXAA or DLAA. DLSS, FSR upscaling and FSR 3.1 frame generation are experimental and depend on hardware support. |

## Custom maps

Use [Frostbite Map Converter](https://github.com/alerion921/Frostbite-Map-Converter) (repository access required) to convert supported maps from games such as *Battlefield: Bad Company* and *Battlefield 1943* using your own game files. You only need the converter to **create** packs, not to play them.

1. Install **Multiplayer Update 3** or queue it with the pack.
2. In the launcher, choose **Map packs > Add folders** and select the converter's `pack_loose` or `pack_dlc` folder.
3. Choose **Install maps**. Adding maps alone to an up-to-date game skips recompilation.
4. Open **Host game** and add the maps to your rotation. Packs with an armory can also add weapon sets. Everyone joining needs the same pack.

## Updates and troubleshooting

**Updating:** Close the game, server and launcher. Back up `Games\bfbc2\userdata` in the working folder shown on **Game files**. Extract the new ZIP over the same installation, reopen `BFBC2Remastered.exe` and select **Update game** if offered.

**Missing saves or files?** Check the working folder first. Setup can use `\BFR\<id>` on the installation drive or `%LOCALAPPDATA%\BFR\<id>` for long or restricted paths. Moving the launcher may select a different installation. Keep the original folder until you have recovered your data.

**Something went wrong?** Use **Open setup logs** or check `Games\bfbc2\logs\build.log` for installation errors and `Games\bfbc2\app\logs` for game errors. Check [known issues](BFBC2-recomp/docs/Implementation/KnownIssues.md) or [report a problem](https://github.com/alerion921/BF-Recomp/issues) with your GPU, driver, mode, map and steps to reproduce.

> [!WARNING]
> Never share `console.key` (your PS Restored identity), your profile, game files or compiled game. Remove private information from logs before posting.

## Development and releases

<details>
<summary>Build from source, update a test installation or publish a release</summary>

Run `Build-Launcher.bat run` from the repository root to build and open the native launcher. This does not build the game. Install from your disc as above, then use **Build changes** after editing game sources. Rerun `Build-Launcher.bat` after launcher changes. A source checkout uses its own `Games\bfbc2`, `Tools` and `SDK` folders.

| Command | Result |
| --- | --- |
| `Update-Test.bat` | Updates launcher and source files in the existing `G:\Recomps\BFBC2-Remastered` test installation. Close the game, server and launcher first. Reopen the launcher and select **Update game** if offered. |
| `Make-Release.bat local` | Builds the launcher and creates `Ship\BFBC2-Remastered.zip` without contacting GitHub to publish. No disc or GitHub login is required. |
| `Make-Release.bat` | **Publishes to GitHub.** Packages the same files, updates the `Release` tag to the current `main` commit and replaces the ZIP on the latest release, preserving the title and notes. |

**Maintainers:** Install Git and [GitHub CLI](https://cli.github.com/) and sign in locally with `gh auth login` using an account with write access. Never put credentials in the repository. Test and push `RexGlue-0.15-upgrade`, then **manually merge it into `main`**. Run the publisher from a clean checkout at either pushed tip. It requires identical file trees and never merges branches. Append `nopause` for unattended use.

Share only the ZIP from a successful run. Packaging verifies the archive against its staged files; a packaging failure can leave an older ZIP in `Ship`. A local ZIP alone does not confirm publication.

[Native launcher](Launcher/starter) &middot; [Setup](Launcher/setup.js) &middot; [Game sources](BFBC2-recomp/src) &middot; [Dedicated server manager](BF-Remastered-Dedicated-Server)

</details>

## Credits

- **[Alerion](https://github.com/alerion921)** and contributors - BFBC2 Remastered.
- **[Tzeentchnet](https://github.com/Tzeentchnet/BFBC2-Recomp)** - the original BFBC2-Recomp foundation and game research.
- **[TekRantGaming](https://github.com/TekRantGaming/Battlefield-1943-Reborn)** - Battlefield 1943 Reborn, shared Frostbite research, rendering work and fixes.
- **[ReXGlue](https://github.com/rexglue/rexglue-sdk)**, **[Xenia](https://xenia.jp/)** and **[Skate 3 Recomp](https://github.com/mchughalex/skate3recomp)** - recompilation, runtime and native rendering foundations.
- **[ElGuslml](https://github.com/ElGuslml/NativeXRenderer)** and [DiligentCore](https://github.com/DiligentGraphics/DiligentCore) - NativeXRenderer and Vulkan graphics. See the [renderer notices](BFBC2-recomp/third_party/native_x_renderer/THIRD_PARTY_NOTICES.md).
- **[Project Phoenix](https://github.com/sumemailadress-eng/Battlefield-Bad-Company-2-bot-mod---Project-Phoenix)** - bot navigation. Required Notice: Copyright 2026 sumemailadress-eng ([PolyForm Noncommercial 1.0.0](BFBC2-recomp/third_party/phoenix/LICENSE)).
- **[PS Restored](https://psrestored.online/bfbc2)** - community online services and plugin. **[mathewsbinny](https://github.com/mathewsbinny/bfbc2-tool-suite)** - BFBC2 Tool Suite. See the [third-party notices](BFBC2-recomp/THIRD_PARTY_NOTICES.txt).
- **DICE and Electronic Arts** - the original game. This independent fan project is not affiliated with or endorsed by DICE or EA.
