#include "Core/RoundDirectorCore.h"
#include "coretest.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <tuple>

using namespace reuse::rounddirector;

namespace
{
constexpr double NotANumber = std::numeric_limits<double>::quiet_NaN();
constexpr double Infinite = std::numeric_limits<double>::infinity();

/** A world whose answers each test sets. */
struct Scene : WorldQuery
{
	std::function<double(PointId)> Path = [](PointId) { return 2000.0; };
	std::function<bool(PlayerId, const Vec3&)> Sight = [](PlayerId, const Vec3&) { return false; };
	std::function<bool(const Vec3&)> Collect = [](const Vec3&) { return true; };
	int PathQueries = 0, SightQueries = 0;

	double PathDistance(const SpawnPoint& Point, PlayerId) override { ++PathQueries; return Path(Point.Id); }
	bool HasLineOfSight(PlayerId Player, const Vec3& At) override { ++SightQueries; return Sight(Player, At); }
	bool CanCollect(PlayerId, const Vec3& At) override { return Collect(At); }
};

SpawnPoint PointAt(PointId Id, double X, double Y = 0, double Z = 0)
{
	SpawnPoint P;
	P.Id = Id;
	P.Position = {X, Y, Z};
	return P;
}

PlayerView ViewAt(double X, double Y = 0, double YawDegrees = 0)
{
	const double Yaw = YawDegrees * 3.14159265358979 / 180;
	return {{X, Y, 0}, {X, Y, 160}, {std::cos(Yaw), std::sin(Yaw), 0}, {}};
}

/** One player at the origin looking along X, in the first round of a match. */
struct SoloMatch
{
	Director D;
	Scene World;
	std::vector<Event> Log;
	bool bConfirm = true;
	double Seconds = 0;

	explicit SoloMatch(Tuning T, std::uint64_t Seed = 1)
	{
		T.Flow.WarmupSeconds = 0;
		D.Configure(T);
		D.SetPlayer(1, PlayerCondition::Fighting);
		D.SetPlayerView(1, ViewAt(0));
		D.Start(Seed);
	}
	void Run(double Duration, double Dt = 0.1)
	{
		for (double Passed = 0; Passed < Duration - 1e-9; Passed += Dt)
		{
			Seconds += Dt;
			D.Tick(Dt, World);
			Event E;
			while (D.PopEvent(E))
			{
				Log.push_back(E);
				if (E.Type == EventType::SpawnEnemy && bConfirm) D.ConfirmSpawn(E.Enemy);
			}
			EXPECT(D.IsConsistent());
		}
	}
	int Count(EventType Type) const
	{
		return int(std::count_if(Log.begin(), Log.end(), [Type](const Event& E) { return E.Type == Type; }));
	}
	const Event* Last(EventType Type) const
	{
		const auto At = std::find_if(Log.rbegin(), Log.rend(), [Type](const Event& E) { return E.Type == Type; });
		return At != Log.rend() ? &*At : nullptr;
	}
};
}

// ---------------------------------------------------------------- difficulty

TEST(DifficultyOnlyEverRises)
{
	RandomStream Random(1, 1);
	for (int Trial = 0; Trial < 300; ++Trial)
	{
		Tuning T;
		if (Trial > 0)
		{
			// Any numbers at all, repaired.
			const auto Wild = [&]
			{
				const double Choices[] = {NotANumber, Infinite, -Infinite, 0, -1, 1e300, -1e300, 0.5, 1.1, 50, 3000};
				return Choices[Random.Below(11)];
			};
			for (GrowthCurve* Curve : {&T.Budget, &T.Concurrent, &T.Health, &T.SpawnInterval})
			{
				*Curve = {Wild(), Wild(), Random.Below(100) - 20, Wild(), Wild(), Wild()};
			}
			for (SpeedTier& Tier : T.Speeds) Tier = {Wild(), Random.Below(50) - 5, Random.Below(80) - 5, Wild()};
			T.HealthLimit = Wild();
			T.Archetypes[0].HealthScale = Wild();
			Sanitize(T);
			EXPECT(Sanitize(T).empty()); // Nothing left to repair.
		}
		double Before[4] = {0, 0, 0, 1e300}, Speeds[3] = {};
		for (const int Round : {1, 2, 3, 5, 9, 10, 11, 20, 50, 99, 100, 150, 163, 200, 255, 1000, 65536, 1000000, 2147483647})
		{
			for (int Players = 1; Players <= 8; ++Players)
			{
				const double At[4] = {double(BudgetFor(T, Round, Players, -1)), double(ConcurrentFor(T, Round, Players)),
					HealthFor(T, Round, Players, -1, 0), SpawnIntervalFor(T, Round, Players)};
				EXPECT(std::isfinite(At[2]) && At[2] > 0 && At[2] <= T.HealthLimit);
				EXPECT(At[1] >= 1 && At[1] <= T.MaxConcurrent && At[3] > 0);
				if (Players == 1)
				{
					EXPECT(At[0] >= Before[0] && At[1] >= Before[1] && At[2] >= Before[2] && At[3] <= Before[3]);
					std::copy(At, At + 4, Before);
				}
				EXPECT(At[0] >= Before[0] && At[1] >= Before[1] && At[2] >= Before[2] && At[3] <= Before[3]);
			}
			for (int i = 0; i < 3; ++i)
			{
				const double Speed = SpeedFor(T, Round, 0.05 + 0.45 * i);
				EXPECT(Speed >= Speeds[i]);
				Speeds[i] = Speed;
			}
		}
	}
}

/** A curve's limit is for one player. A full team goes beyond it, up to the hard caps. */
TEST(TeamsGetMoreAlsoAtTheLimit)
{
	const Tuning T;
	EXPECT_EQ(ConcurrentFor(T, 200, 1), int(T.Concurrent.Limit));
	EXPECT_EQ(ConcurrentFor(T, 200, 4), int(std::round(T.Concurrent.Limit * (1 + 3 * T.Concurrent.PerExtraPlayer))));
	EXPECT(ConcurrentFor(T, 200, 8) <= T.MaxConcurrent);
}

TEST(HealthStaysExactInAFloat)
{
	const Tuning T;
	EXPECT_NEAR(HealthFor(T, 1, 1, -1, 0), 150, 0);
	EXPECT(HealthFor(T, 200, 1, -1, 0) > 10 * HealthFor(T, 100, 1, -1, 0));
	for (const int Round : {1, 100, 200, 1000000})
	{
		const float Health = float(HealthFor(T, Round, 8, -1, 0));
		EXPECT(Health - 1.f < Health); // One point of damage still counts.
	}
}

