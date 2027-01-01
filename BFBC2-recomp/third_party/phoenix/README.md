Walking maps for the bots in own hosted matches. Based on Project Phoenix 3.1.1 (commit 448d098):
https://github.com/sumemailadress-eng/Battlefield-Bad-Company-2-bot-mod---Project-Phoenix

License: PolyForm Noncommercial 1.0.0 (LICENSE beside this file). Free for noncommercial use only, and whoever gets
the program gets these terms too.

Required Notice: Copyright 2026 sumemailadress-eng (https://github.com/sumemailadress-eng/Battlefield-Bad-Company-2-bot-mod---Project-Phoenix)

Used by src/bfbc2_bots.cpp (library bfbc2_walking in CMakeLists.txt). The routes folder is for vehicles and not used yet.

The local planner keeps doorway and fence waypoints during smoothing. Infantry check headroom and dry footing
both just past a low wall and farther out, then keep moving through the jump even if a new route is pending.
Ordinary vaults allow a drop of up to four metres. At a low parapet between them and the objective, soldiers
can jump to a connected street up to 6.5 metres below without waiting for a stall. They check two dry landing
points beyond the wall against the survey, back up if there's room, face the wall squarely and sprint into
the jump. The approach and landing are checked again at takeoff. The log reports rejected landings or
clearance checks and whether the soldier crossed the wall after jumping.

After 1.5 seconds without progress, soldiers also probe
for nearby ledges, including edges without a wall, even during a detour. After five seconds they can try
a measured drop of up to 6.5 metres, and after seven they can back out or sidestep for a different approach.
These are local checks, not new links in the saved walking map. Failed jumps at the same spot are temporarily
suppressed. They can shoot a surveyed or bullet-permeable thin panel, or try melee followed by a burst
when a thin panel stops both walking and bullets. The final shot may hit the intended panel, not another
obstruction. They check the opening again and avoid failed crossings. These probes don't identify the material.
Disabling destruction excludes breaches and fence crossings, not offset doorways.
For a goal at least 18 metres below, infantry without a usable route can also look for a parachute exit.
They check takeoff clearance and look for dry ground at least 18 metres down, five or eight metres out.
A low wall within jumping distance or a steep roof lip can trigger the jump even when sloped eaves hide
the street directly below. Otherwise they approach on supported steps until the drop is close. A planned
route stops suppressing this check after two seconds without progress. They use the normal parachute
input in flight. Short falls and missing landing terrain don't qualify. These exits aren't added to the walking grid.
Successful passages and repeated obstructions affect the per-map `.nav.routes` scores in the `walking` directory.
Escape paths are shared only for the current level. Nearby spawns facing the same wall can join a route another
soldier walked, even with a different objective. They recheck the connection, every saved step and the way onward.
Drivers share fixed obstruction reports for 18 seconds. Pedestrians and moving traffic trigger local diversions,
not shared road closures.

In hosted matches, infantry and drivers have separate search workspaces but share the tick budget. When
both queues are busy they alternate even if a search needs several ticks. While queued, infantry can
continue along checked stretches or step through a narrow opening and drivers can follow a clear lane.
Once the search starts, its starting point stays fixed. Ground vehicles request their road route while
boarding or on departure, before steering at a distant objective. A stopped driver can start along a
checked, proven road while queued. Waiting for the planner alone never triggers a turnaround.
If a fence separates a vehicle from its nearest road cell, the planner tries another reachable join.
It probes alternate edges at reported blockages and checks the full hull width along each output leg.
Drivers plan toward a nearby drivable point and check their final approach locally.

Road preferences come from the terrain survey and recorded passages, not the minimap image. Repeated
passes can identify narrow streets even when the whole street borders buildings. Drivers keep the
approach to a sharp bend, braking for obstacles beyond the turn without marking the street closed.
Tanks can pivot onto the next leg and cars can back up to make the turn without losing the route.
The bounded `road route` and `course` logs show planner results, waypoints, positions and driver inputs.

If a spawn's nearest walking-map node is across a wall, infantry try a reachable starting node instead. At a
blocking wall they trace both directions within the local search budget. After 0.4 seconds of searching they
can walk a checked stretch of at least three metres and resume from there without recording an exit, even
if a closer cell scored higher. An escape from a loop must reach outside it before taking this shortcut. The exit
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

As a last resort, a hosted infantry bot trying to travel for more than 30 seconds without moving 2.5 metres
horizontally or 1.75 metres vertically requests a normal respawn. Replanning doesn't reset this timer.
Combat, capturing a flag, working on a station, climbing and vehicle use don't count. The first spawn
attempt prefers another location or floor if available. This isn't a free teleport or a player replacement.

Healthy ground drivers stay aboard in stalled traffic or when routing fails. They check alternate lanes, back up
when clear, and replan around reported obstructions. Drivers leave steering room behind a stopped vehicle.
If a driver trying to travel hasn't moved four metres in four seconds, it checks for a way out at low speed.
Changing routes or queue leaders doesn't restart the timer. Drivers try a checked local lane, a wider pass,
a tank turn or a reverse manoeuvre. Boarding, holding a point and waiting for a new objective do not count.
For cars and tanks, rocking a few metres back and forth doesn't clear a stall. Drivers must move
12 metres from the original blockage, and a reverse manoeuvre alone doesn't count. After repeated turns
in the same area tanks check longer lanes toward the objective before reversing, including straight and shallow exits.
They recheck clearance during the 12-metre pull-out, then exclude the old position from their own next
route. A failed exit steers the next search away from that heading.
With destruction enabled they may try a slow push through a thin, bullet-permeable panel after checking
the exit across the hull. Ground drivers wait between Rush sectors and screen the approaches when all
flags are held. These are routing precautions, not a test against the game's combat-area polygons.
