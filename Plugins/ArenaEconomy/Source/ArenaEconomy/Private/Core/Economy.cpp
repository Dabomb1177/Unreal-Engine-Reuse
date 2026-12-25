#include "Core/Economy.h"

#include <algorithm>
#include <cmath>

namespace reuse::arenaeconomy
{
namespace
{
constexpr std::size_t MostPendingEvents = 100'000;
constexpr std::uint64_t MoveScale = 1'000'000;

/** What a request asks for, to notice a request number that is used again for something else. */
std::uint64_t ContentOf(std::uint64_t Action, std::int32_t Index, Points Amount)
{
	return (Action << 56) | ((std::uint64_t(std::uint32_t(Index)) & 0xFFFFFF) << 32) | (std::uint64_t(Amount) & 0xFFFFFFFF);
}

template <class T> bool IsIndex(const std::vector<T>& Things, std::int32_t Index)
{
	return Index >= 0 && std::size_t(Index) < Things.size();
}
}

Points SharedPayment::Paid() const
{
	Points Sum = 0;
	for (const Part& P : Parts)
	{
		Sum += P.Paid;
	}
	return Sum;
}

// ---------------------------------------------------------------- players and time

std::int32_t Economy::NewSlot()
{
	std::int32_t Oldest = -1;
	for (std::int32_t N = 0; N < std::int32_t(Players.size()); ++N)
	{
		if (IsActive(N))
		{
			continue;
		}
		if (Players[std::size_t(N)].Key.empty())
		{
			return N;
		}
		Oldest = Oldest < 0 || Players[std::size_t(N)].LeftAt < Players[std::size_t(Oldest)].LeftAt ? N : Oldest;
	}
	if (Players.size() < std::size_t(R.Source().Settings.RememberedPlayers))
	{
		Players.emplace_back();
		Live.Buyers.emplace_back();
		return Money.Open();
	}
	return Oldest;
}

/** A new player in this slot, with nothing left of the one before. */
void Economy::Reset(std::int32_t Who)
{
	Player& P = Players[std::size_t(Who)];
	P = {};
	P.Tokens = R.Source().Settings.RequestBurst;
	P.TokensAt = Clock;
	P.OfferReadyAt.resize(R.Offers.size());
	P.EarnedThisRound.resize(R.EarnAmounts.size());
	P.EarnReadyAt.resize(R.EarnAmounts.size());
	P.Dry.resize(R.Boxes.size());
	Targets.ForgetPlayer(Who);
	for (BoxState& B : Boxes)
	{
		if (B.Phase == BoxPhase::Rolled && B.Owner == Who)
		{
			B = {BoxPhase::Ready, B.Place, B.Place, -1, -1, B.RollsHere, 0, 0, 0};
		}
	}
	Live.Buyers[std::size_t(Who)] = R.NewBuyer();
	Money.Set(Who, 0, 0, {Reason::Removed, -1, 0, Clock});
	Money.ForgetPurchases(Who);
}

std::int32_t Economy::AddPlayer(std::string_view Key, double Now)
{
	Advance(Now);
	if (Key.empty() || Key.size() > 256)
	{
		return -1;
	}
	std::int32_t Who = -1;
	for (std::size_t N = 0; N < Players.size(); ++N)
	{
		Who = Players[N].Key == Key ? std::int32_t(N) : Who;
	}
	if (Who < 0)
	{
		Who = NewSlot();
		if (Who < 0)
		{
			return -1;
		}
		Reset(Who);
		Players[std::size_t(Who)].Key = Key;
		Money.Credit(Who, R.Source().Settings.StartingPoints, {Reason::Granted, Money.Source("start"), 0, Clock});
	}
	Buyer& B = Live.Buyers[std::size_t(Who)];
	Live.Players += B.bActive ? 0 : 1;
	B.bActive = true;
	++Changes;
	return Who;
}

void Economy::RemovePlayer(std::int32_t Who, double Now, bool bForGood)
{
	Advance(Now);
	if (!IsActive(Who))
	{
		return;
	}
	for (std::int32_t N = 0; N < std::int32_t(Shared.size()); ++N)
	{
		ReturnPart(N, Who);
	}
	for (BoxState& B : Boxes)
	{
		if (B.Phase == BoxPhase::Rolled && B.Owner == Who)
		{
			B.TeamFrom = std::min(B.TeamFrom, std::max(B.TakeFrom, Clock));
		}
	}
	Live.Buyers[std::size_t(Who)].bActive = false;
	Players[std::size_t(Who)].LeftAt = Clock;
	if (bForGood)
	{
		Players[std::size_t(Who)].Key.clear(); // the rest goes when someone gets this place, see Reset
	}
	--Live.Players;
	++Changes;
	ReturnUnsellable();
}

void Economy::Tell(const Event& What)
{
	// Nobody is listening when this many are waiting, and they must not grow for the whole match.
	if (Pending.size() < MostPendingEvents)
	{
		Pending.push_back(What);
	}
}

void Economy::TakeEvents(Events& Result)
{
	Result.clear();
	std::swap(Result, Pending);
}

void Economy::Advance(double Now)
{
	Clock = std::isfinite(Now) ? std::max(Clock, Now) : Clock;
	bool bEnded = false;
	for (std::size_t N = 0; N < Live.Variables.size(); ++N)
	{
		if (Live.VariableUntil[N] > 0 && Clock >= Live.VariableUntil[N])
		{
			ScratchEvents.clear();
			R.SetVariable(Live, std::int32_t(N), R.Source().Variables[N].Start, 0, ScratchEvents);
			std::for_each(ScratchEvents.begin(), ScratchEvents.end(), [this](const Event& E) { Tell(E); });
			++Changes;
			bEnded = true;
		}
	}
	if (bEnded)
	{
		ReturnUnsellable();
	}
	for (std::int32_t N = 0; N < std::int32_t(Boxes.size()); ++N)
	{
		BoxState& B = Boxes[std::size_t(N)];
		if (B.Phase == BoxPhase::Ready || Clock < B.EndsAt)
		{
			continue;
		}
		if (B.Phase == BoxPhase::Rolled)
		{
			--Live.Buyers[std::size_t(B.Owner)].Items[std::size_t(B.Item)].Reserved;
			Tell({EventKind::BoxExpired, B.Owner, N, B.Item});
		}
		else
		{
			B.Place = B.NextPlace;
			B.RollsHere = 0;
			Tell({EventKind::BoxArrived, -1, N, B.Place});
		}
		B = {BoxPhase::Ready, B.Place, B.Place, -1, -1, B.RollsHere, 0, 0, 0};
		++Changes;
	}
}

void Economy::StartRound(std::int32_t Round, double Now)
{
	Advance(Now);
	R.StartRound(Live, Round);
	for (Player& P : Players)
	{
		std::fill(P.EarnedThisRound.begin(), P.EarnedThisRound.end(), 0);
	}
	++Changes;
}

// ---------------------------------------------------------------- requests

bool Economy::AllowRequest(std::int32_t Who, double Now)
{
	Advance(Now);
	if (!IsActive(Who))
	{
		return false;
	}
	const SettingsDef& S = R.Source().Settings;
	Player& P = Players[std::size_t(Who)];
	P.Tokens = std::min(double(S.RequestBurst), P.Tokens + (Clock - P.TokensAt) * S.RequestsPerSecond);
	P.TokensAt = Clock;
	if (P.Tokens < 1)
	{
		return false;
	}
	P.Tokens -= 1;
	return true;
}

/** Carries out a request at most once. A repeat gets the first answer. */
bool Economy::IsRepeat(std::int32_t Who, std::uint32_t Request) const
{
	return Request != 0 && IsActive(Who) && Players[std::size_t(Who)].Answers[Request % RememberedRequests].Request == Request;
}

template <class TAction> Outcome Economy::Once(std::int32_t Who, std::uint32_t Request, std::uint64_t Content, TAction&& Action)
{
	const auto Refuse = [](Refusal Why) { Outcome Result; Result.Why = Why; return Result; };
	if (!IsActive(Who))
	{
		return Refuse(Refusal::UnknownPlayer);
	}
	if (Request == 0)
	{
		return Action();
	}
	Player& P = Players[std::size_t(Who)];
	Answered& Memory = P.Answers[Request % RememberedRequests];
	if (Memory.Request == Request)
	{
		if (Memory.Content != Content)
		{
			return Refuse(Refusal::RequestReused);
		}
		Outcome Repeated = Memory.Result;
		Repeated.bRepeated = true;
		return Repeated;
	}
	if (Request <= P.LastRequest && P.LastRequest - Request >= RememberedRequests)
	{
		return Refuse(Refusal::StaleRequest);
	}
	if (Request > P.LastRequest && Request - P.LastRequest > MostAhead)
	{
		return Refuse(Refusal::BadRequest);
	}
	const Outcome Result = Action();
	Memory = {Request, Content, Result};
	P.LastRequest = std::max(P.LastRequest, Request);
	return Result;
}

/** Runs Body on a copy of the world and keeps the copy only when it returns None. */
template <class TChange> Refusal Economy::Change(TChange&& Body)
{
	Scratch = Live;
	ScratchEvents.clear();
	const Refusal Why = Body();
	if (Why == Refusal::None)
	{
		Commit();
	}
	return Why;
}

void Economy::Commit()
{
	std::swap(Live, Scratch);
	std::for_each(ScratchEvents.begin(), ScratchEvents.end(), [this](const Event& E) { Tell(E); });
	++Changes;
}

/** Everything but the balance. With bToBuy, the world after the purchase is left in Scratch and who pays in Payers. */
Quote Economy::Evaluate(std::int32_t Who, std::int32_t OfferIndex, bool bToBuy)
{
	const SharedPayment& Pot = Shared[std::size_t(OfferIndex)];
	const Rules::Offer& O = R.Offers[std::size_t(OfferIndex)];
	Quote Q;
	const Points Price = R.Price(Live, Who, OfferIndex);
	Q.Price = std::max<Points>(Price, 0);
	Q.Remaining = std::max<Points>(Q.Price - Pot.Paid(), 0);
	const double ReadyAt = std::max(TeamReadyAt[std::size_t(OfferIndex)], Players[std::size_t(Who)].OfferReadyAt[std::size_t(OfferIndex)]);
	Q.ReadyAt = ReadyAt > Clock ? ReadyAt : 0;
	Q.Why = R.Allows(Live, Who, OfferIndex);
	if (Q.Why != Refusal::None)
	{
		return Q;
	}
	if (Price < 0 || Q.ReadyAt > 0)
	{
		Q.Why = Price < 0 ? Refusal::PriceInvalid : Refusal::CoolingDown;
		return Q;
	}
	if (O.Box >= 0 && Boxes[std::size_t(O.Box)].Phase != BoxPhase::Ready)
	{
		Q.Why = Boxes[std::size_t(O.Box)].Phase == BoxPhase::Rolled ? Refusal::BoxBusy : Refusal::BoxMoving;
		return Q;
	}
	Payers.assign(1, Who);
	for (const SharedPayment::Part& P : Pot.Parts)
	{
		if (P.Player != Who)
		{
			Payers.push_back(P.Player);
		}
	}
	// A quote is asked for far more often than a purchase, and a single effect can be judged without trying it.
	const bool bTry = bToBuy || O.Effects.size() != 1;
	if (bTry)
	{
		Scratch = Live;
		ScratchEvents.clear();
	}
	Q.Why = bTry ? R.Apply(Scratch, Payers, OfferIndex, Clock, ScratchEvents) : R.Blocks(Live, Payers, O.Effects.front());
	if (Q.Why == Refusal::None && O.Box >= 0 &&
		R.BoxWeights(bTry ? Scratch : Live, Who, O.Box, Players[std::size_t(Who)].Dry[std::size_t(O.Box)], Weights) == 0)
	{
		Q.Why = Refusal::BoxEmpty;
	}
	return Q;
}

Quote Economy::GetQuote(std::int32_t Who, std::int32_t OfferIndex, double Now)
{
	Advance(Now);
	Quote Q;
	if (!IsActive(Who) || !IsIndex(R.Offers, OfferIndex))
	{
		Q.Why = IsActive(Who) ? Refusal::UnknownOffer : Refusal::UnknownPlayer;
		return Q;
	}
	Q = Evaluate(Who, OfferIndex, false);
	const Points Needed = R.Source().Offers[std::size_t(OfferIndex)].bShared ? std::min<Points>(Q.Remaining, 1) : Q.Remaining;
	if (Q.Why == Refusal::None && Money.Balance(Who) < Needed)
	{
		Q.Why = Refusal::NotEnoughPoints;
	}
	return Q;
}

Outcome Economy::Purchase(std::int32_t Who, std::int32_t OfferIndex, Points Offered, std::uint32_t Request, double Now)
{
	Advance(Now);
	if (!IsIndex(R.Offers, OfferIndex) || Offered < 0 || Offered > HighestPoints)
	{
		Outcome Result;
		Result.Why = IsIndex(R.Offers, OfferIndex) ? Refusal::BadRequest : Refusal::UnknownOffer;
		return Result;
	}
	return Once(Who, Request, ContentOf(1, OfferIndex, Offered), [&] { return Buy(Who, OfferIndex, Offered, Request); });
}

Outcome Economy::Refuse(std::int32_t Who, std::uint32_t Request, Refusal Why)
{
	const auto Answer = [Why] { Outcome Result; Result.Why = Why; return Result; };
	return IsRepeat(Who, Request) ? Answer() : Once(Who, Request, 0, Answer);
}

Outcome Economy::Buy(std::int32_t Who, std::int32_t OfferIndex, Points Offered, std::uint32_t Request)
{
	const OfferDef& O = R.Source().Offers[std::size_t(OfferIndex)];
	const std::int32_t Box = R.Offers[std::size_t(OfferIndex)].Box;
	SharedPayment& Pot = Shared[std::size_t(OfferIndex)];
	const Quote Q = Evaluate(Who, OfferIndex, true);
	Outcome Result;
	Result.Why = Q.Why;
	Result.Price = Q.Price;
	if (Q.Why != Refusal::None)
	{
		return Result;
	}
	if (!O.bShared && Offered > 0 && Q.Price > Offered)
	{
		Result.Why = Refusal::PriceChanged;
		return Result;
	}
	const Points Owed = O.bShared && Offered > 0 ? std::min(Offered, Q.Remaining) : Q.Remaining;
	if (Owed > Money.Balance(Who))
	{
		Result.Why = Refusal::NotEnoughPoints;
		return Result;
	}
	Cause For{Reason::Purchase, OfferSource[std::size_t(OfferIndex)], Request, Clock};
	if (Owed < Q.Remaining)
	{
		For.Why = Reason::Contribution;
		Money.Hold(Who, Owed, For);
		const auto Mine = std::find_if(Pot.Parts.begin(), Pot.Parts.end(), [Who](const SharedPayment::Part& P) { return P.Player == Who; });
		if (Mine == Pot.Parts.end())
		{
			Pot.Parts.push_back({Who, Owed});
		}
		else
		{
			Mine->Paid += Owed;
		}
		Tell({EventKind::SharedPaid, Who, OfferIndex, std::int32_t(Owed)});
		++Changes;
		Result.Paid = Owed;
		return Result;
	}
	if (Box >= 0 && MoveBox(Box))
	{
		Money.Refund(Money.Debit(Who, Owed, For), Owed, Clock);
		Result.bBoxLeft = true;
		return Result;
	}

	// The price can have fallen below what was paid. The last to pay get the difference back.
	Points TooMuch = Pot.Paid() + Owed - Q.Price;
	for (auto P = Pot.Parts.rbegin(); P != Pot.Parts.rend() && TooMuch > 0; ++P)
	{
		const Points Back = std::min(P->Paid, TooMuch);
		Money.Release(P->Player, Back, {Reason::Withdrawal, For.Source, Request, Clock});
		Tell({EventKind::SharedReturned, P->Player, OfferIndex, std::int32_t(Back)});
		P->Paid -= Back;
		TooMuch -= Back;
	}
	for (const SharedPayment::Part& P : Pot.Parts)
	{
		Money.SpendHeld(P.Player, P.Paid, For);
	}
	Result.Purchase = Money.Debit(Who, Owed, For);
	Result.Paid = Owed;
	Pot = {};
	for (const std::int32_t N : Payers)
	{
		Players[std::size_t(N)].OfferReadyAt[std::size_t(OfferIndex)] = Clock + O.PlayerCooldown;
	}
	TeamReadyAt[std::size_t(OfferIndex)] = Clock + O.TeamCooldown;
	Tell({EventKind::OfferBought, Who, OfferIndex, std::int32_t(Q.Price)});
	Commit();
	if (Box >= 0)
	{
		Result.BoxItem = Roll(Who, Box);
	}
	ReturnUnsellable();
	return Result;
}

Outcome Economy::Withdraw(std::int32_t Who, std::int32_t OfferIndex, std::uint32_t Request, double Now)
{
	Advance(Now);
	return Once(Who, Request, ContentOf(2, OfferIndex, 0), [&]
	{
		Outcome Result;
		if (!IsIndex(Shared, OfferIndex))
		{
			Result.Why = Refusal::UnknownOffer;
			return Result;
		}
		const Points Before = Money.Balance(Who);
		ReturnPart(OfferIndex, Who);
		Result.Paid = Money.Balance(Who) - Before;
		Result.Why = Result.Paid == 0 ? Refusal::NothingPaid : Refusal::None;
		return Result;
	});
}

void Economy::ReturnPart(std::int32_t OfferIndex, std::int32_t Who)
{
	std::vector<SharedPayment::Part>& Parts = Shared[std::size_t(OfferIndex)].Parts;
	const auto Mine = std::find_if(Parts.begin(), Parts.end(), [Who](const SharedPayment::Part& P) { return P.Player == Who; });
	if (Mine != Parts.end())
	{
		Money.Release(Who, Mine->Paid, {Reason::Withdrawal, OfferSource[std::size_t(OfferIndex)], 0, Clock});
		Tell({EventKind::SharedReturned, Who, OfferIndex, std::int32_t(Mine->Paid)});
		Parts.erase(Mine);
		++Changes;
	}
}

void Economy::ReturnParts(std::int32_t OfferIndex)
{
	while (!Shared[std::size_t(OfferIndex)].Parts.empty())
	{
		ReturnPart(OfferIndex, Shared[std::size_t(OfferIndex)].Parts.front().Player);
	}
}

void Economy::ReturnShared(std::int32_t OfferIndex, double Now)
{
	Advance(Now);
	if (IsIndex(Shared, OfferIndex))
	{
		ReturnParts(OfferIndex);
	}
}

/** Whatever happens can make a shared offer pointless. Then everyone gets their part back at once. */
void Economy::ReturnUnsellable()
{
	for (std::int32_t N = 0; N < std::int32_t(Shared.size()); ++N)
	{
		if (Shared[std::size_t(N)].Parts.empty())
		{
			continue;
		}
		const Refusal Why = Evaluate(Shared[std::size_t(N)].Parts.front().Player, N, false).Why;
		if (Why == Refusal::SoldOut || Why == Refusal::TeamLimit || Why == Refusal::AlreadyOpen || Why == Refusal::NothingToGain || Why == Refusal::AlreadyOwned)
		{
			ReturnParts(N);
		}
	}
}

// ---------------------------------------------------------------- the box

double Economy::MoveChance(std::int32_t BoxIndex) const
{
	const BoxDef& Def = R.Source().Boxes[std::size_t(BoxIndex)];
	const BoxState& B = Boxes[std::size_t(BoxIndex)];
	const std::vector<std::int32_t>& Zones = R.Boxes[std::size_t(BoxIndex)].PlaceZones;
	bool bCanMove = false;
	for (std::size_t N = 0; N < Zones.size(); ++N)
	{
		bCanMove |= std::int32_t(N) != B.Place && (Zones[N] < 0 || Live.Reached[std::size_t(Zones[N])]);
	}
	return bCanMove && B.RollsHere >= Def.MoveAfter ? double(std::llround(Def.MoveChance * double(MoveScale))) / double(MoveScale) : 0;
}

bool Economy::MoveBox(std::int32_t BoxIndex)
{
	const double Chance = MoveChance(BoxIndex);
	if (Chance <= 0 || Dice.Below(MoveScale) >= std::uint64_t(std::llround(Chance * double(MoveScale))))
	{
		return false;
	}
	BoxState& B = Boxes[std::size_t(BoxIndex)];
	const std::vector<std::int32_t>& Zones = R.Boxes[std::size_t(BoxIndex)].PlaceZones;
	std::vector<std::int32_t> Choices;
	for (std::int32_t N = 0; N < std::int32_t(Zones.size()); ++N)
	{
		if (N != B.Place && (Zones[std::size_t(N)] < 0 || Live.Reached[std::size_t(Zones[std::size_t(N)])]))
		{
			Choices.push_back(N);
		}
	}
	B.Phase = BoxPhase::Moving;
	B.NextPlace = Choices[std::size_t(Dice.Below(Choices.size()))];
	B.EndsAt = Clock + R.Source().Boxes[std::size_t(BoxIndex)].MoveSeconds;
	Tell({EventKind::BoxLeaving, -1, BoxIndex, B.NextPlace});
	++Changes;
	return true;
}

/** The caller made sure that something can be rolled. */
std::int32_t Economy::Roll(std::int32_t Who, std::int32_t BoxIndex)
{
	const BoxDef& Def = R.Source().Boxes[std::size_t(BoxIndex)];
	const std::vector<std::int32_t>& Items = R.Boxes[std::size_t(BoxIndex)].Items;
	std::int32_t& Dry = Players[std::size_t(Who)].Dry[std::size_t(BoxIndex)];
	std::uint64_t Drawn = Dice.Below(R.BoxWeights(Live, Who, BoxIndex, Dry, Weights));
	std::size_t Picked = 0;
	while (Drawn >= Weights[Picked])
	{
		Drawn -= Weights[Picked++];
	}
	bool bRarePossible = false;
	for (std::size_t N = 0; N < Weights.size(); ++N)
	{
		bRarePossible |= Def.Entries[N].bRare && Weights[N] > 0;
	}
	// Rolls that could not give a rare item are not bad luck.
	Dry = Def.Entries[Picked].bRare ? 0 : Dry + (bRarePossible ? 1 : 0);

	BoxState& B = Boxes[std::size_t(BoxIndex)];
	B.Phase = BoxPhase::Rolled;
	B.Item = Items[Picked];
	B.Owner = Who;
	B.TakeFrom = Clock + Def.SpinSeconds;
	B.TeamFrom = B.TakeFrom + Def.OwnerSeconds;
	B.EndsAt = B.TeamFrom + Def.TeamSeconds;
	++B.RollsHere;
	++Live.Buyers[std::size_t(Who)].Items[std::size_t(B.Item)].Reserved;
	Tell({EventKind::BoxRolled, Who, BoxIndex, B.Item});
	return B.Item;
}

Outcome Economy::PickUp(std::int32_t Who, std::int32_t BoxIndex, std::uint32_t Request, double Now)
{
	Advance(Now);
	return Once(Who, Request, ContentOf(3, BoxIndex, 0), [&]
	{
		Outcome Result;
		if (!IsIndex(Boxes, BoxIndex) || Boxes[std::size_t(BoxIndex)].Phase != BoxPhase::Rolled)
		{
			Result.Why = Refusal::NothingThere;
			return Result;
		}
		BoxState& B = Boxes[std::size_t(BoxIndex)];
		Result.Why = Clock < B.TakeFrom ? Refusal::BoxNotReady : Who != B.Owner && Clock < B.TeamFrom ? Refusal::NotYours : Change([&]
		{
			--Scratch.Buyers[std::size_t(B.Owner)].Items[std::size_t(B.Item)].Reserved;
			return R.Give(Scratch, Who, B.Item, 1, ScratchEvents);
		});
		if (Result.Why == Refusal::None)
		{
			Result.BoxItem = B.Item;
			Tell({EventKind::BoxTaken, Who, BoxIndex, B.Item});
			B = {BoxPhase::Ready, B.Place, B.Place, -1, -1, B.RollsHere, 0, 0, 0};
			ReturnUnsellable();
		}
		return Result;
	});
}

BoxOdds Economy::GetOdds(std::int32_t Who, std::int32_t BoxIndex) const
{
	BoxOdds Odds;
	if (!IsActive(Who) || !IsIndex(Boxes, BoxIndex))
	{
		return Odds;
	}
	Odds.Total = R.BoxWeights(Live, Who, BoxIndex, Players[std::size_t(Who)].Dry[std::size_t(BoxIndex)], Weights);
	Odds.MoveChance = MoveChance(BoxIndex);
	for (std::size_t N = 0; N < Weights.size(); ++N)
	{
		const double Share = Odds.Total > 0 ? double(Weights[N]) / double(Odds.Total) : 0;
		Odds.Entries.push_back({R.Boxes[std::size_t(BoxIndex)].Items[N], Weights[N], Share * (1 - Odds.MoveChance)});
	}
	return Odds;
}

double Economy::RareShare(std::int32_t Who, std::int32_t BoxIndex) const
{
	if (!IsActive(Who) || !IsIndex(Boxes, BoxIndex))
	{
		return 0;
	}
	// Rolls between two rare items: the sum over N of the chance that N rolls in a row were not rare.
	double Rolls = 0, NoneYet = 1;
	for (std::int32_t Dry = 0; Dry < 1'000'000 && NoneYet > 1e-12; ++Dry)
	{
		const std::uint64_t Total = R.BoxWeights(Live, Who, BoxIndex, Dry, Weights);
		std::uint64_t Rare = 0;
		for (std::size_t N = 0; N < Weights.size(); ++N)
		{
			Rare += R.Source().Boxes[std::size_t(BoxIndex)].Entries[N].bRare ? Weights[N] : 0;
		}
		if (Rare == 0)
		{
			return 0;
		}
		Rolls += NoneYet;
		NoneYet *= 1 - double(Rare) / double(Total);
	}
	return 1 / Rolls;
}

// ---------------------------------------------------------------- decisions of the game

Points Economy::GivePoints(std::int32_t Who, Points Amount, std::string_view Source, double Now)
{
	Advance(Now);
	const Points Given = IsActive(Who) ? Money.Credit(Who, Amount, {Reason::Granted, Money.Source(Source), 0, Clock}) : 0;
	Changes += Given > 0;
	return Given;
}

Points Economy::TakePoints(std::int32_t Who, Points Amount, std::string_view Source, double Now)
{
	Advance(Now);
	const Points Taken = IsActive(Who) ? std::min(Amount, Money.Balance(Who)) : 0;
	if (Taken <= 0)
	{
		return 0;
	}
	Money.Debit(Who, Taken, {Reason::Removed, Money.Source(Source), 0, Clock});
	++Changes;
	return Taken;
}

Points Economy::Refund(std::uint64_t Purchase, double Now)
{
	Advance(Now);
	const Transaction* Paid = Money.Find(Purchase);
	if (!Paid || Paid->Why != Reason::Purchase)
	{
		return 0;
	}
	// The parts of a shared purchase were spent just before the payment that completed it.
	const Transaction Final = *Paid;
	Points Sum = 0;
	for (std::uint64_t Id = Purchase; Id > 0; --Id)
	{
		const Transaction* T = Money.Find(Id);
		if (!T || (Id != Purchase && (T->Why != Reason::Purchase || T->HeldChange >= 0 || T->Source != Final.Source || T->Time != Final.Time || T->Request != Final.Request)))
		{
			break;
		}
		Sum += Money.Refund(Id, HighestPoints, Clock);
	}
	Changes += Sum > 0;
	return Sum;
}

Refusal Economy::GiveItem(std::int32_t Who, std::int32_t ItemIndex, std::int32_t Count, double Now)
{
	Advance(Now);
	if (!IsActive(Who) || !IsIndex(R.Items, ItemIndex) || Count <= 0 || Count > 1000)
	{
		return IsActive(Who) ? Refusal::BadRequest : Refusal::UnknownPlayer;
	}
	const Refusal Why = Change([&] { return R.Give(Scratch, Who, ItemIndex, Count, ScratchEvents); });
	ReturnUnsellable();
	return Why;
}

Refusal Economy::TakeItem(std::int32_t Who, std::int32_t ItemIndex, std::int32_t Count, double Now)
{
	Advance(Now);
	if (!IsActive(Who) || !IsIndex(R.Items, ItemIndex))
	{
		return IsActive(Who) ? Refusal::BadRequest : Refusal::UnknownPlayer;
	}
	const Refusal Why = Change([&] { return R.Take(Scratch, Who, ItemIndex, Count, ScratchEvents); });
	ReturnUnsellable();
	return Why;
}

bool Economy::SetHeld(std::int32_t Who, std::int32_t ItemIndex)
{
	if (!IsActive(Who) || !IsIndex(R.Items, ItemIndex) || Live.Buyers[std::size_t(Who)].Items[std::size_t(ItemIndex)].Count <= 0)
	{
		return false;
	}
	Changes += Live.Buyers[std::size_t(Who)].Held != ItemIndex;
	Live.Buyers[std::size_t(Who)].Held = ItemIndex;
	return true;
}

bool Economy::OpenDoor(std::int32_t DoorIndex, double Now)
{
	Advance(Now);
	const bool bOpened = IsIndex(R.Doors, DoorIndex) &&
		Change([&] { return R.OpenDoor(Scratch, DoorIndex, ScratchEvents) ? Refusal::None : Refusal::AlreadyOpen; }) == Refusal::None;
	ReturnUnsellable();
	return bOpened;
}

bool Economy::SetVariable(std::int32_t VariableIndex, double Value, double Now)
{
	Advance(Now);
	const bool bChanged = IsIndex(Live.Variables, VariableIndex) && std::isfinite(Value) &&
		Change([&] { return R.SetVariable(Scratch, VariableIndex, Value, 0, ScratchEvents) ? Refusal::None : Refusal::NothingToGain; }) == Refusal::None;
	ReturnUnsellable();
	return bChanged;
}

// ---------------------------------------------------------------- earning

std::int32_t Economy::FindRule(Trigger When, std::string_view Tag) const
{
	const std::vector<EarnDef>& All = R.Source().Earnings;
	const std::string Lowered = Lower(Tag);
	for (std::size_t N = 0; N < All.size(); ++N)
	{
		if (All[N].When == When && (All[N].Tag.empty() || All[N].Tag == Lowered))
		{
			return std::int32_t(N);
		}
	}
	return -1;
}

Points Economy::Pay(std::int32_t Who, std::int32_t Rule, TargetBook::Target* Target)
{
	if (!IsActive(Who) || !IsIndex(R.EarnAmounts, Rule))
	{
		return 0;
	}
	const std::size_t N = std::size_t(Rule);
	const EarnDef& Def = R.Source().Earnings[N];
	Player& P = Players[std::size_t(Who)];
	std::uint16_t* Paid = Target ? &Targets.HelperOf(*Target, Who).Paid[N] : nullptr;
	if (Clock < P.EarnReadyAt[N] || (Def.MostPerTarget > 0 && Paid && *Paid >= Def.MostPerTarget))
	{
		return 0;
	}
	const double Result = R.Evaluate(R.EarnAmounts[N], Live, Who);
	Points Amount = std::isfinite(Result) && Result > 0 ? Points(std::llround(std::min(Result, double(HighestPoints)))) : 0;
	if (Def.MostPointsPerRound > 0)
	{
		Amount = std::min(Amount, Def.MostPointsPerRound - P.EarnedThisRound[N]);
	}
	Amount = Money.Credit(Who, Amount, {Reason::Earned, EarnSource[N], 0, Clock});
	if (Amount > 0)
	{
		P.EarnedThisRound[N] += Amount;
		P.EarnReadyAt[N] = Clock + Def.MinSeconds;
		if (Paid && *Paid < 65535)
		{
			++*Paid;
		}
		Tell({EventKind::Earned, Who, Rule, std::int32_t(Amount)});
		++Changes;
	}
	return Amount;
}

Points Economy::ReportHit(std::int32_t Who, std::uint64_t Id, double Damage, std::string_view Tag, double Now)
{
	Advance(Now);
	if (!IsActive(Who) || Id == 0 || !std::isfinite(Damage) || Damage <= 0)
	{
		return 0;
	}
	TargetBook::Target& Target = Targets.Touch(Id);
	if (Target.bDead)
	{
		return 0;
	}
	Damage = std::min(Damage, 1e12);
	TargetBook::Helper& Helper = Targets.HelperOf(Target, Who);
	Helper.Damage += Damage;
	Helper.LastHit = Clock;
	Target.Damage += Damage;
	return Pay(Who, FindRule(Trigger::Hit, Tag), &Target);
}

Points Economy::ReportKill(std::int32_t Who, std::uint64_t Id, std::string_view Tag, double Now)
{
	Advance(Now);
	if (Id == 0)
	{
		return 0;
	}
	TargetBook::Target& Target = Targets.Touch(Id);
	if (Target.bDead)
	{
		return 0;
	}
	Target.bDead = true;
	const std::int32_t Assist = FindRule(Trigger::Assist, Tag);
	for (std::size_t N = 0; Assist >= 0 && N < Target.Helpers.size(); ++N)
	{
		const EarnDef& Def = R.Source().Earnings[std::size_t(Assist)];
		const TargetBook::Helper& H = Target.Helpers[N];
		if (H.Player != Who && H.Damage > 0 && H.Damage >= Def.AssistShare * Target.Damage && Clock - H.LastHit <= Def.AssistSeconds)
		{
			Pay(H.Player, Assist, &Target);
		}
	}
	return Pay(Who, FindRule(Trigger::Kill, Tag), &Target);
}

Points Economy::Earn(std::int32_t Who, std::int32_t Rule, std::uint64_t Id, double Now)
{
	Advance(Now);
	if (!IsActive(Who) || !IsIndex(R.EarnAmounts, Rule))
	{
		return 0;
	}
	return Pay(Who, Rule, Id != 0 ? &Targets.Touch(Id) : nullptr);
}
}
