# MapDoctor

Finds every place on a map where AI gets stuck, says why and what to change, and writes it down as JSON.
Nobody has to play.

It compares three views of the same floor: where the navigation mesh leads, where the character's capsule
really gets through, and what looks open to a player. Then characters walk routes that together cover the
map, and where they stop is matched with what was found.

## Use it

1. **Project Settings > Game > Map Doctor**: set `Character Class` to the enemy with the widest capsule, and
   `Spawn Point Class`, or give the actors where AI appears the tag `AISpawn`. In `Config/DefaultGame.ini`:

   ```ini
   [/Script/MapDoctor.MapDoctorSettings]
   CharacterClass=/Game/Enemies/BP_Zombie.BP_Zombie_C
   SpawnPointClass=/Game/Spawning/BP_ZombieSpawn.BP_ZombieSpawn_C
   MapFolder=/Game/Maps
   ```
2. Every map needs a built, saved navigation mesh and a Player Start.
3. Run it. On Linux the program is `Engine/Binaries/Linux/UnrealEditor-Cmd`.

One map:

```
<Engine>\Engine\Binaries\Win64\UnrealEditor-Cmd.exe <Project>.uproject /Engine/Maps/Entry -game -MapDoctor=/Game/Maps/Barn -NullRHI -Unattended -NoSound -NoSplash -stdout
```

All maps in the folder from the settings, one after the other:

```
<Engine>\Engine\Binaries\Win64\UnrealEditor-Cmd.exe <Project>.uproject /Engine/Maps/Entry -game -MapDoctor=All -NullRHI -Unattended -NoSound -NoSplash -stdout
```

`-MapDoctor=/Game/Maps/Barn+/Game/Maps/Farm` takes several maps or folders. `-MapDoctor` alone examines the
map the game was started with. The game ends by itself.

4. Read `Saved/MapDoctor/index.json`, then the report of each map that did not pass. Trust these files, not
   the exit code. Delete the folder first if an old index could be mistaken for a new one.

While playing: console command `MapDoctor.Run`. Then, there or in the editor's viewport, `MapDoctor.Draw 120`
marks the findings for 120 seconds (red critical, orange major, yellow minor; the text shows only in play).