/** Not only on average: every single round has its share of fast enemies, whatever the seed. */
TEST(EachRoundGetsItsShareOfSpeeds)
{
	Tuning T;
	T.Speeds = {{100, 1, 1, 1}, {300, 1, 1, 0.25}};
	T.Budget = {40, 0, 1, 1, 40, 0};
	T.Concurrent = {40, 0, 1, 1, 40, 0};
	T.SpawnInterval = {0.2, 0, 1, 1, 0.2, 0};
	for (int Seed = 0; Seed < 20; ++Seed)
	{
		SoloMatch M(T, Seed);
		for (int i = 0; i < 20; ++i) M.D.Points().Add(PointAt(i + 1, -2000, 300 * i));
		M.Run(12);
		EXPECT_EQ(M.Count(EventType::SpawnEnemy), 40);
		const auto Fast = std::count_if(M.Log.begin(), M.Log.end(),
			[](const Event& E) { return E.Type == EventType::SpawnEnemy && E.Speed == 300; });
		EXPECT_NEAR(Fast, 10, 1);
	}
}

TEST(SpeedMixFollowsItsTiers)
{
	Tuning T;
	T.Speeds = {{100, 1, 1, 1}, {200, 5, 14, 1}, {300, 11, 20, 0.5}};
	Sanitize(T);
	const auto ShareAtLeast = [&](int Round, double Speed)
	{
		int Count = 0;
		for (int i = 0; i < 1000; ++i) Count += SpeedFor(T, Round, (i + 0.5) / 1000) >= Speed;
		return Count / 1000.0;
	};
	EXPECT_EQ(ShareAtLeast(4, 200), 0.0);
	EXPECT_NEAR(ShareAtLeast(9, 200), 0.5, 0.002);
	EXPECT_EQ(ShareAtLeast(14, 200), 1.0);
	EXPECT_NEAR(ShareAtLeast(50, 300), 0.5, 0.002);
}

TEST(BudgetIsSpentByWeightCostAndUnlock)
{
	Tuning T;
	T.Budget = {200, 0, 1, 1, 200, 0};
	T.Archetypes.resize(4);
	T.Archetypes[1].Cost = 3;
	T.Archetypes[1].Weight = 0.5;
	T.Archetypes[2].Cost = 10;
	T.Archetypes[2].Weight = 0.5;
	T.Archetypes[2].MaxPerRound = 2;
	T.Archetypes[3].UnlockRound = 3;
	SoloMatch M(T);
	M.Run(0.1);
	const auto Owed = [&](int i) { return M.D.GetOwed(i) + (!M.Log.empty() && M.Last(EventType::SpawnEnemy) &&
		M.Last(EventType::SpawnEnemy)->Archetype == i); };
	const int Points = Owed(0) + 3 * Owed(1) + 10 * Owed(2);
	EXPECT(Points > 199 && Points <= 200);
	EXPECT_EQ(Owed(2), 2);
	EXPECT_EQ(Owed(3), 0);
	EXPECT_NEAR(double(Owed(1)) / Owed(0), 0.5, 0.05);
	M.D.SkipToRound(3);
	M.Run(0.1);
	EXPECT(Owed(3) > 30);
}

TEST(SpecialRoundsKeepTheirGaps)
{
	Tuning T;
	T.Specials.resize(2);
	T.Specials[0].FirstRound = 5;
	T.Specials[0].MinGap = 4;
	T.Specials[0].MaxGap = 6;
	T.Specials[1].FirstRound = 10;
	T.Specials[1].MinGap = T.Specials[1].MaxGap = 10;
	T.Specials[1].BossArchetype = 0;
	T.Specials[1].CountScale = 0;
	T.Specials[1].BossCount = 2;
	T.Flow.IntermissionSeconds = 2;
	T.Watch.StarveSeconds = 1; // No spawn points exist, so every round ends by itself,
	T.Watch.FreeShare = 1; // and counts.
	std::map<int, int> Gaps;
	std::set<int> FirstRounds;
	for (int Seed = 0; Seed < 40; ++Seed)
	{
		SoloMatch M(T, Seed);
		int Last[2] = {0, 0}, LastAny = -10;
		for (int Round = 1; Round <= 150; ++Round)
		{
			const int Announced = M.D.GetNextSpecial();
			while (M.D.GetPhase() != RoundPhase::Active) M.Run(1, 1);
			EXPECT_EQ(M.D.GetRound(), Round);
			EXPECT_EQ(M.D.GetSpecial(), Announced);
			if (const int i = M.D.GetSpecial(); i >= 0)
			{
				EXPECT(Round - LastAny > 1);
				if (i == 0 && Last[0] > 0) ++Gaps[Round - Last[0]];
				if (i == 0 && Last[0] == 0) FirstRounds.insert(Round);
				if (i == 1 && Last[1] > 0) EXPECT(std::abs(Round - Last[1] - 10) <= 2);
				if (i == 1) EXPECT_EQ(M.D.GetLedger().Total, 2);
				Last[i] = LastAny = Round;
			}
			while (M.D.GetPhase() == RoundPhase::Active) M.Run(1, 1);
		}
	}
	EXPECT(FirstRounds.count(5) && FirstRounds.count(6) && FirstRounds.count(7));
	EXPECT(Gaps[4] > 200 && Gaps[5] > 200 && Gaps[6] > 200);
	EXPECT(Gaps.begin()->first >= 3 && Gaps.rbegin()->first <= 8); // Two rounds of leeway when they collide.
}

// ---------------------------------------------------------------- spawn points

