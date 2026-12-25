# PlaytestBots

Bots play a level unattended through the project's own player pawn. They explore, fight, buy, jump at walls and
lean into corners. They leave a ranked list of problems with the shortest steps found to reproduce each: places where
players get stuck, trapped or fall out of the world, spots no enemy can reach, places without a way to them, enemies
that hang, unfair damage, rounds that suddenly kill, soft locks, slow places, freezes, growing memory and crashes.
The report also says what they were not able to judge.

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

The last line plays nothing and writes the reports again, which matters when the last run crashed. Its `Result.json` sums
up the latest run of every map. Several maps: one more loop around it. Several games at the same time: give each its own
`-PlaytestFolder`.

**Did it work?** The process writes `Result.json` into the results folder as soon as it starts, again at the end, and
ends with an exit code. Delete the old file first: if there is none afterwards, the plugin never ran.

| Exit code | `outcome` | Meaning |
|---|---|---|
| 0 | `passed` | Nothing serious, and the bots could judge everything |
| 10 | `problems` | Serious problems, see the reports |
| 11 | `not judged` | Nothing serious was found, but the run was blind to something that is not accepted. **This is no clean result** |
| 12 | `no result` | For example no bot got a pawn that stands on the ground within 60 s; `message` says why |
| 13 | `hung` | The game did not finish a frame for `HangSeconds` |
| other | `running` | The game crashed or was killed. The next run or `-PlaytestMinutes=0` puts it in the report |

**Results**, in `Saved/PlaytestBots`:

- `Result.json`: `outcome`, `exit_code`, `serious` (number of problems), `message`, `reports`. Read this first.
- `<Map>.md`: short, most serious first, then **Not judged** and **How far to trust this**.
- `<Map>.json`: everything. `verdict` as above; `not_judged[]` has `id`, `accepted` and `detail`; `problems[]` has
  `id`, `kind`, `rank`, `serious`, `location`, `detail`, `start` and `steps` (input to hold and for how long) and
  `instructions`; `changes[]` has what is worse or better than in the previous build and the chance that it is luck.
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
| `-PlaytestBots=` | 4 | Players in all, up to 64. See Multiplayer for what they are |
| `-PlaytestMinutes=` | 10 | Of game time. Shortening the recordings comes on top. 0 only writes the reports again |
| `-PlaytestSeed=` | 1 | |
| `-PlaytestBuild=` | engine build version | Name of the build. Pass the commit, or builds cannot be compared |
| `-PlaytestWorstSkill=`, `-PlaytestBestSkill=` | 0.2, 0.9 | 0 first-time player, 1 expert. The bots spread between |
| `-PlaytestFolder=` | `Saved/PlaytestBots` | Full path. One for each game running at the same time |

## Tell it about your game

Without any of this the bots explore, and find holes, traps, stuck spots and slow places. The rest needs to know
where the game keeps things. Run the short check, then read **Not judged** in `<Map>.md` and the line above it, "What the
bots read from the game". Each entry says what to set. What does not apply to your game goes into `AcceptedProblems`,
and from then on a run without problems passes.

| Not judged | Because |
|---|---|
| `enemies-ignore-bots`, `enemies-ignore-some-bots` | Enemies come near and do no harm, or only ever go for some of the players |
| `no-enemies` | None were seen. Right for a level without any; otherwise see `EnemyClasses` |
| `no-health`, `health-never-changes` | No health found, or one that stays full while bots die |
| `no-fire`, `no-interact` | The button did nothing |
| `no-places` | Nothing to use was found, see `Interests` |
| `no-progress` | No round, wave or level number, so no soft locks and no difficulty by round |
| `no-graphics`, `no-frame-times` | Frame times without drawing (`-nullrhi`, dedicated servers), or none |
| `no-own-controller` | Dedicated server without bot clients, see Multiplayer |
| `hardly-played`, `barely-explored`, `ended-early`, `cannot-put-back` | The run was too short, confined, broken off, or bots that fell out stayed lost |

Everything is in Project Settings > Plugins > Playtest Bots (`DefaultGame.ini`, section
`[/Script/PlaytestBots.PlaytestSettings]`). Setting a list replaces its defaults. For example:

```
[/Script/PlaytestBots.PlaytestSettings]
+AcceptedProblems=no-graphics
+AcceptedProblems=no-places
```

