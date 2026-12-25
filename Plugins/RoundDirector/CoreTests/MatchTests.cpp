#include "MatchSim.h"

#include <chrono>
#include <cstdio>

namespace
{
#if defined(__SANITIZE_ADDRESS__)
constexpr int Scale = 4;
#else
constexpr int Scale = 1;
#endif

/** A mix with everything in it: costs, caps, cooldowns, specials, a boss and drops. */
Tuning RichTuning()
{
	Tuning T;
	T.Archetypes.resize(4);
	T.Archetypes[1].Name = "Runner";
	T.Archetypes[1].Cost = 2;
	T.Archetypes[1].UnlockRound = 2;
	T.Archetypes[1].Weight = 0.4;
	T.Archetypes[2].Name = "Brute";
	T.Archetypes[2].Cost = 5;
	T.Archetypes[2].UnlockRound = 3;
	T.Archetypes[2].Weight = 0.1;
	T.Archetypes[2].MaxAlive = 1;
	T.Archetypes[2].CooldownSeconds = 8;
	T.Archetypes[3].Name = "Boss";
	T.Archetypes[3].Weight = 0;
	T.Archetypes[3].HealthScale = 15;
	T.Archetypes[3].bGuaranteedDrop = true;
	T.Specials.resize(2);
	T.Specials[0].Name = "Dogs";
	T.Specials[0].FirstRound = 2;
	T.Specials[0].MinGap = 3;
	T.Specials[0].MaxGap = 4;
	T.Specials[0].Archetypes = {1};
	T.Specials[1].Name = "Boss";
	T.Specials[1].FirstRound = 4;
	T.Specials[1].CountScale = 0.5;
	T.Specials[1].BossArchetype = 3;
	T.Specials[1].BossPerExtraPlayer = 0.34;
	T.Drops.Kinds = {{"Ammo", 2, 1, 0}, {"Nuke", 1, 2, 1}, {"Damage", 1, 1, 0}};
	T.Flow.WarmupSeconds = 3;
	T.Flow.IntermissionSeconds = 3;
	return T;
}
}

namespace
{
std::uint64_t HashOf(const std::vector<Event>& Log)
{
	std::uint64_t Hash = 1;
	for (const Event& E : Log)
	{
		for (const double Value : {double(E.Type), double(E.Round), double(E.Enemy), double(E.Archetype), double(E.Index),
			double(E.Point), double(E.Player), E.Position.X, E.Position.Y, E.Health, E.Speed})
		{
			Hash = RandomStream::Mix(Hash ^ std::hash<double>()(Value));
		}
	}
	return Hash;
}

MatchSim BusyMatch(std::uint64_t Seed)
{
	MatchSim Sim(17);
	Sim.D.Configure(RichTuning());
	Sim.AddPoints(30);
	Sim.bKeepLog = true;
	for (int i = 0; i < 4; ++i) Sim.AddPlayer(0.8);
	Sim.Fault = {0.002, 0.01, 0.03, 0.05, 0.02, 0.05};
	Sim.D.Start(Seed);
	return Sim;
}
}

TEST(ThousandsOfMatchesStaySound)
{
	const int Matches = 2400 / Scale;
	int Rounds = 0, Over = 0, Spawns = 0, Tiers[4] = {};
	double Longest = 0;
	std::set<int> ChurnPhases;
	for (int Match = 0; Match < Matches && coretest::Failures() < 5; ++Match)
	{
		MatchSim Sim(Match);
		Sim.D.Configure(RichTuning());
		Sim.AddPoints(6 + Match % 40);
		for (int i = 0; i < 1 + Match % 8; ++i)
		{
			Sim.AddPlayer(Sim.Random.Unit()).bImmortal = Match % 3 == 0;
		}
		if (Match % 2)
		{
			Sim.Fault = {0.004, 0.01, 0.04, 0.05, 0.02, Match % 4 == 1 ? 0.15 : 0.0};
		}
		Sim.D.Start(Match);
		for (int i = 0; i < 1100; ++i)
		{
			Sim.Step(0.25);
			if (Sim.D.GetPhase() == RoundPhase::GameOver && i % 40 == 0)
			{
				for (SimPlayer& P : Sim.Players)
				{
					P.Health = 1;
					Sim.Set(P, PlayerCondition::Fighting);
				}
				Sim.Enemies.clear();
				Sim.D.Start(Match + i);
				Event E;
				while (Sim.D.PopEvent(E)) {}
			}
		}
		ExpectSound(Sim);
		Rounds += Sim.RoundsEnded;
		Over += Sim.GamesOver;
		Spawns += Sim.Spawns;
		Longest = std::max(Longest, Sim.LongestRound);
		for (int i = 0; i < 4; ++i) Tiers[i] += Sim.Tiers[i];
		ChurnPhases.insert(Sim.ChurnPhases.begin(), Sim.ChurnPhases.end());
	}
	std::printf("%d matches: %d rounds finished, %d defeats, %d spawns (normal %d, relaxed %d, visible %d), longest round %.0f s\n",
		Matches, Rounds, Over, Spawns, Tiers[0], Tiers[1], Tiers[2] + Tiers[3], Longest);
	EXPECT(Rounds > Matches * 2);
	EXPECT(Over > 0);
	for (const RoundPhase Phase : {RoundPhase::Warmup, RoundPhase::Active, RoundPhase::Intermission, RoundPhase::GameOver})
	{
		EXPECT(ChurnPhases.count(int(Phase)) == 1);
	}
}

