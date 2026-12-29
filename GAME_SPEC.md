# Solar Void: Game Specification

The game is called **Solar Void**; use `SolarVoid` in code. This is the source of truth for design and build order. It is written to be read by Claude Code.

## 0. Instructions for Claude Code

1. Read this whole file before writing code. Build one milestone (section 14) at a time, in order.
2. Start each milestone by proposing a short plan. Finish it by running its acceptance tests and reporting the results.
3. Do not start work from a later milestone unless asked.
4. All numbers here are starting values. Put them in data files (section 12), never in code.
5. Items marked **[ASSUMPTION]** have not been confirmed by the owner. Items in section 16 are open. Ask before building anything that is expensive to change if one of them goes the other way.
6. Write game logic in C++. Do not claim to have made binary editor assets (`.uasset`, `.umap`). When one is needed, give exact editor steps or write an editor script that creates it.
7. Check engine APIs against the installed engine version's source or documentation. Do not rely on memory.
8. This is multiplayer first. From Milestone 0, build and test every feature against a dedicated server with at least two clients. Never add a feature as single-player with networking to follow.
9. Use placeholder models only. Follow section 13.1 so final art can be swapped in without changing gameplay code.
10. Follow the originality rules in section 2 for all names, text, creature descriptions and lore.

## 1. Vision

A multiplayer survival RPG on a broken Earth. The world is a patchwork of zones, each on a countdown. A new zone is rich and full of people who have not turned yet. As it ages, its loot runs out and its creatures grow. At zero the zone vanishes with everything inside, and later a similar but not identical zone takes its place.

**Core question for the player:** how long do I dare stay?

**Pillars**
1. **The clock is the enemy.** Every zone is temporary.
2. **Danger is the reward.** Older zones hold stronger creatures, which drop more of what you need.
3. **One resource, two needs.** Catalyst keeps you alive and powers up your abilities. Spending it on one costs you the other.
4. **Everything breaks.** Players can build almost anywhere and destroy almost anything.
5. **Brutal by design.** Lives are finite, there is no spawn protection, and the last death is final. Do not soften this without asking the owner.
6. **You become what you do.** Stats grow from how you kill, not from experience points.

**Confirmed**
- Online multiplayer first, with authoritative dedicated servers.
- First-person only. The view leaves the character's eyes only through an item such as a drone, or an ability.
- A team of at least 2 for now. Claude Code builds the mechanics while the final look is worked out with an artist.
- Client download target: 5-10 GB.

- Unreal Engine 5 with C++.

**[ASSUMPTION]** PC first.

**Core loop:** choose a zone → travel → scavenge and fight → collect Catalyst → decide to stay or leave → get out before collapse, if there is anywhere safer to go → spend or bank Catalyst → repeat.

## 2. Setting and originality rules

**Premise:** The sun changed. Its centre went black, like a hole in the sky, and only a burning orange rim remains. Its light tears the land apart and remakes it in pieces, and it turns the people it touches. A few resist it. The player is one of them. By night the light is gone, and the turning slows.

**Glossary**

| Term | Meaning |
|---|---|
| Zone | One square of world with its own timer |
| Region | A named group of zones (the "major zone"); decides where players respawn |
| Ringed Sun | The changed sun, cause of the disaster |
| Grey Zone / Black Zone | Dead zones created when generation fails |
| Generation | How many times a zone has been rebuilt |
| The Fade | Final warning: colour drains and sound dulls |
| Void | The empty period between collapse and rebuild |
| Anchor | A permanent zone that never collapses. Echoes can still attack it and wipe it out |
| Echo | A person or animal turned by the Ringed Sun; the infected creatures |
| Catalyst | Resource harvested from Echoes |
| Stability | Player's resistance to coming apart |
| Orbital Station | Space station that holds everything players bank |

**Rules**
- The project takes inspiration from the general genre of LitRPG survival fiction. It must not reuse names, characters, text, plot, distinctive creature designs, invented terminology or lore from any existing book, game or film.
- Do not add references to source works in code, assets, store text or marketing.
- If a proposed detail is recognisable as belonging to an existing work, flag it and offer an original alternative.
- The owner should get legal review before public release.

## 3. World and zones

### 3.1 Grid
- The world is a grid of square zones addressed by integer `(X, Y)`.
- Zone size: 256 m for the prototype, 1,000 m as the production target. Size is a config value.
- Prototype world: 5x5 zones forming one Region, with the centre zone an Anchor.
- Production Regions are about 20x20 zones. Size and borders are data.
- Long-term goal: 1:1 scale Earth, where grid coordinates map to real locations. Only zones near players are simulated in detail.

### 3.2 Zone types

| Type | Lifetime (production) | Loot | People and animals at rebuild (1,000 m) | Notes |
|---|---|---|---|---|
| Wilderness | 48 h | Low | 60, mostly animals | Wood, food, water |
| Rural | 36 h | Medium | 120 | Farms, tools, vehicles |
| Town | 24 h | High | 400 | Balanced |
| City | 12 h | Very high | 1,500 | Vertical, dense |
| Industrial | 24 h | High | 250 | Crafting materials, fuel |
| Military | 8 h | Extreme | 200 | Weapons, armour |
| Grey | Same as the type that failed | None | 0 | Dead zone, see 4.6 |
| Black | Same as the type that failed | None | 0 | Dead zone, see 4.6 |
| Anchor | Never | None | 0 | Banking, permanent bases |

Scale population by area for smaller zones.

