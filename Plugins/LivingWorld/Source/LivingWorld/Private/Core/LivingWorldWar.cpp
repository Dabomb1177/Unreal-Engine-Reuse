#include "Core/LivingWorldInternal.h"

namespace reuse::livingworld
{
namespace
{
constexpr double kBlows = 0.02;           // lost each hour for each enemy still standing
constexpr double kMilitia = 0.02;         // of the people take up arms for their home
constexpr double kAttackersBreak = 0.5;   // of those who came are left
constexpr double kDefendersBreak = 0.4;
constexpr double kLootPerRaider = 12;     // in units of food

i64 MilitiaOf(const Region& Place) { return i64(double(Place.People) * kMilitia * (1 - Place.Unrest / 1500.0)); }
double WallFactor(const Region& Place) { return 1.1 + 0.16 * Place.Walls; }
}

double World::Defence(const Region& Place) const
{
	return double(Place.Soldiers + MilitiaOf(Place)) * WallFactor(Place);
}

/** An army reached its target. Either all of its soldiers join a battle, or it turns back and this returns true. */
bool World::Assault(Party& Army)
{
	const Region& Place = S.Regions[size_t(Army.To)];
	const auto TurnBack = [&]
	{
		Army.Kind = PartyKind::Troops;
		GoHome(Army);
		return true;
	};
	for (Battle& Fight : S.Battles)
	{
		if (Fight.Over || Fight.Region != Army.To)
		{
			continue;
		}
		if (Fight.Attacker != Army.Owner)
		{
			return TurnBack();
		}
		Fight.Soldiers += Army.Soldiers;
		Fight.Brought += Army.Soldiers;
		return false;
	}
	if (Place.Owner != kNone && PactBetween(Army.Owner, Place.Owner) != PactKind::War)
	{
		return TurnBack(); // peace was made, or the land changed hands, while it marched
	}
	Battle Fight;
	Fight.Self = S.NextId++;
	Fight.Region = Army.To;
	Fight.Attacker = Army.Owner;
	Fight.Home = Army.Home;
	Fight.Soldiers = Fight.Brought = Army.Soldiers;
	Fight.Militia = MilitiaOf(Place);
	Fight.Defended = Place.Soldiers + Fight.Militia;
	Fight.StartHour = Fight.FoughtTo = Army.ArriveHour;
	Fight.Commander = Army.Commander;
	Fight.Cause = Army.Cause;
	S.Battles.push_back(Fight);
	return false;
}

void World::StepBattle(i32 Index)
{
	for (;;)
	{
		Battle& Fight = S.Battles[size_t(Index)];
		const Region& Place = S.Regions[size_t(Fight.Region)];
		if (!S.Factions[size_t(Fight.Attacker)].Alive || Place.Owner == Fight.Attacker ||
			(!Fight.Uprising && Place.Owner != kNone && PactBetween(Fight.Attacker, Place.Owner) != PactKind::War))
		{
			EndBattle(Index, Outcome::CalledOff);
			return;
		}
		if (Fight.FoughtTo >= S.Now)
		{
			return;
		}
		++Fight.FoughtTo;
		FightRound(Fight);
		const i64 Held = Place.Soldiers + Fight.Militia;
		if (Fight.Soldiers == 0 || double(Fight.Soldiers) <= double(Fight.Brought) * kAttackersBreak)
		{
			EndBattle(Index, Outcome::Lost);
			return;
		}
		if (Held == 0 || double(Held) <= double(Fight.Defended) * kDefendersBreak)
		{
			EndBattle(Index, Outcome::Won);
			return;
		}
	}
}

void World::FightRound(Battle& Fight)
{
	Region& Place = S.Regions[size_t(Fight.Region)];
	const i64 Held = Place.Soldiers + Fight.Militia;
	// Someone falls every few hours even in the smallest fight, so every battle ends.
	const i64 Fallen = std::min(Held, Round(std::max(0.4, kBlows * double(Fight.Soldiers) / WallFactor(Place) * (0.7 + 0.6 * Unit()))));
	Die(Fight.Soldiers, Round(std::max(0.2, kBlows * double(Held) * (0.7 + 0.6 * Unit()))));
	const i64 Guards = Held > 0 ? std::min(Place.Soldiers, Round(double(Fallen) * double(Place.Soldiers) / double(Held))) : 0;
	const i64 Townsfolk = std::min(Fallen - Guards, Fight.Militia);
	Die(Place.Soldiers, Guards);
	Fight.Militia -= Townsfolk;
	Die(Place.People, Townsfolk + Round(double(Townsfolk) * 0.5));
	Place.Ruin = std::min(1000, Place.Ruin + 4);
}

void World::EndBattle(i32 Index, Outcome Result)
{
	S.Battles[size_t(Index)].Over = true;
	const Battle Fight = S.Battles[size_t(Index)];
	Region& Place = S.Regions[size_t(Fight.Region)];
	const i32 Defender = Place.Owner;
	const Actor By = Actor::OfFaction(Fight.Attacker), To = Actor::OfFaction(Defender);
	const bool bWon = Result == Outcome::Won;
	const i64 Losses = Fight.Brought - Fight.Soldiers;

	if (Result != Outcome::CalledOff && Defender != kNone && !Fight.Uprising)
	{
		Pact& War = PactRef(Fight.Attacker, Defender);
		const auto Tire = [&War](bool bUpper, i32 By1000) { War.Weary[bUpper] = std::min(1000, War.Weary[bUpper] + By1000); };
		Tire(Fight.Attacker > Defender, bWon ? 40 : 140);
		Tire(Defender > Fight.Attacker, bWon ? 160 : 30);
	}
	if (Result != Outcome::CalledOff && Place.Walls > 0 && Chance(0.6))
	{
		--Place.Walls;
	}
	if (bWon)
	{
		// The defenders who are left march to their nearest other land, or go home.
		i32 Refuge = kNone;
		for (i32 R = 0; R < RegionCount(); ++R)
		{
			if (R != Fight.Region && Defender != kNone && S.Regions[size_t(R)].Owner == Defender &&
				(Refuge == kNone || TravelHours(Fight.Region, R) < TravelHours(Fight.Region, Refuge)))
			{
				Refuge = R;
			}
		}
		const i64 Left = Place.Soldiers;
		Place.Soldiers = Fight.Soldiers;
		if (Refuge != kNone && Left > 0)
		{
			Party& Remnant = Send(PartyKind::Troops, Defender, Fight.Region, Refuge);
			Remnant.Home = Refuge;
			Remnant.Returning = true;
			Remnant.Soldiers = Left;
		}
		else
		{
			Place.People += Left;
		}
		const bool bNew = S.Factions[size_t(Fight.Attacker)].PeakRegions == 0;
		const Id Because = bNew ? Record(S.Factions[size_t(Fight.Attacker)].EndedDay >= 0 ? EventKind::Restored : EventKind::Founded,
									  Fight.Region, By, To, Place.People, Fight.Cause, 0, S.Factions[size_t(Fight.Attacker)].Leader)
								: Record(EventKind::Conquest, Fight.Region, By, To, Fight.Defended, Fight.Cause, 0, Fight.Commander);
		if (bNew)
		{
			S.Factions[size_t(Fight.Attacker)].Origin = Because;
			S.Factions[size_t(Fight.Attacker)].EndedDay = -1;
		}
		Place.Woe = Because;
		TakeRegion(Fight.Region, Fight.Attacker);
		// War takes notable lives on the losing side. The leader dies last, so that nobody succeeds who dies here too.
		std::vector<Id> Fallen;
		for (const Person& P : S.People)
		{
			if (Defender != kNone && !P.Dead && P.Faction == Defender && P.Region == Fight.Region && Chance(0.3))
			{
				Fallen.insert(P.Self == S.Factions[size_t(Defender)].Leader ? Fallen.end() : Fallen.begin(), P.Self);
			}
		}
		for (const Id Who : Fallen)
		{
			Kill(Who, EventKind::FellInBattle, By, Fight.Region, Because, false);
		}
		if (Defender != kNone)
		{
			CheckAlive(Defender, Because, Fight.Attacker);
		}
		return;
	}

	const bool bAlive = S.Factions[size_t(Fight.Attacker)].Alive;
	if (Fight.Uprising)
	{
		Place.People += Fight.Soldiers;
		if (Result == Outcome::CalledOff)
		{
			CheckAlive(Fight.Attacker, Fight.Cause, kNone);
			return;
		}
		Place.Unrest = std::min(Place.Unrest, 300);
		const Id Because = Record(EventKind::RebellionCrushed, Fight.Region, To, By, Losses, Fight.Cause);
		if (const Person* Leader = FindPerson(Fight.Commander); Leader && !Leader->Dead && Chance(0.5))
		{
			Kill(Fight.Commander, EventKind::FellInBattle, To, Fight.Region, Because, false);
		}
		CheckAlive(Fight.Attacker, Because, Defender);
		return;
	}
	if (Fight.Soldiers > 0)
	{
		Party& Retreat = Send(PartyKind::Troops, Fight.Attacker, Fight.Region, Fight.Home);
		Retreat.Home = Fight.Home;
		Retreat.Returning = true;
		Retreat.Soldiers = Fight.Soldiers;
	}
	if (bAlive && Result == Outcome::Lost)
	{
		const Id Because = Record(EventKind::AssaultRepelled, Fight.Region, To, By, Losses, Fight.Cause, 0, Fight.Commander);
		if (const Person* Leader = FindPerson(Fight.Commander); Leader && !Leader->Dead && Chance(0.25))
		{
			Kill(Fight.Commander, EventKind::FellInBattle, To, Fight.Region, Because, false);
		}
	}
	if (bAlive)
	{
		CheckAlive(Fight.Attacker, Fight.Cause, Defender);
	}
}

/** Raiders take what is worth most at home. Returns whether any are left to go home. */
bool World::Sack(Party& Raiders)
{
	Region& Place = S.Regions[size_t(Raiders.To)];
	const i32 Victim = Place.Owner;
	const Actor By = Actor::OfFaction(Raiders.Owner), To = Actor::OfFaction(Victim);
	const bool bWon = Chance(WinChance(double(Raiders.Soldiers), Defence(Place) * 0.3));
	Die(Raiders.Soldiers, Round(double(Raiders.Soldiers) * (bWon ? 0.06 : 0.35)));
	if (bWon)
	{
		Die(Place.People, Round(double(Raiders.Soldiers) * 0.12));
		double Room = double(Raiders.Soldiers) * kLootPerRaider, Worth = 0;
		std::array<i32, kGoods> Order{0, 1, 2, 3, 4};
		const Region& Home = S.Regions[size_t(Raiders.Home)];
		std::array<double, kGoods> Wish;
		for (i32 G = 0; G < kGoods; ++G)
		{
			Wish[size_t(G)] = PriceAt(Home, G) / kBasePrice[G];
		}
		std::stable_sort(Order.begin(), Order.end(), [&](i32 L, i32 R) { return Wish[size_t(L)] > Wish[size_t(R)]; });
		for (const i32 G : Order)
		{
			const i64 Taken = std::min(i64(Room / kBasePrice[G]), Place.Goods[size_t(G)] / 4);
			Raiders.Cargo[size_t(G)] += Taken;
			Place.Goods[size_t(G)] -= Taken;
			Room -= double(Taken) * kBasePrice[G];
			Worth += double(Taken) * kBasePrice[G];
		}
		const bool bSecret = Chance(0.35 - NatureOf(Raiders.Owner).Honour * 0.002);
		const Id Because = Record(EventKind::Raid, Raiders.To, By, To, std::max<i64>(1, i64(Worth)), Raiders.Cause, 0, 0, bSecret);
		if (Place.Hunger > 100 || Worth > double(Place.People) * 3)
		{
			Place.Woe = Because;
		}
	}
	else
	{
		Record(EventKind::RaidRepelled, Raiders.To, By, To, Raiders.Soldiers, Raiders.Cause);
	}
	if (Raiders.Soldiers == 0)
	{
		Unload(Raiders, Place);
		return false;
	}
	GoHome(Raiders);
	return true;
}

void World::TakeRegion(i32 Index, i32 NewOwner)
{
	Region& Place = S.Regions[size_t(Index)];
	Place.Owner = NewOwner;
	Place.TakenDay = S.Day();
	Faction& Power = S.Factions[size_t(NewOwner)];
	if (Place.Homeland == kNone || Place.Homeland == NewOwner)
	{
		Place.Homeland = NewOwner;
		Place.Unrest = std::min(Place.Unrest, 250);
	}
	else
	{
		Place.Unrest = std::min(1000, Place.Unrest + 200);
	}
	Power.PeakRegions = std::max(Power.PeakRegions, 1);
	if (Power.Capital == kNone || S.Regions[size_t(Power.Capital)].Owner != NewOwner)
	{
		Power.Capital = Index;
	}
}

/** The people of a region fight for a new faction, or for the one they still feel part of. */
i64 World::RiseUp(i32 Index, Actor Rouser, bool Secret, Id* Call)
{
	Region& Place = S.Regions[size_t(Index)];
	const i32 Rulers = Place.Owner;
	const i64 Rebels = i64(double(Place.People) * 0.13 * Place.Unrest / 1000);
	if (Rebels < 5)
	{
		return 0;
	}
	// Someone with a grudge or a lost cause may lead them.
	Id Leader = 0;
	for (const Person& P : S.People)
	{
		if (!P.Dead && P.Faction == kNone && P.Past != Rulers && P.Region == Index)
		{
			Leader = P.Self;
		}
	}
	i32 Cause = Place.Homeland;
	if (const i32 Lost = Leader ? FindPerson(Leader)->Past : kNone; Lost != kNone && S.Factions[size_t(Lost)].Falls < kMostFalls && (Cause == Rulers || Cause == kNone))
	{
		Cause = Lost;
	}
	if (Cause == kNone || Cause == Rulers)
	{
		Cause = AddFaction(Rulers, Index, Leader);
	}
	else if (!S.Factions[size_t(Cause)].Alive)
	{
		Cause = AddFaction(Cause, Index, Leader);
	}
	if (Cause == kNone || Cause == Rulers)
	{
		return 0;
	}
	Id Because = Place.Woe;
	if (Rouser)
	{
		Because = *Call = Record(EventKind::PlayerRoused, Index, Rouser, Actor::OfFaction(Rulers), Rebels, Place.Woe, 0, 0, Secret);
	}
	Battle Fight;
	Fight.Self = S.NextId++;
	Fight.Region = Fight.Home = Index;
	Fight.Attacker = Cause;
	Fight.Soldiers = Fight.Brought = Rebels;
	Fight.Defended = Place.Soldiers;
	Fight.StartHour = Fight.FoughtTo = S.Now;
	Fight.Commander = S.Factions[size_t(Cause)].PeakRegions == 0 ? S.Factions[size_t(Cause)].Leader : Leader;
	Fight.Uprising = true;
	Place.People -= Rebels;
	Fight.Cause = Record(EventKind::Rebellion, Index, Actor::OfFaction(Cause), Actor::OfFaction(Rulers), Rebels, Because, 0, Fight.Commander);
	S.Battles.push_back(Fight);
	return Rebels;
}

/**
 * Creates a faction that broke away from Parent, or brings Parent back if it is dead. When every
 * place for a faction is used, a dead one returns under its old name. Returns kNone if that fails.
 */
i32 World::AddFaction(i32 Parent, i32 At, Id Founder)
{
	i32 Index = kNone;
	const bool bRevive = Parent != kNone && !S.Factions[size_t(Parent)].Alive;
	if (bRevive)
	{
		Index = Parent;
	}
	else if (FactionCount() < S.Tuning.MaxFactions)
	{
		Faction New;
		New.Name = NewName(1);
		New.Parent = Parent;
		S.Factions.push_back(std::move(New));
		Index = FactionCount() - 1;
		for (Faction& F : S.Factions)
		{
			F.Views.resize(S.Factions.size());
			F.Pacts.resize(S.Factions.size());
		}
		for (Player& P : S.Players)
		{
			P.Views.resize(S.Factions.size());
			P.Standing.resize(S.Factions.size());
		}
	}
	else
	{
		i64 Oldest = S.Day() + 1;
		for (i32 F = 0; F < FactionCount(); ++F)
		{
			if (!S.Factions[size_t(F)].Alive && S.Factions[size_t(F)].EndedDay < Oldest)
			{
				Oldest = S.Factions[size_t(F)].EndedDay;
				Index = F;
			}
		}
	}
	if (Index == kNone)
	{
		return kNone;
	}
	Faction& Power = S.Factions[size_t(Index)];
	Power.Alive = true;
	Power.Capital = At;
	Power.FoundedDay = S.Day();
	Power.Regions = Power.PeakRegions = 0;
	Power.PeakDay = S.Day();
	Power.Restless = 300;
	for (i32 F = 0; F < FactionCount(); ++F)
	{
		// Old scores died with the old faction, but not what its enemies did to it.
		S.Factions[size_t(F)].Views[size_t(Index)] = {};
		if (F != Index)
		{
			PactRef(F, Index) = {};
		}
	}
	Person* Leader = Founder ? PersonRef(Founder) : nullptr;
	for (Person& P : S.People)
	{
		// Exiles come back.
		if (!P.Dead && P.Faction == kNone && P.Past == Index)
		{
			P.Faction = Index;
			P.Region = At;
			P.Job = Role::Commander;
			Leader = Leader ? Leader : &P;
		}
	}
	if (!Leader)
	{
		if (S.Regions[size_t(At)].People < 20)
		{
			Power.Alive = false;
			return kNone;
		}
		--S.Regions[size_t(At)].People;
		Leader = &AddPerson(Index, At, Role::Leader, Between(24, 50));
	}
	Leader->Faction = Index;
	Leader->Region = At;
	Leader->Job = Role::Leader;
	S.Factions[size_t(Index)].Leader = Leader->Self;
	return Index;
}

/** A faction without land and without a fight for some is over. */
void World::CheckAlive(i32 Index, Id Cause, i32 Killer)
{
	Faction& Power = S.Factions[size_t(Index)];
	i32 Best = kNone;
	bool bHasCapital = false;
	for (i32 R = 0; R < RegionCount(); ++R)
	{
		if (S.Regions[size_t(R)].Owner == Index)
		{
			bHasCapital |= R == Power.Capital;
			Best = Best == kNone || S.Regions[size_t(R)].People > S.Regions[size_t(Best)].People ? R : Best;
		}
	}
	if (Best != kNone)
	{
		Power.Capital = bHasCapital ? Power.Capital : Best;
		return;
	}
	const bool bFighting = std::any_of(S.Battles.begin(), S.Battles.end(), [Index](const Battle& B) { return !B.Over && B.Attacker == Index; });
	if (!Power.Alive || bFighting)
	{
		return;
	}
	Power.Alive = false;
	Power.EndedDay = S.Day();
	Power.Regions = 0;
	Id End = 0;
	if (Power.PeakRegions > 0)
	{
		if (++Power.Falls >= kMostFalls)
		{
			for (Region& Place : S.Regions)
			{
				Place.Homeland = Place.Homeland == Index ? kNone : Place.Homeland;
			}
		}
		End = Record(EventKind::Destroyed, Power.Capital, Actor::OfFaction(Killer), Actor::OfFaction(Index), Power.PeakRegions, Cause, 0, Power.Leader);
	}
	Exile(Index, Killer, End);
	for (i32 F = 0; F < FactionCount(); ++F)
	{
		if (F != Index)
		{
			PactRef(F, Index) = {};
		}
	}
}
}