/** Everything that can go wrong with an enemy goes wrong, and every round must still finish. */
TEST(EveryRoundEndsWhenEnemiesMisbehave)
{
	struct { const char* Name; Faults F; double Unreachable; } Cases[] = {
		{"vanish", {1, 0, 0, 0, 0, 0}, 0}, {"fall", {0, 1, 0, 0, 0, 0}, 0}, {"freeze", {0, 0, 1, 0, 0, 0}, 0},
		{"refused", {0, 0, 0, 1, 0, 0}, 0}, {"unanswered", {0, 0, 0, 0, 1, 0}, 0}, {"no path", {}, 1}};
	for (const auto& Case : Cases)
	{
		MatchSim Sim(5);
		Sim.D.Configure(RichTuning());
		Sim.AddPoints(20);
		for (const auto& [Id, Point] : Sim.Points)
		{
			if (Case.Unreachable > 0) Sim.Unreachable.insert(Id);
		}
		Sim.Fault = Case.F;
		// Too weak to matter: he only stops the match from being over.
		SimPlayer& P = Sim.AddPlayer(0);
		P.bImmortal = P.bKites = true;
		Sim.D.Start(1);
		double Seconds = 0;
		while (Sim.RoundsEnded < 3 && Seconds < 20000)
		{
			Sim.Step(0.5);
			Seconds += 0.5;
		}
		std::printf("%s: 3 rounds in %.0f s, %d spawned, %d starved\n", Case.Name, Seconds, Sim.Spawns, Sim.Starved);
		EXPECT_EQ(Sim.RoundsEnded, 3);
		ExpectSound(Sim);
	}
}

TEST(NoSpawnPointsStillEndsRounds)
{
	MatchSim Sim(1);
	Sim.AddPlayer(1);
	Sim.D.Start(1);
	for (int i = 0; i < 1000 && Sim.RoundsEnded < 2; ++i) Sim.Step(0.25);
	EXPECT_EQ(Sim.RoundsEnded, 2);
	EXPECT_EQ(Sim.Starved, 2);
	EXPECT_EQ(Sim.Spawns, 0);
	EXPECT_EQ(Sim.D.GetRound(), 1); // They end, but do not count.
}

TEST(RoundTwoHundredIsReachedByAnyTeamSize)
{
	for (const int Count : {1, 4, 8})
	{
		MatchSim Sim(Count);
		Tuning T;
		T.Flow.IntermissionSeconds = 2;
		Sim.D.Configure(T);
		Sim.AddPoints(60);
		Sim.ShotsToKill = 1;
		for (int i = 0; i < Count; ++i) Sim.AddPlayer(1).bImmortal = true;
		Sim.D.Start(9);
		double Hours = 0;
		while (Sim.D.GetRound() < 200 && Hours < 40)
		{
			Sim.Step(0.25);
			Hours += 0.25 / 3600;
		}
		EXPECT_EQ(Sim.D.GetRound(), 200);
		std::printf("%d players: round 200 after %.1f simulated hours, %d enemies\n", Count, Hours, Sim.Spawns);
		ExpectSound(Sim);
	}
}

