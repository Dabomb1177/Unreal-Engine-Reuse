# ArenaEconomy

The economy of a co-op survival arena: points for hits and kills, doors that cost points, weapons on walls, a
random weapon box, perks, upgrades, traps and purchases paid together. Everything is data, the server
decides every purchase, and a report finds areas that can never be opened and prices that stop mattering.

Not yet run in Unreal: see `python reuse.py list`.

## Use it

1. Add the component **Arena Economy** to the game state. It gives every player an **Arena Player** component.
2. Turn a door that is already in the level into one that costs points: select it, press **Add** in the Details panel and
   choose **Arena Purchasable**. In that component set `Offer > Price` to `750`, add one element to `Offer > Effects` and
   set its `Kind` to `Open Door`. Leave everything else as it is. For many doors, do the same once in their Blueprint.
3. When the player presses the use key, find the actor in front of them, get its Arena Purchasable and call `Interact` with
   the pawn, on the machine of the player or on the server.
4. On the server, call `ReportHit` and `ReportKill` of Arena Economy when an enemy is hit or dies, and
   `StartRound` when a round begins.

The door now costs 750 points and disappears for everyone, also for players who join later. For enemies to walk through it,
the project setting *Navigation Mesh > Runtime Generation* must be `Dynamic`. With HordeNav there is a cheaper way that also
opens the spawn points behind it: *A door* in `docs/zombies-game.md` of the repository of this plugin.

```cpp
#include "ArenaEconomyComponent.h"      // add "ArenaEconomy" to the module dependencies in Build.cs
#include "ArenaPlayerComponent.h"
#include "ArenaPurchasableComponent.h"

// Constructor of the game state
Arena = CreateDefaultSubobject<UArenaEconomyComponent>(TEXT("Arena"));

// Constructor of a door, instead of step 2
Purchasable = CreateDefaultSubobject<UArenaPurchasableComponent>(TEXT("Purchasable"));
Purchasable->Offer.Price = TEXT("750");
Purchasable->Offer.Effects.AddDefaulted_GetRef().Kind = EArenaEffect::OpenDoor;

// Use key, in the character
FHitResult Hit;
const FVector Eyes = GetPawnViewLocation();
GetWorld()->LineTraceSingleByChannel(Hit, Eyes, Eyes + 300 * GetControlRotation().Vector(), ECC_Visibility, FCollisionQueryParams(NAME_None, false, this));
UArenaPurchasableComponent* Seller = Hit.GetActor() ? Hit.GetActor()->FindComponentByClass<UArenaPurchasableComponent>() : nullptr;
if (Seller)
{
	Seller->Interact(this);
}

// Server: damage and death of an enemy. Damage is what it really lost
UArenaEconomyComponent* Arena = UArenaEconomyComponent::Get(this);
Arena->ReportHit(InstigatorPawn, this, Damage, bHead ? FName("headshot") : FName());
Arena->ReportKill(KillerPawn, this, bHead ? FName("headshot") : FName());

// BeginPlay, server: give the actual weapon or ability in this UFUNCTION(APlayerState*, FName, EArenaItemChange, int32)
Arena->OnItemChanged.AddDynamic(this, &AMyGameState::OnItemChanged);
```

`Change` is `Given`, `Removed`, `LevelChanged` (`Amount` is the level) or `Refilled` (ammunition, only told on the server).
It is also called after loading a save and when a player comes back. It is not called again for a new pawn, and a player can
have items before they have a pawn: when a pawn is possessed, give it everything in `GetItems` of Arena Player.

For the screen: `GetPoints`, `OnPointsChanged` and `OnAnswer` of Arena Player, `GetQuote` of the purchasable
(price, and why it would be refused), and `Describe(Why)` for a sentence such as "Not enough points".

## Data

Create a data asset **ArenaEconomyData** and set it as `Data` of Arena Economy before play begins. An offer is either in its
`Offers`, in a data table with the row type `ArenaOffer` (`Row` of the purchasable), or in the purchasable itself.
A purchasable with only `Offer.Id` sells the offer with that name from the data asset. An offer with `bAnywhere` is sold in a
menu, by `Buy(Offer)` of Arena Player, without any actor.

| To make | Offer | Also needed |
|---|---|---|
| Door | Price `750`, `OpenDoor` | `Doors` with `From` and `To`, for the map check |
| Weapon on a wall with cheaper ammunition | `owned(shotgun) ? 250 : 500`, `GiveItem shotgun` | Item with `bRefill`, a Slot `weapon` with 2 places and `bReplace` |
| Perk, four at most | `2500`, condition `power`, `GiveItem health` | Items in a Slot `perk` with 4 places. Modifiers change a Stat |
| Power switch | `0`, `SetVariable power 1` | |
| Upgrade | `held_level == 1 ? 5000 : 15000`, `UpgradeHeld weapon` | `HighestLevel` 3. Call `SetHeldItem` when a player changes weapon |
| Trap | `1000`, `SetVariable trap 1` for 30 s, `TeamCooldown` 90 | `OnVariableChanged` turns it on and off |
| Paid together | `10000`, `bShared`, `LimitPerTeam` 1 | `Interact(Pawn, Part)`, and `Withdraw(Offer)` of Arena Player. `GiveItem` goes to all who paid |
| Random box | `950`, `RollBox box` | A Box. One purchasable at each place, with its `BoxPlace` |