| Setting | Default | |
|---|---|---|
| `HealthNames`, `MaxHealthNames`, `AmmoNames`, `MaxAmmoNames` | `Health`, `MaxHealth`, `Ammo`, ... | Numbers on the pawn, its components, player state, controller or what is attached to it: C++ or Blueprint variables, attributes of the gameplay ability system, or C++ functions like `GetHealth()` that are `BlueprintPure` or const. Case, spaces and a leading `b` do not matter. `Stats.Health` reaches into a C++ struct |
| `DeadNames`, `DownNames` | `bIsDead`, `bIsDowned`, ... | Flags, found in the same way |
| `StageNames` | `Round`, `Wave`, ... | Number on the game state, its components or the game mode. Without it there are no soft locks and no difficulty by round |
| `Buttons` | Input actions called `Fire`, `Interact`, `Reload`, `Sprint`, ... also with a prefix as in `IA_Fire`; functions `StartFire`/`StopFire`, `Interact`, ... | `Action` or `ActionNames`: Enhanced Input, for bots that are local players. Otherwise the functions in `Press` and `Release`: `UFUNCTION()` in C++ or custom events, without parameters. Jump and crouch use the character's unless listed |
| `Interests` | actor tags `PlaytestHeal`, `PlaytestAmmo`, `PlaytestUpgrade`, `PlaytestObjective` | What players want: tag or class, kind, worth 0 to 1. Each must also be reachable |
| `GoalTag` | `PlaytestGoal` | Tag for other places that must be reachable. Player starts must be too |
| `EnemyClasses` | empty | Empty: every pawn with a controller and no player state |
| `EnemyReach` | 150 cm | Feet to feet. Too low a value makes safe spots out of places where enemies do hit |
| `bEnemiesAlwaysHunt` | on | Off for games whose enemies stand guard |
| `RespawnSeconds` | 10 s | Then a dead bot is restarted by the game mode, unless the game did it |
| `FrameBudget` | 33.4 ms | |
| `SafeSpotSeconds`, `SafeSpotEnemies` | 10 s, 2 | |
| `EnemyStuckSeconds` | 20 s | Far from all players. Longer than anything enemies stop for, such as tearing down a barricade |
| `SoftLockSeconds` | 180 s | Without a change of round, score or number of enemies |
| `SeriousSeverity` | 50 | Of 100. From here on a problem fails the run (exit code 10) |
| `AcceptedProblems` | empty | Ids of problems that are meant to be so, and of what need not be judged |
| `ReplayMinutes` | 10 min | Most time for shortening recordings |
| `HangSeconds` | 600 s | A game started for a playtest is ended when a frame takes longer. 0: never |

What names cannot express goes into a subclass of `PlaytestGameAdapter` (Blueprint or C++), chosen as
`Adapter`. Override only what differs: `DescribePlayer`, `IsEnemy`, `GatherThreats`, `GatherInterests`, `GetProgress`, `PressButton`, `ReleaseButton`, `Respawn`, `Look`,
`Move`, and `PrepareReplays` to stop the enemies while recordings are replayed. In C++ also `DescribeGaps`, for what
your adapter could not find.

## Multiplayer

Everything runs in the process that was given the arguments, and nothing is replicated by the plugin.

- **Real local players**: in a game with a window or `-nullrhi`, up to four bots join like people on one machine. They
  log in, have the game's own player controller and press its input actions. Splitscreen is not drawn meanwhile.
- **Plain controllers**: the bots of a dedicated server, and those beyond four, are player controllers of this plugin,
  with a player state and the game mode's default pawn, moved by its movement component. They are in the world's list
  of player controllers and in `PlayerArray`, so enemies that look for players find them. They do not log in: `PostLogin`
  is not called and your player controller class is not used.
- **Dedicated server with bot clients**: tests prediction, corrections and server calls the way people cause them. Start
  the server without any of the arguments, then one or more clients with up to four bots each:

```
UnrealEditor-Cmd.exe C:\MyGame\MyGame.uproject /Game/Maps/Diner -server -unattended -log
UnrealEditor-Cmd.exe C:\MyGame\MyGame.uproject 127.0.0.1 -game -unattended -nullrhi -nosound -log -PlaytestBots=4 -PlaytestMinutes=10 -PlaytestFolder=C:\Results\Client1
```

  A client sees no game mode and cannot move its players at will, so recordings are not shortened and the bots do not
  respawn unless the game does it.
- **Listen server**: add `?listen` after the map. Bots as in the first two points.

Enemies that only ever go for player 0 (`GetPlayerPawn(0)`) hunt one bot and ignore the rest, as they would ignore every
second person in a co-op game. The report says so under `enemies-ignore-some-bots`: let them choose among all player
controllers or the game state's `PlayerArray`.

Clients cannot start or influence a run on the server. Shipping builds contain no playtests.

## How to tell it is working

- The log says `Playing <Map> with N bots`, then each problem as it is found, then `Playtest done` with the outcome.
- `area_covered_m2` in the report grows with the minutes, and `fully_explored` becomes true in the end.
  "Unreachable" is only judged then.
- Plant a problem: delete a piece of floor. A short check should report `FellOutOfWorld` beside it.
- Automation tests: `Reuse.PlaytestBots.*`.

## Limits

- The pawn has to walk: something with a movement component that knows the ground, as every `Character`.
  Vehicles, ladders and climbing are not explored. Bots walk and look through the pawn's `AddMovementInput` and control
  rotation, and press input actions rather than keys, so key bindings, menus and sensitivity are not tested. The level
  must be playable right after loading.
- **Deadly areas and difficulty spikes** are only reported when bad luck cannot explain them. In simulated games about
  one in four real ones went unnoticed. The report repeats this.
- Doors a bot could not open or afford make what lies behind them `Unreachable`.
- The same seed gives the same decisions only if the game does the same, which games with physics and
  frame-dependent AI do not. Findings therefore say how many of the last replays showed the problem again.
- One cause can show up as several problems: enemies that hang in a doorway may also give a safe spot or
  a soft lock. Fix the enemy problem first and run again.
- The place of a stuck spot is exact to about 75 cm. Triggers that only work once are not reset for replays.
- Memory growth needs at least 10 minutes, a difference between builds several runs of each.
- A hang is noticed only in games started from the command line, once the plugin has started, and not while a debugger
  is attached.
- Frame times include waiting for vertical sync, so switch it off (`r.VSync 0`). On a dedicated server they
  are the server's, and their place is that of the first bot.
- When a level ends in another one, that counts as a separate run for the remaining time. The same
  level loaded again continues the run.
