# RoundDirector

Runs a round-based survival match for 1 to 8 players (16 at most). It decides when rounds start and end, how many enemies
of which kind come, how strong they are, where they appear, when players get a breather, and what is dropped. A round can
always end, even when enemies vanish, get stuck or cannot reach anyone, but only rounds that were fought count.

## Use it

1. Add a **Round Director Component** to your game state (Blueprint: Add Component).
2. Set its **Enemy Class** to a character that chases players.
3. Place **Round Spawn Point** actors on the floor. Without any, random places on the navigation mesh are used.
4. When an enemy dies, on the server, call **Report Enemy Killed** before any death animation.
5. Bind **On Enemy Spawned** and give the enemy `Spawn.Health`. Walking speed is already set on characters.

The match starts by itself with the first player who has a pawn. In C++:

```cpp
// MyGameState constructor
Rounds = CreateDefaultSubobject<URoundDirectorComponent>(TEXT("Rounds"));
Rounds->EnemyClass = AMyZombie::StaticClass();

// AMyZombie, on the server
if (URoundDirectorComponent* Rounds = URoundDirectorComponent::Get(this))
{
	Rounds->ReportEnemyKilled(this, KillerController);
}
```

`Build.cs` needs `"RoundDirector"`. Blueprint gets the component anywhere with **Get Round Director**.

### What the game still does

- **Respawns players.** Bind `OnRoundEnded` on the server, and respawn everybody before you call `StartMatch` again or
  when `OnInfoChanged` shows `Warmup`. A player with a new pawn is fighting again.
- **Says who is down.** `SetPlayerCondition(Player, Down)`, then `Automatic` once revived. Without this, a player with a
  pawn is fighting and one without is dead. When nobody has been fighting for `GameOverDelay`, the match is lost.
  A player whose player state is a spectator does not take part, so report `Dead` if your game marks dead players that way.
- **Opens zones.** Give spawn points a `Zone`, list the ones that start closed in the tuning's `ClosedZones`, and call
  `SetZoneOpen(Zone, true)` when the door opens.
- **Reports busy enemies.** One that stands still on purpose, such as at a barrier, is replaced as stuck after 15 s unless
  you call `ReportEnemyActivity` or set `bStandsStill` on its archetype. Hurting a player counts as activity. Nothing to
  do with HordeNav and AntiStuck on the enemy, see below.
- **Optionally reports** ammunition (`SetPlayerAmmo`, 0 to 1) and near misses (`ReportNearMiss`) for better pacing, and
  damage (`ReportPlayerDamage`) if it does not go through the engine's damage functions.

### HUD, on every machine

`GetInfo()` has `Phase`, `Round`, `Special`, `NextSpecial`, `EnemiesRemaining`, `EnemiesKilled`, `bPlayAgain` and `Result`;
`GetCountdown()` has the seconds to the next round. Read them once when the widget is created, then bind `OnInfoChanged`,
`OnRoundStarted`, `OnRoundEnded`, `OnSpecialRoundAnnounced` and `OnGameOver`. On the server there are also
`OnEnemySpawned` and `OnDrop`.

## Tune it

Create a data asset of class **Round Director Tuning** and set it as the component's `Tuning`. Every field has a tooltip.
Distances are in cm, times in seconds. Values that cannot work are repaired and logged when the match starts.

| Group | Default |
| --- | --- |
| `Budget`: points per round, one enemy costs 1 | 6 in round 1, +2.5 a round up to 300, +50% per extra player |
| `Concurrent`: alive at once | 16, +1 a round up to 28, +25% per extra player, never above `MaxConcurrent` 64 |
| `Health` | 150, +100 a round, +2% compounding after round 10, at most 2,000,000 |
| `SpawnInterval` | 2 s, 5% less each round down to 0.1 s, 10% less per extra player |
| `Speeds` | 120, 230, 380 and 520 cm/s, the faster ones phased in from rounds 2, 5 and 12 |
| `Archetypes` | one, called Basic: cost, unlock round, weight, caps, cooldown, health and speed scale |
| `Specials` | none: first round, gap range, scales, allowed archetypes, boss |
| `Drops` | none: 3% per kill, 4 a round, 5 s apart; drawn from a shuffled bag, never where players cannot walk |
| `Pacing` | hurt players get 8 to 25 s at a quarter of the spawn speed, at most once per 25 s |
| `Spawning` | never within 700 cm on the same floor; best 1500 to 3500 cm away along the path; in view only after 15 s without a hidden point, from 2000 cm on, and after 30 s from any distance; at most 16 path searches per update |
| `Watch` | replaces enemies stuck for 15 s or far from everyone for 60 s, three times later while in view |