TEST(ReliefFollowsEveryPeak)
{
	int Peaks = 0, Reliefs = 0;
	double Time[3] = {}, Spawned[3] = {}, Crowd[3] = {};
	double CalmAtEnd = 0;
	for (int Match = 0; Match < 60 / Scale; ++Match)
	{
		MatchSim Sim(Match);
		Sim.AddPoints(40);
		SimPlayer& P = Sim.AddPlayer(0.35);
		P.bImmortal = true;
		Sim.D.Start(Match);
		Sim.D.SkipToRound(15);
		PacePhase Last = PacePhase::BuildUp;
		int Before = 0;
		for (int i = 0; i < 4000; ++i)
		{
			Sim.Step(0.25);
			const Director::PlayerReport Report = Sim.D.GetPlayer(P.Id);
			if (Report.Pace != Last)
			{
				EXPECT(Last != PacePhase::Peak || Report.Pace == PacePhase::Relief);
				Peaks += Report.Pace == PacePhase::Peak;
				Reliefs += Report.Pace == PacePhase::Relief;
				CalmAtEnd += Last == PacePhase::Relief ? Report.Intensity : 0;
				Last = Report.Pace;
			}
			if (Sim.D.GetPhase() == RoundPhase::Active && Sim.D.GetLedger().Owed > 0)
			{
				const int Pace = int(Report.Pace);
				Time[Pace] += 0.25;
				Spawned[Pace] += Report.Spawned - Before;
				Crowd[Pace] += 0.25 * Report.Enemies;
			}
			Before = Report.Spawned;
		}
		ExpectSound(Sim);
	}
	const auto PerSecond = [&](PacePhase Pace) { return Spawned[int(Pace)] / Time[int(Pace)]; };
	const auto Average = [&](PacePhase Pace) { return Crowd[int(Pace)] / Time[int(Pace)]; };
	std::printf("%d peaks, %d reliefs; spawns per second: build %.2f, peak %.2f, relief %.2f; crowd: build %.1f, peak %.1f, relief %.1f; "
		"intensity when relief ends %.2f\n", Peaks, Reliefs, PerSecond(PacePhase::BuildUp), PerSecond(PacePhase::Peak),
		PerSecond(PacePhase::Relief), Average(PacePhase::BuildUp), Average(PacePhase::Peak), Average(PacePhase::Relief),
		CalmAtEnd / std::max(1, Reliefs));
	EXPECT(Peaks > 100 / Scale);
	EXPECT(std::abs(Peaks - Reliefs) <= 60 / Scale);
	EXPECT(PerSecond(PacePhase::Relief) < 0.45 * PerSecond(PacePhase::BuildUp));
	EXPECT(Average(PacePhase::Relief) < Average(PacePhase::Peak));
}

TEST(SkillNeverMakesTheGameHarder)
{
	const auto Play = [](double Skill, std::vector<double>& Healths)
	{
		MatchSim Sim(3);
		Sim.bKeepLog = true;
		Sim.AddPoints(40);
		SimPlayer& P = Sim.AddPlayer(Skill);
		P.bImmortal = true;
		Sim.D.Start(3);
		double HighestRate = 0, LowestRate = 1;
		while (Sim.RoundsEnded < 8 && Sim.Time < 6000)
		{
			Sim.Step(0.25);
			const double Rate = Sim.D.GetPlayer(P.Id).SpawnRate;
			HighestRate = std::max(HighestRate, Rate);
			LowestRate = std::min(LowestRate, Rate);
		}
		for (const Event& E : Sim.Log)
		{
			if (E.Type == EventType::SpawnEnemy) Healths.push_back(E.Health);
		}
		std::sort(Healths.begin(), Healths.end());
		EXPECT_EQ(HighestRate, 1.0);
		return LowestRate;
	};
	std::vector<double> Expert, Novice;
	EXPECT_EQ(Play(1, Expert), 1.0);
	EXPECT(Play(0, Novice) < 1);
	EXPECT(Expert.size() > 50);
	EXPECT(Expert == Novice); // The same enemies, only spread out differently.
}

