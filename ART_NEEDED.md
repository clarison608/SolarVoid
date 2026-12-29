# Art needed

Every placeholder in the game, for the artist (GAME_SPEC 13.1). Placeholders are mapped by id in `SolarVoid/Data/visuals.json`; replacing art means changing that file only. Gameplay sizes come from data (`player.json`, later `echoes.json`), never from the model: final models should fit the sizes below.

| Id | Object | Placeholder now | Gameplay size | Animations needed | Purpose / notes |
|---|---|---|---|---|---|
| `player` | Player character | Blue cylinder fitted to the collision capsule, name label above | Capsule radius 34 cm, height 180 cm, eyes at 165 cm | Idle, walk, sprint, jump, crouch (later: melee, aim, reload, climb, death) | Seen only by OTHER players (first person: own body hidden). Must read as human at 50 m. |
| `echo_stage_1` | Echo, Stage 1 "Faint" | Pale cylinder (not spawned yet) | TBD in M2 | Shamble, attack, feed, turn-from-human | Stages must be told apart by silhouette and sound at 50 m (GAME_SPEC 5.1). |
| `echo_stage_2` | Echo, Stage 2 "Walker" | Yellow cylinder (not spawned yet) | TBD in M2 | Run, pack movement, attack, feed | |
| `echo_stage_3` | Echo, Stage 3 "Stalker" | Orange cone (not spawned yet) | TBD in M2 | Climb, ambush leap, flank, attack | |
| `echo_stage_4` | Echo, Stage 4 "Brute" | Red cube (not spawned yet) | TBD in M6 | Charge, wall break, attack | |
| `echo_stage_5` | Echo, Stage 5 "Warden" | Purple cube (not spawned yet) | TBD in M6 | Command gesture, attack | |
| `echo_stage_6` | Echo, Stage 6 "Apex" | Dark sphere (not spawned yet) | TBD in M6 | Building destruction, attack | Zone boss. |

Test map `/Game/Maps/L_Dev` uses engine basic shapes and a default sky; the Ringed Sun sky (GAME_SPEC 13) is still to come.