An item, door or variable that is only named by an effect exists with default settings. Names ignore case.

**Names of doors.** Without `Offer.Id`, offer and door have the name of the actor (`BP_Door_2`, not its label in the Outliner), and
in a level other than the main one the name of that level first: `Cellar.BP_Door_2`. Set the `Id` to mention a door in `Doors` or
in a formula, and for actors that are spawned while playing if you use `Save`.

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
  `SureAfter` protect against bad luck and are off. `GetOdds` gives the exact chances of the next roll. With `TeamSeconds` 0
  nobody else can take what a player rolled.
- Stats: base, plus `Add`, times `Percent` together, times each `Multiply`, then the largest `Set`, then the limits. The order of
  purchases never matters. Read them with `GetStat`: the game applies them.
- `Reach` 250 cm from the pawn to the bounding box of the actor, with its triggers, plus `ExtraReach` 100 cm on the server.
- `bHideWhenOpen` is on: turn it off to animate the door with `OnDoorChanged`.

## Multiplayer

- **The server owns** points, items, doors, variables, stock and boxes. Call everything that changes them there.
- **Clients may ask** to buy, take back their part, or take an item from the box, for their own player. The server checks the
  rate, the distance to a purchasable that sells it, `MayBuy`, then all rules. Without a pawn, only `bAnywhere` offers can be bought. A
  repeated or late request is never carried out twice. A player who is down can still buy: override `MayBuy` in a child of Arena
  Economy to refuse it.
- **Everyone sees** open doors, reached zones, variables, boxes, stock, and points, items and stats of all players. Only the player sees
  their quotes. All of it is replicated state, so late joiners have it, and the delegates tell whoever listens since BeginPlay.
- Nothing is predicted: `IsWaitingFor` is true until the answer comes. What a box rolled is known when it starts to
  spin, so that the animation can end on it. `GetServerTime` is the clock for its times.
- **Who is who.** A player who comes back has everything again by their online id, also when the old connection has not timed out
  yet. A player without one is a guest: what they have is gone when they leave, and nobody else ever gets it. Bots are guests too.
  Without an online id, players on the machine of the server are `local-0` and so on, so that offline saves work. Override `GetPlayerKey` for accounts of
  your own, but never return the player name: anyone can choose it and would take over what its owner has. For the same reason,
  use an online service that checks ids for a public game. The service `NULL` does not.
- What was paid together goes back when the player leaves, and when no actor sells the offer any more.
- An actor with a purchasable that is part of a level needs nothing. One that is spawned while playing must be spawned by the server
  and have *Replicates* on. A level from *Load Level Instance* needs the same *Optional Level Name Override* on every machine.
- The arena adds Arena Player while playing. To have it from the start, create it in the constructor of your player state with
  `CreateDefaultSubobject<UArenaPlayerComponent>(TEXT("ArenaPlayer"))`: the arena then uses that one.

`Save` and `Load` keep everything, including players who left, except guests. A damaged save is refused and changes nothing. After changing
the data, whatever still has the same name is restored. What belongs to a level that is not loaded yet waits for it.
**Another map starts from zero:** to continue there, `Save` before you travel, keep the bytes in the game instance, and `Load` them after
`Super::BeginPlay()` of the new game state. Guests start again.

## Is it working?

- `ArenaEconomy.Report 4 30` in the console of the server (players, rounds) logs the current state and writes
  `Saved/ArenaEconomy/Report.txt`: why each player cannot buy each offer, the last 50 changes of points, what can **never** be bought or reached, what can be
  **lost for ever** and by which purchases, when everything is affordable, and which way to spend is the best. It takes seconds and stops the game meanwhile. In an
  editor script: `MakeReport` and `FindProblems` of the data asset.
- The report says "not known" whenever it could not prove something, and why. Everything it does not mention is proven for what its first line says.
- Mistakes in the data are errors in the log category `LogArenaEconomy`, with the name of the offer or actor.
- Tests: `Reuse.ArenaEconomy.*`.

## Limits

- The map check knows only `Zones`, `Doors` with `From` and `To`, and the `Zones` of an offer, and lists the offers without. It plans for one
  player who has enough time to earn, takes every box item as possible, and does not think of a player who leaves with a key.
- The balance report plays simple players against `6 + 3 * round * players` enemies. It compares prices, it does not predict real matches.
- Walls do not matter for the distance. Check that in `MayBuy` if it does for you.
- One Arena Economy per world, on an actor that is always relevant. At most 1,000 offers have a price on the screen, because each
  player gets a list of quotes.