C++ (`"MapDoctor"` in the module's dependencies) or the same nodes in Blueprint, on the server:

```cpp
UMapDoctorSubsystem* Doctor = GetWorld()->GetSubsystem<UMapDoctorSubsystem>();
Doctor->OnFinished.AddDynamic(this, &AMyActor::HandleReport); // UFUNCTION void HandleReport(const FMapDoctorReport& Report)
Doctor->StartRun();
```

## Files

`index.json`: `complete` (the whole tour ended), `passed`, and per map `result`: `passed`, `failed`,
`not-examined` (see `problem`), `waiting`, or `started`. If the process is gone and a map is still `started`,
the game crashed on it.

`Maps_Barn.json` for `/Game/Maps/Barn`, with a summary in `Maps_Barn.md`:

| Field | Meaning |
|---|---|
| `complete` | false: the map could not be examined, `notes` say why. Such a map never passes |
| `passed` | no finding of severity `fails_at` or worse, or with a baseline no new one |
| `findings[]` | worst first: `id`, `cause`, `severity`, `status`, `position`, `bounds_min/max`, `object`, `measured`, `required`, `unit`, `route_share` (0 to 1), `walkers_stuck`, `evidence[]`, `fix` |
| `fixed[]` | findings of the last comparison that are gone |
| `passages[]` | narrow places with width and estimated characters per second |
| `walkers[]` | each journey: `result` (`arrived`, `stuck`, `timed-out`, `no-path`), where it ended, what it touched |

`object` is the actor's label, its component, and its mesh in brackets.

**Work loop for an agent:** take the first finding, do its `fix`, rebuild navigation if the fix says so, save
the map, run that map again. The finding moves to `fixed`. One defect can hide another behind it.

**Baseline:** to accept what is there and fail only on new findings, copy the report to
`<Project>/MapDoctor/Maps_Barn.json` and commit it. Without one, `status` compares with the previous run. A
finding keeps its id while its cause is the same and it moved less than 2 m.

## Causes

| `cause` | What it means | Fix |
|---|---|---|
| `navmesh-agent-mismatch` | The navmesh was built for a smaller or more agile character | Set the agent's radius, height, step height and slope to the numbers given, rebuild |
| `passage-too-narrow` | The capsule does not fit through | Widen by the centimetres given, or raise the navmesh Agent Radius so that paths avoid it |
| `ceiling-too-low` | The capsule does not fit under | Raise it, or raise the navmesh Agent Height |
| `stair-step-too-high` | A step is higher than Max Step Height, or too short for a wide capsule | Lower the steps, lay an invisible ramp over them, or raise Max Step Height |
| `ledge-too-high` | A single edge that cannot be climbed | Lower it, add a step, or rebuild the navmesh |
| `slope-too-steep` | Steeper than the walkable floor angle | Flatten it, or lower the navmesh Agent Max Slope |
| `collision-fills-opening` | Looks open, but simple collision spans the opening, as with railings and door frames | One box per solid part, or Use Complex Collision As Simple |
| `invisible-wall` | A blocking volume or hidden object is in the way | Delete it, or let it ignore Pawn |
| `obstacle-ignored-by-navmesh` | A visible object stands on the navmesh | Turn on Can Ever Affect Navigation, rebuild |
| `navmesh-without-floor` | The navmesh leads over a hole | Rebuild: the floor changed |
| `stairs-navmesh-broken` | The character can climb the stairs, the navmesh has a gap | Raise Agent Max Step Height or Max Slope as given |
| `stairs-navmesh-pinched` | The navmesh on the stairs is much narrower than the stairs | Simplify the railing's collision, or a smaller navmesh Cell Size |
| `navmesh-gap` | The character can walk there, paths cannot, and the detour is long | As given: agent size, or a nav modifier in the way |
| `navmesh-island` | No spawn point leads there | Connect it, or cover it with NavArea_Null |
| `one-way-trap` | AI gets in and not out | Two-way link, stairs or a ramp |
| `spawn-embedded` | A spawn point or player start is inside something | Move it to the position given |
| `spawn-off-navmesh` | No navmesh within 50 cm of it | Move it to the position given |
| `spawn-in-view` | A player start sees AI appear | Move it behind something |
| `choke-point` | A horde needs too long to pass | Widen to the centimetres given, or open a second way |
| `path-hugs-wall` | Walkers stopped where the navmesh is closer to a wall than the capsule can be | Larger Agent Radius, or smoother collision |
| `unexplained-stop` | Walkers stopped and the map does not explain it | Look at the object they touched, then at the character's own movement |

## Settings

| Setting | Default | |
|---|---|---|
| `CharacterClass` | engine's `Character` | Its capsule, collision, step height, slope and speed count, as set in the class |
| `SpawnPointClass`, `SpawnPointTag` | none, `AISpawn` | Either marks a spawn point. With none, routes start at the player starts |
| `MapFolder` | `/Game/Maps` | For `-MapDoctor=All`, with subfolders. Sublevels in it are examined as maps of their own |
| `OpenClasses`, `OpenTag` | none, `OpensInPlay` | Doors and barricades that open in play. Their collision is off during a run |
| `TravelOptions` | empty | `game=/Script/Engine.GameModeBase` keeps the game's rules, its waves and its menus out |
| `Walkers` | 64 | 0 only examines |
| `CellSize` | 25 cm | Distance between samples. Never more than three quarters of the character's radius |
| `HordeSize`, `MaxHordeSeconds` | 24, 15 s | A choke point lets fewer through in this time |
| `ViewDistance` | 3000 cm | For `spawn-in-view`. 0 turns it off |
| `FailAt` | Major | |
| `BaselineFolder` | `MapDoctor` | In the project folder |

## Multiplayer

A tool for development: the server examines and walks, clients cannot start a run, nothing is replicated by
the plugin. Unless it is asked to run it does nothing.

## Is it working?

- The log has `LogMapDoctor: ... passed with 0 findings` or a line for each finding.
- `walkers[]` is not empty and most of them `arrived`. If all are stuck at their start, the character does not
  move without its own AI, for example because it only moves by root motion.
- Put an invisible Blocking Volume across a door, with `Can Ever Affect Navigation` off, and run again: it has
  to be found as `invisible-wall`.

## Limits

- Characters that walk. The navigation mesh has to be Recast, the engine's default.
- Only what is loaded is examined: with World Partition or streamed sublevels, load them at start.
- Sizes and speeds that the game changes after spawning are not seen.
- Visible shapes are a mesh's complex collision. A mesh with no collision at all is invisible to it.
- Doors that are closed when the navmesh is built leave a gap in it. With a static navmesh it is reported as
  `navmesh-gap` even if the door has the open tag.
- Nav links count as working. Walkers are carried across, since climbing and jumping is the game's own.
- `characters per second` is an estimate, fitted to a simulated crowd of discs. Below two body widths
  crowds jam, so expect less.
- The game stands still while a map is examined: about 650 collision queries per square metre of navmesh.
