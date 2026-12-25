#include "LivingWorldTestTools.h"

#include <cmath>
#include <limits>
#include <random>

using namespace reuse::livingworld;

// Saving, and setups and saves that are wrong.

namespace
{
/** Makes the checksum right again, so that the checks behind it are tested too. */
void Reseal(std::vector<std::uint8_t>& Data)
{
	u64 Sum = 1469598103934665603ull;
	for (size_t B = 16; B < Data.size(); ++B)
	{
		Sum = (Sum ^ Data[B]) * 1099511628211ull;
	}
	for (size_t B = 0; B < 8; ++B)
	{
		Data[8 + B] = std::uint8_t(Sum >> (8 * B));
	}
}
}

TEST(ALoadedWorldGoesOnExactlyLikeTheOriginal)
{
	std::mt19937 Random(3);
	for (u64 Seed = 1; Seed <= u64(Scaled(30, 5)); ++Seed)
	{
		World Of = MakeWorld(Seed + 10);
		Of.FindOrAddPlayer("p", "Robin");
		Of.SetFocus(std::vector<i32>{i32(Seed % 24)});
		Of.AddHours(i64(100 + Random() % 100) * kHoursPerDay);
		for (unsigned Steps = 2000 + Random() % 9000; Steps > 0 && Of.StepOne(); --Steps) // stop in the middle of a day
		{
		}
		const std::vector<std::uint8_t> Data = Of.Save();
		World Copy;
		REQUIRE(Copy.Load(Data));
		EXPECT(Copy.Save() == Data);
		EXPECT_EQ(Copy.HoursOwed(), Of.HoursOwed());
		Of.Run(60 * kHoursPerDay);
		Copy.Run(60 * kHoursPerDay);
		EXPECT_EQ(Copy.Hash(), Of.Hash());
	}
}

TEST(DamagedSavesAreRefusedAndChangeNothing)
{
	const World Source = MakeWorld(12, 150);
	const std::vector<std::uint8_t> Good = Source.Save();
	World Of = MakeWorld(13, 10);
	const u64 Before = Of.Hash();
	EXPECT(!Of.Load({}));
	for (size_t Size = 0; Size < Good.size(); Size += 1 + Good.size() / 200)
	{
		EXPECT(!Of.Load(std::span(Good).first(Size)));
		std::vector<std::uint8_t> Short(Good.begin(), Good.begin() + std::ptrdiff_t(Size));
		if (Size >= 16)
		{
			Reseal(Short);
			EXPECT(!Of.Load(Short));
		}
	}
	std::mt19937 Random(9);
	std::vector<std::uint8_t> Noise(5000);
	for (std::uint8_t& B : Noise)
	{
		B = std::uint8_t(Random());
	}
	EXPECT(!Of.Load(Noise));
	std::copy(Good.begin(), Good.begin() + 8, Noise.begin());
	Reseal(Noise);
	EXPECT(!Of.Load(Noise));
	std::vector<std::uint8_t> Flipped = Good;
	Flipped[Good.size() / 2] ^= 1;
	EXPECT(!Of.Load(Flipped));
	EXPECT_EQ(Of.Hash(), Before);
}