TEST(PicksTheBestPointWithFewQueries)
{
	RandomStream Random(3, 3);
	SpawnTuning Rules;
	Rules.RandomWeight = Rules.AheadWeight = 0;
	Rules.PathQueriesPerTick = 100000;
	int Queries = 0, Points = 0, Found = 0;
	for (int Trial = 0; Trial < 2000; ++Trial)
	{
		SpawnSelector Selector;
		std::map<PointId, double> Detour;
		std::map<PointId, Vec3> Places;
		const int Count = 1 + Random.Below(60);
		const double Reach = 1500 + 9000 * Random.Unit();
		for (int i = 0; i < Count; ++i)
		{
			const SpawnPoint P = PointAt(Random.Next(), Random.Unit() * Reach, Random.Unit() * Reach);
			Selector.Add(P);
			Places[P.Id] = P.Position;
			Detour[P.Id] = Random.Unit() < 0.2 ? -1 : 1 + 2 * Random.Unit();
		}
		Viewer Viewers[2];
		Viewers[0].PathEpoch = Viewers[1].PathEpoch = 1;
		Viewers[1].Slot = 1;
		Viewers[1].Id = 2;
		Viewers[1].Position = Viewers[1].Eye = {Reach / 2, Reach / 2, 0};
		Scene World;
		const auto PathOf = [&](PointId Id) { return Detour[Id] < 0 ? -1 : Detour[Id] * Distance(Places[Id], Viewers[0].Position); };
		const auto IsHidden = [](const Vec3& At) { return int(At.X / 700) % 3 != 0; };
		World.Path = PathOf;
		World.Sight = [&](PlayerId, const Vec3& At) { return !IsHidden(At); };
		Selector.CountCrowds({}, Rules);
		Selector.SetSearches(Rules.PathQueriesPerTick);
		SpawnSelector::Request Wanted;
		Wanted.Viewers = Viewers;
		const int Chosen = Selector.Select(Wanted, Rules, World);

		double Best = -1e9;
		for (const auto& [Id, At] : Places)
		{
			const double Path = PathOf(Id);
			if (Path >= Rules.MinDistance && Path <= Rules.MaxDistance && IsHidden(At) &&
				Distance(At, Viewers[0].Position) >= Rules.MinDistance && Distance(At, Viewers[1].Position) >= Rules.MinDistance)
			{
				Best = std::max(Best, DistanceScore(Path, Rules));
			}
		}
		EXPECT_EQ(Chosen >= 0, Best > -1e9);
		if (Chosen >= 0)
		{
			EXPECT_NEAR(DistanceScore(PathOf(Selector.Get(Chosen).Id), Rules), Best, 1e-6);
			++Found;
			Queries += World.PathQueries;
			Points += Count;
		}
	}
	std::printf("%d choices matched an exhaustive search, asking for %.0f%% of the paths\n", Found, 100.0 * Queries / Points);
	EXPECT(Found > 1000);
	EXPECT(Queries < Points / 2);
}

TEST(PreferenceCrowdUseAndMovementSteerTheChoice)
{
	SpawnTuning Rules;
	Rules.RandomWeight = 0;
	Rules.ReuseSeconds = 0;
	const auto Choose = [&](std::function<void(SpawnSelector&, Viewer&, std::vector<Vec3>&)> Change)
	{
		SpawnSelector Selector;
		Selector.Add(PointAt(1, 2000));
		Selector.Add(PointAt(2, -2000));
		Viewer Player;
		Player.PathEpoch = 1;
		std::vector<Vec3> Enemies;
		Change(Selector, Player, Enemies);
		Selector.CountCrowds(Enemies, Rules);
		Selector.SetSearches(Rules.PathQueriesPerTick);
		Scene World;
		SpawnSelector::Request Wanted;
		Wanted.Viewers = {&Player, 1};
		const int Index = Selector.Select(Wanted, Rules, World);
		return Index < 0 ? PointId(0) : Selector.Get(Index).Id;
	};
	EXPECT_EQ(Choose([](auto& S, auto&, auto&) { S.MarkUsed(0, 0, 0); }), 2u);
	EXPECT_EQ(Choose([](auto& S, auto&, auto&) { S.MarkUsed(1, 0, 0); }), 1u);
	EXPECT_EQ(Choose([](auto&, auto&, auto& E) { E.push_back({2000, 10, 0}); }), 2u);
	EXPECT_EQ(Choose([](auto&, auto&, auto& E) { E.push_back({-2000, 10, 0}); }), 1u);
	EXPECT_EQ(Choose([](auto&, Viewer& P, auto&) { P.Velocity = {500, 0, 0}; }), 1u);
	EXPECT_EQ(Choose([](auto&, Viewer& P, auto&) { P.Velocity = {-500, 0, 0}; }), 2u);
	EXPECT_EQ(Choose([](auto& S, auto&, auto&) { S.SetEnabled(1, false); }), 2u);
	EXPECT_EQ(Choose([](auto& S, auto&, auto&) { S.Remove(2); }), 1u);
	EXPECT_EQ(Choose([](auto& S, auto&, auto&) { S.SetEnabled(1, false), S.SetEnabled(2, false); }), 0u);
	EXPECT_EQ(Choose([](auto& S, auto&, auto&)
	{
		SpawnPoint P = PointAt(1, 2000);
		P.Zone = 9;
		P.Preference = 1;
		S.SetZoneOpen(9, false);
		S.Add(P);
	}), 2u);
	EXPECT_EQ(Choose([](auto& S, auto&, auto&)
	{
		SpawnPoint P = PointAt(1, 2000);
		P.Preference = 1;
		P.Archetypes = 2; // Not for archetype 0.
		S.Add(P);
	}), 2u);
}

TEST(PointsOnAnotherFloorMayBeCloser)
{
	const SpawnTuning Rules;
	const std::tuple<double, double, bool> Cases[] = {{300, 0, false}, {300, 200, false}, {300, 400, true}, {100, 300, false}};
	for (const auto& [X, Height, bUsable] : Cases)
	{
		SpawnSelector Selector;
		Selector.Add(PointAt(1, X, 0, Height));
		Selector.CountCrowds({}, Rules);
		Selector.SetSearches(Rules.PathQueriesPerTick);
		Viewer Player;
		Player.PathEpoch = 1;
		Scene World;
		SpawnSelector::Request Wanted;
		Wanted.Viewers = {&Player, 1};
		EXPECT_EQ(Selector.Select(Wanted, Rules, World) >= 0, bUsable);
	}
}

/** However good a point is, it takes no more than it holds, also within one tick. */
TEST(FullPointsPassTheirTurn)
{
	SpawnTuning Rules;
	for (const bool bSameTick : {false, true})
	{
		SpawnSelector Selector;
		SpawnPoint Good = PointAt(1, 2000);
		Good.Preference = 10;
		Good.Capacity = 2;
		Selector.Add(Good);
		Selector.Add(PointAt(2, -2000));
		Viewer Player;
		Player.PathEpoch = 1;
		Scene World;
		SpawnSelector::Request Wanted;
		Wanted.Viewers = {&Player, 1};
		std::vector<Vec3> Enemies;
		for (const PointId Expected : {1, 1, 2})
		{
			if (!bSameTick || Enemies.empty()) Selector.CountCrowds(Enemies, Rules);
			Selector.SetSearches(5);
			const int Index = Selector.Select(Wanted, Rules, World);
			REQUIRE(Index >= 0);
			EXPECT_EQ(Selector.Get(Index).Id, Expected);
			if (bSameTick) Selector.MarkUsed(Index, 0, 0);
			Enemies.push_back(Selector.Get(Index).Position);
		}
	}
}

