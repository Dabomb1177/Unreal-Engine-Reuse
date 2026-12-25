#pragma once

#include "Core/Definition.h"
#include "Core/Expression.h"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

/**
 * The compiled economy: every name became an index and every formula a program. Rules change a World
 * and nothing else, so the running game, the planner and the simulator all follow the same rules.
 */
namespace reuse::arenaeconomy
{
/** Why a request was refused. Sent to clients, so only append. */
enum class Refusal : std::uint8_t
{
	None,
	UnknownPlayer, UnknownOffer, BadRequest, StaleRequest, RequestReused, TooFast,
	NotEnoughPoints, PriceChanged, PriceInvalid,
	ConditionNotMet, SoldOut, PlayerLimit, TeamLimit, CoolingDown,
	AlreadyOwned, SlotsFull, MissingItem, NothingHeld, FullyUpgraded, AlreadyOpen, NothingToGain,
	BoxBusy, BoxMoving, BoxEmpty, BoxNotReady, NotYours, NothingThere,
	NothingPaid,
	TooFar, GameRefused, // decided outside the core
};
std::string_view ToText(Refusal Why);

struct Holding
{
	std::int32_t Count = 0;
	std::int32_t Level = 0;
	std::int32_t Reserved = 0; // waiting in a box
	std::uint32_t Order = 0;   // when it was first received
	bool operator==(const Holding&) const = default;
};

struct Buyer
{
	bool bActive = false;
	std::int32_t Held = -1; // the item in the player's hands
	std::vector<Holding> Items;
	std::vector<std::int32_t> Bought;
};

/** Everything purchases can change, except points and the state of boxes. */
struct World
{
	std::int32_t Round = 1;
	std::int32_t Players = 0;
	std::uint32_t LastOrder = 0;
	std::vector<double> Variables;
	std::vector<double> VariableUntil; // 0 when it stays
	std::vector<std::uint8_t> Open;
	std::vector<std::uint8_t> Reached;
	std::vector<std::int32_t> TeamBought;
	std::vector<std::int32_t> Stock;
	std::vector<Buyer> Buyers;
};

enum class EventKind : std::uint8_t
{
	Earned, // Index is the earning rule, Amount the points
	ItemGiven, ItemRefilled, ItemUpgraded, ItemRemoved, // Amount is the count, or the level after an upgrade
	DoorOpened, ZoneReached, VariableChanged,
	OfferBought, SharedPaid, SharedReturned, // Amount in points
	BoxRolled, BoxTaken, BoxExpired, BoxLeaving, BoxArrived, // Index is the box, Amount the item or place
};

struct Event
{
	EventKind Kind = EventKind::Earned;
	std::int32_t Player = -1;
	std::int32_t Index = -1;
	std::int32_t Amount = 0;
};
using Events = std::vector<Event>;

class Rules
{
public:
	struct Effect { EffectKind Kind; std::int32_t Target; double Amount; double Seconds; };
	struct Offer
	{
		Expression Price;
		Expression Condition;
		std::vector<Effect> Effects;
		std::vector<std::int32_t> Zones;
		std::int32_t Box = -1;
	};
	struct Item
	{
		std::int32_t Slot = -1;
		std::int32_t Most = 1; // for one player, with the team limit applied
		bool bGivesPlaces = false;   // changes how many items a slot can hold
		bool bCanTakePlaces = false; // and possibly to fewer
	};
	struct Slot { std::int32_t PlacesStat = -1; std::vector<std::int32_t> Items; };
	struct Door { std::int32_t From = -1; std::int32_t To = -1; };
	struct Modifier { std::int32_t Item; ModifierDef Def; };
	struct Box { std::vector<std::int32_t> Items; std::vector<Expression> Conditions; std::vector<std::int32_t> PlaceZones; };

	/** All problems are reported, each naming the thing it is in. On failure these rules must not be used. */
	bool Compile(const Definition& Source, std::vector<std::string>& Problems);