### Enemies that stand still

Once an enemy has stood for 2 s, the director asks its components why. It finds them by their functions, so it needs no
plugin, and your own components can have the same ones (all `BlueprintPure`, all return bool):

| Function | Offered by | Meaning |
| --- | --- | --- |
| `GetWantedMove(FVector&, FVector&, float&)` | HordeNav | false: it is meant to stand, in a queue, in an attack, or held. It gets twelve times `StuckSeconds`, not for ever, so that no mistake holds up a round. A negative last number means that it has no way: no extra time |
| `IsQueued()` | AntiStuck | it stands behind others. The same as above, for enemies that follow paths |
| `IsRecovering()` | AntiStuck | it is stuck and being freed: three times `StuckSeconds` |
| `HasGivenUp()` | AntiStuck | true: nothing could free it. A third of `StuckSeconds`, so it is replaced as soon as nobody sees it. False, and `GetWantedMove` is true: somebody looks after it, three times `StuckSeconds` |

Pacing only delays enemies. It never changes how many come, and only harm earns a breather, so training a horde without
being hit does not, nor does damage that players do to themselves or each other. Each player has their own stream of
enemies, so somebody who hides does not send theirs to the others.

### Rounds that do not count

After 45 s with nothing alive and no usable spawn point (`StarveSeconds`), the rest of the round is let go. So are enemies
that were replaced too often, and classes that cannot spawn. If more than a tenth of the round (`FreeShare`, one enemy at
least) or a boss was let go, the round ends without counting: `bPlayAgain` is true during the intermission, `OnRoundEnded`
is not called, the dead stay dead, and the same round comes again as an ordinary one, without what could not spawn. It has
only as many enemies as were let go (all of them after a boss) and shares the first try's limit on drops, so standing on
a roof neither wins rounds nor farms them, and a boss that fits nowhere holds nobody up. A map where nothing can ever spawn
repeats its first round, with a warning each time. Tell players why with `bPlayAgain`. `FreeShare` 1 lets every round count.

For a pool, subclass the component and override `SpawnEnemy` and `RemoveEnemy`. `SaveMatch` and `LoadMatch` turn the whole
match into bytes and back; living enemies are spawned again at full health. Equal seeds plan equal rounds.

## Multiplayer

The server owns everything. Every function that changes something returns false on a client, so a client's wish has to go
through your own server function. Clients get one replicated value, which late joiners receive in full. If several changes
arrive at once, a client gets the events for the newest state only: use them for effects and `GetInfo()` for display.
Enemy and drop classes must replicate themselves. Single player, listen servers and dedicated servers are set up the
same way. A player who joins in the middle of a round gets `OnRoundStarted` for it. An empty dedicated server waits, then
starts a new match for the next players, also after a defeat. A player who leaves and returns within `AbandonSeconds` finds
the match as it was. The round shrinks and grows with the number of players, and somebody who has just arrived has
`NobodyReadySeconds` to get a pawn before the match can be lost.

Map travel ends the match, because the component goes with its game state. To take it along, call `SaveMatch` before and
`LoadMatch` after. A player who possesses an enemy counts as dead until they have another pawn.

## How to tell it works

- `RoundDirector.Report` in the server's console prints the round, the exact enemy count, spawn points and every player.
- `RoundDirector.SkipTo 20` tests a late round.
- The log category `LogRoundDirector` warns when enemies are let go because nothing could spawn, and when a round does not
  count. That means a problem in the map or the enemy class, such as a place players can reach and enemies cannot.
- `python3 reuse.py core-test RoundDirector` plays thousands of simulated matches. `python3 reuse.py test RoundDirector`
  runs the `Reuse.RoundDirector` tests in Unreal.

## Limits

- It does not move enemies, apply health, revive players or keep score.
- An enemy destroyed without `ReportEnemyKilled` counts as killed only if a player hurt it through the engine's damage in
  the last 10 s. Otherwise it comes back, at most about twice per enemy. A corpse left lying unreported is replaced as stuck.
- One player on a spot nobody can reach still counts for the number of enemies. The others get no more at once than
  before, so they fight longer, not harder.
- A dead player who leaves and joins again is alive if your game mode gives them a pawn at once.
- A door that opens without `SetZoneOpen` is noticed late, because closed paths are asked for again only now and then.
- Paths use the level's default navigation agent. A very large enemy needs its own spawn points (`OnlyArchetypes`).
- Without navigation, straight distances are used and reachability is not checked.
- A spawn point that moves needs `RefreshPoint`.
- One director per world.