/** What was a long way before the player moved may be a short one now. */
TEST(OldPathsAreNoReasonToSkipAPoint)
{
	const SpawnTuning Rules;
	SpawnSelector Selector;
	Selector.Add(PointAt(1, 6000));
	Viewer Player;
	Scene World;
	SpawnSelector::Request Wanted;
	Wanted.Viewers = {&Player, 1};
	Selector.CountCrowds({}, Rules);
	const auto Try = [&](double X, double Travelled, double Path)
	{
		++Player.PathEpoch;
		Player.Position = Player.Eye = {X, 0, 0};
		Player.Travelled = Travelled;
		World.Path = [=](PointId) { return Path; };
		Selector.SetSearches(5);
		return Selector.Select(Wanted, Rules, World);
	};
	EXPECT_EQ(Try(0, 0, 20000), -1); // Behind a long detour.
	EXPECT_EQ(World.PathQueries, 1);
	EXPECT_EQ(Try(0, 1000, 19000), -1);
	EXPECT_EQ(World.PathQueries, 1); // It cannot be near enough yet, so nothing was asked.
	EXPECT_EQ(Try(3500, 17500, 2500), 0);
	EXPECT_EQ(World.PathQueries, 2);
}

/** Points without a path are asked about again in turn, a few at a time. */
TEST(EveryClosedPathIsTriedAgain)
{
	SoloMatch M{Tuning()};
	for (int i = 0; i < 60; ++i) M.D.Points().Add(PointAt(i + 1, -1500 - 10 * i, 20 * i));
	std::set<PointId> Asked;
	M.World.Path = [&](PointId Id) { Asked.insert(Id); return -1.0; };
	M.Run(5);
	EXPECT_EQ(Asked.size(), 60u);
	Asked.clear();
	M.World.PathQueries = 0;
	M.Run(35);
	EXPECT_EQ(Asked.size(), 60u);
	EXPECT(M.World.PathQueries < 35 * 5);
}

/** Line of sight is expensive, so a point that was in view a moment ago is left alone for JustSeenSeconds. */
TEST(PointsInViewAreNotTestedAllTheTime)
{
	SoloMatch M{Tuning()};
	for (int i = 0; i < 5; ++i) M.D.Points().Add(PointAt(i + 1, 1200, 100 * i));
	M.World.Sight = [](PlayerId, const Vec3&) { return true; };
	M.Run(12);
	EXPECT(M.World.SightQueries >= 5);
	EXPECT(M.World.SightQueries <= 5 * 13);
}

/** All points stare the player in the face: wait, then use only the ones that are not close. */
TEST(PointsInViewAreTheLastResort)
{
	Tuning T;
	T.Budget = {20, 0, 1, 1, 20, 0};
	SoloMatch M(T);
	M.D.Points().Add(PointAt(1, 1200));
	M.D.Points().Add(PointAt(2, 3000));
	M.World.Sight = [](PlayerId, const Vec3&) { return true; };
	M.Run(14);
	EXPECT_EQ(M.Count(EventType::SpawnEnemy), 0);
	M.Run(6);
	EXPECT(M.Count(EventType::SpawnEnemy) >= 1);
	for (const Event& E : M.Log)
	{
		if (E.Type == EventType::SpawnEnemy)
		{
			EXPECT(E.Tier == SpawnTier::Visible);
			EXPECT_EQ(E.Point, 2u);
		}
	}
	// Turning away frees them.
	const int Before = M.Count(EventType::SpawnEnemy);
	M.D.SetPlayerView(1, ViewAt(0, 0, 180));
	M.Run(5);
	EXPECT(M.Count(EventType::SpawnEnemy) > Before);
	EXPECT(M.Last(EventType::SpawnEnemy)->Tier == SpawnTier::Normal);
}

TEST(OnlyPointsOnTopOfThePlayerAreNeverUsed)
{
	SoloMatch M{Tuning()};
	M.D.Points().Add(PointAt(1, -300));
	M.Run(50);
	EXPECT_EQ(M.Count(EventType::SpawnEnemy), 0);
	EXPECT_EQ(M.Count(EventType::Starved), 1);
	EXPECT_EQ(M.Count(EventType::RoundEnded), 1);
	EXPECT_EQ(M.D.GetLedger().Refunded, M.D.GetLedger().Total);
}

TEST(OpeningAZoneBringsItsPointsIn)
{
	Tuning T;
	T.ClosedZones = {7};
	SoloMatch M(T);
	SpawnPoint P = PointAt(1, -2000);
	P.Zone = 7;
	M.D.Points().Add(P);
	M.Run(5);
	EXPECT_EQ(M.Count(EventType::SpawnEnemy), 0);
	M.D.SetZoneOpen(7, true);
	M.Run(3);
	EXPECT(M.Count(EventType::SpawnEnemy) > 0);
	M.D.Start(2); // A new match closes the doors again.
	EXPECT(!M.D.Points().IsZoneOpen(7));
}

// ---------------------------------------------------------------- enemies that will never be fought

TEST(StuckEnemiesAreReplacedOutOfSight)
{
	Tuning T;
	T.Budget = {1, 0, 1, 1, 1, 0};
	const auto SecondsUntilReplaced = [&](bool bSeen, double X, double SpeedX, bool bActive)
	{
		SoloMatch M(T);
		M.World.Sight = [&](PlayerId, const Vec3&) { return false; };
		M.D.Points().Add(PointAt(1, X));
		double Seconds = 0;
		const auto Step = [&](double Position)
		{
			M.D.SetEnemyPosition(1, {Position, 0, 0});
			if (bActive) M.D.ReportEnemyActivity(1);
			M.Run(0.5, 0.5);
		};
		while (M.Count(EventType::SpawnEnemy) == 0 && Seconds < 10) M.Run(0.5, 0.5);
		M.World.Sight = [&](PlayerId, const Vec3&) { return bSeen; };
		for (; Seconds < 400 && M.Count(EventType::RemoveEnemy) == 0; Seconds += 0.5) Step(X + SpeedX * Seconds);
		EXPECT(Seconds >= 400 || M.D.GetLedger().Recycled == 1);
		return Seconds;
	};
	EXPECT_NEAR(SecondsUntilReplaced(false, 3000, 0, false), 15, 1);
	EXPECT_NEAR(SecondsUntilReplaced(true, 3000, 0, false), 45, 1); // Not while the player watches.
	EXPECT_EQ(SecondsUntilReplaced(false, 3000, 0, true), 400.0); // Tearing down a barrier, say.
	EXPECT_NEAR(SecondsUntilReplaced(false, 3000, 200, false), 61, 2); // Walks, but the wrong way.

	// Behind the player's back but at arm's length: it must not vanish as if it had been far away.
	SoloMatch Close(T);
	Close.D.Points().Add(PointAt(1, -2000));
	while (Close.Count(EventType::SpawnEnemy) == 0) Close.Run(0.5, 0.5);
	const double Before = Close.Seconds;
	Close.D.SetEnemyPosition(1, {-150, 0, 0});
	Close.Run(40, 0.5);
	EXPECT_EQ(Close.Count(EventType::RemoveEnemy), 0);
	while (Close.Count(EventType::RemoveEnemy) == 0 && Close.Seconds < 200) Close.Run(0.5, 0.5);
	EXPECT_NEAR(Close.Seconds - Before, 45, 1);
}

