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
2. Every map needs a Player Start and a navigation mesh that was built and saved with it.
3. Run it. On Linux the program is `Engine/Binaries/Linux/UnrealEditor-Cmd`.

One map:

```
<Engine>\Engine\Binaries\Win64\UnrealEditor-Cmd.exe <Project>.uproject "/Engine/Maps/Entry?game=/Script/Engine.GameModeBase" -game -MapDoctor=/Game/Maps/Barn -NullRHI -Unattended -NoSound -NoSplash -stdout
```

All maps in the folder from the settings, one after the other:

```
<Engine>\Engine\Binaries\Win64\UnrealEditor-Cmd.exe <Project>.uproject "/Engine/Maps/Entry?game=/Script/Engine.GameModeBase" -game -MapDoctor=All -NullRHI -Unattended -NoSound -NoSplash -stdout
```

`-MapDoctor=/Game/Maps/Barn+/Game/Maps/Farm` takes several maps or folders. `-MapDoctor` alone examines the
map the game was started with, under that map's own game mode. The game ends by itself. In Git Bash put
`MSYS_NO_PATHCONV=1` before the command, or it rewrites `/Game/...` to a Windows path.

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

## What a run does with the game

- Maps that `-MapDoctor=...` opens run with the engine's plain `GameModeBase`, so no round starts and no menu
  opens. If the maps need the game's own mode, set `TravelOptions` to nothing or to `game=/Script/MyGame.MyMode`.
- What the map itself does still happens: a spawner placed on it, or its level blueprint. Pawns do not get in
  the walkers' way, but a game that ends and restarts the map does. After three restarts the map is given up.
- Walkers are plain engine characters with a plain `AIController` that walk by `MoveToLocation`. Only the body
  comes from the defaults of the `Character Class`: capsule, collision, step height, slope, speed, acceleration,
  friction, gravity and perching, and the navigation filter of its AI controller. None of its components, Event
  Graph or animations run. So a Horde Nav Agent does not stop the walkers, Anti Stuck does not free them where
  players will find enemies stuck, and what the game sets on an enemy only after it was spawned is not seen.
- Actors that count as open have no collision during the run.

## Files

`index.json`: `complete` (the whole tour ended), `passed`, and per map `result`: `passed`, `failed`,
`not-examined` (or only in part: `problem` says why), `waiting`, or `started`. If the process is gone and a
map is still `started`, the game crashed on it.

`Maps_Barn.json` for `/Game/Maps/Barn`, with a summary in `Maps_Barn.md`:

| Field | Meaning |
|---|---|
| `complete` | false: the map could not be examined, or only a part of it. `notes` say why. Such a map never passes |
| `passed` | no finding of severity `fails_at` or worse, or with a baseline no new one |
| `notes[]` | what was assumed, and what was not tested. Read them |
| `findings[]` | worst first: `id`, `cause`, `severity`, `status`, `position`, `bounds_min/max`, `object`, `measured`, `required`, `unit`, `route_share` (0 to 1), `walkers_stuck`, `evidence[]`, `fix` |
| `fixed[]` | findings of the last comparison that are gone |
| `passages[]` | narrow places with width and estimated characters per second |
| `walkers[]` | each journey: `result` (`arrived`, `stuck`, `timed-out`, `no-path`), where it ended, what it touched |

`object` is the actor's label, its component, and its mesh in brackets.

**Work loop for an agent:** take the first finding, do its `fix`, build paths again if the fix says so, save
the map, run that map again. The finding moves to `fixed`. One defect can hide another behind it.

**Baseline:** to accept what is there and fail only on new findings, copy the report to
`<Project>/MapDoctor/Maps_Barn.json` and commit it. Without one, `status` compares with the previous run. A
finding keeps its id while its cause is the same and it moved less than 2 m.

## Causes

| `cause` | What it means | Fix |
|---|---|---|
| `navmesh-agent-mismatch` | The navmesh was built for a smaller or more agile character | The numbers given, in the places listed below |
| `passage-too-narrow` | The capsule does not fit through | Widen by the centimetres given, or raise the agent's radius so that paths avoid it |
| `ceiling-too-low` | The capsule does not fit under | Raise it, or raise the agent's height |
| `stair-step-too-high` | A step is higher than Max Step Height, or too short for a wide capsule | Lower the steps, lay an invisible ramp over them, or raise Max Step Height |
| `ledge-too-high` | A single edge that cannot be climbed | Lower it, add a step, or build paths again |
| `slope-too-steep` | Steeper than the character's walkable floor angle | Flatten it, or lower Agent Max Slope |
| `collision-fills-opening` | Looks open, but simple collision spans the opening, as with railings, door frames and imported houses | One box per solid part, or Use Complex Collision As Simple |
| `invisible-wall` | A blocking volume or hidden object is in the way. Minor when it is long enough to be the edge of the map | Delete it, or let it ignore Pawn |
| `obstacle-ignored-by-navmesh` | A visible object stands on the navmesh | Turn on Can Ever Affect Navigation, build paths |
| `navmesh-without-floor` | The navmesh leads over a hole | Build paths: the floor changed |
| `stairs-navmesh-broken` | The character can climb the stairs, the navmesh has a gap | Agent Max Step Height, Agent Max Slope, Ledge Slope Filter Mode or Cell Size, as given |
| `stairs-navmesh-pinched` | The navmesh on the stairs is much narrower than the stairs | Simplify the railing's collision, or a smaller Cell Size |
| `navmesh-gap` | The character can walk there, paths cannot, and the detour is long | As given: a closed door, a way too narrow for the navmesh's cells, or a nav modifier |
| `navmesh-island` | Navmesh that nothing leads to. Minor, one finding for all roofs, furniture and ground outside; larger if AI or a player starts there | Nothing for roofs. Otherwise stairs, a ramp or a nav link |
| `one-way-trap` | AI gets in and not out | Two-way link, stairs or a ramp |
| `spawn-embedded` | A spawn point or player start is inside something | Move it to the position given |
| `spawn-off-navmesh` | No navmesh within 50 cm of it | Move it to the position given |
| `spawn-in-view` | A player start sees AI appear | Move it behind something |
| `choke-point` | A horde needs too long to pass | Widen to the centimetres given, or open a second way |
| `path-hugs-wall` | Walkers stopped where the navmesh is closer to a wall than the capsule can be | A larger agent radius, or smoother collision |
| `unexplained-stop` | Walkers stopped and the map does not explain it | Look at the object they touched, then at the character's own movement |

