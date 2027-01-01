# Art needed

Every placeholder in the game, for the artist (GAME_SPEC 13.1). Placeholders are mapped by id in `SolarVoid/Data/visuals.json`; replacing art means changing that file only. Gameplay sizes come from data (`player.json`, later `echoes.json`), never from the model: final models should fit the sizes below.

| Id | Object | Placeholder now | Gameplay size | Animations needed | Purpose / notes |
|---|---|---|---|---|---|
| `player` | Player character | Blue cylinder fitted to the collision capsule, name label above | Capsule radius 34 cm, height 180 cm, eyes at 165 cm | Idle, walk, sprint, jump, crouch (later: melee, aim, reload, climb, death) | Seen only by OTHER players (first person: own body hidden). Must read as human at 50 m. |
| `person` | Ordinary person (not yet turned) | White cylinder, turning orange (`person_exposed`) as Exposure rises | Capsule r 34 cm, half-height 90 cm | Walk, flee, idle, uneasy twitch, turning | Behaves less like a person as Exposure passes 50 and 80 (owner ruling). |
| `animal` | Animal | Brown cube | Capsule r 40 cm, half-height 45 cm | Walk, flee, turning | |
| `echo_stage_1` | Echo, Stage 1 "Faint" | Pale cylinder + floating stage number | Capsule r 34 cm, half-height 90 cm | Shamble, attack, feed, turn-from-human | Stages must be told apart by silhouette and sound at 50 m (GAME_SPEC 5.1). |
| `echo_stage_2` | Echo, Stage 2 "Walker" | Yellow cylinder + stage number | Capsule r 38 cm, half-height 100 cm | Run, pack movement, attack, feed | |
| `echo_stage_3` | Echo, Stage 3 "Stalker" | Orange cone + stage number | Capsule r 42 cm, half-height 115 cm | Climb, ambush leap, flank, attack | |
| `echo_stage_4` | Echo, Stage 4 "Brute" | Red cube (not spawned yet) | TBD in M6 | Charge, wall break, attack | |
| `echo_stage_5` | Echo, Stage 5 "Warden" | Purple cube (not spawned yet) | TBD in M6 | Command gesture, attack | |
| `echo_stage_6` | Echo, Stage 6 "Apex" | Dark sphere (not spawned yet) | TBD in M6 | Building destruction, attack | Zone boss. |
| `loot_box` | Loot box (debug stand-in for shelves, safes, bodies and stores) | Brown cube | 60 x 45 x 45 cm (`items.json` `world_objects`) | Open lid | Goes dark when emptied. Later replaced by loot placed on shelves, in safes and stores (owner ruling). |
| `player_body` | Dead player's body holding their items | Dark blue flat box | 180 x 60 x 30 cm | Ragdoll / death pose | Echoes eat it; disappears when emptied. |
| `catalyst_drop` | Catalyst dropped by a killed Echo | Glowing cyan sphere | 25 cm | Pulse / glow | Only Echoes drop Catalyst (owner ruling). Must be easy to spot at night. |
| `bank` | A Bank (built by players since M5) | Gold box with a "BANK" label | 140 x 90 x 210 cm (`building.json` piece `bank`) | Open / close, uplink to the Orbital Station | Built only under open sky. Players stand at it to deposit and withdraw. |
| (none) | Weapons in hand: knife, heavy melee, rifle | Not shown (first person shows no weapon yet) | - | Swing, stab, aim, fire, reload | M3 has no weapon models; the HUD names the weapon. |
| (none) | HUD | Canvas text and bars | - | - | Health, Stamina, Stability, Hunger, Thirst bars; abilities; bank and character screens. |

### Zones (Milestone 1)

Zones are generated at runtime, so these are surface looks and modular pieces, not hand-built levels. Grey-box sizes come from `zones.json` `generation`.

| Id | Object | Placeholder now | Gameplay size | Animations needed | Purpose / notes |
|---|---|---|---|---|---|
| `ground_wilderness` ... `ground_anchor` | Ground surface per zone type | One flat colour per type on generated terrain | 2 m height grid, 256 m zone | None | Zone types must be told apart at a glance (GAME_SPEC 13.1). Needs a tiling material that works on any slope. |
| `ground_grey` | Grey Zone ground | Pale grey | as above | None | Bleached, lifeless failed zone. |
| `ground_black` | Black Zone ground | Near black | as above | None | Darkness; should feel dangerous. |
| `road` | Road surface | Dark grey on whole ground quads (stepped edges) | 6 m wide | None | Needs a decal or spline mesh with clean edges. |
| `water` | Water surface | Flat dark blue plane | Whole zone at water level | Gentle waves | Echoes avoid water (M2). |
| `void` | The Void after a collapse | Black box, 256 x 256 x 400 m, blocks movement | Zone size | Shimmer at the edge | Seams between zones should be visible (art direction, GAME_SPEC 13). |
| `building_wood` / `_brick` / `_concrete` / `_steel` | Building cell (one material each) | Coloured cube per 4 x 4 m cell, 3.5 m per floor | 4 x 4 x 3.5 m modules | None (collapse is procedural) | Needs modular wall/floor/corner pieces fitting the 4 m grid; interiors later. |
| `rubble_blocker` | Rubble collision | Hidden; never rendered | Rubble chunk size | None | Collision only; keep. |
| `prop_tree` | Tree | Dark green cylinder | Trunk radius 0.45 m, 6-12 m tall | Sway | Blocks movement at the trunk. |
| `prop_vehicle` | Abandoned vehicle | Grey box | 2.0 x 4.6 x 1.6 m | None | On and beside roads. |
| `prop_crate` | Crate / clutter | Brown cube | 1.2 m | None | Beside buildings. |
| `prop_remains` | Grey Zone remains | Bleached tilted boxes; players walk through them | 1-4 m | None | Ghostly outlines of what was there. |
| `marker_loot` / `marker_person` / `marker_animal` | Debug markers | Not shown yet (server-only data) | - | - | Loot containers and spawns arrive with M2/M3. |

