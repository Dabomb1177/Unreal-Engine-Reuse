#include "Core/LivingWorldInternal.h"

#include <bit>
#include <limits>
#include <type_traits>

namespace reuse::livingworld
{
namespace
{
constexpr std::uint32_t kMagic = 0x444c574c; // LWLD
constexpr std::uint32_t kVersion = 2;
constexpr size_t kHeader = 16;

u64 Checksum(const std::uint8_t* Data, size_t Size)
{
	u64 Sum = 1469598103934665603ull;
	for (size_t B = 0; B < Size; ++B)
	{
		Sum = (Sum ^ Data[B]) * 1099511628211ull;
	}
	return Sum;
}

struct SaveWriter
{
	static constexpr bool bLoading = false;
	std::vector<std::uint8_t>& Out;

	bool Number(u64 Value)
	{
		for (; Value >= 0x80; Value >>= 7)
		{
			Out.push_back(std::uint8_t(Value | 0x80));
		}
		Out.push_back(std::uint8_t(Value));
		return true;
	}
};

struct SaveReader
{
	static constexpr bool bLoading = true;
	const std::uint8_t* At;
	const std::uint8_t* End;
	bool bOk = true;

	bool Number(u64& Value)
	{
		Value = 0;
		for (i32 Shift = 0; bOk && Shift < 64; Shift += 7)
		{
			if (At == End)
			{
				break;
			}
			const std::uint8_t Byte = *At++;
			Value |= u64(Byte & 0x7f) << Shift;
			if (!(Byte & 0x80))
			{
				return true;
			}
		}
		Value = 0;
		return bOk = false;
	}
};

// Small numbers of either sign take one byte.
u64 Fold(i64 Value) { return u64(Value) << 1 ^ u64(Value >> 63); }
i64 Unfold(u64 Value) { return i64(Value >> 1) ^ -i64(Value & 1); }

template <class A, class T>
	requires std::is_arithmetic_v<T> || std::is_enum_v<T>
void Io(A& Ar, T& Value)
{
	if constexpr (std::is_enum_v<T>)
	{
		auto Raw = std::underlying_type_t<T>(Value);
		Io(Ar, Raw);
		Value = T(Raw);
	}
	else if constexpr (std::is_same_v<T, double>)
	{
		u64 Bits = std::bit_cast<u64>(Value);
		Io(Ar, Bits);
		Value = std::bit_cast<double>(Bits);
	}
	else if constexpr (A::bLoading)
	{
		u64 Raw = 0;
		Ar.Number(Raw);
		if constexpr (std::is_same_v<T, bool>)
		{
			Ar.bOk &= Raw < 2;
			Value = Raw == 1;
		}
		else if constexpr (std::is_signed_v<T>)
		{
			const i64 Wide = Unfold(Raw);
			Ar.bOk &= Wide >= std::numeric_limits<T>::min() && Wide <= std::numeric_limits<T>::max();
			Value = T(Wide);
		}
		else
		{
			Ar.bOk &= Raw <= std::numeric_limits<T>::max();
			Value = T(Raw);
		}
	}
	else if constexpr (std::is_signed_v<T>)
	{
		Ar.Number(Fold(Value));
	}
	else
	{
		Ar.Number(u64(Value));
	}
}

template <class A> void Io(A& Ar, std::string& Value)
{
	u64 Size = Value.size();
	Io(Ar, Size);
	if constexpr (A::bLoading)
	{
		if (!Ar.bOk || Size > 256 || Size > u64(Ar.End - Ar.At))
		{
			Ar.bOk = false;
			return;
		}
		Value.assign(reinterpret_cast<const char*>(Ar.At), size_t(Size));
		Ar.At += Size;
	}
	else
	{
		Ar.Out.insert(Ar.Out.end(), Value.begin(), Value.end());
	}
}

template <class A, class T, size_t N> void Io(A& Ar, std::array<T, N>& Values);
template <class A, class T> void Io(A& Ar, std::vector<T>& Values);

template <class A, class... T> void All(A& Ar, T&... Values) { (Io(Ar, Values), ...); }

template <class A> void Io(A& Ar, Rules& V)
{
	All(Ar, V.Aggression, V.Trade, V.Calamities, V.Resistance, V.RumourSpeed, V.RumourError, V.DaysPerYear, V.CouncilDays, V.MaxFactions, V.MaxEvents);
}
template <class A> void Io(A& Ar, Actor& V) { All(Ar, V.Kind, V.Ref); }
template <class A> void Io(A& Ar, Event& V)
{
	All(Ar, V.Self, V.Hour, V.Kind, V.Region, V.By, V.To, V.Sides, V.Blamed, V.Person, V.Amount, V.Causes, V.Force, V.Weight, V.HeardBy, V.Secret,
		V.Mistaken);
}
template <class A> void Io(A& Ar, Rumour& V) { All(Ar, V.Event, V.Blamed, V.Amount, V.Strength, V.Hops, V.HeardDay); }
template <class A> void Io(A& Ar, Sighting& V) { All(Ar, V.Owner, V.Soldiers, V.People, V.Food, V.Walls, V.Hunger); }
template <class A> void Io(A& Ar, Region& V)
{
	All(Ar, V.Name, V.X, V.Y, V.Owner, V.Homeland, V.People, V.Soldiers, V.Goods, V.Yield, V.Labour, V.Land, V.Walls, V.Works, V.Stores, V.Hunger, V.Want,
		V.Unrest, V.Danger, V.Ruin, V.Wildness, V.BlightUntil, V.FamineDay, V.RobbedDay, V.TakenDay, V.SteppedTo, V.Woe, V.Fine, V.Rumours, V.Seen);
}
template <class A> void Io(A& Ar, Road& V) { All(Ar, V.A, V.B, V.Hours); }
template <class A> void Io(A& Ar, Pact& V) { All(Ar, V.Kind, V.Since, V.Until, V.Cause, V.FirstStarted, V.Weary); }
template <class A> void Io(A& Ar, View& V) { All(Ar, V.Deeds, V.GrievanceWeight, V.FavourWeight, V.Grievance, V.Favour, V.SeenSoldiers, V.SeenRegions); }
template <class A> void Io(A& Ar, Faction& V)
{
	All(Ar, V.Name, V.Alive, V.Capital, V.Leader, V.Parent, V.Origin, V.FoundedDay, V.EndedDay, V.Regions, V.PeakRegions, V.PeakDay, V.Falls, V.Restless, V.Views, V.Pacts);
}
template <class A> void Io(A& Ar, Bond& V) { All(Ar, V.Person, V.Kind); }
template <class A> void Io(A& Ar, Memory& V) { All(Ar, V.About, V.Feeling, V.Event, V.Lost); }
template <class A> void Io(A& Ar, Traits& V) { All(Ar, V.Aggression, V.Greed, V.Honour, V.Caution, V.Kindness); }
template <class A> void Io(A& Ar, Person& V)
{
	All(Ar, V.Self, V.Name, V.Faction, V.Past, V.Region, V.Job, V.BornDay, V.DiedDay, V.Dead, V.Death, V.Nature, V.Bonds, V.Memories);
}
template <class A> void Io(A& Ar, Party& V)
{
	All(Ar, V.Self, V.Kind, V.Owner, V.Home, V.From, V.To, V.Goal, V.DepartHour, V.ArriveHour, V.CheckedTo, V.People, V.Soldiers, V.Cargo, V.Count, V.Returning,
		V.Commander, V.Cause);
}
template <class A> void Io(A& Ar, Battle& V)
{
	All(Ar, V.Self, V.Region, V.Attacker, V.Home, V.Soldiers, V.Brought, V.Defended, V.Militia, V.FoughtTo, V.StartHour, V.Commander, V.Cause, V.Uprising, V.Over);
}
template <class A> void Io(A& Ar, Courier& V) { All(Ar, V.Event, V.Faction, V.ArriveHour); }
template <class A> void Io(A& Ar, Misbelief& V) { All(Ar, V.Faction, V.Event, V.Blamed, V.Effect, V.Day); }
template <class A> void Io(A& Ar, Player& V) { All(Ar, V.Key, V.Name, V.Views, V.Standing, V.LastSeenDay); }
template <class A> void Io(A& Ar, Ledger& V) { All(Ar, V.StartGoods, V.Made, V.Used, V.Lost, V.FromPlayers, V.ToPlayers, V.StartPeople, V.Born, V.Died); }
template <class A> void Io(A& Ar, State& V)
{
	All(Ar, V.Tuning, V.Random, V.Now, V.Until, V.Phase, V.Index, V.NextId, V.Regions, V.Roads, V.Factions, V.People, V.Parties, V.Battles, V.Events, V.Couriers,
		V.Misbeliefs, V.Players, V.Book);
}

template <class A, class T, size_t N> void Io(A& Ar, std::array<T, N>& Values)
{
	for (T& Value : Values)
	{
		Io(Ar, Value);
	}
}

template <class A, class T> void Io(A& Ar, std::vector<T>& Values)
{
	u64 Size = Values.size();
	Io(Ar, Size);
	if constexpr (A::bLoading)
	{
		// Every item takes at least one byte, so a false size cannot make this allocate much.
		if (!Ar.bOk || Size > u64(Ar.End - Ar.At) || Size > 100'000)
		{
			Ar.bOk = false;
			return;
		}
		Values.clear();
		for (u64 Item = 0; Item < Size && Ar.bOk; ++Item)
		{
			Io(Ar, Values.emplace_back());
		}
	}
	else
	{
		for (T& Value : Values)
		{
			Io(Ar, Value);
		}
	}
}
}

std::vector<std::uint8_t> World::Save() const
{
	std::vector<std::uint8_t> Out(kHeader);
	SaveWriter Ar{Out};
	Io(Ar, const_cast<State&>(S)); // a writer only reads
	const u64 Sum = Checksum(Out.data() + kHeader, Out.size() - kHeader);
	for (size_t B = 0; B < 4; ++B)
	{
		Out[B] = std::uint8_t(kMagic >> (8 * B));
		Out[4 + B] = std::uint8_t(kVersion >> (8 * B));
	}
	for (size_t B = 0; B < 8; ++B)
	{
		Out[8 + B] = std::uint8_t(Sum >> (8 * B));
	}
	return Out;
}

u64 World::Hash() const
{
	const std::vector<std::uint8_t> Data = Save();
	return Checksum(Data.data(), Data.size());
}

bool World::Load(std::span<const std::uint8_t> Data)
{
	if (Data.size() < kHeader)
	{
		return false;
	}
	std::uint32_t Magic = 0, Version = 0;
	u64 Sum = 0;
	for (size_t B = 0; B < 4; ++B)
	{
		Magic |= std::uint32_t(Data[B]) << (8 * B);
		Version |= std::uint32_t(Data[4 + B]) << (8 * B);
	}
	for (size_t B = 0; B < 8; ++B)
	{
		Sum |= u64(Data[8 + B]) << (8 * B);
	}
	const std::uint8_t* Body = Data.data() + kHeader;
	if (Magic != kMagic || Version != kVersion || Sum != Checksum(Body, Data.size() - kHeader))
	{
		return false;
	}
	State New;
	SaveReader Ar{Body, Data.data() + Data.size()};
	Io(Ar, New);
	if (!Ar.bOk || Ar.At != Ar.End)
	{
		return false;
	}
	std::swap(S, New);
	if (!Validate())
	{
		std::swap(S, New);
		return false;
	}
	BuildDerived();
	return true;
}

bool World::Validate(std::string* Why) const
{
	const char* Problem = nullptr;
	const auto Must = [&Problem](bool bTrue, const char* What)
	{
		Problem = Problem || bTrue ? Problem : What;
		return bTrue;
	};
	const auto Within = [](auto Value, i64 Low, i64 High) { return i64(Value) >= Low && i64(Value) <= High; };
	const i32 Regions = RegionCount(), Factions = FactionCount();
	const auto IsRegion = [&](i32 R) { return R >= 0 && R < Regions; };
	const auto IsFaction = [&](i32 F) { return F >= 0 && F < Factions; };
	const auto MaybeRegion = [&](i32 R) { return R == kNone || IsRegion(R); };
	const auto MaybeFaction = [&](i32 F) { return F == kNone || IsFaction(F); };
	const auto MaybeEvent = [&](Id E) { return !E || FindEvent(E); };
	const auto MaybePerson = [&](Id P) { return !P || FindPerson(P); };
	const auto IsActor = [&](Actor A)
	{
		switch (A.Kind)
		{
		case ActorKind::Nobody: return A.Ref == 0;
		case ActorKind::Faction: return A.Ref < S.Factions.size();
		case ActorKind::Player: return A.Ref < S.Players.size();
		case ActorKind::Person: return FindPerson(A.Ref) != nullptr;
		}
		return false;
	};
	const auto IsStock = [&](const Stock& Held, i64 Most) { return std::all_of(Held.begin(), Held.end(), [&](i64 V) { return Within(V, 0, Most); }); };
	const auto Sorted = [&](const auto& List)
	{
		Id Last = 0;
		for (const auto& Item : List)
		{
			if (Item.Self <= Last || Item.Self >= S.NextId)
			{
				return false;
			}
			Last = Item.Self;
		}
		return true;
	};
	const auto IsView = [&](const View& V)
	{
		return Within(V.Deeds, -1'000'000, 1'000'000) && Within(V.GrievanceWeight, 0, 1'000'000) && Within(V.FavourWeight, 0, 1'000'000) && MaybeEvent(V.Grievance) &&
			MaybeEvent(V.Favour) && Within(V.SeenSoldiers, 0, kMostPeople * 1000) && Within(V.SeenRegions, 0, kMaxRegions);
	};

	const Rules& T = S.Tuning;
	for (const double Value : {T.Aggression, T.Trade, T.Calamities, T.Resistance, T.RumourSpeed, T.RumourError})
	{
		Must(Value >= 0 && Value <= 4, "a rule is out of range");
	}
	Must(Within(T.DaysPerYear, 4, 400) && Within(T.CouncilDays, 1, 30) && Within(T.MaxFactions, 4, kMaxFactions) && Within(T.MaxEvents, 200, 20000), "a rule is out of range");
	Must(Within(Regions, 2, kMaxRegions) && Within(Factions, 1, T.MaxFactions) && S.Players.size() <= size_t(kMaxPlayers), "wrong number of regions, factions or players");
	Must(Within(S.Now, 0, kMostHours) && Within(S.Until, S.Now, kMostHours), "wrong time");
	Must(Within(S.Phase, 0, i32(Work::Count)) && Within(S.Index, 0, 1 << 24), "wrong step");
	Must(S.NextId < 0xf0000000u, "no more ids");
	Must(Sorted(S.Events) && Sorted(S.People) && Sorted(S.Parties) && Sorted(S.Battles), "ids are not in order");
	Must(S.Roads.size() <= size_t(kMaxRegions * kMaxRegions / 2) && S.Misbeliefs.size() <= 256, "too many roads or misbeliefs");
	if (!Problem)
	{
		std::vector<i32> Part(S.Regions.size());
		for (size_t R = 0; R < Part.size(); ++R)
		{
			Part[R] = i32(R);
		}
		for (bool bChanged = true; bChanged && !Problem;)
		{
			bChanged = false;
			for (const Road& R : S.Roads)
			{
				if (!Must(IsRegion(R.A) && IsRegion(R.B) && R.A < R.B && Within(R.Hours, 1, 240), "wrong road"))
				{
					break;
				}
				i32& One = Part[size_t(R.A)];
				i32& Two = Part[size_t(R.B)];
				bChanged |= One != Two;
				One = Two = std::min(One, Two);
			}
		}
		Must(std::all_of(Part.begin(), Part.end(), [](i32 P) { return P == 0; }), "the map is not connected");
	}
	for (const Region& R : S.Regions)
	{
		Must(MaybeFaction(R.Owner) && MaybeFaction(R.Homeland), "a region has an unknown owner");
		Must(R.Owner == kNone || !IsFaction(R.Owner) || S.Factions[size_t(R.Owner)].Alive, "a dead faction owns a region");
		Must(R.Owner != kNone || R.Soldiers == 0, "soldiers without a faction");
		Must(Within(R.People, 0, kMostPeople) && Within(R.Soldiers, 0, kMostPeople) && IsStock(R.Goods, 2 * kMostGoods), "wrong amount in a region");
		for (size_t G = 0; G < size_t(kGoods); ++G)
		{
			Must(Within(R.Yield[G], 0, 100'000) && Within(R.Labour[G], 0, 1000), "wrong production");
		}
		Must(Within(R.Land, 1, 20'000'000) && Within(R.Walls, 0, kMaxLevel) && Within(R.Works, 0, kMaxLevel) && Within(R.Stores, 0, kMaxLevel), "wrong land or buildings");
		for (const i32 Value : {R.Hunger, R.Want, R.Unrest, R.Danger, R.Ruin, R.Wildness})
		{
			Must(Within(Value, 0, 1000), "a per mille value is out of range");
		}
		Must(Within(R.SteppedTo, std::max<i64>(0, S.Now - kHoursPerDay), S.Now) && Within(R.BlightUntil, 0, kMostHours) && Within(R.FamineDay, -1000, kMostHours) && Within(R.RobbedDay, -1000, kMostHours) &&
				Within(R.TakenDay, 0, kMostHours) && Within(R.X, -200'000'000, 200'000'000) && Within(R.Y, -200'000'000, 200'000'000), "wrong time or place in a region");
		Must(MaybeEvent(R.Woe), "a region points to an unknown event");
		Must(R.Rumours.size() <= 16, "too many rumours");
		for (const Rumour& M : R.Rumours)
		{
			Must(M.Event && MaybeEvent(M.Event) && IsActor(M.Blamed) && Within(M.Amount, 0, kMostGoods) && Within(M.Strength, 1, 1000) && Within(M.Hops, 0, 1 << 20) &&
					Within(M.HeardDay, 0, S.Day()), "wrong rumour");
		}
		for (const Sighting& M : R.Seen)
		{
			Must(MaybeFaction(M.Owner) && Within(M.Soldiers, 0, kMostPeople) && Within(M.People, 0, kMostPeople) && Within(M.Food, 0, 2 * kMostGoods) &&
					Within(M.Walls, 0, kMaxLevel) && Within(M.Hunger, 0, 1000), "wrong sighting");
		}
	}
	for (i32 F = 0; F < Factions; ++F)
	{
		const Faction& Power = S.Factions[size_t(F)];
		Must(Power.Views.size() == S.Factions.size() && Power.Pacts.size() == S.Factions.size(), "wrong number of relations");
		Must(IsRegion(Power.Capital) && MaybeFaction(Power.Parent) && MaybePerson(Power.Leader) && MaybeEvent(Power.Origin), "a faction points to something unknown");
		Must(Within(Power.Regions, 0, Regions) && Within(Power.PeakRegions, 0, Regions) && Within(Power.Restless, 0, 1000) && Within(Power.FoundedDay, 0, kMostHours) &&
				Within(Power.EndedDay, -1, kMostHours) && Within(Power.PeakDay, 0, kMostHours) && Power.Falls >= 0, "wrong value in a faction");
		Must(std::all_of(Power.Views.begin(), Power.Views.end(), IsView), "wrong opinion");
		for (size_t Other = 0; Other < Power.Pacts.size() && !Problem; ++Other)
		{
			const Pact& P = Power.Pacts[Other];
			Must(P.Kind <= PactKind::War && Within(P.Since, 0, kMostHours) && Within(P.Until, 0, kMostHours) && MaybeEvent(P.Cause) && Within(P.Weary[0], 0, 1000) &&
					Within(P.Weary[1], 0, 1000), "wrong pact");
			Must(P.Kind == PactKind::None || (i32(Other) > F && Power.Alive && S.Factions[Other].Alive), "a pact with the dead");
		}
	}
	for (const Person& P : S.People)
	{
		Must(MaybeFaction(P.Faction) && MaybeFaction(P.Past) && IsRegion(P.Region) && P.Job <= Role::Steward && MaybeEvent(P.Death), "a person points to something unknown");
		Must(Within(P.BornDay, -1'000'000, kMostHours) && Within(P.DiedDay, -1, kMostHours) && P.Bonds.size() <= 8 && P.Memories.size() <= 8, "wrong value in a person");
		for (const i32 Trait : {P.Nature.Aggression, P.Nature.Greed, P.Nature.Honour, P.Nature.Caution, P.Nature.Kindness})
		{
			Must(Within(Trait, -100, 100), "wrong trait");
		}
		for (const Bond& B : P.Bonds)
		{
			Must(B.Person && MaybePerson(B.Person) && B.Kind <= BondKind::Rival, "wrong bond");
		}
		for (const Memory& M : P.Memories)
		{
			Must(M.About && IsActor(M.About) && Within(M.Feeling, -1000, 1000) && MaybeEvent(M.Event) && M.Lost <= Tie::Friend, "wrong memory");
		}
	}
	for (const Party& P : S.Parties)
	{
		Must(P.Kind <= PartyKind::Troops && MaybeFaction(P.Owner) && IsRegion(P.Home) && IsRegion(P.From) && IsRegion(P.To) && IsRegion(P.Goal), "a party points to something unknown");
		Must(P.Owner != kNone || (P.Kind != PartyKind::Army && P.Kind != PartyKind::Raiders && P.Soldiers == 0), "an army without a faction");
		Must(Within(P.DepartHour, -100, S.Now) && Within(P.ArriveHour, P.DepartHour + 1, P.DepartHour + 100'000) && Within(P.CheckedTo, P.DepartHour, P.ArriveHour), "wrong time in a party");
		Must(Within(P.People, 0, kMostPeople) && Within(P.Soldiers, 0, kMostPeople) && IsStock(P.Cargo, kMostGoods) && Within(P.Count, 0, 1'000'000), "wrong amount in a party");
		Must(MaybePerson(P.Commander) && MaybeEvent(P.Cause), "a party points to something unknown");
	}
	for (const Battle& B : S.Battles)
	{
		Must(IsRegion(B.Region) && IsRegion(B.Home) && IsFaction(B.Attacker) && MaybePerson(B.Commander) && MaybeEvent(B.Cause), "a battle points to something unknown");
		Must(Within(B.Soldiers, 0, kMostPeople) && Within(B.Brought, 0, kMostPeople) && Within(B.Defended, 0, kMostPeople) && Within(B.Militia, 0, kMostPeople), "wrong amount in a battle");
		Must(Within(B.FoughtTo, S.Now - 1000, S.Now) && Within(B.StartHour, -100, B.FoughtTo), "wrong time in a battle");
	}
	for (const Event& E : S.Events)
	{
		Must(E.Kind < EventKind::Count && MaybeRegion(E.Region) && IsActor(E.By) && IsActor(E.To) && IsActor(E.Blamed) && MaybeFaction(E.Sides[0]) &&
				MaybeFaction(E.Sides[1]) && MaybePerson(E.Person), "an event points to something unknown");
		Must(Within(E.Hour, 0, S.Now) && Within(E.Amount, 0, 2 * kMostGoods * kGoods * 12) && Within(E.Weight, 0, 1000) && Within(E.Force, 0, 2000), "wrong value in an event");
		Must(E.Causes[0] || !E.Causes[1], "causes are not in order");
		for (const Id Cause : E.Causes)
		{
			Must(!Cause || (Cause < E.Self && FindEvent(Cause)), "an event has a false cause");
		}
	}
	for (const Courier& C : S.Couriers)
	{
		Must(IsFaction(C.Faction) && (!C.Event || FindEvent(C.Event)) && Within(C.ArriveHour, 0, S.Now + 100'000), "wrong courier");
	}
	for (const Misbelief& M : S.Misbeliefs)
	{
		Must(IsFaction(M.Faction) && FindEvent(M.Event) && IsActor(M.Blamed) && M.Blamed && Within(M.Effect, -2000, 2000) && Within(M.Day, 0, S.Day()), "wrong misbelief");
	}
	for (const Player& P : S.Players)
	{
		Must(!P.Key.empty() && P.Views.size() == S.Factions.size() && P.Standing.size() == S.Factions.size() && Within(P.LastSeenDay, 0, S.Day()), "wrong player");
		Must(std::all_of(P.Views.begin(), P.Views.end(), IsView), "wrong opinion of a player");
		Must(std::all_of(P.Standing.begin(), P.Standing.end(), [&](std::int8_t V) { return Within(V, -1, 1); }), "wrong standing of a player");
	}
	Stock Goods{};
	i64 People = 0;
	if (!Problem)
	{
		CountAll(Goods, People);
		for (size_t G = 0; G < size_t(kGoods); ++G)
		{
			const Ledger& B = S.Book;
			const u64 Expected = u64(B.StartGoods[G]) + u64(B.Made[G]) + u64(B.FromPlayers[G]) - u64(B.Used[G]) - u64(B.Lost[G]) - u64(B.ToPlayers[G]);
			Must(u64(Goods[G]) == Expected, "goods appeared or disappeared");
		}
		Must(u64(People) == u64(S.Book.StartPeople) + u64(S.Book.Born) - u64(S.Book.Died), "people appeared or disappeared");
	}
	if (Problem && Why)
	{
		*Why = Problem;
	}
	return !Problem;
}
}