/** Kiting raises pressure to its ceiling, which must not be enough to slow anything. */
TEST(KitingEarnsNoRelief)
{
	MatchSim Sim(4);
	Sim.AddPoints(40);
	SimPlayer& P = Sim.AddPlayer(1);
	P.bImmortal = P.bKites = true;
	P.Ammo = 0;
	Sim.D.Start(4);
	Sim.D.SkipToRound(20);
	double Highest = 0;
	for (int i = 0; i < 4000; ++i)
	{
		Sim.Step(0.25);
		Sim.D.ReportNearMiss(P.Id);
		const Director::PlayerReport Report = Sim.D.GetPlayer(P.Id);
		Highest = std::max(Highest, Report.Intensity);
		EXPECT_EQ(Report.SpawnRate, 1.0);
	}
	EXPECT_NEAR(Highest, Sim.D.GetTuning().Pacing.PressureCeiling, 0.001);
	EXPECT(Sim.D.GetPlayer(P.Id).Enemies == Sim.D.GetConcurrentLimit());
}

/** Even a player who hurts themselves all the time cannot stay in relief. */
TEST(ReliefIsRationed)
{
	const PacingTuning Pacing;
	PaceState State;
	double Relief = 0, Rate = 0;
	const int Steps = 40000;
	for (int i = 0; i < Steps; ++i)
	{
		AddHarm(State, 1);
		AdvancePace(State, Pacing, PaceInput(), 0.1);
		Relief += State.Phase == PacePhase::Relief;
		Rate += SpawnRate(State, Pacing);
	}
	const double Cycle = Pacing.MinBuildSeconds + Pacing.PeakSeconds + Pacing.MaxReliefSeconds;
	std::printf("constant harm: relief %.0f%% of the time, average rate %.2f\n", 100 * Relief / Steps, Rate / Steps);
	EXPECT_NEAR(Relief / Steps, Pacing.MaxReliefSeconds / Cycle, 0.02);
	EXPECT(Rate / Steps > 0.5);
}

/** One of four hides. The others must get the same stream as they would in a team that all fight. */
TEST(HidingDoesNotShiftTheLoad)
{
	double Share[2] = {};
	for (const bool bHide : {false, true})
	{
		double Others = 0, Seconds = 0;
		for (int Match = 0; Match < 12 / std::min(Scale, 3); ++Match)
		{
			MatchSim Sim(Match);
			Tuning T;
			T.Pacing.bEnabled = false;
			T.Budget = {2000, 0, 1, 1, 2000, 0};
			Sim.D.Configure(T);
			Sim.AddPoints(50);
			for (int i = 0; i < 4; ++i)
			{
				Sim.AddPlayer(1).bImmortal = true;
			}
			Sim.Players[0].bHides = bHide;
			// The hiding place cannot be reached at all.
			if (bHide) Sim.Players[0].Position = {-90000, -90000, 0};
			Sim.D.Start(Match);
			for (int i = 0; i < 1200; ++i) Sim.Step(0.25);
			for (int i = 1; i < 4; ++i) Others += Sim.D.GetPlayer(Sim.Players[i].Id).Spawned;
			Seconds += Sim.Time;
			EXPECT(bHide == (Sim.D.GetPlayer(Sim.Players[0].Id).Spawned == 0));
			ExpectSound(Sim);
		}
		Share[bHide] = Others / Seconds;
	}
	std::printf("spawns per second for three fighters: %.3f with a fourth fighting, %.3f with a fourth hiding\n", Share[0], Share[1]);
	EXPECT_NEAR(Share[1], Share[0], 0.03 * Share[0]);
}

TEST(PlayersGetEqualTurnsAtTheCap)
{
	MatchSim Sim(8);
	Tuning T;
	T.Concurrent = {5, 0, 1, 1, 5, 0};
	T.Budget = {2000, 0, 1, 1, 2000, 0};
	T.Pacing.bEnabled = false;
	T.SpawnInterval = {0.01, 0, 1, 1, 0.01, 0}; // Everybody is always due, so only the turns decide.
	Sim.D.Configure(T);
	Sim.AddPoints(60);
	for (int i = 0; i < 8; ++i) Sim.AddPlayer(1).bImmortal = true;
	Sim.D.Start(1);
	for (int i = 0; i < 8000; ++i) Sim.Step(0.1);
	int Least = 1000000, Most = 0;
	for (const SimPlayer& P : Sim.Players)
	{
		Least = std::min(Least, Sim.D.GetPlayer(P.Id).Spawned);
		Most = std::max(Most, Sim.D.GetPlayer(P.Id).Spawned);
	}
	std::printf("8 players sharing 5 places: %d to %d spawns each\n", Least, Most);
	EXPECT(Least > 50);
	EXPECT(Most - Least <= Most / 10);

	// Somebody who comes late starts level. They neither catch up on all those turns nor wait for the others to.
	const PlayerId Late = Sim.AddPlayer(1).Id;
	Sim.Players.back().bImmortal = true;
	std::map<PlayerId, int> Before;
	for (const SimPlayer& P : Sim.Players) Before[P.Id] = Sim.D.GetPlayer(P.Id).Spawned;
	for (int i = 0; i < 2000; ++i) Sim.Step(0.1);
	const int Turns = Sim.D.GetPlayer(Late).Spawned;
	const int Usual = Sim.D.GetPlayer(1000).Spawned - Before[1000];
	std::printf("a ninth player gets %d turns while the first gets %d\n", Turns, Usual);
	EXPECT(Usual > 50);
	EXPECT_NEAR(Turns, Usual, 0.15 * Usual);
	ExpectSound(Sim);
}

