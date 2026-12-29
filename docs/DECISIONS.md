# Decisions

Choices made while building Solar Void that `GAME_SPEC.md` leaves open, with the reason for each.
Newest milestone first. "Owner" means the project owner decided it.

## Milestone 1: World prototype (2026-12-29)

### Owner rulings
- **The time scale divides every duration**, including zone lifetimes, the 10-minute Fade, the 30-minute Void and the day/night cycle. At the development scale of 72, a Town lives 20 minutes, the Fade lasts about 8 s and the Void about 25 s. `server.json` `fade_min_real_seconds` from M0 is now unused.
- **Collapse is instant.** It happens at the end of the Fade.
- **Rebuilding lasts as long as generation takes.** The new Fresh lifetime starts when the new zone appears.
- **Players inside a collapsing zone die.** A "collapse death" is logged and the player respawns at a random ground point in a Fresh zone of the Region (spec 6.4 without lives; lives arrive in M3).

### Zones are runtime actors, not World Partition cells (spec 11.3)
- Every zone is one replicated `ASVZoneActor` on a persistent level (`/Game/Maps/L_World`), spawned by the server at start-up.
- Its content is generated at runtime: a procedural-mesh ground with collision, plus instanced static meshes for buildings, props and rubble.
- World Partition streams cells saved in the editor; it has no notion of a cell whose content is regenerated while the game runs. So I did not use it.
- The 5x5 prototype is 1.28 km across, well inside normal coordinates, so no rebasing is needed yet (spec 11.3 point 5).
- Zone swaps were measured in the soak test (see `Scripts/RunSoak.ps1`).

### Zone swaps are spread over frames (spec 11.5: no hitch over 50 ms)
- The first soak measured swap frames of 60-400 ms.
  - Several zones often finish in the same frame: zones of the same type are born together, so they collapse and rebuild together.
  - One build took 25-40 ms by itself.
- **Each zone's build and clear is now a queue of small steps:** ground, roads, then shapes added `swap_step_instances` (64) at a time, then rubble. Removing old shapes is one component per step.
- All zones share a per-frame budget, `swap_frame_budget_ms` (6 ms) in `zones.json`. The first step of a frame always runs, so work always moves forward.
- On a collapse, the Void box covers the zone at once and the old shapes are removed behind it.
- A rebuilt zone counts as built, and can take spawns, only when its last step is done.
- **Measured afterwards** (5-minute soak at time scale 720):
  - longest swap frame 35 ms on the server, which ticks at 30 Hz, so 33 ms is its idle frame;
  - 19.5 ms on clients;
  - longest single step 7.8 ms.
- **Remaining frames over 50 ms are garbage collection:** about 60-70 ms on the server and about 40 ms on clients, roughly once a minute.
  - They come from the editor binary that stands in for the game: it holds every editor object. They happen with or without zone swaps.
  - Measure again with a cooked, source-built server before M4. If they remain, tune incremental garbage collection then.

### Placement is in C++, without PCG (spec 11.3)
- The generator (`FSVZoneGenerator`) must be bit-for-bit deterministic on the server and every client, must run off the game thread, and must be testable without a world. Plain C++ meets all three.
- PCG graphs run inside a world and are harder to pin down for determinism, so I did not use them in M1.
- PCG stays an option for decorative scatter (props with no gameplay effect) in M6.

### Clients rebuild zones themselves
- The server replicates only a small description of each zone:
  - its coordinate and type;
  - the world seed, generation, generator version and accepted attempt (or dead-zone kind);
  - its approximate state.
- Each client regenerates the same layout on a worker thread and compares its layout hash with the server's.
- Loot and spawn points use a separate **secret seed** that exists only on the server (spec 10). Clients never build them, and they do not change the visible layout.
- Exact timers stay on the server. Clients get the approximate state, plus the collapse time only while the zone is fading, so the HUD can show the countdown.

### Borders (spec 4.4)
- Each border has a **base height**, computed from the border's own seed. Both zones keep every vertex on that edge within ±7.5 m of the base, so a cliff across the border is at most 15 m.
- Crossings, also chosen from the border seed, are flattened to exactly the base height on both sides. They are snapped to the 2 m grid so both zones flatten the same vertices.
- Crossings keep 40 m clear of zone corners, so a crossing on one edge never disturbs another edge's heights.
- Border base heights vary by at most ±3 m (`border_base_variation_m`). Where two borders meet at a corner, the allowed ranges always overlap.
- Neighbouring zones can meet at different heights, up to the cliff limit. Each zone hangs a skirt down from its edges so there is no gap to see through.

### Dead zones (spec 4.6)
- A generation makes up to 5 attempts, each with its own sub-seed.
- If every attempt failed on the ground (terrain or crossings), the zone becomes a **Black Zone**. If any attempt got past the ground and then failed on buildings, loot, paths or budgets, it becomes a **Grey Zone**.
- Both kinds use a minimal generator: gentle ground that still meets every border rule.
- Grey Zones get bleached shapes that do not block; Black Zones get black ground.

### Cut buildings (spec 4.4)
- A building that crosses the zone border loses the part outside the zone.
- Ground-floor cells within 2 cells of the cut lose their foundations. A support graph then decides what falls, allowing at most 1 cell of cantilever.
- Each fallen cell becomes rubble chunks whose resting places come from the seed.
- Collision for the final rubble exists from the moment the zone appears, for everyone. The visible chunks animate only for a player within 200 m who can see the building. Everyone else sees them already at rest.
- Once a client has shown the final state it never rewinds. The automated test checks that the animated and unanimated end states, and the collision shapes, are identical.
- The collapse is reported as noise (`USVNoiseSubsystem`, a stub until creatures exist in M2).
- The support graph moved from the Build module to Core, because both World (border collapses) and Build (M5 destruction) need it and World may not depend on Build (spec 11.1).

### Persistence
- In development the server saves zone states to `Saved/SolarVoid/zones.json`. Times are stored as UTC ticks, so timers survive a restart (spec 11.4 allows local files in development).
- The file also holds the server's secret seed. It is ignored when the world seed changes.
- A restarted server rebuilds each saved zone exactly, from its saved generation and attempt.
- A change in generator version starts the next generation instead.
- The zone manager in the World module owns this file for now; M4 moves all persistence behind the Net module.

### Smaller choices
- **Day/night:** one replicated clock (`ASVRegionInfo`) turns the level's directional light on every machine. Sun intensity and elevation numbers live in `visuals.json` `lighting`.
- **The Fade:** a countdown and colour drain inside the fading zone, with a weaker drain in the four neighbouring zones. Never colour alone (spec 13).
  - Dulling the ambient sound is deferred, because there are no sound assets yet.
- **Road surfaces** are whole 2 m ground quads, so road edges look stepped. Acceptable for grey-box.
- **Test-only command-line options:**
  - `-SVZoneFresh` ignores the save;
  - `-SVZoneSave=` sets the save path;
  - `-SVSpawnZone=x,y` spawns players near one zone's centre, so test players can see each other; it falls back to normal spawning once that zone collapses;
  - `-SVZones` turns zones on in any map.

## Milestone 0: Project setup (2026-12-29)
- **Dedicated server:**
  - The launcher build of UE 5.8 cannot build a Server target, so the editor binary runs as the dedicated server (`UnrealEditor-Cmd ... -server`). Owner approved.
  - `Source/SolarVoidServer.Target.cs` is kept for a source-built engine.
- **Balance data:** the JSON in `Data/` is read directly at runtime instead of being imported into data tables (owner approved). Validation runs at start-up and in tests.
- **Input:** Enhanced Input actions and mappings are created in C++, so the project needs no input assets.
