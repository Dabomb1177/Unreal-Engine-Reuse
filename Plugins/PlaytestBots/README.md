# PlaytestBots

Bots play a level unattended through the project's own player pawn. They explore, fight, buy, jump at
walls and lean into corners, and leave a ranked list of problems with the shortest steps found to
reproduce each: places where players get stuck, trapped or fall out of the world, spots no enemy can
reach, places without a way to them, enemies that hang, unfair damage, rounds that suddenly kill,
soft locks, slow places, freezes, growing memory and crashes.

## Use it

Enable the plugin and start the game with a level and a number of bots.

**Short check, 5 minutes, no graphics** (one line; `UnrealEditor` instead of `UnrealEditor-Cmd.exe` on Linux):

```
UnrealEditor-Cmd.exe C:\MyGame\MyGame.uproject /Game/Maps/Diner -game -unattended -nullrhi -nosound -log -PlaytestBots=4 -PlaytestMinutes=5 -PlaytestSeed=1 -PlaytestBuild=abc123
```

**A whole night** (PowerShell). Other seeds take other ways, and a crash costs only its own run. With
graphics, so that frame times mean something:

```
foreach ($Seed in 1..8) {
  UnrealEditor-Cmd.exe C:\MyGame\MyGame.uproject /Game/Maps/Diner -game -unattended -windowed -ResX=1280 -ResY=720 -nosound -log -PlaytestBots=4 -PlaytestMinutes=60 "-PlaytestSeed=$Seed" -PlaytestBuild=abc123
}
UnrealEditor-Cmd.exe C:\MyGame\MyGame.uproject -game -unattended -nullrhi -log -PlaytestMinutes=0
```

The last line plays nothing and writes the reports again, which matters when the last run crashed.

| Exit code | Meaning |
|---|---|
| 0 | Nothing serious |
| 1 | Serious problems, see the report |
| 2 | Could not run: no bot got a pawn that stands on the ground within 60 s |
| other | The game crashed. The next run or `-PlaytestMinutes=0` puts it in the report |

**Results**, in `Saved/PlaytestBots`:

- `<Map>.md`: short, most serious first. Read this.
- `<Map>.json`: everything. `problems[]` has `id`, `kind`, `rank`, `serious`, `location`, `detail`,
  `start` and `steps` (input to hold and for how long) and `instructions`; `changes[]` has what is worse
  or better than in the previous build and the chance that it is luck.
- `Runs/*.run`: one small file per run. Keep them: ids, first and last sighting and the comparison
  between builds come from there.

From Blueprint: `Get Game Instance` > `Get Subsystem (Playtest Subsystem)` > `Start Run`, and bind
`On Finished`. From the console, also in Play In Editor: `Playtest.Start PlaytestBots=4 PlaytestMinutes=5`
and `Playtest.Stop`. In C++:

```cpp
#include "PlaytestSubsystem.h" // "PlaytestBots" in Build.cs

FPlaytestOptions Options;
Options.Bots = 4;
Options.Minutes = 5;
GetGameInstance()->GetSubsystem<UPlaytestSubsystem>()->StartRun(Options);
```

| Argument | Default | |
|---|---|---|
| `-PlaytestBots=` | 4 | Players in all, up to 64. In a standalone game the local player is the first |
| `-PlaytestMinutes=` | 10 | Of game time. Shortening the recordings comes on top |
| `-PlaytestSeed=` | 1 | |
| `-PlaytestBuild=` | engine build version | Name of the build. Pass the commit, or builds cannot be compared |
| `-PlaytestWorstSkill=`, `-PlaytestBestSkill=` | 0.2, 0.9 | 0 first-time player, 1 expert. The bots spread between |
| `-PlaytestFolder=` | `Saved/PlaytestBots` | Full path |

## Tell it about your game

Without any of this the bots explore, and find holes, traps, stuck spots and slow places. The rest needs
to know where the game keeps things. **Read the log line `What the bots know about this game`** ten seconds into
a run: whatever says `NOT FOUND` is missing, unless your adapter supplies it.

Everything is in Project Settings > Plugins > Playtest Bots (`DefaultGame.ini`, section
`[/Script/PlaytestBots.PlaytestSettings]`). Setting a list replaces its defaults.

