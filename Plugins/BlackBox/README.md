# BlackBox

A flight recorder for games built by agents. It records what happens and why each AI decided what it did,
and answers questions from the command line, without the editor: why did zombie 41 stop at 12:30, what
happened in the ten seconds before the crash, which round had the most downs.

## Use it

Enable the plugin. Recording starts by itself, into `Saved/BlackBox`. Then add what only your game knows:

```cpp
#include "BlackBox.h"

FBlackBox::For(this).Important("round_started", nullptr, {{"number", Round}, {"zombies", Count}});
FBlackBox::For(this).Important("downed", Player, {{"by", Zombie}, {"weapon", "claws"}});
const int64 Blocked = FBlackBox::For(this).Event("path_failed", Zombie, {{"reason", "no_navmesh"}, {"goal", GoalLocation}});

// A decision: what the AI knew, what it could have done with scores, and what it did.
TArray<FBlackBoxOption> Options = {{"chase", ChaseScore}, {"wait", WaitScore}};
FBlackBox::For(this).Decision("choose_action", Zombie, {{"distance", Distance}, {"sees_player", bSees}}, Options, 1, Blocked);
```

An answer can only name a reason that was recorded. What stops an AI most often is a failed move, so record that:

```cpp
#include "Navigation/PathFollowingComponent.h"

void AZombieController::OnMoveCompleted(FAIRequestID RequestID, const FPathFollowingResult& Result)
{
	Super::OnMoveCompleted(RequestID, Result);
	if (!Result.IsSuccess())
	{
		LastFailure = FBlackBox::For(this).Event("move_failed", this, {{"result", Result.ToString()}, {"goal", Goal}});
	}
}
```

Give `LastFailure` as the cause of the decision to wait, and `why zombie 41` shows the whole chain.

Blueprint: `Record Event (Event, About, Values, Important)` and `Record Decision`. Build the values with
`Number Value`, `Whole Value`, `Bool Value`, `Text Value`, `Thing Value` and `Position Value`.

- Names are fixed; what varies goes into values. Not `zombie_41_stopped`, but `stopped` about zombie 41.
- `Important` is never sampled and kept longest. Use it for what happens now and then, `Event` for the rest.
- Every call returns the event's number. Pass it as the cause of what follows. `FBlackBoxCause Scope(Number);`
  gives it to everything the thread records in that block, including the damage it deals.
- An option can carry its weights, `{"chase", Score, {{"distance", -0.001}}}`. Then `explain` computes exactly
  which input would have flipped the choice. Without them it learns that from similar decisions.
- Text is recorded, so convert enums to names. `SetName(Boss, "Boss")` names one thing.
- Other threads: take the `FBlackBox` on the game thread and give the thread a copy.

Recorded without your help:

| Event | Values | When |
|---|---|---|
| `map`, `players` | `name`; `count` | a world starts; someone joins or leaves |
| `spawn`, `end` | `position`, `placed`; `reason`, `position` | pawns, classes in `AlsoTrack`, and `TrackActor` |
| `position` | `position`, `speed` in cm/s | those actors, twice a second while they move, every 5 s while they stand still |
| `damage` | `amount`, `by`, `with`, `damage_type`, `position` | they take damage through Unreal's damage functions |
| `frame`, `hitch`, `stall` | `ms`; `ms`; `seconds` | every frame; frames over 100 ms; no frame for 5 s |
| `log_error`, `crash` | `category`, `text`; `text` | errors in the log; a fatal error |

## Ask

`Tools/blackbox.py` needs only Python: written for 3.9 or later, tested with 3.11 and 3.13. It reads
`./Saved/BlackBox`, or the folder or file after `--in`, takes the newest session, and prints one line of JSON for
each question. It works while the game runs.

```
python <plugin>/Tools/blackbox.py "why zombie 41 at 12:30"
python <plugin>/Tools/blackbox.py "events * except position, frame within 10s before last crash"
python <plugin>/Tools/blackbox.py "count downed by last(round_started.number) order by count desc limit 1"
```

| To find out | Ask |
|---|---|
| What is there | `info`, `types`, `entities for Zombie`; `list` for the sessions in the folder |
| What happened at the end, crash or not | `events * except position, frame last 10s` |
| Why the AI did not attack | `explain last choose_action`, `explain (last choose_action for zombie 41 to 12:30)` |
| What led to a death, and what it led to | `trace last downed` |
| Which zombies behave unlike the others | `outliers for Zombie` |
| When something changed suddenly | `changes`, `changes frame` |
| If a new version is different | `--with <older recording> "compare"` |
| Where frames were slow | `stats p50(ms), p99(ms), max(ms) of frame by bucket(60s)` |
| Who hits hardest with what | `stats count, sum(amount) of damage by by.kind, with order by sum(amount) desc` |
| Damage around a place | `events damage where position.x > 1000 and position.x < 2000` |