All lifetimes, the Void and Fade lengths and the day length are server settings, adjustable without a client update. A changed lifetime applies from a zone's next rebuild, unless an admin forces it.

Development builds use a time scale so that a full Town cycle takes 20 minutes. The prototype uses Wilderness, Town, Industrial and one Anchor.

### 3.3 Lifecycle

| State | Zone age (% of lifetime) | Behaviour |
|---|---|---|
| Fresh | 0-15% | Full loot. No Echoes at first; people begin to turn. Players can respawn here |
| Settled | 15-50% | No new loot. Echoes feed and grow |
| Overrun | 50-85% | Stage 4 possible. Groups move towards noise |
| Critical | 85-100% | Stage 5-6 possible |
| Fade | Last 10 min, inside Critical | Clear warning to everyone in or next to the zone |
| Collapse | 0 | Everything inside is destroyed. Players inside die |
| Void | 30 min after collapse | Impassable. Visible boundary |
| Rebuild | End of Void | Generation increases by 1. New seed. Back to Fresh |

Rules:
- The server owns all timers and stores them as UTC timestamps, so they survive restarts.
- The Fade never lasts less than 60 real seconds, whatever the time scale.
- **Timers are independent.** Neighbouring zones may share a timer and collapse together. Never adjust a timer to create an escape route. The zone a player flees into can be as deadly as the one they left, and a zone may be completely surrounded by Void.
- Players see a zone's approximate state from its border. Exact time remaining needs a skill or item.
- Echoes keep moving, feeding and growing with no players nearby, using the travel logic in 5.5.

### 3.4 Logging out
- Logging out leaves the body in the world, vulnerable, for 60 seconds.
- On login the server compares the saved zone generation with the current one:
  - **Same generation:** the character wakes exactly where they were, with no protection from anything nearby.
  - **Zone has collapsed or reset since:** the character is killed. This is a collapse death (6.3): one life lost and everything carried destroyed.
- If that was the last life, the character is permanently dead at login.
- Logging out in an Anchor is the only way to be safe from collapse.
- Show a clear warning on the logout screen when the player is outside an Anchor.

### 3.5 Ringed Sun and day/night
- One global clock drives the sun for every zone. **[ASSUMPTION]** A full cycle is 2 real hours: 80 minutes of day, 40 of night.
- Every unturned person and animal has **Exposure** from 0 to 100. At 100 they turn into a Stage 1 Echo.

| Condition | Exposure rate | Time to turn |
|---|---|---|
| Day, outdoors | 100% | 20 min |
| Day, indoors | 50% | 40 min |
| Night | 10% | 200 min |

- Vary each person's rate by up to 30%, using the zone seed.
- Echoes also change more slowly at night: Biomass gained from feeding is multiplied by 0.25.
- A zone that rebuilds at night therefore stays safe for longer. Players should learn to plan around this.

## 4. Terrain generation

### 4.1 Determinism
```
ZoneSeed = Hash(WorldSeed, X, Y, Generation)
```
The same seed, generator version and data version must give the same layout. Use one seeded random stream per subsystem (terrain, roads, buildings, loot, spawns), so changing one does not reshuffle the others. Do not use `FMath::Rand` or time-based randomness in generation.

### 4.2 Similar but not identical
Each `(X, Y)` has a permanent **Zone Profile**: type, biome, landmark, road entry points, building density and terrain character. The profile survives resets. The generation seed varies the details:

| Kept from the profile | Changes each generation |
|---|---|
| Zone type and biome | Building placement and interiors |
| Landmark | Landmark condition |
| Border road entry points | Internal road layout |
| Broad terrain shape | Season, weather damage, vegetation |
| Density range | Loot, spawns, blocked routes |

### 4.3 Pipeline (server)
1. Load the profile and derive seeds.
2. Build the heightfield.
3. Apply border constraints (4.4).
4. Lay roads between entry points, then local streets.
5. Divide land into plots and place buildings from modular sets.
6. Place props, vegetation and vehicles.
7. Place loot containers and roll their contents.
8. Place people and animals. **Never place Echoes.** Every Echo must have turned from someone or something in the world.
9. Validate (4.5). If it fails, retry with a sub-seed up to 5 times, then create a Grey or Black Zone (4.6).
10. Publish a compact description: seed, versions and overrides. Clients rebuild visuals from it.

### 4.4 Borders
Sudden mismatches are part of the look: a street can end at a pine forest. Do not blend zones. Do guarantee passage:
- Every border between two active zones has at least two crossings, each at least 8 m wide.
- At a crossing, height difference is at most 0.5 m. Elsewhere cliffs up to 15 m are allowed.
- Crossing positions come from a hash of the shared border, not of either zone's generation, so they stay put when one side resets.
- Crossings are never under water.

**Buildings cut by a border collapse**
- A building sliced by a border loses the support it had on the missing side, and falls.
- The server works out the final rubble first, from the seed. Rubble position, blocking shapes and navigation are the same for everyone.
- **A player within 200 m with a view of it:** play a staged collapse animation that ends in that rubble. It has sound, dust and falling-debris damage, and makes noise that attracts Echoes.
- **No player near:** place the finished rubble straight away with no animation.
- A player who arrives halfway through sees the animation at its current point.
- Rubble must not block a guaranteed crossing.

### 4.5 Validation
- Every crossing can reach every other crossing on foot.
- At least 90% of loot containers are reachable.
- No spawn point is inside geometry.
- Generation stays within the time and memory budgets in section 11. An overrun counts as a failed attempt.

