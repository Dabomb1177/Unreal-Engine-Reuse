# RoundDirector

Runs a round-based survival match for 1 to 8 players (16 at most). It decides when rounds start and end, how many enemies
of which kind come, how strong they are, where they appear, when players get a breather, and what is dropped. A round can
always end, even when enemies vanish, get stuck or cannot reach anyone.

## Use it

1. Add a **Round Director Component** to your game state (Blueprint: Add Component).
2. Set its **Enemy Class** to a character that chases players.
3. Place **Round Spawn Point** actors on the floor. Without any, random places on the navigation mesh are used.
4. When an enemy dies, on the server, call **Report Enemy Killed**.
5. Bind **On Enemy Spawned** and give the enemy `Spawn.Health`. Walking speed is already set on characters.

The match starts by itself with the first player. In C++:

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

- **Respawns players.** Bind `OnRoundEnded` on the server. A player with a new pawn is fighting again.
- **Says who is down.** `SetPlayerCondition(Player, Down)`, then `Automatic` once revived. Without this, a player with a
  pawn is fighting and one without is dead. When nobody has been fighting for `GameOverDelay`, the match is lost.
  A player whose player state is a spectator does not take part, so report `Dead` if your game marks dead players that way.
- **Opens zones.** Give spawn points a `Zone`, list the ones that start closed in the tuning's `ClosedZones`, and call
  `SetZoneOpen(Zone, true)` when the door opens.
- **Reports busy enemies.** One that stands still on purpose, such as at a barrier, is replaced as stuck after 15 s unless
  you call `ReportEnemyActivity` or set `bStandsStill` on its archetype. Hurting a player counts as activity.
- **Optionally reports** ammunition (`SetPlayerAmmo`, 0 to 1) and near misses (`ReportNearMiss`) for better pacing, and
  damage (`ReportPlayerDamage`) if it does not go through the engine's damage functions.

### HUD, on every machine

`GetInfo()` has `Phase`, `Round`, `Special`, `NextSpecial`, `EnemiesRemaining`, `EnemiesKilled` and `Result`;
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
| `Spawning` | never within 700 cm on the same floor; best 1500 to 3500 cm away along the path; in view only after 15 s without a hidden point |
| `Watch` | replaces enemies stuck for 15 s or far from everyone for 60 s |

Pacing only delays enemies. It never changes how many come, and only harm earns a breather, so training a horde without
being hit does not. Each player has their own stream of enemies, so somebody who hides does not send theirs to the others.

For a pool, subclass the component and override `SpawnEnemy` and `RemoveEnemy`. `SaveMatch` and `LoadMatch` turn the whole
match into bytes and back; living enemies are spawned again at full health. Equal seeds plan equal rounds.

## Multiplayer

The server owns everything. Every function that changes something returns false on a client, so a client's wish has to go
through your own server function. Clients get one replicated value, which late joiners receive in full. If several changes
arrive at once, a client gets the events for the newest state only: use them for effects and `GetInfo()` for display.
Enemy and drop classes must replicate themselves. Single player, listen servers and dedicated servers are set up the
same way. An empty dedicated server waits, then starts a new match for the next players. A player who leaves and returns
keeps their pacing, and the round shrinks and grows with the number of players.

## How to tell it works

- `RoundDirector.Report` in the server's console prints the round, the exact enemy count, spawn points and every player.
- `RoundDirector.SkipTo 20` tests a late round.
- The log category `LogRoundDirector` warns about every enemy that was written off. That always means a problem in the
  map or the enemy class, such as a place players can reach and enemies cannot.
- `python3 reuse.py core-test RoundDirector` plays thousands of simulated matches. `python3 reuse.py test RoundDirector`
  runs the `Reuse.RoundDirector` tests in Unreal.

## Limits

- It does not move enemies, apply health, revive players or keep score.
- An enemy destroyed without `ReportEnemyKilled` counts as killed only if a player hurt it through the engine's damage in
  the last 10 s. Otherwise it comes back, at most about twice per enemy. A corpse left lying unreported is replaced as stuck.
- Players nobody can reach get free rounds: after 45 s with nothing alive and no usable spawn point, the round is over.
- Paths use the level's default navigation agent. A very large enemy needs its own spawn points (`OnlyArchetypes`).
- Without navigation, straight distances are used and reachability is not checked.
- A spawn point that moves needs `RefreshPoint`.
- One director per world.
