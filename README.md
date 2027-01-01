# BFBC2 Remastered

## Build and play on Windows x64

1. Run **Build-Launcher.bat** to create **BFBC2Remastered.exe** in this folder. Use `Build-Launcher.bat run` to open it immediately. This downloads any missing launcher tools and builds only the launcher. Run it again after editing the launcher itself.
2. Open **BFBC2Remastered.exe**. **Play** starts the existing build in `Games\bfbc2\app`. Choose **Build changes** after editing game source to update that build in place.
3. For a first install, choose your own European Limited Edition Xbox 360 ISO or default.xex. Queue multiplayer updates, DLC and optional map folders together, then choose **Install game**. The first build needs about 30 GB free. Maps require Multiplayer Update 3.
4. Add more map folders later with **Install maps**. This skips compilation for an installed game.

The workspace uses `Games\bfbc2` for game files, maps, DLC, profiles, logs and the playable build. Build tools stay in Tools and SDK. A separate extracted release has its own installation and saves.

## Update the external test installation

Close the game, server and launcher in `G:\Recomps\BFBC2-Remastered`. Run **Update-Test.bat** in BF-Recomp. It builds the launcher if needed and updates changed launcher, setup and project files directly. It leaves `data\Games` (settings, profile, maps, DLC and saves), installed SDK and tools alone. It does not create a ZIP or start a game build.

Open `G:\Recomps\BFBC2-Remastered\BFBC2Remastered.exe` and select **Update game** if offered. Otherwise choose **Play**.

## Share the project

Run **Make-Release.bat** directly. It updates the native launcher as needed and creates `Ship\BFBC2-Remastered.zip`. It does not compile the game or require an installed copy. Send only that ZIP. Keep your game, profiles and console.key private.

A friend extracts the ZIP and opens **BFBC2Remastered.exe** beside the data folder. They install from their own disc once. For updates, extract over the same installation to reuse files and build caches.

Use a separate folder for each installation. Keep the launcher and its entire data folder together. Setup needs internet access and about 30 GB of writable local storage. Check the working folder on the Game files page. For long paths, spaces, non-ASCII names, OneDrive or restricted folders, a new install uses `\BFR\<id>` on the drive or `%LOCALAPPDATA%\BFR\<id>`. Copying the launcher to a different folder or drive can create a new installation. Older shared fallback folders at `\BFBC2-Remastered` are left untouched. Back up `Games\bfbc2\userdata` before moving or replacing an installation.

Send only the ZIP from a successful **Make-Release.bat** run. A failed run leaves the previous ZIP in place. The packager checks each archived file against its staged copy. These checks detect packaging errors and do not authenticate the publisher.

## Source

- `Launcher\starter` and `BFBC2-recomp\src\bfbc2_starter.cpp` define the native Windows launcher.
- `Launcher\setup.js` and `Launcher\lib` handle installation and compilation.
- `BFBC2-recomp` contains the game source, configuration and SDK patches.
- `Games\bfbc2\logs\build.log` records setup output. Game logs are under `Games\bfbc2\app\logs`.
