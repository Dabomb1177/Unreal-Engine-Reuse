#include "LivingWorldTestTools.h"

#include <random>

using namespace reuse::livingworld;

// Level of detail, determinism, catching up and cost.

namespace
{
std::vector<i32> Everywhere(const World& Of)
{
	std::vector<i32> All;
	for (i32 R = 0; R < i32(Of.Get().Regions.size()); ++R)
	{
		All.push_back(R);
	}
	return All;
}
}

TEST(CoarseAndFineSimulationAgree)
{
	struct Total
	{
		double People = 0, Soldiers = 0, Made = 0, Used = 0, Food = 0, Dead = 0, OnTheRoad = 0;
	};
	const i32 Worlds = Scaled(30, 1), Days = Scaled(150, 60);
	std::array<Total, 3> Sums{}; // coarse, fine, and switching all the time
	std::array<double, 3> Ms{};
	std::mt19937 Random(5);
	for (i32 W = 0; W < Worlds; ++W)
	{
		for (size_t Way = 0; Way < 3; ++Way)
		{
			World Of = MakeWorld(u64(W) + 60);
			const std::vector<i32> All = Everywhere(Of);
			const Stopwatch Clock;
			for (i32 Day = 0; Day < Days; ++Day)
			{
				if (Way == 1 && Day == 0)
				{
					Of.SetFocus(All);
				}
				if (Way == 2)
				{
					Of.SetFocus(std::span(All).subspan(Random() % 20, Random() % 5));
				}
				Of.Run(kHoursPerDay);
				for (const Party& P : Of.Get().Parties)
				{
					Sums[Way].OnTheRoad += P.Kind == PartyKind::Caravan ? double(P.Count) / Days : 0;
				}
			}
			Ms[Way] += Clock.Ms() / Worlds;
			EXPECT(IsConserved(Of));
			const Ledger& B = Of.Get().Book;
			for (const Region& R : Of.Get().Regions)
			{
				Sums[Way].People += double(R.People);
				Sums[Way].Soldiers += double(R.Soldiers);
			}
			for (size_t G = 0; G < size_t(kGoods); ++G)
			{
				Sums[Way].Made += double(B.Made[G]) * (G == 0 ? 1 : 3);
				Sums[Way].Used += double(B.Used[G]) * (G == 0 ? 1 : 3);
			}
			Sums[Way].Food += double(B.Made[0] - B.Used[0] - B.Lost[0]);
			Sums[Way].Dead += double(B.Died);
		}
	}
	const auto Compare = [&](const char* Name, double Total::* Part, double Tolerance)
	{
		const double Coarse = Sums[0].*Part, Fine = Sums[1].*Part, Mixed = Sums[2].*Part;
		std::printf("  %-12s fine is %+.1f%% and switching is %+.1f%% from coarse\n", Name, 100 * (Fine / Coarse - 1), 100 * (Mixed / Coarse - 1));
		EXPECT(kSanitized || std::abs(Fine / Coarse - 1) < Tolerance);
		EXPECT(kSanitized || std::abs(Mixed / Coarse - 1) < Tolerance);
	};
	Compare("people", &Total::People, 0.03);
	Compare("soldiers", &Total::Soldiers, 0.05);
	Compare("goods made", &Total::Made, 0.04);
	Compare("goods used", &Total::Used, 0.04);
	Compare("deaths", &Total::Dead, 0.08);
	Compare("caravans", &Total::OnTheRoad, 0.10);
	std::printf("  %d days cost %.1f ms coarse, %.1f ms fine, %.1f ms switching\n", Days, Ms[0], Ms[1], Ms[2]);
}

TEST(SwitchingDetailAtAnyMomentLosesNothing)
{
	i32 Switches = 0, Merged = 0, Split = 0;
	for (u64 Seed = 1; Seed <= u64(Scaled(12, 4)); ++Seed)
	{
		std::mt19937 Random{unsigned(Seed)};
		World Of = MakeWorld(Seed + 2000);
		for (i32 K = 0; K < Scaled(300, 120); ++K)
		{
			std::vector<i32> Focus(Random() % 6);
			for (i32& R : Focus)
			{
				R = i32(Random() % 28) - 2; // some do not exist
			}
			const size_t Before = Of.Get().Parties.size();
			const Stock Goods = Of.Get().Book.Made;
			Of.SetFocus(Focus);
			Split += Of.Get().Parties.size() > Before;
			Merged += std::any_of(Of.Get().Parties.begin(), Of.Get().Parties.end(), [](const Party& P) { return P.Count > 1; });
			++Switches;
			REQUIRE(Goods == Of.Get().Book.Made);
			REQUIRE(Of.Validate());
			REQUIRE(IsConserved(Of));
			Of.AddHours(i64(Random() % 50));
			for (unsigned Steps = Random() % 300; Steps > 0 && Of.StepOne(); --Steps) // stops in the middle of an hour
			{
			}
			REQUIRE(Of.Validate());
			REQUIRE(IsConserved(Of));
		}
	}
	std::printf("  %d switches, %d split groups of caravans\n", Switches, Split);
	EXPECT(Split > Switches / 10);
	EXPECT(Merged > 0);
}

