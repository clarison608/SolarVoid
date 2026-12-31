# Solar Void

Multiplayer survival RPG, Unreal Engine 5.8 C++. **`GAME_SPEC.md` (this folder) is the source of truth** for design and build order: read it before working, build one milestone (section 14) at a time, propose a plan first, finish with the milestone's acceptance tests.

- Repo root: `D:\SolarVoid` (GitHub: clarison608/SolarVoid). Unreal project: `SolarVoid/SolarVoid.uproject`.
- Engine: UE 5.8.4 launcher build at `D:\Epic Games\UE_5.8` (override with env `UE_ROOT`). Check engine APIs against its source in `Engine/Source`, not memory.
- Milestone status: **M0 (project setup) done** 2026-12-29. **M1 (world prototype)** done 2026-12-29. **M2 (Echoes)** done 2026-12-30: people, animals and Echoes, stages 1-3 only. **M3 (Survival and progression)** built 2026-12-30. **M4 (Full multiplayer)** built 2026-12-30. **M5 (Building and destruction)** built 2026-12-30. Next: M6. Design choices the spec leaves open are recorded in `docs/DECISIONS.md`; add to it. Open problems (worked around or intermittent) are in `docs/KNOWN_ISSUES.md`.

## Commands (PowerShell, from `SolarVoid/`)

