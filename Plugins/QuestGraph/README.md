# QuestGraph

Write quests and multi-step secrets as a text file. The server runs them, everyone sees the progress, and
a checker tries everything that players, the game, chance and time can do, and shows the shortest way in
which players could get permanently stuck.

## Use it

**1. Write** `Content/Quests/<MapName>.quest`:

```quest-stuck
players 1..4

world fact power "the power is on": bool only rises
fact fuse "the fuse": on_shelf | carried | used
player fact has_fuse: bool

event take_fuse "take the fuse from the shelf" if fuse == on_shelf
event use_box "use the fuse box"
rule on take_fuse do player.has_fuse = true, fuse = carried

quest lights "Bring back the light"
  start when power

  step find "Find a fuse"
    when fuse != on_shelf
    hint "Spare parts are kept in the cellar."

  step repair "Repair the fuse box"
    after find
    on use_box if player.has_fuse
    do player.has_fuse = false, fuse = used
    reward points 500 to player
    reward trophy to everyone
```

**2. Check** it. This needs no Unreal, only a C++20 compiler:

```sh
cd Plugins/QuestGraph
clang++ -std=c++20 -O2 -ISource/QuestGraph/Public -ISource/QuestGraph/Private Tools/questcheck.cpp Source/QuestGraph/Private/Core/*.cpp -o questcheck
./questcheck ../../Content/Quests/*.quest     # exit code 0: nobody can get stuck
```

It has found a way:

```
MyMap.quest:11:1: error: [dead-end] quest lights can no longer be finished, and it does not fail either; the quest has not started: it waits for the power is on
    1. 2 players start
    2. player 1: take_fuse
    3. player 1 leaves
FAIL MyMap.quest: 1 quests, 2 steps, 1 errors, 0 warnings, 25 states, every way of playing was tried
```

One more line puts the fuse back, and the check passes:

```
rule on player_left if player.has_fuse do fuse = on_shelf
```

**3. Connect** the map. The plugin adds its component to the game state by itself on every map that has a
quest file of the same name. The game reports what happens:

- On the shelf and on the fuse box, add a **Quest Graph Trigger** component. Set `Event` to `take_fuse` or
  `use_box`, tick `bInteraction`, and call `Use(Pawn)` on it where the game handles its interaction key. This
  works on clients too: the server checks the distance and answers.
- Everything else is reported on the server:

```cpp
#include "QuestGraphComponent.h"   // and "QuestGraph" in the dependencies of the game's Build.cs

if (UQuestGraphComponent* Quests = UQuestGraphComponent::GetQuestGraph(this))
{
	Quests->SetFact("power", "true");
	Quests->OnReward.AddDynamic(this, &AMyGameMode::HandleReward);
	// UFUNCTION() void HandleReward(FName Reward, int32 Amount, APlayerState* Player, FName Quest);
}
```

In Blueprint: **Get Quest Graph**, then **Set Fact** (`power`, `true`) and **Bind Event to On Reward**.

`Examples/the_long_night.quest` is the hidden main quest of a zombies map with 19 steps for one to four
players, and passes the check. Copy from it.

## The format

One file holds everything for one map. Each line says one thing. Indentation is for people only. `#` starts
a comment. A line that ends in `,`, `and`, `or` or an open bracket goes on in the next one. Names are lower
case letters, digits and `_`, and unique among facts, events and quests; steps are unique in their quest.
Texts are in `"quotes"`, with `\"` for a quote. Times are `10s`, `1.5m` or `2h`, up to 24 hours.

In this chapter `[ ]` marks what can be left out, `|` separates possibilities, and capitals stand for
something you choose.

### Above the first quest

| Line | Meaning |
|---|---|
| `players 1..4` | How many can play, from 1 to 16. The quests begin when the lower number is there. Without this line `1..4`. |
| `fact NAME ["label"]: TYPE [= START]` | Something the quests remember. |
| `event NAME ["label"] [if CONDITION]` | Something a player does. While the condition does not hold it is refused, so write here when the game offers it. |
| `world event NAME ["label"] [if CONDITION]` | Something that happens without a player who did it. |
| `rule on EVENT [or EVENT ...] [if CONDITION] do CHANGES` | Changes facts whenever the event happens, whatever the quests are doing. |

`TYPE` is `bool`, a range such as `0..30`, or values such as `red | green | blue`. A fact starts as `false`,
the lowest number or the first value, unless `= START` says otherwise. Numbers stop at the ends of the range.