TEST(ForgedSavesAreRefusedOrGiveAWorldThatWorks)
{
	const std::vector<std::uint8_t> Good = MakeWorld(21, 200).Save();
	std::mt19937 Random(4);
	i32 Accepted = 0;
	const i32 Tries = Scaled(4000, 700);
	for (i32 K = 0; K < Tries; ++K)
	{
		std::vector<std::uint8_t> Forged = Good;
		for (unsigned Changes = 1 + Random() % 3; Changes > 0; --Changes)
		{
			std::uint8_t& Byte = Forged[16 + Random() % (Forged.size() - 16)];
			Byte = Random() % 2 ? std::uint8_t(Random()) : std::uint8_t(Byte ^ (1u << Random() % 8));
		}
		Reseal(Forged);
		World Of;
		if (!Of.Load(Forged))
		{
			EXPECT(Of.Get().Regions.empty());
			continue;
		}
		++Accepted;
		EXPECT(Of.Validate());
		Of.SetFocus(std::vector<i32>{0, 5});
		Of.AddHours(10 * kHoursPerDay);
		for (i32 Step = 0; Step < 3000 && Of.StepOne(); ++Step)
		{
		}
		Of.FindQuests();
		Of.FindArcs();
		Of.TellHistory(30);
		EXPECT(IsConserved(Of));
	}
	std::printf("  %d of %d forged saves were valid worlds\n", Accepted, Tries);
	EXPECT(Accepted < Tries * 3 / 4);
}

TEST(AnEmptyWorldIsHarmless)
{
	World Of;
	Of.Run(1000);
	Of.SetFocus(std::vector<i32>{0, 1});
	EXPECT(Of.Get().Regions.empty());
	EXPECT_EQ(Of.FindOrAddPlayer("p", "Robin"), 0);
	EXPECT(Of.Report({.Kind = DeedKind::GiveGoods, .Player = 0, .Region = 0, .Amount = 5}).Result == DeedResult::NoSuchTarget);
	EXPECT(Of.FindQuests().empty() && Of.FindArcs().empty() && Of.TellHistory(5).empty());
	EXPECT_EQ(Of.TravelHours(0, 0), kNone);
	Of.Reset({.HistoryDays = 0});
	EXPECT(Of.Validate());
}