## Milestone 4: Full multiplayer

| Id | Object | Placeholder now | Gameplay size | Animations needed | Purpose / notes |
|---|---|---|---|---|---|
| `hud_pvp_on` | "PvP ON" alert | Pulsing red text banner, top centre, 6 s | Screen | Pulse | Must be unmissable without relying on colour: text plus pulse (GAME_SPEC 13). Needs a sound too. |
| `sfx_pvp_on` | PvP-on sound | None (no audio assets yet) | - | - | Plays with the banner. |
| `hud_flags` | PvP flags list | Text panel, top right, time left per player | Screen | None | |
| `hud_group` | Group panel and invites | Text list, left middle | Screen | None | Leader first. |
| `marker_group` | Group marker in the world | Projected text "[M] name 123 m" | Screen-space | Gentle bob | Needs an icon visible at distance, distinct per group member. |
| `nametag_tier` | Name tag with alignment tier | Text "Name [Trusted/Neutral/Hostile]" above the head | - | None | Tier needs an icon as well as the word. |

Light: `/Game/Maps/L_World` has a movable directional light that the day/night clock turns (`visuals.json` `lighting`). The Ringed Sun sky (GAME_SPEC 13) is still to come. Test map `/Game/Maps/L_Dev` uses engine basic shapes and a default sky.

### Building and destruction (Milestone 5)

Player pieces reuse the building material looks (`building_wood` ... `building_steel`); sizes come from `building.json` `pieces` (4 m grid, walls 4 x 0.3 x 3 m, floors and foundations 4 x 4 m).

| Id | Object | Placeholder now | Gameplay size | Animations needed | Purpose / notes |
|---|---|---|---|---|---|
| `building_*` (pieces) | Player-built foundation, wall, doorway, floor, roof, stairs | Coloured boxes per material, one box per shape | See `building.json` | None | Needs modular kits per material that fit the 4 m grid and read as player-made (rougher than generated buildings). Damage states would help: health is replicated per piece (0-255). |
| `building_*` (debris) | Falling chunks when a cell or piece breaks | Small boxes of the material colour that fall and sink, client only, no collision | 3 per cell, 300 at most on screen | Fall, tumble, dust | Purely visual; blocking geometry never depends on it. Dust and sound wanted. |
| `chest` | Storage chest | Brown box with a label | 120 x 70 x 80 cm | Open lid | 20 slots. Breaks under damage and spills its contents as a loose pile. |
| `claim_marker` | Claim Marker on an Anchor plot | Cyan cylinder with the owner's name | 60 x 60 x 200 cm | Idle glow | Must be easy to spot across a plot; shows the plot is taken. |
| `core` | The Core of a base (one per plot) | Orange 1.2 m cube with a label | 120 x 120 x 120 cm | Idle hum; a warning look while the base falls apart; move outline (green / red) | The heart of a base: if it breaks, the whole base falls apart within an hour unless a new one is built. Must read as important and different from furniture. |
| `loose_items` | Pile of loose items on the ground | Pale box, tinted as the sun damages it (fresh, fading at 50%, cracking at 80% of its time) | Scales with the pile | Fade, crack, crumble | Needs three visible wear states (GAME_SPEC 9.4). |
| `explosive` | Placed explosive charge | Red box | 30 x 20 x 15 cm | Blinking fuse light | Goes off after 5 s; must be readable as dangerous. |
| `build_preview` / `build_preview_bad` | Ghost of the piece about to be placed | Green (or red) box | Piece size | None | Translucent material wanted. |

## Milestone 6.8: sounds and effects

Every sound and effect is mapped by id in `SolarVoid/Data/visuals.json` (`sounds`, `effects`, `cues`). Until the real ones arrive, each sound is a tone or noise burst generated at runtime from the fields next to it (owner ruling), and each effect is a burst of simple shapes. **To replace a sound**, set its `asset` to the sound's object path (for example `/Game/Audio/Echo/SC_Stalker_Idle.SC_Stalker_Idle`); no code changes. `radius_m` stays in use: it is how far the sound carries and who the server sends it to. Subtitles (on by default) are the `subtitle` text of each cue, followed by a direction ("ahead", "to the left", "to the right", "behind you").

