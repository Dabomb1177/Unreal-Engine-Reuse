#include "Core/Rules.h"

#include <algorithm>
#include <cmath>

namespace reuse::arenaeconomy
{
std::string_view ToText(Refusal Why)
{
	static constexpr std::string_view Texts[] = {"None", "UnknownPlayer", "UnknownOffer", "BadRequest", "StaleRequest", "RequestReused",
		"TooFast", "NotEnoughPoints", "PriceChanged", "PriceInvalid", "ConditionNotMet", "SoldOut", "PlayerLimit", "TeamLimit",
		"CoolingDown", "AlreadyOwned", "SlotsFull", "MissingItem", "NothingHeld", "FullyUpgraded", "AlreadyOpen", "NothingToGain",
		"BoxBusy", "BoxMoving", "BoxEmpty", "BoxNotReady", "NotYours", "NothingThere", "NothingPaid", "TooFar", "GameRefused"};
	static_assert(std::size(Texts) == std::size_t(Refusal::GameRefused) + 1);
	return std::size_t(Why) < std::size(Texts) ? Texts[std::size_t(Why)] : std::string_view("Unknown");
}

namespace
{
template <class T> auto& AtIndex(T& Things, std::int32_t Index) { return Things[std::size_t(Index)]; }

/** How far a modifier is from doing nothing. */
double Strength(Stacking How, double Value) { return std::fabs(How == Stacking::Multiply ? Value - 1 : Value); }
}

Buyer Rules::NewBuyer() const
{
	Buyer B;
	B.Items.resize(Def.Items.size());
	B.Bought.resize(Def.Offers.size());
	for (std::int32_t I = 0; I < std::int32_t(Items.size()); ++I)
	{
		if (const std::int32_t Count = AtIndex(Def.Items, I).StartCount; Count > 0)
		{
			AtIndex(B.Items, I) = {Count, 1, 0, 0};
			const std::int32_t S = AtIndex(Items, I).Slot;
			B.Held = S >= 0 && AtIndex(Def.Slots, S).bReplace ? I : B.Held;
		}
	}
	return B;
}

World Rules::Start() const
{
	World W;
	for (const VariableDef& V : Def.Variables)
	{
		W.Variables.push_back(V.Start);
	}
	W.VariableUntil.resize(Def.Variables.size());
	for (const DoorDef& D : Def.Doors)
	{
		W.Open.push_back(D.bOpen);
	}
	for (const ZoneDef& Z : Def.Zones)
	{
		W.Reached.push_back(Z.bStart);
	}
	W.TeamBought.resize(Def.Offers.size());
	for (const OfferDef& O : Def.Offers)
	{
		W.Stock.push_back(O.Stock);
	}
	Events Ignored;
	UpdateReached(W, Ignored);
	return W;
}

void Rules::StartRound(World& W, std::int32_t Round) const
{
	W.Round = std::max(Round, 1);
	for (std::size_t N = 0; N < Def.Offers.size(); ++N)
	{
		if (Def.Offers[N].bRestockEachRound)
		{
			W.Stock[N] = Def.Offers[N].Stock;
		}
	}
}

double Rules::Value(const World& W, std::int32_t Who, std::int32_t OfferIndex, Symbol What) const
{
	const Buyer* B = Who >= 0 && std::size_t(Who) < W.Buyers.size() ? &W.Buyers[std::size_t(Who)] : nullptr;
	switch (What.Kind)
	{
	case Reading::Round: return W.Round;
	case Reading::Players: return W.Players;
	case Reading::Count: return B && OfferIndex >= 0 ? AtIndex(B->Bought, OfferIndex) : 0;
	case Reading::TeamCount: return OfferIndex >= 0 ? AtIndex(W.TeamBought, OfferIndex) : 0;
	case Reading::HeldLevel: return B && B->Held >= 0 ? AtIndex(B->Items, B->Held).Level : 0;
	case Reading::Owned: return B ? AtIndex(B->Items, What.Index).Count : 0;
	case Reading::Level: return B ? AtIndex(B->Items, What.Index).Level : 0;
	case Reading::TeamOwned:
	{
		double Sum = 0;
		for (const Buyer& Member : W.Buyers)
		{
			Sum += Member.bActive ? AtIndex(Member.Items, What.Index).Count : 0;
		}
		return Sum;
	}
	case Reading::Bought: return B ? AtIndex(B->Bought, What.Index) : 0;
	case Reading::TeamBought: return AtIndex(W.TeamBought, What.Index);
	case Reading::Open: return AtIndex(W.Open, What.Index);
	case Reading::Reachable: return AtIndex(W.Reached, What.Index);
	case Reading::Variable: return AtIndex(W.Variables, What.Index);
	case Reading::Stat: return B ? Stat(*B, What.Index) : AtIndex(Def.Stats, What.Index).Base;
	}
	return 0;
}

double Rules::Evaluate(const Expression& Formula, const World& W, std::int32_t Who, std::int32_t OfferIndex) const
{
	return Formula.Evaluate([&](Symbol What) { return Value(W, Who, OfferIndex, What); });
}

double Rules::Stat(const Buyer& B, std::int32_t StatIndex) const
{
	const std::vector<Modifier>& All = AtIndex(Modifiers, StatIndex);
	const auto Worth = [&](const Modifier& M)
	{
		return M.Def.Value + M.Def.PerLevel * (AtIndex(B.Items, M.Item).Level - 1);
	};
	double Added = 0, Percent = 0, Factor = 1, Fixed = 0;
	bool bFixed = false;
	for (std::size_t N = 0; N < All.size(); ++N)
	{
		const Modifier& M = All[N];
		const std::int32_t Copies = AtIndex(B.Items, M.Item).Count;
		if (Copies <= 0)
		{
			continue;
		}
		const double Mine = Worth(M);
		bool bBeaten = false;
		for (std::size_t Other = 0; Other < All.size() && !M.Def.Exclusive.empty() && !bBeaten; ++Other)
		{
			const Modifier& O = All[Other];
			if (Other != N && O.Def.Exclusive == M.Def.Exclusive && AtIndex(B.Items, O.Item).Count > 0)
			{
				const double Theirs = Strength(O.Def.How, Worth(O)), Own = Strength(M.Def.How, Mine);
				bBeaten = Theirs > Own || (Theirs == Own && Other < N);
			}
		}
		if (bBeaten)
		{
			continue;
		}
		const double Times = M.Def.Exclusive.empty() ? Copies : 1;
		switch (M.Def.How)
		{
		case Stacking::Add: Added += Mine * Times; break;
		case Stacking::Percent: Percent += Mine * Times; break;
		case Stacking::Multiply: Factor *= std::pow(Mine, Times); break;
		case Stacking::Set:
			Fixed = bFixed ? std::max(Fixed, Mine) : Mine;
			bFixed = true;
			break;
		}
	}
	const StatDef& S = AtIndex(Def.Stats, StatIndex);
	const double Result = bFixed ? Fixed : (S.Base + Added) * (1 + Percent / 100) * Factor;
	return std::isfinite(Result) ? std::clamp(Result, S.Lowest, S.Highest) : S.Base;
}

std::int32_t Rules::Places(const Buyer& B, std::int32_t SlotIndex) const
{
	const std::int32_t FromStat = AtIndex(Slots, SlotIndex).PlacesStat;
	return FromStat < 0 ? AtIndex(Def.Slots, SlotIndex).Places : std::int32_t(std::floor(std::clamp(Stat(B, FromStat), 0.0, 1000.0)));
}

Points Rules::Price(const World& W, std::int32_t Who, std::int32_t OfferIndex) const
{
	const double Result = Evaluate(AtIndex(Offers, OfferIndex).Price, W, Who, OfferIndex);
	return std::isfinite(Result) && Result >= 0 && Result <= double(HighestPoints) ? Points(std::llround(Result)) : -1;
}

Refusal Rules::Allows(const World& W, std::int32_t Who, std::int32_t OfferIndex) const
{
	const OfferDef& O = AtIndex(Def.Offers, OfferIndex);
	if (O.Stock > 0 && AtIndex(W.Stock, OfferIndex) <= 0)
	{
		return Refusal::SoldOut;
	}
	if (O.LimitPerTeam > 0 && AtIndex(W.TeamBought, OfferIndex) >= O.LimitPerTeam)
	{
		return Refusal::TeamLimit;
	}
	if (O.LimitPerPlayer > 0 && AtIndex(AtIndex(W.Buyers, Who).Bought, OfferIndex) >= O.LimitPerPlayer)
	{
		return Refusal::PlayerLimit;
	}
	const Expression& Condition = AtIndex(Offers, OfferIndex).Condition;
	if (!Condition.IsEmpty())
	{
		const double Result = Evaluate(Condition, W, Who, OfferIndex);
		if (Result == 0 || std::isnan(Result))
		{
			return Refusal::ConditionNotMet;
		}
	}
	return Refusal::None;
}

std::int32_t Rules::Newest(const Buyer& B, std::int32_t SlotIndex) const
{
	std::int32_t Found = -1;
	for (const std::int32_t I : AtIndex(Slots, SlotIndex).Items)
	{
		if (AtIndex(B.Items, I).Count > 0 && (Found < 0 || AtIndex(B.Items, I).Order > AtIndex(B.Items, Found).Order))
		{
			Found = I;
		}
	}
	return Found;
}

namespace
{
std::int32_t UsedPlaces(const Buyer& B, const Rules::Slot& S)
{
	return std::int32_t(std::count_if(S.Items.begin(), S.Items.end(), [&](std::int32_t I) { return AtIndex(B.Items, I).Count > 0; }));
}
}

Refusal Rules::CanHold(const World& W, std::int32_t Who, std::int32_t ItemIndex, std::int32_t Count) const
{
	const Buyer& B = AtIndex(W.Buyers, Who);
	const Holding& H = AtIndex(B.Items, ItemIndex);
	const Item& I = AtIndex(Items, ItemIndex);
	if (H.Count + H.Reserved + Count > I.Most)
	{
		return Refusal::AlreadyOwned;
	}
	if (const std::int32_t MostPerTeam = AtIndex(Def.Items, ItemIndex).MostPerTeam; MostPerTeam > 0)
	{
		std::int32_t Total = Count;
		for (const Buyer& Member : W.Buyers)
		{
			Total += AtIndex(Member.Items, ItemIndex).Reserved + (Member.bActive ? AtIndex(Member.Items, ItemIndex).Count : 0);
		}
		if (Total > MostPerTeam)
		{
			return Refusal::TeamLimit;
		}
	}
	bool bReplaces = false;
	if (H.Count == 0 && I.Slot >= 0)
	{
		const std::int32_t Most = Places(B, I.Slot);
		bReplaces = UsedPlaces(B, AtIndex(Slots, I.Slot)) >= Most;
		if (Most <= 0 || (bReplaces && !AtIndex(Def.Slots, I.Slot).bReplace))
		{
			return Refusal::SlotsFull;
		}
	}
	// What it replaces may be what gave it a place, so only trying it tells whether it would stay.
	if (I.bCanTakePlaces || (bReplaces && std::any_of(B.Items.begin(), B.Items.end(), [&](const Holding& Other)
		{ return Other.Count > 0 && Items[std::size_t(&Other - B.Items.data())].bGivesPlaces; })))
	{
		Buyer After = B;
		Events Ignored;
		Put(After, Who, ItemIndex, Count, W.LastOrder + 1, Ignored);
		return AtIndex(After.Items, ItemIndex).Count > 0 ? Refusal::None : Refusal::SlotsFull;
	}
	return Refusal::None;
}

Refusal Rules::CanReceive(const World& W, std::int32_t Who, std::int32_t ItemIndex, std::int32_t Count) const
{
	const bool bRefill = AtIndex(AtIndex(W.Buyers, Who).Items, ItemIndex).Count > 0 && AtIndex(Def.Items, ItemIndex).bRefill;
	return bRefill ? Refusal::None : CanHold(W, Who, ItemIndex, Count);
}

Refusal Rules::Give(World& W, std::int32_t Who, std::int32_t ItemIndex, std::int32_t Count, Events& Happened) const
{
	Buyer& B = AtIndex(W.Buyers, Who);
	Holding& H = AtIndex(B.Items, ItemIndex);
	const Item& I = AtIndex(Items, ItemIndex);
	if (const Refusal Why = CanReceive(W, Who, ItemIndex, Count); Why != Refusal::None)
	{
		return Why;
	}
	if (H.Count > 0 && AtIndex(Def.Items, ItemIndex).bRefill)
	{
		H.Count = std::max(H.Count, std::min(H.Count + Count, I.Most - H.Reserved));
		Happened.push_back({EventKind::ItemRefilled, Who, ItemIndex, H.Count});
		return Refusal::None;
	}
	Put(B, Who, ItemIndex, Count, H.Count == 0 ? ++W.LastOrder : H.Order, Happened);
	return Refusal::None;
}

void Rules::Put(Buyer& B, std::int32_t Who, std::int32_t ItemIndex, std::int32_t Count, std::uint32_t Order, Events& Happened) const
{
	Holding& H = AtIndex(B.Items, ItemIndex);
	const std::int32_t InSlot = AtIndex(Items, ItemIndex).Slot;
	if (H.Count == 0)
	{
		if (InSlot >= 0 && UsedPlaces(B, AtIndex(Slots, InSlot)) >= Places(B, InSlot))
		{
			const bool bHeldIsHere = B.Held >= 0 && AtIndex(Items, B.Held).Slot == InSlot && AtIndex(B.Items, B.Held).Count > 0;
			RemoveItem(B, Who, bHeldIsHere ? B.Held : Newest(B, InSlot), Happened);
		}
		H.Order = Order;
		H.Level = 1;
	}
	H.Count += Count;
	if (InSlot >= 0 && AtIndex(Def.Slots, InSlot).bReplace)
	{
		B.Held = ItemIndex;
	}
	Happened.push_back({EventKind::ItemGiven, Who, ItemIndex, H.Count});
	Refit(B, Who, Happened);
}

void Rules::RemoveItem(Buyer& B, std::int32_t Who, std::int32_t ItemIndex, Events& Happened) const
{
	Holding& H = AtIndex(B.Items, ItemIndex);
	H = {0, 0, H.Reserved, 0};
	Happened.push_back({EventKind::ItemRemoved, Who, ItemIndex, 0});
	if (B.Held == ItemIndex)
	{
		B.Held = AtIndex(Items, ItemIndex).Slot >= 0 ? Newest(B, AtIndex(Items, ItemIndex).Slot) : -1;
	}
}

void Rules::Refit(Buyer& B, std::int32_t Who, Events& Happened) const
{
	for (bool bRemoved = true; bRemoved;)
	{
		bRemoved = false;
		for (std::int32_t S = 0; S < std::int32_t(Slots.size()); ++S)
		{
			if (UsedPlaces(B, AtIndex(Slots, S)) > Places(B, S))
			{
				RemoveItem(B, Who, Newest(B, S), Happened);
				bRemoved = true;
			}
		}
	}
}

Refusal Rules::Take(World& W, std::int32_t Who, std::int32_t ItemIndex, std::int32_t Count, Events& Happened) const
{
	Holding& H = AtIndex(AtIndex(W.Buyers, Who).Items, ItemIndex);
	if (H.Count < Count || Count <= 0)
	{
		return Refusal::MissingItem;
	}
	if (H.Count == Count)
	{
		RemoveItem(AtIndex(W.Buyers, Who), Who, ItemIndex, Happened);
	}
	else
	{
		H.Count -= Count;
		Happened.push_back({EventKind::ItemRemoved, Who, ItemIndex, H.Count});
	}
	Refit(AtIndex(W.Buyers, Who), Who, Happened);
	return Refusal::None;
}

bool Rules::OpenDoor(World& W, std::int32_t DoorIndex, Events& Happened) const
{
	if (AtIndex(W.Open, DoorIndex))
	{
		return false;
	}
	AtIndex(W.Open, DoorIndex) = 1;
	Happened.push_back({EventKind::DoorOpened, -1, DoorIndex, 0});
	UpdateReached(W, Happened);
	return true;
}

void Rules::UpdateReached(World& W, Events& Happened) const
{
	const auto Reach = [&](std::int32_t From, std::int32_t To)
	{
		if (!AtIndex(W.Reached, From) || AtIndex(W.Reached, To))
		{
			return false;
		}
		AtIndex(W.Reached, To) = 1;
		Happened.push_back({EventKind::ZoneReached, -1, To, 0});
		return true;
	};
	for (bool bChanged = true; bChanged;)
	{
		bChanged = false;
		for (std::size_t N = 0; N < Doors.size(); ++N)
		{
			const Door& D = Doors[N];
			if (W.Open[N] && D.From >= 0 && D.To >= 0)
			{
				bChanged |= Reach(D.From, D.To);
				bChanged |= !Def.Doors[N].bOneWay && Reach(D.To, D.From);
			}
		}
	}
}

bool Rules::SetVariable(World& W, std::int32_t VariableIndex, double NewValue, double Until, Events& Happened) const
{
	const VariableDef& V = AtIndex(Def.Variables, VariableIndex);
	double& Current = AtIndex(W.Variables, VariableIndex);
	double& Ends = AtIndex(W.VariableUntil, VariableIndex);
	const double Allowed = std::isfinite(NewValue) ? std::clamp(NewValue, V.Lowest, V.Highest) : Current;
	const bool bChanged = Allowed != Current || Until != Ends;
	if (Allowed != Current)
	{
		Happened.push_back({EventKind::VariableChanged, -1, VariableIndex, 0});
	}
	Current = Allowed;
	Ends = Until;
	return bChanged;
}

double Rules::NewValue(const World& W, const Effect& E) const
{
	const VariableDef& V = AtIndex(Def.Variables, E.Target);
	return std::clamp(E.Kind == EffectKind::AddVariable ? AtIndex(W.Variables, E.Target) + E.Amount : E.Amount, V.Lowest, V.Highest);
}

Refusal Rules::Blocks(const World& W, std::span<const std::int32_t> Who, const Effect& E) const
{
	switch (E.Kind)
	{
	case EffectKind::GiveItem:
	case EffectKind::GiveItemToTeam:
	{
		// With several receivers it is enough that one of them can use the item.
		Refusal Why = Refusal::AlreadyOwned;
		for (std::int32_t N = 0; N < std::int32_t(W.Buyers.size()); ++N)
		{
			if (E.Kind == EffectKind::GiveItem ? std::find(Who.begin(), Who.end(), N) != Who.end() : AtIndex(W.Buyers, N).bActive)
			{
				Why = CanReceive(W, N, E.Target, std::int32_t(E.Amount));
				if (Why == Refusal::None)
				{
					return Why;
				}
			}
		}
		return Why;
	}
	case EffectKind::TakeItem:
		return AtIndex(AtIndex(W.Buyers, Who.front()).Items, E.Target).Count < std::int32_t(E.Amount) ? Refusal::MissingItem : Refusal::None;
	case EffectKind::UpgradeHeld:
	{
		const Buyer& B = AtIndex(W.Buyers, Who.front());
		if (B.Held < 0 || AtIndex(B.Items, B.Held).Count <= 0 || (E.Target >= 0 && AtIndex(Items, B.Held).Slot != E.Target))
		{
			return Refusal::NothingHeld;
		}
		return AtIndex(B.Items, B.Held).Level >= AtIndex(Def.Items, B.Held).HighestLevel ? Refusal::FullyUpgraded : Refusal::None;
	}
	case EffectKind::OpenDoor: return AtIndex(W.Open, E.Target) ? Refusal::AlreadyOpen : Refusal::None;
	case EffectKind::SetVariable:
		return E.Seconds <= 0 && AtIndex(W.VariableUntil, E.Target) == 0 && AtIndex(W.Variables, E.Target) == NewValue(W, E) ? Refusal::NothingToGain : Refusal::None;
	case EffectKind::AddVariable: return AtIndex(W.Variables, E.Target) == NewValue(W, E) ? Refusal::NothingToGain : Refusal::None;
	case EffectKind::RollBox: return Refusal::None;
	}
	return Refusal::NothingToGain;
}

Refusal Rules::Apply(World& W, std::span<const std::int32_t> Who, std::int32_t OfferIndex, double Now, Events& Happened) const
{
	bool bChanged = false;
	Refusal Pointless = Refusal::NothingToGain;
	for (const Effect& E : AtIndex(Offers, OfferIndex).Effects)
	{
		const Refusal Why = Blocks(W, Who, E);
		if (Why == Refusal::AlreadyOpen || Why == Refusal::NothingToGain)
		{
			// Fine as long as another effect does something.
			Pointless = Pointless == Refusal::AlreadyOpen ? Pointless : Why;
			continue;
		}
		if (Why != Refusal::None)
		{
			return Why;
		}
		bChanged = true;
		switch (E.Kind)
		{
		case EffectKind::GiveItem:
			for (const std::int32_t N : Who)
			{
				Give(W, N, E.Target, std::int32_t(E.Amount), Happened);
			}
			break;
		case EffectKind::GiveItemToTeam:
			for (std::int32_t N = 0; N < std::int32_t(W.Buyers.size()); ++N)
			{
				if (AtIndex(W.Buyers, N).bActive)
				{
					Give(W, N, E.Target, std::int32_t(E.Amount), Happened);
				}
			}
			break;
		case EffectKind::TakeItem: Take(W, Who.front(), E.Target, std::int32_t(E.Amount), Happened); break;
		case EffectKind::UpgradeHeld:
		{
			const std::int32_t Held = AtIndex(W.Buyers, Who.front()).Held;
			const std::int32_t NewLevel = ++AtIndex(AtIndex(W.Buyers, Who.front()).Items, Held).Level;
			Happened.push_back({EventKind::ItemUpgraded, Who.front(), Held, NewLevel});
			Refit(AtIndex(W.Buyers, Who.front()), Who.front(), Happened);
			break;
		}
		case EffectKind::OpenDoor: OpenDoor(W, E.Target, Happened); break;
		case EffectKind::SetVariable: SetVariable(W, E.Target, NewValue(W, E), E.Seconds > 0 ? Now + E.Seconds : 0, Happened); break;
		case EffectKind::AddVariable: SetVariable(W, E.Target, NewValue(W, E), AtIndex(W.VariableUntil, E.Target), Happened); break;
		case EffectKind::RollBox: break;
		}
	}
	if (!bChanged)
	{
		return Pointless;
	}
	++AtIndex(W.TeamBought, OfferIndex);
	--AtIndex(W.Stock, OfferIndex);
	for (const std::int32_t N : Who)
	{
		++AtIndex(AtIndex(W.Buyers, N).Bought, OfferIndex);
	}
	return Refusal::None;
}

std::uint64_t Rules::BoxWeights(const World& W, std::int32_t Who, std::int32_t BoxIndex, std::int32_t Dry, std::vector<std::uint64_t>& Weights) const
{
	const BoxDef& B = AtIndex(Def.Boxes, BoxIndex);
	const Box& Compiled = AtIndex(Boxes, BoxIndex);
	const std::uint64_t Luck = B.LuckAfter > 0 && Dry >= B.LuckAfter ? std::uint64_t(std::min(Dry - B.LuckAfter, 998)) + 2 : 1;
	const bool bSure = B.SureAfter > 0 && Dry >= B.SureAfter;
	std::uint64_t Common = 0, Rare = 0;
	Weights.assign(B.Entries.size(), 0);
	for (std::size_t N = 0; N < B.Entries.size(); ++N)
	{
		const BoxEntryDef& E = B.Entries[N];
		const Expression& Condition = Compiled.Conditions[N];
		if (CanHold(W, Who, Compiled.Items[N], 1) != Refusal::None)
		{
			continue;
		}
		if (!Condition.IsEmpty())
		{
			const double Result = Evaluate(Condition, W, Who);
			if (Result == 0 || std::isnan(Result))
			{
				continue;
			}
		}
		Weights[N] = std::uint64_t(E.Weight) * (E.bRare ? Luck : 1);
		(E.bRare ? Rare : Common) += Weights[N];
	}
	if (bSure && Rare > 0)
	{
		for (std::size_t N = 0; N < B.Entries.size(); ++N)
		{
			Weights[N] = B.Entries[N].bRare ? Weights[N] : 0;
		}
		return Rare;
	}
	return Common + Rare;
}
}
