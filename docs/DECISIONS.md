# Decisions

Choices made while building Solar Void that `GAME_SPEC.md` leaves open, with the reason for each.
Newest milestone first. "Owner" means the project owner decided it.

## Milestone 6: Content and full systems (started 2026-12-31)

### Plan (owner approved)
Split into parts, each with its own tests, report and commit: M6.1 Echo Stages 4-6; M6.2 all zone types; M6.3 weapons,
items, abilities and skills; M6.4 crafting; M6.5 vehicles and the drone; M6.6 survivor NPCs; M6.7 1,000 m zones;
M6.8 art and audio hookups (final art and sound come from the artist; placeholders and `visuals.json` IDs only).

### Owner rulings
- **Survivors** (the 5% who resist the sun, spec 5.6) are NPCs immune like players.
  - Nothing tells them apart from people who will turn, except that they never turn.
  - They need no Catalyst unless recruited. They try to survive: they gather items like a player and kill Echoes.
  - They never level up or gain powers from damage or accuracy: every stat counts as 1.
  - A player can recruit one. Catalyst can then be put into them to raise their stats, and the player controls
    which weapons they carry and what they do in the base.
  - Later: run shops, farm, defend or repair the base.
  - **Recruiting** (owner, 2026-12-31): a player can talk to any unturned person and ask them to join the base. Asking
    someone who will turn is a risk: when that person turns into an Echo, it simply attacks.
  - **Inventory and trade:** every NPC finds items and has an inventory like a player. Trading is bartering, except
    with your own recruits inside the Anchor.
- **1,000 m zones (owner, at the start of M6.7):**
  - Content: a settlement (town, city, industrial or military site) stays a dense cluster near the middle of the zone, scaled up from the 256 m counts, with roads out to the border crossings and countryside around it (fields, trees, scattered farmhouses and loot).
  - Tests: 256 m stays the development and test default; a separate 1,000 m regression run checks generation, borders, swap hitches, memory and a client playing. Production uses 1,000 m.
  - Streaming: zone layouts (data) stay for every open zone, so timers, the life sim and pathing work everywhere; zone actors (meshes, collision) are built only near players.
- **Art and audio hookups (owner, at the start of M6.8):**
  - Placeholder sounds are tones and noise bursts generated at runtime from `visuals.json` (pitch, length, waveform), each
    sound ID different, so every Echo stage can be told apart by ear. Real assets replace them by path, with no code change.
  - Hooks now for the spec list: Echo stages 1-6 (idle, alert, attack), weapon fire and hits, explosions, building collapse
    (sound and dust), vehicle engines, PvP turning on, the Fade dulling ambient sound, muzzle flashes.
  - Sound subtitles are on by default and can be turned off.
- **Vehicles:** one car and one motorbike for now.
- **Crafting:** start with common recipes, including building items for use in an Anchor.
- **Crafting rulings (owner, at the start of M6.4):**
  - Walls, floors, roofs and other structural pieces keep their raw-material costs when placed. Special pieces (Chest,
    Bank, Core, Workbench, Workshop) are crafted into an item first, and placing one uses up that item.
  - Crafting levels: by hand anywhere; the Workbench and Workshop are pieces built on your own plot in an Anchor, and
    their recipes need you within reach of one.
  - Repair: at a Workbench, pay materials to restore a weapon fully; each repair lowers its maximum uses by 10%, so
    weapons wear out for good in the end.
  - Echoes also drop rare items besides Catalyst. They are used on weapons to upgrade them or improve their durability.
  - Crafting takes a short time per recipe (data, faster with the Crafting skill). Moving, attacking or being hurt
    cancels it with nothing lost. One craft at a time.
- **Survivor rulings (owner, at the start of M6.6):**
  - Recruits go to the recruiter's plot in the Anchor and stay there, fighting Echoes that come near. The player can tell
    one to follow as a companion and send them home again.
  - Barter uses item values: every item has a value; a person accepts if what is offered is worth at least what is
    taken, plus a margin, and things they need count for more.
  - Survivors run at three levels, like the Echoes: near players, full actors with normal animation and interaction;
    farther, a light simulation; far away with no players around, only checked for what they were expected to do and
    how much of it they could finish, then updated.
  - Joining is a chance by alignment (Trusted almost always, Neutral sometimes, Hostile never); no cap on recruits.