### Echo sounds (GAME_SPEC 13: players will often hear them first)

Each stage needs its own voice, recognisable at 50 m even in a group, and lower and heavier as the stage rises. Three sounds per stage, a few variations each would help. Mono, spatialised.

| Id | When | Placeholder now | Length | Heard to | Notes |
|---|---|---|---|---|---|
| `echo_1_idle` / `_alert` / `_attack` | Faint: now and then while idle (every 6-14 s) / starts hunting / attacks | High whine / rising shriek / falling snap (sine) | 0.6 / 0.4 / 0.15 s | 40 / 50 / 30 m | Barely more than a person in pain; drawn to sound. |
| `echo_2_*` | Walker | Clicking double pulse / screech / strike (square) | 0.5 / 0.4 / 0.15 s | 50 / 60 / 35 m | Pack animal: several often call at once. |
| `echo_3_*` | Stalker | Throaty growl / snarl / pounce (saw) | 0.7 / 0.5 / 0.2 s | 60 / 70 / 40 m | An ambusher: its idle should be quiet and unsettling. |
| `echo_4_*` | Brute | Heavy breathing / roar / smash (noise) | 0.8 / 0.5 / 0.2 s | 70 / 80 / 45 m | Breaks walls; its roar should carry. |
| `echo_5_*` | Warden | Low rumble / bellow / slam (saw) | 1.0 / 0.7 / 0.3 s | 90 / 100 / 50 m | Commands others; should sound like a signal. |
| `echo_6_*` | Apex | Deep drone / howl / crush (square) | 1.4 / 1.0 / 0.4 s | 120 / 140 / 60 m | Zone boss; felt as much as heard. |

### Weapons, hits and destruction

| Id | When | Placeholder now | Length | Heard to | Notes |
|---|---|---|---|---|---|
| `swing` | Melee swing | Noise whoosh | 0.18 s | 15 m | Variations per weapon weight would help (knife, heavy). |
| `bow_release` | Bow shot | Falling sine "twang" | 0.12 s | 20 m | |
| `gunshot` | Pistol, rifle, shotgun shot | Sharp noise burst | 0.15 s | 300 m | One per firearm later (weapons carry 200-400 m of noise). Tail / echo wanted at distance. |
| `hit_echo`, `hit_body`, `hit_structure` | A hit lands on an Echo / a player or person / a building piece | Short square, sine and noise ticks | 0.08-0.1 s | 30-40 m | Also the shooter's hit confirmation. |
| `explosion` | A charge goes off | Long low noise burst | 1.6 s | 300 m | Many charges at once play at most one every 0.15 s. |
| `collapse_roar` | A zone collapse a player watches (GAME_SPEC 4.3) | Rumbling low noise with a slow wobble | 3 s | 250 m | The land tearing itself apart; the signature sound of the game. |
| `rubble_fall` | Pieces of a building or structure falling | Mid noise burst | 0.6 s | 120 m | At most one every 0.4 s however many pieces fall. |

### Loops and alerts

| Id | When | Placeholder now | Length | Heard to | Notes |
|---|---|---|---|---|---|
| `engine_car`, `engine_sturdy_car`, `engine_motorbike` | While someone drives with fuel | Saw / square hum with a tremble | 1 s seamless loop | 80-90 m | Pitch is raised 0.8x-1.8x with speed (`audio.engine_pitch_*`), so record at idle-to-mid revs. |
| `ambient_wind` | Always (2D) | Filtered noise, slow swell | 4 s seamless loop | - | In a Fade it drops to `fade_ambient_volume` and is muffled below `fade_lowpass_hz` (GAME_SPEC 13: ambient sound dulls). Several beds per zone type later. |
| `pvp_alarm` | PvP turns on (GAME_SPEC 10.1), heard only by the two players | Three square beeps | 0.6 s | private | Must be unmistakable and unlike any world sound. |

### Effects

| Id | When | Placeholder now | Size | Length | Notes |
|---|---|---|---|---|---|
| `muzzle_flash` | Gunshot | Yellow sphere, shrinking | 25 cm | 0.06 s | Light flash wanted (dim orange days, dark nights). |
| `hit_spark`, `echo_spatter` | Hits on bodies and structures / on Echoes | 3-4 small spheres | 8-10 cm | 0.12-0.3 s | |
| `explosion_flash` | A charge goes off | Orange sphere growing | 1 m to 6 m | 0.25 s | Fire, smoke and debris wanted. |
| `dust_small` | Pieces falling | 8 grey cubes rising and growing | 0.5 m to 1.6 m | 2.5 s | Soft dust puffs. |
| `dust_large` | A watched zone collapse | 24 grey cubes over 15 m | 2 m to 5 m | 5 s | A cloud that hangs over the rubble. |