### 4.6 Grey and Black Zones
When all 5 attempts fail, the zone becomes a dead zone for that lifetime. The next rebuild tries normal generation again.

| | Grey Zone | Black Zone |
|---|---|---|
| Created when | Ground and crossings are valid, but buildings, loot or paths fail | The ground or crossings themselves fail |
| Look | Bare ash-coloured ground, bleached remains of shapes | Flat, light-swallowing black surface |
| Contents | No people, loot or water | Nothing at all |
| Stability drain | x3 | x20, about 6 minutes from full |
| Echoes | Can cross | Will not enter |

- Both use a minimal generator that cannot fail, and both keep their border crossings.
- The drain and Echo rules are **[ASSUMPTION]** values.
- Log every failure with its seed and reason. Report how often dead zones appear, since a reliable generator will make them rare.
- Provide a debug command to force either type.

### 4.7 Real-Earth data (later milestone)
Build profiles offline from open map and elevation data. Do not query map services at runtime. Check each data source's licence and attribution rules first. OpenStreetMap, for example, has attribution and share-alike terms.

## 5. Echoes (infected)

### 5.1 Growth
All Echoes use one creature framework. An Echo gains **Biomass** by feeding and moves up a stage at each threshold.

| Stage | Name | Biomass | HP | Armour | Damage | Speed (m/s) | Behaviour | Catalyst |
|---|---|---|---|---|---|---|---|---|
| 1 | Faint | 0 | 60 | 0% | 8 | 2.0 | Slow, drawn to sound | 1 |
| 2 | Walker | 10 | 110 | 0% | 14 | 4.5 | Chases, forms packs | 3 |
| 3 | Stalker | 40 | 240 | 10% | 24 | 7.0 | Climbs, ambushes, flanks | 8 |
| 4 | Brute | 150 | 650 | 25% | 45 | 6.0 | Breaks walls and vehicles | 25 |
| 5 | Warden | 600 | 2,200 | 40% | 70 | 7.5 | Commands lower stages | 90 |
| 6 | Apex | 2,500 | 9,000 | 50% | 120 | 9.0 | Zone boss, destroys buildings | 400 |

- Damage taken = incoming damage x (1 - armour). Weak points ignore armour and multiply damage by 2.
- Player sprint speed is 6.5 m/s, so Stalkers and above must be fought, blocked, hidden from or outdriven.
- Each stage must be recognisable by silhouette and sound at 50 m.

### 5.2 Biomass sources

| Source | Biomass |
|---|---|
| Animal | 5 |
| Survivor NPC | 15 |
| Player body | 20 |
| Another Echo | 25% of its Biomass, minimum 3 |

### 5.3 Stage limits
- **Inside its home zone,** an Echo is limited by zone state. Fresh: 2. Settled: 3. Overrun: 4. Critical: 6. At the limit it keeps its Biomass and grows when the limit rises.
- **Once it leaves its home zone, the limit no longer applies.** It can grow to any stage its Biomass allows, whatever the state of the zone it is in. This is permanent, even if it returns.
- An Echo's home zone is the zone and generation where it turned.
- Limit each zone to 3 Wardens and 1 Apex of its own. Escaped Echoes do not count towards this.

### 5.4 AI
States: Idle, Wander, Investigate, Hunt, Attack, Feed, Flee, Migrate.
- Senses: sight cone, hearing based on noise events, and short-range smell for blood and bodies.
- All noise goes through one system: `ReportNoise(Location, Radius, Instigator, Type)`.
- Example noise radii: crouch 2 m, walk 8 m, sprint 20 m, suppressed shot 40 m, vehicle 80 m, gunshot 200 m, explosion 400 m.
- Echoes cross borders freely while hunting, feeding or following noise. They sense the Fade and 50% attempt to leave, so collapses push danger into neighbouring zones.
- **Echoes never cross water.** Rivers, lakes, canals and sea are excluded from their navigation at every simulation level. If a player swims away, they search for a dry route or give up.
- Echoes can use intact bridges, so destroying a bridge is a real defence. **[ASSUMPTION]** Puddles and water under 0.3 m deep do not count.

### 5.5 Simulation levels
There is no abstract population and no random spawning. Every Echo is a persistent individual with its own position, home, Biomass and goal, from the moment it turns until it dies.

- **Full:** within 150 m of a player. Complete AI, animation and physics.
- **Reduced:** 150-400 m. Simple movement, low tick rate.
- **Travel logic:** beyond 400 m. No actor exists, only the Echo's record.

**Travel logic**, run for each record about every 30 seconds:
1. Take the time since the last update.
2. Choose a goal with the same priorities as the full AI: heard noise, food, fleeing the Fade, then current heading.
3. Find a route on a coarse navigation graph that excludes water, Black Zones, Void and blocked paths.
4. Work out how far it could really get: `Distance = StageSpeed * 0.5 * ElapsedSeconds`.
5. Move it that far along the route, stopping at the goal.
6. Resolve what it met on the way: feed, fight another Echo (higher Biomass wins) or attack a structure.
7. If it comes within 400 m of a player, create it at Reduced level at that exact point, moving the same way.

Rules:
- Never move an Echo further than it could have travelled, and never place one inside geometry.
- Never create or remove an Echo to balance numbers. A cleared area stays clear until something walks in.
- When a zone collapses, delete every record inside it.
- Spread updates over many frames. If more than 200 Echoes are within 150 m, run the nearest 200 at Full and the rest at Reduced.