/** Leaving and coming back must not shave enemies off the round. */
TEST(ChurnNeverDriftsTheRound)
{
	MatchSim Sim(2);
	Tuning T = RichTuning();
	T.Specials.clear();
	Sim.D.Configure(T);
	for (int i = 0; i < 4; ++i) Sim.AddPlayer(1);
	Sim.AddPoints(20);
	Sim.D.Start(2);
	Sim.D.SkipToRound(25);
	for (int i = 0; i < 200 && Sim.D.GetLedger().Killed < 20; ++i) Sim.Step(0.25);
	const auto Points = [&]
	{
		int Sum = 0;
		for (int i = 0; i < 4; ++i) Sum += Sim.D.GetOwed(i) * T.Archetypes[i].Cost;
		return Sum;
	};
	const int Before = Points();
	EXPECT(Before > 40);
	for (int i = 0; i < 500; ++i)
	{
		Sim.D.SetPlayer(1000 + i % 3, PlayerCondition::Absent);
		EXPECT(Points() < Before);
		Sim.D.SetPlayer(1001 + i % 2, i % 2 ? PlayerCondition::Fighting : PlayerCondition::Dead);
		Sim.D.SetPlayer(1000 + i % 3, i % 2 ? PlayerCondition::Fighting : PlayerCondition::Dead);
		EXPECT(std::abs(Points() - Before) <= 1);
		EXPECT(Sim.D.IsConsistent());
	}
	// Alone, a quarter of the way: what is owed shrinks to the one-player budget.
	for (int i = 0; i < 3; ++i) Sim.D.SetPlayer(1000 + i, PlayerCondition::Absent);
	const double Ratio = double(BudgetFor(T, 25, 1, -1)) / BudgetFor(T, 25, 4, -1);
	EXPECT_NEAR(Points(), Before * Ratio, 2);
}

TEST(MatchEndsAndRestarts)
{
	MatchSim Sim(1);
	Tuning T;
	T.Flow.WarmupSeconds = 1;
	T.Flow.AbandonSeconds = 5;
	T.Flow.NobodyReadySeconds = 4;
	Sim.D.Configure(T);
	Sim.AddPoints(20);
	EXPECT(Sim.D.GetPhase() == RoundPhase::Idle);
	EXPECT(!Sim.D.SkipToRound(3));

	// Nobody there: abandoned.
	Sim.D.Start(1);
	for (int i = 0; i < 40; ++i) Sim.Step(0.25);
	EXPECT(Sim.D.GetMatchEnd() == MatchEnd::Abandoned);

	// One goes down, the other stands: the match goes on. Both down: it is over after the delay.
	Sim.AddPlayer(0).bHides = true;
	Sim.AddPlayer(0).bHides = true;
	Sim.D.Start(2);
	for (int i = 0; i < 20; ++i) Sim.Step(0.25);
	EXPECT(Sim.D.GetPhase() == RoundPhase::Active);
	Sim.D.SetPlayer(1000, PlayerCondition::Down);
	for (int i = 0; i < 40; ++i) Sim.Step(0.25);
	EXPECT(Sim.D.GetPhase() == RoundPhase::Active);
	Sim.D.SetPlayer(1001, PlayerCondition::Dead);
	Sim.D.SetPlayer(1000, PlayerCondition::Fighting); // Got up in time.
	Sim.Step(0.25);
	Sim.D.SetPlayer(1000, PlayerCondition::Down);
	for (int i = 0; i < 11; ++i) Sim.Step(0.25);
	EXPECT(Sim.D.GetPhase() == RoundPhase::Active);
	for (int i = 0; i < 2; ++i) Sim.Step(0.25);
	EXPECT(Sim.D.GetMatchEnd() == MatchEnd::Defeated);

	// A restart leaves nothing behind. Everyone still dead: the round waits, then gives up.
	const int Living = int(Sim.Enemies.size());
	Sim.Removed = 0;
	Sim.D.Start(3);
	Event E;
	while (Sim.D.PopEvent(E)) Sim.Handle(E);
	EXPECT_EQ(Sim.Removed, Living);
	EXPECT_EQ(Sim.D.GetRound(), 0);
	for (int i = 0; i < 8; ++i) Sim.Step(0.25);
	EXPECT(Sim.D.GetPhase() == RoundPhase::Warmup);
	for (int i = 0; i < 20; ++i) Sim.Step(0.25);
	EXPECT(Sim.D.GetMatchEnd() == MatchEnd::Defeated);
}

