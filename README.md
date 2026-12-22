# BF Recomp

One Windows launcher for three Xbox 360 recompilations:

| Game | Project folder | How it is built |
|---|---|---|
| Battlefield 1943 | `bf1943-recomp` | XenonRecomp → clang-cl + Ninja |
| Battlefield: Bad Company | `bfbc1-recomp` (uses `bf1943-recomp` as its engine) | XenonRecomp → clang-cl + Ninja |
| Battlefield: Bad Company 2 | `BFBC2-recomp` | ReXGlue SDK codegen → clang + Ninja |

The launcher installs each game from **your own** disc image, package or unpacked folder, builds it on your PC and starts it. No game files are included or downloaded.

## Getting started

1. Run **`Build-Launcher.bat`**. It installs Node.js if needed, builds the launcher and puts `BF Recomp Launcher.exe` in this folder (optionally with a desktop shortcut). `Build-Launcher run` starts it afterwards.
2. For Bad Company 2 it has to be the European Limited Edition disc; the USA and Korea discs do not work.
3. Open the launcher, pick a game, click **Choose game files** and select your disc image (`.iso`), package, or `default.xex`.
4. Click **Install & build**. The first build downloads the tools (about 1 GB) and takes a while; after that it only rebuilds what changed.
5. Click **Play**.

Windows 10/11 x64 only. Nothing is installed into Windows: Visual Studio, LLVM, Python and so on are not needed.

## Folders

```
BF Recomp\
  BF Recomp Launcher.exe   the launcher (built by Build-Launcher.bat)
  Launcher\                its source (Electron)
  Tools\                   llvm, cmake, ninja, git, python (+ .downloads cache), shared by all games
  SDK\                     msvc, winsdk, vulkan, rexglue-sdk, shared by all games
  Games\<game>\            files (unpacked game), app (the built game), userdata, logs
  bf1943-recomp\  bfbc1-recomp\  BFBC2-recomp\   the projects' source
```

Deleting `Tools` or `SDK` is safe; the launcher downloads them again. The **Build tools** page shows what is installed and can install everything up front. Every download is checked against a pinned SHA-256 (`Launcher\toolchain.json`).

## Giving Bad Company 2 to others

Build the game in the launcher, then run `Make-Release.bat`: it makes `Ship\BFBC2-Remastered.zip` with a `BFBC2Remastered.exe` that has
nothing of the game in it. The other player starts it, chooses their own disc image, updates and DLC on its Game files page, and it
builds the game on their PC once. From then on it starts the game at once; the launcher is not needed. Never pass on
`Games\<game>\app`: the built game is translated from the game's own programs.

## Developing the launcher

```
cd Launcher
npm install
npm start          # run from source
npm run check      # quick self-test (no downloads)
npm run dist       # Launcher\dist\BF Recomp Launcher.exe
```

- `lib\toolchain.js`: downloads and unpacks the shared tools; MSVC and the Windows SDK come straight from Microsoft's Visual Studio package feed.
- `lib\games.js`: one recipe per game (install steps, play, settings, folders). A new game is a new recipe here.
- `lib\identify.js`, `lib\xiso.js`: recognise and unpack the game files.
- `main.js`, `preload.js`, `ui\`: the app.

Build logs are in `Games\<game>\logs\build.log`, and the game's own output is in `logs\game.log`.