`python Tools/blackbox.py --help` has the whole language. A mistake in a question gives an error with its
position and a suggestion. Times count from the start of the recording; `started_utc_ms` in `info` ties them to
the wall clock. "Zombie 41" is the 41st thing recorded, a `BP_Zombie` or a `BP_ZombieCharacter`; `entities` lists
numbers and names. Without a number, write the whole kind: `for ZombieCharacter`.

In the game: `BlackBox.Ask why zombie 41` in the console, or `Ask Black Box`, covers the last minutes, which are
in memory. Use single quotes for text in the console. `BlackBox.Mark <text>` leaves a mark to find later.

## Settings

Project Settings > Game > Black Box. `-NoBlackBox` on the command line turns it off for one run.

| Setting | Default | Meaning |
|---|---|---|
| `bEnabled` | on | |
| `bTrackPawns` | on | follow every pawn |
| `AlsoTrack` | empty | further classes to follow |
| `PositionsPerSecond` | 2 Hz | for each tracked actor that moves |
| `HitchMilliseconds` | 100 ms | longer frames become a `hitch` |
| `bRecordLogErrors`, `bRecordLogWarnings` | on, off | above 50 errors a second, the rest become `log_error_burst`, sampled |
| `MaxEventsPerSecond` | 2000 | an `Event` of one type above this rate, on one thread, is sampled |
| `MaxFolderMegabytes` | 1024 MB | all recordings together; details are deleted first, then the oldest |
| `MemoryMegabytes` | 6 MB | recent events for questions in the game |

Sampled events carry a weight. Counts, sums and averages use it, so they stay right on average, and answers
include `count_error`. If a buffer overflows, the loss is recorded as `bb_lost` and mentioned in answers.

**Shipping builds** record nothing unless the game's `Target.cs` has
`ProjectDefinitions.Add("BLACKBOX_IN_SHIPPING=1");`. The calls stay valid and return 0. Wrap costly preparations in
`#if BLACKBOX_ENABLED`.

## Multiplayer

Server and clients each write their own recording of what they see. No event crosses the network. Joining or
hosting starts a new recording. The server spawns one small replicated actor. It tells clients once a second what
the server's clock shows and which numbers the server gave to its tracked, replicated actors (the first 1000).
To see both sides on one time line, copy the files into one folder, or:

```
python Tools/blackbox.py --in <server's Saved/BlackBox> --in <client's Saved/BlackBox> "events position for same 41 last 30s"
```

Things have their own numbers on each machine: `2/41` is number 41 of the second recording. **`same 41` means number
41 and whatever the other recordings call it**, from any side, also after a client lost sight of it and got it
back. `why 41` and `entities for same 41` list these as `same_as`. An actor that was never replicated, or not
tracked on the server, has no counterpart, and `same` says so. Events have a `source`: `events * where
source = "client"`. Damage appears on the server only, because Unreal deals it there.

Play in Editor with several players makes one recording for each, but errors in the log belong to the whole
process, so every one of them has them all.

## Is it working?

The log says `LogBlackBox: Recording to .../Saved/BlackBox/<date>-<role>-<id>.*.bbox`. Within two seconds
`python Tools/blackbox.py info` shows the types and counts, also while the game runs. `"ended": "cut short"`
means that the game still runs or did not end properly; everything up to about a second before is there. When the
engine's crash handler runs, it waits up to 1.5 s for the recorder's own thread to save the rest and a `crash` event.
If the disk is full, the log says so, recording goes on in memory, and writing is tried again every 30 s. What is
missing in the files is recorded as `bb_lost`.

## Privacy

Before anything is written, all texts, also from the log and the names of actors, are searched. The names of
players in the game, of this computer and its user, network, adapter and e-mail addresses, home folders, and account
numbers of the common platforms become `<player>`, `<address>` and so on. The rest is not searched, so do not put
personal data there:

- Numbers. A `{"steam_id", uint64}` is kept as it is.
- Names of events, values and classes. They come from your code.
- Player names of one letter. A player called like a word in your texts hides that word.

## Limits

- Cost of the core, measured without Unreal: about 0.1 µs to record an event, and 12 bytes in the file.
- An event has at most 32 values and 1024 bytes for each text. A decision keeps its 32 best options and the chosen one.
- A type is a name with its values. About 500 fit in a recording, so do not make up names at run time.
- The first use of a name with the same values decides whether it is important.
- `TakeDamage` overridden without calling `Super` hides damage. Record it yourself.
- An actor in a pool does not spawn or end. Record that yourself.
- A player's name can stay in texts recorded before the game knew it. That is less than a second after joining.
- `explain` without weights learns from the decisions in the recording and says how sure it is.

## Checks that need no Unreal

```
python reuse.py core-test BlackBox              # the core, and that blackbox.py gives the same answers
python Plugins/BlackBox/Tools/check_races.py    # recording from many threads under ThreadSanitizer (g++)
```

The file format is described in `Source/BlackBox/Private/Core/BlackBoxFormat.h`.
