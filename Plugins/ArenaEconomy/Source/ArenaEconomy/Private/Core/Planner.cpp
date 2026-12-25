#include "Core/Planner.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <numeric>
#include <queue>

namespace reuse::arenaeconomy
{
namespace
{
constexpr double Never = std::numeric_limits<double>::infinity();
constexpr double ManyTimes = 1e9;

template <class T> auto& Of(T& Things, std::int32_t Index) { return Things[std::size_t(Index)]; }

/** Moving a fact this way works against someone who wants it to move that way. */
bool Conflicts(Slope Pushed, Slope Wanted) { return Overlaps(Pushed, Opposite(Wanted)); }

Slope TruthSlope(const Range& Value)
{
	return Value.Moves == Slope::None || Value.Low >= 0 ? Value.Moves : Value.High <= 0 ? Opposite(Value.Moves) : Slope::Mixed;
}

bool AsksForHeld(const Expression& Formula)
{
	return std::any_of(Formula.Inputs().begin(), Formula.Inputs().end(), [](Symbol S) { return S.Kind == Reading::HeldLevel; });
}

void Include(Range& Known, double Value)
{
	Known.Low = std::min(Known.Low, Value);
	Known.High = std::max(Known.High, Value);
}
}

/** The choices that matter for one goal. Everything else keeps its first value. */
struct Planner::Slice
{
	std::vector<std::int32_t> Members;
	std::vector<std::uint8_t> bIn;     // for each choice
	std::vector<Slope> Wanted;         // for each fact: which way someone wants it to move
	std::vector<std::int32_t> Tracked; // facts that can change and that matter
	std::vector<std::int32_t> Restocked; // offers of which the stock left in this round matters
	std::vector<std::int32_t> Ordered;   // items of which it matters which one is the newest
	std::vector<std::int32_t> Harmless; // choices that cannot do damage when they are made as soon as possible
	std::vector<std::uint8_t> Turns;     // for each round, whether anything that matters differs from the round before
	bool bRounds = false;
	bool bRoundsHarmless = false;
	bool bForRoute = true;
	bool bPersonal = false; // something is different for each player, so a team can do more than one of them alone
};

/** For each fact, all values it can take as far as we know. */
struct Planner::Bounds
{
	std::vector<Range> Facts;
	std::vector<std::uint8_t> CanReach;
	std::vector<std::int32_t> Changed; // facts that got a wider range
	const World* From = nullptr;

