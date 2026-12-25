#pragma once

#include "Core/LivingWorldSim.h"
#include "coretest.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

namespace reuse::livingworld
{
#if defined(__SANITIZE_ADDRESS__)
constexpr bool kSanitized = true;
#else
constexpr bool kSanitized = false;
#endif

/** Fewer worlds when every instruction is checked by a sanitizer. */
constexpr i32 Scaled(i32 Full, i32 Reduced) { return kSanitized ? Reduced : Full; }

inline World MakeWorld(u64 Seed, i32 HistoryDays = 0, i32 Regions = 24, i32 Factions = 6, const Rules& Tuning = {})
{
	Setup In;
	In.Tuning = Tuning;
	In.Seed = Seed;
	In.HistoryDays = HistoryDays;
	In.RegionCount = Regions;
	In.FactionCount = Factions;
	return World(In);
}

/** Counted without the help of the simulation's own check. */
inline bool IsConserved(const World& Of)
{
	Stock Goods{};
	i64 People = 0;
	const State& S = Of.Get();
	for (const Region& R : S.Regions)
	{
		People += R.People + R.Soldiers;
	}
	for (const Party& P : S.Parties)
	{
		People += P.Count ? P.People + P.Soldiers : 0;
	}
	for (const Battle& B : S.Battles)
	{
		People += B.Over ? 0 : B.Soldiers;
	}
	People += std::count_if(S.People.begin(), S.People.end(), [](const Person& P) { return !P.Dead; });
	bool bSame = People == S.Book.StartPeople + S.Book.Born - S.Book.Died;
	for (size_t G = 0; G < size_t(kGoods); ++G)
	{
		for (const Region& R : S.Regions)
		{
			Goods[G] += R.Goods[G];
			bSame &= R.Goods[G] >= 0;
		}
		for (const Party& P : S.Parties)
		{
			Goods[G] += P.Count ? P.Cargo[G] : 0;
		}
		const Ledger& B = S.Book;
		bSame &= Goods[G] == B.StartGoods[G] + B.Made[G] + B.FromPlayers[G] - B.Used[G] - B.Lost[G] - B.ToPlayers[G];
	}
	return bSame;
}

inline i64 PeopleIn(const World& Of)
{
	i64 People = 0;
	for (const Region& R : Of.Get().Regions)
	{
		People += R.People + R.Soldiers;
	}
	return People;
}

inline i32 AliveFactions(const World& Of)
{
	return i32(std::count_if(Of.Get().Factions.begin(), Of.Get().Factions.end(), [](const Faction& F) { return F.Alive; }));
}

inline i32 LargestPower(const World& Of)
{
	i32 Most = 0;
	for (const Faction& F : Of.Get().Factions)
	{
		Most = std::max(Most, F.Alive ? F.Regions : 0);
	}
	return Most;
}

struct Stopwatch
{
	std::chrono::steady_clock::time_point Start = std::chrono::steady_clock::now();
	double Ms() const { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Start).count(); }
};
}