### 5.6 People
- Zones rebuild with ordinary people who gain Exposure and turn (3.5).
- 5% resist the sun. They can be rescued, traded with or recruited to an Anchor.
- Players cannot tell who will resist.

## 6. Player survival

### 6.1 Stats

| Stat | Base | Notes |
|---|---|---|
| Health | 100 | No automatic regeneration above 30 |
| Stamina | 100 | Sprint, melee, climbing |
| Stability | 100 | Drains to zero in 120 minutes of active play |
| Hunger, Thirst | 100 | Low values reduce stamina recovery; they do not kill directly |

### 6.2 Stability
- 1 Catalyst restores 25 Stability, so upkeep is about 2 Catalyst per hour.
- Upkeep rises 3% per player level, so high-level players cannot live in easy zones.
- Below 50: hand tremor and audio distortion. Below 25: maximum Health halved. At 0: lose 1 Health per second.
- Stability does not drain in Anchors or while logged out.

### 6.3 Death and lives
- A character has 100 lives. The one they start on is the first, so a new character shows **99 remaining**.
- Each death lowers the number remaining by 1. Going from 1 to **0 remaining does not end the character**: they respawn and play on, living their last life.
- **Dying at 0 remaining is final death** (6.5). That is the 100th death if no life was ever gained.
- Store `LivesRemaining` (0-99). Always display lives remaining, never total lives.
- **Gaining a life is nearly impossible.** The only source is a 1% drop from an Apex killed outside its home zone. It cannot be traded or banked, and has no effect at 99 remaining.
- **Normal death:** lose 1 life and drop carried items at the body. Attributes, skills and abilities stay.
- **Collapse death:** lose 1 life. Carried items are destroyed permanently.
- There is no spawn protection of any kind.

### 6.4 Respawning
- Players respawn only in a **newly created zone (Fresh state) in the Region where they died**. A new character chooses a Region first.
- They never respawn in Anchors, Grey Zones or Black Zones.
- Choose at random among the Region's Fresh zones, at a valid point on the ground. Do not check for nearby danger.
- If no zone is Fresh, the player waits until one is rebuilt. Show the wait time.
- They return with basic clothing only and must travel to an Anchor to reach their bank.

### 6.5 Final death
- When a character dies with 0 remaining, they are gone. Delete their attributes, skills, abilities, inventory, bank and blueprints. Nothing transfers to another character.
- Their Anchor plots become ownerless and decay.
- The profile keeps a **memorial slot**: name, final level, time survived, kills by stage, and cause and place of death. It has no gameplay benefit.

### 6.6 Characters and purchases
- Buying the game includes **1 character slot**. Every further character must be bought.
- **Characters cannot be deleted** by the player. A character leaves play only through final death, and its slot then becomes the memorial.
- Players customise a character's appearance once, at creation.
- **Real money buys two things only: extra characters and cosmetics.** Cosmetics are skins applied over a character or their possessions, such as clothing, weapons, vehicles and building pieces.
  - Skins never change stats, noise, hit areas or how visible something is, and must not make one item look like a different type.
  - Skins belong to the account, so they survive final death. They are never dropped, looted or destroyed with the item.
  - Never sell lives for an existing character, Catalyst, attributes, items or anything else that affects play.
- **Extra characters** are bought with real money through the platform's store. Each is a completely new character: level 1, 99 lives remaining, no items and no advantage over the first.
- **[ASSUMPTION]** A player may hold more than one living character. Characters on the same account cannot trade or share a bank.
- Grant characters and cosmetics only after server-side purchase confirmation, and handle refunds and failed payments.
- State the lives, permanent death and purchase rules clearly before the first sale. Get legal advice on consumer and refund rules.
- Because characters cost real money, log every death with its cause. Restore a life only when the server's own records prove a server fault. This is not spawn protection.

## 7. Progression

### 7.1 Earning attributes
There is no experience and there are no points to spend. Killing Echoes gives **progress** towards the attributes used to kill them.

| Stage killed | 1 | 2 | 3 | 4 | 5 | 6 |
|---|---|---|---|---|---|---|
| Progress | 2 | 5 | 15 | 50 | 200 | 1,000 |

| How the damage was dealt | Strength | Endurance | Agility | Perception | Resolve |
|---|---|---|---|---|---|
| Melee | 60% | 40% | | | |
| Melee while running | 45% | 30% | 25% | | |
| Stealth kill | | | 60% | 40% | |
| Bow | 30% | | | 70% | |
| Firearm, standing | | | | 100% | |
| Firearm, moving | | | 25% | 75% | |
| Explosives, traps | | | | 100% | |
| Ability | | | | | 100% |

- Progress is divided by each player's share of the damage, then by the method used for each hit.
- "While running" means the player sprinted at least 5 m in the 3 seconds before the hit. Running alone earns nothing.
- Killing players, people or animals gives no progress.
- Stage 1 gives none to attributes at 20 or above, and Stage 2 gives none at 40 or above.

```
Progress needed (v -> v+1) = round(5 * v^1.5)
```

| Attribute value | Progress to next point | Total from start |
|---|---|---|
| 2 | 14 | 0 |
| 5 | 56 | 80 |
| 10 | 158 | 550 |
| 20 | 447 | 3,350 |
| 50 | 1,768 | 34,469 |
| 99 | 4,925 | 192,575 |

### 7.2 Attributes and level
```
Level = floor(sum of all attributes / 10)
```
Every attribute starts at 2, so a new character has a total of 10 and is level 1. Each attribute is capped at 100, so the highest level is 50. Level cannot be bought.

