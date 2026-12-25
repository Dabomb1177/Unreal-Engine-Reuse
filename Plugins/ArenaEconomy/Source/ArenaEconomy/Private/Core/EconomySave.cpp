#include "Core/Economy.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace reuse::arenaeconomy
{
namespace
{
constexpr std::uint32_t Magic = 0x4E434541; // "AECN"
constexpr std::uint32_t FormatVersion = 1;

std::uint64_t Digest(const std::uint8_t* Bytes, std::size_t Size)
{
	std::uint64_t Hash = 14695981039346656037ull;
	for (std::size_t N = 0; N < Size; ++N)
	{
		Hash = (Hash ^ Bytes[N]) * 1099511628211ull;
	}
	return Hash;
}

/** One description of the format serves both directions. */
class Writer
{
public:
	std::vector<std::uint8_t> Bytes;

	template <class T> void Number(T Value, int Size = sizeof(T))
	{
		for (int N = 0; N < Size; ++N)
		{
			Bytes.push_back(std::uint8_t(std::uint64_t(Value) >> (8 * N)));
		}
	}
	void operator()(const double& Value) { Number(std::bit_cast<std::uint64_t>(Value)); }
	template <class T> requires std::is_integral_v<T> void operator()(const T& Value) { Number(Value); }
	void operator()(const std::string& Text)
	{
		Number(std::uint16_t(Text.size()));
		Bytes.insert(Bytes.end(), Text.begin(), Text.end());
	}
	template <class T, class TEach> void List(const std::vector<T>& Things, TEach&& Each)
	{
		Number(std::uint32_t(Things.size()));
		for (const T& Thing : Things)
		{
			Each(Thing);
		}
	}
};

class Reader
{
public:
	Reader(const std::uint8_t* InBytes, std::size_t InSize) : Bytes(InBytes), Size(InSize) {}

	bool IsFinished() const { return bGood && At == Size; }

	std::uint64_t Number(std::size_t Count)
	{
		std::uint64_t Value = 0;
		bGood = bGood && Size - At >= Count;
		for (std::size_t N = 0; N < Count && bGood; ++N)
		{
			Value |= std::uint64_t(Bytes[At++]) << (8 * N);
		}
		return Value;
	}
	void operator()(double& Value) { Value = std::bit_cast<double>(Number(8)); }
	template <class T> requires std::is_integral_v<T> void operator()(T& Value) { Value = T(Number(sizeof(T))); }
	void operator()(std::string& Text)
	{
		const std::size_t Length = std::size_t(Number(2));
		bGood = bGood && Size - At >= Length;
		if (bGood)
		{
			Text.assign(reinterpret_cast<const char*>(Bytes + At), Length);
			At += Length;
		}
	}
	template <class T, class TEach> void List(std::vector<T>& Things, TEach&& Each)
	{
		// Every entry takes at least one byte, so a forged count cannot reserve more than the file holds.
		const std::size_t Count = std::size_t(Number(4));
		bGood = bGood && Count <= Size - At;
		for (std::size_t N = 0; N < Count && bGood; ++N)
		{
			Things.emplace_back();
			Each(Things.back());
		}
	}

private:
	const std::uint8_t* Bytes;
	std::size_t Size;
	std::size_t At = 0;
	bool bGood = true;
};

template <class TArchive, class TSaved> void Transfer(TArchive& A, TSaved& S)
{
	const auto Named = [&A](auto& N) { A(N.Name); A(N.Value); };
	const auto Timed = [&A](auto& T) { A(T.Name); A(T.Value); A(T.Left); };
	A(S.Round);
	A(S.Dice);
	A.List(S.Variables, Timed);
	A.List(S.Doors, Named);
	A.List(S.Offers, [&A](auto& O) { A(O.Name); A(O.Bought); A(O.Sold); A(O.Cooldown); });
	A.List(S.Players, [&](auto& P)
	{
		A(P.Key);
		A(P.Balance);
		A(P.LastRequest);
		A(P.Held);
		A.List(P.Items, [&A](auto& I) { A(I.Name); A(I.Count); A(I.Level); A(I.Order); });
		A.List(P.Bought, Named);
		A.List(P.Earned, Named);
		A.List(P.Dry, Named);
		A.List(P.Cooldowns, Timed);
		A.List(P.EarnCooldowns, Timed);
	});
	A.List(S.Parts, [&A](auto& P) { A(P.Offer); A(P.Player); A(P.Paid); });
	A.List(S.Boxes, [&A](auto& B)
	{
		A(B.Name); A(B.Place); A(B.NextPlace); A(B.Item); A(B.Phase); A(B.Owner); A(B.RollsHere);
		A(B.TakeLeft); A(B.TeamLeft); A(B.EndLeft);
	});
}

/** Seconds from a file: never negative, never longer than anything a definition allows. */
double Seconds(double Left) { return std::isfinite(Left) ? std::clamp(Left, 0.0, 86400.0) : 0; }

std::int32_t Whole(std::int64_t Value, std::int64_t Highest) { return std::int32_t(std::clamp<std::int64_t>(Value, 0, Highest)); }
}

SavedMatch Economy::Collect() const
{
	const Definition& Def = R.Source();
	const auto Left = [this](double Until) { return std::max(Until - Clock, 0.0); };
	SavedMatch S;
	S.Round = Live.Round;
	S.Dice = Dice.State;
	S.Variables = Waiting.Variables;
	S.Doors = Waiting.Doors;
	S.Offers = Waiting.Offers;
	S.Boxes = Waiting.Boxes;
	std::for_each(S.Variables.begin(), S.Variables.end(), [&](SavedMatch::Timed& V) { V.Left = V.Left > 0 ? Left(V.Left) : -1; });
	std::for_each(S.Offers.begin(), S.Offers.end(), [&](SavedMatch::Offer& O) { O.Cooldown = Left(O.Cooldown); });
	for (std::size_t N = 0; N < Def.Variables.size(); ++N)
	{
		S.Variables.push_back({Def.Variables[N].Id, Live.Variables[N], Live.VariableUntil[N] > 0 ? Left(Live.VariableUntil[N]) : -1});
	}
	for (std::size_t N = 0; N < Def.Doors.size(); ++N)
	{
		S.Doors.push_back({Def.Doors[N].Id, Live.Open[N]});
	}
	for (std::size_t N = 0; N < Def.Offers.size(); ++N)
	{
		S.Offers.push_back({Def.Offers[N].Id, Live.TeamBought[N], Def.Offers[N].Stock - Live.Stock[N], Left(TeamReadyAt[N])});
		for (const SharedPayment::Part& P : Shared[N].Parts)
		{
			S.Parts.push_back({Def.Offers[N].Id, std::uint32_t(P.Player), P.Paid});
		}
	}
	const auto AddNamed = [](std::vector<SavedMatch::Named>& To, const std::string& Name, std::int64_t Value)
	{
		if (Value != 0)
		{
			To.push_back({Name, Value});
		}
	};
	const auto AddTimed = [&Left](std::vector<SavedMatch::Timed>& To, const std::string& Name, double Until)
	{
		if (Left(Until) > 0)
		{
			To.push_back({Name, 0, Left(Until)});
		}
	};
	for (std::size_t Who = 0; Who < Players.size(); ++Who)
	{
		const Player& P = Players[Who];
		const Buyer& B = Live.Buyers[Who];
		SavedMatch::Player& Out = S.Players.emplace_back();
		if (P.Key.empty())
		{
			continue;
		}
		Out.Key = P.Key;
		Out.Balance = Money.Balance(std::int32_t(Who));
		Out.LastRequest = P.LastRequest;
		Out.Held = B.Held >= 0 ? Def.Items[std::size_t(B.Held)].Id : P.Waiting.Held;
		Out.Items = P.Waiting.Items;
		Out.Bought = P.Waiting.Bought;
		Out.Earned = P.Waiting.Earned;
		Out.Dry = P.Waiting.Dry;
		for (const SavedMatch::Timed& C : P.Waiting.Cooldowns)
		{
			AddTimed(Out.Cooldowns, C.Name, C.Left);
		}
		for (const SavedMatch::Timed& C : P.Waiting.EarnCooldowns)
		{
			AddTimed(Out.EarnCooldowns, C.Name, C.Left);
		}
		for (std::size_t N = 0; N < Def.Items.size(); ++N)
		{
			if (B.Items[N].Count > 0)
			{
				Out.Items.push_back({Def.Items[N].Id, B.Items[N].Count, B.Items[N].Level, B.Items[N].Order});
			}
		}
		for (std::size_t N = 0; N < Def.Offers.size(); ++N)
		{
			AddNamed(Out.Bought, Def.Offers[N].Id, B.Bought[N]);
			AddTimed(Out.Cooldowns, Def.Offers[N].Id, P.OfferReadyAt[N]);
		}
		for (std::size_t N = 0; N < Def.Earnings.size(); ++N)
		{
			AddNamed(Out.Earned, Def.Earnings[N].Id, P.EarnedThisRound[N]);
			AddTimed(Out.EarnCooldowns, Def.Earnings[N].Id, P.EarnReadyAt[N]);
		}
		for (std::size_t N = 0; N < Def.Boxes.size(); ++N)
		{
			AddNamed(Out.Dry, Def.Boxes[N].Id, P.Dry[N]);
		}
	}
	for (std::size_t N = 0; N < Def.Boxes.size(); ++N)
	{
		const BoxState& B = Boxes[N];
		const std::vector<BoxPlaceDef>& Places = Def.Boxes[N].Places;
		S.Boxes.push_back({Def.Boxes[N].Id, Places[std::size_t(B.Place)].Id, Places[std::size_t(B.NextPlace)].Id,
			B.Item >= 0 ? Def.Items[std::size_t(B.Item)].Id : std::string(), std::uint8_t(B.Phase), std::uint32_t(std::max(B.Owner, 0)),
			B.RollsHere, Left(B.TakeFrom), Left(B.TeamFrom), Left(B.EndsAt)});
	}
	return S;
}

/** Everything whose size depends on the definition, empty. */
void Economy::PrepareTables()
{
	const std::vector<Buyer> Before = std::move(Live.Buyers);
	Live = R.Start();
	Boxes.assign(R.Boxes.size(), {});
	Shared.assign(R.Offers.size(), {});
	TeamReadyAt.assign(R.Offers.size(), 0);
	const std::vector<std::int32_t> RulesBefore = std::move(EarnSource);
	OfferSource.clear();
	EarnSource.clear();
	for (const OfferDef& O : R.Source().Offers)
	{
		OfferSource.push_back(Money.Source(O.Id));
	}
	for (const EarnDef& E : R.Source().Earnings)
	{
		EarnSource.push_back(Money.Source(E.Id));
	}
	Live.Buyers.assign(Players.size(), R.NewBuyer());
	for (std::size_t Who = 0; Who < Players.size(); ++Who)
	{
		Live.Buyers[Who].bActive = Who < Before.size() && Before[Who].bActive;
		Live.Players += Live.Buyers[Who].bActive;
	}
	const std::size_t Remembered = std::size_t(R.Source().Settings.RememberedTargets);
	if (EarnSource != RulesBefore || Targets.Capacity() != Remembered)
	{
		Targets.Reset(Remembered, R.EarnAmounts.size());
	}
	Money.SetMostPoints(R.Source().Settings.MostPoints);
}

/** Values are clamped to what the definition allows: a file is not to be trusted. */
void Economy::Install(const SavedMatch& From, bool bSameMatch, std::vector<std::string>& Notes)
{
	const Definition& Def = R.Source();
	Waiting = {};
	/** Keeps what belongs to an unknown name for later. The caller turns its seconds into a time. */
	const auto Claim = [](std::int32_t Index, const auto& Thing, auto& Unknown)
	{
		if (Index < 0)
		{
			Unknown.push_back(Thing);
		}
		return Index;
	};
	const auto Locate = [&](const char* Kind, std::int32_t Index, const auto& Thing, auto& Unknown)
	{
		if (Index < 0)
		{
			Notes.push_back(std::string(Kind) + " '" + Thing.Name + "' is not defined, so what was saved about it waits until it is");
		}
		return Claim(Index, Thing, Unknown);
	};
	Events Ignored;
	PrepareTables();
	Dice.State = From.Dice;
	Live.Round = std::max(From.Round, 1);
	for (const SavedMatch::Timed& V : From.Variables)
	{
		const double Until = V.Left >= 0 ? Clock + std::max(Seconds(V.Left), 1e-3) : 0;
		if (const std::int32_t N = Locate("variable", R.Find(Reading::Variable, V.Name), V, Waiting.Variables); N >= 0)
		{
			R.SetVariable(Live, N, V.Value, Until, Ignored);
		}
		else
		{
			Waiting.Variables.back().Left = Until;
		}
	}
	for (const SavedMatch::Named& D : From.Doors)
	{
		if (const std::int32_t N = D.Value ? Locate("door", R.Find(Reading::Open, D.Name), D, Waiting.Doors) : -1; N >= 0)
		{
			R.OpenDoor(Live, N, Ignored);
		}
	}
	for (const SavedMatch::Offer& O : From.Offers)
	{
		if (O.Bought == 0 && O.Sold == 0 && O.Cooldown <= 0)
		{
			continue;
		}
		if (const std::int32_t N = Locate("offer", R.Find(Reading::Bought, O.Name), O, Waiting.Offers); N >= 0)
		{
			Live.TeamBought[std::size_t(N)] = Whole(O.Bought, 1'000'000'000);
			// Not the stock that was left, so that a larger stock can be sold and a smaller one is gone.
			Live.Stock[std::size_t(N)] = Def.Offers[std::size_t(N)].Stock - Whole(O.Sold, 1'000'000'000);
			TeamReadyAt[std::size_t(N)] = Clock + Seconds(O.Cooldown);
		}
		else
		{
			Waiting.Offers.back().Cooldown = Clock + Seconds(O.Cooldown);
		}
	}

	std::vector<std::int32_t> SlotOf;
	if (!bSameMatch)
	{
		for (std::int32_t N = 0; N < std::int32_t(Players.size()); ++N)
		{
			const std::string Key = Players[std::size_t(N)].Key;
			const bool bActive = Live.Buyers[std::size_t(N)].bActive;
			const std::uint32_t Last = Players[std::size_t(N)].LastRequest;
			const std::array<Answered, RememberedRequests> Answers = Players[std::size_t(N)].Answers;
			Reset(N);
			if (Key.empty())
			{
				continue;
			}
			Players[std::size_t(N)].Key = Key;
			// Their connection goes on, so requests that are still on the way must be recognized.
			Players[std::size_t(N)].LastRequest = Last;
			Players[std::size_t(N)].Answers = Answers;
			Live.Buyers[std::size_t(N)].bActive = bActive;
			Money.Set(N, Def.Settings.StartingPoints, 0, {Reason::Restored, -1, 0, Clock});
		}
	}
	for (std::size_t Index = 0; Index < From.Players.size(); ++Index)
	{
		const SavedMatch::Player& In = From.Players[Index];
		if (In.Key.empty()) // forgotten, so nothing of it may come back
		{
			SlotOf.push_back(bSameMatch ? std::int32_t(Index) : -1);
			continue;
		}
		std::int32_t Who = bSameMatch ? std::int32_t(Index) : -1;
		for (std::size_t N = 0; N < Players.size() && !bSameMatch; ++N)
		{
			Who = Players[N].Key == In.Key ? std::int32_t(N) : Who;
		}
		if (Who < 0)
		{
			Who = NewSlot();
			if (Who < 0)
			{
				Notes.push_back("no room for player '" + In.Key + "'");
				SlotOf.push_back(-1);
				continue;
			}
			std::replace(SlotOf.begin(), SlotOf.end(), Who, -1); // more saved players than fit: the first ones lose
			Reset(Who);
			Players[std::size_t(Who)].Key = In.Key;
			Players[std::size_t(Who)].LastRequest = In.LastRequest;
		}
		SlotOf.push_back(Who);
		Player& P = Players[std::size_t(Who)];
		P.LeftAt = bSameMatch ? P.LeftAt : Clock;
		P.Waiting = {};
		Buyer& B = Live.Buyers[std::size_t(Who)];
		P.OfferReadyAt.assign(R.Offers.size(), 0);
		P.EarnedThisRound.assign(R.EarnAmounts.size(), 0);
		P.EarnReadyAt.assign(R.EarnAmounts.size(), 0);
		P.Dry.assign(R.Boxes.size(), 0);
		std::fill(B.Items.begin(), B.Items.end(), Holding()); // whatever new players get was theirs before
		for (const SavedMatch::Item& I : In.Items)
		{
			if (const std::int32_t N = Locate("item", R.Find(Reading::Owned, I.Name), I, P.Waiting.Items); N >= 0 && I.Count > 0)
			{
				B.Items[std::size_t(N)] = {Whole(I.Count, R.Items[std::size_t(N)].Most),
					std::max(Whole(I.Level, Def.Items[std::size_t(N)].HighestLevel), 1), 0, I.Order};
				Live.LastOrder = std::max(Live.LastOrder, I.Order);
			}
		}
		const std::int32_t Held = R.Find(Reading::Owned, In.Held);
		B.Held = Held >= 0 && B.Items[std::size_t(Held)].Count > 0 ? Held : -1;
		P.Waiting.Held = Held < 0 ? In.Held : std::string();
		R.Refit(B, Who, Ignored);
		for (const SavedMatch::Named& O : In.Bought)
		{
			if (const std::int32_t N = Claim(R.Find(Reading::Bought, O.Name), O, P.Waiting.Bought); N >= 0)
			{
				B.Bought[std::size_t(N)] = Whole(O.Value, 1'000'000'000);
			}
		}
		for (const SavedMatch::Named& E : In.Earned)
		{
			if (const std::int32_t N = Claim(R.FindEarning(E.Name), E, P.Waiting.Earned); N >= 0)
			{
				P.EarnedThisRound[std::size_t(N)] = Whole(E.Value, HighestPoints);
			}
		}
		for (const SavedMatch::Named& D : In.Dry)
		{
			if (const std::int32_t N = Claim(R.FindBox(D.Name), D, P.Waiting.Dry); N >= 0)
			{
				P.Dry[std::size_t(N)] = Whole(D.Value, 1'000'000);
			}
		}
		const auto Cool = [&](std::int32_t Which, const SavedMatch::Timed& What, std::vector<double>& ReadyAt, std::vector<SavedMatch::Timed>& Unknown)
		{
			double& Until = Claim(Which, What, Unknown) >= 0 ? ReadyAt[std::size_t(Which)] : Unknown.back().Left;
			Until = Clock + Seconds(What.Left);
		};
		for (const SavedMatch::Timed& O : In.Cooldowns)
		{
			Cool(R.Find(Reading::Bought, O.Name), O, P.OfferReadyAt, P.Waiting.Cooldowns);
		}
		for (const SavedMatch::Timed& E : In.EarnCooldowns)
		{
			Cool(R.FindEarning(E.Name), E, P.EarnReadyAt, P.Waiting.EarnCooldowns);
		}
		if (!bSameMatch)
		{
			Money.Set(Who, std::min(std::max<Points>(In.Balance, 0), Def.Settings.MostPoints), 0, {Reason::Restored, -1, 0, Clock});
		}
	}

	for (const SavedMatch::Part& Part : From.Parts)
	{
		const std::int32_t Who = Part.Player < SlotOf.size() ? SlotOf[Part.Player] : -1;
		const std::int32_t N = R.Find(Reading::Bought, Part.Offer);
		if (Who < 0 || Part.Paid <= 0 || Part.Paid > HighestPoints)
		{
			continue;
		}
		if (N < 0)
		{
			Notes.push_back("offer '" + Part.Offer + "' is not defined, so what was paid towards it was returned");
		}
		// A saved player is not connected, so their part goes back to them like when anyone leaves.
		const bool bKeep = N >= 0 && Def.Offers[std::size_t(N)].bShared && IsActive(Who);
		if (!bSameMatch)
		{
			Money.Credit(Who, Part.Paid, {Reason::Restored, -1, 0, Clock});
		}
		else if (!bKeep)
		{
			Money.Release(Who, Part.Paid, {Reason::Withdrawal, Money.Source(Part.Offer), 0, Clock});
		}
		if (bKeep && (bSameMatch || Money.Hold(Who, Part.Paid, {Reason::Contribution, OfferSource[std::size_t(N)], 0, Clock})))
		{
			Shared[std::size_t(N)].Parts.push_back({Who, Part.Paid});
		}
	}

	for (const SavedMatch::Box& In : From.Boxes)
	{
		const std::int32_t N = Locate("box", R.FindBox(In.Name), In, Waiting.Boxes);
		if (N < 0)
		{
			// Only where it is. An item nobody can take, or a move nobody sees, is over by the time it is known.
			const bool bMoving = In.Phase == std::uint8_t(BoxPhase::Moving);
			Waiting.Boxes.back() = {In.Name, bMoving ? In.NextPlace : In.Place, "", "", 0, 0, bMoving ? 0 : In.RollsHere, 0, 0, 0};
			continue;
		}
		BoxState& B = Boxes[std::size_t(N)];
		const std::vector<BoxPlaceDef>& Places = Def.Boxes[std::size_t(N)].Places;
		const auto PlaceOf = [&Places](const std::string& Name)
		{
			const auto Found = std::find_if(Places.begin(), Places.end(), [&Name](const BoxPlaceDef& P) { return P.Id == Name; });
			return Found == Places.end() ? 0 : std::int32_t(Found - Places.begin());
		};
		B.Place = B.NextPlace = PlaceOf(In.Place);
		B.RollsHere = Whole(In.RollsHere, 1'000'000'000);
		const std::int32_t Owner = In.Owner < SlotOf.size() ? SlotOf[In.Owner] : -1;
		const std::int32_t Item = R.Find(Reading::Owned, In.Item);
		if (In.Phase == std::uint8_t(BoxPhase::Moving))
		{
			B.Phase = BoxPhase::Moving;
			B.NextPlace = PlaceOf(In.NextPlace);
			B.EndsAt = Clock + Seconds(In.EndLeft);
		}
		else if (In.Phase == std::uint8_t(BoxPhase::Rolled) && Owner >= 0 && Item >= 0)
		{
			B.Phase = BoxPhase::Rolled;
			B.Item = Item;
			B.Owner = Owner;
			B.TakeFrom = Clock + Seconds(In.TakeLeft);
			B.TeamFrom = std::max(B.TakeFrom, IsActive(Owner) ? Clock + Seconds(In.TeamLeft) : B.TakeFrom);
			B.EndsAt = std::max(B.TeamFrom, Clock + Seconds(In.EndLeft));
			++Live.Buyers[std::size_t(Owner)].Items[std::size_t(Item)].Reserved;
		}
	}
	++Changes;
}

bool Economy::Configure(const Definition& New, std::vector<std::string>& Problems)
{
	Rules Compiled;
	if (!Compiled.Compile(New, Problems))
	{
		return false;
	}
	const SavedMatch Before = Collect();
	const bool bFirst = R.Items.empty() && R.Offers.empty() && Players.empty();
	Original = New;
	R = std::move(Compiled);
	std::vector<std::string> Notes;
	if (bFirst)
	{
		PrepareTables();
		++Changes;
	}
	else
	{
		Install(Before, true, Notes);
		ReturnUnsellable();
	}
	return true;
}

bool Economy::Extend(const Definition& More, std::vector<std::string>& Problems)
{
	Definition All = Original;
	const auto Append = [](auto& To, const auto& From) { To.insert(To.end(), From.begin(), From.end()); };
	Append(All.Variables, More.Variables);
	Append(All.Zones, More.Zones);
	Append(All.Doors, More.Doors);
	Append(All.Stats, More.Stats);
	Append(All.Slots, More.Slots);
	Append(All.Items, More.Items);
	Append(All.Offers, More.Offers);
	Append(All.Boxes, More.Boxes);
	Append(All.Earnings, More.Earnings);
	return Configure(All, Problems);
}

std::vector<std::uint8_t> Economy::Save() const
{
	Writer W;
	W(Magic);
	W(FormatVersion);
	const SavedMatch S = Collect();
	Transfer(W, S);
	W(Digest(W.Bytes.data(), W.Bytes.size()));
	return std::move(W.Bytes);
}

bool Economy::Restore(const std::vector<std::uint8_t>& Bytes, double Now, std::vector<std::string>& Notes)
{
	if (Bytes.size() < 16)
	{
		Notes.push_back("the save is empty or cut off");
		return false;
	}
	const std::size_t Body = Bytes.size() - 8;
	Reader Tail(Bytes.data() + Body, 8);
	Reader Data(Bytes.data(), Body);
	if (Data.Number(4) != Magic || Data.Number(4) != FormatVersion || Tail.Number(8) != Digest(Bytes.data(), Body))
	{
		Notes.push_back("the save is damaged or of another version");
		return false;
	}
	SavedMatch S;
	Transfer(Data, S);
	if (!Data.IsFinished())
	{
		Notes.push_back("the save is damaged");
		return false;
	}
	Advance(Now);
	Install(S, false, Notes);
	ReturnUnsellable();
	return true;
}
}
