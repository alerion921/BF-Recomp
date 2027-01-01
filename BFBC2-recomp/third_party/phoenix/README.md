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
Escape paths are shared only for the current level. Nearby spawns facing the same wall can join a route another
soldier walked, even with a different objective. They recheck the connection, every saved step and the way onward.
Temporary traffic diversions are per driver, not closures written to the map.

In hosted Conquest, queued route searches alternate between infantry and drivers when both are waiting.
Infantry can start toward a flag on a short stretch of connected ground after checking live clearance.
Other modes retain driver-first scheduling.

If a spawn's nearest walking-map node is across a wall, infantry try a reachable starting node instead. At a
blocking wall they trace both directions within the local search budget before committing to a side. The exit
can lead away from the objective first. A few clear metres toward the target on the original side of the wall
no longer count as getting around it. The local doorway search remains available if neither trace finds an exit.
Infantry keep a short, per-soldier trail across route changes. After two returns to the same patch they try to
retrace the way in, checking each step again. If that fails, they search in all directions and avoid rejoining
the loop for 12 seconds after leaving. A failed search with no usable steps retries at 25 cm spacing. Along a
long wall the soldier can advance the search window up to four times without losing the destination or routing
back through earlier wall contacts. These exclusions are local to the detour, not shared map closures.
If a soldier steps past a turn onto its clear outgoing leg, the follower advances instead of turning back.
Detours can rejoin up to two waypoints farther along the route when the walking map and live clearance agree,
without skipping ladder mounts. New side errands wait until the detour finishes.

Healthy tank drivers stay aboard in stalled traffic or when routing fails. They check behind, back up if possible,
turn the hull toward a clear lane and pull out before replanning. Local driving rejects lanes that end farther
from the objective. Ground drivers wait between Rush sectors and defend a flag rather than chasing into an enemy
base when all flags are held. These are routing precautions, not a test against the game's combat-area polygons.