Words before `fact`:

- `player`: every player has their own. It is forgotten when the player leaves.
- `world`: the game sets it with `SetFact`, and quests only read it. All other facts belong to the quests.
- `secret`: never sent to clients.
- `chance` (only with `world`, also for events): it can happen, but players cannot make it happen. The checker
  makes sure that no quest depends on it.

`world fact round: 1..255 only rises` (or `only falls`) tells the checker that it never goes back, and refuses
the other way. Say this wherever it is true: a dead character does not come back, power stays on.

The events `player_joined` and `player_left` exist already.

### Quests

```
quest NAME ["Title"]
  start when CONDITION | start on EVENT [or EVENT ...] [if CONDITION]     without: at once
  fail when CONDITION
  repeatable                    starts again on its event once it is over; needs `start on`
  reward ...                    for completing it
  [player] [secret] fact ...    as above, but set back whenever this quest starts
  step ...
```

A quest is complete when every step that is not `optional` is done, skipped or closed by a choice.

### Steps

A step begins at once, or when the steps after `after` are done. Exactly one line says what finishes it:

| Line | The step is done |
|---|---|
| `on EVENT [or EVENT ...] [if CONDITION]` | when it happens and the condition holds |
| `on EVENT 30 times [if CONDITION]` | the thirtieth time |
| `on EVENT by 3 players [within 10s] [if CONDITION]` | when three different players have done it; `by all players`; `by 3 or all players` asks fewer than three when fewer are there. With `within`, all begin again if the time runs out |
| `when CONDITION` | as soon as it holds |
| `wait 45s` | when the time is over |

Everything else is optional:

| Line | Meaning |
|---|---|
| `after a, b or c` | `a` and any one of `b` and `c`. Skipped steps count as done. |
| `only if CONDITION` | Possible only while this holds. When it stops, the count, the players and the time begin again. |
| `optional` | The quest does not need it. |
| `hidden` | Clients see it only once it is done. |
| `choice NAME` | Of the steps with the same choice only the first one done counts. The others are closed, and so are steps after them. |
| `skip when CONDITION` | Not needed any more; what comes after goes on. |
| `instead of STEP when CONDITION` | Another way to do STEP, offered while the condition holds. Whichever is done first counts, and it stands in for STEP in every `after`. |
| `limit 90s` | It fails when this time runs out. |
| `fail when CONDITION`, `fail on EVENT ... [if CONDITION]` | It fails. |
| `failure retry` | What a failure does: do the step again. Needed as soon as a step can fail. |
| `failure retry from STEP` | Go back to an earlier step, and do everything after it again. |
| `failure skip`, `failure ends quest` | Go on without it, or fail the quest. |
| `failure ... do CHANGES` | Also change facts when it fails. |
| `do CHANGES` | Change facts when it is done. |
| `reward NAME [AMOUNT] [to player \| to everyone]` | `to player` is whoever finished the step. Without `to`: everyone. |
| `hint "text"` | Several give more away one after the other. |

`CHANGES` are separated by commas: `door = open`, `kills += 1`, `kills -= 1`, `code = random`,
`player.holds = key` for whoever did it, `everyone.holds = nothing`.

**Rewards are given exactly once.** `reward trophy` without an amount is a single thing: each player gets it once
for each run of the quest, also when the step is done again, when a second line gives it, or when the player
leaves and comes back. With an amount (`reward points 500`) each line gives it once.

### Conditions

`and`, `or`, `not`, brackets, and:

| | |
|---|---|
| `power`, `round >= 5`, `code == red`, `dial == code` | facts, also one against another |
| `player.zone == altar` | a fact of whoever does this; only in the `if` of an event raised by players |
| `any(player.down)`, `all(player.zone == altar)` | over the players who are there; `all` is false if there are none |
| `count(player.zone == altar) >= 2`, `count(...) == players` | how many players |
| `players >= 2` | how many are there |
| `done(step)`, `active(step)`, `done(quest)`, `active(quest)`, `failed(quest)` | in another quest: `done(quest.step)` |

### In which order things happen

Things happen one at a time. An event first finds everything that listens to it and whose condition holds
before anything has changed: first rules, then quest starts and steps, in the order of the file. Each of them
is looked at once more when its turn comes, so a rule can take away what a step below it needs. After that,
steps and quests are looked at until nothing changes. Completing comes before failing. A step does not begin
while its own `fail when` holds. Timers have the exact order of their times, in thousandths of a second.