Where the navigation settings are:

- **Agent radius and height**: Project Settings > Navigation System > Supported Agents (add one if the list is
  empty: `Nav Agent Radius`, `Nav Agent Height`). They overwrite the map's RecastNavMesh actor, so delete that
  actor and build paths again.
- **Agent Max Step Height, Agent Max Slope, Cell Size, Ledge Slope Filter Mode, Runtime Generation**: on the
  map's RecastNavMesh actor, in part under Nav Mesh Resolution Params > Default. Project Settings > Navigation
  Mesh only sets the defaults of new maps.

### Doors, links and moving things

- **A door that opens in play** is closed when paths are built, so a static navmesh ends at it. Without the tag
  `OpensInPlay` the door counts as a wall, and a room with no other way in is a `navmesh-island` that names the
  door. With the tag it is a `navmesh-gap` until paths lead through: turn off Can Ever Affect Navigation on the
  part that moves, or set Runtime Generation to Dynamic.
- **Nav links count as working**, and a note in the report gives their number. Walkers are carried across them,
  because climbing and jumping is the game's own code. Test each kind of link once in the game.
- **Elevators and moving platforms** are seen where they stand when the map starts. The floors they serve need a
  nav link, or they are reported as islands.

## Settings

| Setting | Default | |
|---|---|---|
| `CharacterClass` | engine's `Character` | Its capsule, collision, step height, slope and speed count, as set in the class |
| `SpawnPointClass`, `SpawnPointTag` | none, `AISpawn` | Either marks a spawn point. With none, routes start at the player starts |
| `MapFolder` | `/Game/Maps` | For `-MapDoctor=All`, with subfolders. Sublevels in it are examined as maps of their own |
| `OpenClasses`, `OpenTag` | none, `OpensInPlay` | Doors and barricades that open in play. Their collision is off during a run |
| `TravelOptions` | `game=/Script/Engine.GameModeBase` | Added to the name of every map that `-MapDoctor=...` opens |
| `Walkers` | 64 | 0 only examines |
| `CellSize` | 25 cm | Distance between samples. Never more than three quarters of the character's radius |
| `HordeSize`, `MaxHordeSeconds` | 24, 15 s | A choke point lets fewer through in this time |
| `ViewDistance` | 3000 cm | For `spawn-in-view`. 0 turns it off |
| `FailAt` | Major | |
| `BaselineFolder` | `MapDoctor` | In the project folder |

## Multiplayer

A tool for development: the server examines and walks, clients cannot start a run, nothing is replicated by
the plugin. Unless it is asked to run it does nothing. Shipping builds ignore `-MapDoctor`.

## Is it working?

- The log has a line `LogMapDoctor: ... passed with N findings`, or `failed`, and one line for each finding.
- `walkers[]` is not empty and most of them `arrived`. If all are stuck at their start, look at the capsule and
  the collision in the defaults of the `Character Class`.
- Put an invisible Blocking Volume across a door, with `Can Ever Affect Navigation` off, and run again: it has
  to be found as `invisible-wall`.

## Limits

- Not run in Unreal yet as long as `python reuse.py list` shows the plugin as unverified. Its rules were tested
  against simulated maps and a simulated navmesh builder.
- Characters that walk. The navigation mesh has to be Recast, the engine's default.
- With World Partition only what is near a player is loaded, so such a map never passes. Turn off Enable
  Streaming in World Settings > World Partition Setup for the run. Sublevels that are not loaded are counted in
  a note and not examined.
- Sizes and speeds that the game changes after spawning are not seen, and neither are objects with Can
  Character Step Up On set to No or with a Walkable Slope Override.
- Visible shapes are a mesh's complex collision. A mesh with no collision at all is invisible to it.
- Player starts are tested with a capsule of 34 x 176 cm, or the character's if that is smaller.
- `characters per second` is an estimate, fitted to a simulated crowd of discs. Below two body widths
  crowds jam, so expect less.
- The game stands still while a map is examined: about 1,000 collision queries per square metre of navmesh, so
  a map of 10,000 m² can take some minutes. It needs about 100 MB of memory for that. Both grow with the area.
- At most 12 million samples per map, about 400,000 m². Above that nothing is examined and a note says so.