TEST(AServerThatRestartsByItselfWaitsForPlayers)
{
	MatchSim Sim(1);
	Tuning T;
	T.Flow.AutoRestartSeconds = 5;
	T.Flow.AbandonSeconds = 2;
	Sim.D.Configure(T);
	Sim.AddPoints(20);
	Sim.AddPlayer(0).bHides = true;
	Sim.D.Start(1);
	Sim.D.SkipToRound(7);
	for (int i = 0; i < 20; ++i) Sim.Step(0.25);
	Sim.Set(Sim.Players[0], PlayerCondition::Dead);
	for (int i = 0; i < 16; ++i) Sim.Step(0.25);
	EXPECT(Sim.D.GetMatchEnd() == MatchEnd::Defeated);
	EXPECT(Sim.D.GetTimeLeft() > 0);
	Sim.Set(Sim.Players[0], PlayerCondition::Absent);
	for (int i = 0; i < 100; ++i) Sim.Step(0.25);
	EXPECT(Sim.D.GetPhase() == RoundPhase::GameOver);
	Sim.Set(Sim.Players[0], PlayerCondition::Fighting);
	Sim.Step(0.25);
	EXPECT(Sim.D.GetPhase() == RoundPhase::Warmup);
	EXPECT_EQ(Sim.D.GetRound(), 0);
	ExpectSound(Sim);
}

TEST(SkippingARoundLeavesNothingBehind)
{
	MatchSim Sim = BusyMatch(6);
	Sim.Fault = Faults();
	while (Sim.D.GetLedger().Alive < 4) Sim.Step(0.25);
	for (const int Wanted : {30, 7, 200, -4})
	{
		EXPECT(Sim.D.SkipToRound(Wanted));
		EXPECT(Sim.D.IsConsistent());
		Sim.Step(0.25);
		Sim.Enemies.clear();
		EXPECT_EQ(Sim.D.GetRound(), Wanted < 1 ? 1 : Wanted);
		for (int i = 0; i < 40; ++i) Sim.Step(0.25);
	}
	EXPECT(Sim.Removed > 0);
	EXPECT_EQ(Sim.Inconsistent, 0);
}

TEST(FinalRoundWins)
{
	MatchSim Sim(1);
	Tuning T;
	T.Flow.FinalRound = 2;
	Sim.D.Configure(T);
	Sim.AddPoints(30);
	Sim.AddPlayer(1).bImmortal = true;
	Sim.D.Start(1);
	for (int i = 0; i < 3000; ++i) Sim.Step(0.25);
	EXPECT(Sim.D.GetMatchEnd() == MatchEnd::Completed);
	EXPECT_EQ(Sim.RoundsEnded, 2);
}

TEST(EqualSeedsGiveEqualMatches)
{
	MatchSim A = BusyMatch(1), B = BusyMatch(1), C = BusyMatch(2);
	for (int i = 0; i < 2400; ++i)
	{
		A.Step(0.25);
		B.Step(0.25);
		C.Step(0.25);
	}
	EXPECT(A.Log.size() > 100);
	EXPECT_EQ(HashOf(A.Log), HashOf(B.Log));
	EXPECT(HashOf(A.Log) != HashOf(C.Log));
}

