# LivingWorld

A world that goes on without the players. Factions hold regions, trade, spread, raid, make and break
treaties, avenge their dead and fall apart. News of it travels along the roads, late and sometimes
wrong. Every event knows its causes, so the history can be told, and quests come out of what is really
going on. There is no story to write first: a seed gives a complete world with a past.

## Use it

Add a **Living World Region Component** to any actor on the map that marks a place, and give it a
`RegionName`. That is all: the server makes a world around the places on the map, with 16 more lands
beyond it, simulates 240 days of history and goes on from there, one day in 2.5 real minutes.

```cpp
#include "LivingWorldSubsystem.h"
#include "LivingWorldView.h"

ULivingWorldSubsystem* Living = ULivingWorldSubsystem::Get(this);

// Server: tell the world what players did. The region is the one the player is in.
FLivingWorldDeed Deed;
Deed.Kind = ELivingWorldDeedKind::GiveGoods;
Deed.Good = ELivingWorldGood::Food;
Deed.Amount = 200;
FLivingWorldDeedReport Report = Living->ReportDeed(PlayerController, Deed);

// Server: who holds this place, and what do they think of this player?
FLivingWorldPlace Place;
FLivingWorldFaction Holder;
Living->GetPlace(Living->GetRegionAt(GetActorLocation()), Place);
Living->GetFaction(Place.Owner, PlayerController, Holder); // Holder.Opinion, Holder.Standing

// User interface, on any machine: what this player knows.
if (const ALivingWorldView* View = Living->GetView(GetOwningPlayer()))
{
	const FLivingWorldKnowledge& Known = View->GetKnowledge(); // Places, Factions, News, Quests
}
```

Blueprint: `Get Living World Subsystem` > `Report Deed`, `Get Place`, `Get Faction`, `Get News`, `Get View`.

| Event of the subsystem | Where | Use it for |
|---|---|---|
| `OnEventNearPlayers` | server | staging what happens near a player: raids, plague, a new leader |
| `OnRegionEntered` | server, and the player's client | "Entering Harbour, held by ..." |
| `OnNewsHeard` | the same | rumours in the log, or spoken by characters |
| `OnQuestOffered`, `OnQuestGone` | the same | the quest list |

`OnOwnerChanged` of the region component tells the place itself, for banners and guards.

**Quests.** Each one names a giver who exists, the reason, what happens if nobody helps, and the ids
for the deed that solves it: see the tooltips of `ELivingWorldQuestKind` and `ELivingWorldDeedKind`.
The game makes the mission, the marker and the reward. `Key` stays the same while the reason exists, and
`OnQuestGone` comes when the reason is gone, whoever removed it.

**Deeds have consequences later.** Opinions change when the news reaches the leaders, after hours or
days. With `bWitnessed` off somebody else may be blamed. `Explain(Event)` gives the chain of causes of
any event, so a war can lead back to a player's murder of an envoy.

**Round-based survival.** Put a region component on every map piece. When a round ends, call `SetDanger`
with how bad things are and report `SecureRegion`; report `GiveGoods` for supplies brought back. With a
`SaveSlot`, all maps of the game are places in one world, and history goes on from map to map.

**People and roads (server).** `GetPeople` and `GetPerson` give the named characters of a region with
age, character, kin, rivals and what they feel about a player. `GetParties` gives the caravans and
armies on the road, with a location if both ends are on the map, so they can be spawned as actors.
Report `DestroyParty` or `KillPerson` when players defeat them.

## A world of your own

Create a data asset of class `LivingWorldSetup`, press **Generate**, change what you like and select it in
the project settings. Everything left empty is made up from the seed. A region component whose
`RegionName` is in the asset is that region. `Tuning` has multipliers for war, trade, calamities,
resistance, and the speed and errors of rumours. `StartWorld(Setup, Seed)` does the same from code.

## Settings

Project Settings > Game > Living World.