- **Vehicle and drone rulings (owner, at the start of M6.5):**
  - Driving is our own arcade model in C++ (not the engine's Chaos Vehicles plugin), so it works with placeholder shapes.
  - Cars and motorbikes stand around in the numbers a normal town would have. Basic cars are like paper against Echoes
    of stage 2 and up. Stronger cars exist but are rare.
  - Players can craft plates and fit them to the outside of any car: more defence, less speed.
  - A car seats 4 and a motorbike 2.
  - Fuel: fuel cans are common but usually empty at gas stations; full or half-full cans are rare, found elsewhere or in
    cars. Gas stations can refuel vehicles using a pump item, which is common at gas stations.
  - The drone is a Workshop item that recharges.

### M6.1 Echo Stages 4-6: my choices ([ASSUMPTION] where marked)
- `echoes.json` `max_stage_enabled` is 6. Each stage now says how it behaves (`structure_multiplier`, `breaks_walls`,
  `commands`, `razes`, `life_drop_chance`), and `stage_behaviour` holds the shared numbers.
- **Per-zone limits (spec 5.3):** at most `max_wardens_per_zone` (3) Wardens and `max_apex_per_zone` (1) Apex
  whose home is a zone (the same zone and generation) and that have not escaped it. An Echo that would grow past a
  full limit waits at the highest stage still open and keeps its Biomass; it grows on when a place frees up. Escaped
  Echoes are not counted and not held.
- **Brutes and up break walls:** for a Core, a building target, or prey, a noise or a player within sight, they go
  straight through when there is no route, when the route stops short of the goal, or when it is longer than
  `detour_factor` (2) x the straight line. Unlike stages 1-3 this includes players.
- **Structure damage:** stage damage x `structure_multiplier`: 1 for stages 1-3, 4 for Brute and Warden, 10 for the
  Apex. [ASSUMPTION]
- **Wardens command (and the Apex):** a lower-stage Echo within `command_radius_m` (40 m) of one that is hunting takes
  up the same prey or player, and so does not shy away from it. [ASSUMPTION: radius]
- **The Apex razes:** with nothing else to do (no prey, noise, food or Fade to leave), it goes for the nearest
  building within `raze_search_m` (60 m), generated or built, and breaks it. [ASSUMPTION: radius]
- **Spare life (spec 6.3):** an Apex killed outside its home zone drops a spare life with 1% chance, in the Catalyst
  drop. Taking it adds a life on the spot, up to `progression.json` `lives_max_remaining` (99). At the maximum it is
  refused and stays in the drop for someone else. It never goes into an inventory, bank or trade. The loot tables
  are checked so it can never appear in them, as with Catalyst.
- **Heavy rifle (spec 8.1):** damage 120, 1 shot/s, 250 m noise. Magazine 5, reload 4 s, range 400 m and its own
  rounds are [ASSUMPTION]s. Only in the `very_high` (rare) and `extreme` loot tables. Note: by the spec's numbers the
  rifle (35 x 8/s) does more damage per second than the heavy rifle (120 x 1/s). The heavy rifle needs about a third
  of the rounds (Brute 8 against 25, Apex 150 against 515) but takes longer. The numbers are as specified.

### M6.2 All zone types: my choices ([ASSUMPTION] where marked)

- **Which zones changed type** (`zone_profiles.json`): City (1, 1), Rural (2, 1) and (4, 3), Military (4, 4). The zones
  the net tests stand in keep their types: Anchor (2, 2), (0, 2), (1, 2), (0, 4) and Industrial (3, 2). A saved zone
  whose type no longer matches starts fresh at generation 1 (`FSVRegionLifecycle::Init`), so old saves load.
- **Type character** comes from an optional `features` block per type in `zones.json` [ASSUMPTION, every number]:
  - Rural: walk-over crop fields (3-6 per zone, 10-22 m), and 70% of props are vehicles.
  - Industrial: blocking fuel tanks (2-5, 5 m wide, 7 m tall).
  - Military: a perimeter fence 36 m in from the edge, 2.6 m tall. It has an 8 m gate every 48 m and opens where
    roads, water or buildings cross it. 60% of props are vehicles.
  - City: 50% vehicles.
  - Tower heights, density and loot tiers were already in `zones.json` from M1 and are unchanged.
- **Industrial loot** has its own table (`industrial`): the high tier, weighted to building materials (spec 3.2
  "crafting materials"). Fuel waits for vehicles (M6.5).
- **Generator version 2.** Props changed, so a saved zone from version 1 moves to its next generation rather than
  rebuild differently from what clients were sent.
- **Deterministic test:** a different secret seed may settle on a different attempt (the loot of attempt 0 could not be
  placed reachably), so the test now compares the same attempt under both seeds. Clients replay the server's attempt.
- **Budget test fixed** (KNOWN_ISSUES #3):
  - Profiling showed 67% of travel time in `Think`, mostly in the "is a larger Echo near?" scans (keep-away, follow).
    These visited every record in a 64 m square for each Echo.
  - Each 32 m bucket now keeps the highest Echo stage in it (`TopStage`). It is raised whenever an Echo enters a bucket
    or grows, and rebuilt exactly once a second, so it is never too low. The scans skip buckets with nothing larger.
  - The mean went from 2.04-2.22 ms to 1.47-1.68 ms.
- **City cost in game** (`Scripts\RunTourTest.ps1`):
  - Generating a City takes 5-9 ms, and building it on the client 38-39 ms in total, spread over frames (longest step 6.1 ms).
  - A City collapse and rebuild matched on the client. No frame with a zone swap went over 50 ms (worst 32.6 ms, server).

### M6.3 Weapons, tiers and durability, abilities, skills: my choices ([ASSUMPTION] where marked)

- **New weapons** (`weapons.json`, spec 8 numbers for damage, rate and noise):
  - Bow: 70 damage, 0.7/s, 10 m noise, no magazine. It draws one `arrow` per shot and trains Firearms. [ASSUMPTION] range 80 m, spread 0.4 deg.
  - Pistol: 25 damage, 4/s, 200 m noise. [ASSUMPTION] magazine 12, reload 1.8 s, range 120 m, spread 1 deg.
  - Shotgun: 9 x 12 pellets, 1.2/s, 200 m noise. [ASSUMPTION] magazine 6, reload 3.2 s, range 35 m, spread 7 deg.
    Pellets that hit one target count as one hit of their sum, so a volley gives one hit marker, one skill gain and one
    stagger check.
  - New ammo items: `arrow` (stack 30), `pistol_ammo` (100), `shotgun_shells` (40). All six items are in every loot table.
- **Weapon keys** [ASSUMPTION]: 1 melee (knife, heavy melee), 2 sidearm (bow, pistol, shotgun), 3 rifles. Pressing a key
  again cycles through the carried weapons with that key. The key is `key` in `weapons.json`.
- **Tiers and durability** [ASSUMPTION, every number]:
  - Uses before a weapon breaks = `durability` (per weapon) x the tier multiplier (`tier_durability` in `items.json`):
    scrap 0.5, common 1, military 2, prototype 4.
  - Base uses: knife 600, heavy melee 400, bow 400, pistol 800, shotgun 400, rifle 1200, heavy rifle 300.
  - One use = one swing that connects or not, or one shot. A broken weapon stays in the inventory (for repair in M6.4)
    but cannot attack ("Your pistol is broken"); a usable copy is preferred when one is carried.
  - Loot weapons come worn: 0-60% of their uses (`loot_wear`), never broken.
  - Wear is saved with the item (account save version 3; version 2 saves still load).
- **Skills** (spec 7.4; numbers in the `skills` block of `progression.json`) [ASSUMPTION, every number]:
  - 0-100 each. Gains only from Echoes (not from animals or other players), building, crafting, healing, searching
    and driving. Crafting and driving gains are wired when those systems arrive (M6.4, M6.5).
  - A gain is `base x (1 - skill/100)`, so it slows towards the top.
  - Anti-grind: the same action on the same thing (one Echo, one aim cell for building) within 10 minutes is worth
    0.85x the last time, down to a floor of 0.1x.
  - Effects scale with EffectiveSkill = Skill x (1 + 0.01 x Level) (spec 7.2), capped at 100:
    - Firearms: up to 40% less spread, 25% faster reload.
    - Melee: up to 25% more damage, 30% less stamina per swing.
    - Stealth: up to 40% less noise.
    - Medicine: up to 50% more healing (Mend).
    - Scavenging: a box's first search (by anyone) has up to a 30% chance of one more roll from its table. Each player's
      first search of a box trains Scavenging.
    - Building: up to 20% off building costs, rounded up, never below 1. Data validation keeps it from going below
      what salvage returns (no build-and-salvage loop).
  - Boxes restored from a save give no extra roll.
- **Abilities** (spec 7.3 costs and cooldowns) [ASSUMPTION, every effect number]:
  - Blink: 12 m forward, stopped by walls and pawns; power scales its duration (0), so its reach never grows. A Blink
    with no room costs nothing.
  - Brace: 60% less damage taken for 5 s; power scales strength but it never passes `max_damage_reduction` (80%).
  - Pulse: marks Echoes within 60 m on the user's HUD, refreshed every 1 s for 6 s (power scales the duration).
  - Shove: a 70 deg cone, 4 m, launch at 9 m/s, 0.8 s stagger. It counts as a 1-damage Ability hit (so Echoes notice
    who did it). Players are shoved only where a hit on them would count (spec 10.1).
  - Overclock: 40% faster attacks and reloads for 8 s.
  - Farsight: the view leaves the body for 10 s, moving at 8 m/s up to 30 m away and not through walls. The body stands
    still and cannot attack meanwhile. Not while falling.
- **Test-only admin:** `sv.Admin.GrantAbility`, `sv.Admin.SetSkill`, `sv.Admin.SetWear`, `sv.Admin.Hurt`, `sv.Admin.GoToLoot`.
- **Tests:**
  - Unit: `SolarVoid.Core.M6.WeaponsTiersDurability`, `SolarVoid.Core.M6.Skills`, `SolarVoid.Core.M6.AbilitiesAndSaves`.
  - Net: `Scripts\RunArsenalTest.ps1`.

### M6.4 Crafting: my choices ([ASSUMPTION] where marked)

The owner's rulings for this part are listed under "Crafting rulings" in the M6 section above.
- **Recipes** (`Data/recipes.json`) [ASSUMPTION, every recipe, cost and time]:
  - By hand: arrows (10 for 3 wood), knife, Workbench (12 wood, 2 steel).
  - At a Workbench: bow, heavy melee, Chest, pistol rounds, shotgun shells, Workshop (20 steel, 10 concrete, 4 parts).
  - At a Workshop: pistol, shotgun, rifle rounds, explosive charge, Core (the old Core cost), Bank (the old Bank cost).
  - Rifles, the heavy rifle and heavy rounds are military: found, never crafted.
  - A Workshop also does Workbench work.
  - Times are 4-20 real seconds, shortened by the Crafting skill (up to 40% at 100). One job at a time.
  - Moving 0.5 m, attacking, being hurt or dying cancels a job. The inputs are taken only when it finishes, so a
    cancelled job costs nothing. Every check runs again at the end.
- **Stations** [ASSUMPTION]:
  - A station counts within 4 m, only on a plot you own. Group members cannot use your stations yet.
  - Like the Core, stations go only on your own plot in an Anchor.
- **Special pieces** (Chest, Bank, Core, Workbench, Workshop):
  - Each costs one crafted item, which placing uses up.
  - Salvaging one with at least half its health gives the item back; below that, nothing [ASSUMPTION].
  - Repairing one costs materials (`repair_cost`, the old raw cost), never the item.
  - Item weights [ASSUMPTION]: Workbench 8 kg, Workshop 15, Chest 5, Bank 20, Core 15. With 30 kg of carry, a Bank or Core
    leaves little room for anything else.
- **Repair** (owner ruling: materials, wears out):
  - At a Workbench, a full repair costs `repairs[item]` (for example, a bow costs 3 wood and a pistol 2 steel and 1 part)
    [ASSUMPTION] and takes 5 s.
  - Each repair lowers maximum uses by 10% of the base, linearly. After 9 repairs it cannot be repaired again: "worn out
    for good".
  - A weapon that is not worn cannot be repaired.
- **Rare Echo drops** (owner ruling) [ASSUMPTION, every number]:
  - **Echo shard**: +10% damage per level, up to 3 levels.
  - **Echo sinew**: +25% of base uses per level, up to 4 levels.
  - Either is used on a weapon at a Workbench and takes 4 s.
  - Chance a kill drops one, by stage: 2%, 5%, 12%, 30%, 70%, 100% (Apex). Sinew is twice as likely as shard.
  - They drop into the same pile as the Catalyst.
- **Weapon condition** (repairs, durability levels, damage levels) is saved with the item and travels with it through
  banks, chests, bodies and drops. Old saves without it load as zero.
- **Keys:** C opens the crafting panel. The mouse wheel picks an entry and left mouse starts it. The panel lists every
  recipe, then a repair line per worn weapon, then an upgrade line per weapon for each upgrade item carried. Entries that
  can be done now are green; the others are grey with the reason. A bar shows the job's progress.
- **Test-only:** `sv.Echo.RareDropChance` (forces the rare drop chance; -1 uses the data).
- **Fixed on the way:** the Workbench and Workshop had no placeholder look, so the dedicated server gave them no collision
  (they could not be aimed at or salvaged). Validation now checks that every piece has its visual.
- **Tests:**
  - Unit: `SolarVoid.Core.M6.Crafting`, `.CraftedPieces`, `.RepairAndUpgrades`, `.ConditionSaves`.
  - Net: `Scripts\RunCraftTest.ps1`.

### M6.8 art and audio hookups: my choices ([ASSUMPTION] where marked)

The owner's rulings are under "Art and audio hookups" in the M6 section above. Everything below is in `Data/visuals.json`
(`audio`, `sounds`, `effects`, `cues`); `ART_NEEDED.md` lists every sound and effect for the artist.

- **One gameplay event = one cue:** a cue names a sound, an effect and a subtitle. Code sends cue ids only, so the artist
  can split a sound into several, add an effect or retime a subtitle without touching code.
- **Who hears what:**
  - The server sends a cue only to players whose view is within the sound's `radius_m` (+10 m), unreliably: it is
    cosmetic, and a lost gunshot sound is better than a queue of late ones.
  - Clients play what they already see in replicated state themselves, with no traffic: Echo calls (from the mind the
    server already sends), collapse dust, falling rubble, engines and the Fade.
  - A client drops any cue with a sound that is out of earshot: not played, counted or subtitled. A subtitle must only
    report what the player could have heard.
- **Echo calls** [ASSUMPTION]: an idle Echo calls every 6-14 s (random per Echo, so a pack does not call in step); a cry
  when it starts hunting, at most one per 6 s (its mind flickers between hunting and searching); one when it attacks.
  Later stages are lower, heavier and carry farther (40 m for a Faint to 120 m for an Apex, so any stage from 2 up is
  heard at the spec's 50 m).
- **Placeholder tones** [ASSUMPTION on the sound design]: a different waveform family per stage (sine, square, saw,
  noise, saw, square, each lower), rising for alerts, falling for attacks. Noise uses a fixed seed from the id, so every
  machine hears the same placeholder.
- **Crowds of the same sound:** `min_gap_s` per cue: rubble at most every 0.4 s, explosions every 0.15 s (a two-pass
  building blast set off 24 charges at once).
- **The Fade:** the ambient bed (filtered noise) drops from 0.6 to 0.15 and is muffled down to 600 Hz at full depth.
  Depth is the Fade's progress in this zone, or 40% of a neighbour's: the same depth that drains the colour
  (`FadeDepthAt`). The HUD countdown remains the non-colour signal.
- **Subtitles:** on by default (owner), at most 4 at a time, 4 s each, bottom centre, with a direction relative to where
  the player faces. Melee swings and hits have no subtitle (too frequent to be useful).
- **Effects:** a burst of engine basic shapes per effect id, one pooled ISM per effect, with expired shapes parked and
  reused (removing instances costs more than moving them). No lights or particles until the artist's effects.
- **PvP on:** the alarm goes only to the two players in the fight (GAME_SPEC 10.1), alongside the existing urgent alert.
- **Tests:** unit tests `SolarVoid.Core.M6.CuesInData`, `CueValidation`, `PlaceholderTones`, the subtitle direction in
  `SolarVoid.UI.HudText`, and the collapse cue in `SolarVoid.World.RubbleSameWithAndWithoutAnimation`; `RunCueTest.ps1`
  end to end, with a muted audio device so real playback is checked (31 sounds started, 0 refused); `RunNetTest.ps1
  -Pvp` requires the PvP alarm on both fighters.
### M6.7 1,000 m zones: my choices ([ASSUMPTION] where marked)

The owner's rulings are under "1,000 m zones" in the M6 section above. Numbers are in `Data/zones.json`
(`generation.large_zones`, `generation.streaming`, each type's `outskirts`) and `Data/echoes.json` (`simulation`).
- **Layout** [ASSUMPTION]:
  - Counts of buildings, props, loot and people scale with area, (size / 256 m)². The settlement is a central square up
    to 480 m across; the rest is countryside. 70% of the people live in the settlement.
  - Outskirts per km² by type (farmhouses / trees / fields / loot boxes / props): wilderness 4/1200/0/12/4, rural
    10/250/8/14/8, town 6/200/4/10/6, city 3/120/1/10/8, industrial 3/150/2/10/10, military 0/250/0/8/6.
  - At 256 m nothing changes: a unit test pins the 25 zone hashes. So the generator version stays 3, and saved 256 m
    zones are not rebuilt.
- **Streaming** [ASSUMPTION]:
  - Shapes are built within 600 m of a player's body (measured to the zone's edge). They are dropped past 800 m after
    10 s; a player is then in range of 1-4 zones at 1,000 m.
  - Spawn points and sleeping bodies ask for the area around them for 30 s, so a player never wakes above nothing.
    A player arriving in a zone without shapes (spawn, teleport) gets it built at once: about 1.2 s, a loading pause.
  - Clients keep every zone's layout (not measured separately; the client used 2.8 GB in all). A 20×20 Region may need
    layouts fetched on demand; not done yet.
  - Far zones show nothing: there is no distant view yet (GAME_SPEC does not ask for one; art pass).
- **Frame budget** (GAME_SPEC 11.5, 50 ms):
  - Ground is built in tiles of 32 cells.
  - Colliding shapes of one look are split into components of at most 400. No more than 400 collision bodies are made
    or removed in a frame: the physics scene pays for each in its next tick, outside the timed step.
  - On the server, a zone's coarse nav is rebuilt 12 rows a frame, and loot boxes (8) and vehicles (4) are spawned a few
    a frame. A save first finishes anything still queued.
  - The hitch metric leaves out start-up and loading pauses [ASSUMPTION]: an urgent build, a player joining, appearing
    or teleporting more than 100 m, and the two frames after. These frames are still logged ("not counted").
- **Life sim at 1,000 m** [ASSUMPTION]: about 7,000 records in a 5×5 Region, against about 450 at 256 m.
  - Travel updates stop after 3 ms a frame (the 200-a-frame cap stays).
  - At most 150 people, animals and Echoes have an actor at once, nearest first (max_full 200 still applies within it).
  - At most 6 actors are spawned and 24 removed per level pass.
  - The periodic life save copies the sim and builds and writes the file on a background thread. The save on shutdown
    waits for it and writes directly.
  - "turned into Echo" lines are Verbose unless a player saw it: a night turns hundreds at once.
- **Saves** [ASSUMPTION]: the loot and vehicle autosaves skip a turn while a zone's loot boxes or vehicles are still
  queued to spawn (forcing the queue into one frame cost up to 290 ms), and write their files in the background. The
  save on shutdown and admin saves finish the queue and write directly.
- **Fixed on the way:** the server now places a player-built piece at its position rounded to 0.1 cm, as clients
  receive it. Before, a piece within 0.05 cm of a half centimetre now and then sat 1 cm apart on the server and clients,
  and the build test's blocking-geometry hash failed.
- **Measured** (5×5 Region of 1,000 m zones, server and client on one PC): server memory 2.75 GB (4.4 GB with every zone
  built); longest counted swap frame 35-47 ms on the server and 27-31 ms on the client.
- **Admin:** `sv.Admin.GoToCrossing`, `sv.Admin.Probe` (the server's view of a body).
- **Tests:**
  - Unit: `SolarVoid.World.Generator.LargeZones`, `.BordersLargeZones`, `.ReferenceSizeUnchanged`.
  - Net: `Scripts\RunLargeZoneTest.ps1`.

### M6.6 Survivors: my choices ([ASSUMPTION] where marked)

The owner's rulings for this part are listed under "Survivor rulings" in the M6 section above. Every number is in
`Data/survivors.json` (and the `person_pockets` table in `Data/loot_tables.json`).
- **Who they are:**
  - Every unturned person now has a made-up name (two or three syllables from `name_syllables`) and 1-2 things in their
    pockets.
  - Survivors are the people who resist the sun (`resist_share`, 5%). They carry a name label over their head.
  - Only survivors gather, and only survivors join [ASSUMPTION]. Anyone else would slowly turn at the player's base, and
    if ordinary people gathered too, every loot box near a town would be empty within the hour.
- **Three levels** (owner ruling): the same Think and Resolve run at every level, as for the Echoes.
  - Full and Reduced: a real actor walks, closes in and hits, one blow at a time.
  - Travel logic (no player near): the fight is settled in one go over the time since the last update. Each side deals
    its damage per second until one drops or the time runs out, and a gun only fires as long as its rounds last.
  - Gathering works the same way: walk to the box, take what fits.
- **Fighting** [ASSUMPTION]:
  - A person fights with the best weapon they carry (most damage per second; a gun needs rounds). People's weapons do
    not wear out, and Echo armour counts against them as it does against players.
  - A stranger fights Echoes up to stage 2 and runs from bigger ones. A recruit stands up to stage 3. Nobody stands
    against a Brute.
  - An armed person is not eaten on the spot: they have health (50) and fight back. An unarmed person is still eaten at
    once, as before M6.6.
- **Gathering** [ASSUMPTION]:
  - A survivor looks for loot boxes and loose items within 60 m of home (never chests, banks or bodies) and takes what
    fits: 10 slots, 20 kg.
  - They rest 60 s between trips and stop at 8 stacks.
- **Items when people die** [ASSUMPTION]:
  - Killed or eaten where a player can see it, a person's items are left on the ground.
  - Far from every player, or when they turn, the items are lost. Otherwise a pile would appear for every person turning
    at dawn.
- **Barter** (owner: item values):
  - Every item has a value in `values`. The check is: what the player gives, with anything the person needs counted
    x1.5, must be at least what they take x1.1.
  - "Needs" means: a weapon when they have none, rounds for the gun they carry, food or water they lack.
  - A value of 0 means never traded (the spare life).
  - A player's own recruit hands over anything for free.
  - The panel (E on a person) lists their items and yours. The mouse wheel picks a row and a click adds one to the offer.
    It shows whether they would accept before you send.
- **Joining** (owner: a chance by alignment, no cap):
  - The chance rises in straight lines between the points in `chance_by_alignment`: 0 up to -250, 40% at 0, 90% at
    250, 100% at 1000 [ASSUMPTION for the points].
  - After a refusal, the same player must wait 120 s before asking that person again.
- **Recruits** (owner: go to the base, or follow):
  - A new recruit follows. Keys in the panel:
    - 1: follow, or go to my plot. The plot's Core, else the middle of the player's first plot; you need a plot.
    - 4 and 5: spend 5 Catalyst for +10 health or +10% damage, up to 10 points each [ASSUMPTION].
    - 6: dismiss.
  - You give a recruit weapons by trading; they always use the best one they carry.
  - A follower waits within 4 m of its owner. When the owner is away, it waits where it was left.
  - A home recruit wanders within 8 m of its plot and fights what comes.
  - Name, items, owner, mode, home and training are saved with the life records.
- **Who can be talked to:** anyone not near turning. Someone near turning stares through you and says nothing.

### M6.5 Vehicles and the drone: my choices ([ASSUMPTION] where marked)

The owner's rulings for this part are listed under "Vehicle and drone rulings" in the M6 section above. Every number is in
`Data/vehicles.json`.
- **Driving** (owner: custom arcade):
  - The driver's client drives; the server checks every move. It refuses a move that is too far for the time, that speeds
    up with no fuel, or that passes through a wall, and sends the vehicle back.
  - The driver's client runs the server's wall check itself, so an honest driver is never sent back.
  - Speeds [ASSUMPTION]: car 22 m/s (79 km/h), sturdy car 19, motorbike 26. Reverse is slow.
  - Wheels climb kerbs, low rubble and slopes up to 45 degrees. Anything taller (a crate) is a wall, not a ramp.
  - The view turns with the vehicle.
  - You get out with E, only below 4 m/s (a wreck throws everyone out).
- **Damage** (owner: basic cars are paper against Echoes of stage 2 or more):
  - Hits are multiplied by `echo_by_stage` (Faint 0.4, Walker 4, then 6, 8, 12, 20) [ASSUMPTION], then by (1 - armour).
    A Walker's 14 hit takes about 56 of a car's 300.
  - Bullets do 0.5, melee 0.3 and explosives 2 [ASSUMPTION].
  - Crashing costs 12 per m/s lost above 6 m/s [ASSUMPTION].
  - While a car stands, hits on the people in it land on the car. A motorbike shields nobody.
  - A wreck throws the riders out and hurts each by 15 [ASSUMPTION]. It stays as a wreck: its trunk can still be searched,
    but it cannot be repaired.
- **Running people over** [ASSUMPTION]:
  - At 3 m/s or more, a vehicle deals 5 per m/s to anyone it runs into, at most once a second each.
  - Players follow the PvP rules (the same check as an indirect hit).
  - People and Echoes do not stop a vehicle; walls and other vehicles do.
- **Finding vehicles** (owner: a normal amount for a town; stronger cars rare):
  - Every road vehicle spot the generator makes holds one.
  - Mix [ASSUMPTION]: car 70, motorbike 25, sturdy car 5. Where the military was: 45 / 20 / 35.
  - Found vehicles have 0-35% fuel and 35-100% health [ASSUMPTION].
  - 15% of cars hold a fuel can in the trunk, filled like a can found outside gas stations.
  - Vehicles are saved where they were left, by the zone they stand in. A zone that collapses takes its vehicles with it.
- **Plates** (owner: craft plates for any car; more defence, less speed):
  - Each plate gives +0.12 armour and -7% top speed and acceleration [ASSUMPTION].
  - At most 4 on a car or 6 on a sturdy car. Motorbikes take none.
  - Total armour is capped at 0.8.
  - Crafted at a Workbench from 6 steel [ASSUMPTION]. Fitting one takes 6 s; taking one off takes 4 s and gives it back.
- **Fuel** (owner: fuel cans, gas stations and a hand pump):
  - A fuel can (20 L) is its own stack and remembers its litres.
  - Can fills when found [ASSUMPTION]:
    - At gas stations: 80% empty, 15% quarter full, 5% half full.
    - Elsewhere: 55% empty, 30% half, 15% full.
  - Gas stations [ASSUMPTION]:
    - Every town has one; cities 1-2; rural and industrial zones 0-1.
    - Each holds 150-600 L, drawn down as people pump, and saved.
    - Two loot boxes per station roll from the `fuel_station` table: fuel cans and hand pumps are common there.
  - A hand pump (crafted from 2 steel and 2 wood, or found) is needed at a gas station, both to pump into a vehicle and to
    fill a can.
  - Fuel use [ASSUMPTION]:
    - Car 0.12 L per km, motorbike 0.05, sturdy car 0.2.
    - Idling uses a little.
    - The scarcity is in finding fuel, not in burning it.
- **Repair** [ASSUMPTION]: 4 steel and 1 military part restores 40% of the vehicle's health, in 8 s.
- **Drone** (owner: a Workshop item that recharges):
  - Range 150 m and 3 minutes of flight (GAME_SPEC 8).
  - Crafted at a Workshop from 4 military parts and 3 steel [ASSUMPTION], or very rarely found in the most dangerous zones.
  - Z launches the drone carried with the most charge, or lands the one flying. The pilot's body stands where it was, and
    the HUD warns when the body is hurt.
  - A drone recharges in your inventory, flat to full in 15 minutes [ASSUMPTION].
  - Landing near the body puts the drone back in your hands. Landing farther away (or out of range, or on a flat battery)
    leaves it on the ground to fetch.
  - Health 30. Shot down, it leaves one military part.
  - Noise 20 m [ASSUMPTION].
- **Seats**: car 4, motorbike 2 (owner ruling); the first free seat is taken and seat 0 drives. A driver cannot fight;
  passengers can.

## Milestone 5: Building and destruction (started 2026-12-30)

### Owner rulings
- **Who may damage what in an Anchor:**
  - Echoes can damage anything.
  - A player may damage an **unowned** building in an Anchor (generated buildings, and pieces on plots nobody owns).
  - A building on an **owned** plot can be damaged only by the plot's owner. Group members get no exception.
  - Outside Anchors players may damage anything. This replaces the M4 note "plots cannot be damaged by players".
- **Banks exist only where a player builds one.** The automatic Bank in every Anchor (M3) is removed. A Bank **cannot be built with a roof over it**: it sends items to the Orbital Station, so it needs open sky.
- **The Core** (owner, after the first M5 report): every base (an owned plot) has a single Core block.
  - It is built first, one per plot: nothing but the Claim Marker can be built on a plot without a standing Core.
  - The owner can **move** it around the base: H on the Core starts the move, an outline follows the view (green where it fits, red where not), a click moves it. Nothing happens until a spot passes every placement check; until then the Core stays where it is. It must stay on its plot and keeps its health.
  - If the Core **breaks**, every piece on the plot (Claim Marker, chests and Bank included) loses its full health over `core_fall_apart_hours` (1 h, scaled), so the base falls apart within the hour. Chests drop their contents; banked items are safe.
  - A **new Core built in time** stops it. Pieces keep the damage they took (they can be repaired).
  - Once **nothing is left**, the owner loses the plot at once.
- **Echoes and Cores** (owner, after the second M5 report): once inside an Anchor (drawn there by noise, food or a Fade, never by the Core), every Echo, hungry or not, goes for the nearest base Core, unless a player or a living person is near; they keep it off the Core. Animals do not. "Near" is the larger of the Echo's sight range and food search radius (`echoes.json`).
- **Decisions with no players present** (owner): bases still fall apart, plots still expire and Echoes still attack and wander with nobody around. Plot timers, falling apart, decay and sun damage already ran on a server timer for every zone. New: an Echo without an actor (travel logic) whose goal is walled in walks straight at it as far as the ground is open and hits the structure in the way, as often as its attack rate allows over the time since its last update (GAME_SPEC 5.5 step 6), so its damage rate matches an Echo with an actor. My limit: only a Core, or prey or a noise within sight range, is pressed for like this. A far goal with no route (the route search ran out of nodes) is given up as before, and so is a player with no route to them: pressing for players made Echoes swarm the player in the loop test (83 hits in one run against 2 before) and changed M2-M4 balance. The faster Echo hunting can empty a test region of people and animals, so the loop test brings an Echo over with `sv.Life.BringEcho x y` when its turn requests run out.
- **Remote players seen in the wrong place** (found while testing): on a client, another player's copy could sit 2-23 m from where the server has it, always whole metres along one axis, and stay there, because the server sends nothing new while a body stands still. This is the M4 "A chases a B that isn't there" desync (it failed the restart test 7 of 8 runs). The cause is not found. Fixes: the zone ground (`ASVZoneActor` root, terrain, shape meshes) is Static, so the engine no longer treats it as a moving base (that also ended the "InstancedStaticMeshComponent NOT Supported" network warnings). A remote copy is never pushed out of a character by the engine's overlap handling. A still copy more than `player.json` `remote_bodies.drift_cm` (50) from the server's place is put back (checked every 0.5 s, `SVProxySnap`). After the snap: restart test 5 of 5.
- **Explosives** (owner, replacing the M5 plan's structures-only charge): they **never damage structures in Anchors**, player-built or generated. Outside Anchors they damage buildings as before. They **hurt every living thing** in the radius: players (the one who set it included), Echoes, people and animals.

### Assumptions (approved with the plan)
- Plots are 20 × 20 m on a grid inside Anchor zones, with paths between them (the spec gives no size).
- Sun damage, plot expiry and decay scale with `time_scale` in development, like every other timer.
- Until crafting (M6), pieces cost raw materials directly. Materials come from loot and salvage.
- Anchor structures take 10% of normal damage (spec 9.1 [ASSUMPTION]).

### Interpretations and smaller choices
- **One support model for everything.** Generated buildings and player pieces use the same rules (`SVStructure`, Core): a piece stands if it has a path to the ground; each sideways or hanging step counts against the material's span; load flows down and a piece fails when its load is above capacity × its health fraction, so a damaged base gives way under the floors above. A generated building is one 4 m support cell per material. All numbers are in `building.json`.
- **Collapse in waves, never dropped.** Pieces that lose support are queued and broken `max_breaks_per_wave` (24) at a time every `wave_s` (0.25 s). The queue is never trimmed, so a big collapse takes longer instead of skipping pieces. A collapse makes a noise (`noise_radius_m`).
- **Debris is client-only.** Broken cells and pieces turn into falling chunks without collision on each client, capped at `client_max_debris` (300). Blocking geometry never depends on debris, so it is the same for everyone.
- **Blocking geometry is replicated as facts, not physics.** Generated cells: the server replicates the list of broken cells per zone generation. Player pieces: a fast array of pieces (id, piece, place, quarter turn, health). Each machine rebuilds the shapes from that. `SVBlockHash` hashes the collision shapes so tests can compare machines.
- **Corners:** two player pieces may overlap where the overlap is at most `corner_overlap_cm` (16) thin in two directions. Walls meeting at a corner share a 15 × 15 cm column; without this the second wall at every corner was refused (found by the build test).
- **Explosive charges** (`weapons.json` `explosives`): placed where the player aims within `place_reach_m` (3 m), go off after `fuse_s` (5 s). Damage (300, the spec's number) falls off to half at the edge of the radius, for structures and bodies alike; structures take it times `damage_multipliers.explosive`. The blast is a noise (`noise_m`).
- **Blast and bodies:** walls, buildings and the ground give cover. A body takes the blast only if a straight line from just off the charge's surface reaches its feet, middle or head. Hits on other players go through the PvP rules as area damage: always outside Anchors, inside an Anchor only between two players already fighting (spec 10.1). Hurting yourself is always allowed. Hits count as "explosives" for kill credit and attributes (Perception, spec 8).
- **Core details:** the Core is a 1.2 m steel block, health ×3. It costs 15 steel and 10 concrete (22 kg; the first cost, 40 steel and 20 concrete, weighed 52 kg, over the 30 kg carry limit). It blocks Echo paths like a wall. It can be salvaged only once nothing but the Claim Marker is left. A Core broken on an owned plot starts the fall whatever broke it (Echoes, or the owner); salvage does not. While a base is falling apart the empty-plot timer waits. The fall-apart start time is saved, so it continues after a restart.
- **Move checks** run on the server (the client sends its aim about 5 times a second and the server answers whether it fits), so the green outline is never wrong about the rules. The same check colours the outline of ordinary building.
- **Damage sources:** melee ×1, firearms ×0.5, explosives ×3, Echoes ×4 against structures (all [ASSUMPTION]s in `building.json`).
- **Echoes attack structures only when stuck.** An Echo that is hunting or investigating and has no route goes straight at its goal; if it then moves slower than `echo_stuck_speed_fraction` of its speed for `echo_stuck_s`, it hits the nearest structure toward its goal at its attack rate. So walls hold Echoes back until broken, and Echoes never wreck buildings for no reason.
- **Navigation follows structures.** Grounded walls, chests and Banks block their footprint on the walk grid; broken ground-floor cells of generated buildings are cleared.
- **Chests** hold `slots` (20) stacks. In an Anchor only the plot owner may open a chest on an owned plot. A chest that is broken, salvaged or lost with its plot drops its contents as a loose pile; a collapsing zone takes everything with it.
- **Banks** are built pieces (steel and military parts). The structure supplies the blocking shape; the Bank actor supplies the look and interaction. Banked items belong to the character, not to the Bank, so a destroyed Bank loses nothing.
- **Loose items** (dropped piles) merge within 1 m. Sun damage counts only time in the open: each check traces `roof_check_m` (40 m) up; damage already taken stays. A pile fades at 50% and cracks at 80% of its survival time. Survival = 24 h + 12 h × tier/3 + 12 h × durability (items have no durability yet, so full).
- **Plots:** a Claim Marker claims an unowned plot (one plot per player per server) and costs `claim_cost`. A plot with nothing built on it but the marker starts its timer (`plot_expiry_days` 3, scaled); building anything stops it; emptying it starts it again from zero. Owners are warned at login and when the timer starts. Losing a plot removes everything on it (chests drop their contents).
- **Persistence:** pieces, broken cells, plots and piece health are saved to `<zone save>_build.json` (version 1) and restored only onto the same zone generation. Chest contents and loose piles (with their sun exposure) go in the loot save.
- **Test-only admin commands:** `sv.Admin.Place`, `sv.Admin.BuildBox`, `sv.Admin.BuildRing` (`core` puts the plot's Core in the ring), `sv.Admin.BlastSetup` (lines up a cover wall, another player, an Echo and a person around a charge), `sv.Admin.BreakPiece` (breaks a piece as Echoes would), `sv.Admin.GoToPlot`, `sv.Admin.FillChests`, `sv.Admin.DropAt`, `sv.Admin.BlastBuilding`, `sv.Build.Info`. Admin placement skips reach and plot rules but keeps the world rules (overlap, support, open sky).
- **The Anchor wipe test** lures Echoes with noise and a body, then A leaves for a far zone (B is already gone), so the Echoes at the base have no actors. They must break the Core on their own; the base must fall apart and the plot be lost with no player near.
- **Test fix found with the Core:** the wipe test's Claim Marker used to land on the plot's edge, outside it, so the plot was never owned (the first M5 wipe run passed on an unowned plot). It is now placed inside, and the test fails unless the plot is owned.
- **Incremental garbage collection** (owner approved): the full collection took 60-80 ms about once a minute (since M1) and randomly broke the build test's 50 ms frame budget. `Config/DefaultEngine.ini` now turns on incremental reachability and gather (`gc.AllowIncrementalReachability`, `gc.AllowIncrementalGather`, 3 ms per frame). Experimental in UE 5.8; it needs every UPROPERTY object pointer to be a `TObjectPtr` (true for this project) and no hand-rolled references (none). The `SVHitch` line's garbage collection time is now start-to-finish across frames, not one frame's work.
- **Test data copies:** the Anchor wipe test runs with `anchor_damage_multiplier` 1.0, so Echoes break through to the Core in minutes instead of an hour. The plot and sun test shortens `plot_expiry_days` and the sun hours. Both use the shipped code paths; the shipped numbers are checked by the unit tests.

## Milestone 4: Full multiplayer (2026-12-30)

### Owner rulings
- **No playtest gate** before M4, and the **editor binary stays the dedicated server** (`UnrealEditor-Cmd -server`).
- **Alignment** (owner, replacing the plain "cheater client" item of the plan): every character has an alignment from -1000 to +1000 (`Data/alignment.json`), starting at 0 and gone with the character at final death.
  - Killing Echoes gives a little good alignment by stage: +1/+2/+4/+8/+15/+30, split by damage share like kill credit.
  - Killing a citizen (a person who has not turned yet) costs 50. People can now be hurt and killed (they flee when hurt); animals still cannot.
  - Killing a player costs 100 if the killer shot first in that pair, 0 in self-defence. Only the killing blow counts. "Who shot first" is remembered 10 minutes (scaled) after the last hit between them, never forgotten while a flag or fight between them is still on (found by the net test: scaled to 8 s in development, the memory ran out mid-fight and the defender was charged with murder), and forgotten at either death. In an Anchor, the no-damage hit that flags counts as the first shot.
  - **Hostile victims are free** (owner): killing a player at or below -250 never costs alignment.
  - **Track and show only** (owner): the number is on the character sheet and a Trusted / Neutral / Hostile tag on the name. No other effect yet.
  - Player kills give no attributes.

### Assumptions (approved with the plan)
- A re-attack restarts the flag at the full hour. The flag timer pauses while either player is offline.
- If the hour ends during a fight, PvP stays on until 60 s (scaled) pass without damage between them.
- A hit is "in an Anchor" if either player stands in one. Friendly fire (group members) is on outside Anchors.
- The flag lasts `pvp_flag_seconds` / `time_scale` (50 s in development), like every other duration.
- Plots will not be damageable by other players in Anchors (M5; recorded only).
- A group marker lasts 10 minutes of real time; a new one replaces your old one. Markers are not saved.

### How it is built
- **Rules in Core, tested:** `SVPvpRules.h` (flags, fights, first shots, alignment per kill), `SVGroups.h` (groups of up to 6, invites, markers), `SVSaveFile.h` (atomic saves).
- **Atomic, versioned saves:** every save (accounts, zones, life, loot, social) is written to a temporary file and then moved over the old one, so a killed server always leaves the previous complete save. A file that does not parse is moved aside (`.bad-<time>`) and the server starts that part fresh. Account saves are version 2; version 1 files load with the start alignment.
- **Social save:** flags, first shots and groups go to `<zone save>_social.json`, every `save_interval_seconds` (30 s) with the characters.
- **Server validation:** every refused request is logged `SVRequestRefused: <key> <reason>` through one helper and changes nothing. New checks: no weapon, attack direction, unknown or uncarried items, unusable items, ability slots and choices, objects that are not boxes/bodies/banks, bank op and item, replayed transfer ids. A spoofed aim or marker origin is logged and replaced by the eyes.
- **Speed hacks:** the engine's movement time-discrepancy detection and resolution are on (`Config/DefaultGame.ini`, 5% drift allowance). `USVMovementComponent` logs `SVMoveRefused` when a client's clock runs ahead; the extra time is paid back. Position errors are corrected by the engine's normal server move checks.
- **Name tags** show the character name and alignment tier, refreshed on clients each second.
- **Citizens and Echoes keep no speed from what they stood on.** Characters refuse to be stood on and push anything that lands on them off. A life character pushed off a sprinting player used to keep the player's speed, so it could hop along at 6.5 m/s. The first 2-hour soak caught this: one citizen ran at 6–7 m/s for 3 s against an allowed 3.5. Life characters now have `bImpartBaseVelocityX/Y/Z` off, and the speed audit's warning names the movement mode, what the actor stood on and the nearest player.
- **Admin stat changes refuse a dead character** ("respawn first"). In the first 2-hour soak a bot's heal landed 2 s after its death and showed 100 Health on a corpse. The soak bots also now press Space when dead; before, they waited for a collapse. The soak report fails if any bot stays dead longer than 60 s.
- **Test-only admin commands:** `sv.Admin.Snapshot [tag]` saves everything and logs the saved state as `SVSnap:` lines; `sv.Admin.Shutdown [s]` does that and exits cleanly.

## Milestone 3: Survival and progression (2026-12-30)

### Owner rulings
- **Catalyst comes only from Echoes.** It never appears in loot. Validation rejects any loot table that names it (`only Echoes may drop Catalyst`), and the server logs `SVLootViolation` and removes it if a box ever held some.
- **Loot boxes are a debug stand-in.** Later, loot sits on shelves, in safes, on bodies and in the stores you would expect. Basic tools will be plentiful; guns and military hardware rare. The loot tables already follow this: rifles are the rarest entry everywhere except `extreme`.
- **Hunger and thirst exist but lose nothing while debugging.** `player.json` `hunger_minutes_to_empty_scaled` and `thirst_minutes_to_empty_scaled` are `0`, which means no loss. Food and water still refill them.
- **Approved plan choices:** weapons knife, heavy melee and rifle; abilities Hush, Mend and Timesense; loot boxes only in Fresh zones; no Gameplay Ability System (plain C++ stats with the rules in Core).
- **Time scaling (earlier ruling):** survival durations divide by `time_scale`, so Stability empties in about 100 s in development and a logged-out body stays about 0.83 s. Combat timings are real time: fire rates, cooldowns, ability durations, stamina and Health regeneration.

### Assumptions (spec leaves these open)
- **Health** regenerates 0.2/s, but only up to 30. Mend and other healing can go above that.
- **Maximum Health and Stamina** = base + 1 per Endurance point above the starting 2.
- **Attribute effects** apply per point above the starting value (`progression.json` `attribute_effects`), so a new character has exactly the base numbers.
- **Stability upkeep** rises 3% per level above 1. Resolve lowers it 0.5% per point above 2.
- **Zone multipliers** come from `zones.json`: Anchor 0, Grey 3, Black 20.
- **Moving shot:** a shot counts as moving above 0.5 m/s.
- **Stealth kill:** a knife hit from behind (within 100°) on an Echo that is not hunting the attacker, and not while running. It does ×3 damage.
- **Weak point** is the top 20% of an Echo's capsule (`echoes.json` `weak_point_top_fraction`).
- **Tremor** below 50 Stability = extra aim spread on the server plus a small camera drift on the owner.
- **Ability slots** open at levels 5, 15 and 25. Each offers 3 abilities the character does not have, picked from a seed. Ranks cost 50/150/400/1000 Catalyst.
- **Accounts in development** come from `?SVAccount=name` on the connect URL (the player name if it is missing). They are saved as one JSON file each in `Saved/SolarVoid/Accounts` (`-SVAccountsDir=`), written to a temporary file and then moved. A save that cannot be read is moved aside, never overwritten. One connection per account.
- **First login** creates the account (1 character slot) and its first character, named after the account. `sv.Admin.GrantCharacter` adds a slot and a new character. A player with only memorials left starts it at once.
- **PvP is off in M3** (it comes in M4): player weapons ignore other players. People and animals cannot be hurt yet.
- **Not persisted across a restart:** player bodies, Catalyst drops and the carcasses Echoes eat. Loot boxes are persisted (`<zone save>_loot.json`, per zone generation).
- **Logged-out bodies** stay in the world, asleep, for `logout_body_seconds` (scaled). In an Anchor the body leaves at once. While asleep the body can be hurt but Echoes do not hunt it. If its zone collapses meanwhile, the body is removed and the death happens at the next login (`ResolveLogin`), so it is never counted twice.
- **Respawning is chosen, not automatic.** After a death the body stays down with the death report until the player presses Space or E (or types `SVRespawn`). A collapse death removes the body at once.
- **Respawns go only to Fresh zones of the character's Region** (`FindSpawnPoint(..., bFreshOnly)`), and the player waits (with an estimate) when none is ready. Every respawn is audited (`SVRespawnViolation`). The test option `-SVSpawnZone` is exempt.
- **Dying at 0 remaining** deletes the character with its attributes, abilities, inventory and bank. Its memorial keeps the slot. A normal final death still leaves the carried items on the body.
- **The Bank** is placed in every permanent (Anchor) zone on reachable ground 8 m south of the centre. Player spawns keep 3 m clear of it (`SVBlocksSpawn` tag). Bank use needs the player within reach of a Bank. Each transfer has a request id, and an id is applied at most once.
- **Client requests** (attack, reload, equip, use, interact, ability, bank) go through one per-player limiter (`player.json` `requests`). Attacks also respect the weapon's fire rate with a 15% allowance. The aim origin is replaced by the server's eye position if it is more than 1.2 m away.
- **Kill credit** follows GAME_SPEC 7.1: the damage share, then the method used for each hit, then the method's attribute split. Stage 1 gives nothing to attributes at 20 or more; stage 2 nothing at 40 or more.
- **Catalyst drops** appear where the Echo fell, as a small container anyone can pick up (the stage's `catalyst` count). Anyone can take it, not only the killer.

## Milestone 2: Echoes (2026-12-30)

### Owner rulings
- **The time scale divides every gameplay duration**, here too. Turning time, hunger, feeding and the stage lifecycle all scale. At the development scale of 72, an outdoor person turns in about 17 s by day and about 167 s at night. What stays real time: movement speeds, attack cadence, AI think intervals, the 30 s travel interval and noise memory. Only the durations scale, never how fast things move.
- **Echoes eat ordinary people** (people count as "survivor" prey, 15 Biomass). A person never eats anything before the exact moment of turning, at Exposure 100. Their behaviour changes gradually as Exposure rises (`echoes.json` `people`):
  - normal: flees Echoes within `flee_range_m` and wanders near home;
  - uneasy (from `uneasy_at` 50): wanders further and flees only Echoes that are very close;
  - near turning (from `near_turning_at` 80): drawn to noise, avoids other people, never flees, pauses twitchily.
  On the client a person's colour goes from white to orange as Exposure rises.
- **Buildings do not protect.** There is no indoor rate; everyone uses the outdoor rate (`sun.json` `buildings_shelter: false`). The spec's 50% indoor rate stays in the data for a future ruling.
- **Hunger**:
  - It drains like a player's Stability: full to empty in `hunger.minutes_to_empty_scaled` 30, time-scaled. Feeding refills it at `per_biomass` 8 per Biomass eaten.
  - At 0 an Echo is starving. It does not die, but becomes more aggressive (senses ×1.5).
  - Echoes attack other Echoes only when starving and with no person or animal within `food_search_radius_m`.
  - When two Echoes fight, the higher Biomass wins (GAME_SPEC 5.5). A tie goes to the older one (lower id).
- **Smaller Echoes are wary of larger ones but trail them.** A smaller Echo backs away from a higher-stage Echo within `keep_away_m` 12, unless it is starving. A share of Echoes (`follow_chance` 0.6) follow a larger one at `follow_distance_m` 30.
- **Water under 0.3 m deep can be waded** (spec ASSUMPTION, kept): `movement.max_water_depth_m`.

### Interpretations
- **One record type for people, animals and Echoes** (`FSVLifeRecord` in `FSVLifeSim`, pure C++):
  - a person or animal that turns is removed and a new Echo record takes its place, with a new id;
  - the Echo keeps `OriginId` and `OriginKind`;
  - an origins ledger stores every person and animal that could still be traced, which zone and generation it came from, and is cleared when nothing needs it;
  - `AuditOrigins` checks that every Echo's origin exists in the ledger ("every Echo traces back to a person or animal");
  - no Echo is ever placed directly; people and animals come from the zone's server-only spawn points (M1).
- **Home zone, stage limit and escape:**
  - an Echo's home is the zone where it turned (zone and generation);
  - at home its stage is capped by the home's state (GAME_SPEC 5.3; the Fade counts as Critical);
  - once it stands outside home it has escaped, permanently;
  - `max_stage_enabled` 3 caps everything until Stages 4–6 are built (M6);
  - Biomass keeps accumulating above a cap, so a capped Echo grows the moment its limit lifts.
- **Our own walk grid instead of the engine's navigation mesh** (`FSVRegionNav`, pure C++). Zones are generated at runtime and swap all the time, so a navmesh would be rebuilt constantly. The travel logic also needs the same walkability answer without any world:
  - fine level: the generator's 2 m height grid. A point is walkable if it is reachable on foot and the water there is shallower than 0.3 m;
  - a border point must be walkable in both zones, within 1 m height of each other;
  - the Region's outer edge is closed;
  - coarse level: an 8 m graph, 8 directions, A* plus string-pulling;
  - connected areas are labelled, so an impossible route fails at once instead of searching its whole node budget;
  - actors and travel logic share the grid, so "never crosses water" means the same thing at every level.
- **Simulation levels (GAME_SPEC 5.5):**
  - **Full** (< 150 m of a player): an `ASVLifeCharacter` thinks every 0.5 s with a line-of-sight check for players, at most 200 of them;
  - **Reduced** (< 400 m): the same actor, but movement ticks at 4 Hz and it thinks every 1 s with no sight checks;
  - **Travel** beyond: the record moves along its route by `StageSpeed × 0.5 × elapsed` every 30 s;
  - a 5% margin stops records flickering between levels;
  - changing level copies only the position back; every other field lives in the record. The level-change audit compares origin, home and generation at demotion;
  - a record becomes an actor only once its zone's ground exists. A rebuilt zone's collision is built over a few frames after its people are placed, and an actor spawned in that gap got pushed tens of metres.
- **Audits, counted and logged every minute** (`SVLife ...`); the network test and soak fail on any of them:
  - travel moves are checked against `StageSpeed × 0.5 × elapsed`, plus `speed_tolerance` 15%;
  - actors are checked once a second against their fastest legal speed (flee speed for people);
  - no move may end in deep water.
- **Bodies obey the same rules as records (found in the one-hour soak):**
  - when a fleeing animal or person turns, the body's velocity is cut to the Echo's speed and its speed audit starts again. Before this fix it coasted at 6 m/s as a 2 m/s Echo;
  - the server never steers a body toward deep water. Previously only the travel logic's routes avoided water, and a direct chase could step in;
  - if a crowd shove or momentum still carries a body into deep water, the server puts it back on its last dry spot. Each put-back is logged (`SVLife water pushback`) and counted as `water_pushbacks`, separate from `water_violations`. The passing soak had 0.
- **Turning happens at the exact moment.** Exposure advances in 1 s substeps from the last update. A person due to turn before their next 30 s travel update is updated at that moment instead.
- **Danger with age** is measured by the strongest Echo in the zone: its stage, then its Biomass. It is not a sum over all Echoes, because starving Echoes eat each other into fewer, larger ones.
  - In the automated test, one isolated Town (26 people, no neighbours) grows its strongest Echo from 23 to 32 Biomass over its life, and it never drops. That is not enough food to reach Stage 3 (40 Biomass).
  - In the real Region, Echoes wander in from other zones and rebuilt zones bring new people.
- **Hits on players are counted and logged only** (`SVEchoHit`). Player Health arrives in M3.
- **Player noise:** the server reports each moving player every 0.5 s with the crouch / walk / sprint radius. "Sprint" means faster than 115% of walk speed.
- **Persistence:**
  - records are saved every 30 s next to the zone save (`<zones>_life.json`);
  - ids are sequential 64-bit numbers, kept across restarts so origins still match;
  - on load, records inside a zone that is closed or has a new generation are dropped (collapse deletes everything inside);
  - **time while the server is offline is not simulated.**
- **Placeholder people and Echoes are runtime actors with a capsule from data.** Each stage has its own capsule (`capsule_radius_cm`, `capsule_half_height_cm`), and the mesh is scaled to it (`fit`), so replacing the art never changes gameplay size.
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
- Each border has a **base height**, computed from the border's own seed. Both zones keep every vertex on that edge within Â±7.5 m of the base, so a cliff across the border is at most 15 m.
- Crossings, also chosen from the border seed, are flattened to exactly the base height on both sides. They are snapped to the 2 m grid so both zones flatten the same vertices.
- Crossings keep 40 m clear of zone corners, so a crossing on one edge never disturbs another edge's heights.
- Border base heights vary by at most Â±3 m (`border_base_variation_m`). Where two borders meet at a corner, the allowed ranges always overlap.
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

## Milestone 7: Scale and delivery (started 2027-01-01)

### Owner rulings (start of M7)

- **40 players:** stay at 8 real players for now. Tune for 40 on paper (measure the cost per player at 8 and project it),
  and leave the real 40-player run for a later playtest.
- **Region borders:** shared border zones. Both servers simulate the zones along a region border, and players there see
  both sides; not a loading-screen handoff and not separate worlds.
- **Shared store:** a small local world service that owns an SQLite database (the engine's SQLite plugin); every game
  server talks to it. It can move to PostgreSQL for production without changing the game servers (GAME_SPEC 11.4).
- **Delivery:** package a client, add on-demand content chunks from a local test web server, and run the Pixel
  Streaming trial on this PC's GPU with the cost per player measured. Servers stay the editor in server mode: the
  Launcher engine cannot package a dedicated server (that needs an engine built from source, left for later).

### M7.3 world service: owner rulings (2027-01-01)

- **Scope: everything.** Accounts and characters (with banks), social state, zones, life sim, buildings, loot and
  vehicles all go into the SQLite world service; region state is keyed by region. Servers keep no save files of
  their own when they use the service (file saves stay for tests and development without it).
- **Outage: keep playing and queue.** Players already in keep playing; changes are held in memory and written when
  the service answers again. New logins are refused with a message meanwhile. A server crash during an outage loses
  the changes since the last successful write.
- **Character lock, 60 s.** The server a character is on holds a lock on its account, renewed while it plays. A
  login on another server is refused until logout, or 60 s after the holder stops renewing. M7.4's border handoff
  passes the lock directly.

### M7.4 region borders: the engine proxy prototype, and the owner's ruling (2027-01-01)

- **Prototype:** the engine's experimental `MultiServerReplication` plugin (a proxy the client connects to, joined to
  several game servers; non-primary servers give it a no-pawn controller). Two region servers (A at origin 0,0; B at
  origin 5,0, data copy), a proxy (`net.proxy.Enabled=1`, `-ProxyGameServers=`) running `L_World` with a plain game
  mode, one client. Scripts and logs were scratch and are not kept.
- **Under Iris:** the client joined A through the proxy and built A's 25 zones (all hashes matched); B accepted the
  no-pawn join, its actors started to arrive, then the proxy hit a `check` in Iris's shared object reference cache (the
  proxy's backend connections share one cache, and the same object came from the two servers with different handles;
  Iris allocates handles from a per-server counter). The engine is a Launcher build, so that cannot be patched.
- **Under legacy replication** (the same run with `net.Iris.UseIrisReplication=0`): the proxy failed to read B's
  `SVRegionInfo` (`ReceiveProperties FAILED`), the connections timed out and the client built no zones. Both servers
  name their actors the same (`SVRegionInfo_0`, `SVZoneActor_0`, ...), which is the likely cause (not proven).
- **Owner ruling: our own ghosts.** No engine proxy. Each border zone has one owning server; neighbours exchange
  compact snapshots of the zones along the border over a local server-to-server link and show read-only ghost copies
  to their own players; actions aimed across the border go to the owner. Crossing the line hands the character and its
  account lock to the other server with a fast reconnect (zones are built on the client, so no loading screen).

### M7.4 region borders: how it is built and my choices ([ASSUMPTION] where marked)

- **The cluster** is `Data/regions.json` (optional file): border numbers (`snapshot_hz` 10, `depth_zones` 1,
  `handoff_margin_m` 2, `link_timeout_s` 2, `ghost_timeout_s` 3) and one entry per Region: name, game address, link port,
  origin and zone rows. The entry named like `zone_profiles.json`'s Region may leave out its rows (it uses those).
  Validation: unique names and link ports, no overlap, known and living zone types, an Anchor in each Region.
  Border mode is on only on a server started with `-SVRegion=<an entry>`; every other run (all earlier tests, a lone
  Region) behaves as before. Border mode needs `-SVWorldService=` (handoffs pass the account lock through it).
- **Rules** (`SolarVoid::Border`, Core, unit tested): owner of a zone, neighbours (corners count), the zones one Region
  sends another (its zones within `depth_zones` of the other's), the ghost zones a Region shows, and the handoff test.
  A player is handed over once they stand in a zone another Region owns, at least `handoff_margin_m` past the line
  they crossed (measured only to edges shared with the sender's zones), so walking along the line never bounces them.
- **The link** (`USVBorderSubsystem`, Net): HTTP on localhost at the Region's `link_port`, routes
  `/v1/border/snapshot` and `/v1/border/hit`. [ASSUMPTION] HTTP and JSON as for the world service: simple and
  already proven here; 10 snapshots a second of a few KB each is far below what it carries. A binary link can replace it
  without changing the rest. Only one snapshot per neighbour is in flight at a time (a slow neighbour gets fewer, not
  a queue). A Region only accepts zones and bodies that the border rules say the sender owns.
- **Snapshots** carry, for each sent zone, its public state (seed, generation, attempt, dead-zone result, state,
  layout hash), its Fade timer as seconds left (server clocks differ), and its broken building cells; and every body
  standing in those zones: Echoes, people and animals from the life records (kind, stage, exposure, mind, name, feet
  position, heading) and players (name, feet position, velocity, yaw).
- **Ghost zones** (`USVZoneManagerSubsystem::ServerShowGhostZone`): a zone actor spawned at the zone's origin and
  generated here from the owner's state (its attempt and dead-zone result replayed, no server-only content), so it has
  the same ground and collision; the server logs MATCH when its layout hash equals the owner's. It streams like the
  Region's own zones and is replicated to clients like any zone. It is never simulated, saved or damaged here (a hit on
  its buildings changes nothing; `bGhost`), is kept out of `FindZoneActor` on the server (which now only falls back to
  scanning actors on clients), and appears standing (the owner played its collapse). Fade state and timer and broken
  cells follow the owner's snapshots. [ASSUMPTION] A ghost zone stays as last seen if its owner goes quiet.
- **Ghost bodies** are `ASVLifeCharacter`s in ghost mode (flying, no gravity, no record here), moved each frame
  towards the latest snapshot (closing in about one snapshot interval; a jump over 10 m teleports). A player ghost uses
  the player's size and body and shows the name. Ghost bodies vanish when they leave the snapshots or the neighbour is
  silent for `ghost_timeout_s`. Clients cannot tell a ghost from a local body.
- **Actions across the line:** a hit on a ghost Echo, person or animal goes to the owner (`/v1/border/hit`), which
  applies it to the real record (`ApplyHitToEcho`). [ASSUMPTION] No kill credit, drops or skill gains for the attacker
  across the line yet (the owner has no controller for them); no PvP across the line (a hit on a player ghost is
  dropped and logged, because the owner cannot check the attacker's flags); building damage across the line is not sent
  (ghost buildings ignore hits); no talking, trading or looting across the line. These wait for a decision on how much
  of combat should cross.
- **Handoff:** the server checks its players 10 times a second. One past the margin in a neighbour's zone (and that
  neighbour heard from within `ghost_timeout_s`) is saved where they stand (zone generation from the ghost, Region
  changed to the new one), held still, and their account's lock is passed to the neighbour's server (`/v1/give`, a new
  world-service route; only after the account's save is stored, so the next server reads exactly that). Then the body
  is removed (no sleeping body, nothing saved again here) and the client is sent to the new server's address with its
  account and character; it logs in there through the normal path (the lock is already its) and wakes at the saved spot.
  If the lock cannot be passed (service away, timeout), the player walks on here and it retries after 5 s.
  [ASSUMPTION] Riders stay on their server (vehicles do not cross yet); a player in a vehicle is not handed over.
- **Measured** (RunBorderTest, idle machine): a handoff takes about 0.8 s from crossing the line to being in on the
  other server, with the map already loaded. A rendered client will take longer; M7.5 measures it with the packaged
  client.

### M7.3 world service: how it is built and my choices ([ASSUMPTION] where marked)

- **The service** is the game binary in commandlet mode, `-run=SVWorldService` (module `SolarVoidService`, editor and
  server targets only), owning one SQLite file (`-SVWorldDb=`, default `Saved/SolarVoid/World.db`; WAL journal). HTTP on
  localhost, port `server.json` `world_service.port` (7790). Tables: `docs` (scope, key, revision, body, server, time),
  `history` (the last 5 bodies each document replaced, for recovery by hand), `locks` (name, server, until).
  Routes: `/v1/status`, `/v1/doc` GET/PUT, `/v1/lock`, `/v1/unlock`, `/v1/renew`, `/v1/shutdown`.
- **Documents:** a Region's saves are scope `region/<Region>`, key the old file name (`zones.json`, `zones_life.json`,
  ...); accounts are scope `accounts`, key the lower-case name. A document is stored whole as the JSON the file held, so
  the file format, its versions and migrations did not change. [ASSUMPTION] Whole documents rather than one row per
  record: a Region is saved in 6 documents of at most a few MB; PostgreSQL later takes the same shape.
- **Writes** are checked by rules in `SolarVoid::WorldStore` (`SVWorldStoreRules.h`, unit tested): a locked document
  is written only by its lock's holder; an account write carries the revision it was read at and is refused as
  stale if the stored one moved on (revision 0: must not exist yet). Region writes are guarded by the Region's lock only.
- **Game server side:** `FSVWorldService` (Net module, started from the module's start-up on a dedicated server with
  `-SVWorldService=host:port`, optional `-SVServerId=`; default `<Region>:<port>`). It becomes `SaveFile`'s backend
  (every Region save and read goes through it; `SaveFile::LoadText` for the readers that parse themselves) and the
  account store's. Writes are queued (newest text per document, one request per document at a time) and sent from
  the core ticker; the HTTP answers complete on the HTTP thread.
- **Start-up is strict:** the server waits up to `startup_wait_s` (60 s) for the service, then takes its Region's
  lock or refuses to start (a second server for one Region exits). A start-up read that gets no answer never counts as
  "no save": the server exits, and after such a failure it stores nothing, so an empty Region cannot overwrite a real one.
- **Locks:** renewed every `renew_s` (15 s); they last `lock_s` (60 s). Accounts are locked at PreLogin (refused with
  the holder's name and the seconds left) and kept while the player plays, is logging in (2 minutes) or has a body
  asleep in the world; then released once the last write is stored. The game mode forgets its cached copy of an
  account it no longer holds, so it is never saved again from there. An account whose lock or write was taken by
  another server (`SVWorldConflict`) is kicked. Losing the Region's lock stops the server.
- **Outage:** a write with no answer stays queued and is retried every `retry_s` (2 s); PreLogin refuses new players
  ("The world store is not answering right now") without waiting; players in keep playing. When the service answers
  again the queue is sent. [ASSUMPTION] A service restart gives every lock one more full period
  (`WorldStore::GraceUntil`), so servers cut off during the outage can renew before anyone takes over.
- **Without `-SVWorldService`** nothing changed: saves are files as before (the full regression runs that way).
- **Tests:** `SolarVoid.Core.M7.WorldLocks`, `...WorldServiceData`; `RunRestartTest.ps1 -WorldService` (the three
  restart runs with everything in a fresh database and no files written); `RunWorldServiceTest.ps1`: a second server
  for one Region refused; an account on A refused on B (then A released it 2-3 s after the player left, and it joined
  B); B killed with a player on it: that lock lapsed 54-59 s later and the account joined A; the service stopped under
  a player on A: the player stayed, a new login was refused, writes queued, and on return all 6 Region documents were
  stored and the login joined. No write conflicts.
- **Found on the way:** the engine's HTTP client refuses a GET with a body and asserts on a POST body without a
  Content-Type (both fixed in the client); the zone, life, loot and vehicle loads read their files directly and now go
  through `SaveFile::LoadText`.

### M7.1 baseline (before any tuning)

`RunNetTest.ps1 -Players N -Lag 100 -Minutes 10` with the new `SVLoad` server lines (tick rate, game-thread work per
frame without the idle wait, bytes sent to each player, replicated actors) and `in_kbps` on each bot.

| Players | Busy minute (a town turning): work ms avg / p99 | kbps sent per player avg / max | Replicated actors | Steady (later): work ms avg | kbps avg |
|---|---|---|---|---|---|
| 2 | 10.2 / 25.1 | 210 / 368 | 759 | 3.7 | 23-30 |
| 4 | 13.1 / 30.6 | 268 / 683 | 737 | 5.5 | 73-114 |
| 6 | 19.9 / 32.1 | 316 / 580 | 782 | 5.4 | 20-29 |

- The busy minutes are the honest worst case: a nearby town turns (about 250 new Echoes) and many life actors are near
  the players. Later the population thins out and everything is cheap.
- Straight-line projection to 40 players, busy: about 5 ms + 2.4 ms per player of work = about 100 ms a frame (budget
  33 ms at 30 Hz), and about 26 kbps more per player for each extra player = about 1,200 kbps each (budget 256).
  Steady: about 3 ms + 0.4 ms per player = about 19 ms, within budget.
- What scales with players is replication: every connection is checked against every replicated actor (about 770), and
  characters (players, people, Echoes) update at the engine's default 100 Hz. M7.2 targets exactly that.
- 8 players could not be measured: each editor client commits about 1.8 GB and the server about 1.7 GB; with a 2 GB
  page file, 9 clients ran this PC out of memory (three crashed). The packaged client (M7.5) should be lighter.

### M7.2 tuning for 40 players: my choices

- **Send rates come from data.** Player bodies: `player.json` `net.send_hz` 30, `min_send_hz` 5. People, animals and
  Echoes: `echoes.json` `simulation.send_hz_full` 10 (full level), `send_hz_reduced` 3, `send_hz_min` 1. Characters
  were at the engine default of 100 per second; clients already smooth movement between updates.
  `net.UseAdaptiveNetUpdateFrequency=1` lets an unchanged actor drop towards its floor.
- **Iris replication is on** (`net.Iris.UseIrisReplication=1`, plugin enabled, `SetupIrisSupport` in the five game
  modules that replicate; `net.SubObjects.DefaultUseSubObjectReplicationList=1`, which Iris needs). Reasons: its
  built-in spatial filter and prioritiser cut bandwidth further, and the multi-server proxy for shared border zones
  (M7.4) needs Iris. Setting the cvar to 0 falls back to the legacy system with no code change.
- **Measured, 6 bots, 100 ms lag, busy first minutes** (a town turning next to the players):

  | | kbps per player avg / max | server work ms avg / p99 |
  |---|---|---|
  | Baseline | 316 / 641 | 19.9 / 32.1 |
  | Data send rates | 131 / 409 | 12.2 / 32.1 |
  | + Iris | 62 / 269 | 13.0 / 30.2 |

  Bandwidth is now about a fifth of the baseline, and well inside the 256 kbps budget on average. Projected to 40
  players (same straight line as M7.1) it is about 250 kbps average in the busiest minutes, at the budget's edge.
- **Server work did not drop with Iris.** A CPU trace of the server (`RunNetTest.ps1 -ServerTrace`, exported with
  Unreal Insights `TimingInsights.ExportTimerStatistics`) over the two busy minutes, 6 bots: the game thread is idle
  about 670 ms of each second; of the work, character movement is the largest part (capsule moves, floor checks,
  walking physics: about 107 ms/s for about 2,700 movement updates a second, so about 0.04 ms each). Iris
  replication is about 23 ms/s, the life simulation itself 12 ms/s.
- **Changes from the trace:** the unused skeletal mesh on players and life characters no longer ticks (mesh work
  6,300 -> 2,600 calls a second); life characters skip floor checks while standing still (`bAlwaysCheckFloor`
  false; no measurable gain, since they mostly walk). The busy-minute total did not change measurably
  (12.5-14.4 ms against 12.8-13.9 ms; that run also moved 11% more characters).
- **Projection to 40 players, from the parts rather than a straight line.** Life actors are capped at 150
  (`echoes.json` `simulation.max_actors`), so their movement cannot grow past about 150 x 30 updates a second, about
  6 ms a frame. Iris replication and players' own movement grow with players: about 5 ms and 0.6 ms a frame at 40.
  With the fixed cost (about 5 ms) and the simulation (0.4 ms), a busy 40-player minute comes to about 17-20 ms of
  a 33 ms frame. The M7.1 straight line (about 100 ms) assumed movement grows without limit, which the cap
  prevents. Still a projection: the real 40-player run waits for a playtest.
- **Left for later:** with 40 players spread out, the 150-actor cap is shared by more players, so each player sees
  fewer full-level people and Echoes. If that thins busy towns too much, movement at full level could run below the
  frame rate (a data tick interval) to afford a higher cap.
- `RunNetTest.ps1 -ServerTrace` deletes the previous trace first: the engine will not overwrite one, and then
  silently records nothing.
- **Regression under Iris** (three full runs, then reruns): every test passed at least once; the failures were
  test choreography, fixed in the tests: PvP (a third player in the knife's path, KNOWN_ISSUES #2), Loop (a shot fired
  the instant the body stopped counted as moving on the server: under Iris the reliable shot can arrive before the
  last unreliable move, so the test stays still 0.5 s first; the server rule is kept, it is fair to real players),
  Craft (an Echo's hit cancelled the 5 s repair; the test clears Echoes first). One run lost the Wipe test to this
  PC going to sleep on request (Kernel-Power 187); the regression script now holds the PC awake. Build's frame
  budget (#4) failed once, as before Iris.
- `SVLoad` counts replicated actors from the world (the legacy object list is empty under Iris).
## Milestone 0: Project setup (2026-12-29)
- **Dedicated server:**
  - The launcher build of UE 5.8 cannot build a Server target, so the editor binary runs as the dedicated server (`UnrealEditor-Cmd ... -server`). Owner approved.
  - `Source/SolarVoidServer.Target.cs` is kept for a source-built engine.
- **Balance data:** the JSON in `Data/` is read directly at runtime instead of being imported into data tables (owner approved). Validation runs at start-up and in tests.
- **Input:** Enhanced Input actions and mappings are created in C++, so the project needs no input assets.
