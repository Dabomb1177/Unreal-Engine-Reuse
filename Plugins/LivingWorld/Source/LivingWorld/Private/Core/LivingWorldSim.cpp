#include "Core/LivingWorldSim.h"
#include "Core/LivingWorldInternal.h"

namespace reuse::livingworld
{
// ------------------------------------------------------------------ numbers

std::uint32_t World::Next()
{
	S.Random += 0x9e3779b97f4a7c15ull;
	return std::uint32_t(Mix(S.Random) >> 32);
}

i32 World::Between(i32 Low, i32 High)
{
	return High <= Low ? Low : Low + i32((u64(Next()) * u64(High - Low + 1)) >> 32);
}

i64 World::Round(double Value) { return i64(std::floor(Value + Unit())); }

// ------------------------------------------------------------------ time

void World::AddHours(i64 Hours)
{
	S.Until = std::min(S.Until + std::clamp<i64>(Hours, 0, kMostHours), kMostHours);
}

void World::Run(i64 Hours)
{
	AddHours(Hours);
	while (StepOne())
	{
	}
}

CatchUpResult World::CatchUp(i64 Hours, i32 MaxDays)
{
	Hours = std::max<i64>(Hours, 0);
	const i64 Before = S.Until;
	AddHours(std::min(Hours, i64(std::max(MaxDays, 0)) * kHoursPerDay));
	return {S.Until - Before, Hours - (S.Until - Before)};
}

bool World::AnythingFine() const
{
	return std::any_of(S.Regions.begin(), S.Regions.end(), [](const Region& R) { return R.Fine; });
}

bool World::StepOne()
{
	for (;;)
	{
		if (S.Phase == i32(Work::Count))
		{
			if (S.Now >= S.Until)
			{
				return false;
			}
			const i64 NextDay = (S.Now / kHoursPerDay + 1) * kHoursPerDay;
			S.Now = AnythingFine() ? S.Now + 1 : std::min(S.Until, NextDay);
			S.Phase = S.Index = 0;
		}
		while (S.Index < UnitCount())
		{
			if (DoUnit(S.Index++))
			{
				return true;
			}
		}
		S.Index = 0;
		if (S.Phase == i32(Work::FineBattles) || S.Phase == i32(Work::End))
		{
			std::erase_if(S.Parties, [](const Party& P) { return P.Count == 0; });
			std::erase_if(S.Battles, [](const Battle& B) { return B.Over; });
		}
		S.Phase = S.Phase == i32(Work::FineBattles) && !IsDay() ? i32(Work::Count) : S.Phase + 1;
	}
}

i32 World::UnitCount() const
{
	switch (Work(S.Phase))
	{
	case Work::FineRegions:
	case Work::Regions:
	case Work::Places: return RegionCount();
	case Work::FineParties:
	case Work::Parties: return i32(S.Parties.size());
	case Work::FineBattles:
	case Work::Battles: return i32(S.Battles.size());
	case Work::Councils: return FactionCount();
	case Work::People: return i32(S.People.size());
	default: return 1;
	}
}

/** Returns whether there was anything to do. */
bool World::DoUnit(i32 Index)
{
	const auto At = size_t(Index);
	switch (Work(S.Phase))
	{
	case Work::FineRegions:
	case Work::Regions:
		if (S.Regions[At].SteppedTo >= S.Now || (S.Phase == i32(Work::FineRegions) && !S.Regions[At].Fine))
		{
			return false;
		}
		StepRegion(Index);
		return true;
	case Work::FineParties:
	case Work::Parties:
		if (S.Parties[At].Count == 0 || (S.Phase == i32(Work::FineParties) && !IsFine(S.Parties[At])))
		{
			return false;
		}
		StepParty(Index);
		return true;
	case Work::FineBattles:
	case Work::Battles:
		if (S.Battles[At].Over || (S.Phase == i32(Work::FineBattles) && !S.Regions[size_t(S.Battles[At].Region)].Fine))
		{
			return false;
		}
		StepBattle(Index);
		return true;
	case Work::Places: DailyRegion(Index); return true;
	case Work::Couriers: DeliverCouriers(); return true;
	case Work::Councils:
		if (!S.Factions[At].Alive || (S.Day() + Index) % S.Tuning.CouncilDays != 0)
		{
			return false;
		}
		Council(Index);
		return true;
	case Work::People:
		if (S.People[At].Dead)
		{
			return false;
		}
		StepPerson(Index);
		return true;
	default: EndDay(); return true;
	}
}

void World::EndDay()
{
	for (Faction& F : S.Factions)
	{
		F.Regions = 0;
	}
	for (const Region& R : S.Regions)
	{
		if (R.Owner != kNone)
		{
			++S.Factions[size_t(R.Owner)].Regions;
		}
	}
	for (i32 F = 0; F < FactionCount(); ++F)
	{
		Faction& Power = S.Factions[size_t(F)];
		if (Power.Alive && Power.Regions == 0)
		{
			CheckAlive(F, 0, kNone);
		}
		if (!Power.Alive)
		{
			continue;
		}
		if (Power.Regions > Power.PeakRegions)
		{
			Power.PeakRegions = Power.Regions;
			Power.PeakDay = S.Day();
		}
		i32 Wars = 0;
		for (i32 Other = 0; Other < FactionCount(); ++Other)
		{
			Pact& Deal = Other == F ? Power.Pacts[size_t(F)] : PactRef(F, Other);
			if (Deal.Kind == PactKind::War)
			{
				++Wars;
				Deal.Weary[F > Other] = std::min(1000, Deal.Weary[F > Other] + 6);
			}
			else if (Deal.Kind == PactKind::Truce && Deal.Until <= S.Day())
			{
				Deal.Kind = PactKind::None;
			}
		}
		// Peace breeds ambition; war uses it up.
		Power.Restless = std::clamp(Power.Restless + (Wars ? -8 : i32(Round(3 + NatureOf(F).Aggression * 0.02))), 0, 1000);
		KeepCourt(F);
	}
	std::erase_if(S.Misbeliefs, [this](const Misbelief& M) { return S.Day() - M.Day > 240 || !S.Factions[size_t(M.Faction)].Alive; });
	if (i32(S.Events.size()) > S.Tuning.MaxEvents)
	{
		PruneEvents();
	}
	if (S.Day() % 30 == 0)
	{
		PrunePeople();
	}
}

// ------------------------------------------------------------------ level of detail

void World::SetFocus(std::span<const i32> RegionsNearPlayers)
{
	std::array<bool, kMaxRegions> Wanted{};
	for (const i32 R : RegionsNearPlayers)
	{
		if (R >= 0 && R < RegionCount())
		{
			Wanted[size_t(R)] = true;
		}
	}
	bool bFiner = false, bCoarser = false;
	for (size_t R = 0; R < S.Regions.size(); ++R)
	{
		bFiner |= Wanted[R] && !S.Regions[R].Fine;
		bCoarser |= !Wanted[R] && S.Regions[R].Fine;
		S.Regions[R].Fine = Wanted[R];
	}
	if (bFiner)
	{
		SplitParties();
	}
	if (bCoarser)
	{
		MergeParties();
	}
}

void World::SplitParties()
{
	constexpr i32 kPieces = 12;
	const size_t Known = S.Parties.size();
	for (size_t P = 0; P < Known; ++P)
	{
		const i32 Pieces = std::min(S.Parties[P].Count, kPieces);
		if (Pieces < 2 || !IsFine(S.Parties[P]) || S.Parties.size() >= size_t(kMostParties))
		{
			continue;
		}
		const Party Whole = S.Parties[P];
		for (i32 Part = 0; Part < Pieces; ++Part)
		{
			const auto Share = [&](i64 Total) { return Total * (Part + 1) / Pieces - Total * Part / Pieces; };
			Party One = Whole;
			One.Count = i32(Share(Whole.Count));
			One.People = Share(Whole.People);
			One.Soldiers = Share(Whole.Soldiers);
			for (size_t G = 0; G < size_t(kGoods); ++G)
			{
				One.Cargo[G] = Share(Whole.Cargo[G]);
			}
			// They left over the course of a day, so they are spread along the road.
			const i64 Offset = std::min(i64(24) * (2 * Part + 1) / (2 * Pieces) - 12, S.Now - One.DepartHour);
			One.DepartHour += Offset;
			One.ArriveHour += Offset;
			One.CheckedTo = std::clamp(One.CheckedTo, One.DepartHour, One.ArriveHour);
			if (Part == 0)
			{
				S.Parties[P] = One;
			}
			else
			{
				One.Self = S.NextId++;
				S.Parties.push_back(One);
			}
		}
	}
}

void World::MergeParties()
{
	const auto Key = [this](size_t P)
	{
		const Party& G = S.Parties[P];
		return std::tuple(G.Owner, G.Home, G.From, G.To, G.Returning, G.ArriveHour / kHoursPerDay, G.Self);
	};
	std::vector<size_t> Loose;
	for (size_t P = 0; P < S.Parties.size(); ++P)
	{
		if (S.Parties[P].Kind == PartyKind::Caravan && S.Parties[P].Count > 0 && !IsFine(S.Parties[P]))
		{
			Loose.push_back(P);
		}
	}
	std::sort(Loose.begin(), Loose.end(), [&](size_t L, size_t R) { return Key(L) < Key(R); });
	for (size_t First = 0; First < Loose.size();)
	{
		Party& Sum = S.Parties[Loose[First]];
		i64 Depart = 0, Arrive = 0, Checked = 0;
		i32 Count = 0;
		size_t Last = First;
		for (; Last < Loose.size(); ++Last)
		{
			Party& One = S.Parties[Loose[Last]];
			if (std::tie(One.Owner, One.Home, One.From, One.To, One.Returning) != std::tie(Sum.Owner, Sum.Home, Sum.From, Sum.To, Sum.Returning) ||
				One.ArriveHour / kHoursPerDay != Sum.ArriveHour / kHoursPerDay)
			{
				break;
			}
			Depart += One.DepartHour * One.Count;
			Arrive += One.ArriveHour * One.Count;
			Checked += One.CheckedTo * One.Count;
			Count += One.Count;
			if (Last != First)
			{
				Sum.People += One.People;
				Sum.Soldiers += One.Soldiers;
				for (size_t G = 0; G < size_t(kGoods); ++G)
				{
					Sum.Cargo[G] += One.Cargo[G];
				}
				One.Count = 0;
			}
		}
		if (Last - First > 1)
		{
			Sum.Count = Count;
			Sum.DepartHour = Depart / Count;
			Sum.ArriveHour = std::max(Arrive / Count, Sum.DepartHour + 1);
			Sum.CheckedTo = std::clamp(Checked / Count, Sum.DepartHour, Sum.ArriveHour);
		}
		First = Last;
	}
}

// ------------------------------------------------------------------ queries

double World::Price(i32 Region, Good What) const
{
	return Region >= 0 && Region < RegionCount() && i32(What) < kGoods ? PriceAt(S.Regions[size_t(Region)], i32(What)) : 0;
}

i32 World::TravelHours(i32 From, i32 To) const
{
	const i32 N = RegionCount();
	return From >= 0 && From < N && To >= 0 && To < N ? Shortest[size_t(From * N + To)] : kNone;
}

std::span<const i32> World::Neighbours(i32 Region) const
{
	if (Region < 0 || Region >= RegionCount())
	{
		return {};
	}
	const auto At = size_t(Region);
	return std::span(Links).subspan(size_t(LinkStart[At]), size_t(LinkStart[At + 1] - LinkStart[At]));
}

const Event* World::FindEvent(Id Wanted) const { return FindById(S.Events, Wanted); }
const Person* World::FindPerson(Id Wanted) const { return FindById(S.People, Wanted); }
Person* World::PersonRef(Id Wanted) { return FindById(S.People, Wanted); }

const Party* World::FindParty(Id Wanted) const
{
	const Party* Found = FindById(S.Parties, Wanted);
	return Found && Found->Count ? Found : nullptr;
}

void World::CountAll(Stock& Goods, i64& People) const
{
	Goods = {};
	People = 0;
	const auto Add = [&Goods](const Stock& More)
	{
		for (size_t G = 0; G < size_t(kGoods); ++G)
		{
			Goods[G] += More[G];
		}
	};
	for (const Region& R : S.Regions)
	{
		Add(R.Goods);
		People += R.People + R.Soldiers;
	}
	for (const Party& P : S.Parties)
	{
		if (P.Count)
		{
			Add(P.Cargo);
			People += P.People + P.Soldiers;
		}
	}
	for (const Battle& B : S.Battles)
	{
		People += B.Over ? 0 : B.Soldiers;
	}
	for (const Person& P : S.People)
	{
		People += !P.Dead;
	}
}

// ------------------------------------------------------------------ players

namespace
{
constexpr size_t kLongestKey = 128;
}

i32 World::FindPlayer(std::string_view Key) const
{
	Key = Key.substr(0, kLongestKey);
	for (size_t P = 0; P < S.Players.size(); ++P)
	{
		if (!Key.empty() && S.Players[P].Key == Key)
		{
			return i32(P);
		}
	}
	return kNone;
}

i32 World::FindOrAddPlayer(std::string_view Key, std::string_view Name)
{
	Key = Key.substr(0, kLongestKey);
	const i32 Known = FindPlayer(Key);
	if (Known != kNone)
	{
		Player& Back = S.Players[size_t(Known)];
		Back.LastSeenDay = S.Day();
		Back.Name = Name.empty() ? Back.Name : Shorten(Name, 64);
	}
	if (Known != kNone || Key.empty())
	{
		return Known;
	}
	Player New{.Key = std::string(Key), .Name = Shorten(Name, 64), .Views = std::vector<View>(S.Factions.size()),
		.Standing = std::vector<std::int8_t>(S.Factions.size()), .LastSeenDay = S.Day()};
	if (S.Players.size() < size_t(kMaxPlayers))
	{
		S.Players.push_back(std::move(New));
		return i32(S.Players.size()) - 1;
	}
	// Everyone has a place already. Reuse that of the player who has been away for longest, of those nobody in the world remembers.
	std::array<bool, kMaxPlayers> Remembered{};
	const auto Mark = [&Remembered](Actor Who)
	{
		if (Who.Kind == ActorKind::Player)
		{
			Remembered[Who.Ref] = true;
		}
	};
	for (const Event& E : S.Events)
	{
		Mark(E.By);
		Mark(E.To);
		Mark(E.Blamed);
	}
	for (const Person& P : S.People)
	{
		std::for_each(P.Memories.begin(), P.Memories.end(), [&](const Memory& M) { Mark(M.About); });
	}
	for (const Region& R : S.Regions)
	{
		std::for_each(R.Rumours.begin(), R.Rumours.end(), [&](const Rumour& M) { Mark(M.Blamed); });
	}
	for (const Misbelief& M : S.Misbeliefs)
	{
		Mark(M.Blamed);
	}
	i32 Oldest = kNone;
	for (size_t P = 0; P < S.Players.size(); ++P)
	{
		if (!Remembered[P] && (Oldest == kNone || S.Players[P].LastSeenDay < S.Players[size_t(Oldest)].LastSeenDay))
		{
			Oldest = i32(P);
		}
	}
	if (Oldest != kNone)
	{
		S.Players[size_t(Oldest)] = std::move(New);
	}
	return Oldest;
}

bool World::NameRegion(i32 Region, std::string_view Name)
{
	if (Region < 0 || Region >= RegionCount() || Name.empty())
	{
		return false;
	}
	S.Regions[size_t(Region)].Name = Shorten(Name, 64);
	return true;
}

i32 World::ChooseLand(std::span<const i32> Near, std::span<const i32> Taken) const
{
	i32 Best = kNone, Least = 0;
	for (i32 R = 0; R < RegionCount(); ++R)
	{
		if (std::find(Taken.begin(), Taken.end(), R) != Taken.end())
		{
			continue;
		}
		i32 Closest = 1 << 20;
		for (const i32 Known : Near)
		{
			const i32 Hours = TravelHours(R, Known);
			Closest = Hours == kNone ? Closest : std::min(Closest, Hours);
		}
		if (Best == kNone || Closest < Least)
		{
			Best = R;
			Least = Closest;
		}
	}
	return Best;
}

bool World::SetDanger(i32 Region, i32 PerMille)
{
	if (Region < 0 || Region >= RegionCount())
	{
		return false;
	}
	S.Regions[size_t(Region)].Danger = std::clamp(PerMille, 0, 1000);
	return true;
}

DeedOutcome World::Report(const Deed& What)
{
	const auto Fail = [](DeedResult Why) { return DeedOutcome{Why, 0, 0}; };
	if (What.Player < 0 || What.Player >= i32(S.Players.size()))
	{
		return Fail(DeedResult::NoSuchPlayer);
	}
	const Actor Doer = Actor::OfPlayer(What.Player);
	S.Players[size_t(What.Player)].LastSeenDay = S.Day();
	const bool bRegion = What.Region >= 0 && What.Region < RegionCount();
	Region* Place = bRegion ? &S.Regions[size_t(What.Region)] : nullptr;
	const auto Lives = [this](i32 F) { return F >= 0 && F < FactionCount() && S.Factions[size_t(F)].Alive; };
	const bool bSecret = !What.Witnessed;
	const auto Done = [](Id Because, i64 Amount) { return DeedOutcome{DeedResult::Done, Because, Amount}; };

	switch (What.Kind)
	{
	case DeedKind::GiveGoods:
	case DeedKind::TakeGoods:
	{
		if (!Place || i32(What.What) >= kGoods)
		{
			return Fail(DeedResult::NoSuchTarget);
		}
		const bool bGive = What.Kind == DeedKind::GiveGoods;
		i64& Held = Place->Goods[size_t(What.What)];
		const i64 Amount = bGive ? std::min(What.Amount, kMostGoods / 1000) : std::min(What.Amount, Held);
		if (Amount <= 0 || Held + Amount > kMostGoods)
		{
			return Fail(DeedResult::BadAmount);
		}
		const i64 Worth = std::max<i64>(1, i64(double(Amount) * PriceAt(*Place, i32(What.What))));
		Held += bGive ? Amount : -Amount;
		(bGive ? S.Book.FromPlayers : S.Book.ToPlayers)[size_t(What.What)] += Amount;
		return Done(Record(bGive ? EventKind::PlayerGave : EventKind::PlayerStole, What.Region, Doer,
						Actor::OfFaction(Place->Owner), Worth, bGive ? Place->Woe : 0, 0, 0, bSecret), Amount);
	}
	case DeedKind::KillSoldiers:
	{
		if (!Place)
		{
			return Fail(DeedResult::NoSuchTarget);
		}
		i64* Side = What.Faction == kNone || What.Faction == Place->Owner ? &Place->Soldiers : nullptr;
		i32 Victim = Place->Owner;
		for (Battle& Fight : S.Battles)
		{
			if (!Fight.Over && Fight.Region == What.Region && Fight.Attacker == What.Faction)
			{
				Side = &Fight.Soldiers;
				Victim = Fight.Attacker;
			}
		}
		if (!Side)
		{
			return Fail(DeedResult::NoSuchTarget); // they have left, or the battle is over
		}
		const i64 Amount = std::min(What.Amount, *Side);
		if (Amount <= 0)
		{
			return Fail(DeedResult::BadAmount);
		}
		Die(*Side, Amount);
		return Done(Record(EventKind::PlayerKilled, What.Region, Doer, Actor::OfFaction(Victim), Amount, 0, 0, 0, bSecret), Amount);
	}
	case DeedKind::KillPerson:
	case DeedKind::SavePerson:
	{
		const Person* Target = FindPerson(What.Person);
		if (!Target || Target->Dead)
		{
			return Fail(DeedResult::NoSuchTarget);
		}
		if (What.Kind == DeedKind::KillPerson)
		{
			Kill(What.Person, EventKind::PlayerKilledNotable, Doer, Target->Region, 0, bSecret);
			return Done(PersonRef(What.Person)->Death, 1);
		}
		const Id Because = Record(EventKind::PlayerSaved, Target->Region, Doer, Actor::OfPerson(What.Person), 1, 0, 0, What.Person, bSecret);
		Remember(*PersonRef(What.Person), Doer, 600, Because);
		return Done(Because, 1);
	}
	case DeedKind::SecureRegion:
	{
		if (!Place)
		{
			return Fail(DeedResult::NoSuchTarget);
		}
		const i32 Amount = i32(std::clamp<i64>(What.Amount, 0, Place->Danger));
		if (Amount == 0)
		{
			return Fail(DeedResult::BadAmount);
		}
		Place->Danger -= Amount;
		return Done(Record(EventKind::PlayerSecured, What.Region, Doer, Actor::OfFaction(Place->Owner), Amount, 0, 0, 0, bSecret), Amount);
	}
	case DeedKind::DestroyParty:
	{
		Party* Target = FindById(S.Parties, What.Party);
		if (!Target || Target->Count == 0)
		{
			return Fail(DeedResult::NoSuchTarget);
		}
		const i64 Dead = Target->People + Target->Soldiers;
		const i32 Owner = Target->Owner, At = Target->To;
		const Id Commander = Target->Commander;
		Die(Target->People, Target->People);
		Die(Target->Soldiers, Target->Soldiers);
		for (size_t G = 0; G < size_t(kGoods); ++G)
		{
			S.Book.ToPlayers[G] += Target->Cargo[G];
			Target->Cargo[G] = 0;
		}
		Target->Count = 0;
		const Id Because = Record(EventKind::PlayerKilled, At, Doer, Actor::OfFaction(Owner), Dead, 0, 0, 0, bSecret);
		if (const Person* Leader = FindPerson(Commander); Leader && !Leader->Dead)
		{
			Kill(Commander, EventKind::PlayerKilledNotable, Doer, At, Because, bSecret);
		}
		return Done(Because, Dead);
	}
	case DeedKind::RevealTruth:
	{
		for (size_t M = 0; M < S.Misbeliefs.size(); ++M)
		{
			if (S.Misbeliefs[M].Event == What.Event && S.Misbeliefs[M].Faction == What.Faction)
			{
				const Id Because = Record(EventKind::PlayerRevealed, S.Factions[size_t(What.Faction)].Capital, Doer,
					Actor::OfFaction(What.Faction), 1, What.Event);
				Reveal(i32(M));
				return Done(Because, 1);
			}
		}
		return Fail(DeedResult::NoSuchTarget);
	}
	case DeedKind::MakePeace:
	{
		const i32 One = What.Faction, Other = What.OtherFaction;
		if (!Lives(One) || !Lives(Other) || One == Other || PactBetween(One, Other) != PactKind::War)
		{
			return Fail(DeedResult::NoSuchTarget);
		}
		const auto Willing = [&](i32 Me, i32 Them) { return PeaceUtility(Me, Them) + 25 + AttitudeToPlayer(Me, What.Player) * 0.06 > 0; };
		if (!Willing(One, Other) || !Willing(Other, One))
		{
			return Fail(DeedResult::Refused);
		}
		const Id Because = Record(EventKind::PlayerMediated, S.Factions[size_t(One)].Capital, Doer, Actor::OfFaction(One), 1, PactRef(One, Other).Cause);
		Feel(Other, Doer, 150, Because);
		EndWar(One, Other, Because);
		return Done(Because, 1);
	}
	case DeedKind::RaiseRebellion:
	{
		if (!Place || Place->Owner == kNone)
		{
			return Fail(DeedResult::NoSuchTarget);
		}
		Id Call = 0;
		const bool bContent = Place->Unrest < kReadyToRise;
		const bool bFighting = std::any_of(S.Battles.begin(), S.Battles.end(), [&](const Battle& B) { return !B.Over && B.Region == What.Region; });
		const i64 Rebels = bContent || bFighting ? 0 : RiseUp(What.Region, Doer, bSecret, &Call);
		return Rebels > 0 ? Done(Call, Rebels) : Fail(DeedResult::Refused);
	}
	}
	return Fail(DeedResult::NoSuchTarget);
}
}