| Attribute | Effect per point |
|---|---|
| Strength | +1% melee damage, +0.5 kg carry weight |
| Endurance | +1 Health, +1 Stamina |
| Agility | +0.3% move speed, -0.5% movement noise |
| Perception | +0.5% detection range, steadier aim |
| Resolve | -0.5% Stability drain, +0.5% ability power |

Level feeds every ability and skill bonus:
```
AbilityPower   = Base * RankMultiplier * (1 + 0.02 * Level) * (1 + 0.005 * Resolve)
EffectiveSkill = Skill * (1 + 0.01 * Level)
```
Ability power scales strength or duration, chosen per ability in data. It never pushes damage reduction above 80%.

### 7.3 Abilities
Players unlock a slot at levels 5, 15 and 25, and choose one of three random abilities each time. Abilities cost Stability, which ties power back to survival. Each has 5 ranks. Ranks 2 to 5 cost 50, 150, 400 and 1,000 Catalyst, with multipliers of 1.15, 1.3, 1.5 and 1.75.

| Ability | Effect | Stability | Cooldown |
|---|---|---|---|
| Blink | Teleport up to 12 m in line of sight | 6 | 15 s |
| Hush | Make no noise for 8 s | 5 | 40 s |
| Brace | 60% damage reduction for 5 s | 8 | 45 s |
| Pulse | Reveal Echoes within 60 m for 6 s | 4 | 30 s |
| Shove | Knock back targets in a cone | 6 | 12 s |
| Mend | Restore 40 Health over 6 s | 10 | 60 s |
| Overclock | +40% fire and reload speed for 8 s | 9 | 60 s |
| Farsight | Move your view up to 30 m from your body for 10 s; the body cannot move | 7 | 60 s |
| Timesense | See a zone's exact remaining time | 2 | 10 s |

### 7.4 Skills
Firearms, Melee, Stealth, Crafting, Building, Medicine, Driving and Scavenging improve through use, from 0 to 100. Skill bonuses scale with level (7.2). Reduce gains from repeated identical actions to discourage grinding.

## 8. Combat, items and crafting

| Weapon type | Damage | Rate (per s) | Noise | Role |
|---|---|---|---|---|
| Knife | 20 | 2.0 | 5 m | Stealth, x3 from behind |
| Heavy melee | 55 | 0.8 | 15 m | Stagger |
| Bow | 70 | 0.7 | 10 m | Quiet range |
| Pistol | 25 | 4 | 200 m | Sidearm |
| Shotgun | 9 x 12 | 1.2 | 200 m | Close range |
| Rifle | 35 | 8 | 200 m | General use |
| Heavy rifle | 120 | 1 | 250 m | Stage 4 and above |
| Explosives | 300 | - | 400 m | Structures, groups |

Continuous rifle fire without reloads or weak-point hits kills a Brute in about 3 seconds, a Warden in about 13 and an Apex in about 64. An Apex should take a coordinated group.

- Item tiers: Scrap, Common, Military, Prototype. Items have durability.
- Inventory uses weight and slots. Base carry weight is 30 kg.
- Crafting levels: by hand, workbench, workshop. Recipes are data.
- Vehicles use fuel, make noise, can be damaged and are destroyed by collapse.
- Players can bank Catalyst and items only through a Bank built in an Anchor (9.4).
- **Drone:** gives a camera view away from the body, up to 150 m for 3 minutes. It makes noise and can be shot down. The player's body stays where it is and can be attacked.

## 9. Building and destruction

### 9.1 Building
- Modular pieces on a 1 m grid, with free placement for furniture.
- Materials: wood, brick, concrete, steel. Each has health, weight and support strength.
- Structural support is a graph. Pieces with no path to the ground collapse.
- **In normal zones** buildings are temporary and vanish with the zone.
- **In Anchors** players own persistent plots (9.3). Buildings can be damaged and destroyed there too.
- **Decay:** structures lose condition over time. In normal zones, 1% per hour. In Anchors, 1% per 14 days. Both can be repaired with materials.
- **[ASSUMPTION]** Anchor structures take 10% of normal damage.
- Salvage up to 50% of the materials before a zone collapses.

### 9.2 Destruction
- Goal: everything can be destroyed, everywhere, including large buildings and Anchors.
- Destruction is **server-decided and chunk-based**. The server tracks support chunks and replicates which are broken. Debris is cosmetic and simulated on clients.
- Large buildings are divided into support cells of about 4 m. Losing enough support triggers a staged collapse.
- Store damage as a list of changes against the zone's seed. Discard it at collapse. In Anchors, keep it until repaired.
- When a zone reaches its active-physics limit, queue further collapses. Never drop them.
- Navigation must update around destroyed and built structures.

### 9.3 Anchors and plots
**Claiming**
- A plot is claimed by building a **Claim Marker** on it, a special and very resource-expensive item. It is used up when placed.
- There is **no limit** on plots per player. Someone rich enough can own a whole Anchor.
- Starting cost: 200 steel, 100 concrete, 20 Military-tier parts and 500 Catalyst.

**Expiry**
- An owned plot with nothing built on it starts to expire. After **3 days** of real time, ownership is lost.
- Building anything on the plot stops and resets the timer. The Claim Marker itself does not count as a building.
- The timer runs while the owner is offline. Warn them in game when it starts and at login.
- When a plot expires, anyone can claim it with a new Claim Marker.

