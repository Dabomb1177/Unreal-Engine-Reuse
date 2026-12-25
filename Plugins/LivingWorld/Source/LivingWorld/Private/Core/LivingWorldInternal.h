#pragma once

#include "Core/LivingWorldSim.h"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <tuple>

namespace reuse::livingworld
{
/** The value of one unit, counted in units of food. */
constexpr double kBasePrice[kGoods] = {1, 12, 2.5, 8, 4};
constexpr i64 kMostGoods = 1'000'000'000'000;
constexpr i64 kMostPeople = 1'000'000'000;
constexpr i64 kMostHours = 24ll * 1'000'000;
constexpr i32 kMostParties = 4096;
constexpr i32 kMostFalls = 2; // after that nobody believes in the return of a faction any more
constexpr i32 kReadyToRise = 250; // the unrest at which people follow somebody who calls them to arms

/** What the world does each hour and each day, in order. */
enum class Work : i32
{
	FineRegions, FineParties, FineBattles, // every hour
	Regions, Parties, Battles, Places, Couriers, Councils, People, End, // every day
	Count // idle: the next step begins the next hour
};

struct EventMeta
{
	i32 Weight;
	i32 Feeling;       // what the one it was done to feels about the doer
	bool Mutual;       // both sides feel it
	/**
	 * Several ways to say it, separated by |. The first also has to make sense if nobody knows who did it.
	 * {by} {to} {at} {who} {pact} {n}, or {n:thing} for "1 thing" and "2 things".
	 * What is in [ ] is left out if somebody or some number in it is missing.
	 */
	const char* Text;
	const char* Alone; // when the doer or the other side is missing
};
const EventMeta& MetaOf(EventKind Kind);

/** Done quickly and by few, so that a story can name the wrong side. Everybody sees who holds a place and who is at war. */
inline bool CanBeMistaken(EventKind Kind)
{
	return Kind == EventKind::Raid || Kind == EventKind::Murdered || Kind == EventKind::AttemptFailed || Kind == EventKind::PlayerStole || Kind == EventKind::PlayerKilled ||
		Kind == EventKind::PlayerKilledNotable || Kind == EventKind::PlayerRoused;
}

/** The first bytes of a text, without cutting a UTF-8 character in half. */
inline std::string Shorten(std::string_view Text, size_t Most)
{
	if (Text.size() > Most)
	{
		while (Most > 0 && (std::uint8_t(Text[Most]) & 0xc0) == 0x80)
		{
			--Most;
		}
		Text = Text.substr(0, Most);
	}
	return std::string(Text);
}

inline i32 Clamp1000(double Value) { return i32(std::clamp(Value, 0.0, 1000.0)); }

inline u64 Mix(u64 Value)
{
	Value = (Value ^ (Value >> 30)) * 0xbf58476d1ce4e5b9ull;
	Value = (Value ^ (Value >> 27)) * 0x94d049bb133111ebull;
	return Value ^ (Value >> 31);
}

/** All lists with Ids are sorted by them, because Ids only grow and items are only appended. */
template <class T>
T* FindById(std::vector<T>& All, Id Wanted)
{
	const auto It = std::lower_bound(All.begin(), All.end(), Wanted, [](const T& Item, Id Value) { return Item.Self < Value; });
	return It != All.end() && It->Self == Wanted ? &*It : nullptr;
}
template <class T>
const T* FindById(const std::vector<T>& All, Id Wanted)
{
	return FindById(const_cast<std::vector<T>&>(All), Wanted);
}

/** What a traveller can see and hear in a place. */
inline Sighting LookAt(const Region& Place) { return {Place.Owner, Place.Soldiers, Place.People, Place.Goods[0], Place.Walls, Place.Hunger}; }

/** The faction an actor belongs to. */
inline i32 SideOf(const State& S, Actor Who)
{
	if (Who.Kind == ActorKind::Faction)
	{
		return i32(Who.Ref);
	}
	if (Who.Kind == ActorKind::Person)
	{
		const Person* Found = FindById(S.People, Who.Ref);
		return !Found ? kNone : Found->Faction != kNone ? Found->Faction : Found->Past;
	}
	return kNone;
}

struct World::Option
{
	enum class What : std::uint8_t { Nothing, Trade, Ally, Peace, Demand, War, Attack, Raid, Walls, Works, Stores, Settle, Aid };
	What Kind = What::Nothing;
	i32 Other = kNone;  // faction
	i32 Region = kNone;
	i32 From = kNone;
	double Utility = 0;
	Id Cause = 0, Second = 0;
};
}
