#include "Core/LivingWorldInternal.h"

namespace reuse::livingworld
{
// ------------------------------------------------------------------ what factions know and feel

Pact& World::PactRef(i32 One, i32 Other) { return S.Factions[size_t(std::min(One, Other))].Pacts[size_t(std::max(One, Other))]; }
const Pact& World::PactRef(i32 One, i32 Other) const { return const_cast<World*>(this)->PactRef(One, Other); }

PactKind World::PactBetween(i32 One, i32 Other) const
{
	const i32 N = FactionCount();
	return One < 0 || Other < 0 || One >= N || Other >= N || One == Other ? PactKind::None : PactRef(One, Other).Kind;
}

/** Travellers carry what they saw when they left, so news from far away is old and vague. */
Belief World::Believes(i32 Who, i32 At) const
{
	if (Who < 0 || Who >= FactionCount() || At < 0 || At >= RegionCount())
	{
		return {};
	}
	const Region& Place = S.Regions[size_t(At)];
	const auto Tell = [](const Sighting& Then, double Error, i64 Age)
	{
		const auto About = [Error](i64 Number) { return i64(double(Number) * Error); };
		return Belief{Then.Owner, About(Then.Soldiers), About(Then.People), About(Then.Food), Then.Walls, Then.Hunger, Age};
	};
	if (Place.Owner == Who)
	{
		return Tell(LookAt(Place), 1, 0);
	}
	i32 Closest = 1 << 20;
	const i32* Row = Shortest.data() + At * RegionCount();
	for (i32 R = 0; R < RegionCount(); ++R)
	{
		Closest = S.Regions[size_t(R)].Owner == Who ? std::min(Closest, Row[R]) : Closest;
	}
	const i64 Newest = S.Day() / kSightingDays;
	const i64 Travel = Closest * 3 / 2 / kHoursPerDay + 1;
	const i64 Seen = std::max({(S.Day() - Travel) / kSightingDays, Newest - kSightings + 1, i64(0)});
	const i64 Age = S.Day() - Seen * kSightingDays;
	// The error belongs to the report, so asking twice gives the same answer.
	const double Vague = std::min(0.45, 0.04 + 0.02 * double(Age));
	const u64 Dice = Mix(u64(Seen) * 1000003 + u64(Who) * 8191 + u64(At) + 77);
	const double Error = 1 + Vague * (double(Dice % 2001) / 1000.0 - 1);
	return Tell(Place.Seen[size_t(Seen % kSightings)], Error, Age);
}

i32 World::Attitude(i32 Who, i32 Other) const
{
	if (Who < 0 || Other < 0 || Who >= FactionCount() || Other >= FactionCount() || Who == Other)
	{
		return 0;
	}
	const Faction& Me = S.Factions[size_t(Who)];
	const View& Seen = Me.Views[size_t(Other)];
	double Score = double(Seen.Deeds) / 1000;
	// Whoever holds much of the map is feared.
	Score -= 700 * S.Tuning.Resistance * std::max(0.0, double(Seen.SeenRegions) / RegionCount() - 0.28);
	switch (PactBetween(Who, Other))
	{
	case PactKind::Trade: Score += 60; break;
	case PactKind::Alliance: Score += 200; break;
	case PactKind::War: Score -= 300; break;
	default: break;
	}
	for (i32 Third = 0; Third < FactionCount(); ++Third)
	{
		if (Third != Who && Third != Other && PactBetween(Who, Third) == PactKind::War)
		{
			const PactKind Theirs = PactBetween(Other, Third);
			Score += Theirs == PactKind::War ? 120 : Theirs == PactKind::Alliance ? -120 : 0;
		}
	}
	if (const Person* Leader = FindPerson(Me.Leader))
	{
		for (const Memory& M : Leader->Memories)
		{
			Score += SideOf(S, M.About) == Other ? M.Feeling * 0.35 : 0;
		}
		if (const Faction& Them = S.Factions[size_t(Other)]; Them.Leader)
		{
			const auto Bond = std::find_if(Leader->Bonds.begin(), Leader->Bonds.end(), [&](const auto& B) { return B.Person == Them.Leader; });
			Score += Bond == Leader->Bonds.end() ? 0 : Bond->Kind == BondKind::Rival ? -150 : 150;
		}
	}
	return i32(std::clamp(Score, -1000.0, 1000.0));
}

i32 World::AttitudeToPlayer(i32 Who, i32 Player) const
{
	return Who < 0 || Player < 0 || Who >= FactionCount() || Player >= i32(S.Players.size())
		? 0
		: i32(S.Players[size_t(Player)].Views[size_t(Who)].Deeds / 1000);
}

View* World::ViewOf(i32 Who, Actor About)
{
	if (About.Kind == ActorKind::Player)
	{
		return &S.Players[size_t(About.Ref)].Views[size_t(Who)];
	}
	const i32 Side = SideOf(S, About);
	return Side == kNone || Side == Who ? nullptr : &S.Factions[size_t(Who)].Views[size_t(Side)];
}

void World::Feel(i32 Who, Actor About, i64 Points, Id Because)
{
	View* Seen = ViewOf(Who, About);
	if (!Seen || Points == 0)
	{
		return;
	}
	Seen->Deeds = std::clamp<i64>(Seen->Deeds + Points * 1000, -1'000'000, 1'000'000);
	const i64 Weight = std::min<i64>(std::abs(Points), 1000) * 1000;
	i64& Heaviest = Points < 0 ? Seen->GrievanceWeight : Seen->FavourWeight;
	if (Weight >= Heaviest)
	{
		Heaviest = Weight;
		(Points < 0 ? Seen->Grievance : Seen->Favour) = Because;
	}
	if (About.Kind == ActorKind::Player)
	{
		CheckStanding(Who, i32(About.Ref), Because);
	}
}

void World::CheckStanding(i32 Who, i32 Player, Id Cause)
{
	const i32 Opinion = AttitudeToPlayer(Who, Player);
	std::int8_t& Standing = S.Players[size_t(Player)].Standing[size_t(Who)];
	const std::int8_t Now = Opinion < -400 ? -1 : Opinion > 400 ? 1 : std::abs(Opinion) < 200 ? 0 : Standing;
	if (Now != Standing)
	{
		Standing = Now;
		if (Now != 0)
		{
			Record(Now < 0 ? EventKind::Outlawed : EventKind::Honoured, S.Factions[size_t(Who)].Capital, Actor::OfFaction(Who),
				Actor::OfPlayer(Player), std::abs(Opinion), Cause);
		}
	}
}

Traits World::NatureOf(i32 InFaction) const
{
	const Person* Leader = InFaction == kNone ? nullptr : FindPerson(S.Factions[size_t(InFaction)].Leader);
	return Leader ? Leader->Nature : Traits{};
}

/** Old deeds fade, and reports about everyone's strength are added up. */
void World::Survey(i32 Index)
{
	Faction& Me = S.Factions[size_t(Index)];
	const double Fade = 1 - 0.006 * S.Tuning.CouncilDays;
	const auto Forget = [Fade](View& V)
	{
		V.Deeds = i64(double(V.Deeds) * Fade);
		V.GrievanceWeight = i64(double(V.GrievanceWeight) * Fade);
		V.FavourWeight = i64(double(V.FavourWeight) * Fade);
		V.Grievance = V.GrievanceWeight < 15'000 ? 0 : V.Grievance;
		V.Favour = V.FavourWeight < 15'000 ? 0 : V.Favour;
	};
	for (View& V : Me.Views)
	{
		Forget(V);
		V.SeenSoldiers = V.SeenRegions = 0;
	}
	for (Player& P : S.Players)
	{
		Forget(P.Views[size_t(Index)]);
	}
	Reports.resize(S.Regions.size());
	for (i32 R = 0; R < RegionCount(); ++R)
	{
		Belief& Report = Reports[size_t(R)] = Believes(Index, R);
		if (Report.Owner == Index && S.Regions[size_t(R)].Owner != Index)
		{
			Report.Owner = S.Regions[size_t(R)].Owner; // it knows to whom it lost its own land
		}
		if (Report.Owner != kNone)
		{
			View& V = Me.Views[size_t(Report.Owner)];
			V.SeenSoldiers += Report.Soldiers;
			++V.SeenRegions;
		}
	}
}

// ------------------------------------------------------------------ what a choice is worth
// Utilities are points: 100 is about the value of an average region.

/** As the faction in council sees it. The nature of the land is known to everybody. */
double World::RegionValue(i32 Me, i32 Index) const
{
	const Region& Place = S.Regions[size_t(Index)];
	const Region& Home = S.Regions[size_t(S.Factions[size_t(Me)].Capital)];
	double Output = 0;
	for (i32 G = 0; G < kGoods; ++G)
	{
		Output += Place.Yield[size_t(G)] / 1000.0 * std::min(PriceAt(Home, G), 3 * kBasePrice[G]);
	}
	return 35 + 1.4 * Output + (Place.Homeland == Me ? 45 : 0) + std::min(20.0, double(Reports[size_t(Index)].People) / 60) - 0.4 * TravelHours(Index, S.Factions[size_t(Me)].Capital);
}

/** Soldiers next to a target who can be spared. */
double World::AttackStrength(i32 Me, i32 Target) const
{
	double Sum = 0;
	for (const i32 N : Neighbours(Target))
	{
		Sum += S.Regions[size_t(N)].Owner == Me ? double(S.Regions[size_t(N)].Soldiers) * 0.7 : 0;
	}
	return Sum;
}

/** Where they border on each other is what the faction in council has heard, for both sides. */
double World::PactUtility(i32 Me, i32 Other, PactKind Kind) const
{
	const double Liking = Attitude(Me, Other) * 0.1;
	const Traits Nature = NatureOf(Me);
	const Faction& Mine = S.Factions[size_t(Me)];
	if (Kind == PactKind::Trade)
	{
		i32 Borders = 0;
		for (const Road& R : S.Roads)
		{
			const i32 A = Reports[size_t(R.A)].Owner, B = Reports[size_t(R.B)].Owner;
			Borders += (A == Me && B == Other) || (A == Other && B == Me);
		}
		return Liking * 0.6 + std::min(24, Borders * 8) + Nature.Greed * 0.05 - 8;
	}
	// An alliance is made against someone.
	double Fear = 0;
	double Entangled = 0;
	const double Strength = double(Mine.Views[size_t(Me)].SeenSoldiers) + 1;
	for (i32 Third = 0; Third < FactionCount(); ++Third)
	{
		if (Third == Me || Third == Other || !S.Factions[size_t(Third)].Alive)
		{
			continue;
		}
		const PactKind With = PactBetween(Me, Third), Theirs = PactBetween(Other, Third);
		const i32 Feeling = Attitude(Me, Third);
		if (Feeling < -50)
		{
			Fear = std::max(Fear, std::min(3.0, double(Mine.Views[size_t(Third)].SeenSoldiers) / Strength) * std::min(1.0, Feeling / -250.0));
		}
		Entangled += Theirs == PactKind::War && With != PactKind::War ? (With == PactKind::Alliance ? 90 : 25) : 0;
		Entangled += Theirs == PactKind::Alliance && With == PactKind::War ? 90 : 0;
	}
	return Liking * 0.7 + Fear * 30 * S.Tuning.Resistance + Nature.Caution * 0.1 - Entangled - 42;
}

double World::PeaceUtility(i32 Me, i32 Other) const
{
	const Pact& War = PactRef(Me, Other);
	const View& Seen = S.Factions[size_t(Me)].Views[size_t(Other)];
	const Traits Nature = NatureOf(Me);
	const double Odds = WinChance(double(S.Factions[size_t(Me)].Views[size_t(Me)].SeenSoldiers), double(Seen.SeenSoldiers));
	double OtherWars = 0;
	for (i32 Third = 0; Third < FactionCount(); ++Third)
	{
		OtherWars += Third != Other && PactBetween(Me, Third) == PactKind::War;
	}
	return War.Weary[Me > Other] * 0.11 + (0.5 - Odds) * 50 + OtherWars * 15 - double(Seen.GrievanceWeight) / 1000 * 0.08 - Nature.Aggression * 0.15 +
		Nature.Kindness * 0.08 - 38;
}

// ------------------------------------------------------------------ choosing

void World::Consider(Option& Best, const Option& New) const
{
	if (New.Utility > Best.Utility)
	{
		Best = New;
	}
}

void World::Council(i32 Index)
{
	Survey(Index);
	Recruit(Index);
	Garrison(Index);
	AnswerAllies(Index);
	using Chooser = void (World::*)(i32, Option&);
	for (const Chooser Choose : {&World::ConsiderDiplomacy, &World::ConsiderWar, &World::ConsiderHome})
	{
		Option Best;
		(this->*Choose)(Index, Best);
		if (Best.Kind != Option::What::Nothing && S.Factions[size_t(Index)].Alive)
		{
			Execute(Index, Best);
		}
	}
}

void World::ConsiderDiplomacy(i32 Index, Option& Best)
{
	using What = Option::What;
	const Traits Nature = NatureOf(Index);
	const Faction& Me = S.Factions[size_t(Index)];
	const auto Doubt = [this] { return 10 * Unit() - 5; };
	for (i32 Other = 0; Other < FactionCount(); ++Other)
	{
		if (Other == Index || !S.Factions[size_t(Other)].Alive || Me.Views[size_t(Other)].SeenRegions == 0)
		{
			continue;
		}
		const Pact& Deal = PactRef(Index, Other);
		const View& Seen = Me.Views[size_t(Other)];
		if (Deal.Kind == PactKind::War)
		{
			if (PeaceUtility(Other, Index) > 0)
			{
				Consider(Best, {.Kind = What::Peace, .Other = Other, .Utility = PeaceUtility(Index, Other) + Doubt(), .Cause = Deal.Cause});
			}
			continue;
		}
		if ((Deal.Kind == PactKind::None || Deal.Kind == PactKind::Truce) && PactUtility(Other, Index, PactKind::Trade) > 0)
		{
			Consider(Best, {.Kind = What::Trade, .Other = Other, .Utility = PactUtility(Index, Other, PactKind::Trade) + Doubt(), .Cause = Seen.Favour});
		}
		if (Deal.Kind == PactKind::Trade && PactUtility(Other, Index, PactKind::Alliance) > 0)
		{
			// The reason is whoever they fear most, or else what one of them has done for the other.
			const auto IsKind = [this](Id Deed) { const Event* Done = FindEvent(Deed); return Done && MetaOf(Done->Kind).Feeling > 0; };
			const Id Returned = S.Factions[size_t(Other)].Views[size_t(Index)].Favour;
			Id Threat = IsKind(Seen.Favour) ? Seen.Favour : IsKind(Returned) ? Returned : 0;
			i64 Worst = 0;
			for (i32 Third = 0; Third < FactionCount(); ++Third)
			{
				const View& Feared = Me.Views[size_t(Third)];
				if (Third != Index && Third != Other && S.Factions[size_t(Third)].Alive && Feared.GrievanceWeight > Worst)
				{
					Worst = Feared.GrievanceWeight;
					Threat = Feared.Grievance;
				}
			}
			Consider(Best, {.Kind = What::Ally, .Other = Other, .Utility = PactUtility(Index, Other, PactKind::Alliance) + Doubt(), .Cause = Threat, .Second = IsKind(Seen.Favour) ? Seen.Favour : 0});
		}
		if (Deal.Kind == PactKind::None && S.Day() - Deal.Since > 90)
		{
			const double Odds = WinChance(double(Me.Views[size_t(Index)].SeenSoldiers), double(Seen.SeenSoldiers));
			Consider(Best, {.Kind = What::Demand, .Other = Other,
				.Utility = 40 * (Odds - 0.78) + Nature.Greed * 0.08 + Nature.Aggression * 0.05 - Attitude(Index, Other) * 0.03 - 14 + Doubt()});
		}
	}
}

/** Allies who are attacked call for help. */
void World::AnswerAllies(i32 Index)
{
	const Traits Nature = NatureOf(Index);
	const Faction& Me = S.Factions[size_t(Index)];
	for (i32 Ally = 0; Ally < FactionCount(); ++Ally)
	{
		if (PactBetween(Index, Ally) != PactKind::Alliance)
		{
			continue;
		}
		for (i32 Foe = 0; Foe < FactionCount(); ++Foe)
		{
			const PactKind Mine = PactBetween(Index, Foe);
			if (Foe == Index || Foe == Ally || PactBetween(Ally, Foe) != PactKind::War || Mine == PactKind::War || Mine == PactKind::Truce)
			{
				continue; // who has just made peace is not asked again
			}
			const Pact& War = PactRef(Ally, Foe);
			const Event* Start = FindEvent(War.Cause);
			if (War.FirstStarted != (Foe < Ally) || !Start || !(Start->HeardBy >> Index & 1) || S.Day() - War.Since > 40)
			{
				continue; // the ally began it, or the news has not come yet
			}
			const double Odds = WinChance(double(Me.Views[size_t(Index)].SeenSoldiers + Me.Views[size_t(Ally)].SeenSoldiers), double(Me.Views[size_t(Foe)].SeenSoldiers));
			const double Loyal = 20 + Attitude(Index, Ally) * 0.05 + Nature.Honour * 0.25 + 40 * (Odds - 0.5) - Attitude(Index, Foe) * 0.04 -
				(Mine == PactKind::Alliance ? 60 : 0);
			if (Loyal > 0)
			{
				DeclareWar(Index, Foe, War.Cause, PactRef(Index, Ally).Cause);
			}
			else if (S.Day() - War.Since > 12)
			{
				Record(EventKind::AllyAbandoned, S.Factions[size_t(Ally)].Capital, Actor::OfFaction(Index), Actor::OfFaction(Ally), 0, War.Cause, PactRef(Index, Ally).Cause);
				PactRef(Index, Ally) = {};
			}
			return;
		}
	}
}

void World::ConsiderWar(i32 Index, Option& Best)
{
	using What = Option::What;
	const Traits Nature = NatureOf(Index);
	// Added, not multiplied: a factor would also bring the reasons against a war closer to nothing.
	const double Bold = S.Tuning.Aggression, Eager = (Bold - 1) * (Bold < 1 ? 60 : 15);
	const Faction& Me = S.Factions[size_t(Index)];
	const Region& Home = S.Regions[size_t(Me.Capital)];
	const double Strength = double(Me.Views[size_t(Index)].SeenSoldiers);
	i32 Wars = 0;
	for (i32 Other = 0; Other < FactionCount(); ++Other)
	{
		Wars += PactBetween(Index, Other) == PactKind::War;
	}
	const i64 Marching = std::count_if(S.Parties.begin(), S.Parties.end(), [Index](const Party& P)
		{ return P.Count && P.Owner == Index && !P.Returning && (P.Kind == PartyKind::Army || P.Kind == PartyKind::Raiders); });
	if (Marching >= 2 + Me.Regions / 4)
	{
		return;
	}
	for (i32 R = 0; R < RegionCount(); ++R)
	{
		const Region& Place = S.Regions[size_t(R)];
		const double Attack = AttackStrength(Index, R);
		if (Place.Owner == Index || Attack < 8)
		{
			continue;
		}
		const Belief& Report = Reports[size_t(R)];
		const i32 Other = Report.Owner;
		if (Other != kNone && !S.Factions[size_t(Other)].Alive)
		{
			continue;
		}
		const double Defend = (double(Report.Soldiers) + double(Report.People) * 0.018) * (1.1 + 0.16 * Report.Walls);
		const double Odds = WinChance(Attack, Defend);
		const double Value = RegionValue(Index, R);
		const double Doubt = 12 * Unit() - 6;
		const double Risk = 75 * (1 - Odds) * (1 + Nature.Caution * 0.005);
		const PactKind Deal = PactBetween(Index, Other);
		if ((Deal == PactKind::Truce && S.Day() - PactRef(Index, Other).Since < 25) || (Bold <= 0 && Deal != PactKind::War))
		{
			continue;
		}
		if (Other == kNone)
		{
			Consider(Best, {.Kind = What::Attack, .Region = R, .Utility = Value * Odds - Risk - 45 + Eager + Doubt - Wars * 15});
			continue;
		}
		const View& Seen = Me.Views[size_t(Other)];
		if (Deal == PactKind::War)
		{
			Consider(Best, {.Kind = What::Attack, .Other = Other, .Region = R, .Utility = Value * Odds - Risk + 5 + Doubt, .Cause = PactRef(Index, Other).Cause});
		}
		else
		{
			double Theirs = double(Seen.SeenSoldiers);
			for (i32 Third = 0; Third < FactionCount(); ++Third)
			{
				Theirs += PactBetween(Other, Third) == PactKind::Alliance && Third != Index ? 0.6 * double(Me.Views[size_t(Third)].SeenSoldiers) : 0;
			}
			const double Grudge = double(Seen.GrievanceWeight) / 1000 * 0.11 * std::min(1.0, 0.25 + 1.5 * WinChance(Strength, Theirs)); // the weak bide their time
			const double Ambition = Me.Restless * 0.065 * (1 + Nature.Aggression * 0.006);
			const double Hungry = Home.Hunger * 0.05 * (Place.Yield[0] > 5000 ? 1 : 0.3);
			const double Broken = Deal == PactKind::Alliance ? 105 + Nature.Honour * 0.5 : Deal == PactKind::Truce ? 90 + Nature.Honour * 0.4 : Deal == PactKind::Trade ? 22 + Nature.Honour * 0.1 : 0;
			const double Utility = Value * Odds * 0.7 - Risk * 0.7 + 60 * (WinChance(Strength, Theirs) - 0.5) + Grudge + Ambition + Hungry - Attitude(Index, Other) * 0.07 -
				Broken - Wars * 45 + Nature.Aggression * 0.12 - 50;
			// The event that weighed most is remembered as the reason.
			const bool bGrudge = Grudge > Hungry || !Home.Woe;
			Consider(Best, {.Kind = What::War, .Other = Other, .Region = R, .Utility = Utility + Eager + Doubt,
				.Cause = bGrudge ? Seen.Grievance : Home.Woe, .Second = bGrudge ? Home.Woe : Seen.Grievance});
		}
		if (Deal != PactKind::Alliance)
		{
			const double Loot = std::min(35.0, double(Report.Food) / 400) * PriceAt(Home, 0) + 10;
			const double Easy = WinChance(Attack * 0.4, Defend * 0.3);
			const double Shame = (Deal == PactKind::War ? 0 : 22 + Nature.Honour * 0.2) + (Deal == PactKind::Trade || Deal == PactKind::Truce ? 25 : 0);
			Consider(Best, {.Kind = What::Raid, .Other = Other, .Region = R,
				.Utility = Loot * Easy + Me.Restless * 0.012 + Home.Hunger * 0.06 + Nature.Greed * 0.06 - 20 * (1 - Easy) - Shame - 8 + Eager + Doubt,
				.Cause = Seen.Grievance ? Seen.Grievance : Home.Woe});
		}
	}
}

void World::ConsiderHome(i32 Index, Option& Best)
{
	using What = Option::What;
	const Traits Nature = NatureOf(Index);
	const Faction& Me = S.Factions[size_t(Index)];
	for (i32 R = 0; R < RegionCount(); ++R)
	{
		const Region& Place = S.Regions[size_t(R)];
		const double Doubt = 6 * Unit() - 3;
		if (Place.Owner == Index)
		{
			double Threat = 0;
			for (const i32 N : Neighbours(R))
			{
				const i32 Owner = Reports[size_t(N)].Owner;
				if (Owner != kNone && Owner != Index && Attitude(Index, Owner) < 0)
				{
					Threat = std::max(Threat, double(Reports[size_t(N)].Soldiers) / double(Place.Soldiers + 10));
				}
			}
			const auto Affordable = [&](i32 Level) { return Level < kMaxLevel && double(Place.Goods[size_t(Good::Materials)]) > double(Place.People) * (Level + 1) * 0.8 + 40; };
			if (Affordable(Place.Walls))
			{
				Consider(Best, {.Kind = What::Walls, .Region = R, .Utility = std::min(3.0, Threat) * 14 - Place.Walls * 6 + Nature.Caution * 0.05 + (R == Me.Capital ? 8 : 0) - 8 + Doubt});
			}
			if (Affordable(Place.Works))
			{
				Consider(Best, {.Kind = What::Works, .Region = R, .Utility = 15 - Place.Works * 5 - Place.Unrest * 0.02 + Doubt});
			}
			if (Affordable(Place.Stores))
			{
				Consider(Best, {.Kind = What::Stores, .Region = R, .Utility = 8 - Place.Stores * 5 + Place.Hunger * 0.03 + Doubt});
			}
			continue;
		}
		const Belief& Report = Reports[size_t(R)];
		if (Report.Owner == kNone && Report.People * 3 < Place.Land)
		{
			for (const i32 N : Neighbours(R))
			{
				const Region& Origin = S.Regions[size_t(N)];
				if (Origin.Owner == Index && Origin.People > 250)
				{
					Consider(Best, {.Kind = What::Settle, .Region = R, .From = N,
						.Utility = RegionValue(Index, R) * 0.35 + double(Origin.People) / Origin.Land * 12 - Place.Wildness * 0.03 - 10 + Doubt, .Cause = Origin.Woe});
				}
			}
		}
		// Help for a hungry friend, once the news of the famine has come.
		const Event* Famine = Report.Hunger > 200 && Report.Owner != kNone ? FindEvent(Place.Woe) : nullptr;
		if (Famine && (Famine->HeardBy >> Index & 1) && PactBetween(Index, Report.Owner) != PactKind::War)
		{
			const Region& Home = S.Regions[size_t(Me.Capital)];
			const double Spare = double(Home.Goods[0]) - DailyNeed(Home, 0) * 15;
			if (Spare > 100)
			{
				Consider(Best, {.Kind = What::Aid, .Other = Report.Owner, .Region = R,
					.Utility = Attitude(Index, Report.Owner) * 0.06 + Nature.Kindness * 0.22 + Report.Hunger * 0.015 - 14 + Doubt, .Cause = Place.Woe});
			}
		}
	}
}

void World::Execute(i32 Index, const Option& Choice)
{
	using What = Option::What;
	const Actor By = Actor::OfFaction(Index), To = Actor::OfFaction(Choice.Other);
	Region* Place = Choice.Region == kNone ? nullptr : &S.Regions[size_t(Choice.Region)];
	const auto Build = [&](i32& Level)
	{
		Use(*Place, i32(Good::Materials), i64(double(Place->People) * (Level + 1) * 0.6) + 30);
		++Level;
	};
	switch (Choice.Kind)
	{
	case What::Trade: MakePact(Index, Choice.Other, PactKind::Trade, EventKind::TradePact, Choice.Cause); break;
	case What::Ally: MakePact(Index, Choice.Other, PactKind::Alliance, EventKind::Alliance, Choice.Cause ? Choice.Cause : Choice.Second); break;
	case What::Peace: EndWar(Index, Choice.Other, Choice.Cause); break;
	case What::Demand:
	{
		const i32 Payer = Choice.Other;
		const Faction& Weak = S.Factions[size_t(Payer)];
		const double Odds = WinChance(double(Weak.Views[size_t(Index)].SeenSoldiers), double(Weak.Views[size_t(Payer)].SeenSoldiers));
		Region& Purse = S.Regions[size_t(Weak.Capital)];
		if (60 * (Odds - 0.7) + NatureOf(Payer).Caution * 0.15 - Weak.Restless * 0.02 + 5 * Unit() > 0)
		{
			Party& Tribute = Send(PartyKind::Convoy, Payer, Weak.Capital, S.Factions[size_t(Index)].Capital);
			double Worth = 0;
			for (size_t G = 0; G < size_t(kGoods); ++G)
			{
				Tribute.Cargo[G] = Purse.Goods[G] / 12;
				Purse.Goods[G] -= Tribute.Cargo[G];
				Worth += double(Tribute.Cargo[G]) * kBasePrice[G];
			}
			Tribute.People = std::min<i64>(Purse.People / 20, 10);
			Purse.People -= Tribute.People;
			const Id Because = Record(EventKind::TributePaid, Weak.Capital, To, By, i64(Worth), Weak.Views[size_t(Index)].Grievance);
			Feel(Payer, By, -70, Because);
			PactRef(Index, Payer) = {PactKind::Truce, S.Day(), S.Day() + 60, Because, false, {}};
		}
		else
		{
			Record(EventKind::TributeRefused, Weak.Capital, To, By, 0, Weak.Views[size_t(Index)].Grievance);
			PactRef(Index, Payer).Since = S.Day();
		}
		break;
	}
	case What::War:
		DeclareWar(Index, Choice.Other, Choice.Cause, Choice.Second);
		break;
	case What::Attack:
	case What::Raid:
	{
		const bool bRaid = Choice.Kind == What::Raid;
		const Id Commander = bRaid ? 0 : PickPerson(Index, Role::Commander);
		bool bLed = false;
		for (const i32 N : Neighbours(Choice.Region))
		{
			Region& Camp = S.Regions[size_t(N)];
			const i64 Men = i64(double(Camp.Soldiers) * (bRaid ? 0.3 : 0.7));
			if (Camp.Owner != Index || Men < 4)
			{
				continue;
			}
			Party& Force = Send(bRaid ? PartyKind::Raiders : PartyKind::Army, Index, N, Choice.Region);
			Force.Soldiers = Men;
			Force.Cause = Choice.Cause;
			Camp.Soldiers -= Men;
			if (!bLed)
			{
				Force.Commander = Commander;
				bLed = true;
			}
			if (bRaid)
			{
				break;
			}
		}
		S.Factions[size_t(Index)].Restless = std::max(0, S.Factions[size_t(Index)].Restless - (bRaid ? 60 : 120));
		break;
	}
	case What::Walls: Build(Place->Walls); break;
	case What::Works: Build(Place->Works); break;
	case What::Stores: Build(Place->Stores); break;
	case What::Settle:
	{
		Region& Origin = S.Regions[size_t(Choice.From)];
		Party& Settlers = Send(PartyKind::Settlers, Index, Choice.From, Choice.Region);
		Settlers.People = Origin.People / 6;
		Settlers.Soldiers = std::min<i64>(Origin.Soldiers / 4, 30);
		Settlers.Cargo[0] = Origin.Goods[0] / 8;
		Settlers.Cause = Choice.Cause;
		Origin.People -= Settlers.People;
		Origin.Soldiers -= Settlers.Soldiers;
		Origin.Goods[0] -= Settlers.Cargo[0];
		break;
	}
	case What::Aid:
	{
		Region& Home = S.Regions[size_t(S.Factions[size_t(Index)].Capital)];
		const i64 Food = std::min(i64(double(Home.Goods[0]) - DailyNeed(Home, 0) * 15), Reports[size_t(Choice.Region)].People * 6);
		const i64 Crew = std::min<i64>(Home.People / 20, 12);
		Party& Help = Send(PartyKind::Convoy, Index, S.Factions[size_t(Index)].Capital, Choice.Region);
		Help.Cargo[0] = Food;
		Help.People = Crew;
		Help.Cause = Choice.Cause;
		Home.Goods[0] -= Food;
		Home.People -= Crew;
		Record(EventKind::Aid, Choice.Region, By, To, Food, Choice.Cause);
		break;
	}
	case What::Nothing: break;
	}
}

// ------------------------------------------------------------------ carrying it out

void World::MakePact(i32 One, i32 Other, PactKind Kind, EventKind Happened, Id Cause)
{
	const Id Because = Record(Happened, S.Factions[size_t(Other)].Capital, Actor::OfFaction(One), Actor::OfFaction(Other), 0, Cause);
	PactRef(One, Other) = {Kind, S.Day(), Kind == PactKind::Truce ? S.Day() + 70 : 0, Because, false, {}};
	// Envoys who worked together stay friends.
	Person* A = PersonRef(PickPerson(One, Role::Envoy));
	Person* B = PersonRef(PickPerson(Other, Role::Envoy));
	const auto Knows = [](const Person& P, Id Who) { return std::any_of(P.Bonds.begin(), P.Bonds.end(), [Who](const Bond& L) { return L.Person == Who; }); };
	if (A && B && !Knows(*A, B->Self) && A->Bonds.size() < 8 && B->Bonds.size() < 8 && Kind != PactKind::Truce)
	{
		A->Bonds.push_back({B->Self, BondKind::Friend});
		B->Bonds.push_back({A->Self, BondKind::Friend});
	}
}

void World::DeclareWar(i32 By, i32 On, Id Cause, Id Second)
{
	const PactKind Before = PactBetween(By, On);
	const i32 At = S.Factions[size_t(On)].Capital;
	if (Before == PactKind::War || By == On)
	{
		return;
	}
	if (Before == PactKind::Truce || Before == PactKind::Alliance)
	{
		Second = Cause;
		Cause = Record(EventKind::TreatyBroken, At, Actor::OfFaction(By), Actor::OfFaction(On), 0, Cause, PactRef(By, On).Cause);
	}
	const Id Because = Record(EventKind::WarDeclared, At, Actor::OfFaction(By), Actor::OfFaction(On), 0, Cause, Second);
	PactRef(By, On) = {PactKind::War, S.Day(), 0, Because, By < On, {}};
}

void World::EndWar(i32 One, i32 Other, Id Cause)
{
	const Pact War = PactRef(One, Other);
	MakePact(One, Other, PactKind::Truce, EventKind::PeaceMade, Cause);
	for (const auto& [F, Them] : {std::pair(One, Other), std::pair(Other, One)})
	{
		S.Factions[size_t(F)].Restless /= 2;
		// The war has settled what it was about. What is still held against the other side is that it began.
		if (View& Seen = S.Factions[size_t(F)].Views[size_t(Them)]; Seen.Grievance && Seen.Grievance < War.Cause)
		{
			const bool bTheyBegan = War.FirstStarted == (Them < F);
			Seen.Grievance = bTheyBegan ? War.Cause : 0;
			Seen.GrievanceWeight = bTheyBegan ? Seen.GrievanceWeight / 2 : 0;
		}
	}
}

/** Keeps an army that fits the threats, the ambition and the arms in store. */
void World::Recruit(i32 Index)
{
	const Faction& Me = S.Factions[size_t(Index)];
	const Traits Nature = NatureOf(Index);
	double People = 0, Threat = 0;
	bool bWar = false;
	for (const Region& R : S.Regions)
	{
		People += R.Owner == Index ? double(R.People) : 0;
	}
	const double Strength = double(Me.Views[size_t(Index)].SeenSoldiers);
	for (i32 Other = 0; Other < FactionCount(); ++Other)
	{
		if (Other != Index && S.Factions[size_t(Other)].Alive && Attitude(Index, Other) < 100)
		{
			Threat = std::max(Threat, std::min(1.5, double(Me.Views[size_t(Other)].SeenSoldiers) / (Strength + 10)));
		}
		bWar |= PactBetween(Index, Other) == PactKind::War;
	}
	const double Share = (0.035 + 0.02 * Threat + (bWar ? 0.03 : 0) + Me.Restless * 0.00002) * (1 + Nature.Aggression * 0.003);
	const double Missing = People * Share - Strength;
	for (Region& R : S.Regions)
	{
		if (R.Owner != Index || People <= 0)
		{
			continue;
		}
		if (Missing > 0 && R.Hunger < 400 && R.People > 60)
		{
			const i64 Men = std::min({Round(Missing * double(R.People) / People * 0.5), R.People / 40, R.Goods[size_t(Good::Arms)]});
			Use(R, i32(Good::Arms), Men);
			R.People -= Men;
			R.Soldiers += Men;
		}
		else if (Missing < -0.25 * Strength || R.Hunger > 600)
		{
			const i64 Men = R.Soldiers / 10;
			R.Soldiers -= Men;
			R.People += Men;
		}
	}
}

/** Moves soldiers from quiet places to threatened ones. */
void World::Garrison(i32 Index)
{
	const Faction& Me = S.Factions[size_t(Index)];
	std::array<double, kMaxRegions> Weight{}, Coming{};
	double AllWeight = 0, Men = 0;
	for (const Party& P : S.Parties)
	{
		if (P.Count && P.Owner == Index && P.Kind == PartyKind::Troops)
		{
			Coming[size_t(P.Goal)] += double(P.Soldiers);
		}
	}
	// In a war, half of the army gathers next to the best target.
	i32 Target = kNone;
	double Best = 0;
	for (i32 R = 0; R < RegionCount(); ++R)
	{
		const Belief& Report = Reports[size_t(R)];
		if (PactBetween(Index, Report.Owner) == PactKind::War && AttackStrength(Index, R) > 0)
		{
			const double Hope = RegionValue(Index, R) * WinChance(0.5 * double(Me.Views[size_t(Index)].SeenSoldiers), double(Report.Soldiers) * 1.3 + 20);
			if (Hope > Best)
			{
				Best = Hope;
				Target = R;
			}
		}
	}
	for (i32 R = 0; R < RegionCount(); ++R)
	{
		const Region& Place = S.Regions[size_t(R)];
		if (Place.Owner != Index)
		{
			continue;
		}
		double& W = Weight[size_t(R)];
		W = 0.5 + (R == Me.Capital ? 0.5 : 0) + Place.Unrest / 600.0;
		for (const i32 N : Neighbours(R))
		{
			const i32 Owner = Reports[size_t(N)].Owner;
			if (Owner != Index && Owner != kNone)
			{
				const PactKind Deal = PactBetween(Index, Owner);
				W += N == Target ? 5 : Deal == PactKind::War ? 1.5 : Deal == PactKind::Alliance ? 0 : Deal == PactKind::Trade ? 0.2 : 0.6;
			}
		}
		AllWeight += W;
		Men += double(Place.Soldiers);
	}
	for (i32 Move = 0; Move < 2 && S.Parties.size() < size_t(kMostParties); ++Move)
	{
		i32 Rich = kNone, Poor = kNone;
		double Most = 0, Least = 0;
		for (i32 R = 0; R < RegionCount(); ++R)
		{
			const Region& Place = S.Regions[size_t(R)];
			if (Place.Owner != Index)
			{
				continue;
			}
			const double Spare = double(Place.Soldiers) - Men * Weight[size_t(R)] / AllWeight;
			const double Extra = Spare + Coming[size_t(R)];
			if (Spare > Most)
			{
				Most = Spare;
				Rich = R;
			}
			if (Extra < Least)
			{
				Least = Extra;
				Poor = R;
			}
		}
		const i64 Sent = i64(std::min(Most, -Least));
		if (Rich == kNone || Poor == kNone || Sent < 5)
		{
			return;
		}
		Party& March = Send(PartyKind::Troops, Index, Rich, Poor);
		March.Soldiers = Sent;
		S.Regions[size_t(Rich)].Soldiers -= Sent;
		Coming[size_t(Poor)] += double(Sent);
	}
}
}