**Echo attacks**
- Echoes can enter and attack Anchors. An Anchor can be **completely wiped out**, leaving players to rebuild from scratch.
- No system protects an Anchor's last building, and nothing is rebuilt for free.
- After a wipe, plot owners keep their claims, but empty plots start the 3-day timer at once.
- Attacks come only from real Echoes that reached the Anchor, drawn by noise, food or a neighbouring Fade. Never script or spawn a raid.
- Banked items are safe from a wipe. Items in chests and other base storage are not (9.4).

### 9.4 Banks, storage and sun damage
**Banks**
- A **Bank** is a buildable item that works only in Anchors. It sends items to the **Orbital Station**, a space station outside the disaster.
- Banked items cannot be lost to Echoes, collapse, sun or other players. Only the character's final death deletes them.
- If a Bank is destroyed, its contents are still safe, but players need a working Bank to reach them.
- **[ASSUMPTION]** Any Bank in any Anchor opens the character's own storage, and any player can use any Bank they can reach. Sending and receiving is instant.

**Chests and base storage**
- When a chest or other container is destroyed, its contents drop to the ground. Anyone can take them.
- Echoes can also destroy loose items while attacking.

**Sun damage to loose items**
- Items on the ground in the open are slowly destroyed by the sun. It takes several in-game weeks: **24 to 48 real hours**, depending on quality and durability.
```
SurvivalHours = 24 + 12 * (Tier / 3) + 12 * (Durability / MaxDurability)
```
- Tier is 0 for Scrap, 1 Common, 2 Military, 3 Prototype. A worn-out Scrap item lasts 24 hours, a perfect Prototype item 48. Treat items with no durability as full.
- Hours are real time, counting day and night together. With a 2-hour day, this is 12 to 24 in-game days. Store it as in-game days if the day length changes.
- Time under a roof does not count. Damage already taken stays.
- Show it on the item: fading, then cracking, with orange light in the cracks.
- This applies everywhere, but outside Anchors a zone collapse destroys items first if it comes sooner.

## 10. Multiplayer

- Dedicated server is authoritative for timers, damage, loot, inventory, Catalyst, building and destruction. Clients send input and requests only.
- Prototype: 8 players. First public target: 40 per server. Larger worlds use several servers, each owning a region of zones.
- Groups: up to 6 players, with shared map markers.
- PvP is always on outside Anchors. Inside Anchors it follows the flag rules in 10.1.
- Validate every client request for distance, rate, cost and ownership.
- Loot is rolled on the server. Clients never receive the contents of unopened containers.
- Do not reveal exact zone timers to clients that have not earned them. Do not send the raw zone seed if it lets a client predict loot; use a separate secret seed for loot and spawns.

### 10.1 PvP inside Anchors
PvP is off by default. An attack does not start a fight; it gives the target the right to start one.

1. Player A attacks Player B. The hit does **no damage**, and A is **flagged to B**.
2. B sees who attacked and may answer at any time while the flag lasts.
3. **B starts the fight by attacking A.** That first attack also does **no damage**. From that moment PvP is on between A and B only. Every later hit does damage, and a death costs a life as normal (6.3). There is no countdown.
4. **If B never attacks A,** PvP stays off. A cannot force the fight.
5. The flag ends after **1 hour**, or as soon as either of them dies from any cause.

Rules:
- Flags belong to a pair of players and have a direction. A can be flagged to several players at once, each with their own timer and choice.
- Nobody else can hurt or be hurt by the pair, including group members. Area damage ignores everyone outside the fight.
- Only a direct hit by B on A starts the fight. B's area damage, traps and vehicles do not, so it cannot start by accident.
- B's answering attack does not flag B.
- Tell both players clearly, by sound and on screen, the moment PvP turns on.
- Flags last through leaving the Anchor and server restarts. Outside Anchors, normal PvP applies.
- **[ASSUMPTION]** Another attack by A on B resets the timer to 1 hour.
- **[ASSUMPTION]** The timer pauses while either player is offline, so A cannot log out to escape it.
- **[ASSUMPTION]** If the hour ends during a fight, PvP stays on until neither has damaged the other for 60 seconds.
- **[ASSUMPTION]** Players cannot damage plots they do not own inside Anchors, even during a fight. Echoes can.
- The server decides all flags and damage permissions. Flag length is a value in `server.json`.

### 10.2 Client delivery
The aim is a small client. Options, in order of preference:

1. **Native client (default).** Modular assets reused across many generated zones, with optional content downloaded on demand. The client renders. Meets the 5-10 GB target if the asset library is kept strict.
2. **Video streaming (optional).** Unreal's Pixel Streaming sends rendered video to a very small client. Every active player needs GPU capacity on the server, so cost grows with player count.
3. **Streaming Nanite data to a thin client (research only).** Unreal has no ready-made feature for this as of writing. It would need custom engine work, and the client would still need a renderer and a GPU. Do not build the game to depend on it.

Keep gameplay code independent of delivery method so option 2 can be added later.

## 11. Technical design

### 11.1 Modules

| Module | Responsibility | May depend on |
|---|---|---|
| `SolarVoidCore` | Pure rules: timers, Exposure, growth, attributes, lives, seeds, loot rolls. No actors or rendering | Engine core types only |
| `SolarVoidWorld` | Zones, generation, borders, streaming | Core |
| `SolarVoidCreatures` | Echo actors, AI, Echo records, travel logic, turning | Core, World |
| `SolarVoidPlayer` | Character, stats, abilities, inventory | Core |
| `SolarVoidBuild` | Building, support graph, destruction | Core, World |
| `SolarVoidNet` | Sessions, persistence, validation | All of the above |
| `SolarVoidUI` | HUD, menus | Reads state only |