	void Include(std::int32_t Fact, double Value)
	{
		Range& Values = Of(Facts, Fact);
		if (Value < Values.Low || Value > Values.High)
		{
			reuse::arenaeconomy::Include(Values, Value);
			Changed.push_back(Fact);
		}
	}
};

Planner::Planner(const Rules& InRules, const PlannerSettings& InSettings)
	: Planner(InRules, InSettings, InSettings.LastRound)
{
	if (Settings.LongestMatch > Settings.LastRound)
	{
		PlannerSettings Long = Settings;
		Long.LastRound = Settings.LongestMatch;
		LongMatch.reset(new Planner(R, Long, Settings.LastRound));
	}
}

Planner::Planner(const Rules& InRules, const PlannerSettings& InSettings, std::int32_t SettledFrom)
	: R(InRules), Settings(InSettings), First(InRules.Start()),
	NumItems(std::int32_t(InRules.Items.size())), NumVariables(std::int32_t(First.Variables.size())),
	NumDoors(std::int32_t(InRules.Doors.size())), NumOffers(std::int32_t(InRules.Offers.size()))
{
	Settings.FirstRound = std::max(Settings.FirstRound, 1);
	Settings.FirstRound = std::min(Settings.FirstRound, 100'000);
	Settings.LastRound = std::clamp(Settings.LastRound, Settings.FirstRound, 100'000);
	Settings.LongestMatch = std::min(Settings.LongestMatch, 100'000);
	Settings.MostStates = std::clamp<std::size_t>(Settings.MostStates, 1, 10'000'000);
	First.Round = Settings.FirstRound;
	First.Players = std::max(Settings.Players, 1);
	First.Buyers.push_back(R.NewBuyer());
	First.Buyers[0].bActive = true;
	FindWays();
	for (std::int32_t O = 0; O < NumOffers; ++O)
	{
		const std::vector<Rules::Effect>& Effects = Of(R.Offers, O).Effects;
		if (Effects.size() == 1 && Effects[0].Kind == EffectKind::UpgradeHeld)
		{
			for (std::int32_t I = 0; I < NumItems; ++I)
			{
				if ((Effects[0].Target < 0 || Of(R.Items, I).Slot == Effects[0].Target) && Of(R.Source().Items, I).HighestLevel > 1)
				{
					// A price for each level is worth knowing exactly, unless there are very many.
					const std::int32_t Highest = Of(R.Source().Items, I).HighestLevel;
					for (std::int32_t Level = Highest > 10 ? 0 : 1; Level < (Highest > 10 ? 1 : Highest); ++Level)
					{
						Choices.push_back({O, -1, -1, I, Level, 1});
					}
				}
			}
			continue;
		}
		Choices.push_back({O, -1, -1, -1, 0, 1});
		if (const std::int32_t Box = Of(R.Offers, O).Box; Box >= 0)
		{
			double Sum = 0;
			for (const BoxEntryDef& E : Of(R.Source().Boxes, Box).Entries)
			{
				Sum += E.Weight;
			}
			for (std::size_t N = 0; N < Of(R.Boxes, Box).Items.size(); ++N)
			{
				if (const std::int32_t Weight = Of(R.Source().Boxes, Box).Entries[N].Weight; Weight > 0)
				{
					Choices.push_back({O, std::int32_t(N), Of(R.Boxes, Box).Items[N], -1, 0, Sum / Weight});
				}
			}
		}
	}
	Describe(SettledFrom);
}

// ---------------------------------------------------------------- what depends on what

Range Planner::RangeFor(const Bounds& B, const Choice* C, Symbol What) const
{
	if (C && C->Level > 0 && (What.Kind == Reading::HeldLevel || (What.Kind == Reading::Level && What.Index == C->Held)))
	{
		return {double(C->Level), double(C->Level)};
	}
	switch (What.Kind)
	{
	case Reading::Round: return Of(B.Facts, RoundFact());
	case Reading::Players: return {double(First.Players), double(First.Players)};
	case Reading::Count:
	case Reading::TeamCount: return C ? Of(B.Facts, BoughtFact(C->Offer)) : Range{};
	case Reading::HeldLevel:
	{
		if (C && C->Held >= 0)
		{
			return Of(B.Facts, LevelFact(C->Held));
		}
		Range Any;
		for (std::int32_t I = 0; I < NumItems; ++I)
		{
			Include(Any, Of(B.Facts, LevelFact(I)).High);
		}
		return Any;
	}
	case Reading::TeamOwned:
	{
		const Range& Mine = Of(B.Facts, CountFact(What.Index));
		return {Mine.Low, Mine.High * First.Players};
	}
	case Reading::Owned: return Of(B.Facts, CountFact(What.Index));
	case Reading::Level: return Of(B.Facts, LevelFact(What.Index));
	case Reading::Bought:
	case Reading::TeamBought: return Of(B.Facts, BoughtFact(What.Index));
	case Reading::Open: return Of(B.Facts, DoorFact(What.Index));
	case Reading::Reachable: return {double(Of(B.From->Reached, What.Index)), double(Of(B.CanReach, What.Index))};
	case Reading::Variable: return Of(B.Facts, VariableFact(What.Index));
	case Reading::Stat:
	{
		for (const Rules::Modifier& M : Of(R.Modifiers, What.Index))
		{
			const Range& Count = Of(B.Facts, CountFact(M.Item));
			const Range& Level = Of(B.Facts, LevelFact(M.Item));
			if (Count.Low != Count.High || Level.Low != Level.High)
			{
				return {Of(R.Source().Stats, What.Index).Lowest, Of(R.Source().Stats, What.Index).Highest};
			}
		}
		const double Exact = R.Stat(B.From->Buyers[0], What.Index);
		return {Exact, Exact};
	}
	}
	return {-Never, Never};
}

/** Which way each fact should move so that the formula becomes true, or as low as possible. */
void Planner::AddNeeds(const Expression& Formula, const Choice* C, bool bForTruth, bool bWantLow, std::vector<Push>& Needs) const
{
	Bounds All;
	All.Facts = Widest;
	All.CanReach = WidestReach;
	All.From = &First;
	const RangeOf Ranges = [&](Symbol S) { return RangeFor(All, C, S); };
	for (const Symbol& S : Formula.Inputs())
	{
		const Range Result = Formula.Study(Ranges, S);
		const Slope Way = bForTruth ? TruthSlope(Result) : bWantLow ? Opposite(Result.Moves) : Result.Moves;
		if (Way == Slope::None)
		{
			continue;
		}
		const auto Items = [&](Slope Each)
		{
			for (std::int32_t I = 0; I < NumItems; ++I)
			{
				Needs.push_back({CountFact(I), Each});
				Needs.push_back({LevelFact(I), Each});
			}
		};
		switch (S.Kind)
		{
		case Reading::Round: Needs.push_back({RoundFact(), Way}); break;
		case Reading::Count:
		case Reading::TeamCount:
			if (C)
			{
				Needs.push_back({BoughtFact(C->Offer), Way});
			}
			break;
		case Reading::HeldLevel:
			if (!C || C->Held < 0)
			{
				Items(Slope::Mixed);
			}
			else if (bForTruth && C->Level == 0)
			{
				Needs.push_back({LevelFact(C->Held), Way});
			}
			// Otherwise losing levels to buy them again for less never pays: each has to be paid again.
			break;
		case Reading::Owned:
		case Reading::TeamOwned: Needs.push_back({CountFact(S.Index), Way}); break;
		case Reading::Level: Needs.push_back({LevelFact(S.Index), Way}); break;
		case Reading::Bought:
		case Reading::TeamBought: Needs.push_back({BoughtFact(S.Index), Way}); break;
		case Reading::Open: Needs.push_back({DoorFact(S.Index), Way}); break;
		case Reading::Reachable:
			for (const std::int32_t D : Of(DoorsTo, S.Index))
			{
				Needs.push_back({DoorFact(D), Way});
			}
			break;
		case Reading::Variable: Needs.push_back({VariableFact(S.Index), Way}); break;
		case Reading::Stat:
			for (const Rules::Modifier& M : Of(R.Modifiers, S.Index))
			{
				Needs.push_back({CountFact(M.Item), Slope::Mixed});
				Needs.push_back({LevelFact(M.Item), Slope::Mixed});
			}
			break;
		case Reading::Players: break;
		}
	}
}

void Planner::AddItemNeeds(std::int32_t Item, bool bOnlyEffect, bool bWithOthers, std::vector<Push>& Needs, std::vector<Push>& ForTraps) const
{
	const std::int32_t Slot = Of(R.Items, Item).Slot;
	// Owning the only thing an offer gives prevents nothing that matters. Otherwise it blocks the rest.
	if (!Of(R.Source().Items, Item).bRefill && !(bOnlyEffect && Of(R.Items, Item).Most == 1))
	{
		Needs.push_back({CountFact(Item), Slope::Falling});
	}
	if (Slot < 0)
	{
		return;
	}
	if (bWithOthers && Of(R.Source().Slots, Slot).bReplace)
	{
		// What the same offer gives before can be replaced by this, and what is owned already takes no place.
		for (const std::int32_t Each : Of(R.Slots, Slot).Items)
		{
			Needs.push_back({CountFact(Each), Slope::Mixed});
		}
	}
	// In a slot that replaces, the buyer can always give up something nobody needs, but may not.
	std::vector<Push>& Places = Of(R.Source().Slots, Slot).bReplace ? ForTraps : Needs;
	for (const std::int32_t Mate : Of(R.Slots, Slot).Items)
	{
		if (Mate != Item)
		{
			Places.push_back({CountFact(Mate), Slope::Falling});
		}
	}
	if (const std::int32_t Stat = Of(R.Slots, Slot).PlacesStat; Stat >= 0)
	{
		for (const Rules::Modifier& M : Of(R.Modifiers, Stat))
		{
			Needs.push_back({CountFact(M.Item), Slope::Mixed});
			Needs.push_back({LevelFact(M.Item), Slope::Mixed});
		}
	}
}

/** Everything that can happen to other items when this one is received or lost. */
void Planner::AddItemPushes(std::int32_t Item, Slope Way, std::vector<Push>& Result) const
{
	Result.push_back({CountFact(Item), Way});
	Result.push_back({LevelFact(Item), Way});
	const std::int32_t Slot = Of(R.Items, Item).Slot;
	for (std::int32_t S = 0; S < std::int32_t(R.Slots.size()); ++S)
	{
		bool bLosesItems = Way == Slope::Rising && S == Slot && Of(R.Source().Slots, S).bReplace;
		if (const std::int32_t Stat = Of(R.Slots, S).PlacesStat; Stat >= 0)
		{
			const std::vector<Rules::Modifier>& All = Of(R.Modifiers, Stat);
			bLosesItems |= std::any_of(All.begin(), All.end(), [Item](const Rules::Modifier& M) { return M.Item == Item; });
		}
		for (const std::int32_t Mate : bLosesItems ? Of(R.Slots, S).Items : std::vector<std::int32_t>())
		{
			Result.push_back({CountFact(Mate), Slope::Falling});
			Result.push_back({LevelFact(Mate), Slope::Falling});
		}
	}
}

/**
 * A door helps to reach a zone only when it lies on a way from the start that passes no zone twice.
 * It does not when taking away a single zone cuts it off from both the start and the goal.
 */
void Planner::FindWays()
{
	const std::int32_t NumZones = std::int32_t(R.Source().Zones.size());
	DoorsAt.resize(std::size_t(NumZones));
	DoorsTo.resize(std::size_t(NumZones));
	// All zones that are reachable at the start count as one.
	const std::int32_t Start = std::int32_t(std::find(First.Reached.begin(), First.Reached.end(), std::uint8_t(1)) - First.Reached.begin());
	const auto Zone = [&](std::int32_t Z) { return Of(First.Reached, Z) ? Start : Z; };
	std::vector<std::int32_t> Inside;
	for (std::int32_t D = 0; D < NumDoors; ++D)
	{
		if (const Rules::Door& Door = Of(R.Doors, D); Door.From >= 0)
		{
			Of(DoorsAt, Door.From).push_back(D);
			Of(DoorsAt, Door.To).push_back(D);
			if (Zone(Door.From) != Zone(Door.To))
			{
				Inside.push_back(D);
			}
		}
	}
	std::vector<std::vector<std::uint8_t>> bUseless(std::size_t(NumZones), std::vector<std::uint8_t>(std::size_t(NumDoors), 0));
	std::vector<std::int32_t> Part, Waiting;
	for (std::int32_t Away = 0; Away < NumZones; ++Away)
	{
		// Number the parts the map falls into without this zone.
		Part.assign(std::size_t(NumZones), -1);
		for (std::int32_t Z = 0; Z < NumZones; ++Z)
		{
			if (Of(Part, Zone(Z)) >= 0 || Zone(Z) == Zone(Away))
			{
				continue;
			}
			Of(Part, Zone(Z)) = Z;
			Waiting = {Zone(Z)};
			while (!Waiting.empty())
			{
				const std::int32_t Here = Waiting.back();
				Waiting.pop_back();
				const auto Pass = [&](std::int32_t From)
				{
					for (const std::int32_t D : Of(DoorsAt, From))
					{
						const std::int32_t Next = Zone(Of(R.Doors, D).From) == Here ? Zone(Of(R.Doors, D).To) : Zone(Of(R.Doors, D).From);
						if (Next != Zone(Away) && Of(Part, Next) < 0)
						{
							Of(Part, Next) = Z;
							Waiting.push_back(Next);
						}
					}
				};
				for (std::int32_t From = Here == Start ? 0 : Here; From < (Here == Start ? NumZones : Here + 1); ++From)
				{
					if (Zone(From) == Here)
					{
						Pass(From);
					}
				}
			}
		}
		for (const std::int32_t D : Inside)
		{
			const std::int32_t From = Zone(Of(R.Doors, D).From);
			const std::int32_t Mine = Of(Part, From == Zone(Away) ? Zone(Of(R.Doors, D).To) : From);
			for (std::int32_t Z = 0; Z < NumZones; ++Z)
			{
				Of(Of(bUseless, Z), D) |= Mine != Of(Part, Start) && Mine != Of(Part, Zone(Z));
			}
		}
	}
	for (std::int32_t Z = 0; Z < NumZones; ++Z)
	{
		std::copy_if(Inside.begin(), Inside.end(), std::back_inserter(Of(DoorsTo, Z)), [&](std::int32_t D) { return !Of(Of(bUseless, Z), D); });
	}
}

/** Every fact that a formula reads. */
void Planner::AddInputs(const Expression& Formula, const Choice& C, std::vector<std::int32_t>& Facts) const
{
	const auto Item = [&](std::int32_t I)
	{
		Facts.push_back(CountFact(I));
		Facts.push_back(LevelFact(I));
	};
	for (const Symbol& S : Formula.Inputs())
	{
		switch (S.Kind)
		{
		case Reading::Round: Facts.push_back(RoundFact()); break;
		case Reading::Players: break;
		case Reading::Count:
		case Reading::TeamCount: Facts.push_back(BoughtFact(C.Offer)); break;
		case Reading::HeldLevel:
			for (std::int32_t I = C.Held >= 0 ? C.Held : 0; I < (C.Held >= 0 ? C.Held + 1 : NumItems); ++I)
			{
				Item(I);
			}
			break;
		case Reading::Owned:
		case Reading::Level:
		case Reading::TeamOwned: Item(S.Index); break;
		case Reading::Bought:
		case Reading::TeamBought: Facts.push_back(BoughtFact(S.Index)); break;
		case Reading::Open: Facts.push_back(DoorFact(S.Index)); break;
		case Reading::Reachable: Facts.push_back(ZoneFact(S.Index)); break;
		case Reading::Variable: Facts.push_back(VariableFact(S.Index)); break;
		case Reading::Stat:
			for (const Rules::Modifier& M : Of(R.Modifiers, S.Index))
			{
				Item(M.Item);
			}
			break;
		}
	}
}

void Planner::Describe(std::int32_t SettledFrom)
{
	// Let everything happen that could possibly happen, to learn the range of every fact.
	Bounds All = BoundsOf(First, nullptr);
	std::vector<std::uint8_t> bDone(Choices.size(), 0);
	for (bool bChanged = true; bChanged;)
	{
		bChanged = false;
		for (std::size_t C = 0; C < Choices.size(); ++C)
		{
			if (!bDone[C] && MayBeBought(All, std::int32_t(C)))
			{
				Widen(All, Choices[C]);
				bDone[C] = 1;
				bChanged = true;
			}
		}
	}
	Widest = All.Facts;
	WidestReach = All.CanReach;
	All.From = &First;
	Readers.resize(std::size_t(ZoneFact(0)) + R.Source().Zones.size());

	for (std::size_t C = 0; C < Choices.size(); ++C)
	{
		const Choice& Mine = Choices[C];
		const std::int32_t O = Mine.Offer;
		const Rules::Offer& Offer = Of(R.Offers, O);
		const OfferDef& Def = Of(R.Source().Offers, O);
		About& A = Known.emplace_back();
		A.Pushes.push_back({BoughtFact(O), Slope::Rising});
		std::vector<std::int32_t> Inputs;
		for (const Rules::Effect& E : Offer.Effects)
		{
			switch (E.Kind)
			{
			case EffectKind::GiveItem:
			case EffectKind::GiveItemToTeam:
				AddItemPushes(E.Target, Slope::Rising, A.Pushes);
				AddItemNeeds(E.Target, Offer.Effects.size() == 1, Offer.Effects.size() > 1, A.RouteNeeds, A.TrapNeeds);
				A.CountNeeds.push_back({CountFact(E.Target), Slope::Falling});
				break;
			case EffectKind::TakeItem:
				AddItemPushes(E.Target, Slope::Falling, A.Pushes);
				A.RouteNeeds.push_back({CountFact(E.Target), Slope::Rising});
				Inputs.push_back(CountFact(E.Target));
				break;
			case EffectKind::UpgradeHeld:
				for (std::int32_t I = 0; I < NumItems; ++I)
				{
					if (Mine.Held >= 0 ? I == Mine.Held : E.Target < 0 || Of(R.Items, I).Slot == E.Target)
					{
						A.Pushes.push_back({LevelFact(I), Slope::Rising});
						A.RouteNeeds.push_back({CountFact(I), Slope::Rising});
						(Mine.Held >= 0 ? A.CountNeeds : A.RouteNeeds).push_back({LevelFact(I), Slope::Falling});
						Inputs.push_back(CountFact(I));
						Inputs.push_back(LevelFact(I));
						if (Mine.Level > 1)
						{
							A.RouteNeeds.push_back({LevelFact(I), Slope::Rising});
						}
					}
				}
				break;
			case EffectKind::OpenDoor:
				A.Pushes.push_back({DoorFact(E.Target), Slope::Rising});
				A.CountNeeds.push_back({DoorFact(E.Target), Slope::Falling});
				break;
			case EffectKind::SetVariable:
			{
				const Range& Values = Of(Widest, VariableFact(E.Target));
				A.Pushes.push_back({VariableFact(E.Target), E.Seconds > 0 ? Slope::Mixed :
					E.Amount >= Values.High ? Slope::Rising : E.Amount <= Values.Low ? Slope::Falling : Slope::Mixed});
				A.CountNeeds.push_back({VariableFact(E.Target), Slope::Mixed});
				break;
			}
			case EffectKind::AddVariable:
				A.Pushes.push_back({VariableFact(E.Target), E.Amount >= 0 ? Slope::Rising : Slope::Falling});
				A.CountNeeds.push_back({VariableFact(E.Target), Slope::Mixed});
				break;
			case EffectKind::RollBox:
				if (Mine.Item >= 0)
				{
					const Expression& Condition = Of(Of(R.Boxes, E.Target).Conditions, Mine.Entry);
					AddItemPushes(Mine.Item, Slope::Rising, A.Pushes);
					AddItemNeeds(Mine.Item, false, Offer.Effects.size() > 1, A.RouteNeeds, A.TrapNeeds);
					AddNeeds(Condition, &Mine, true, false, A.RouteNeeds);
					AddInputs(Condition, Mine, Inputs);
				}
				break;
			}
		}
		AddNeeds(Offer.Condition, &Mine, true, false, A.RouteNeeds);
		for (const std::int32_t Z : Offer.Zones)
		{
			for (const std::int32_t D : Of(DoorsTo, Z))
			{
				A.RouteNeeds.push_back({DoorFact(D), Slope::Rising});
			}
		}
		if (Def.bRestockEachRound && Def.Stock > 0)
		{
			A.RouteNeeds.push_back({RoundFact(), Slope::Rising});
		}
		A.TrapNeeds.insert(A.TrapNeeds.end(), A.RouteNeeds.begin(), A.RouteNeeds.end());
		const bool bOneChoice = std::count_if(Choices.begin(), Choices.end(), [O](const Choice& Other) { return Other.Offer == O; }) == 1;
		if ((Def.LimitPerPlayer > 0 || Def.LimitPerTeam > 0 || Def.Stock > 0) && !(bOneChoice && Offer.Effects.size() == 1))
		{
			// A limited offer can be wasted on something nobody needs, as long as there is something left to give.
			A.TrapNeeds.push_back({BoughtFact(O), Slope::Falling});
			for (const Push& P : A.CountNeeds)
			{
				A.TrapNeeds.push_back({P.Fact, Slope::Mixed});
			}
		}
		const Range Price = Offer.Price.Study([&](Symbol S) { return RangeFor(All, &Mine, S); }, {});
		A.LeastCost = double(CostOf(Mine, Points(std::isfinite(Price.Low) ? std::max(Price.Low, 0.0) : 0)));
		std::vector<Push> PriceNeeds;
		AddNeeds(Offer.Price, &Mine, false, true, PriceNeeds);
		for (Push& P : PriceNeeds)
		{
			P.Way = Price.Low >= 0 ? P.Way : Slope::Mixed; // below 0 it is unusable, so lower is not always better
		}
		A.RouteNeeds.insert(A.RouteNeeds.end(), PriceNeeds.begin(), PriceNeeds.end());
		A.bPriceCanPrevent = !(Price.Low >= 0 && Price.High <= double(R.Source().Settings.MostPoints));
		if (A.bPriceCanPrevent)
		{
			A.TrapNeeds.insert(A.TrapNeeds.end(), PriceNeeds.begin(), PriceNeeds.end());
		}

		A.bSettled = IsSettled(Offer.Condition, &Mine, SettledFrom, false) && IsSettled(Offer.Price, &Mine, SettledFrom, true) &&
			(Mine.Item < 0 || IsSettled(Of(Of(R.Boxes, Offer.Box).Conditions, Mine.Entry), &Mine, SettledFrom, false));

		AddInputs(Offer.Condition, Mine, Inputs);
		AddInputs(Offer.Price, Mine, Inputs);
		for (const std::int32_t Z : Offer.Zones)
		{
			Inputs.push_back(ZoneFact(Z));
		}
		std::sort(Inputs.begin(), Inputs.end());
		Inputs.erase(std::unique(Inputs.begin(), Inputs.end()), Inputs.end());
		for (const std::int32_t F : Inputs)
		{
			Of(Readers, F).push_back(std::int32_t(C));
		}
	}
}

Points Planner::CostOf(const Choice& C, Points Price) const
{
	return Points(std::min(std::ceil(double(Price) * C.Rolls - 1e-6), 1e15));
}

/** Whether a formula keeps its answer from this round on, as long as nothing but the round changes. */
bool Planner::IsSettled(const Expression& Formula, const Choice* C, std::int32_t From, bool bPrice) const
{
	const std::vector<Symbol>& Inputs = Formula.Inputs();
	if (std::none_of(Inputs.begin(), Inputs.end(), [](Symbol S) { return S.Kind == Reading::Round; }))
	{
		return true;
	}
	Bounds All;
	All.Facts = Widest;
	All.CanReach = WidestReach;
	All.From = &First;
	Of(All.Facts, RoundFact()) = {double(From), double(std::max(From, Settings.LastRound))};
	const Range After = Formula.Study([&](Symbol S) { return RangeFor(All, C, S); }, {Reading::Round, -1});
	const double Most = double(R.Source().Settings.MostPoints);
	if (After.Moves == Slope::None || (bPrice ? After.Low >= 0 && After.High <= Most : !After.CanBeTrue()))
	{
		return true;
	}
	if (Inputs.size() > 1)
	{
		return false;
	}
	const auto Answer = [&](std::int32_t Round)
	{
		const double Value = Formula.Evaluate([Round](Symbol) { return double(Round); });
		return bPrice ? Value >= 0 && Value <= Most : Value != 0 && !std::isnan(Value);
	};
	std::int32_t Round = From;
	while (Round < Settings.LastRound && Answer(Round) == Answer(From))
	{
		++Round;
	}
	return Answer(Round) == Answer(From);
}

bool Planner::ChangesLater(const Expression& Goal, bool bForRoute, Slice& S) const
{
	std::vector<Push> Needs;
	if (!LongMatch)
	{
		return false;
	}
	S = LongMatch->Collect(Goal, bForRoute, Needs);
	return !LongMatch->IsSettled(Goal, nullptr, Settings.LastRound, false) ||
		std::any_of(S.Members.begin(), S.Members.end(), [this](std::int32_t C) { return !Of(LongMatch->Known, C).bSettled; });
}

Planner::Slice Planner::Collect(const Expression& Goal, bool bForRoute, std::vector<Push>& Needs) const
{
	Slice S;
	S.bForRoute = bForRoute;
	S.Wanted.assign(std::size_t(RoundFact()) + 1, Slope::None);
	S.bIn.assign(Choices.size(), 0);
	AddNeeds(Goal, nullptr, true, false, Needs);
	std::vector<std::uint8_t> bCounted(Choices.size(), 0);
	const auto Want = [&](const std::vector<Push>& All)
	{
		for (const Push& P : All)
		{
			Of(S.Wanted, P.Fact) = Of(S.Wanted, P.Fact) | P.Way;
		}
	};
	Want(Needs);
	for (bool bChanged = true; bChanged;)
	{
		bChanged = false;
		// Where new items replace old ones, something is only lost once the other places are taken.
		for (std::int32_t I = 0; I < NumItems; ++I)
		{
			const std::int32_t Slot = Of(R.Items, I).Slot;
			const bool bLose = Slot >= 0 && Of(R.Source().Slots, Slot).bReplace && Overlaps(Of(S.Wanted, CountFact(I)) | Of(S.Wanted, LevelFact(I)), Slope::Falling);
			for (const std::int32_t Mate : bLose ? Of(R.Slots, Slot).Items : std::vector<std::int32_t>())
			{
				Slope& Way = Of(S.Wanted, CountFact(Mate));
				bChanged |= Mate != I && !Overlaps(Way, Slope::Rising);
				Way = Mate != I ? Way | Slope::Rising : Way;
			}
		}
		for (std::size_t C = 0; C < Choices.size(); ++C)
		{
			const About& A = Known[C];
			const bool bMatters = !S.bIn[C] && std::any_of(A.Pushes.begin(), A.Pushes.end(), [&](const Push& P)
			{
				return bForRoute ? Overlaps(P.Way, Of(S.Wanted, P.Fact)) : Of(S.Wanted, P.Fact) != Slope::None;
			});
			if (bMatters)
			{
				S.bIn[C] = 1;
				S.Members.push_back(std::int32_t(C));
				Want(bForRoute ? A.RouteNeeds : A.TrapNeeds);
				bChanged = true;
			}
			// An offer with nothing left to give is refused. That matters when the purchase itself is wanted.
			if (S.bIn[C] && !bCounted[C] && Overlaps(Of(S.Wanted, BoughtFact(Choices[C].Offer)), Slope::Rising))
			{
				bCounted[C] = 1;
				Want(A.CountNeeds);
				bChanged = true;
			}
		}
	}
	const Slope Round = Of(S.Wanted, RoundFact());
	S.bRounds = bForRoute ? Overlaps(Round, Slope::Rising) : Round != Slope::None;
	const auto bCountsBuyer = [](const Expression& Formula)
	{
		const std::vector<Symbol>& Inputs = Formula.Inputs();
		return std::any_of(Inputs.begin(), Inputs.end(), [](Symbol Each) { return Each.Kind == Reading::Bought || Each.Kind == Reading::Count; });
	};
	S.bPersonal = bCountsBuyer(Goal) || std::any_of(S.Wanted.begin(), S.Wanted.begin() + 2 * NumItems, [](Slope Way) { return Way != Slope::None; }) ||
		std::any_of(S.Members.begin(), S.Members.end(), [&](std::int32_t C)
		{
			const Choice& Mine = Of(Choices, C);
			const Rules::Offer& Offer = Of(R.Offers, Mine.Offer);
			return Of(R.Source().Offers, Mine.Offer).LimitPerPlayer > 0 || bCountsBuyer(Offer.Condition) || (Of(Known, C).bPriceCanPrevent && bCountsBuyer(Offer.Price)) ||
				(Mine.Item >= 0 && bCountsBuyer(Of(Of(R.Boxes, Offer.Box).Conditions, Mine.Entry)));
		});
	return S;
}

Planner::Slice Planner::Cut(const Expression& Goal, bool bForRoute) const
{
	std::vector<Push> Needs;
	Slice S = Collect(Goal, bForRoute, Needs);
	S.Turns.assign(std::size_t(Settings.LastRound) + 1, 0);
	const auto FindTurns = [&](const Expression& Formula)
	{
		const std::vector<Symbol>& Inputs = Formula.Inputs();
		if (std::none_of(Inputs.begin(), Inputs.end(), [](Symbol Each) { return Each.Kind == Reading::Round; }))
		{
			return;
		}
		const auto At = [&Formula](std::int32_t Each) { return std::bit_cast<std::uint64_t>(Formula.Evaluate([Each](Symbol) { return double(Each); })); };
		for (std::int32_t Each = First.Round + 1; Each <= Settings.LastRound; ++Each)
		{
			Of(S.Turns, Each) |= Inputs.size() > 1 || At(Each) != At(Each - 1);
		}
	};
	FindTurns(Goal);
	for (const std::int32_t C : S.Members)
	{
		const Rules::Offer& Offer = Of(R.Offers, Of(Choices, C).Offer);
		FindTurns(Offer.Price);
		FindTurns(Offer.Condition);
		if (Of(Choices, C).Item >= 0)
		{
			FindTurns(Of(Of(R.Boxes, Offer.Box).Conditions, Of(Choices, C).Entry));
		}
	}

	std::vector<std::uint8_t> bCanChange(S.Wanted.size(), 0);
	std::vector<std::uint8_t> bListed(std::size_t(NumOffers), 0);
	for (const std::int32_t C : S.Members)
	{
		for (const Push& P : Of(Known, C).Pushes)
		{
			Of(bCanChange, P.Fact) = 1;
		}
	}
	for (const std::int32_t C : S.Members)
	{
		const std::int32_t O = Of(Choices, C).Offer;
		const OfferDef& Def = Of(R.Source().Offers, O);
		if (Of(bListed, O))
		{
			continue;
		}
		Of(bListed, O) = 1;
		if (Def.LimitPerPlayer > 0 || Def.LimitPerTeam > 0 || Def.Stock > 0)
		{
			S.Tracked.push_back(BoughtFact(O));
			Of(bCanChange, BoughtFact(O)) = 0;
		}
		if (Def.Stock > 0 && Def.bRestockEachRound)
		{
			S.Restocked.push_back(O);
		}
	}
	Of(bCanChange, RoundFact()) = S.bRounds;
	// An item from the start takes a place until it is lost, whether anyone wants it or not.
	const auto bCounts = [&](std::int32_t I) { return Of(S.Wanted, CountFact(I)) != Slope::None || Of(First.Buyers[0].Items, I).Count > 0; };
	for (std::int32_t F = 0; F <= RoundFact(); ++F)
	{
		const bool bItem = F < NumItems && (bCounts(F) || Of(S.Wanted, LevelFact(F)) != Slope::None); // no item, no level
		if (Of(bCanChange, F) && (bItem || Of(S.Wanted, F) != Slope::None))
		{
			S.Tracked.push_back(F);
		}
	}
	// A slot that can lose places gives up its newest item. So does one that something else than the item in hand is bought for.
	const auto bPicksNewest = [&](std::int32_t C, const Rules::Slot& Slot)
	{
		const Rules::Offer& Offer = Of(R.Offers, Of(Choices, C).Offer);
		bool bTouches = false;
		for (const Rules::Effect& E : Offer.Effects)
		{
			const bool bItem = E.Kind == EffectKind::GiveItem || E.Kind == EffectKind::GiveItemToTeam || E.Kind == EffectKind::TakeItem;
			bTouches |= bItem && std::find(Slot.Items.begin(), Slot.Items.end(), E.Target) != Slot.Items.end();
		}
		return bTouches && (Offer.Effects.size() > 1 || AsksForHeld(Offer.Price) || AsksForHeld(Offer.Condition));
	};
	for (const Rules::Slot& Slot : R.Slots)
	{
		const bool bShrinks = Slot.PlacesStat >= 0 && std::any_of(Of(R.Modifiers, Slot.PlacesStat).begin(), Of(R.Modifiers, Slot.PlacesStat).end(),
			[&](const Rules::Modifier& M) { return Of(bCanChange, CountFact(M.Item)) || Of(bCanChange, LevelFact(M.Item)); });
		const bool bOrdered = bShrinks || std::any_of(S.Members.begin(), S.Members.end(), [&](std::int32_t C) { return bPicksNewest(C, Slot); });
		for (const std::int32_t I : bOrdered ? Slot.Items : std::vector<std::int32_t>())
		{
			if (Of(bCanChange, CountFact(I)) && bCounts(I))
			{
				S.Ordered.push_back(I);
			}
		}
	}
	FindHarmless(S, Needs);
	return S;
}

/**
 * Some purchases only ever help: nothing anyone wants gets worse, and nothing can take away the
 * chance to buy them. Making those first loses no trap, only its order. Without this, twenty
 * independent doors would be a million states. It does not hold for a goal that can be lost again,
 * because reaching that sooner would hide what can go wrong before.
 */
void Planner::FindHarmless(Slice& S, const std::vector<Push>& GoalNeeds) const
{
	std::vector<Slope> Pushed(S.Wanted.size(), Slope::None);
	Of(Pushed, RoundFact()) = S.bRounds ? Slope::Rising : Slope::None;
	for (const std::int32_t C : S.Members)
	{
		for (const Push& P : Of(Known, C).Pushes)
		{
			Of(Pushed, P.Fact) = Of(Pushed, P.Fact) | P.Way;
		}
	}
	const auto bCanFail = [&](const std::vector<Push>& Needs)
	{
		return std::any_of(Needs.begin(), Needs.end(), [&](const Push& P) { return Conflicts(Of(Pushed, P.Fact), P.Way); });
	};
	if (!Settings.bUseShortcuts || S.bForRoute || bCanFail(GoalNeeds))
	{
		return;
	}
	S.bRoundsHarmless = !Conflicts(Slope::Rising, Of(S.Wanted, RoundFact()));
	for (const std::int32_t C : S.Members)
	{
		const std::int32_t O = Of(Choices, C).Offer;
		const OfferDef& Def = Of(R.Source().Offers, O);
		const bool bLimited = Def.LimitPerPlayer > 0 || Def.LimitPerTeam > 0 || Def.Stock > 0;
		const About& A = Of(Known, C);
		const bool bDamage = Of(R.Offers, O).Box >= 0 || std::any_of(A.Pushes.begin(), A.Pushes.end(), [&](const Push& P)
		{
			// A limited purchase of something that can be used up is best saved for the right moment.
			return Conflicts(P.Way, Of(S.Wanted, P.Fact)) || (bLimited && Overlaps(Of(Pushed, P.Fact), Slope::Falling));
		});
		if (!bDamage && !bCanFail(A.TrapNeeds) && !(Overlaps(Of(S.Wanted, BoughtFact(O)), Slope::Rising) && bCanFail(A.CountNeeds)))
		{
			S.Harmless.push_back(C);
		}
	}
}

// ---------------------------------------------------------------- what is possible at all

Planner::Bounds Planner::BoundsOf(const World& W, const Slice* S) const
{
	Bounds B;
	B.From = &W;
	B.Facts.resize(std::size_t(RoundFact()) + 1);
	const auto Set = [&B](std::int32_t Fact, double Value) { Of(B.Facts, Fact) = {Value, Value}; };
	const Buyer& Me = W.Buyers[0];
	for (std::int32_t I = 0; I < NumItems; ++I)
	{
		Set(CountFact(I), Of(Me.Items, I).Count);
		Set(LevelFact(I), Of(Me.Items, I).Level);
	}
	for (std::int32_t V = 0; V < NumVariables; ++V)
	{
		Set(VariableFact(V), Of(W.Variables, V));
		if (Of(W.VariableUntil, V) > 0)
		{
			Include(Of(B.Facts, VariableFact(V)), Of(R.Source().Variables, V).Start);
		}
	}
	for (std::int32_t D = 0; D < NumDoors; ++D)
	{
		Set(DoorFact(D), Of(W.Open, D));
	}
	for (std::int32_t O = 0; O < NumOffers; ++O)
	{
		Set(BoughtFact(O), Of(Me.Bought, O));
	}
	Of(B.Facts, RoundFact()) = {double(W.Round), double(!S || S->bRounds ? Settings.LastRound : W.Round)};
	B.CanReach = W.Reached;
	return B;
}

/** False only when the choice is certainly not available. */
bool Planner::MayBeBought(const Bounds& B, std::int32_t Index) const
{
	const Choice& C = Of(Choices, Index);
	const std::int32_t Offer = C.Offer;
	const Rules::Offer& O = Of(R.Offers, Offer);
	const OfferDef& Def = Of(R.Source().Offers, Offer);
	const double Bought = Of(B.Facts, BoughtFact(Offer)).Low;
	if ((Def.LimitPerPlayer > 0 && Bought >= Def.LimitPerPlayer) || (Def.LimitPerTeam > 0 && Bought >= Def.LimitPerTeam) ||
		(Def.Stock > 0 && !Def.bRestockEachRound && Bought >= Def.Stock) ||
		(!O.Zones.empty() && std::none_of(O.Zones.begin(), O.Zones.end(), [&B](std::int32_t Z) { return Of(B.CanReach, Z) != 0; })))
	{
		return false;
	}
	for (const Rules::Effect& E : O.Effects)
	{
		if (E.Kind == EffectKind::GiveItem || E.Kind == EffectKind::GiveItemToTeam)
		{
			break; // the effects after it may use what it gives
		}
		if (E.Kind == EffectKind::TakeItem && Of(B.Facts, CountFact(E.Target)).High < E.Amount)
		{
			return false;
		}
		if (E.Kind == EffectKind::UpgradeHeld)
		{
			bool bAny = false;
			for (std::int32_t I = 0; I < NumItems && !bAny; ++I)
			{
				bAny = (C.Held >= 0 ? I == C.Held : E.Target < 0 || Of(R.Items, I).Slot == E.Target) && Of(R.Source().Items, I).HighestLevel > 1 && Of(B.Facts, CountFact(I)).High > 0;
			}
			if (!bAny)
			{
				return false;
			}
		}
	}
	if (C.Level > 0 && (Of(B.Facts, LevelFact(C.Held)).Low > C.Level || Of(B.Facts, LevelFact(C.Held)).High < C.Level))
	{
		return false;
	}
	const RangeOf Ranges = [&](Symbol S) { return RangeFor(B, &C, S); };
	if (!O.Condition.IsEmpty() && !O.Condition.Study(Ranges, {}).CanBeTrue())
	{
		return false;
	}
	if (C.Item >= 0)
	{
		const Expression& Condition = Of(Of(R.Boxes, O.Box).Conditions, C.Entry);
		if (!Condition.IsEmpty() && !Condition.Study(Ranges, {}).CanBeTrue())
		{
			return false;
		}
	}
	if (std::size_t(Index) < Known.size() && !Known[std::size_t(Index)].bPriceCanPrevent)
	{
		return true;
	}
	const Range Price = O.Price.Study(Ranges, {});
	return Price.High >= 0 && Price.Low <= double(R.Source().Settings.MostPoints);
}

/** Whether an open door makes another zone reachable, and everything that follows from it. */
void Planner::Reach(Bounds& B, std::int32_t DoorIndex) const
{
	std::vector<std::int32_t> Waiting = {DoorIndex};
	while (!Waiting.empty())
	{
		const std::int32_t D = Waiting.back();
		Waiting.pop_back();
		const Rules::Door& Door = Of(R.Doors, D);
		if (Door.From < 0 || Of(B.Facts, DoorFact(D)).High == 0 || Of(B.CanReach, Door.From) == Of(B.CanReach, Door.To) ||
			(Of(R.Source().Doors, D).bOneWay && !Of(B.CanReach, Door.From)))
		{
			continue;
		}
		const std::int32_t Zone = Of(B.CanReach, Door.From) ? Door.To : Door.From;
		Of(B.CanReach, Zone) = 1;
		B.Changed.push_back(ZoneFact(Zone));
		Waiting.insert(Waiting.end(), Of(DoorsAt, Zone).begin(), Of(DoorsAt, Zone).end());
	}
}

/** Adds what a choice could lead to. */
void Planner::Widen(Bounds& B, const Choice& C) const
{
	const auto Receive = [&](std::int32_t Item)
	{
		B.Include(CountFact(Item), Of(R.Items, Item).Most);
		B.Include(LevelFact(Item), 1);
	};
	const auto Lose = [&](std::int32_t Item, Slope Way)
	{
		std::vector<Push> Affected;
		AddItemPushes(Item, Way, Affected);
		for (const Push& P : Affected)
		{
			if (P.Way == Slope::Falling)
			{
				B.Include(P.Fact, 0);
			}
		}
	};
	const std::int32_t Offer = C.Offer;
	const Rules::Offer& O = Of(R.Offers, Offer);
	if (C.Item >= 0)
	{
		Receive(C.Item);
		Lose(C.Item, Slope::Rising);
	}
	const OfferDef& Def = Of(R.Source().Offers, Offer);
	double Most = ManyTimes;
	for (const double Limit : {double(Def.LimitPerPlayer) * First.Players, double(Def.LimitPerTeam), Def.bRestockEachRound ? 0.0 : double(Def.Stock)})
	{
		Most = Limit > 0 ? std::min(Most, Limit) : Most;
	}
	B.Include(BoughtFact(Offer), Most);
	for (const Rules::Effect& E : O.Effects)
	{
		switch (E.Kind)
		{
		case EffectKind::GiveItem:
		case EffectKind::GiveItemToTeam:
			Receive(E.Target);
			Lose(E.Target, Slope::Rising);
			break;
		case EffectKind::TakeItem: Lose(E.Target, Slope::Falling); break;
		case EffectKind::UpgradeHeld:
			for (std::int32_t I = 0; I < NumItems; ++I)
			{
				if (C.Held >= 0 ? I == C.Held : E.Target < 0 || Of(R.Items, I).Slot == E.Target)
				{
					B.Include(LevelFact(I), C.Level > 0 ? C.Level + 1 : Of(R.Source().Items, I).HighestLevel);
					Lose(I, Slope::None);
				}
			}
			break;
		case EffectKind::OpenDoor:
			B.Include(DoorFact(E.Target), 1);
			Reach(B, E.Target);
			break;
		case EffectKind::SetVariable:
		case EffectKind::AddVariable:
		{
			const VariableDef& V = Of(R.Source().Variables, E.Target);
			B.Include(VariableFact(E.Target), E.Kind == EffectKind::SetVariable ? std::clamp(E.Amount, V.Lowest, V.Highest) : E.Amount >= 0 ? V.Highest : V.Lowest);
			if (E.Seconds > 0)
			{
				B.Include(VariableFact(E.Target), V.Start); // when it ends
			}
			break;
		}
		case EffectKind::RollBox: break;
		}
	}
}

bool Planner::CanBeMet(const Expression& Goal, const Bounds& B) const
{
	return Goal.Study([&](Symbol What) { return RangeFor(B, nullptr, What); }, {}).CanBeTrue();
}

/**
 * Dijkstra over a world where nothing is ever lost and every choice is paid once at its lowest
 * price. The cost of the last chain of purchases that makes the goal possible is a true lower bound.
 */
double Planner::LeastCost(const World& W, const Slice& S, const Expression& Goal) const
{
	Bounds B = BoundsOf(W, &S);
	std::vector<std::uint8_t> bSeen(Choices.size(), 0);
	using Ready = std::pair<double, std::int32_t>;
	std::priority_queue<Ready, std::vector<Ready>, std::greater<>> Queue;
	double Cost = 0;
	const auto Look = [&](std::int32_t C)
	{
		if (Of(S.bIn, C) && !Of(bSeen, C) && MayBeBought(B, C))
		{
			Of(bSeen, C) = 1;
			Queue.push({Cost + Of(Known, C).LeastCost, C});
		}
	};
	for (const std::int32_t C : S.Members)
	{
		Look(C);
	}
	while (!CanBeMet(Goal, B))
	{
		if (Queue.empty())
		{
			return Never;
		}
		const std::int32_t Next = Queue.top().second;
		Cost = Queue.top().first;
		Queue.pop();
		B.Changed.clear();
		Widen(B, Of(Choices, Next));
		for (const std::int32_t F : B.Changed)
		{
			for (const std::int32_t C : Of(Readers, F))
			{
				Look(C);
			}
		}
	}
	return Cost;
}

/**
 * Makes every free choice that becomes available, in the same world without losses, until the goal
 * can be met. Otherwise returns false, and Edge holds the available choices that are not free.
 */
template <class TFree> bool Planner::Spread(Bounds& B, const Slice& S, const Expression& Goal, TFree&& IsFree, std::vector<std::int32_t>& Edge) const
{
	std::vector<std::uint8_t> bSeen(Choices.size(), 0);
	std::vector<std::int32_t> Waiting;
	Edge.clear();
	const auto Look = [&](std::int32_t C)
	{
		if (Of(S.bIn, C) && !Of(bSeen, C) && MayBeBought(B, C))
		{
			Of(bSeen, C) = 1;
			(IsFree(C) ? Waiting : Edge).push_back(C);
		}
	};
	for (const std::int32_t C : S.Members)
	{
		Look(C);
	}
	while (!CanBeMet(Goal, B))
	{
		if (Waiting.empty())
		{
			return false;
		}
		B.Changed.clear();
		Widen(B, Of(Choices, Waiting.back()));
		Waiting.pop_back();
		for (const std::int32_t F : B.Changed)
		{
			for (const std::int32_t C : Of(Readers, F))
			{
				Look(C);
			}
		}
	}
	return true;
}

/**
 * Sets of choices, each with a cost, such that every route makes a choice from every set and the
 * costs can be added up. A choice in several sets has its price divided among them.
 */
std::vector<Planner::Must> Planner::FindMusts(const Slice& S, const Expression& Goal) const
{
	std::vector<Must> Musts;
	std::vector<double> Left;
	for (const About& A : Known)
	{
		Left.push_back(A.LeastCost);
	}
	Bounds B = BoundsOf(First, &S);
	std::vector<std::int32_t> Edge, Ignored;
	while (Musts.size() < 64 && !Spread(B, S, Goal, [&](std::int32_t C) { return Of(Left, C) <= 0; }, Edge) && !Edge.empty())
	{
		// Whoever leaves this part of the world makes one of the choices at its edge. Leave out those that lead nowhere, the cheapest first.
		std::sort(Edge.begin(), Edge.end(), [&](std::int32_t A, std::int32_t Other) { return Of(Left, A) < Of(Left, Other); });
		std::vector<std::uint8_t> bClosed(Choices.size(), 0);
		for (const std::int32_t C : Edge)
		{
			Of(bClosed, C) = 1;
		}
		std::erase_if(Edge, [&](std::int32_t C)
		{
			Bounds Beyond = B;
			Of(bClosed, C) = 0;
			Of(bClosed, C) = Spread(Beyond, S, Goal, [&](std::int32_t Other) { return !Of(bClosed, Other); }, Ignored);
			return !Of(bClosed, C);
		});
		if (Edge.empty())
		{
			break; // the goal is out of reach
		}
		const double Cost = Of(Left, Edge.front());
		for (const std::int32_t C : Edge)
		{
			Of(Left, C) -= Cost;
		}
		Musts.push_back({std::move(Edge), Cost});
	}
	return Musts;
}

// ---------------------------------------------------------------- the search

/** Compact worlds: only the facts that matter, with a hash table to recognize them. */
struct Planner::Nodes
{
	struct Node { std::int32_t Parent; double Cost; PlanStep Step; std::uint64_t Musts = 0; double Estimate = -1; };

	Nodes(const Planner& InOwner, const Slice& InSlice) : Owner(InOwner), S(InSlice), Width(InSlice.Tracked.size() * 2 + InSlice.Restocked.size() + InSlice.Ordered.size()), Table(64, -1), Loaded(InOwner.First) {}

	/** Returns the number of this world and whether it is new. */
	std::pair<std::int32_t, bool> Add(const World& W, std::int32_t Parent, double Cost, const PlanStep& Step)
	{
		Pack(W);
		if (All.size() * 2 >= Table.size())
		{
			Table.assign(Table.size() * 4, -1);
			for (std::size_t N = 0; N < All.size(); ++N)
			{
				Table[Probe(&Packed[N * Width])] = std::int32_t(N);
			}
		}
		const std::size_t Place = Probe(Words.data());
		if (Table[Place] >= 0)
		{
			return {Table[Place], false};
		}
		Table[Place] = std::int32_t(All.size());
		Packed.insert(Packed.end(), Words.begin(), Words.end());
		All.push_back({Parent, Cost, Step});
		return {Table[Place], true};
	}

	/** The world of a node. Valid until the next call. */
	const World& Load(std::int32_t Index)
	{
		const std::uint64_t* From = Packed.data() + std::size_t(Index) * Width;
		const Planner& P = Owner;
		Loaded = P.First;
		Buyer& Me = Loaded.Buyers[0];
		for (const std::int32_t F : S.Tracked)
		{
			const double Value = std::bit_cast<double>(*From++);
			const bool bTimed = *From++ != 0;
			if (F >= P.RoundFact())
			{
				Loaded.Round = std::int32_t(Value);
			}
			else if (F >= P.BoughtFact(0))
			{
				Of(Me.Bought, F - P.BoughtFact(0)) = Of(Loaded.TeamBought, F - P.BoughtFact(0)) = std::int32_t(Value);
			}
			else if (F >= P.DoorFact(0))
			{
				Of(Loaded.Open, F - P.DoorFact(0)) = Value != 0;
			}
			else if (F >= P.VariableFact(0))
			{
				Of(Loaded.Variables, F - P.VariableFact(0)) = Value;
				Of(Loaded.VariableUntil, F - P.VariableFact(0)) = bTimed ? 1 : 0;
			}
			else if (F >= P.LevelFact(0))
			{
				Of(Me.Items, F - P.LevelFact(0)).Level = std::int32_t(Value);
			}
			else
			{
				Of(Me.Items, F).Count = std::int32_t(Value);
			}
		}
		for (Holding& H : Me.Items)
		{
			H.Level = H.Count > 0 ? std::max(H.Level, 1) : 0;
		}
		for (std::int32_t O = 0; O < P.NumOffers; ++O)
		{
			const OfferDef& Def = Of(P.R.Source().Offers, O);
			Of(Loaded.Stock, O) = Def.bRestockEachRound ? Def.Stock : Def.Stock - Of(Me.Bought, O);
		}
		for (const std::int32_t O : S.Restocked)
		{
			Of(Loaded.Stock, O) = std::int32_t(*From++);
		}
		for (const std::int32_t I : S.Ordered)
		{
			Of(Me.Items, I).Order = std::uint32_t(*From++);
			Loaded.LastOrder = std::max(Loaded.LastOrder, Of(Me.Items, I).Order);
		}
		P.R.UpdateReached(Loaded, Ignored);
		Ignored.clear();
		return Loaded;
	}

	std::vector<PlanStep> StepsTo(std::int32_t Index) const
	{
		std::vector<PlanStep> Steps;
		for (; All[std::size_t(Index)].Parent >= 0; Index = All[std::size_t(Index)].Parent)
		{
			Steps.push_back(All[std::size_t(Index)].Step);
		}
		std::reverse(Steps.begin(), Steps.end());
		return Steps;
	}

	std::vector<Node> All;

private:
	void Pack(const World& W)
	{
		const Planner& P = Owner;
		const Buyer& Me = W.Buyers[0];
		Words.clear();
		for (const std::int32_t F : S.Tracked)
		{
			double Value = 0;
			bool bTimed = false;
			if (F >= P.RoundFact()) { Value = W.Round; }
			else if (F >= P.BoughtFact(0)) { Value = Of(Me.Bought, F - P.BoughtFact(0)); }
			else if (F >= P.DoorFact(0)) { Value = Of(W.Open, F - P.DoorFact(0)); }
			else if (F >= P.VariableFact(0))
			{
				Value = Of(W.Variables, F - P.VariableFact(0)) + 0.0; // -0 and 0 are the same world
				bTimed = Of(W.VariableUntil, F - P.VariableFact(0)) > 0;
			}
			else if (F >= P.LevelFact(0)) { Value = Of(Me.Items, F - P.LevelFact(0)).Level; }
			else { Value = Of(Me.Items, F).Count; }
			Words.push_back(std::bit_cast<std::uint64_t>(Value));
			Words.push_back(bTimed);
		}
		for (const std::int32_t O : S.Restocked)
		{
			Words.push_back(std::uint64_t(Of(W.Stock, O)));
		}
		for (const std::int32_t I : S.Ordered)
		{
			// Only which came first matters, not when.
			Words.push_back(Of(Me.Items, I).Count <= 0 ? 0 : std::uint64_t(1 + std::count_if(S.Ordered.begin(), S.Ordered.end(), [&](std::int32_t Other)
			{
				return Of(Me.Items, Other).Count > 0 && Of(Me.Items, Other).Order < Of(Me.Items, I).Order;
			})));
		}
	}

	std::size_t Probe(const std::uint64_t* Key) const
	{
		std::uint64_t Hash = 14695981039346656037ull;
		for (std::size_t N = 0; N < Width; ++N)
		{
			Hash = (Hash ^ (Key[N] ^ (Key[N] >> 32))) * 1099511628211ull;
			Hash ^= Hash >> 29;
		}
		std::size_t Place = std::size_t(Hash) & (Table.size() - 1);
		while (Table[Place] >= 0 && !std::equal(Key, Key + Width, Packed.data() + std::size_t(Table[Place]) * Width))
		{
			Place = (Place + 1) & (Table.size() - 1);
		}
		return Place;
	}

	const Planner& Owner;
	const Slice& S;
	std::size_t Width;
	std::vector<std::int32_t> Table;
	std::vector<std::uint64_t> Packed, Words;
	World Loaded;
	Events Ignored;
};

bool Planner::IsMet(const Expression& Goal, const World& W) const
{
	const double Value = R.Evaluate(Goal, W, 0);
	return Value != 0 && !std::isnan(Value);
}

/** Every world this choice can lead to, for each item that could be held at that moment. */
template <class TVisit> void Planner::VisitChoice(const World& W, std::int32_t Index, TVisit&& Visit) const
{
	const Choice& C = Of(Choices, Index);
	const std::int32_t Offer = C.Offer, Me = 0;
	const Rules::Offer& O = Of(R.Offers, Offer);
	if (!O.Zones.empty() && std::none_of(O.Zones.begin(), O.Zones.end(), [&W](std::int32_t Z) { return Of(W.Reached, Z) != 0; }))
	{
		return;
	}
	const bool bAsks = AsksForHeld(O.Price) || AsksForHeld(O.Condition);
	if (C.Held >= 0 && (Of(W.Buyers[0].Items, C.Held).Count <= 0 || (C.Level > 0 && Of(W.Buyers[0].Items, C.Held).Level != C.Level)))
	{
		return;
	}
	const auto IsOffered = [&](const World& Here)
	{
		const Points Price = R.Allows(Here, Me, Offer) == Refusal::None ? R.Price(Here, Me, Offer) : -1;
		return Price > R.Source().Settings.MostPoints ? -1 : Price;
	};
	// Most choices are not available in most worlds, and copying a world takes much longer than asking.
	if ((!bAsks && IsOffered(W) < 0) ||
		(O.Effects.size() == 1 && O.Effects[0].Kind != EffectKind::UpgradeHeld && R.Blocks(W, {&Me, 1}, O.Effects[0]) != Refusal::None))
	{
		return;
	}
	// The owned items that make a difference when held. Only -1, nothing, when none does.
	const auto Holds = [this](const Buyer& Mine, bool bOrNothing, auto&& Matters)
	{
		std::vector<std::int32_t> Result(bOrNothing ? 1 : 0, -1);
		for (std::int32_t I = 0; I < NumItems; ++I)
		{
			if (Of(Mine.Items, I).Count > 0 && Matters(Of(R.Items, I).Slot))
			{
				Result.push_back(I);
			}
		}
		return Result.empty() ? std::vector<std::int32_t>{-1} : Result;
	};
	const auto Replaces = [this](std::int32_t Item, std::int32_t Slot)
	{
		return Slot >= 0 && Slot == Of(R.Items, Item).Slot && Of(R.Source().Slots, Slot).bReplace;
	};
	const auto MattersToEffects = [&](std::int32_t Slot)
	{
		return bAsks || std::any_of(O.Effects.begin(), O.Effects.end(), [&](const Rules::Effect& E)
		{
			return E.Kind == EffectKind::UpgradeHeld ? E.Target < 0 || Slot == E.Target :
				(E.Kind == EffectKind::GiveItem || E.Kind == EffectKind::GiveItemToTeam) && Replaces(E.Target, Slot);
		});
	};
	Events Ignored;
	std::vector<std::uint64_t> Weights;
	for (const std::int32_t Held : C.Held >= 0 ? std::vector<std::int32_t>{C.Held} : Holds(W.Buyers[0], bAsks, MattersToEffects))
	{
		World Next = W;
		Next.Buyers[0].Held = Held;
		const Points Price = IsOffered(Next);
		if (Price < 0 || R.Apply(Next, {&Me, 1}, Offer, 0, Ignored) != Refusal::None)
		{
			continue;
		}
		PlanStep Step{Offer, C.Item, Held, -1, W.Round, CostOf(C, Price)};
		if (O.Box >= 0 && (R.BoxWeights(Next, Me, O.Box, 0, Weights) == 0 || (C.Item >= 0 && Of(Weights, C.Entry) == 0)))
		{
			continue;
		}
		if (C.Item < 0)
		{
			Visit(Next, Step, Index);
			continue;
		}
		for (const std::int32_t GivenUp : Holds(Next.Buyers[0], false, [&](std::int32_t Slot) { return Replaces(C.Item, Slot); }))
		{
			World Got = Next;
			Got.Buyers[0].Held = GivenUp;
			if (R.Give(Got, Me, C.Item, 1, Ignored) == Refusal::None)
			{
				Step.Held = GivenUp;
				Visit(Got, Step, Index);
			}
		}
	}
}

/** The next round that is worth waiting for, or 0. */
std::int32_t Planner::NextRound(const World& W, const Slice& S) const
{
	if (!S.Restocked.empty())
	{
		return S.bRounds ? std::min(W.Round + 1, Settings.LastRound) : 0;
	}
	for (std::int32_t Round = W.Round + 1; S.bRounds && Round <= Settings.LastRound; ++Round)
	{
		if (Of(S.Turns, Round))
		{
			return Round;
		}
	}
	return 0;
}

template <class TVisit> void Planner::VisitNext(const World& W, const Slice& S, TVisit&& Visit) const
{
	for (const std::int32_t C : S.Members)
	{
		VisitChoice(W, C, Visit);
	}
	if (const std::int32_t Round = NextRound(W, S); Round > 0)
	{
		World Next = W;
		R.StartRound(Next, Round);
		Visit(Next, PlanStep{-1, -1, -1, -1, Next.Round, 0}, -1);
	}
	Events Ignored;
	for (std::int32_t V = 0; V < NumVariables; ++V)
	{
		if (Of(W.VariableUntil, V) > 0)
		{
			World Next = W;
			R.SetVariable(Next, V, Of(R.Source().Variables, V).Start, 0, Ignored);
			Visit(Next, PlanStep{-1, -1, -1, V, W.Round, 0}, -1);
		}
	}
}

/**
 * A*. The estimate is LeastCost or the sum of what still has to be bought on any route, whichever is
 * higher. With an Eagerness above 1 it finds a route sooner, but not the cheapest.
 */
void Planner::Search(const Expression& Goal, const Slice& S, const std::vector<Must>& Musts, double Eagerness, Route& Result) const
{
	struct Entry { double Total; double Cost; std::int32_t Round; std::int32_t Node; };
	const auto Later = [](const Entry& A, const Entry& B)
	{
		return A.Total != B.Total ? A.Total > B.Total : A.Cost != B.Cost ? A.Cost < B.Cost : A.Round > B.Round;
	};
	std::priority_queue<Entry, std::vector<Entry>, decltype(Later)> Queue(Later);
	Nodes Worlds(*this, S);
	bool bComplete = true;
	const auto Total = [&](const Nodes::Node& N)
	{
		double Sum = 0;
		for (std::size_t M = 0; M < Musts.size(); ++M)
		{
			Sum += N.Musts >> M & 1 ? Musts[M].Cost : 0;
		}
		return N.Cost + Eagerness * std::max(Sum, N.Estimate);
	};
	const auto AddNode = [&](const World& W, std::int32_t Parent, double Cost, const PlanStep& Step, std::uint64_t Left)
	{
		const auto [Index, bNew] = Worlds.Add(W, Parent, Cost, Step);
		Nodes::Node& Node = Of(Worlds.All, Index);
		Node.Musts |= Left;
		if (bNew || Cost < Node.Cost)
		{
			Node.Parent = Parent;
			Node.Cost = Cost;
			Node.Step = Step;
			Queue.push({Total(Node), Cost, W.Round, Index});
		}
	};
	AddNode(First, -1, 0, {}, Musts.size() < 64 ? (std::uint64_t(1) << Musts.size()) - 1 : ~std::uint64_t(0));
	while (!Queue.empty())
	{
		const Entry Best = Queue.top();
		Queue.pop();
		if (Best.Cost > Of(Worlds.All, Best.Node).Cost)
		{
			continue; // a cheaper way to the same world was found since
		}
		const World Here = Worlds.Load(Best.Node);
		if (Nodes::Node& Node = Of(Worlds.All, Best.Node); Node.Estimate < 0)
		{
			Node.Estimate = LeastCost(Here, S, Goal);
		}
		if (const double Exact = Total(Of(Worlds.All, Best.Node)); Exact > Best.Total)
		{
			if (Exact < Never)
			{
				Queue.push({Exact, Best.Cost, Best.Round, Best.Node});
			}
			continue;
		}
		if (Eagerness <= 1)
		{
			Result.AtLeast = std::max(Result.AtLeast, Points(Best.Total));
		}
		if (IsMet(Goal, Here))
		{
			Result.Possible = Verdict::Yes;
			Result.bCheapest = Eagerness <= 1 && bComplete;
			Result.Steps = Worlds.StepsTo(Best.Node);
			break;
		}
		if (Worlds.All.size() >= Settings.MostStates)
		{
			bComplete = false;
			break;
		}
		VisitNext(Here, S, [&](const World& Next, const PlanStep& Step, std::int32_t Made)
		{
			std::uint64_t Left = Of(Worlds.All, Best.Node).Musts;
			if (Step.Offer >= 0)
			{
				if (IsRepeatedTooOften(Next, Step.Offer))
				{
					bComplete = false;
					return;
				}
				for (std::size_t M = 0; M < Musts.size(); ++M)
				{
					const bool bMet = std::find(Musts[M].AnyOf.begin(), Musts[M].AnyOf.end(), Made) != Musts[M].AnyOf.end();
					Left &= bMet ? ~(std::uint64_t(1) << M) : ~std::uint64_t(0);
				}
			}
			AddNode(Next, Best.Node, Best.Cost + double(Step.Cost), Step, Left);
		});
	}
	Result.States += Worlds.All.size();
	if (Result.Possible == Verdict::Unknown && bComplete)
	{
		Result.Possible = Verdict::No;
	}
}

bool Planner::IsRepeatedTooOften(const World& W, std::int32_t Offer) const
{
	const OfferDef& Def = Of(R.Source().Offers, Offer);
	return Def.LimitPerPlayer <= 0 && Def.LimitPerTeam <= 0 && Def.Stock <= 0 && Of(W.Buyers[0].Bought, Offer) > Settings.MostRepeats;
}

/**
 * Makes the steps again with every fact of the world. The searches leave out what does not matter for
 * their goal, such as prices. Fills those in, and takes out steps that turn out to be refused.
 */
World Planner::Repeat(std::vector<PlanStep>& Steps) const
{
	World W = First;
	std::vector<PlanStep> Made;
	for (const PlanStep& Wanted : Steps)
	{
		World After;
		PlanStep Now;
		bool bPossible = false;
		const auto Take = [&](const World& Next, const PlanStep& Step, std::int32_t)
		{
			// What is held was left open when none of the items that the search kept track of made a difference.
			if (Step.Offer == Wanted.Offer && Step.BoxItem == Wanted.BoxItem && (Wanted.Held < 0 || Step.Held == Wanted.Held) && Step.Ends == Wanted.Ends && !bPossible)
			{
				bPossible = true;
				After = Next;
				Now = Step;
			}
		};
		if (Wanted.Offer < 0 && Wanted.Ends < 0)
		{
			bPossible = Wanted.Round >= W.Round;
			After = W;
			R.StartRound(After, Wanted.Round);
			Now = Wanted;
		}
		else if (Wanted.Offer < 0)
		{
			VisitNext(W, Slice(), Take);
		}
		for (std::int32_t C = 0; Wanted.Offer >= 0 && C < std::int32_t(Choices.size()); ++C)
		{
			if (Of(Choices, C).Offer == Wanted.Offer && Of(Choices, C).Item == Wanted.BoxItem)
			{
				VisitChoice(W, C, Take);
			}
		}
		if (bPossible)
		{
			W = std::move(After);
			Made.push_back(Now);
		}
	}
	Steps = std::move(Made);
	return W;
}

Route Planner::FindRoute(const Expression& Goal)
{
	Route Result;
	const Slice S = Cut(Goal, true);
	const std::vector<Must> Musts = FindMusts(S, Goal);
	for (const double Eagerness : {1.0, 1.5, 5.0})
	{
		if (Result.Possible == Verdict::Unknown)
		{
			Search(Goal, S, Musts, Eagerness, Result);
		}
	}
	Result.Why = Result.Possible == Verdict::Unknown ? Doubt::CutShort : Doubt::None;
	if (Result.Possible == Verdict::No)
	{
		Slice Long;
		if (ChangesLater(Goal, true, Long) && LongMatch->LeastCost(First, Long, Goal) < Never)
		{
			Result.Why = Doubt::LaterRounds;
		}
		else if (First.Players > 1 && S.bPersonal && LeastCost(First, S, Goal) < Never)
		{
			Result.Why = Doubt::SeveralPlayers;
		}
		Result.Possible = Result.Why == Doubt::None ? Verdict::No : Verdict::Unknown;
	}
	if (Result.Possible != Verdict::Yes)
	{
		return Result;
	}
	// Leave out every step that the goal can do without.
	const auto Sum = [](const std::vector<PlanStep>& Steps)
	{
		return std::accumulate(Steps.begin(), Steps.end(), Points(0), [](Points Before, const PlanStep& P) { return Before + P.Cost; });
	};
	World End = Repeat(Result.Steps);
	for (std::size_t N = Result.Steps.size(); N > 0; N = std::min(N - 1, Result.Steps.size()))
	{
		std::vector<PlanStep> Shorter = Result.Steps;
		Shorter.erase(Shorter.begin() + std::ptrdiff_t(N - 1));
		if (World Without = Repeat(Shorter); IsMet(Goal, Without) && Sum(Shorter) <= Sum(Result.Steps))
		{
			Result.Steps = std::move(Shorter);
			End = std::move(Without);
		}
	}
	Result.Cost = Sum(Result.Steps);
	Result.bNeedsLuck = std::any_of(Result.Steps.begin(), Result.Steps.end(), [](const PlanStep& P) { return P.BoxItem >= 0; });
	if (!IsMet(Goal, End))
	{
		Result.Possible = Verdict::Unknown;
		Result.Why = Doubt::CutShort;
		Result.bCheapest = false;
	}
	return Result;
}

Trap Planner::FindTrap(const Expression& Goal)
{
	Trap Result;
	const Slice S = Cut(Goal, false);
	Nodes Worlds(*this, S);
	std::vector<std::size_t> Untried; // for each node, the first of the harmless choices that may still be new
	std::vector<std::vector<std::int32_t>> Before; // for each node, where it was reached from
	std::vector<std::int32_t> Met, Open;           // where the goal is met, and where the search was cut short
	const auto Add = [&](const World& W, std::int32_t Parent, const PlanStep& Step)
	{
		const auto [Index, bNew] = Worlds.Add(W, Parent, 0, Step);
		if (bNew)
		{
			Before.emplace_back();
			Untried.push_back(0);
		}
		if (Parent >= 0 && Index != Parent)
		{
			Of(Before, Index).push_back(Parent);
		}
		return Index;
	};
	Add(First, -1, {});
	for (std::int32_t Index = 0; Index < std::int32_t(Worlds.All.size()); ++Index)
	{
		const World Here = Worlds.Load(Index);
		if (IsMet(Goal, Here))
		{
			Met.push_back(Index);
			continue;
		}
		if (Worlds.All.size() >= Settings.MostStates)
		{
			Open.push_back(Index);
			continue;
		}
		bool bMoved = false;
		for (std::size_t N = 0; N < S.Harmless.size() && !bMoved; ++N)
		{
			const std::size_t At = (Of(Untried, Index) + N) % S.Harmless.size();
			VisitChoice(Here, S.Harmless[At], [&](const World& Next, const PlanStep& Step, std::int32_t)
			{
				const std::int32_t To = Add(Next, Index, Step);
				bMoved |= To != Index;
				Of(Untried, To) = At;
			});
		}
		if (const std::int32_t Round = NextRound(Here, S); !bMoved && S.bRoundsHarmless && Round > 0)
		{
			World Next = Here;
			R.StartRound(Next, Round);
			bMoved = Add(Next, Index, PlanStep{-1, -1, -1, -1, Next.Round, 0}) != Index;
		}
		if (bMoved)
		{
			continue;
		}
		bool bCutShort = false;
		VisitNext(Here, S, [&](const World& Next, const PlanStep& Step, std::int32_t)
		{
			if (Step.Offer >= 0 && IsRepeatedTooOften(Next, Step.Offer))
			{
				bCutShort = true;
				return;
			}
			Add(Next, Index, Step);
		});
		if (bCutShort)
		{
			Open.push_back(Index);
		}
	}

	const auto LeadingTo = [&](std::vector<std::int32_t> Ends)
	{
		std::vector<std::uint8_t> bLeads(Worlds.All.size(), 0);
		while (!Ends.empty())
		{
			const std::int32_t Index = Ends.back();
			Ends.pop_back();
			if (!Of(bLeads, Index))
			{
				Of(bLeads, Index) = 1;
				Ends.insert(Ends.end(), Of(Before, Index).begin(), Of(Before, Index).end());
			}
		}
		return bLeads;
	};
	const std::vector<std::uint8_t> bCan = LeadingTo(Met), bMay = LeadingTo(Open);
	Result.States = Worlds.All.size();
	Slice Long;
	const bool bLater = ChangesLater(Goal, false, Long), bTeam = First.Players > 1 && S.bPersonal;
	bool bMayBeStuck = false;
	for (std::int32_t N = 0, Tried = 0; std::size_t(N) < bCan.size() && bCan[0] && Tried < 200; ++N)
	{
		if (Of(bCan, N) || Of(bMay, N))
		{
			continue;
		}
		++Tried;
		Result.Steps = Worlds.StepsTo(N);
		const World Real = Repeat(Result.Steps);
		if (!bLater || LongMatch->LeastCost(Real, Long, Goal) == Never) // otherwise a later round may bring a way out
		{
			Result.Exists = Verdict::Yes;
			Result.Why = bTeam ? Doubt::SeveralPlayers : Doubt::None;
			return Result;
		}
		bMayBeStuck = true;
	}
	Result.Steps.clear();
	// When the goal is out of reach from the start, no purchase is to blame.
	const bool bCutShort = !Open.empty() && (bCan[0] || bMay[0]);
	Result.Why = bLater || bMayBeStuck ? Doubt::LaterRounds : bCutShort ? Doubt::CutShort : bTeam ? Doubt::SeveralPlayers : Doubt::None;
	Result.Exists = Result.Why == Doubt::None ? Verdict::No : Verdict::Unknown;
	return Result;
}

std::vector<MapFinding> CheckMap(const Rules& R, const PlannerSettings& Settings, const std::vector<std::string>& Goals, std::vector<std::string>& Problems)
{
	std::vector<MapFinding> Findings;
	Planner P(R, Settings);
	const auto Ask = [&](const std::string& Text, bool bTraps)
	{
		Expression Goal;
		std::string Problem;
		if (!R.CompileFormula(Text, Goal, Problem))
		{
			Problems.push_back("goal '" + Text + "': " + Problem);
			return;
		}
		if (const Route Found = P.FindRoute(Goal); Found.Possible != Verdict::Yes)
		{
			Findings.push_back({Text, true, Found.Why, {}});
			return;
		}
		if (const Trap Found = bTraps ? P.FindTrap(Goal) : Trap{Verdict::No, Doubt::None, {}, 0}; Found.Exists != Verdict::No)
		{
			Findings.push_back({Text, false, Found.Why, Found.Steps});
		}
	};
	for (const ZoneDef& Z : R.Source().Zones)
	{
		Ask("reachable('" + Z.Id + "')", true);
	}
	for (const OfferDef& O : R.Source().Offers)
	{
		Ask("team_bought('" + O.Id + "') > 0", false);
	}
	for (const std::string& Goal : Goals)
	{
		Ask(Goal, true);
	}
	return Findings;
}

std::string ToText(const Rules& R, const PlannerSettings& Settings, const std::vector<MapFinding>& Findings)
{
	const std::string Last = std::to_string(Settings.LastRound);
	std::string Text = "Checked for one player who buys everything alone" + (Settings.Players > 1 ? ", in a team of " + std::to_string(Settings.Players) : std::string()) +
		", in rounds " + std::to_string(Settings.FirstRound) + " to " + Last + ".\n";
	for (const MapFinding& F : Findings)
	{
		const bool bAlone = F.Why == Doubt::SeveralPlayers;
		Text += F.Goal + ": ";
		if (F.Why == Doubt::None || (bAlone && !F.Steps.empty()))
		{
			Text += (F.bNever ? "can never happen" : "is lost for ever by: " + ToText(R, F.Steps)) + (bAlone ? ". Several players may still have a way" : "");
		}
		else
		{
			Text += std::string("not known, because ") + (F.Why == Doubt::CutShort ? "there are too many possibilities" :
				bAlone ? "a team can do more than one player alone, who can " + std::string(F.bNever ? "never do it" : "always do it") :
				"something it depends on changes after round " + Last + ". Until then it " + (F.bNever ? "cannot happen" : "can"));
		}
		Text += "\n";
	}
	const bool bZones = !R.Source().Zones.empty();
	Text += Findings.empty() ? "Nothing is wrong: " : "Nothing else is wrong: ";
	Text += bZones ? "every zone can be reached whatever is bought first, and every offer can be bought.\n" :
		"every offer can be bought. There are no zones, so nothing is known about the way there.\n";
	std::string Names;
	std::size_t Number = 0;
	for (std::size_t N = 0; N < R.Offers.size() && bZones; ++N)
	{
		if (R.Offers[N].Zones.empty() && ++Number <= 20)
		{
			Names += (Names.empty() ? "" : ", ") + R.Source().Offers[N].Id;
		}
	}
	if (Number > 0)
	{
		Text += "These name no zone, so they count as within reach from the start: " + Names + (Number > 20 ? " and " + std::to_string(Number - 20) + " more" : "") + "\n";
	}
	return Text;
}

std::string ToText(const Rules& R, const std::vector<PlanStep>& Steps)
{
	std::string Text;
	for (std::size_t N = 0; N < Steps.size(); ++N)
	{
		const PlanStep& S = Steps[N];
		if (S.Offer < 0)
		{
			// Only the last of several rounds in a row is worth mentioning.
			if (S.Ends >= 0 || N + 1 == Steps.size() || Steps[N + 1].Offer >= 0 || Steps[N + 1].Ends >= 0)
			{
				Text += (Text.empty() ? "" : ", ") + (S.Ends >= 0 ? "wait for " + Of(R.Source().Variables, S.Ends).Id : "round " + std::to_string(S.Round));
			}
			continue;
		}
		Text += (Text.empty() ? "" : ", ") + Of(R.Source().Offers, S.Offer).Id;
		if (S.BoxItem >= 0)
		{
			Text += " -> " + Of(R.Source().Items, S.BoxItem).Id;
		}
		if (S.Held >= 0)
		{
			Text += " holding " + Of(R.Source().Items, S.Held).Id;
		}
		Text += " (" + std::to_string(S.Cost) + ")";
	}
	return Text;
}
}