| Task | Command | Notes |
|---|---|---|
| Build | `Scripts\Build.ps1` | Builds `SolarVoidEditor Win64 Development`. **Close the editor first.** |
| Tests | `Scripts\RunTests.ps1 [-Filter SolarVoid.Core]` | Headless automation tests; prints pass/fail per test. Report in `Saved/Logs/Scripts/TestReport`. |
| Net test | `Scripts\RunNetTest.ps1 [-Rendered] [-Collapse] [-Loop] [-Map Dev]` | Dedicated server + 2 clients in `L_World`; each must see the other move, rebuild all 25 zones with the server's layout hash and see people/Echoes replicated and moving; the server's `SVLife` line must show no audit violations and `origins=ok`. `-Collapse`: client 0 collapses its zone (after a Fade) through the admin command; both must die, respawn in a Fresh zone and see it rebuilt. `-Loop` (M3): client 0 plays the core loop through real requests (knife, standing rifle and running heavy-melee kills must raise the right attributes; take the Catalyst; bank it in the Anchor), then 0 remaining, final death and a granted character; client 1 logs out in a zone that then resets and must die at its next login. Fresh accounts each run. `-Rendered` shows windows and saves screenshots. |
| Net test M4 | `Scripts\RunNetTest.ps1 -Pvp` / `-Cheat` / `-Players 8 -Lag 100 -Minutes 120` | `-Pvp`: three clients act out GAME_SPEC 10.1 in the Anchor with real knife swings; the server's `SVPvpHit` order is checked too. `-Cheat`: one client sends malformed requests straight to the server functions (bank from afar, items it does not carry, spoofed aim, fake invites, floods, a 3x clock speed hack, a local teleport, replayed bank ids); each must be refused (`SVRequestRefused` / `SVMoveRefused`) with no change. `-Players N -Lag ms -Minutes m`: N bots (`SVNetCheckBot.cpp`) play for m minutes at `-PktLag=ms/2` each way; all must stay connected; a 9th player must be refused; server memory/CPU per minute in `NetTest_Players.csv`. |
| Restart | `Scripts\RunRestartTest.ps1` | Three server runs on one save: set up items, bank, alignment, group and a PvP flag; clean shutdown (`sv.Admin.Shutdown`); verify and change; autosave; `Stop-Process -Force`; verify. Compares the server's `SVSnap` snapshots (zone timers exactly; M5: built structures, which must include the built Bank) and checks every save file still parses. |
| Build (M5) | `Scripts\RunBuildTest.ps1` | Client A builds a five-storey concrete tower (`sv.Admin.BuildBox`) in a zone with generated buildings, brings it down with charges placed through real requests, then breaks a generated building; client B watches. A walks clear of each charge. Blast check (owner ruling): A sets a charge at its feet, `sv.Admin.BlastSetup` lines up a cover wall, B, an Echo and a person in the open and an Echo behind the wall; A, B, the open Echo and person must take damage (`SVBlastBody`), the covered Echo none. Server and both clients log `SVBlockHash` for every settled state; each client's must match the server's. Budget: longest frame while structures change < 50 ms (server and clients), debris <= `client_max_debris`, average download < 256 kbps from the standing tower on. |
| Echo stages (M6.1) | `Scripts\RunStagesTest.ps1` | One client in (1, 2). `sv.Life.MakeEcho x y stage escaped` gives an escaped Brute, Warden and Apex, fed (fed Echoes do not hunt players); the client must see each as its own, larger body. It leaves for 90 s while the Apex goes for buildings (`raze_targets` in the `SVLife` line, `SVBuildHit ... echo` with LogSolarVoidBuild Verbose). With `sv.Echo.LifeDropChance 1` it kills a Brute with the heavy rifle and takes one life (`SVLifeDrop`, `SVLifeGained`), then at 99 lives is refused one (`SVLifeTaken ... left a spare life`). |
| Arsenal (M6.3) | `Scripts\RunArsenalTest.ps1` | One client in (1, 2). Kills a Faint with the bow, pistol and shotgun (each wears its weapon), checks Firearms grew, that a worn-out pistol will not fire ("broken"), then Blink (moves >= 5 m), Brace (a 50 `sv.Admin.Hurt` takes about 40% of it), Pulse (marks), Shove (pushes an Echo), Overclock (faster reload), Farsight (view leaves, body stays, then walks again; it teleports to (0, 2) first so a pack cannot hem it in), and a loot box search for Scavenging. The server log must show a bow hit, a shotgun volley as one hit, a Blink and a Shove that pushed something. |
| Crafting (M6.4) | `Scripts\RunCraftTest.ps1` | One client claims a plot in the Anchor, builds the Core from a crafted Core item, is refused a bow by hand, crafts a Workbench by hand (timed), walks away from a craft (cancelled, nothing lost), places the Workbench, crafts a bow, repairs it when worn out (uses -10% for good), hones it with an Echo shard, salvages the Workbench whole (item back), then with `sv.Echo.RareDropChance 1` kills a Faint and takes its rare drop. The server log must show 4 finished jobs (`SVCraft: ... finished`), a cancelled one and an `SVRareDrop`. |
| Zone tour (M6.2) | `Scripts\RunTourTest.ps1` | One client visits City (1, 1), Rural (2, 1) and (4, 3), Military (4, 4) and Industrial (3, 4), checks each zone's type and features (`SVNetCheck tour:` lines), then collapses the City from (2, 1) and waits for the rebuild. Fails on a client rebuild mismatch or an `SVHitch` frame with a zone swap and no GC. |
| Anchor wipe (M5) | `Scripts\RunAnchorWipeTest.ps1` | B is ringed in by chests, a Bank and the plot's Core (east side) on A's plot and killed (food); A banks Catalyst there, turns people next door, fires a rifle and leaves. After A leaves, no player is near, so the Echoes there have no bodies: the travel logic must still break the Core (`SVBuildBroken ... core ... by echo`; the script prints `core_targets`, `structure_hits` and `sim_structure_hits` from the `SVLife` line, and fails if `sv.Admin.BreakPiece` forced it); the base must fall apart and the plot be lost (`SVCore`, `SVPlot ... fell apart`); every chest built must drop its contents (`SVChestDropped`, `SVLoose`); A's bank must be unchanged (`SVSnap`). Runs on a data copy with `anchor_damage_multiplier` 1.0. |
| Plot, Core and sun (M5) | `Scripts\RunPlotSunTest.ps1` | Data copy with a 60 s plot timer, 50 s fall-apart and 20 s open-air wood. All by real requests: a wall before the Core is refused; the Core and a wall are built before expiry; the Core move into the wall is refused (red outline, Core stays) and to a clear spot happens (green); a charge by the wall in the Anchor hurts nothing; the Core breaks (`sv.Admin.BreakPiece`), the base starts falling apart, a new Core stops it; the plot is still owned past the original expiry; the wall and Core are salvaged and the plot must be lost one full timer after the last salvage. An open pile must crumble at its time; a pile under a roof never. |
| Soak | `Scripts\RunSoak.ps1 [-Minutes 60] [-TimeScale 720]` | Server + 2 idle clients while zones swap; memory per minute in `Soak_Memory.csv`; fails on a crash, a hash mismatch, >10% memory growth or any `SVLife` audit problem. |
| Server | `Scripts\RunServer.ps1 [-Map ...] [-Extra '-SVZoneFresh']` | Dedicated server on `Data/server.json` port (7777), default map `L_World`. Zone states persist in `Saved/SolarVoid/zones.json` (delete or `-SVZoneFresh` to reset). |
| Client | `Scripts\RunClient.ps1 -Index 0` / `-Index 1` | Windowed client connecting to 127.0.0.1. |
| Maps | `Scripts\BuildWorldMap.ps1` / `Scripts\BuildDevMap.ps1` | Regenerate `/Game/Maps/L_World` (zone world: light and sky only; zones are generated at runtime) / `L_Dev` (flat M0 map). Editor closed. |