/** Saved at any moment and restored into a new director, the match continues exactly as it would have. */
TEST(RestoredMatchesContinueIdentically)
{
	int Phases = 0;
	std::size_t Largest = 0;
	for (int Run = 0; Run < 40 / std::min(Scale, 4); ++Run)
	{
		MatchSim A = BusyMatch(Run);
		for (int i = 0; i < 30 + Run * 37; ++i) A.Step(0.25);
		const RoundPhase Wanted = Run % 3 ? RoundPhase::Active : RoundPhase::Intermission;
		for (int i = 0; i < 4000 && A.D.GetPhase() != Wanted; ++i) A.Step(0.25);
		std::vector<std::uint8_t> Bytes;
		A.D.Save(Bytes);
		Largest = std::max(Largest, Bytes.size());
		Phases |= 1 << int(A.D.GetPhase());

		MatchSim B = A;
		B.D = Director();
		B.D.Configure(RichTuning());
		for (const auto& [Id, Point] : B.Points) B.D.Points().Add(Point);
		REQUIRE(B.D.Load(Bytes));
		std::vector<std::uint8_t> Again;
		B.D.Save(Again);
		EXPECT(Again == Bytes);
		for (int i = 0; i < 800; ++i)
		{
			A.Step(0.25);
			B.Step(0.25);
		}
		EXPECT_EQ(HashOf(B.Log), HashOf(A.Log));
		EXPECT_EQ(B.Mismatched, 0);
	}
	std::printf("largest save %zu bytes\n", Largest);
	EXPECT(Phases & (1 << int(RoundPhase::Active)));
	EXPECT(Phases & (1 << int(RoundPhase::Intermission)));
}

TEST(RestoredWithoutActorsOwesThemAgain)
{
	MatchSim Sim = BusyMatch(3);
	Sim.Fault = Faults();
	Sim.D.SkipToRound(6);
	while (Sim.D.GetLedger().Alive < 5) Sim.Step(0.25);
	const auto PointsLeft = [&Sim]
	{
		const std::vector<Archetype>& Kinds = Sim.D.GetTuning().Archetypes;
		int Sum = 0;
		for (int i = 0; i < 4; ++i) Sum += Sim.D.GetOwed(i) * Kinds[i].Cost;
		for (const auto& [Id, Foe] : Sim.Enemies) Sum += Kinds[Foe.Archetype].Cost;
		return Sum;
	};
	const RoundLedger Before = Sim.D.GetLedger();
	const int Points = PointsLeft();
	Sim.D.ForgetWorld();
	EXPECT_EQ(Sim.D.GetParticipants(), 0);
	EXPECT_EQ(Sim.D.GetLedger().Alive + Sim.D.GetLedger().Pending, 0);
	for (SimPlayer& P : Sim.Players) Sim.Set(P, PlayerCondition::Fighting);
	Sim.Enemies.clear();
	EXPECT(std::abs(PointsLeft() - Points) <= 1);
	EXPECT_EQ(Sim.D.GetLedger().Killed, Before.Killed);
	EXPECT(Sim.D.IsConsistent());
	const int Ended = Sim.RoundsEnded;
	while (Sim.RoundsEnded == Ended && Sim.Time < 2000) Sim.Step(0.25);
	EXPECT(Sim.RoundsEnded > Ended);
	ExpectSound(Sim);
}

/** Going back to an earlier save must not give out the number of an enemy the host has already seen. */
TEST(EnemyNumbersAreNeverUsedTwice)
{
	MatchSim Sim(3);
	Sim.AddPoints(20);
	const PlayerId Player = Sim.AddPlayer(0).Id;
	Sim.D.SetPlayerView(Player, {{}, {0, 0, 160}, {1, 0, 0}, {}});
	Sim.D.Start(1);
	std::vector<std::uint8_t> Early;
	Sim.D.Save(Early);
	EnemyId Highest = 0;
	const auto Run = [&]
	{
		int Seen = 0;
		for (int i = 0; i < 200; ++i)
		{
			Sim.D.Tick(0.25, Sim);
			Event E;
			while (Sim.D.PopEvent(E))
			{
				if (E.Type != EventType::SpawnEnemy) continue;
				EXPECT(E.Enemy > Highest);
				Sim.D.ConfirmSpawn(E.Enemy);
				++Seen;
				Highest = std::max(Highest, E.Enemy);
			}
		}
		EXPECT(Seen > 3);
	};
	Run();
	EXPECT(Sim.D.Load(Early));
	Sim.D.SetPlayer(Player, PlayerCondition::Fighting);
	Sim.D.SetPlayerView(Player, {{}, {0, 0, 160}, {1, 0, 0}, {}});
	Run();
}