Keep as much logic as possible in `SolarVoidCore`, so it can be tested without opening the editor.

### 11.2 Key types
```cpp
enum class EDeadZone : uint8 { None, Grey, Black };
enum class EZoneState : uint8 { Fresh, Settled, Overrun, Critical, Fade, Void };

struct FZoneCoord { int32 X; int32 Y; };

struct FZoneRuntimeState
{
    FZoneCoord Coord;
    FName      ProfileId;
    int32      Generation;
    int32      GeneratorVersion;
    FDateTime  CreatedUtc;
    FDateTime  CollapseUtc;
    FDateTime  RebuildUtc;
    EZoneState State;
    EDeadZone  DeadZone;
};

struct FPvpFlag
{
    FGuid  AttackerId;
    FGuid  TargetId;          // only the target may initiate combat
    float  SecondsRemaining;  // starts at 3600, pauses while either is offline
    bool   bCombatActive;
};

struct FEchoRecord
{
    FGuid      Id;
    FVector    Position;
    FZoneCoord HomeZone;
    int32      HomeGeneration;
    bool       bEscapedHome;   // true forever after leaving home
    uint8      Stage;
    float      Biomass;
    float      Health;
    FVector    Goal;
    FDateTime  LastUpdateUtc;
};
```

### 11.3 Engine approach
- Treat each zone as a runtime-loaded unit that can be added and removed on its own. Do not assume World Partition can handle regenerated zones; test this first in Milestone 1.
- Evaluate Unreal's PCG framework for prop and building placement. Keep layout decisions in C++.
- Consider the Gameplay Ability System for stats and abilities. Decide in Milestone 3 and record why.
- Use runtime navigation generated around players and active AI.
- Rebase or use large world coordinates for worlds beyond the prototype.

### 11.4 Persistence
- Store: accounts, characters, lives, inventories, banks, Anchor plots, zone runtime states, zone change lists, Echo records, PvP flags, memorial slots, account cosmetics, loose items with sun damage, and Orbital Station storage.
- Development: SQLite or local save files. Production: PostgreSQL behind a small service.
- Catalyst and item transfers are atomic transactions with unique IDs, to prevent duplication.
- Version every saved structure and support migration.

### 11.5 Budgets

| Budget | Target |
|---|---|
| Client frame rate | 60 fps at 1080p on a mid-range PC |
| Server tick | 30 Hz with 40 players |
| Zone generation | Under 10 s, off the game thread |
| Longest hitch during a zone swap | Under 50 ms |
| Full-simulation Echoes per server | 200 |
| Echo records per server | 50,000, under 2 ms per tick |
| Bandwidth per player | Under 256 kbps average |
| Client install | 5-10 GB |

## 12. Data files

Keep balance data as text in `Data/`, imported to data tables by script and validated in automated tests.

```
Data/
  zones.json          types, lifetimes, density
  zone_profiles.json  profile per coordinate
  echoes.json         stages, stats, thresholds
  biomass.json        feeding values
  progression.json    attribute costs, kill progress, lives
  sun.json            day length, Exposure rates
  abilities.json
  weapons.json
  items.json
  recipes.json
  loot_tables.json
  building.json       pieces, materials, support
  server.json         time scale, zone lifetimes, day length, PvP, plot expiry, player limit
  sun_damage.json     item survival times
  visuals.json        maps each gameplay object to its model, sound and effects
```

Validation must catch missing references, negative values, thresholds out of order and loot tables with no weight.

## 13. Interface and presentation

- **HUD:** Health, Stamina, Stability, carried Catalyst, lives remaining, noise indicator, zone state. In Anchors, also active PvP flags with time left, and a clear signal when PvP turns on.
- **Map:** zone grid, colour-coded state, Void areas, known crossings.
- **The Fade:** colour drains, ambient sound dulls, and a countdown appears. Never signal it by colour alone.
- **Audio:** each Echo stage has its own sound, because players will often hear them first.
- **Art direction:** realistic but unstable, with visible seams between zones.
- **The Ringed Sun is the main visual image.** It looks almost eclipsed: a black-hole-like centre that gives no light, with light bending at its edge and an uneven, burning orange glow around the outside.
  - Daylight is dim, low-contrast orange with long shadows. Silhouettes against the rim are a signature shot.
  - Night is cold and dark, so relief from the sun also means poor visibility.
  - Show Exposure on people through eyes and skin catching the orange light, more strongly as they near turning.
  - Build it as a sky material plus a directional light driven by the global clock. Test that enemies stay readable in orange light.
- **Accessibility:** remappable controls, subtitles, colour-blind modes, text scaling, reduced camera shake.

### 13.1 Placeholder art
Final art is being worked out separately with an artist. Until then, models only need to be **easy to tell apart**.

| Object | Placeholder |
|---|---|
| Echo stages 1-6 | Capsule-based figures of clearly increasing size, each with its own colour, shape feature and floating stage number |
| Person, Exposure rising | Human figure shifting from white to orange |
| Player | Blue figure with name label |
| Zone types | One ground colour each |
| Building materials | One flat colour each |
| Loot, Catalyst, claims | Simple icons on coloured boxes |