/** Others know why an enemy stands still: whatever steers it, and whoever frees it. */
TEST(AnEnemyThatWaitsOrIsBeingFreedGetsMoreTime)
{
	Tuning T;
	T.Budget = {1, 0, 1, 1, 1, 0};
	/** Reason says why it stands still, for each second. Speed is how fast it moves away from the player. */
	const auto SecondsUntilReplaced = [&](bool bSeen, double X, double Speed, const std::function<StandReason(double)>& Reason)
	{
		SoloMatch M(T);
		M.D.Points().Add(PointAt(1, 3000));
		while (M.Count(EventType::SpawnEnemy) == 0 && M.Seconds < 10) M.Run(0.1);
		M.World.Sight = [&](PlayerId, const Vec3&) { return bSeen; };
		double Seconds = 0;
		for (; Seconds < 900 && M.Count(EventType::RemoveEnemy) == 0; Seconds += 0.1)
		{
			M.D.SetEnemyPosition(1, {X + Speed * Seconds, 0, 0});
			M.D.SetStandReason(1, Reason(Seconds));
			M.Run(0.1);
		}
		return Seconds;
	};
	const auto Always = [](StandReason Which) { return [Which](double) { return Which; }; };
	for (const double X : {600.0, 3000.0}) // Close to the player, and at the end of a long queue.
	{
		EXPECT_NEAR(SecondsUntilReplaced(false, X, 0, Always(StandReason::Unknown)), 15, 1);
		EXPECT(SecondsUntilReplaced(false, X, 0, Always(StandReason::Waits)) >= 170);
		EXPECT(SecondsUntilReplaced(false, X, 0, Always(StandReason::Waits)) <= 200); // Or a round might never end.
		EXPECT_NEAR(SecondsUntilReplaced(false, X, 0, Always(StandReason::BeingFreed)), 45, 2);
		EXPECT_NEAR(SecondsUntilReplaced(false, X, 0, Always(StandReason::GivenUp)), 5, 1);
	}
	EXPECT(SecondsUntilReplaced(true, 3000, 0, Always(StandReason::Waits)) <= 600);

	// The queue moves on, and it is asked to walk again. The time it has waited does not count then.
	const auto Queue = [](double S) { return std::fmod(S, 45) < 40 ? StandReason::Waits : StandReason::Unknown; };
	EXPECT(SecondsUntilReplaced(false, 3000, 0, Queue) >= 60);
	// Between two attempts to free it, nobody says anything for a moment.
	const auto Attempts = [](double S) { return S < 1 || std::fmod(S, 5) > 4 ? StandReason::Unknown : S < 26 ? StandReason::BeingFreed : StandReason::GivenUp; };
	const double Freed = SecondsUntilReplaced(false, 3000, 0, Attempts);
	EXPECT(Freed >= 26 && Freed <= 30);

	// Walking the wrong way is no reason for patience, whatever is said about standing still.
	EXPECT_NEAR(SecondsUntilReplaced(false, 3000, 200, Always(StandReason::Unknown)), 60, 2);
}

TEST(SignsOfOthersBecomeAReason)
{
	EnemySigns Signs;
	EXPECT(ReasonFrom(Signs) == StandReason::Unknown);
	Signs.bSteered = true;
	EXPECT(ReasonFrom(Signs) == StandReason::Waits);
	Signs.Remaining = -1; // There is no way to anybody.
	EXPECT(ReasonFrom(Signs) == StandReason::Unknown);
	Signs.Remaining = 500;
	Signs.bWantsToMove = true;
	EXPECT(ReasonFrom(Signs) == StandReason::Unknown);
	Signs.bWatched = true; // Whoever would free it sees nothing wrong. It has more time to find out.
	EXPECT(ReasonFrom(Signs) == StandReason::BeingFreed);
	Signs.bGivenUp = true;
	EXPECT(ReasonFrom(Signs) == StandReason::GivenUp);
	Signs.bWantsToMove = false; // Nobody asks it to move any more, so having given up means nothing.
	EXPECT(ReasonFrom(Signs) == StandReason::Waits);
	Signs.bBeingFreed = true;
	EXPECT(ReasonFrom(Signs) == StandReason::BeingFreed);
	Signs = {};
	Signs.bWatched = true; // Nothing says that it should move.
	EXPECT(ReasonFrom(Signs) == StandReason::Unknown);
	Signs.bQueued = true; // It follows a path, and others are in front of it.
	EXPECT(ReasonFrom(Signs) == StandReason::Waits);
	Signs.bGivenUp = true;
	EXPECT(ReasonFrom(Signs) == StandReason::GivenUp);
}

/** An enemy that is stuck in plain view is looked at once a second, not at every update. */
TEST(LookingAtStuckEnemiesIsCheap)
{
	Tuning T;
	T.Budget = {1, 0, 1, 1, 1, 0};
	SoloMatch M(T);
	M.D.Points().Add(PointAt(1, 3000));
	while (M.Count(EventType::SpawnEnemy) == 0) M.Run(0.1);
	M.World.Sight = [](PlayerId, const Vec3&) { return true; };
	M.World.SightQueries = 0;
	M.D.SetEnemyPosition(1, {3000, 0, 0});
	M.Run(40);
	EXPECT_EQ(M.Count(EventType::RemoveEnemy), 0);
	EXPECT(M.World.SightQueries >= 10);
	EXPECT(M.World.SightQueries <= 30);
}

TEST(AnEnemyOnALongWayIsNotReplaced)
{
	Tuning T;
	T.Budget = {1, 0, 1, 1, 1, 0};
	T.Spawning.MaxDistance = 20000;
	SoloMatch M(T);
	M.World.Path = [](PointId) { return 18000.0; };
	M.D.Points().Add(PointAt(1, -18000));
	while (M.Count(EventType::SpawnEnemy) == 0) M.Run(0.5, 0.5);
	double X = -18000;
	for (; X < -500; X += 60) // Two minutes at walking speed.
	{
		M.D.SetEnemyPosition(1, {X, 0, 0});
		M.Run(0.5, 0.5);
	}
	EXPECT_EQ(M.Count(EventType::RemoveEnemy), 0);
}

