# ArenaEconomy

The economy of a co-op survival arena: points for hits and kills, doors that cost points, weapons on walls, a
random weapon box, perks, upgrades, traps and purchases paid together. Everything is data, the server
decides every purchase, and a report finds areas that can never be opened and prices that stop mattering.

Not yet run in Unreal: see `python reuse.py list`.

## Use it

1. Add the component **Arena Economy** to the game state. It gives every player an **Arena Player** component.
2. Add the component **Arena Purchasable** to a door. In `Offer`, set `Price` to `750` and add the effect `OpenDoor`.
3. When the player presses the use key, call `Interact` of that component with their pawn, on their
   machine or on the server.
4. On the server, call `ReportHit` and `ReportKill` of Arena Economy when an enemy is hit or dies, and
   `StartRound` when a round begins.

The door now costs 750 points, disappears for everyone, and works for players who join later.

```cpp
#include "ArenaEconomyComponent.h"      // module "ArenaEconomy"
#include "ArenaPlayerComponent.h"
#include "ArenaPurchasableComponent.h"

// Constructor of the game state
Arena = CreateDefaultSubobject<UArenaEconomyComponent>(TEXT("Arena"));

// Use key
if (UArenaPurchasableComponent* Seller = HitActor->FindComponentByClass<UArenaPurchasableComponent>())
{
	Seller->Interact(GetPawn());
}

// Server: damage and death of an enemy
UArenaEconomyComponent::Get(this)->ReportHit(InstigatorPawn, this, Damage, bHead ? FName("headshot") : FName());
UArenaEconomyComponent::Get(this)->ReportKill(KillerPawn, this, bHead ? FName("headshot") : FName());

// BeginPlay, server: give the actual weapon or ability in this UFUNCTION(APlayerState*, FName, EArenaItemChange, int32)
Arena->OnItemChanged.AddDynamic(this, &AMyGameState::OnItemChanged);
```

`Change` is `Given`, `Removed`, `LevelChanged` (`Amount` is the level) or `Refilled` (ammunition, only told on the server).
It is also called after loading a save and when a player comes back, so it is the only place that hands out items.

For the screen: `GetPoints`, `OnPointsChanged` and `OnAnswer` of Arena Player, `GetQuote` of the purchasable
(price, and why it would be refused), and `Describe(Why)` for a sentence such as "Not enough points".

## Data

Create a data asset **ArenaEconomyData** and set it as `Data` of Arena Economy before play begins. An offer is either in its
`Offers`, in a data table with the row type `ArenaOffer` (`Row` of the purchasable), or in the purchasable itself.
A purchasable with only `Offer.Id` sells the offer with that name from the data asset.

| To make | Offer | Also needed |
|---|---|---|
| Door | Price `750`, `OpenDoor` | `Doors` with `From` and `To`, for the map check |
| Weapon on a wall with cheaper ammunition | `owned(shotgun) ? 250 : 500`, `GiveItem shotgun` | Item with `bRefill`, a Slot `weapon` with 2 places and `bReplace` |
| Perk, four at most | `2500`, condition `power`, `GiveItem health` | Items in a Slot `perk` with 4 places. Modifiers change a Stat |
| Power switch | `0`, `SetVariable power 1` | |
| Upgrade | `held_level == 1 ? 5000 : 15000`, `UpgradeHeld weapon` | `HighestLevel` 3. Call `SetHeldItem` when a player changes weapon |
| Trap | `1000`, `SetVariable trap 1` for 30 s, `TeamCooldown` 90 | `OnVariableChanged` turns it on and off |
| Paid together | `10000`, `bShared`, `LimitPerTeam` 1 | `Buy(Offer, Part)`, `Withdraw(Offer)`. Who leaves gets their part back |
| Random box | `950`, `RollBox box` | A Box. One purchasable at each place, with its `BoxPlace` |

An item, door or variable that is only named by an effect exists with default settings. Names ignore case.

**Formulas** are for `Price`, `Condition` and the `Amount` of an earning. Operators as in C++, `a ? b : c`, `min max clamp pow
floor ceil abs round_to(value, step)`, and:

| | |
|---|---|
| `round`, `players` | Current round, connected players |
| `count`, `team_count` | Times this offer was bought by the buyer, by everyone |
| `owned(item)`, `level(item)`, `held_level`, `team_owned(item)` | What the buyer has, and the team |
| `bought(offer)`, `team_bought(offer)` | Times another offer was bought |
| `open(door)`, `reachable(zone)` | 1 or 0 |
| `power` or `var(power)`, `stat(damage)` | A variable, a stat of the buyer |

Names with spaces or signs go in single quotes: `owned('Quick Revive')`. A price is rounded, and one below 0 or that is
not a number refuses the purchase.

**Defaults**

- 500 points at the start, at most 1,000,000,000. 5 requests per second for each player, 10 at once.
- Earning: hit 10 (10 times per enemy at most), kill 60, kill with the tag `headshot` 100, assist 25 (20 % of the damage, within
  10 s), `repair` 10 and at most 100 per round: `Earn(Player, "repair", Barricade)`. An enemy pays for one death only. With
  pooled enemies, call `ForgetEnemy` when one is used again.
- Box: 4 s spin, 8 s for the buyer, 4 s for everyone, then the item is gone. It never offers what the player has or may not
  have. `MoveAfter` 4 rolls and `MoveChance` 0 (never moves; the roll that moves it is refunded). `LuckAfter` and
  `SureAfter` protect against bad luck and are off. `GetOdds` gives the exact chances of the next roll.
- Stats: base, plus `Add`, times `Percent` together, times each `Multiply`, then the largest `Set`, then the limits. The order of
  purchases never matters. Read them with `GetStat`: the game applies them.
- `Reach` 250 cm from the pawn to the bounding box of the actor, plus `ExtraReach` 100 cm on the server.
- `bHideWhenOpen` is on: turn it off to animate the door with `OnDoorChanged`.

## Multiplayer

- **The server owns** points, items, doors, variables, stock and boxes. Call everything that changes them there.
- **Clients may ask** to buy, take back their part, or take an item from the box, for their own player. The server checks the
  rate, the distance to a purchasable that sells it, `MayBuy` (override it on a child of Arena Economy, such as for a player who is
  down), then all rules. A repeated or late request is never carried out twice.
- **Everyone sees** open doors, reached zones, variables, boxes, stock, and points, items and stats of all players. Only the player sees
  their quotes. All of it is replicated state, so late joiners have it, and the delegates tell whoever listens since BeginPlay.
- Nothing is predicted: `IsWaitingFor` is true until the answer comes. What a box rolled is known when it starts to
  spin, so that the animation can end on it. `GetServerTime` is the clock for its times.
- A player who comes back has everything again, by their online id, also when the old connection has not timed out yet. **Without
  online ids** whoever joins gets what the first one who left had: override `GetPlayerKey` when you have something better.
- The actor with a purchasable must exist on the server and on clients. The actor with Arena Economy must always be relevant.

`Save` and `Load` keep everything, including players who are not there. A damaged save is refused and changes nothing.
After changing the data, whatever still has the same name is restored.

## Is it working?

- `ArenaEconomy.Report 4 30` in the console of the server (players, rounds) logs the current state and writes
  `Saved/ArenaEconomy/Report.txt`: why each player cannot buy each offer, the last 50 changes of points, what can **never** be bought or reached, what can be
  **lost for ever** and by which purchases, when everything is affordable, and which way to spend is the best. It takes seconds and stops the game meanwhile. In an
  editor script: `MakeReport` and `FindProblems` of the data asset.
- Mistakes in the data are errors in the log category `LogArenaEconomy`, with the name of the offer or actor.
- Tests: `Reuse.ArenaEconomy.*`.

## Limits

- The map check knows only `Zones`, `Doors` with `From` and `To`, and the `Zones` of an offer. It says so when it cannot prove
  something either way. It plans for one player who has enough time to earn, and treats every box item as possible.
- The balance report plays simple players against `6 + 3 * round * players` enemies. It compares prices, it does not predict real matches.
- Walls do not matter for the distance. Check that in `MayBuy` if it does for you.
- A door without `Offer.Id` has the name of its actor. Set the `Id` when the actor is spawned while playing or the same level
  is loaded several times.
- One Arena Economy per world. About 2,000 offers, because each player gets a list of quotes.
