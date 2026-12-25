# WorldPersist

Makes actors persistent: their variables, where they are, whether they were destroyed, and actors spawned during play.
State survives restarts, a crash or power cut in the middle of saving, map changes, streamed levels, and updates of the
game that rename or reshape data. Changes are collected over many frames and written on another thread.

## Use it

1. Add one **World Persist Component** to every actor that should be remembered (Blueprint: Add Component).
2. Tick **SaveGame** on the variables to save (in the variable's advanced details). C++: `UPROPERTY(SaveGame)`.

That is all. The game autosaves every 2 minutes and when it closes or changes map, and continues from the newest save
when it starts. Values are in place before the actor's Blueprint **Begin Play**. In C++:

```cpp
// ADoor constructor
Persist = CreateDefaultSubobject<UWorldPersistComponent>(TEXT("Persist"));

UPROPERTY(SaveGame, ReplicatedUsing = OnRep_Open)
bool bOpen = false;

void ADoor::BeginPlay()
{
	Super::BeginPlay(); // The saved state is applied in here.
	OnRep_Open();       // Rep notifies do not run on the server, so show the state yourself.
}
```

`Build.cs` needs `"WorldPersist"`. Slots, on the server:

```cpp
UWorldPersistSubsystem* Persist = UWorldPersistSubsystem::Get(this); // Blueprint: World Persist Subsystem
Persist->SaveGame(TEXT("slot1"), TEXT("Before the boss"));           // On Saved follows
Persist->LoadGame(TEXT("slot1"));                                    // travels to the map of that slot, with all players
Persist->NewGame(TEXT("/Game/Maps/Arena"));
Persist->GetSlots();                                                 // newest first, for a menu
```

### What is saved

- Variables marked SaveGame on the actor **and its components**: numbers, text, names, enums, structs, arrays, maps,
  sets, classes and assets. In a struct, all members are saved unless some are marked SaveGame; then only those.
- Pointers to other actors with this component, or to their components. They are connected as soon as both sides are
  loaded, in any order, also across streamed levels.
- The transform, and those of the actor's movable parts. `bSaveTransform`, `bSaveComponentTransforms`.
- Only differences from the default are stored. When an update changes a default, untouched values follow it.

Anything else: implement **World Persist Custom** on the actor or a component. `GatherPersistentData` adds named values,
`ApplyPersistentData` takes them back, `AfterPersistentLoad` runs when everything loaded in that frame is in place.

### Decide per actor

| Setting | Use |
| --- | --- |
| `Scope` = World | Doors, crates, the game state. The default. |
| `Scope` = Player In World | A pawn or player state: health, ammunition, position. Waits while the player is away, forgotten when the pawn is destroyed while its player stays. |
| `Scope` = Player Profile | Unlocks and experience on a player state. The same in every slot, never forgotten. |
| `Tracking` = Explicit | For thousands of actors: costs nothing until you call **Mark Changed** after a change. Development builds warn about forgotten calls. |
| `StableName` | Actors your game creates itself at each start, and actors in level instances loaded during play. Without one those are not saved, and a warning says so. |
| `RejoinRules` | Per variable, when a returning player already has a new value: Add for money, Highest for records, Union for unlocks. |

**If your game spawns things when a map starts**, ask `WasMapPlayedBefore()` first. The save already brings back what was
spawned last time, so spawning again would double it. Do not put the component on zombies unless they should return.

Players are recognised by their online id. Without an online service the player's name is used and a warning logged; call
`SetPlayerKey(PlayerState, Key)` when the player joins if you have something better. The online subsystem **Null** makes
up a new id at every start, so while testing with it nobody finds their state again without `SetPlayerKey`.

## Settings

Project Settings, Game, World Persist.

| Setting | Default |
| --- | --- |
| `bLoadAtStart` | on: continue from the newest save in whichever map opens |
| `bLoadAtStartInEditor` | off: Play In Editor starts with a new world, but keeps player profiles. It has its own saves |
| `AutosaveSeconds` | 120 s, 0 is off. Skipped when nothing changed |
| `AutosaveSlots` | 3, used in turn, so the newest is never the one being replaced |
| `bSaveWhenLeaving` | on: also when the map changes and when the game closes |
| `FrameBudgetMilliseconds` | 0.5 ms per frame while collecting |
| `Migrations` | none |

Files are in `Saved/WorldPersist`, in the editor in `Saved/WorldPersist/Editor`. Only one game or server can use a folder
at a time; a second one logs an error, starts with a new world and saves nothing. Several servers on one machine need a
folder each: `SetFolder` before the first map starts.

## When you change a class

New variables and removed ones need nothing. For anything else add a migration, in the settings or in C++:

```cpp
#include "WorldPersistMigrations.h"

void FMyGameModule::StartupModule()
{
	const FString Door = TEXT("/Script/MyGame.Door"); // A Blueprint class: /Game/BP_Door.BP_Door_C
	// The number is the version of the class that the step upgrades from. It starts at 1 and goes up with each release.
	FWorldPersistMigrations::RenameField(Door, 1, TEXT("bIsOpen"), TEXT("bOpen"));
	FWorldPersistMigrations::KeepOldDefault(Door, 2, TEXT("Health"), EWorldPersistFieldType::Integer, TEXT("100")); // is 150 now
	FWorldPersistMigrations::RenameClass(TEXT("/Game/BP_Crate.BP_Crate_C"), TEXT("/Game/Props/BP_Crate.BP_Crate_C"));
}
```

Also `RetypeField`, `SplitField`, `MergeFields`, `DropField`, `Custom`, and `RenameActor` for a placed actor. Never remove or
renumber a step that was released. Data from a newer version of the game is kept untouched and is not overwritten. A saved
value that no longer fits its variable, such as an enum entry that was renamed without a migration, is reported and stays
in the save until the variable changes, so a later update can still rescue it. In arrays, sets and maps only what fits is kept.

## Multiplayer

The server saves and loads. On clients the component does nothing and requests answer `NotServer`; to let a player save,
call `SaveGame` from your own server function. Order of events on the server:

1. The save is read before any actor of the first map begins play.
2. Each actor gets its state in its own Begin Play, before it is replicated for the first time.
3. At the end of that frame `AfterPersistentLoad` and `OnRestored` run. Pointers are connected.

So a client that joins now or an hour later receives restored values like any other replicated value. Variables must
be replicated for clients to see them, and a placed actor must replicate for its destruction to reach them. A player's
own actors get their state at the end of the frame in which they spawn, or as soon as the player is known, so use
`OnRestored` for them. After a lost connection the new connection takes over, even if the server still has the old one.
Actors that a seamless travel carries along stay persistent, and take the state of the world that was loaded.

## Check that it works

Log category `LogWorldPersist` reports each save: changes, bytes, frames, and the time of the one frame that has to look
at everything that changed last. Console, on the server: `WorldPersist list`, `save`, `load` or `delete` with a slot,
`new` with a map. `GetLastLoad()` says what was found at the start, including what a damaged disk cost.
`OnSaved` reports failures such as a full disk; nothing is lost while the game runs, and the next save tries again.
Files that cannot be read at the start, for instance because another program holds them, are reported too and never
replaced: the game then starts without them, saves to other slots, and leaves player profiles as they are on disk.

## Limits

- **Loading is not spread over frames.** Every actor gets its state in its own Begin Play, so a level pays for all its
  actors in the frame in which they begin play. The part outside Unreal takes about 4 microseconds per actor on a desktop
  processor: 20,000 actors at once cost 70 to 90 ms on the game thread. Reading and writing their variables and spawning
  saved actors come on top and were never measured. Split such a map into streamed levels, or hide it behind a loading screen.
  The first map also waits for the files, about 15 ms for 20,000 changed actors.
- Automatic actors are all compared once in the final frame of a save. Use Explicit above about a thousand.
- Not saved: attachments, components added during play, objects created inside an actor, and pointers to actors without
  this component. Do not mark interface variables and event dispatchers SaveGame. While its target is not loaded, a
  pointer in an array or map is remembered by its position, and one in a set or used as a map key is not remembered.
- An actor that was destroyed earlier still runs its Begin Play once when the map starts, and is gone right after.
- A menu map gets saves of its own when an actor in it has the component. Use a game mode and player state without it there.
- Renaming a placed actor or its level without a migration makes it a new actor. The log reports saved actors that are
  missing from the map, except in World Partition maps.
- Actors spawned with parameters are made again from their class: anything not marked SaveGame has its default.
- A phone may end a game in the background without telling it. Call `SaveGameNow` when yours goes there.
- A power cut can undo confirmed saves only if the disk or its file system lies about having written them.
- The world and the profiles are two commits. A crash between them can leave the profiles one save older.
- Files are checked against damage, not against cheating. Ordinary files only, so consoles need their own storage.