TEST(AnEnemyThatCannotSpawnIsSkippedForTheRound)
{
	Tuning T;
	T.Archetypes.resize(2);
	T.Budget = {10, 0, 1, 1, 10, 0};
	SoloMatch M(T);
	M.bConfirm = false;
	for (int i = 0; i < 12; ++i) M.D.Points().Add(PointAt(i + 1, -2000, 300 * i));
	Event E;
	int Refused = 0;
	std::vector<EnemyId> Living;
	for (int i = 0; i < 1200 && M.D.GetPhase() != RoundPhase::Intermission; ++i)
	{
		M.D.Tick(0.1, M.World);
		while (M.D.PopEvent(E))
		{
			if (E.Type != EventType::SpawnEnemy) continue;
			if (E.Archetype == 1) { M.D.SpawnFailed(E.Enemy); ++Refused; }
			else { M.D.ConfirmSpawn(E.Enemy); Living.push_back(E.Enemy); }
		}
		if (!Living.empty())
		{
			EXPECT(M.D.EnemyKilled(Living.back(), 1, {}, M.World));
			Living.pop_back();
		}
	}
	EXPECT(M.D.GetPhase() == RoundPhase::Intermission);
	EXPECT_EQ(Refused, Tuning().Watch.SpawnFailuresBeforeSkip);
	EXPECT_EQ(M.D.GetLedger().Killed, 5);
	EXPECT_EQ(M.D.GetLedger().Refunded, 5);
}

TEST(CapsAndCooldownsHoldPerArchetype)
{
	Tuning T;
	T.Archetypes[0].MaxAlive = 3;
	T.Archetypes[0].CooldownSeconds = 2;
	T.Budget = {50, 0, 1, 1, 50, 0};
	T.SpawnInterval = {0.1, 0, 1, 1, 0.1, 0};
	SoloMatch M(T);
	for (int i = 0; i < 12; ++i) M.D.Points().Add(PointAt(i + 1, -2000, 300 * i));
	M.Run(3.5);
	EXPECT_EQ(M.D.GetLedger().Alive, 2);
	M.Run(10);
	EXPECT_EQ(M.D.GetLedger().Alive, 3);
	EXPECT_EQ(M.Count(EventType::Starved), 0);
}

/** A cooldown longer than StarveSeconds is no reason to let the round go. */
TEST(CooldownsDoNotStarveARound)
{
	Tuning T;
	T.Budget = {3, 0, 1, 1, 3, 0};
	T.Archetypes[0].CooldownSeconds = 2 * T.Watch.StarveSeconds;
	SoloMatch M(T);
	M.D.Points().Add(PointAt(1, -2000));
	while (M.Count(EventType::RoundEnded) == 0 && M.Seconds < 1000)
	{
		M.Run(0.5);
		const Event* E = M.Last(EventType::SpawnEnemy);
		if (E) M.D.EnemyKilled(E->Enemy, 1, {}, M.World);
	}
	EXPECT_EQ(M.D.GetLedger().Killed, 3);
	EXPECT_EQ(M.Count(EventType::Starved), 0);
}

TEST(AnEnemyCountsForWhomeverItChases)
{
	Tuning T;
	T.Budget = {1, 0, 1, 1, 1, 0};
	SoloMatch M(T);
	M.D.SetPlayer(2, PlayerCondition::Dead);
	M.D.SetPlayerView(2, ViewAt(6000));
	M.D.Points().Add(PointAt(1, -2000));
	while (M.Count(EventType::SpawnEnemy) == 0) M.Run(0.1);
	M.D.SetPlayer(2, PlayerCondition::Fighting);
	M.D.SetEnemyPosition(1, {2900, 0, 0});
	M.Run(0.1);
	EXPECT_EQ(M.D.GetPlayer(1).Enemies, 1); // Hardly nearer to the other, so it does not keep changing its mind.
	M.D.SetEnemyPosition(1, {4500, 0, 0});
	M.Run(0.1);
	EXPECT_EQ(M.D.GetPlayer(1).Enemies, 0);
	EXPECT_EQ(M.D.GetPlayer(2).Enemies, 1);
}

/** Two players share ten places. What one leaves unused is not poured onto the other. */
TEST(NobodyGetsTheCrowdOfTwo)
{
	Tuning T;
	T.Concurrent = {10, 0, 1, 1, 10, 0};
	T.Budget = {100, 0, 1, 1, 100, 0};
	T.SpawnInterval = {0.2, 0, 1, 1, 0.2, 0};
	SoloMatch M(T);
	M.D.SetPlayer(2, PlayerCondition::Fighting);
	M.D.SetPlayerView(2, ViewAt(500000));
	for (int i = 0; i < 12; ++i) M.D.Points().Add(PointAt(i + 1, -2000, 300 * i));
	M.Run(14);
	EXPECT_EQ(M.D.GetPlayer(1).Enemies, 5);
	EXPECT_EQ(M.D.GetLedger().Alive, 5);
}

/** The next player to use a place in the cache starts with a clean one. */
TEST(PathsAreNotInheritedFromAnotherPlayer)
{
	SoloMatch M{Tuning()};
	for (int i = 0; i < 100; ++i) M.D.Points().Add(PointAt(i + 1, -1500 - 10 * i, 20 * i));
	M.World.Path = [](PointId) { return -1.0; };
	M.Run(10);
	M.D.SetPlayer(1, PlayerCondition::Absent);
	M.World.Path = [](PointId Id) { return Id == 100 ? 3000.0 : -1.0; };
	M.D.SetPlayer(2, PlayerCondition::Fighting);
	M.D.SetPlayerView(2, ViewAt(0));
	M.Run(4);
	EXPECT(M.Count(EventType::SpawnEnemy) > 0);
}

/** A host that does not answer is told to remove the enemy, in case it did create one. */
TEST(AnUnansweredOrderIsCancelled)
{
	SoloMatch M{Tuning()};
	M.bConfirm = false;
	M.D.Points().Add(PointAt(1, -2000));
	M.Run(12);
	const auto Ordered = std::find_if(M.Log.begin(), M.Log.end(), [](const Event& E) { return E.Type == EventType::SpawnEnemy; });
	const auto Removed = std::find_if(M.Log.begin(), M.Log.end(), [](const Event& E) { return E.Type == EventType::RemoveEnemy; });
	REQUIRE(Ordered != M.Log.end() && Removed != M.Log.end());
	EXPECT_EQ(Removed->Enemy, Ordered->Enemy);
	EXPECT(!M.D.ConfirmSpawn(Ordered->Enemy));
	EXPECT_EQ(M.D.GetLedger().Alive, 0);
}