Logs: `SolarVoid/Saved/Logs/Scripts/`.

## Dedicated server: editor-hosted for now

The launcher engine **cannot build a Server target** (no Server entry in its installed-platform list; UBT error "Server targets are not currently supported from this engine distribution"). Owner decision (2026-12-29): run the server as `UnrealEditor(-Cmd).exe SolarVoid.uproject /Game/Maps/L_World -server` (a real headless dedicated server, uncooked). `Source/SolarVoidServer.Target.cs` exists for when the engine is built from source (needed before M4). Keep gameplay code independent of this.

## Layout

```
SolarVoid/
  Data/*.json        balance data, read at RUNTIME (owner decision) - never hard-code numbers
  Source/SolarVoidCore       pure rules, seeds, data loader/validator, zone clock, support graph (no Engine module)
  Source/SolarVoidWorld      zones, generation, borders      (Core)
                             FSVZoneGenerator (pure, deterministic, any thread) -> FSVZoneLayout (metres)
                             FSVRegionLifecycle (pure state machine) driven by USVZoneManagerSubsystem (server)
                             ASVZoneActor (replicated; clients regenerate from seeds), ASVRegionInfo (day/night)
  Source/SolarVoidCreatures  Echoes                          (Core, World)
  Source/SolarVoidPlayer     character, controller, stats    (Core)
  Source/SolarVoidBuild      building, support graph         (Core, World)
  Source/SolarVoidNet        game mode, validation, net check (all gameplay modules)
  Source/SolarVoidUI         HUD; reads state only           (Core, World, Player)
  Source/SolarVoid           primary module: ASolarVoidGameMode (Net mode + HUD). Keep logic out.
  Scripts/           build/test/run scripts, editor Python
  Content/Maps/L_World.umap  generated by Scripts/BuildWorldMap.py (default map)
  Content/Maps/L_Dev.umap    generated by Scripts/BuildDevMap.py
```
Module dependencies follow GAME_SPEC 11.1; do not add dependencies outside that table.

## Conventions