TEST(TheSameSeedGivesTheSameWorldHoweverTimeIsSliced)
{
	const std::vector<i32> Focus{3, 4};
	World One = MakeWorld(77), Two = MakeWorld(77), Other = MakeWorld(78);
	std::mt19937 Random(1);
	for (World* Of : {&One, &Two, &Other})
	{
		Of->SetFocus(Focus);
	}
	One.Run(200 * kHoursPerDay);
	Other.Run(200 * kHoursPerDay);
	Two.AddHours(200 * kHoursPerDay);
	while (Two.HoursOwed() > 0)
	{
		for (unsigned Budget = Random() % 50; Budget > 0; --Budget)
		{
			Two.StepOne();
		}
		// Looking must not change anything.
		Two.Believes(0, 5);
		Two.FindQuests();
	}
	while (Two.StepOne())
	{
	}
	EXPECT_EQ(One.Hash(), Two.Hash());
	EXPECT(One.Hash() != Other.Hash());
	EXPECT_EQ(Two.StepOne(), false);
	EXPECT_EQ(Two.Hash(), One.Hash());
}

TEST(EveryCompilerGivesTheSameWorld)
{
	// Servers and tools built by different compilers must agree on a seed. When a rule of the
	// simulation is changed on purpose, print the new number and put it here.
	const World Of = MakeWorld(2024, 400);
	std::printf("  seed 2024 after 400 days: %llu\n", static_cast<unsigned long long>(Of.Hash()));
	EXPECT_EQ(Of.Hash(), 8485847089240966005ull);
}

TEST(CatchingUpAfterDaysOfflineIsBounded)
{
	World Of = MakeWorld(9, 240);
	const i64 Before = Of.Get().Now;
	const Stopwatch Clock;
	const CatchUpResult Long = Of.CatchUp(i64(10'000) * kHoursPerDay, 365);
	double Longest = 0;
	i64 Steps = 0;
	for (bool bMore = true; bMore; ++Steps)
	{
		const Stopwatch Step;
		bMore = Of.StepOne();
		Longest = std::max(Longest, Step.Ms());
	}
	std::printf("  365 days of 24 regions caught up in %.0f ms, in %lld steps of at most %.2f ms\n", Clock.Ms(), static_cast<long long>(Steps), Longest);
	EXPECT_EQ(Long.SimulatedHours, i64(365) * kHoursPerDay);
	EXPECT_EQ(Long.SkippedHours, i64(10'000 - 365) * kHoursPerDay);
	EXPECT_EQ(Of.Get().Now, Before + 365 * kHoursPerDay);
	EXPECT(kSanitized || Clock.Ms() < 2000);
	EXPECT(Of.Validate());
	EXPECT_EQ(Of.CatchUp(-5, 10).SimulatedHours, i64(0));
	EXPECT_EQ(Of.CatchUp(100, -10).SkippedHours, i64(100));
	const CatchUpResult Endless = Of.CatchUp(INT64_MAX, INT32_MAX);
	EXPECT_EQ(Endless.SimulatedHours, Of.HoursOwed());
	EXPECT_EQ(Endless.SkippedHours, INT64_MAX - Of.HoursOwed());
}

TEST(TheLargestWorldFitsAFrameBudget)
{
	const i32 Days = Scaled(120, 8);
	World Of = MakeWorld(3, 0, kMaxRegions, 32, {.MaxFactions = kMaxFactions});
	const Stopwatch Clock;
	double Longest = 0;
	i64 Steps = 0;
	Of.SetFocus(std::vector<i32>{0, 1, 2, 3});
	Of.AddHours(i64(Days) * kHoursPerDay);
	for (bool bMore = true; bMore; ++Steps)
	{
		const Stopwatch Step;
		bMore = Of.StepOne();
		Longest = std::max(Longest, Step.Ms());
	}
	const Stopwatch Saving;
	const std::vector<std::uint8_t> Data = Of.Save();
	const double SaveMs = Saving.Ms();
	const Stopwatch Loading;
	World Copy;
	EXPECT(Copy.Load(Data));
	std::printf("  256 regions, 32 factions: %.2f ms per day, longest step %.2f ms; save %zu bytes in %.1f ms, load %.1f ms\n", Clock.Ms() / Days, Longest, Data.size(), SaveMs,
		Loading.Ms());
	EXPECT(Of.Validate());
	EXPECT(IsConserved(Of));
	EXPECT(kSanitized || Clock.Ms() / Days < 200);
	EXPECT(Steps > Days);
}