| Setting | Default | Meaning |
|---|---|---|
| `Setup` | none | the asset above |
| `Seed` | 0 | 0 is a new seed for every new world; it is written to the log |
| `DistantRegions` | 16 | lands that are not on the map; not used with a `Setup` |
| `bStartWithoutRegions` | off | for maps without region components |
| `DaysPerHour` | 24 | game days per real hour |
| `OfflineSpeed` | 0.1 | speed while the server is off, compared to on |
| `MaxOfflineDays` | 120 days | the most that can happen in one absence |
| `MaxMsPerFrame` | 0.5 ms | simulation time per frame |
| `RefreshSeconds` | 1 s | how often players are brought up to date |
| `SaveSlot` | none | load at start, save every `SaveSeconds` (300 s) and at the end |

On the region component: `Radius` 5000 cm (a point belongs to the region with the smallest distance
divided by radius), `People` 0 (by seed). Components with the same name are one region.

A saved world keeps the setup it was made with. To begin again, call `StartWorld` or delete the slot.
Games with their own save system use `MakeSave` and `ApplySave`.

## Multiplayer

- Only the server simulates. Clients cannot send anything; `ReportDeed` on a client does nothing. Call it
  where the server has decided that the deed happened.
- Every player has one `ALivingWorldView`, replicated to that player only. It holds the present state of
  their region and its neighbours, other places as last seen, or only who is said to hold them
  (`SeenDay` -1), the last 40 rumours, and up to 32 quests: those nearby, and those heard of before.
  Late joiners receive it like everyone else.
- On a client the subsystem answers from that view, and what players cannot know comes back empty.
- On a listen server the subsystem knows everything, so user interfaces should use the view.
- Players are recognised by online id, and without one by name. Use `SetPlayerKey` for ids of your own.
  Returning players keep their reputation and what they know.

## Is it working?

- The log says `A world with seed ... begins` or `Loaded the world of day ...`.
- `LivingWorld.History 50` in the server's console writes the history and its stories to the log.
- `GetDaysBehind` should be 0 after a while. If it grows, lower `DaysPerHour` or raise `MaxMsPerFrame`.

## What the core tests measured

| | |
|---|---|
| 200 worlds, 400 days each | none died out, none fell to one power, all ended with different maps; 21 had 150 quiet days in a row |
| 10 worlds, 3000 days each | the same; longest peace 334 days |
| Each of the 200 worlds, on average | 7.3 wars, 0.8 betrayals, 1 fallen faction |
| Regions by the hour instead of by the day | people +1.2 %, soldiers +0.9 %, goods used +0.4 %, deaths -5.3 %, caravans -0.9 % |
| 3600 changes of detail at random moments | not one person or measure of goods appeared or vanished |
| 365 days offline, 24 regions | about 50 ms, in 62000 steps |
| 256 regions, 32 factions | about 5 ms per game day; saves have 138 KB |

## Limits

- Not yet compiled or run in Unreal. The core is tested on its own; the Unreal layer only matches
  hand-written stand-ins, and no automation test covers a remote client.
- At most 256 regions, 32 factions and 256 remembered players. After that, players whom nobody in the
  world remembers are forgotten.
- It simulates numbers. It spawns no actors, and runs no fights or conversations.
- `StartWorld` simulates `HistoryDays` at once: about 50 ms for 24 regions, over a second for 256.
- One step cannot be interrupted. It normally takes microseconds, but the council of a faction in a world
  of 256 regions can take several milliseconds.
- `Trade` near 0 starves places that cannot feed themselves, and with `Resistance` 0 one power often
  takes most of the world. The rates above are for the defaults.
- A place that is not loaded when the world begins, or is on another map, takes over one of the distant
  lands with its people and its past, and gives it its name. So have at least as many `DistantRegions` as
  such places, or name them in a `Setup` to decide where they are.
- Give every region component a `RegionName`. Without one saves use the name of its actor, which can
  occur twice in different levels.
- Region components must exist on server and clients, at the same location, and must not move.
- Names and texts are in English.