	/** What was compiled, including the things that effects declared, with names in lower case. */
	const Definition& Source() const { return Def; }
	/** Kind says what kind of thing is named: any Reading that takes a name. */
	std::int32_t Find(Reading Kind, std::string_view Name) const;
	std::int32_t FindBox(std::string_view Name) const;
	std::int32_t FindEarning(std::string_view Name) const;
	bool CompileFormula(std::string_view Text, Expression& Result, std::string& Problem) const;

	World Start() const;
	/** Someone with nothing but the items everyone starts with. */
	Buyer NewBuyer() const;

	double Value(const World& W, std::int32_t Who, std::int32_t OfferIndex, Symbol What) const;
	double Evaluate(const Expression& Formula, const World& W, std::int32_t Who, std::int32_t OfferIndex = -1) const;
	double Stat(const Buyer& B, std::int32_t StatIndex) const;
	std::int32_t Places(const Buyer& B, std::int32_t SlotIndex) const;

	/** -1 when the formula has no usable result. */
	Points Price(const World& W, std::int32_t Who, std::int32_t OfferIndex) const;
	/** Limits, stock and condition. */
	Refusal Allows(const World& W, std::int32_t Who, std::int32_t OfferIndex) const;
	/** Why one effect alone would fail or do nothing now, or None. */
	Refusal Blocks(const World& W, std::span<const std::int32_t> Who, const Effect& E) const;

	/**
	 * Applies every effect except the box roll and counts the purchase. When it is refused, W is left
	 * half changed: work on a copy and throw it away.
	 */
	Refusal Apply(World& W, std::span<const std::int32_t> Who, std::int32_t OfferIndex, double Now, Events& Happened) const;

	/** Whether there is room for more of an item. */
	Refusal CanHold(const World& W, std::int32_t Who, std::int32_t ItemIndex, std::int32_t Count) const;
	/** The same, but a refill always fits. */
	Refusal CanReceive(const World& W, std::int32_t Who, std::int32_t ItemIndex, std::int32_t Count) const;
	Refusal Give(World& W, std::int32_t Who, std::int32_t ItemIndex, std::int32_t Count, Events& Happened) const;
	Refusal Take(World& W, std::int32_t Who, std::int32_t ItemIndex, std::int32_t Count, Events& Happened) const;
	/** Losing an item that granted a place also loses the newest item that needed the place. */
	void Refit(Buyer& B, std::int32_t Who, Events& Happened) const;
	bool OpenDoor(World& W, std::int32_t DoorIndex, Events& Happened) const;
	bool SetVariable(World& W, std::int32_t VariableIndex, double Value, double Until, Events& Happened) const;
	void StartRound(World& W, std::int32_t Round) const;
	void UpdateReached(World& W, Events& Happened) const;

	/** Weights of every entry of a box for one player, and their sum. Dry is the rolls since the last rare item. */
	std::uint64_t BoxWeights(const World& W, std::int32_t Who, std::int32_t BoxIndex, std::int32_t Dry, std::vector<std::uint64_t>& Weights) const;

	std::vector<Offer> Offers;
	std::vector<Item> Items;
	std::vector<Slot> Slots;
	std::vector<Door> Doors;
	std::vector<Box> Boxes;
	std::vector<std::vector<Modifier>> Modifiers; // for each stat
	std::vector<Expression> EarnAmounts;

private:
	class Compiler;
	using Names = std::unordered_map<std::string, std::int32_t>;
	enum class Table : std::uint8_t { Variables, Zones, Doors, Stats, Slots, Items, Offers, Boxes, Earnings, Number };

	static Table TableOf(Reading Kind);
	std::int32_t FindIn(Table In, std::string_view Name) const;
	void RemoveItem(Buyer& B, std::int32_t Who, std::int32_t ItemIndex, Events& Happened) const;
	/** Gives the item without asking, and takes away what has no place any more. */
	void Put(Buyer& B, std::int32_t Who, std::int32_t ItemIndex, std::int32_t Count, std::uint32_t Order, Events& Happened) const;
	std::int32_t Newest(const Buyer& B, std::int32_t SlotIndex) const;
	double NewValue(const World& W, const Effect& E) const;

	Definition Def;
	std::array<Names, std::size_t(Table::Number)> Index;
};
}