/** A refused order costs the stream nothing: the next one does not wait for a whole interval. */
TEST(ARefusedOrderIsRepeatedSoon)
{
	Tuning T;
	T.SpawnInterval = {20, 0, 1, 1, 20, 0};
	SoloMatch M(T);
	M.bConfirm = false;
	M.D.Points().Add(PointAt(1, -2000));
	while (M.Count(EventType::SpawnEnemy) == 0 && M.Seconds < 30) M.Run(0.1);
	EXPECT(M.D.SpawnFailed(M.Last(EventType::SpawnEnemy)->Enemy));
	M.Run(1.5);
	EXPECT_EQ(M.Count(EventType::SpawnEnemy), 1); // Not at the same place at once.
	M.Run(2);
	EXPECT_EQ(M.Count(EventType::SpawnEnemy), 2);
}

TEST(StressFadesByHalfAndSlowerInDanger)
{
	const PacingTuning Pacing;
	const auto After = [&](int CloseEnemies)
	{
		PaceState State;
		AddHarm(State, 0.8);
		PaceInput Input;
		Input.CloseEnemies = CloseEnemies;
		for (int i = 0; i < 100; ++i) AdvancePace(State, Pacing, Input, Pacing.HalfLifeSeconds / 100);
		return State.Harm;
	};
	EXPECT_NEAR(After(0), 0.4, 1e-6);
	EXPECT_NEAR(After(1), 0.8 * std::exp2(-0.35), 1e-6);
}

/** Relief ends as soon as the player has calmed down, but not before its shortest length, and enemies return gradually. */
TEST(ReliefEndsWhenCalmAndRampsBack)
{
	const PacingTuning Pacing;
	const auto ReliefFor = [&](double Harm)
	{
		PaceState State;
		State.Phase = PacePhase::Relief;
		State.Seconds = 0;
		State.Harm = Harm;
		double Seconds = 0;
		for (; State.Phase == PacePhase::Relief; Seconds += 0.1) AdvancePace(State, Pacing, {}, 0.1);
		EXPECT_NEAR(SpawnRate(State, Pacing), Pacing.ReliefRate, 1e-9);
		for (int i = 0; i < 10; ++i) AdvancePace(State, Pacing, {}, Pacing.RampSeconds / 20);
		EXPECT_NEAR(SpawnRate(State, Pacing), (1 + Pacing.ReliefRate) / 2, 1e-6);
		return Seconds;
	};
	EXPECT_NEAR(ReliefFor(0), Pacing.MinReliefSeconds, 0.11);
	const double Hurt = Pacing.CalmAt * std::exp2((Pacing.MinReliefSeconds + 2) / Pacing.HalfLifeSeconds);
	REQUIRE(Hurt <= 1);
	EXPECT_NEAR(ReliefFor(Hurt), Pacing.MinReliefSeconds + 2, 0.11);
}

TEST(AFallenFriendIsStressAndANewLifeIsNone)
{
	SoloMatch M{Tuning()};
	M.D.SetPlayer(2, PlayerCondition::Fighting);
	M.D.SetPlayer(1, PlayerCondition::Down);
	EXPECT_NEAR(M.D.GetPlayer(2).Intensity, Tuning().Pacing.HarmPerTeammateDown, 1e-9);
	EXPECT_NEAR(M.D.GetPlayer(1).Intensity, 1, 1e-9);
	M.D.SetPlayer(1, PlayerCondition::Fighting);
	EXPECT_NEAR(M.D.GetPlayer(1).Intensity, 1, 1e-9); // Revived in the middle of it.
	M.D.SetPlayer(1, PlayerCondition::Dead);
	M.D.SetPlayer(1, PlayerCondition::Fighting);
	EXPECT_EQ(M.D.GetPlayer(1).Intensity, 0.0);
}

// ---------------------------------------------------------------- drops

namespace
{
/** Kills enemies one after another, a second apart, and hands each kill to Each. */
void KillMany(SoloMatch& M, int Kills, const std::function<void(int)>& Each)
{
	for (int i = 0; i < 12; ++i) M.D.Points().Add(PointAt(i + 1, -2000, 300 * i));
	for (int Killed = 0; Killed < Kills;)
	{
		M.Log.clear();
		M.Run(1, 1);
		for (const Event& E : std::vector<Event>(M.Log))
		{
			if (E.Type == EventType::SpawnEnemy && Killed < Kills)
			{
				M.Log.clear();
				EXPECT(M.D.EnemyKilled(E.Enemy, 1, {double(Killed), 0, 0}, M.World));
				Event Dropped;
				while (M.D.PopEvent(Dropped)) M.Log.push_back(Dropped);
				Each(Killed++);
			}
		}
	}
}

Tuning DropTest(double Chance, int MaxPerRound)
{
	Tuning T;
	T.Budget = {20000, 0, 1, 1, 20000, 0};
	T.SpawnInterval = {0.5, 0, 1, 1, 0.5, 0};
	T.Drops.ChancePerKill = Chance;
	T.Drops.MaxPerRound = MaxPerRound;
	T.Drops.MinSecondsBetween = 0;
	T.Drops.Kinds = {{"A", 2, 1, 0}, {"B", 1, 1, 0}, {"C", 1, 1, 0}, {"Locked", 5, 99, 0}};
	return T;
}
}

TEST(DropsAverageOutWithoutDroughts)
{
	for (const double Chance : {0.005, 0.03, 0.2})
	{
		SoloMatch M(DropTest(Chance, 100000));
		int Drops = 0, Since = 0, Longest = 0;
		std::map<int, int> Kinds;
		std::vector<int> Order;
		const int Kills = 15000;
		KillMany(M, Kills, [&](int)
		{
			++Since;
			if (const Event* E = M.Last(EventType::Drop))
			{
				++Drops;
				++Kinds[E->Index];
				Order.push_back(E->Index);
				Longest = std::max(Longest, Since);
				Since = 0;
			}
		});
		std::printf("chance %.3f: %.4f of kills dropped, longest wait %d kills\n", Chance, double(Drops) / Kills, Longest);
		EXPECT_NEAR(double(Drops) / Kills, Chance, Chance * (Chance < 0.01 ? 0.25 : 0.08));
		EXPECT(Longest < 5 / Chance); // Independent rolls would allow far longer.
		EXPECT_EQ(Kinds.count(3), 0u);
		for (std::size_t i = 0; i + 4 <= Order.size(); i += 4)
		{
			EXPECT_EQ(std::count(Order.begin() + i, Order.begin() + i + 4, 0), 2); // Every bag holds its tickets.
			EXPECT_EQ(std::count(Order.begin() + i, Order.begin() + i + 4, 1), 1);
		}
	}
}

