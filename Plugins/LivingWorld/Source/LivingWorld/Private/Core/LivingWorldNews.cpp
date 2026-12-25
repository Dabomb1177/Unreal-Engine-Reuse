#include "Core/LivingWorldInternal.h"

namespace reuse::livingworld
{
namespace
{
constexpr size_t kMostRumours = 10;

/** How large this was for the place, around 1. Many small deeds then count as much as one large one. */
double ForceOf(EventKind Kind, i64 Amount, double Heads)
{
	switch (Kind)
	{
	case EventKind::Rebellion:
	case EventKind::Conquest:
	case EventKind::AssaultRepelled:
	case EventKind::RaidRepelled:
	case EventKind::RebellionCrushed:
	case EventKind::Plague:
	case EventKind::PlayerKilled:
		return std::clamp(double(Amount) / (0.05 * Heads + 4), 0.05, 2.0);
	case EventKind::Raid:
	case EventKind::Aid:
	case EventKind::TributePaid:
	case EventKind::PlayerGave:
	case EventKind::PlayerStole:
		return std::clamp(double(Amount) / (Heads + 20), 0.0, 2.0);
	case EventKind::PlayerSecured:
		return std::clamp(double(Amount) / 300, 0.0, 2.0);
	default:
		return 1;
	}
}
}

/** Writes an event into the chronicle, starts the rumour about it and sends word to those concerned. */
Id World::Record(EventKind Kind, i32 At, Actor By, Actor To, i64 Amount, Id Cause, Id Second, Id Person, bool Secret)
{
	const EventMeta& Meta = MetaOf(Kind);
	Event New;
	New.Self = S.NextId++;
	New.Hour = S.Now;
	New.Kind = Kind;
	New.Region = At;
	New.By = By;
	New.To = To;
	New.Person = Person;
	New.Amount = std::max<i64>(Amount, 0);
	Region* Place = At == kNone ? nullptr : &S.Regions[size_t(At)];
	const double Force = ForceOf(Kind, New.Amount, Place ? double(Place->People + Place->Soldiers) : 100);
	New.Force = i32(Force * 1000);
	New.Weight = Clamp1000(Meta.Weight * (0.5 + 0.5 * Force));
	New.Secret = Secret && By;
	for (const Id Because : {Cause, Second})
	{
		if (Because && Because != New.Causes[0] && FindEvent(Because))
		{
			New.Causes[New.Causes[0] ? 1 : 0] = Because;
		}
	}
	const i32 Doer = SideOf(S, By), Victim = SideOf(S, To);
	if (Doer != kNone)
	{
		New.HeardBy |= u64(1) << Doer;
	}
	S.Events.push_back(New);
	for (const i32 Concerned : {Victim, Meta.Mutual ? Doer : kNone})
	{
		if (Concerned != kNone && S.Factions[size_t(Concerned)].Alive)
		{
			const i32 Distance = Place ? std::max(0, TravelHours(At, S.Factions[size_t(Concerned)].Capital)) : 0;
			S.Couriers.push_back({New.Self, Concerned, S.Now + Distance / 2 + 1});
		}
	}
	if (Place && Meta.Weight >= 100)
	{
		AddRumour(*Place, {New.Self, New.Secret ? Suspect(At, New) : By, New.Amount, std::min(1000, 300 + New.Weight), 0, S.Day()});
	}
	return New.Self;
}

/** Whom people suspect when nobody saw it: most often whoever the rulers here like least. */
Actor World::Suspect(i32 At, const Event& What)
{
	if (Chance(0.35))
	{
		return What.By;
	}
	const i32 Judge = At == kNone ? kNone : S.Regions[size_t(At)].Owner;
	const i32 Victim = SideOf(S, What.To);
	i32 Worst = kNone, Least = 1 << 20;
	for (i32 F = 0; F < FactionCount(); ++F)
	{
		const i32 Liking = Attitude(Judge, F) + Between(0, 60);
		if (F != Judge && F != Victim && S.Factions[size_t(F)].Alive && Liking < Least)
		{
			Least = Liking;
			Worst = F;
		}
	}
	return Worst == kNone ? What.By : Actor::OfFaction(Worst);
}

void World::AddRumour(Region& Place, const Rumour& New)
{
	const i32 Listener = Place.Owner;
	const auto Known = std::find_if(Place.Rumours.begin(), Place.Rumours.end(), [&New](const Rumour& R) { return R.Event == New.Event; });
	if (Known != Place.Rumours.end())
	{
		if (New.Hops >= Known->Hops)
		{
			return;
		}
		*Known = New; // a more direct account
	}
	else if (Place.Rumours.size() < kMostRumours)
	{
		Place.Rumours.push_back(New);
	}
	else
	{
		Rumour& Weakest = *std::min_element(Place.Rumours.begin(), Place.Rumours.end(), [](const Rumour& L, const Rumour& R) { return L.Strength < R.Strength; });
		if (Weakest.Strength >= New.Strength)
		{
			return;
		}
		Weakest = New;
	}
	if (Listener != kNone && New.Hops > 0)
	{
		Hear(Listener, New.Event, New.Blamed, New.Amount);
	}
}

void World::SpreadRumours(i32 Index)
{
	Region& Here = S.Regions[size_t(Index)];
	for (Rumour& Story : Here.Rumours)
	{
		Story.Strength -= Between(6, 14);
	}
	std::erase_if(Here.Rumours, [](const Rumour& R) { return R.Strength <= 0; });
	for (size_t K = 0; K < Here.Rumours.size(); ++K)
	{
		if (Here.Rumours[K].Hops > 0 && Here.Rumours[K].HeardDay == S.Day())
		{
			continue; // one road a day, in whatever order the regions are visited
		}
		for (i32 L = LinkStart[size_t(Index)]; L < LinkStart[size_t(Index) + 1]; ++L)
		{
			const Rumour Story = Here.Rumours[K];
			if (Story.Strength < 150 || !Chance(0.35 * S.Tuning.RumourSpeed * Story.Strength / 1000 * std::min(1.0, 24.0 / LinkHours[size_t(L)])))
			{
				continue;
			}
			Rumour Next = Story;
			++Next.Hops;
			Next.HeardDay = S.Day();
			Next.Strength = Story.Strength * 9 / 10;
			Next.Amount = std::min(kMostGoods, i64(double(Story.Amount) * (1 + S.Tuning.RumourError * (0.35 * Unit() - 0.08)) + 0.5));
			if (const Event* What = FindEvent(Story.Event); What && MetaOf(What->Kind).Feeling < 0 && What->By && Chance(0.03 * S.Tuning.RumourError))
			{
				Next.Blamed = Suspect(Links[size_t(L)], *What);
			}
			AddRumour(S.Regions[size_t(Links[size_t(L)])], Next);
		}
	}
}

/** A faction learns of an event, blames who it is told to blame, and changes its mind about them. */
void World::Hear(i32 Who, Id What, Actor Blamed, i64 Amount)
{
	Event* Found = FindById(S.Events, What);
	if (!Found || !S.Factions[size_t(Who)].Alive)
	{
		return;
	}
	const bool bRight = Blamed == Found->By;
	const u64 Bit = u64(1) << Who;
	if (Found->HeardBy & Bit)
	{
		// A second account can put an earlier mistake right.
		for (size_t M = 0; bRight && M < S.Misbeliefs.size(); ++M)
		{
			if (S.Misbeliefs[M].Faction == Who && S.Misbeliefs[M].Event == What && Chance(0.2))
			{
				Reveal(i32(M));
				return;
			}
		}
		if (!MetaOf(Found->Kind).Mutual)
		{
			return;
		}
	}
	Found->HeardBy |= Bit;
	const Event Truth = *Found;
	const EventMeta& Meta = MetaOf(Truth.Kind);
	i32 Doer = SideOf(S, Blamed);
	const i32 Victim = SideOf(S, Truth.To);
	if (Meta.Mutual && Doer == Who)
	{
		Blamed = Truth.To;
		Doer = Victim;
	}
	if (!Blamed || Doer == Who)
	{
		return;
	}
	const double Told = Truth.Amount > 0 ? std::clamp(double(Amount) / double(Truth.Amount), 0.5, 2.0) : 1;
	const double Points = Meta.Feeling * Truth.Force / 1000.0 * Told;
	double Felt = 0;
	if (Victim == Who || Meta.Mutual)
	{
		Felt = Points;
	}
	else if (Victim != kNone)
	{
		Felt = Points * std::clamp(Attitude(Who, Victim) / 600.0, -0.4, 0.5);
	}
	else
	{
		Felt = Points * 0.15;
	}
	if (Truth.Kind == EventKind::TreatyBroken || Truth.Kind == EventKind::AllyAbandoned)
	{
		Felt -= Victim == Who ? 0 : 90; // nobody trusts an oath breaker
	}
	const i64 Effect = i64(Felt);
	if (Effect == 0)
	{
		return;
	}
	if (Person* Leader = PersonRef(S.Factions[size_t(Who)].Leader); Leader && Victim == Who && std::abs(Effect) >= 150)
	{
		Remember(*Leader, Blamed, i32(Effect), What);
	}
	if (!bRight && Truth.By && !Meta.Mutual && S.Misbeliefs.size() < 256)
	{
		S.Misbeliefs.push_back({Who, What, Blamed, Effect, S.Day()});
	}
	Feel(Who, Blamed, Effect, What);
}

/** The truth comes out: the wrongly blamed are forgiven and the right ones are not. */
void World::Reveal(i32 Which)
{
	const Misbelief Wrong = S.Misbeliefs[size_t(Which)];
	S.Misbeliefs.erase(S.Misbeliefs.begin() + Which);
	const Event* What = FindEvent(Wrong.Event);
	const Actor Truth = What ? What->By : Actor{};
	if (View* Seen = ViewOf(Wrong.Faction, Wrong.Blamed))
	{
		Seen->Deeds = std::clamp<i64>(Seen->Deeds - Wrong.Effect * 1000, -1'000'000, 1'000'000);
		if (Seen->Grievance == Wrong.Event)
		{
			Seen->Grievance = 0;
			Seen->GrievanceWeight = 0;
		}
		if (Seen->Favour == Wrong.Event)
		{
			Seen->Favour = 0;
			Seen->FavourWeight = 0;
		}
	}
	for (Person& P : S.People)
	{
		for (Memory& M : P.Memories)
		{
			if (P.Faction == Wrong.Faction && M.Event == Wrong.Event && M.About == Wrong.Blamed && Truth && Truth != Actor::OfPerson(P.Self))
			{
				M.About = Truth;
			}
		}
	}
	if (Truth)
	{
		Feel(Wrong.Faction, Truth, Wrong.Effect, Wrong.Event);
	}
}

void World::DeliverCouriers()
{
	for (size_t C = 0; C < S.Couriers.size(); ++C)
	{
		const Courier News = S.Couriers[C];
		if (News.ArriveHour <= S.Now)
		{
			if (const Event* What = FindEvent(News.Event))
			{
				const Event Truth = *What;
				Hear(News.Faction, News.Event, Truth.Secret ? Suspect(Truth.Region, Truth) : Truth.By, Truth.Amount);
			}
			S.Couriers[C].Event = 0;
		}
	}
	std::erase_if(S.Couriers, [](const Courier& C) { return C.Event == 0; });
}

/** Forgets what matters least. The causes of what stays are joined up again across the gaps. */
void World::PruneEvents()
{
	const size_t Keep = size_t(S.Tuning.MaxEvents) * 3 / 4, Total = S.Events.size();
	if (Total <= Keep)
	{
		return;
	}
	const auto IndexOf = [this](Id Wanted) -> size_t { return size_t(FindEvent(Wanted) - S.Events.data()); };
	std::vector<double> Score(Total);
	for (size_t E = 0; E < Total; ++E)
	{
		const double Age = double(S.Now - S.Events[E].Hour) / kHoursPerDay;
		Score[E] = Age < 10 ? 1e6 - Age : S.Events[E].Weight / (1 + Age / 300);
	}
	const auto Prefer = [&](Id Used, double Factor)
	{
		if (Used)
		{
			Score[IndexOf(Used)] *= Factor;
		}
	};
	for (const Faction& F : S.Factions)
	{
		Prefer(F.Origin, F.Alive ? 100 : 1);
		std::for_each(F.Views.begin(), F.Views.end(), [&](const View& V) { Prefer(V.Grievance, 1.5); Prefer(V.Favour, 1.2); });
		std::for_each(F.Pacts.begin(), F.Pacts.end(), [&](const Pact& P) { Prefer(P.Cause, 1.5); });
	}
	for (const Person& P : S.People)
	{
		std::for_each(P.Memories.begin(), P.Memories.end(), [&](const Memory& M) { Prefer(M.Event, 1.5); });
	}
	std::vector<size_t> Order(Total);
	for (size_t E = 0; E < Total; ++E)
	{
		Order[E] = E;
	}
	std::nth_element(Order.begin(), Order.begin() + std::ptrdiff_t(Keep), Order.end(),
		[&Score](size_t L, size_t R) { return Score[L] != Score[R] ? Score[L] > Score[R] : L > R; });
	std::vector<bool> Kept(Total);
	for (size_t K = 0; K < Keep; ++K)
	{
		Kept[Order[K]] = true;
	}
	// Causes are older than their effects, so one pass from the oldest finds what each lost event leads back to.
	std::vector<Id> Becomes(Total);
	for (size_t E = 0; E < Total; ++E)
	{
		Event& One = S.Events[E];
		std::array<Id, 2> Causes{};
		for (const Id Old : One.Causes)
		{
			const Id New = Old ? Becomes[IndexOf(Old)] : 0;
			if (New && New != Causes[0])
			{
				Causes[Causes[0] ? 1 : 0] = New;
			}
		}
		One.Causes = Causes;
		Becomes[E] = Kept[E] ? One.Self : Causes[0];
	}
	const auto Trace = [&](Id& Used) { Used = Used ? Becomes[IndexOf(Used)] : 0; };
	const auto Exact = [&](Id& Used) { Used = Used && Kept[IndexOf(Used)] ? Used : 0; };
	for (Region& R : S.Regions)
	{
		Trace(R.Woe);
		std::for_each(R.Rumours.begin(), R.Rumours.end(), [&](Rumour& T) { Exact(T.Event); });
		std::erase_if(R.Rumours, [](const Rumour& T) { return T.Event == 0; });
	}
	for (Faction& F : S.Factions)
	{
		Exact(F.Origin);
		std::for_each(F.Views.begin(), F.Views.end(), [&](View& V) { Exact(V.Grievance); Exact(V.Favour); });
		std::for_each(F.Pacts.begin(), F.Pacts.end(), [&](Pact& P) { Exact(P.Cause); });
	}
	for (Player& P : S.Players)
	{
		std::for_each(P.Views.begin(), P.Views.end(), [&](View& V) { Exact(V.Grievance); Exact(V.Favour); });
	}
	for (Person& P : S.People)
	{
		Exact(P.Death);
		std::for_each(P.Memories.begin(), P.Memories.end(), [&](Memory& M) { Exact(M.Event); });
	}
	std::for_each(S.Parties.begin(), S.Parties.end(), [&](Party& P) { Trace(P.Cause); });
	std::for_each(S.Battles.begin(), S.Battles.end(), [&](Battle& B) { Trace(B.Cause); });
	std::for_each(S.Couriers.begin(), S.Couriers.end(), [&](Courier& C) { Exact(C.Event); });
	std::erase_if(S.Couriers, [](const Courier& C) { return C.Event == 0; });
	std::for_each(S.Misbeliefs.begin(), S.Misbeliefs.end(), [&](Misbelief& M) { Exact(M.Event); });
	std::erase_if(S.Misbeliefs, [](const Misbelief& M) { return M.Event == 0; });
	size_t To = 0;
	for (size_t E = 0; E < Total; ++E)
	{
		if (Kept[E])
		{
			S.Events[To++] = S.Events[E];
		}
	}
	S.Events.resize(To);
}

/** The dead are forgotten once no event, rumour, memory or party names them. */
void World::PrunePeople()
{
	std::vector<Id> Named;
	const auto Name = [&Named](Actor Who)
	{
		if (Who.Kind == ActorKind::Person)
		{
			Named.push_back(Who.Ref);
		}
	};
	for (const Event& E : S.Events)
	{
		Name(E.By);
		Name(E.To);
		Named.push_back(E.Person);
	}
	for (const Region& R : S.Regions)
	{
		std::for_each(R.Rumours.begin(), R.Rumours.end(), [&](const Rumour& T) { Name(T.Blamed); });
	}
	std::for_each(S.Misbeliefs.begin(), S.Misbeliefs.end(), [&](const Misbelief& M) { Name(M.Blamed); });
	std::for_each(S.Parties.begin(), S.Parties.end(), [&](const Party& P) { Named.push_back(P.Commander); });
	std::for_each(S.Battles.begin(), S.Battles.end(), [&](const Battle& B) { Named.push_back(B.Commander); });
	std::for_each(S.Factions.begin(), S.Factions.end(), [&](const Faction& F) { Named.push_back(F.Leader); });
	for (const Person& P : S.People)
	{
		if (!P.Dead)
		{
			std::for_each(P.Memories.begin(), P.Memories.end(), [&](const Memory& M) { Name(M.About); });
			std::for_each(P.Bonds.begin(), P.Bonds.end(), [&](const Bond& B) { Named.push_back(B.Person); });
		}
	}
	std::sort(Named.begin(), Named.end());
	for (Person& P : S.People)
	{
		if (P.Dead)
		{
			P.Memories.clear();
			P.Bonds.clear();
		}
	}
	std::erase_if(S.People, [&Named](const Person& P) { return P.Dead && !std::binary_search(Named.begin(), Named.end(), P.Self); });
}
}