## What the checker says

It plays every quest with every number of players from `players`, in every order. Players can always do every
event whose `if` holds, and world facts can always change unless `only rises` or `only falls` forbids it, so
write down what the game does not allow. Everything it reports comes with the shortest way to see it happen, and that
way has been played back on the real runtime rules.

| | |
|---|---|
| `dead-end` | From here the quest cannot be finished any more. An error if it also never fails; a warning if players can only wait until it fails. |
| `never-reached` | No way of playing begins, or finishes, this step. |
| `contradiction` | No values can ever meet this condition. |
| `never-holds` | They can, but not when it matters. |
| `reward-twice` | Players can earn the same thing from two lines; the second one gives nothing. |
| `race` | Two players act at the same moment and the order decides about the quest. An error if one order ruins it. |
| `endless` | Steps and quests keep changing each other. |

`PASS` means: no errors, and *every way of playing was tried*. If there are too many, it reports
`[incomplete]`, names the limit, and does not pass. Then use smaller ranges, fewer facts that
change freely, `only rises`, or `--states 3000000`.

### Things that can be lost

Whatever a player carries has to come back when that player leaves, dies or drops it. One rule does it, and
`put_down` also helps a player whose hands are full:

```quest
fact fuse: on_shelf | carried | used
player fact holds: nothing | fuse
event take_fuse if fuse == on_shelf and player.holds == nothing
event put_down
event use_box
rule on take_fuse do player.holds = fuse, fuse = carried
rule on put_down or player_left if player.holds == fuse do player.holds = nothing, fuse = on_shelf

quest lights
  step repair
    on use_box if player.holds == fuse
    do player.holds = nothing, fuse = used
```

### When somebody is dead, and other patterns

```quest
players 1..4
world fact doctor_alive: bool = true only falls
world player fact zone: outside | altar
secret fact code: red | green
fact dial: red | green
event talk_to_doctor if doctor_alive
event read_diary
event look_at_star
event turn_dial
event pull_lever
event kneel
event take_blade
event take_crown
world event round_started
event build_shield
rule on turn_dial if dial == red do dial = green
rule on turn_dial if dial == green do dial = red

quest secret
  step ask_doctor "Ask the doctor"
    on talk_to_doctor
  step read_diary "Find out what the doctor knew"
    instead of ask_doctor when not doctor_alive
    on read_diary

  step see_code "Look at the star"        # a different code in every game
    after ask_doctor
    on look_at_star
    do code = random
  step enter_code "Set the dial"
    after see_code
    on pull_lever if dial == code
    fail on pull_lever if dial != code
    failure retry

  step kneel "Kneel together"             # works alone and with four
    after enter_code
    on kneel by 3 or all players within 10s if player.zone == altar

  step take_blade
    after kneel
    choice ending
    on take_blade
    reward ending_dusk
  step take_crown
    after kneel
    choice ending
    on take_crown
    reward ending_dawn

quest shield                              # offered again every round
  start on round_started
  repeatable
  step build
    on build_shield
    limit 2m
    failure ends quest
    reward shield to player
```

## Changing a file later

`SaveQuests` returns text with names in it, and `LoadQuests` fits it to the file as it is now. To rename
something without losing it in old saves, write the old name behind it: `step repair "Repair it" was fix_box`,
the same for quests and for facts (`fact fuse was old_fuse: ...`).

- A new step that players are already past counts as skipped. In front of a step that is only being worked
  on, it has to be done first.
- Another choice that was already made closes a new step of that choice.
- Values that no longer exist go back to the start value, numbers are moved into the new range, running times
  never get longer than the new `limit`, `wait` or `within`.
- Rewards already given are not given again, also if they have moved to another step.
- Everything that did not fit is written to the log.

`QuestGraph.Reload` in the console does the same in a running game.

## In Unreal

On the component from `UQuestGraphComponent::GetQuestGraph(WorldContext)`, on the server:

| | |
|---|---|
| `RaiseEvent(Event, Who)` | `Who` is a pawn, controller, player state, or something such a pawn has fired. |
| `SetFact(Fact, Value, Who)`, `SetFactNumber` | For `world` facts. `Who` only for `player` facts. |
| `StartFile(Name)`, `StartText(Text, Name)` | Another quest file, from the beginning. |
| `SaveQuests()`, `LoadQuests(Text)` | |
| `GetHint(Quest, Level)` | The written hints from level 0 on, then what exactly to do next. |
| `Explain(Quest, Step)` | What a step still waits for. |
| `OnReward` | Hand out the reward here. |