- **Data:** every number goes in `Data/*.json`, loaded by `FSVGameData` (`SolarVoidCore/Public/SVGameData.h`); `FSVGameData::Get()` is the process-wide copy (`-SVDataDir=<path>` overrides the folder). Adding a field: parse + validate it in `SVGameData.cpp` (missing/negative/order/reference checks) and add a test case. Every file has `"version"`. Zone lifetimes and day length live only in `server.json`. `player.json` holds body size, eye height and speeds (not in the spec's file list; added for 13.1).
- **Visuals:** gameplay code never names a model. Look up an id in `visuals.json` (`FSVGameData::FindVisual`). Placeholder meshes use `/Engine/BasicShapes/BasicShapeMaterial` with its `Color` parameter. Record every placeholder in `ART_NEEDED.md`.
- **Randomness:** only `SolarVoid::Seed` / `FSVRandom` (SplitMix64) with one stream per subsystem. Never `FMath::Rand` or time in generation. The pinned `Mix(0)` test value must change only with a generator version bump.
- **Multiplayer first:** every feature is server-authoritative and tested on the dedicated server with 2 clients (`RunNetTest.ps1`). Validate every client request (`SVRequestValidation.h`: reach, rate, cost, ownership).
- **Names:** C++ types `SV` prefix (`ASVCharacter`, `FSVGameData`); tests `SolarVoid.<Module>.<Name>`, at least one per module, in `Private/Tests/`.
- **Assets:** never claim to have made `.uasset`/`.umap` by hand; create them with an editor script in `Scripts/` (Python) and commit both.
- **Originality (GAME_SPEC 2):** no names, terms or lore from existing works.
- Items marked [ASSUMPTION] in the spec need owner confirmation before the milestone that builds them.

## Zones (M1)

- **Generator determinism:** `FSVZoneGenerator::Generate` must give the same `VisualHash` for the same request on every machine. Use only `FSVRandom` streams; never iterate a `TMap`/`TSet` to make layout choices. **Bump `FSVZoneGenerator::Version` for any change that alters layouts** (saved zones then start a new generation).
- **Hitch budget:** zone actors build and clear their components as queued steps (`ASVZoneActor::BeginBuild`/`RetireContent`), run within `zones.json` `swap_frame_budget_ms` per frame across all zones. New per-zone game-thread work goes into a step, never one big call. `RunSoak.ps1` reports the longest swap frame; `SVHitch`/`SVSlowStep` log lines show the cause.
- **Server-only content:** loot and spawn points come from the server's secret seed (`bServerContent`); they must never influence the visible layout or be replicated.
- **Debug commands** (server console, or `SVAdmin <cmd>` from a client): `sv.Zone.Info [x y]`, `sv.Zone.SetCollapseIn x y s`, `sv.Zone.Collapse x y`, `sv.Zone.ForceDead x y grey|black`, `sv.Zone.ForceFail x y ground|buildings`; client-side `sv.Zone.Labels 1`.
- **Test options:** `-SVZones` (zones in any map), `-SVZoneFresh`, `-SVZoneSave=<file>`, `-SVSpawnZone=x,y`; net check `-SVNetCheckZones=N`, `-SVNetCheckCollapseAt=s`, `-SVNetCheckExpectRespawn`.

## Echoes (M2)

- **Code:** `FSVRegionNav` (World: walk grid + routes for every level), `FSVLifeSim` (Creatures: all people, animals and Echo records, travel logic, thinking, eating, turning, save), `USVLifeSubsystem` (server: zone events, noise, simulation levels, actors, audits), `ASVLifeCharacter` (replicated placeholder body), `SolarVoid::Life` rules in Core (exposure, hunger, Biomass).
- **Think/Resolve are shared** by actors and travel logic; change behaviour there, not in the subsystem. Keep `FSVLifeSim` free of the world (tests drive it with a fake clock and fake zone states).
- **Determinism of choices:** never let bucket or map order pick a target; ties go to the lower index/id.
- **Budget:** 50,000 records must stay under 2 ms per tick (`SolarVoid.Creatures.Life.Budget50000Records`, ~1.75 ms now). Anything per-record in travel logic must be cheap; route searches use connected areas to fail fast.
- **Debug:** `sv.Life.Info`, `sv.Life.Audit`, `sv.Life.TurnNear x y`, `sv.Noise x y radius_m` (server); `sv.Life.Labels 1` (client: kind, id, behaviour, Exposure). `-SVLifeStatsSeconds=N` changes the `SVLife` log interval; net check `-SVNetCheckLife=N`.

## Survival and progression (M3)

- **Rules live in Core** (pure, tested): `SVPlayerRules.h` (attributes, level = sum / 10 computed never stored, vitals tick, kill credit, sprint history), `SVInventory.h` (stacks, weight/slot limits, atomic moves, loot rolls), `SVCharacterRecord.h` (character/account records, deaths, memorials, login rules, account JSON), `SVCombat.h` (`ISVHittable`: how Player and Creatures hurt each other without depending on each other).
- **Player module:** `ASVCharacter` owns the server stats and replicates an owner-only copy for the HUD; every key sends a request that the server checks (rate, reach, aim origin, cost). `ASVPlayerController` builds all key bindings in code. `ASVLootContainer` (loot box, player body, Catalyst drop; contents server-only) and `ASVBank`. The Player module cannot see zones: the game mode fills `FSVPlayerServices` (stability multiplier, zone time, noise, death).
- **Net module:** `ASVGameMode` = accounts (`FSVAccountStore`), login/wake/login death, logout bodies, deaths, respawns, kill credit, Catalyst drops, periodic saves. `USVLootSubsystem` = loot boxes per zone build (secret seed; saved per generation; cleared on collapse); since M5 also chest contents and loose piles (the automatic Anchor Bank is gone).
- **Admin** (server console, or `SVAdmin <cmd>`; target `me`, a character or an account): `sv.Admin.List`, `GrantCharacter <t> [name]`, `SetLives <t> n`, `SetAttribute <t> attr v`, `Give <t> item [n]`, `Kill <t> [collapse]`, `Teleport <t> x y`, `SetStat <t> stat v`, `Info <t>`, `ResetZoneOf <t>`, `Save`; `sv.Loot.Info`. Client console: `SVLogout` (twice to confirm), `SVRespawn`.
- **Log lines tests read:** `SVSpawn`, `SVDeath`, `SVRespawnViolation` (must never appear), `SVLootViolation` (must never appear), `SVBank`, `SVLoot`, `SVProgress`, `SVHit`, `SVCatalystDrop`.
- **Keys:** WASD, mouse, Space, Shift sprint, Ctrl crouch, LMB attack, R reload, E use, Q/F/G abilities, Tab sheet; 1-3 weapons / ability choice / rank up / bank actions depending on what is open, 4 Catalyst, 5 eat, 6 drink, 7 holster.

## Full multiplayer (M4)

- **Core:** `SVPvpRules.h` (Anchor flags, fights, first shots, alignment per kill), `SVGroups.h` (groups of 6, invites, markers), `SVSaveFile.h` (atomic writes: temp file then move; unreadable files moved aside). Alignment numbers: `Data/alignment.json`.
- **Net:** `SVGameModeSocial.cpp` (player hits through `ResolvePlayerHit`, flags, deaths, alignment, groups, markers, social save `<zone save>_social.json`, HUD feed each second).
- **Player:** every bad request goes through `ASVCharacter::Refuse` (`SVRequestRefused: <key> <reason>`). `USVMovementComponent` logs speed hacks (`SVMoveRefused`); detection is switched on in `Config/DefaultGame.ini`.
- **Keys:** T invite the player in front, Y accept, M marker. **Client console:** `SVInvite [name]`, `SVAccept`, `SVLeave`, `SVKick name`, `SVMarker`.
- **Admin:** `sv.Admin.SetAlignment <t> v`, `sv.Pvp.Info`, `sv.Group.Info`, `sv.Admin.Snapshot [tag]`, `sv.Admin.Shutdown [s]`.
- **Log lines tests read:** `SVPvpHit`, `SVPvp`, `SVPlayerKill`, `SVCitizenKill`, `SVPersonKilled`, `SVAlignment`, `SVGroup`, `SVMarker`, `SVRequestRefused`, `SVMoveRefused`, `SVAutosave`, `SVSnap`, `SVShutdown`, `SVBot`.
- **Test harness:** `USVNetCheckSubsystem` modes live in `SVNetCheck*.cpp` (Loop, Pvp, Cheat, Restart, Bot); it is a friend of `ASVCharacter` so the cheat mode can call the server functions directly.

## Building and destruction (M5)

- **Core:** `SVStructure.h` (support graph: ground paths, span, load vs capacity × health), `SVBuildRules.h` (snap, plots, damage permission, structure damage, decay, salvage, sun survival and looks, plot timers, the plot Core and falling apart, explosive rules). Numbers: `Data/building.json`, `Data/sun_damage.json`, `weapons.json` `explosives`.
- **Build module** (new): `USVBuildSubsystem` (server: placement, damage, collapse waves, decay, plots, nav obstacles, save `<zone save>_build.json`), `ASVStructureActor` (replicated pieces and plots per zone, client shapes and debris), `SVBlockHash` (blocking-geometry hash; `-SVBlockHashLog`).
- **World:** `ASVZoneActor` replicates broken generated cells, parks their instances and spawns client debris; `FSVRegionNav::SetZoneObstacles`.
- **Net:** `SVGameModeBuild.cpp` (build/salvage/repair/explosive handlers, Banks and chests as actors for pieces, plot warnings, test admin commands), `ASVCharge`. Chests and loose piles live in `USVLootSubsystem` (sun damage).
- **Keys:** B build mode, mouse wheel piece, R turn (in build mode), LMB place, X salvage, V repair, H move your Core (outline green where it fits; LMB moves it; H again cancels), 8 explosive. The outline colour comes from the server (`ServerCheckPlacement`).
- **Admin:** `sv.Admin.Place <t> <piece> [forward_m] [once]`, `sv.Admin.BuildBox`, `sv.Admin.BuildRing`, `sv.Admin.GoToPlot`, `sv.Admin.FillChests`, `sv.Admin.DropAt`, `sv.Admin.BlastBuilding`, `sv.Admin.BlastSetup`, `sv.Admin.BreakPiece`, `sv.Build.Info`. Banks exist only where built: net checks build one with `sv.Admin.Place me bank 4 once`.
- **Log lines tests read:** `SVBank: built`, `SVBuildBroken`, `SVBuildSalvage`, `SVChestDropped`, `SVLoose`, `SVPlot`, `SVCore`, `SVCoreMoved`, `SVCoreMoveRefused`, `SVExplode`, `SVBlastBody`, `SVBlastSetup`, `SVCharge`, `SVBlockHash`, `SVBuildFrame`, `SVDebrisMax`, `SVBuildBudget`, `SVSunPiles`.
- **Echoes and Cores (owner ruling):** an Echo inside an Anchor (it got there drawn by noise, food or a Fade) goes for the plot's Core unless a player or a living person is within its senses (animals do not count). The hook is `FSVLifeWorld::AnchorCore` (game mode -> `USVBuildSubsystem::NearestAnchorCore`). With no route to a Core, or to prey (not a player) or a noise within sight, it goes straight at it and hits what is in the way (`FSVLifeSim::PushThrough`, through `FSVLifeWorld::AttackStructure`), so bases still fall with no player near. Test: `SolarVoid.Creatures.Life.EchoesAndCores`.
- **Arsenal (M6.3):** weapon `key` and `durability`, item tiers (`tier_durability`, `loot_wear`), and skills (`progression.json` `skills`) are data. Wear lives on `FSVItemStack::Wear` (saved, replicated as `FSVNetItem::Wear/MaxUses`); `FSVGameData::MaxUses` and `IsBroken` decide, and `FSVInventory::FindUsable` prefers an unbroken copy. Skills are `FSVSkillSet` on the character record (`Gain` applies diminishing returns and the anti-grind window; `SolarVoid::SkillRules` turns a skill into an effect). Abilities are in `ASVCharacter::ServerUseAbility` (`AbilityBlink`, `AbilityShove`, `SendPulse`, Farsight in `Tick`/`CalcCamera`/`AddMovementInput`). Net checks must hold their aim a moment before an aimed ability: the aim reaches the server with the moves.
- **Crafting (M6.4):** recipes, repairs and station reach are in `recipes.json`; rules in `SolarVoid::Crafting` (`SVCrafting.h`: `CanCraft`/`Craft`, `CanRepair`/`Repair`, `CanUpgrade`/`UpgradeItem`, each checked again when the job ends). Jobs run on `ASVCharacter` (`ServerCraft`, `ServerRepairItem`, `ServerUpgradeItem`, `FinishCraft`; `NetCraft` and `NetStation` for the HUD). Stations come from `USVBuildSubsystem::StationNear` through `FSVPlayerServices::StationNear`. Special pieces name their crafted `item` in `building.json` (`FSVPieceDef::IsCrafted`, `RepairCost`); salvage gives the item back at `crafted_salvage_min_health`. Weapon condition is `FSVItemStack::Repairs/Reinforced/Honed`; use `FSVInventory::AddStack` (not `Add`) whenever a whole stack moves, so condition travels with it. Rare drops are `echoes.json` `rare_drops` (`FSVEchoData::RareDropFor`). Every piece kind with its own look (`VisualOf` in `SVStructureActor.cpp`) needs a visual of that name, or it gets no collision on the server.
- **Zone types (M6.2):** per-type character is data: the `features` block in `zones.json` (`vehicle_share`, `fields`, `tanks`, `perimeter_fence`), placed in `FSVZoneGenerator` `BuildProps` with its own random stream (`PropSeed ^ 0xFEA7`), so it never shifts the rest of the layout. Bump `FSVZoneGenerator::Version` whenever generator output changes. Tests: `SolarVoid.World.Generator.AllTypes` (60 seeds per type, budgets, features only where asked for).
- **Echo stages 4-6 (M6.1):** behaviour comes from per-stage flags in `echoes.json` (`breaks_walls`, `commands`, `razes`, `structure_multiplier`, `life_drop_chance`). The per-zone Warden and Apex limits are enforced in `FSVLifeSim::UpdateStage` (`CapForHome`, counts recounted once a real second in `RecountHomeBosses`, which also gathers the commanding Echoes). The Apex finds buildings through `FSVLifeWorld::NearestStructure` (game mode -> `USVBuildSubsystem::FindStructureNear`). A spare life is never carried: `ASVCharacter::ServerInteract` takes kind-`life` stacks out of a drop through `FSVPlayerServices::GainLife` before moving the rest. Test: `SolarVoid.Creatures.Life.EchoStages4To6`.
- A character's copy on another client is not relevant from another zone: net checks follow structures (always relevant), not other players, across zones.

## Gotchas

- Keep the zone ground (`ASVZoneActor` root, terrain, shape ISMs) **Static**. A Movable floor is a moving base to the engine. It then sends characters' places relative to it, and other players appeared 10-20 m off on clients (the M4/M5 "A chases a B that isn't there" desync; also the "InstancedStaticMeshComponent NOT Supported" warnings). `USVMovementComponent` also keeps remote players' copies from being pushed by a character (`SVProxyPush`, verbose), and puts a still copy back where the server has it when it sits more than `player.json` `remote_bodies.drift_cm` away (`SVProxySnap`). Copies still end up whole metres off in every net test for a reason not yet found; without the snap, the restart test's A chased a ghost.
- Incremental garbage collection is on (`Config/DefaultEngine.ini` `[ConsoleVariables]`, experimental in 5.8). It needs every UPROPERTY object pointer to be a `TObjectPtr`. `SVHitch`'s GC time is now start to finish across frames, not one pause.
- A UENUM sent in an RPC is packed into just enough bits for its values: an out-of-range value arrives as a different valid one. Plain `enum class : uint8` arrives whole.

- Never pass `-NoShaderCompile` to the headless editor: it crashes on its first frame ("Null assigned to TNotNull").
- PowerShell 5.1 `Start-Process -ArgumentList` does not quote array items with spaces; quote them yourself (see `RunTests.ps1`).
- PowerShell 5.1: `.Count` of a single `[pscustomobject]` is `$null`; wrap pipelines in `@(...)` before counting.
- `FParse::Value` stops at commas unless you pass `bShouldStopOnSeparator = false` (e.g. `-SVSpawnZone=2,2`).
- `EditorToolset` logs harmless Python `AttributeError` tracebacks in `-server`/`-game` runs.
- Headless editor runs: ExecCmds separator is a comma; use `QUIT_EDITOR` to exit (plain `quit` only in `-game`).
- `OnZoneBuilt` fires before the zone's collision exists (`ASVZoneActor::HasWorld()` is still false): use the layout, not traces, when placing things then (`FindGroundNear(..., false)`).
- The MCP server (`unreal`, http://127.0.0.1:8000/mcp) runs only while the editor is open (`Config/DefaultEditorPerProjectUserSettings.ini`).