| Setting | Default | |
|---|---|---|
| `HealthNames`, `MaxHealthNames`, `AmmoNames`, `MaxAmmoNames` | `Health`, `MaxHealth`, `Ammo`, ... | Numbers on the pawn, its components, player state, controller or what is attached to it. `Stats.Health` reaches into a C++ struct |
| `DeadNames`, `DownNames` | `bIsDead`, `bIsDowned`, ... | Flags |
| `StageNames` | `Round`, `Wave`, ... | Number on the game state. Without it there are no soft locks and no difficulty by round |
| `Buttons` | `StartFire`/`StopFire`, `Interact`, `Reload`, `StartSprint`/`StopSprint`, ... | Functions to call: `UFUNCTION()` in C++ or custom events, without parameters. Jump and crouch use the character's |
| `Interests` | actor tags `PlaytestHeal`, `PlaytestAmmo`, `PlaytestUpgrade`, `PlaytestObjective` | What players want: tag or class, kind, worth 0 to 1. Each must also be reachable |
| `GoalTag` | `PlaytestGoal` | Tag for other places that must be reachable. Player starts must be too |
| `EnemyClasses` | empty | Empty: every pawn with a controller and no player state |
| `EnemyReach` | 150 cm | Feet to feet. Too low a value makes safe spots out of places where enemies do hit |
| `bEnemiesAlwaysHunt` | on | Off for games whose enemies stand guard |
| `bBotsCountAsPlayers` | on | `IsPlayerControlled()` is true for bots |
| `RespawnSeconds` | 10 s | Then a dead bot is restarted by the game mode, unless the game did it |
| `FrameBudget` | 33.4 ms | |
| `SafeSpotSeconds`, `SafeSpotEnemies` | 10 s, 2 | |
| `EnemyStuckSeconds` | 20 s | Far from all players. Longer than anything enemies stop for, such as tearing down a barricade |
| `SoftLockSeconds` | 180 s | Without a change of round, score or number of enemies |
| `SeriousSeverity` | 50 | Of 100. From here on a problem fails the run |
| `AcceptedProblems` | empty | Ids that are meant to be so |
| `ReplayMinutes` | 10 min | Most time for shortening recordings |

What names cannot express goes into a subclass of `PlaytestGameAdapter` (Blueprint or C++), chosen as
`Adapter`. Override only what differs: `DescribePlayer` (for example for gameplay attributes), `IsEnemy`,
`GatherThreats`, `GatherInterests`, `GetProgress`, `PressButton`, `ReleaseButton`, `Respawn`, `Look`,
`Move`, and `PrepareReplays` to stop the enemies while recordings are replayed.

## Multiplayer

Everything runs in the process that was given the arguments, and nothing is replicated by the plugin.

- **Dedicated or listen server**: add `-server` (or `?listen` after the map). Bots are server-side
  players with a controller, a player state and the game mode's default pawn; clients see them as
  ordinary characters.
- **Standalone** (`-game`): the first bot is the real local player, the others are as on a server.
- **Client**: `-PlaytestBots=1` with the server's address as the map plays the local player through real
  prediction and corrections. A client cannot move its player at will, so recordings are not shortened.

Clients cannot start or influence a run on the server. Shipping builds contain no playtests.

Bots on a server have no `PlayerController`. Enemies that look for one ignore them: let enemies go
through the game state's `PlayerArray`, or run standalone.

## How to tell it is working

- The log says `Playing <Map> with N bots`, then each problem as it is found, then `Playtest done`.
- `area_covered_m2` in the report grows with the minutes, and `fully_explored` becomes true in the end.
  "Unreachable" is only judged then.
- Plant a problem: delete a piece of floor. A short check should report `FellOutOfWorld` beside it.
- Automation tests: `Reuse.PlaytestBots.*`.

## Limits

- The pawn has to walk: something with a movement component that knows the ground, as every `Character`.
  Vehicles, ladders and climbing are not explored. Bots drive the pawn and named functions, not input
  assets, so key bindings and menus are not tested. The level must be playable right after loading.
- The same seed gives the same decisions only if the game does the same, which games with physics and
  frame-dependent AI do not. Findings therefore say how many of the last replays showed the problem again.
- One cause can show up as several problems: enemies that hang in a doorway may also give a safe spot or
  a soft lock. Fix the enemy problem first and run again.
- The place of a stuck spot is exact to about 75 cm. Triggers that only work once are not reset for replays.
- Memory growth needs at least 10 minutes, a difference between builds several runs of each.
- With World Partition the level is loaded around every bot. Levels streamed in by volumes or triggers that
  only react to a player controller are not; bots would fall where they are missing.
- Frame times include waiting for vertical sync, so switch it off (`r.VSync 0`). On a dedicated server they
  are the server's, and their place is that of the first bot.
- When a level ends in another one, that counts as a separate run for the remaining time. The same
  level loaded again continues the run.
