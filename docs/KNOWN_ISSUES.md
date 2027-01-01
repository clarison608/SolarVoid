# Known issues

Open problems that are worked around or intermittent. Add an entry when a problem is left open; move it to
`DECISIONS.md` (or delete it) when it is fixed.

## 1. Remote players drift on clients (cause unknown)

- **Seen:** since M4, in every net test. On a client, another player's copy that stands still on the server sits
  2-23 m away from the server's position, always whole metres along one axis (for example X 64600 on the server,
  65500 / 65700 / 66400 on the client, Y and Z exact). The replicated location (`GetReplicatedMovement().Location`)
  is right; the actor is not, and the server sends nothing new while the body stands still.
- **Effect before the workaround:** the restart test's A chased a B that was not there (failed 7 of 8 runs in M5);
  PvP failed now and then the same way.
- **Ruled out:** incremental GC (fails with it off too); the M5 Echo changes (fails without them on some runs, and
  the committed M5 code without them also showed it); the engine pushing the proxy out of an overlapping character
  (`SVProxyPush` never fired in the failing restart runs); zone ground as a moving base (zone ground is Static since
  b9c0811, still seen).
- **Workaround (b9c0811):** `USVMovementComponent::SimulatedTick` puts a still proxy back at the replicated location
  when it is more than `player.json` `remote_bodies.drift_cm` (50) away, checked every `check_s` (0.5 s). Each
  correction logs `SVProxySnap: <actor> was N cm from where the server has it standing (from -> to)`. 2-7 per net
  test.
- **Leads:** the offsets are whole metres and only on one axis, which looks like a position set somewhere from a
  grid (spawn spots are on a 2 m grid, teleports on 1 m) rather than physics. Check what on the client sets a
  remote character's location after its first replication (spawn, `TeleportTo` from the admin command and its
  client-side handling, `OnRep_ReplicatedMovement` order against `ReplicatedBasedMovement`). Life characters
  (`ASVLifeCharacter`, default movement component) may have the same problem and have no snap.

## 2. PvP net test fails now and then

- **Seen:** M4 and M5, about 1 run in 3 (b9c0811: 2 of 3 passed). Last failure: `C ended up in a fight (role C)`,
  with A and B timing out at steps 5 and 7. The logs were overwritten by the next test before they were read.
- **Possibly** the same drift as issue 1 (a swing at a copy in the wrong place reaching C), but not confirmed.
- **Next time:** keep the logs (`RunNetTest.ps1 -Pvp`, then copy `Saved/Logs/Scripts/NetTest_*.log` before the next
  test) and read the server's `SVPvpHit` lines for who hit C, and the clients' `SVProxySnap` lines.
- **M7.2, logs kept:** not drift. C was swinging at B from 95 cm while A stood 68 cm from C, beside B; C's copy of A
  was exactly where the server had it (no `SVProxySnap`). The server's swing met A first, so C attacked A. The test's
  `SwingAt` now steps sideways while any third player stands within 60 degrees of the target and no farther than it.
  Leave this entry open until a few PvP runs pass in a row.

## 3. The Build test can die to a passing Echo

- **Seen:** M6.4 regression, 1 run of 2. `build check step 6: died before the blast check`. The server logged
  `SVDeath: netc0 ... died at Zone (3, 2): Echo, stage 1 (Faint)`. The rerun passed.
- **Cause:** the Build test does not keep Echoes away while client 0 waits in zone (3, 2). This is a test problem, not a
  game bug.
- **Fix when it recurs:** clear Echoes near the clients at the start of the Build test (as the Arsenal and Craft tests do
  by teleporting first), or turn Echo spawning off for that run.
- **M6.7:** recurred once (a profiled run). The Build check now kills Echoes within 50 m of each waiting client every 5 s
  (`sv.Life.ClearEchoes x y radius_m`, test only) until the blast check. Delete this entry if it does not recur.

## 4. The Build test's client frame budget is broken by a garbage collection now and then

- **Seen:** M6.7 regressions, 2 runs of 5: a client's "longest frame while structures changed" was 51.1 and 53.2 ms
  (budget 50); the server and the other client were fine. A profiled run shows both frames over 50 ms on the clients
  were one garbage collection: about 44 ms of reachability marking in one frame (`GC Mark Time`), although incremental
  GC is on.
- **Cause (not found):** why that collection ran its marking in one frame instead of 3 ms slices. M6.7 adds components
  (ground tiles: 16 per 256 m zone instead of 1; shape components split at 400 bodies), which may have made it longer.
- **Leads:** check whether it is a full (non-incremental) collection forced by something (level streaming, a purge, the
  engine's object-count trigger); `gc.TimeBetweenPurgingPendingKillObjects`; count UObjects before and after M6.7.

## 5. The Vehicle test's car is sometimes stopped by a parked vehicle

- **Seen:** M6.7 regressions, 2 runs of 5 (then 3 passes in a row): step 7, the car crashed at 9-15 m/s on its way to the
  Faint and stayed pinned. Parked vehicles' types come from the server's secret seed, so which spots hold a car changes
  from run to run.
- **Done:** the car backs off for 1.5 s when pinned for 2 s; `SVVehicleCrash` now logs what the server's wall check
  meets ahead (actor, component, point), to confirm the obstacle next time.
- **Fix when it recurs:** clear vehicles near the ram path first (as the test clears Echoes), or pick a path with no spots.

## 6. Iris warns about modules loaded after replication started (editor-hosted runs only)

- **Seen:** M7.2, every net test run under Iris: `FInternalNetSerializerDelegates::BroadcastLoadedModulesUpdated()
  called while there are 1 active ReplicationSystems. If polymorphic types are registered we may have corrupt data.`
  3-7 times per run, on clients and server.
- **Why:** the test servers and clients are the editor binary; it loads editor start-up scripts and the `Voice` and
  `GameplayDebugger` modules after the first connection. A packaged client loads its modules at start.
- **Effect so far:** none seen (zone hashes match, the regression passes). This project registers no polymorphic net
  types of its own.
- **Check:** the packaged client (M7.5) should not log it. If it does, or a polymorphic type shows corrupt values,
  load the late modules at start.

## 7. The Survivor test can credit another survivor's kill to the recruit

- **Seen:** once in 7 full regressions (M7.3, file mode): `server log has no 'recruit kill'`. The client reported "the
  Faint came and is gone (the recruit shot it)", but the server shows the recruit never fired; Anchor survivors (Voos,
  Bana) killed stage 1 Echoes at that moment. A rerun passed.
- **Why:** the client only waits for the Faint to die; the Anchor's own survivors fight Echoes too.
- **Effect:** the test only (the game behaved correctly).
- **Fix if it repeats:** spawn the Faint where only the recruit can reach it first, or have the client wait for the
  server's `recruit of` kill line instead of the Faint's death.

Seen once more in the M7.4 regression (2027-01-01) in another form: step 14 (dismissing the recruit) timed out after 75 s with no panel or message; the rerun passed. Border mode was off in that run, so the M7.4 changes are not involved as far as I can tell.

## 8. A player handed to another Region must connect to that Region's server next time

After a border handoff the character's account lock and saved position belong to the new Region's server. If the
player quits there and later connects to the old server's address, the old server refuses them ("playing on another
server" while the lock lasts) or, once it lapses, logs them in with the position saved in the other Region (they wait
for a zone this server does not have). There is no login service yet that sends a player to the server running their
character's Region. Until one exists (M7.5 client work or later), tests connect to the right server by hand.