TEST(DamagedSavesAreRefused)
{
	MatchSim Sim = BusyMatch(4);
	for (int i = 0; i < 300; ++i) Sim.Step(0.25);
	std::vector<std::uint8_t> Bytes;
	Sim.D.Save(Bytes);
	const std::vector<std::uint8_t> Good = Bytes;
	const auto Refused = [&](std::span<const std::uint8_t> Data)
	{
		const bool bLoaded = Sim.D.Load(Data);
		std::vector<std::uint8_t> After;
		Sim.D.Save(After);
		return !bLoaded && After == Good;
	};
	for (std::size_t i = 0; i < Good.size(); i += 1 + Good.size() / 300)
	{
		EXPECT(Refused(std::span(Good).first(i)));
		Bytes = Good;
		Bytes[i] ^= 0x41;
		EXPECT(Refused(Bytes));
	}
	Director Other;
	EXPECT(!Other.Load(Good)); // Saved with other archetypes.

	// With a correct checksum, nonsense must be refused or at least be safe to run.
	RandomStream Random(5, 5);
	int Accepted = 0;
	for (int Trial = 0; Trial < 3000 / Scale; ++Trial)
	{
		Bytes = Good;
		for (int i = 0; i < 1 + Trial % 3; ++i) Bytes[12 + Random.Below(int(Bytes.size()) - 20)] = std::uint8_t(Random.Next());
		std::uint64_t Hash = 14695981039346656037ull;
		for (std::size_t i = 0; i < Bytes.size() - 8; ++i) Hash = (Hash ^ Bytes[i]) * 1099511628211ull;
		for (int i = 0; i < 8; ++i) Bytes[Bytes.size() - 8 + i] = std::uint8_t(Hash >> (8 * i));
		MatchSim Copy = Sim;
		if (Copy.D.Load(Bytes))
		{
			++Accepted;
			for (int i = 0; i < 20; ++i)
			{
				Copy.D.Tick(0.25, Copy);
				Event E;
				while (Copy.D.PopEvent(E))
				{
					if (E.Type == EventType::SpawnEnemy) Copy.D.ConfirmSpawn(E.Enemy);
				}
				EXPECT(Copy.D.IsConsistent());
			}
		}
	}
	std::printf("%d of %d tampered saves were still valid\n", Accepted, 3000 / Scale);
}

TEST(LargestSetupIsFast)
{
	MatchSim Sim(6);
	Tuning T;
	T.MaxConcurrent = 250;
	T.Concurrent = {250, 0, 1, 1, 250, 0};
	T.Budget = {20000, 0, 1, 1, 20000, 0};
	T.SpawnInterval = {0.02, 0, 1, 1, 0.02, 0};
	Sim.D.Configure(T);
	Sim.Size = 20000;
	Sim.AddPoints(1000);
	for (int i = 0; i < 8; ++i) Sim.AddPlayer(1).bImmortal = true;
	Sim.D.Start(1);
	for (int i = 0; i < 400; ++i) Sim.Step(0.1);
	Sim.PathQueries = Sim.SightQueries = 0;
	const int Before = Sim.Spawns;
	double Worst = 0, Sum = 0;
	const int Ticks = 1000 / Scale;
	for (int i = 0; i < Ticks; ++i)
	{
		Sim.MovePlayers(0.1);
		Sim.SendViews();
		const auto Start = std::chrono::steady_clock::now();
		Sim.D.Tick(0.1, Sim);
		const double Us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - Start).count();
		Worst = std::max(Worst, Us);
		Sum += Us;
		Event E;
		while (Sim.D.PopEvent(E)) Sim.Handle(E);
		Sim.Fight(0.1);
	}
	const int Spawned = Sim.Spawns - Before;
	std::printf("8 players, 1000 points, %d alive: %.0f us per tick, worst %.0f us, %.1f path and %.1f sight queries per spawn\n",
		Sim.D.GetLedger().Alive, Sum / Ticks, Worst, double(Sim.PathQueries) / Spawned, double(Sim.SightQueries) / Spawned);
	EXPECT(Spawned > 100 / Scale);
	EXPECT(double(Sim.PathQueries) / Ticks <= T.Spawning.PathQueriesPerTick);
	ExpectSound(Sim);
}
