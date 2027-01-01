Walking maps for the bots in own hosted matches. Based on Project Phoenix 3.1.1 (commit 448d098):
https://github.com/sumemailadress-eng/Battlefield-Bad-Company-2-bot-mod---Project-Phoenix

License: PolyForm Noncommercial 1.0.0 (LICENSE beside this file). Free for noncommercial use only, and whoever gets
the program gets these terms too.

Required Notice: Copyright 2026 sumemailadress-eng (https://github.com/sumemailadress-eng/Battlefield-Bad-Company-2-bot-mod---Project-Phoenix)

Used by src/bfbc2_bots.cpp (library bfbc2_walking in CMakeLists.txt). The routes folder is for vehicles and not used yet.

The local planner keeps doorway and fence waypoints during smoothing. Infantry prefer a walkable detour. After a
failed local search, they can try melee on a thin, bullet-blocking panel with clear ground behind it. Only surveyed
crossings with clear bullet rays can receive a short burst. These geometry checks do not identify the material.
Disabling destruction excludes fence crossings, not offset doorways.
Successful passages and repeated obstructions affect the per-map `.nav.routes` scores in the `walking` directory.
Exact escape paths are shared only for the current level and rechecked against live geometry. Temporary traffic
diversions are per driver, not closures written to the map.

Infantry keep a short, per-soldier trail across route changes. After two returns to the same patch they try to
retrace the way in, checking each step again. If that fails, they search in all directions and avoid rejoining
the loop for 12 seconds. This does not close the doorway for other bots or teach a retreat as a shortcut.