TEST(WrongSetupsStillMakeAWorld)
{
	constexpr double kNan = std::numeric_limits<double>::quiet_NaN(), kInfinite = std::numeric_limits<double>::infinity();
	std::vector<Setup> All;
	All.push_back({.Tuning = {kNan, -kInfinite, kInfinite, -5, 1e300, kNan, -4, 0, -1, INT32_MAX}, .HistoryDays = 40});
	All.push_back({.RegionCount = INT32_MIN, .FactionCount = INT32_MIN, .PeoplePerRegion = INT32_MIN, .HistoryDays = INT32_MIN});
	All.push_back({.RegionCount = 0, .FactionCount = 900, .PeoplePerRegion = INT32_MAX, .HistoryDays = 30});
	All.push_back({.RegionCount = 2, .FactionCount = 1, .HistoryDays = 400});
	Setup Given{.HistoryDays = 60};
	Given.Regions = {{.Name = std::string(5000, 'x')}, {.Name = "Same", .People = INT64_MAX}, {.Name = "Same", .People = -9, .Yield = {-1, INT32_MAX, 0, 0, 0}},
		{.X = INT32_MIN, .Y = INT32_MAX, .Owner = 900}};
	Given.Roads = {{0, 0, 5}, {-1, 2, 5}, {0, 99, 5}, {2, 1, -7}, {1, 2, INT32_MAX}};
	Given.Factions = {{.Name = "{by} {", .LeaderName = "{who}", .Capital = 2, .Nature = {INT32_MAX, INT32_MIN, 0, 0, 0}, .RandomNature = false}, {.Capital = 2}, {.Capital = -50}};
	All.push_back(Given);
	Setup Apart{.HistoryDays = 60}; // two islands without a road between them
	for (i32 R = 0; R < 6; ++R)
	{
		Apart.Regions.push_back({.X = R * 1000 + (R > 2 ? 50'000 : 0)});
	}
	Apart.Roads = {{0, 1, 0}, {1, 2, 0}, {3, 4, 0}, {4, 5, 0}};
	All.push_back(Apart);
	for (size_t K = 0; K < All.size(); ++K)
	{
		World Of(All[K]);
		Of.Run(50 * kHoursPerDay);
		std::string Why = "valid";
		Of.Validate(&Why);
		EXPECT_EQ(Why, std::string("valid"));
		EXPECT(IsConserved(Of));
		EXPECT(!Of.Get().Factions.empty());
		const i32 N = i32(Of.Get().Regions.size());
		for (i32 R = 0; R < N; ++R)
		{
			EXPECT(Of.TravelHours(0, R) >= 0 && Of.TravelHours(0, R) < 1 << 20);
		}
		World Copy;
		EXPECT(Copy.Load(Of.Save()));
	}
}

TEST(ForeignLandsAreAddedAroundAGivenMap)
{
	for (u64 Seed = 1; Seed <= 30; ++Seed)
	{
		Setup In{.Seed = Seed, .MoreRegions = 16, .HistoryDays = 0};
		In.Regions = {{.Name = "Farm", .X = 50'000, .Y = 40'000}, {.X = 56'000, .Y = 40'000}, {.Name = "Tower", .X = 53'000, .Y = 45'000}};
		World Of(In);
		const State& S = Of.Get();
		REQUIRE(S.Regions.size() == 19);
		EXPECT(S.Regions[0].Name == "Farm" && S.Regions[2].Name == "Tower" && !S.Regions[1].Name.empty());
		EXPECT(S.Regions[1].X == 56'000 && S.Regions[2].Y == 45'000);
		EXPECT_EQ(S.Factions.size(), size_t(6));
		double Closest = 1e18;
		for (size_t A = 0; A < 19; ++A)
		{
			for (size_t B = 3; B < A; ++B)
			{
				Closest = std::min(Closest, std::hypot(S.Regions[A].X - S.Regions[B].X, S.Regions[A].Y - S.Regions[B].Y));
			}
			EXPECT(std::hypot(S.Regions[A].X - 53'000, S.Regions[A].Y - 41'700) < 25'000);
			EXPECT(Of.TravelHours(0, i32(A)) >= 0);
		}
		EXPECT(Closest > 1000); // not on top of each other
		EXPECT(Of.Validate());
	}
}

TEST(AGivenSetupIsKept)
{
	Setup In{.Seed = 5, .HistoryDays = 0};
	In.Regions = {{.Name = "Mill", .X = 0, .People = 500, .Yield = {9000, 0, 0, 0, 0}, .Owner = 0}, {.Name = "Mine", .X = 1000, .People = 300, .Yield = {0, 0, 4000, 0, 0}, .Owner = 1},
		{.Name = "Camp", .X = 2000, .People = 40}};
	In.Roads = {{0, 1, 10}, {1, 2, 20}};
	In.Factions = {{.Name = "the Millers", .LeaderName = "Ada Mill", .Capital = 0, .Nature = {-20, 5, 90, 10, 60}, .RandomNature = false}, {.Name = "the Miners", .Capital = 1}};
	World Of(In);
	const State& S = Of.Get();
	REQUIRE(S.Regions.size() == 3 && S.Factions.size() == 2);
	EXPECT_EQ(S.Regions[1].Name, std::string("Mine"));
	EXPECT_EQ(S.Regions[0].People + S.Regions[0].Soldiers, i64(500));
	EXPECT(S.Regions[0].Yield[0] == 9000 && S.Regions[1].Yield[0] == 0);
	EXPECT(S.Regions[0].Owner == 0 && S.Regions[1].Owner == 1 && S.Regions[2].Owner == kNone);
	EXPECT_EQ(Of.TravelHours(0, 2), 30);
	const Person* Ada = Of.FindPerson(S.Factions[0].Leader);
	REQUIRE(Ada);
	EXPECT(Ada->Name == "Ada Mill" && Ada->Nature.Honour == 90);
	// Goods flow both ways, because each place lacks what the other makes.
	const Stock Before = S.Regions[1].Goods;
	Of.Run(40 * kHoursPerDay);
	EXPECT(Before[0] > 0 && S.Regions[1].Hunger < 300 && S.Regions[1].People > 200);
}