- Gameplay code never refers to a model directly. It looks up an ID in `visuals.json`.
- Collision, hit areas, eye height and movement size come from data, not from the model.
- Debug labels can be switched off.
- Replacing a placeholder must need no code change.
- Keep a list in `ART_NEEDED.md` of every placeholder, with its size, required animations and purpose, for the artist.

## 14. Milestones

Each milestone must be playable or testable before the next begins.

### M0: Project setup
- Unreal C++ project, modules from 11.1, source control with Git LFS, automated test runner, data import and validation.
- Dedicated server target, with two clients able to connect and see each other move in first person.
- Create `CLAUDE.md` with build, test and run commands, conventions, and a pointer to this file.
- **Done when:** the project builds from the command line and one test per module passes, and two clients connect to a dedicated server.

### M1: World prototype
- Runs on a dedicated server with 2 clients.
- 5x5 grid, 256 m zones, three types plus an Anchor, Grey and Black Zones, independent timers, day/night clock, border building collapse, full lifecycle, grey-box terrain and buildings.
- **Done when:** the same seed gives the same layout hash; a new generation gives a different one; all border rules pass across 1,000 seeds; five forced failures create the right dead zone; two neighbours with equal timers collapse together; a cut building ends in identical rubble with and without the animation; zones swap repeatedly for one hour without a crash or steady memory growth.

### M2: Echoes
- People, Exposure and turning, Stages 1-3, feeding, noise, travel logic, border crossing, water avoidance. Placeholder art.
- **Done when:** an untouched zone gets more dangerous with age; people turn far more slowly at night; every Echo traces back to a person or animal; no Echo travels further than its speed allows or crosses water; stage limits hold at home and lift after escape; changing simulation level preserves each Echo.

### M3: Survival and progression
- Health, Stamina, Stability, Catalyst, lives, use-based attributes, level, three abilities, three weapons, basic inventory, respawn rules, memorial slot. Place one ready-made Bank in the prototype Anchor. Grant new characters with an admin command.
- **Done when:** a player can complete the core loop and bank Catalyst; melee, running melee and firearms raise the right attributes; level always equals total attributes / 10, rounded down; respawns happen only in Fresh zones of the same Region; logging into a reset zone kills; a new character shows 99 remaining; at 0 remaining the character is still playable; dying at 0 leaves only the memorial.

### GATE: Is it fun?
Playtest M3 with at least 5 people for an hour each. Do they argue about when to leave a zone? Do deaths feel brutal but understandable? If not, fix the core loop before going further.

### M4: Full multiplayer
- Dedicated server, 8 players, server validation, persistence, groups, PvP and Anchor flags.
- **Done when:** 8 clients play for 2 hours at 100 ms simulated latency; a server restart keeps correct timers, inventories and flags; in an Anchor, an attack does no damage, only the target can start combat, their answering hit does no damage and later hits do, a third player is never affected, and the flag clears after 1 hour or on either death.

### M5: Building and destruction
- Modular building, support graph, chunk-based destruction, Anchor plots, claims, expiry, Echo attacks on Anchors, Banks, chests, sun damage to loose items.
- **Done when:** a five-storey building can be brought down, looks the same to all players in terms of blocking geometry, and stays within budget; Echoes can wipe out an Anchor, banked items survive it, and chest contents end up on the ground; loose items last 24-48 real hours by quality and durability, and longer under a roof; an empty plot is lost after 3 days, and building on it resets the timer.

### M6: Content and full systems
- All zone types, Stages 4-6, all abilities, crafting, vehicles, survivor NPCs, 1,000 m zones, final art and audio.

### M7: Scale and delivery
- 40 players, multiple region servers, on-demand content, optional Pixel Streaming trial with measured cost per player.

### M8: Real Earth
- Offline profile pipeline, one real city region first, then wider coverage.

### M9: Release preparation
- Store for extra characters and cosmetics, balance, anti-cheat, moderation tools, accessibility, legal review, closed beta.

## 15. Main risks

| Risk | Response |
|---|---|
| Scope is large for a small team | Hold to the gate after M3. M0-M3 is a complete small game |
| Runtime zone swapping causes hitches | Prove it in M1 before anything depends on it |
| Replicated destruction is expensive | Chunk-based state, cosmetic debris, hard limits |
| 1:1 Earth needs huge data | Offline profiles, simulate only active zones, one region first |
| Thin-client rendering costs too much | Native client by default |
| Brutal rules drive players away | Keep them, but make every death explainable: clear warnings, readable threats, a death report |
| One group owns a whole Anchor and shuts others out | Allowed by design; high claim cost, several Anchors per Region, and watch it in playtests |
| One cheap block holds a plot forever | Consider a minimum build size if players abuse it |
| Paid characters lost to bugs, cheats or griefing | Death logs, proven-fault restoration, strong anti-cheat, legal review |
| Thousands of persistent Echoes cost too much | Compact records, coarse graph, updates spread over frames |
| A group clears a Region and it feels empty | Rebuilds bring new people; tune population and lifetimes |
| Too close to existing works | Section 2 rules and legal review |

## 16. Open decisions for the owner

None of these block Milestone 0.

1. What does an extra character cost?
2. Items marked **[ASSUMPTION]** still need confirming before the milestone that builds them.
3. Get a trademark check on "Solar Void" before any public announcement.

## 17. First prompt for Claude Code

> Read GAME_SPEC.md in full. Then list any contradictions or missing information that would block Milestone 0, check which Unreal Engine version is installed, and propose a plan for Milestone 0 only. Wait for my approval before writing code.
