#include "Core/LivingWorldInternal.h"

namespace reuse::livingworld
{
namespace
{
// Everything one person uses in a day; soldiers use half as much again.
constexpr double kNeed[kGoods] = {1, 0.03, 0.1, 0, 0.1};
constexpr double kArmsWorn = 0.01;      // by each soldier in a day
constexpr double kStockDays = 20;       // what a place likes to keep
constexpr double kMaterialsForArms = 2;
constexpr double kLoadValue = 100;      // of one caravan, in units of food
constexpr i64 kCrew = 4;
constexpr double kVansPerHead = 0.01;   // on one road in a day, at most
constexpr i64 kMigrantGroup = 10;

/**
 * The part of a gap that closes at this rate: 1 - e^-x for small x. A whole day in one step then
 * ends where 24 steps of an hour end.
 */
double Close(double Rate, double Time)
{
	const double X = Rate * Time;
	return X * (1 - X / 2 * (1 - X / 3));
}

double TradeFreedom(PactKind Kind)
{
	switch (Kind)
	{
	case PactKind::Alliance: return 0.9;
	case PactKind::Trade: return 0.8;
	case PactKind::Truce: return 0.15;
	case PactKind::War: return 0;
	default: return 0.3;
	}
}
}

// ------------------------------------------------------------------ the only ways to change totals

void World::Make(Region& Place, i32 What, i64 Amount)
{
	Amount = std::clamp<i64>(Amount, 0, std::max<i64>(0, kMostGoods - Place.Goods[size_t(What)]));
	Place.Goods[size_t(What)] += Amount;
	S.Book.Made[size_t(What)] += Amount;
}

void World::Use(Region& Place, i32 What, i64 Amount)
{
	Amount = std::clamp<i64>(Amount, 0, Place.Goods[size_t(What)]);
	Place.Goods[size_t(What)] -= Amount;
	S.Book.Used[size_t(What)] += Amount;
}

void World::Die(i64& From, i64 Amount)
{
	Amount = std::clamp<i64>(Amount, 0, From);
	From -= Amount;
	S.Book.Died += Amount;
}

// ------------------------------------------------------------------ regions

double World::DailyNeed(const Region& Place, i32 What) const
{
	const double Heads = double(Place.People) + 1.5 * double(Place.Soldiers);
	// Arms are also kept for the next recruits.
	return Heads * kNeed[What] + (What == i32(Good::Arms) ? kArmsWorn * double(Place.Soldiers) + 0.002 * double(Place.People) : 0);
}

double World::PriceAt(const Region& Place, i32 What) const
{
	const double Wanted = std::max(1.0, DailyNeed(Place, What) * kStockDays);
	return kBasePrice[What] * std::clamp(1.5 * Wanted / (double(Place.Goods[size_t(What)]) + 0.3 * Wanted), 0.2, 5.0);
}

double World::Misery(const Region& Place) const
{
	const double Crowded = std::min(200.0, 50.0 * double(Place.People) / Place.Land);
	return Place.Hunger + Place.Want * 0.25 + Place.Unrest * 0.3 + Place.Danger * 0.5 + Crowded;
}

/** Production, needs, births, deaths, trade and migration since the last step, of one to 24 hours. */
void World::StepRegion(i32 Index)
{
	Region& Place = S.Regions[size_t(Index)];
	const double Days = double(S.Now - Place.SteppedTo) / kHoursPerDay;
	Place.SteppedTo = S.Now;

	// Work moves to what pays best here.
	std::array<double, kGoods> Pull{};
	double AllPull = 0;
	for (i32 G = 0; G < kGoods; ++G)
	{
		// Half of the price of arms goes into the materials.
		const double Pays = PriceAt(Place, G) * Place.Yield[size_t(G)] * (G == i32(Good::Arms) ? 0.5 : 1);
		Pull[size_t(G)] = Pays * Pays;
		AllPull += Pays * Pays;
	}
	const double Workers = double(Place.People) * 0.6 * (1 - Place.Unrest * 0.0003) * (1 - Place.Ruin * 0.0008);
	for (i32 G = 0; G < kGoods; ++G)
	{
		const auto At = size_t(G);
		const double Share = AllPull > 0 ? 1000 * Pull[At] / AllPull : 0;
		Place.Labour[At] = Clamp1000(double(Place.Labour[At] + Round((Share - Place.Labour[At]) * Close(0.15, Days))));
		const double Hands = Workers * Place.Labour[At] / 1000;
		double Output = Hands * Place.Yield[At] / 1000 * Place.Land / (Place.Land + Hands) * (1 + 0.12 * Place.Works) * Days;
		if (G == i32(Good::Food) && Place.BlightUntil > S.Day())
		{
			Output *= 0.25;
		}
		i64 Amount = Round(Output);
		if (G == i32(Good::Arms))
		{
			Amount = std::min(Amount, i64(double(Place.Goods[size_t(Good::Materials)]) / kMaterialsForArms));
			Use(Place, i32(Good::Materials), i64(double(Amount) * kMaterialsForArms));
		}
		Make(Place, G, Amount);
	}

	// Needs.
	double Unmet[kGoods] = {};
	for (i32 G = 0; G < kGoods; ++G)
	{
		const double Need = (G == i32(Good::Arms) ? kArmsWorn * double(Place.Soldiers) : DailyNeed(Place, G)) * Days;
		const i64 Amount = Round(Need), Held = Place.Goods[size_t(G)];
		Unmet[G] = Amount > Held ? 1000.0 * double(Amount - Held) / double(Amount) : 0;
		Use(Place, G, Amount);
		// Stores overflow, and food rots.
		const double Room = DailyNeed(Place, G) * kStockDays * (1.2 + 0.6 * Place.Stores) + 50;
		const double Waste = std::max(0.0, double(Place.Goods[size_t(G)]) - Room) * Close(0.08, Days) + (G == 0 ? 0.004 * Days * double(Place.Goods[0]) : 0);
		const i64 Lost = std::min(Round(Waste), Place.Goods[size_t(G)]);
		Place.Goods[size_t(G)] -= Lost;
		S.Book.Lost[size_t(G)] += Lost;
	}
	const double Blend = Close(0.2, Days);
	Place.Hunger = Clamp1000(double(Place.Hunger + Round((Unmet[0] - Place.Hunger) * Blend)));
	Place.Want = Clamp1000(double(Place.Want + Round(((Unmet[1] + Unmet[2] + Unmet[4]) / 3 - Place.Want) * Blend)));

	// Lives.
	const double Heads = double(Place.People);
	const i64 Born = std::clamp<i64>(Round(Heads * 0.0015 * std::max(0.0, 1 - Place.Hunger / 400.0) * Days), 0, std::max<i64>(0, kMostPeople - Place.People));
	Die(Place.People, Round(Heads * (0.0007 + 0.0006 * Place.Want / 1000 + 0.012 * Place.Hunger / 1000 + 0.0012 * Place.Danger / 1000) * Days));
	Place.People += Born;
	S.Book.Born += Born;

	Trade(Index, Days);
	Emigrate(Index, Days);
}

/** Caravans swap what is cheap here for what is cheap there, so no money is needed. */
void World::Trade(i32 Index, double Days)
{
	Region& Here = S.Regions[size_t(Index)];
	std::array<double, kGoods> Mine;
	for (i32 G = 0; G < kGoods; ++G)
	{
		Mine[size_t(G)] = PriceAt(Here, G);
	}
	const i32 First = LinkStart[size_t(Index)], Last = LinkStart[size_t(Index) + 1];
	for (i32 L = First; L < Last && S.Parties.size() < size_t(kMostParties); ++L)
	{
		const i32 To = Links[size_t(L)];
		const Region& There = S.Regions[size_t(To)];
		const bool bFamily = Here.Owner != kNone && Here.Owner == There.Owner;
		const double Freedom = S.Tuning.Trade * (bFamily ? 1 : TradeFreedom(PactBetween(Here.Owner, There.Owner)));
		i32 Sell = kNone;
		double Out = 0, Back = 0;
		for (i32 G = 0; G < kGoods; ++G)
		{
			const double Theirs = PriceAt(There, G);
			const double Spare = double(Here.Goods[size_t(G)]) - DailyNeed(Here, G) * 7;
			if (Spare * Mine[size_t(G)] > kLoadValue && Theirs / Mine[size_t(G)] > Out)
			{
				Out = Theirs / Mine[size_t(G)];
				Sell = G;
			}
			if (double(There.Goods[size_t(G)]) * Theirs > kLoadValue)
			{
				Back = std::max(Back, Mine[size_t(G)] / Theirs);
			}
		}
		const double Gain = bFamily ? std::max(Out, Out * Back) : Out * Back;
		const double Toll = 1.3 + LinkHours[size_t(L)] / 80.0 + (Here.Danger + There.Danger) / 2000.0;
		if (Sell == kNone || Freedom <= 0 || Gain <= Toll)
		{
			continue;
		}
		const auto What = size_t(Sell);
		const double Load = std::max(1.0, kLoadValue / kBasePrice[Sell]);
		const double Spare = double(Here.Goods[What]) - DailyNeed(Here, Sell) * 7;
		const double Flow = std::min(Spare * Close(0.06 * Freedom * std::min(1.0, (Gain - Toll) / 2), Days) / Load, double(Here.People) * kVansPerHead * Days);
		const i64 Count = std::min({Round(Flow), i64(Spare / Load), Here.People / kCrew, i64(10'000)});
		if (Count <= 0)
		{
			continue;
		}
		Party& Van = Send(PartyKind::Caravan, Here.Owner, Index, To);
		Van.Count = i32(Count);
		Van.People = Count * kCrew;
		Here.People -= Van.People;
		Van.Cargo[What] = i64(Load) * Count;
		Here.Goods[What] -= Van.Cargo[What];
		// They set out at any time since the last step, not all at its end.
		const i64 Earlier = i64(Days * kHoursPerDay / 2);
		Van.DepartHour -= Earlier;
		Van.ArriveHour -= Earlier;
		Van.CheckedTo -= Earlier;
	}
}

/** People leave for the best place next door when life here is much worse. */
void World::Emigrate(i32 Index, double Days)
{
	Region& Here = S.Regions[size_t(Index)];
	const double Bad = Misery(Here);
	if (Bad < 300 || Here.People < kMigrantGroup || S.Parties.size() >= size_t(kMostParties))
	{
		return;
	}
	i32 Best = kNone;
	double Least = Bad - 150;
	for (const i32 N : Neighbours(Index))
	{
		if (const double Theirs = Misery(S.Regions[size_t(N)]); Theirs < Least)
		{
			Least = Theirs;
			Best = N;
		}
	}
	const double Leaving = double(Here.People) * 0.012 * (Bad - 300) / 1000 * Days;
	const i64 Groups = Best == kNone ? 0 : std::min(Round(Leaving / kMigrantGroup), Here.People / kMigrantGroup);
	if (Groups > 0)
	{
		Party& Walkers = Send(PartyKind::Migrants, Here.Owner, Index, Best);
		Walkers.People = Groups * kMigrantGroup;
		Walkers.Cause = Here.Woe;
		Here.People -= Walkers.People;
	}
}

/** What changes slowly, and is the same at every level of detail. */
void World::DailyRegion(i32 Index)
{
	Region& Place = S.Regions[size_t(Index)];
	const i64 Day = S.Day();
	const bool bFighting = std::any_of(S.Battles.begin(), S.Battles.end(), [Index](const Battle& B) { return !B.Over && B.Region == Index; });

	if (Place.Owner != kNone && Place.People * 6 < Place.Land && Place.People < 200 && !bFighting)
	{
		const i32 Old = Place.Owner;
		Place.People += Place.Soldiers; // the garrison goes home, or stays as farmers
		Place.Soldiers = 0;
		Record(EventKind::Exodus, Index, {}, Actor::OfFaction(Old), Place.People, Place.Woe);
		Place.Owner = Place.Homeland = kNone;
		CheckAlive(Old, Place.Woe, kNone);
	}

	// Rule is hardest over the hungry, the conquered and the distant, and in realms that grew too large.
	double Target = 140 + Place.Hunger * 0.7 + Place.Want * 0.15;
	const double Guards = double(Place.Soldiers) / double(Place.People + 20);
	if (Place.Owner != kNone)
	{
		const Faction& Power = S.Factions[size_t(Place.Owner)];
		const double TooMuch = std::max(0.0, double(Power.Regions) / RegionCount() - 0.3);
		Target += S.Tuning.Resistance * (TooMuch * 1100 + std::min(300.0, TravelHours(Index, Power.Capital) * 3.0));
		if (Place.Homeland != Place.Owner)
		{
			Target += Place.Homeland == kNone ? 100 : 330;
		}
		Target -= std::min(160.0, Guards * 1800);
	}
	Place.Unrest = Clamp1000(double(Place.Unrest + Round((std::min(Target, 1000.0) - Place.Unrest) * 0.035)));
	const double Peril = Place.Wildness + Place.Unrest * 0.4 + Place.Ruin * 0.3 - std::min(150.0, Guards * 1500);
	Place.Danger = Clamp1000(double(Place.Danger + Round((std::clamp(Peril, 0.0, 1000.0) - Place.Danger) * 0.02)));
	Place.Ruin = std::max(0, Place.Ruin - 4);
	for (i32* Built : {&Place.Walls, &Place.Works, &Place.Stores})
	{
		*Built -= *Built > 0 && Chance(0.004); // nothing lasts for ever, so no place is finished or impregnable
	}

	if (Place.Homeland != Place.Owner && Place.Unrest < 300 && Day - Place.TakenDay > 150 && Chance(0.02))
	{
		Place.Homeland = Place.Owner; // a generation has grown up under the new rulers
	}
	if (Place.Unrest < 250 && Place.Hunger < 50)
	{
		Place.Woe = 0;
	}

	// Calamities.
	if (Place.BlightUntil < Day && Chance(S.Tuning.Calamities / 1400))
	{
		Place.BlightUntil = Day + Between(35, 80);
		Place.Woe = Record(EventKind::Blight, Index, {}, Actor::OfFaction(Place.Owner), Place.BlightUntil - Day, 0);
	}
	if (Place.People > 100 && Chance(S.Tuning.Calamities / 2600 * (1 + Place.Want / 300.0)))
	{
		const i64 Dead = i64(double(Place.People) * (0.05 + 0.15 * Unit()));
		Die(Place.People, Dead);
		Place.Woe = Record(EventKind::Plague, Index, {}, Actor::OfFaction(Place.Owner), Dead, 0);
	}
	if (Place.Hunger > 350 && Day - Place.FamineDay > 60)
	{
		Place.FamineDay = Day;
		Place.Woe = Record(EventKind::Famine, Index, {}, Actor::OfFaction(Place.Owner), Place.People, Place.Woe);
	}
	if (Place.Owner != kNone && !bFighting && Place.People > 60 && Place.Unrest > 550 && Chance((Place.Unrest - 550) / 450.0 * 0.05 * S.Tuning.Resistance))
	{
		RiseUp(Index);
	}

	SpreadRumours(Index);
	if (Day % kSightingDays == 0)
	{
		Place.Seen[size_t(Day / kSightingDays % kSightings)] = LookAt(Place);
	}
}

// ------------------------------------------------------------------ parties

bool World::IsFine(const Party& Group) const
{
	return S.Regions[size_t(Group.From)].Fine || S.Regions[size_t(Group.To)].Fine;
}

/** The caller fills the party, taking what it carries from somewhere. */
Party& World::Send(PartyKind Kind, i32 Owner, i32 From, i32 Goal)
{
	Party New;
	New.Self = S.NextId++;
	New.Kind = Kind;
	New.Owner = Owner;
	New.Home = New.From = New.To = From;
	New.Goal = Goal;
	S.Parties.push_back(New);
	NextLeg(S.Parties.back(), S.Now);
	return S.Parties.back();
}

void World::NextLeg(Party& Group, i64 StartHour)
{
	Group.From = Group.To;
	if (Group.From != Group.Goal)
	{
		Group.To = Towards[size_t(Group.From * RegionCount() + Group.Goal)];
	}
	Group.DepartHour = Group.CheckedTo = StartHour;
	Group.ArriveHour = StartHour + std::max(1, TravelHours(Group.From, Group.To));
}

void World::StepParty(i32 Index)
{
	Party Group = S.Parties[size_t(Index)]; // a copy, because arriving can send out others
	for (;;)
	{
		Rob(Group);
		if (S.Now < Group.ArriveHour)
		{
			break;
		}
		if (!Arrive(Group))
		{
			Group.Count = 0;
			break;
		}
	}
	S.Parties[size_t(Index)] = Group;
}

/** Robbers watch the road. The chance for a whole journey is the same however often this is asked. */
void World::Rob(Party& Group)
{
	const i64 Until = std::min(S.Now, Group.ArriveHour);
	if (Until <= Group.CheckedTo || Group.Kind != PartyKind::Caravan)
	{
		return;
	}
	const double Danger = (S.Regions[size_t(Group.From)].Danger + S.Regions[size_t(Group.To)].Danger) / 2000.0;
	const double Risk = Close(0.018 * Danger * Danger, double(Until - Group.CheckedTo));
	Group.CheckedTo = Until;
	i32 Robbed = 0;
	for (i32 Van = 0; Van < Group.Count; ++Van)
	{
		Robbed += Chance(Risk);
	}
	if (Robbed == 0)
	{
		return;
	}
	// The robbers live here, so the goods stay here.
	const i32 At = (Until - Group.DepartHour) * 2 > Group.ArriveHour - Group.DepartHour ? Group.To : Group.From;
	Region& Place = S.Regions[size_t(At)];
	double Worth = 0;
	for (i32 G = 0; G < kGoods; ++G)
	{
		const i64 Taken = Group.Cargo[size_t(G)] * Robbed / Group.Count;
		Group.Cargo[size_t(G)] -= Taken;
		Place.Goods[size_t(G)] += Taken;
		Worth += double(Taken) * kBasePrice[G];
	}
	for (i32 Van = 0; Van < Robbed; ++Van)
	{
		Die(Group.People, Between(0, 2));
	}
	if (Worth >= 1 && S.Day() - Place.RobbedDay >= 45) // people stop talking about every single one
	{
		Place.RobbedDay = S.Day();
		Group.Cause = Record(EventKind::CaravanLost, At, {}, Actor::OfFaction(Group.Owner), i64(Worth), Place.Woe);
	}
}

void World::Unload(Party& Group, Region& Place)
{
	for (size_t G = 0; G < size_t(kGoods); ++G)
	{
		Place.Goods[G] += Group.Cargo[G];
		Group.Cargo[G] = 0;
	}
}

/** Everyone settles where they are. */
void World::Disband(Party& Group, i32 At)
{
	Region& Place = S.Regions[size_t(At)];
	Unload(Group, Place);
	Place.People += Group.People + Group.Soldiers;
	Group.People = Group.Soldiers = 0;
}

void World::GoHome(Party& Group)
{
	Group.Returning = true;
	Group.Goal = Group.Home;
	NextLeg(Group, Group.ArriveHour);
}

/** Returns whether the party goes on. If not, everyone and everything in it has found a place. */
bool World::Arrive(Party& Group)
{
	const i32 At = Group.To;
	if (At != Group.Goal)
	{
		NextLeg(Group, Group.ArriveHour);
		return true;
	}
	Region& Place = S.Regions[size_t(At)];
	const bool bOwnerLives = Group.Owner != kNone && S.Factions[size_t(Group.Owner)].Alive;
	switch (Group.Kind)
	{
	case PartyKind::Caravan:
	{
		if (Group.Returning)
		{
			Disband(Group, At);
			return false;
		}
		double Purse = 0;
		for (i32 G = 0; G < kGoods; ++G)
		{
			Purse += double(Group.Cargo[size_t(G)]) * PriceAt(Place, G);
		}
		Unload(Group, Place);
		const Region& Home = S.Regions[size_t(Group.Home)];
		i32 Buy = kNone;
		double Best = 1.05;
		for (i32 G = 0; G < kGoods; ++G)
		{
			const double Ratio = PriceAt(Home, G) / PriceAt(Place, G);
			if (Ratio > Best && double(Place.Goods[size_t(G)]) > DailyNeed(Place, G) * 5)
			{
				Best = Ratio;
				Buy = G;
			}
		}
		if (Buy != kNone && Purse > 0)
		{
			const auto What = size_t(Buy);
			const double Most = std::min(Purse / PriceAt(Place, Buy), 2 * kLoadValue / kBasePrice[Buy] * Group.Count);
			Group.Cargo[What] = std::min(i64(Most), i64(double(Place.Goods[What]) * 0.3));
			Place.Goods[What] -= Group.Cargo[What];
		}
		GoHome(Group);
		return true;
	}
	case PartyKind::Convoy:
		Unload(Group, Place);
		if (Group.Returning)
		{
			Disband(Group, At);
			return false;
		}
		GoHome(Group);
		return true;
	case PartyKind::Migrants:
		if (Place.People == 0)
		{
			Place.Homeland = Place.Owner;
		}
		Disband(Group, At);
		return false;
	case PartyKind::Settlers:
		if (bOwnerLives && Place.Owner == kNone)
		{
			const i32 Owner = Group.Owner;
			Place.Soldiers += Group.Soldiers;
			Group.Soldiers = 0;
			Disband(Group, At);
			Record(EventKind::Settled, At, Actor::OfFaction(Owner), {}, Place.People, Group.Cause);
			TakeRegion(At, Owner);
			return false;
		}
		if (bOwnerLives && Place.Owner == Group.Owner)
		{
			Place.Soldiers += Group.Soldiers;
			Group.Soldiers = 0;
		}
		Disband(Group, At);
		return false;
	case PartyKind::Troops:
		if (Group.Owner != kNone && Place.Owner == Group.Owner)
		{
			Place.Soldiers += Group.Soldiers;
			Group.Soldiers = 0;
		}
		else if (bOwnerLives && !Group.Returning && Group.Home != At && S.Regions[size_t(Group.Home)].Owner == Group.Owner)
		{
			GoHome(Group);
			return true;
		}
		else if (bOwnerLives && S.Factions[size_t(Group.Owner)].Capital != At)
		{
			Group.Home = S.Factions[size_t(Group.Owner)].Capital;
			GoHome(Group);
			return true;
		}
		Disband(Group, At);
		return false;
	case PartyKind::Army:
	case PartyKind::Raiders:
		if (!bOwnerLives)
		{
			Disband(Group, At);
		}
		else if (Group.Returning || Place.Owner == Group.Owner)
		{
			Group.Kind = PartyKind::Troops;
			Unload(Group, Place);
			return Arrive(Group);
		}
		else if (Group.Kind == PartyKind::Army)
		{
			return Assault(Group);
		}
		else if (const Pact* Deal = Place.Owner == kNone ? nullptr : &PactRef(Group.Owner, Place.Owner);
				 !Deal || Deal->Kind == PactKind::Alliance || ((Deal->Kind == PactKind::Truce || Deal->Kind == PactKind::Trade) && Deal->Since * kHoursPerDay >= Group.DepartHour))
		{
			Group.Kind = PartyKind::Troops; // a treaty was made, the land has passed to a friend, or everybody has left
			GoHome(Group);
			return true;
		}
		else
		{
			return Sack(Group);
		}
		return false;
	}
	return false;
}
}
