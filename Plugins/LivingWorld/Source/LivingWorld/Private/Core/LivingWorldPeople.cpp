#include "Core/LivingWorldInternal.h"

namespace reuse::livingworld
{
namespace
{
constexpr size_t kMostMemories = 8;
constexpr size_t kMostBonds = 8;

bool Knows(const Person& Who, Id Other)
{
	return std::any_of(Who.Bonds.begin(), Who.Bonds.end(), [Other](const Bond& B) { return B.Person == Other; });
}
}

/** The caller has taken this person out of the population. The reference lasts until the next one is added. */
Person& World::AddPerson(i32 InFaction, i32 At, Role Job, i32 Age)
{
	Person New;
	New.Name = NewName(2);
	New.Self = S.NextId++;
	New.Faction = InFaction;
	New.Region = At;
	New.Job = Job;
	New.BornDay = S.Day() - i64(Age) * S.Tuning.DaysPerYear - Between(0, S.Tuning.DaysPerYear - 1);
	for (i32* Trait : {&New.Nature.Aggression, &New.Nature.Greed, &New.Nature.Honour, &New.Nature.Caution, &New.Nature.Kindness})
	{
		*Trait = (Between(-100, 100) + Between(-100, 100)) * 2 / 3;
		*Trait = std::clamp(*Trait, -100, 100);
	}
	S.People.push_back(std::move(New));
	return S.People.back();
}

/** Prefers someone with this job; the leader or anyone else will do. */
Id World::PickPerson(i32 InFaction, Role Job) const
{
	Id Any = 0;
	for (const Person& P : S.People)
	{
		if (!P.Dead && P.Faction == InFaction && InFaction != kNone)
		{
			if (P.Job == Job)
			{
				return P.Self;
			}
			Any = P.Self;
		}
	}
	return Any;
}

void World::Remember(Person& Who, Actor About, i32 Feeling, Id Because)
{
	if (!About || (About.Kind == ActorKind::Person && About.Ref == Who.Self))
	{
		return;
	}
	const auto Known = std::find_if(Who.Memories.begin(), Who.Memories.end(), [About](const Memory& M) { return M.About == About; });
	if (Known != Who.Memories.end())
	{
		Known->Event = std::abs(Feeling) >= std::abs(Known->Feeling) ? Because : Known->Event;
		Known->Feeling = std::clamp(Known->Feeling + Feeling, -1000, 1000);
		return;
	}
	const Memory New{About, std::clamp(Feeling, -1000, 1000), Because};
	if (Who.Memories.size() < kMostMemories)
	{
		Who.Memories.push_back(New);
		return;
	}
	Memory& Weakest = *std::min_element(Who.Memories.begin(), Who.Memories.end(),
		[](const Memory& L, const Memory& R) { return std::abs(L.Feeling) < std::abs(R.Feeling); });
	if (std::abs(Weakest.Feeling) < std::abs(Feeling))
	{
		Weakest = New;
	}
}

void World::StepPerson(i32 Index)
{
	const Id Self = S.People[size_t(Index)].Self;
	Person& Me = S.People[size_t(Index)];
	const double Age = double(S.Day() - Me.BornDay) / S.Tuning.DaysPerYear;
	const double Frail = std::max(0.0, Age - 45) / 10;
	if (Chance((0.004 + 0.012 * Frail * Frail) / S.Tuning.DaysPerYear))
	{
		Kill(Self, EventKind::DiedOfAge, {}, Me.Region, 0, false);
		return;
	}
	if ((S.Day() + Self) % 30 == 0)
	{
		for (Memory& M : Me.Memories)
		{
			M.Feeling = M.Feeling * 93 / 100;
		}
		std::erase_if(Me.Memories, [](const Memory& M) { return std::abs(M.Feeling) < 60; });
		std::erase_if(Me.Bonds, [this](const Bond& B) { const Person* P = FindPerson(B.Person); return !P || P->Dead; });
	}

	// Revenge.
	const auto Worst = std::min_element(Me.Memories.begin(), Me.Memories.end(), [](const Memory& L, const Memory& R) { return L.Feeling < R.Feeling; });
	if (Worst == Me.Memories.end() || Worst->Feeling > -350 || Age < 16 ||
		!Chance(0.0025 * -Worst->Feeling / 1000 * (1 + Me.Nature.Aggression / 150.0) * S.Tuning.Aggression))
	{
		return;
	}
	const Memory Grudge = *Worst;
	Worst->Feeling /= 2;
	if (Grudge.About.Kind == ActorKind::Player)
	{
		Record(EventKind::BountyPlaced, Me.Region, Actor::OfPerson(Self), Grudge.About, 0, Grudge.Event, 0, Self);
		return;
	}
	const Id Target = Grudge.About.Kind == ActorKind::Person ? Grudge.About.Ref
		: S.Factions[size_t(Grudge.About.Ref)].Alive		 ? S.Factions[size_t(Grudge.About.Ref)].Leader
															 : 0;
	const Person* Victim = FindPerson(Target);
	if (!Victim || Victim->Dead || Target == Self)
	{
		return;
	}
	const i32 At = Victim->Region, Side = Victim->Faction;
	if (Chance(0.4 - Victim->Nature.Caution * 0.001))
	{
		Kill(Target, EventKind::Murdered, Actor::OfPerson(Self), At, Grudge.Event, Chance(0.5));
		return;
	}
	const Id Failed = Record(EventKind::AttemptFailed, At, Actor::OfPerson(Self), Actor::OfPerson(Target), 0, Grudge.Event, 0, Self);
	Remember(*PersonRef(Target), Actor::OfPerson(Self), -500, Failed);
	if (Chance(0.4))
	{
		Kill(Self, EventKind::FellInBattle, Actor::OfFaction(Side), At, Failed, false);
	}
}

void World::Kill(Id Who, EventKind How, Actor By, i32 At, Id Cause, bool Secret)
{
	Person* Victim = PersonRef(Who);
	if (!Victim || Victim->Dead)
	{
		return;
	}
	Victim->Dead = true;
	Victim->DiedDay = S.Day();
	++S.Book.Died;
	const i32 Side = Victim->Faction;
	const Id Because = Record(How, At, By, Actor::OfPerson(Who), 1, Cause, 0, Who, Secret);
	Victim->Death = Because;
	const Actor Blamed = Secret ? Suspect(At, *FindEvent(Because)) : By;
	for (Person& P : S.People)
	{
		const auto Tie = std::find_if(P.Bonds.begin(), P.Bonds.end(), [Who](const Bond& B) { return B.Person == Who; });
		if (!P.Dead && Tie != P.Bonds.end() && Blamed)
		{
			Remember(P, Blamed, Tie->Kind == BondKind::Kin ? -750 : Tie->Kind == BondKind::Friend ? -500 : 200, Because);
		}
	}
	if (Side != kNone && S.Factions[size_t(Side)].Alive && S.Factions[size_t(Side)].Leader == Who)
	{
		Succeed(Side, Because);
	}
}

/** Someone takes over. In a large realm someone else may not accept that. */
void World::Succeed(i32 InFaction, Id Cause)
{
	const Person Old = *FindPerson(S.Factions[size_t(InFaction)].Leader);
	Id Heir = 0, Rival = 0;
	double Best = -1, Second = -1;
	for (const Person& P : S.People)
	{
		if (P.Dead || P.Faction != InFaction)
		{
			continue;
		}
		const double Claim = Unit() * 2 + (Knows(Old, P.Self) || Knows(P, Old.Self) ? 1.5 : 0) + (P.Job == Role::Commander ? 0.7 : 0);
		if (Claim > Best)
		{
			Second = Best;
			Rival = Heir;
			Best = Claim;
			Heir = P.Self;
		}
		else if (Claim > Second)
		{
			Second = Claim;
			Rival = P.Self;
		}
	}
	const i32 Capital = S.Factions[size_t(InFaction)].Capital;
	if (!Heir)
	{
		Region& Home = S.Regions[size_t(Capital)];
		if (Home.Owner != InFaction || Home.People == 0)
		{
			S.Factions[size_t(InFaction)].Leader = 0;
			return;
		}
		--Home.People;
		Heir = AddPerson(InFaction, Capital, Role::Leader, Between(24, 50)).Self;
	}
	S.Factions[size_t(InFaction)].Leader = Heir;
	Person& Chief = *PersonRef(Heir);
	Chief.Job = Role::Leader;
	Chief.Region = Capital;
	const Id Because = Record(EventKind::Succession, Capital, Actor::OfFaction(InFaction), {}, 0, Cause, 0, Heir);

	i32 Held = 0, Base = kNone;
	for (i32 R = 0; R < RegionCount(); ++R)
	{
		if (S.Regions[size_t(R)].Owner == InFaction)
		{
			++Held;
			Base = R != Capital && (Base == kNone || TravelHours(R, Capital) > TravelHours(Base, Capital)) ? R : Base;
		}
	}
	const double Split = (0.12 + 0.07 * (Held - 4) + 0.2 * (Best - Second < 0.4)) * S.Tuning.Resistance;
	if (!Rival || Base == kNone || Held < 4 || !Chance(std::min(0.75, Split)))
	{
		return;
	}
	const i32 Broken = AddFaction(InFaction, Base, Rival);
	if (Broken == kNone)
	{
		return;
	}
	i32 Taken = 0;
	for (i32 R = 0; R < RegionCount(); ++R)
	{
		Region& Place = S.Regions[size_t(R)];
		if (R == Base || (Place.Owner == InFaction && R != Capital && TravelHours(R, Base) < TravelHours(R, Capital) && Chance(0.85)))
		{
			Place.Owner = Broken;
			Place.TakenDay = S.Day();
			Place.Homeland = Place.Homeland == InFaction ? Broken : Place.Homeland;
			Place.Unrest = std::min(Place.Unrest, 200);
			++Taken;
		}
	}
	Faction& New = S.Factions[size_t(Broken)];
	New.Regions = New.PeakRegions = Taken;
	New.EndedDay = -1;
	New.Origin = Record(EventKind::Splintered, Base, Actor::OfFaction(Broken), Actor::OfFaction(InFaction), Taken, Because, 0, Rival);
	for (const auto& [One, Other] : {std::pair(Heir, Rival), std::pair(Rival, Heir)})
	{
		Person& P = *PersonRef(One);
		if (P.Bonds.size() < kMostBonds && !Knows(P, Other))
		{
			P.Bonds.push_back({Other, BondKind::Rival});
		}
	}
	if (Chance(0.6))
	{
		DeclareWar(InFaction, Broken, S.Factions[size_t(Broken)].Origin, 0);
	}
}

/** Notables follow their faction's land, and new ones rise from the people when too few are left. */
void World::KeepCourt(i32 InFaction)
{
	const i32 Capital = S.Factions[size_t(InFaction)].Capital;
	i32 Count = 0;
	std::array<bool, 4> Filled{};
	for (Person& P : S.People)
	{
		if (!P.Dead && P.Faction == InFaction)
		{
			++Count;
			Filled[size_t(P.Job)] = true;
			if (S.Regions[size_t(P.Region)].Owner != InFaction)
			{
				P.Region = Capital;
			}
		}
	}
	Region& Home = S.Regions[size_t(Capital)];
	if (Count >= 5 || Home.Owner != InFaction || Home.People < 40 || !Chance(Count < 3 ? 0.1 : 0.015))
	{
		return;
	}
	const Role Job = !Filled[1] ? Role::Commander : !Filled[2] ? Role::Envoy : Role::Steward;
	--Home.People;
	Person& New = AddPerson(InFaction, Capital, Job, Between(18, 28));
	if (Person* Chief = PersonRef(S.Factions[size_t(InFaction)].Leader); Chief && Chief->Bonds.size() < kMostBonds && Chance(0.6))
	{
		// A child of the leader, with the family name.
		if (const size_t Family = Chief->Name.rfind(' '); Family != std::string::npos)
		{
			const std::string Name = New.Name.substr(0, New.Name.find(' ')) + Chief->Name.substr(Family);
			if (std::none_of(S.People.begin(), S.People.end(), [&Name](const Person& P) { return P.Name == Name; }))
			{
				New.Name = Name;
			}
		}
		New.Bonds.push_back({Chief->Self, BondKind::Kin});
		Chief->Bonds.push_back({New.Self, BondKind::Kin});
	}
}

void World::Exile(i32 InFaction, i32 Killer, Id Because)
{
	for (Person& P : S.People)
	{
		if (!P.Dead && P.Faction == InFaction)
		{
			P.Faction = kNone;
			P.Past = InFaction;
			if (Because)
			{
				Remember(P, Actor::OfFaction(Killer), -600, Because);
			}
		}
	}
}
}