TEST(DropsRespectLimitsAndPlaces)
{
	SoloMatch Limited(DropTest(1, 3));
	int Drops = 0;
	KillMany(Limited, 200, [&](int) { Drops += Limited.Count(EventType::Drop); });
	EXPECT_EQ(Drops, 3);

	// Out of reach, a drop waits for a kill that players can walk to.
	SoloMatch Walled(DropTest(0.2, 100000));
	Walled.World.Collect = [](const Vec3& At) { return int(At.X) % 50 == 49; };
	std::set<int> Places;
	KillMany(Walled, 400, [&](int Kill) { if (Walled.Count(EventType::Drop)) Places.insert(Kill % 50); });
	EXPECT(Places == std::set<int>{49});

	// A kind with a limit stops there, and time between drops holds for every kind.
	Tuning Rare = DropTest(1, 100000);
	Rare.Drops.MinSecondsBetween = 10;
	Rare.Drops.Kinds[1].MaxPerRound = 2;
	SoloMatch Spaced(Rare);
	std::map<int, int> Kinds;
	double Earlier = -100;
	const int Kills = 400;
	KillMany(Spaced, Kills, [&](int)
	{
		if (const Event* E = Spaced.Last(EventType::Drop))
		{
			++Kinds[E->Index];
			EXPECT(Spaced.Seconds - Earlier >= 10);
			Earlier = Spaced.Seconds;
		}
	});
	EXPECT_EQ(Kinds[1], 2);
	EXPECT(Kinds[0] > 10 && Kinds[2] > 5);

	Tuning Boss = DropTest(0, 0);
	Boss.Archetypes[0].bGuaranteedDrop = true;
	SoloMatch Certain(Boss);
	Drops = 0;
	KillMany(Certain, 20, [&](int) { Drops += Certain.Count(EventType::Drop); });
	EXPECT_EQ(Drops, 20);
}

/** The step is exact, not only close enough for a few thousand kills. */
TEST(DropStepsGiveTheAverageTheyPromise)
{
	for (const double Chance : {0.0001, 0.003, 0.0099, 0.01, 0.03, 0.25, 0.5, 0.9})
	{
		const double Step = PseudoRandomStep(Chance);
		double Expected = 0, Missed = 1;
		for (int Roll = 1; Missed > 1e-12; ++Roll)
		{
			Expected += Missed;
			Missed *= 1 - std::min(1.0, Step * Roll);
		}
		EXPECT_NEAR(1 / Expected, Chance, 0.01 * Chance);
	}
	EXPECT_EQ(PseudoRandomStep(0), 0.0);
	EXPECT_EQ(PseudoRandomStep(1), 1.0);
}

// ---------------------------------------------------------------- bad input

TEST(NonsenseInputIsRefused)
{
	SoloMatch M{Tuning()};
	M.D.Points().Add(PointAt(1, -2000));
	EXPECT(!M.D.Points().Add(PointAt(2, NotANumber)));
	EXPECT(!M.D.Points().Remove(99));
	EXPECT(!M.D.SetPlayerView(1, ViewAt(Infinite)));
	EXPECT(!M.D.SetPlayerView(99, ViewAt(0)));
	EXPECT(!M.D.ReportDamage(1, NotANumber));
	EXPECT(!M.D.ReportDamage(1, -5));
	EXPECT(!M.D.ReportDamage(99, 1));
	EXPECT(!M.D.SetPlayerAmmo(1, NotANumber));
	EXPECT(!M.D.ConfirmSpawn(1));
	EXPECT(!M.D.SpawnFailed(0));
	EXPECT(!M.D.EnemyLost(12345));
	EXPECT(!M.D.EnemyKilled(~0ull, 1, {}, M.World));
	M.World.Path = [](PointId) { return NotANumber; };
	M.Run(2);
	EXPECT_EQ(M.Count(EventType::SpawnEnemy), 0);
	M.World.Path = [](PointId) { return 2500.0; };
	for (const double Dt : {NotANumber, -5.0, Infinite, 0.0}) M.D.Tick(Dt, M.World);
	M.Run(8);
	REQUIRE(M.Last(EventType::SpawnEnemy));
	const EnemyId Id = M.Last(EventType::SpawnEnemy)->Enemy;
	EXPECT(!M.D.ConfirmSpawn(Id)); // Already confirmed.
	EXPECT(!M.D.SetEnemyPosition(Id, {0, NotANumber, 0}));
	EXPECT(M.D.EnemyKilled(Id, 777, {NotANumber, 0, 0}, M.World)); // A kill by nobody known still counts.
	EXPECT(!M.D.EnemyLost(Id));
	EXPECT(M.D.IsConsistent());

	// Seventeen people cannot take part, but any number may watch.
	for (PlayerId i = 2; i <= 16; ++i) EXPECT(M.D.SetPlayer(i, PlayerCondition::Fighting));
	EXPECT(!M.D.SetPlayer(17, PlayerCondition::Fighting));
	for (PlayerId i = 18; i < 300; ++i) EXPECT(M.D.SetPlayer(i, PlayerCondition::Spectating));
	EXPECT_EQ(M.D.GetParticipants(), 16);
	EXPECT(M.D.SetPlayer(5, PlayerCondition::Absent));
	EXPECT(M.D.SetPlayer(17, PlayerCondition::Fighting));
	EXPECT(M.D.IsConsistent());
}

TEST(BrokenTuningIsRepairedAndReported)
{
	Tuning T;
	T.Archetypes.clear();
	T.Speeds.clear();
	T.Specials.resize(1);
	T.Specials[0].BossArchetype = 12;
	T.Specials[0].Archetypes = {-4, 0, 9};
	T.Specials[0].MinGap = -3;
	T.Pacing.PressureCeiling = 5;
	T.Flow.IntermissionSeconds = NotANumber;
	Director D;
	const std::vector<std::string> Repairs = D.Configure(T);
	EXPECT(Repairs.size() >= 6);
	EXPECT_EQ(D.GetTuning().Archetypes.size(), 1u);
	EXPECT_EQ(D.GetTuning().Specials[0].BossArchetype, 0);
	EXPECT_EQ(D.GetTuning().Specials[0].Archetypes.size(), 1u);
	EXPECT(D.GetTuning().Pacing.PressureCeiling < D.GetTuning().Pacing.PeakAt);
	EXPECT(D.Configure(Tuning()).empty()); // The defaults need no repair.
}