They return what came of it (`Applied`, `NoEffect`, `NotNow`, ...). A refusal is a normal answer.

On the server and on clients: the arrays `Quests`, `Steps` and `Facts`, `GetFact`, `GetSecondsLeft(Step)`, and
the delegates `OnQuestChanged`, `OnStepChanged`, `OnFactChanged` and `OnStepFailed`. A step that is no longer to
be done is announced as `Gone`. For the screen of a player joining late, read the arrays first.

**Quest Graph Trigger** is a box. `Event` is raised when a player walks in, or by `Use` with `bInteraction`
(clients may stand up to `Reach` = 250 cm away). `Fact`, `ValueInside` (`true`) and `ValueOutside` (`false`) keep a
`world player` fact up to date while a player is inside: `Fact` = `zone`, `altar`, `outside`. On the
server, `OnTriggered` tells what came of the event, for example to remove what was picked up. On clients
`Use` returns `Sent`, and the answer arrives in `OnUseAnswered` of `UQuestGraphPlayerComponent`.

Project Settings, Plugins, Quest Graph:

| Setting | Default | |
|---|---|---|
| `Folder` | `Content/Quests` | Relative to the project. `Config/Quests` works too. |
| `bStartAutomatically` | on | Off: add the component to the game state yourself, or call `StartFile`. |
| `ReconnectSeconds` | 30 | A player who lost the connection keeps place, facts and slot this long. Until then `all players` still includes them. |
| `bCountBots` | off | Bots with a player state count as players. |
| `CheckerStates`, `HintStates` | 300000, 5000 | When the checker and the search for hints give up. |

Packaging: `.quest` files are not assets. Add this to `Config/DefaultGame.ini`:

```ini
[/Script/UnrealEd.ProjectPackagingSettings]
+DirectoriesToAlwaysStageAsUFS=(Path="Quests")
```

## How to tell that it works

- `python3 reuse.py core-test QuestGraph` tests the format, the rules and the checker.
- The automation test `Reuse.QuestGraph.ProjectQuestFiles` checks every quest file of the project. Run it with
  the game's own tests, so that no map ships with a dead end.
- In the console of a running game, on the server: `QuestGraph.Show` prints every quest, what each running
  step waits for, and whether the quest can still be finished. `QuestGraph.Raise <event>` and
  `QuestGraph.Set <fact> <value>` act for the first player. `QuestGraph.Check [file]` runs the checker.
- Mistakes in a file are logged as `Name.quest:line:column: error: ...` in `LogQuestGraph`.

## Multiplayer

- **The server owns everything**: the file, all facts, timers, chance and rewards. Clients do not need the file.
- **Clients may ask for one thing**: `Use` on a trigger. The server checks distance, rate and the quest's own
  conditions. There is no way for a client to raise an event by name; write a Server RPC of your own if a menu
  needs one, and decide in it whether the player may.
- **Everyone sees**, through replicated properties and so also after joining late: quests that have started, steps
  that are running or done, shared facts. Not `hidden` steps before they are done, and never `secret` facts.
- **Only the player concerned sees** their own `player` facts and rewards, through a component that the server adds
  to every player controller.
- A player who comes back within `ReconnectSeconds` goes on as before. After that `player_left` happens and their
  facts are forgotten, but not which rewards they had. People are recognized by their online identity, or by
  their name if they have none. Override `GetPlayerKey` for something else.

## Limits

- The checker trusts the file about the game: that an `event` can really be reached on the map, that a `world`
  fact can really change, and that no more people play than `players` says. With more, a warning is logged.
- It checks each quest by itself, with the other quests of the file running beside it. A quest that needs another one
  to be finished first counts as finishable if both can be.
- Races are looked for between two events at a time. A `random` that only the second one rolls, because of the
  first, is tried with its lowest value only.
- It does not know the game's code. An item that players lose in the game has to be lost in the file too.
- One file at a time. Up to 16 players, 1024 facts, events, rules, quests, steps and rewards each, 1 MB.
- Timers are exact among themselves, but the game notices them ten times a second.
- A reward earned while disconnected is handed over on return, but not if the game was saved and loaded in between.
- Titles, labels and hints are plain text in one language. For translation, use the names of quests and steps as keys.
