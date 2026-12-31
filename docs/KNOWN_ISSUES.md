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

## 3. The 50,000-record budget test is at its limit on this machine

- **Seen:** M6.1. `SolarVoid.Creatures.Life.Budget50000Records` needs a mean under 2 ms per tick. The committed M5
  code measured 1.84, 1.97 and 1.84 ms here; M6.1 measured 1.77-2.07 ms. So it fails now and then on run-to-run
  noise, not because M6.1 added cost.
- **Next:** profile the travel logic (`FSVLifeSim::TravelUpdate`, `Near`) for a real margin, or run the test on a
  quiet machine. The budget is not loosened.
