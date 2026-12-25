// Players and hosts that try, on purpose or not, to get rounds for free or to keep them from ending.
#include "MatchSim.h"

#include <cstdio>
#include <functional>

namespace
{
SpawnPoint PointAt(PointId Id, double X, double Y = 0)
{
	SpawnPoint P;
	P.Id = Id;
	P.Position = {X, Y, 0};
	return P;
}

/** One player at the origin, looking along X, in a world whose answers each test sets. */
struct Stage : WorldQuery
{
	Director D;
	/** Lengths of paths to the player. */
	std::function<double(const SpawnPoint&, PlayerId)> Path = [](const SpawnPoint&, PlayerId) { return 2000.0; };
	std::function<bool(const Vec3&)> Sight = [](const Vec3&) { return false; };
	std::map<EnemyId, Vec3> Living;
	std::vector<Event> Log;
	double Time = 0;
	int PathQueries = 0;

	double PathDistance(const SpawnPoint& Point, PlayerId Player) override { ++PathQueries; return Path(Point, Player); }
	bool HasLineOfSight(PlayerId, const Vec3& At) override { return Sight(At); }
	bool CanCollect(PlayerId, const Vec3&) override { return true; }

	void Look(PlayerId Id, double X, double Y = 0) { D.SetPlayerView(Id, {{X, Y, 0}, {X, Y, 160}, {1, 0, 0}, {}}); }
	void Begin(Tuning T)
	{
		T.Flow.WarmupSeconds = 0;
		D.Configure(T);
		D.SetPlayer(1, PlayerCondition::Fighting);
		Look(1, 0);
		D.Start(1);
	}
	/** Spawn answers whether the host manages to create the enemy. */
	void Run(double Seconds, const std::function<bool(const Event&)>& Spawn = [](const Event&) { return true; })
	{
		for (const double Until = Time + Seconds; Time < Until - 1e-9; Time += 0.1)
		{
			D.Tick(0.1, *this);
			Event E;
			while (D.PopEvent(E))
			{
				Log.push_back(E);
				if (E.Type == EventType::RemoveEnemy) Living.erase(E.Enemy);
				if (E.Type != EventType::SpawnEnemy) continue;
				if (Spawn(E)) { D.ConfirmSpawn(E.Enemy); Living[E.Enemy] = E.Position; }
				else D.SpawnFailed(E.Enemy);
			}
			EXPECT(D.IsConsistent());
		}
	}
	int Count(EventType Type) const
	{
		return int(std::count_if(Log.begin(), Log.end(), [Type](const Event& E) { return E.Type == Type; }));
	}
};
}

/** Standing where nothing can come must not win a single round, however long it lasts. */
TEST(HidingWinsNothing)
{
	Stage S;
	Tuning T;
	T.Flow.FinalRound = 3;
	S.Path = [](const SpawnPoint&, PlayerId) { return -1.0; };
	S.Begin(T);
	S.D.Points().Add(PointAt(1, -2000));
	S.Run(3600);
	EXPECT_EQ(S.D.GetRound(), 1);
	EXPECT(S.D.GetPhase() != RoundPhase::GameOver);
	EXPECT(S.Count(EventType::RoundEnded) > 10); // It does end, again and again.
	// Coming down is all it takes.
	S.Path = [](const SpawnPoint&, PlayerId) { return 2000.0; };
	const auto KillAll = [&]
	{
		while (!S.Living.empty())
		{
			S.D.EnemyKilled(S.Living.begin()->first, 1, {}, S);
			S.Living.erase(S.Living.begin());
		}
	};
	for (int i = 0; i < 3000 && S.D.GetRound() < 3; ++i) { S.Run(0.1); KillAll(); }
	EXPECT_EQ(S.D.GetRound(), 3);
}

/** On top of a car the horde gathers around the player and waits. Nobody fights, so nobody has survived anything. */
TEST(StandingAboveTheHordeWinsNothing)
{
	Stage S;
	S.Begin(Tuning());
	for (int i = 0; i < 6; ++i) S.D.Points().Add(PointAt(i + 1, -2000, 400 * i));
	while (S.Time < 7200)
	{
		S.Run(1);
		for (const auto& [Id, At] : S.Living) S.D.SetEnemyPosition(Id, {150, 0, -250});
	}
	EXPECT(S.Count(EventType::RoundEnded) > 3);
	EXPECT_EQ(S.D.GetRound(), 1);
}

/** Stepping out of reach for the last few enemies is not worth a round, but neither is it held against anybody. */
TEST(ARoundCountsWhenNearlyAllOfItWasFought)
{
	for (const auto& [Kills, bCounts] : {std::pair{17, false}, {18, true}, {20, true}})
	{
		Stage S;
		Tuning T;
		T.Budget = {20, 0, 1, 1, 20, 0};
		S.Begin(T);
		S.D.Points().Add(PointAt(1, -2000));
		int Killed = 0;
		S.Path = [&, Most = Kills](const SpawnPoint&, PlayerId) { return Killed + int(S.Living.size()) < Most ? 2000.0 : -1.0; };
		while (S.Count(EventType::RoundEnded) == 0 && S.Time < 1000)
		{
			S.D.SetZoneOpen(5, true); // Asks for every path again.
			S.Run(0.1);
			while (!S.Living.empty())
			{
				S.D.EnemyKilled(S.Living.begin()->first, 1, {}, S);
				S.Living.erase(S.Living.begin());
				++Killed;
			}
		}
		EXPECT_EQ(Killed, Kills);
		EXPECT_EQ(S.D.WillRepeat(), !bCounts);
		S.Run(15);
		EXPECT_EQ(S.D.GetRound(), bCounts ? 2 : 1);
	}
}

/** Killing half of a round and hiding from the rest must not be a way to earn kills and drops for ever. */
TEST(ARoundCannotBeFarmed)
{
	Stage S;
	Tuning T;
	T.Budget = {40, 0, 1, 1, 40, 0};
	T.Drops.Kinds = {{"Ammo", 1, 1, 0}};
	T.Drops.ChancePerKill = 1;
	T.Drops.MaxPerRound = 4;
	T.Drops.MinSecondsBetween = 0;
	S.Begin(T);
	S.D.Points().Add(PointAt(1, -2000));
	int Killed = 0, Goal = 20;
	S.Path = [&](const SpawnPoint&, PlayerId) { return Killed < Goal ? 2000.0 : -1.0; };
	int Rounds = 0;
	for (; Rounds < 20 && S.D.GetRound() < 2; ++Rounds)
	{
		while (S.D.GetPhase() != RoundPhase::Active && S.Time < 5000) S.Run(0.1);
		if (S.D.GetRound() == 2) break;
		Goal = Killed + std::max(1, S.D.GetLedger().Total / 2);
		while (S.D.GetPhase() == RoundPhase::Active && S.Time < 5000)
		{
			S.Run(0.1);
			while (!S.Living.empty())
			{
				Killed += S.D.EnemyKilled(S.Living.begin()->first, 1, {}, S);
				S.Living.erase(S.Living.begin());
			}
		}
	}
	std::printf("hiding from half of 40 enemies each time: %d kills in %d rounds\n", Killed, Rounds);
	EXPECT_EQ(S.D.GetRound(), 2);
	EXPECT(Killed >= 36 && Killed <= 44);
	EXPECT_EQ(S.Count(EventType::Drop), 4);
}

/** However many others were killed, a round whose boss was only waited out does not count. */
TEST(ABossCannotBeWaitedOut)
{
	Stage S;
	Tuning T;
	T.Budget = {30, 0, 1, 1, 30, 0};
	T.Archetypes.resize(2);
	T.Archetypes[1].Name = "Boss";
	T.Archetypes[1].Weight = 0;
	T.Specials.resize(1);
	T.Specials[0] = {"Boss", 1, 1, 1, 1, 1, 1, {}, 1, 1, 0};
	S.Begin(T);
	for (const PointId Id : {1, 2})
	{
		SpawnPoint P = PointAt(Id, -2000, 500.0 * Id);
		P.Archetypes = Id; // The second one is for the boss, and the players stay where he cannot come.
		S.D.Points().Add(P);
	}
	S.Path = [](const SpawnPoint& Point, PlayerId) { return Point.Id == 1 ? 2000.0 : -1.0; };
	while (S.Count(EventType::RoundEnded) == 0 && S.Time < 1000)
	{
		S.Run(0.1);
		while (!S.Living.empty())
		{
			S.D.EnemyKilled(S.Living.begin()->first, 1, {}, S);
			S.Living.erase(S.Living.begin());
		}
	}
	EXPECT_EQ(S.D.GetLedger().Killed, 30);
	EXPECT(S.D.WillRepeat());
	S.Run(13);
	EXPECT_EQ(S.D.GetRound(), 1);
	EXPECT_EQ(S.D.GetSpecial(), -1);
}

/** A boss that fits nowhere, or a class that never spawns, must not hold up the match for ever. */
TEST(WhatCannotSpawnDoesNotHoldUpTheMatch)
{
	for (const bool bBoss : {false, true})
	{
		Stage S;
		Tuning T;
		T.Budget = {8, 0, 1, 1, 8, 0};
		T.Archetypes.resize(2);
		T.Archetypes[1].Name = "Broken";
		if (bBoss)
		{
			T.Archetypes[1].Weight = 0;
			T.Specials.resize(1);
			T.Specials[0] = {"Boss", 2, 1, 1, 0, 1, 1, {}, 1, 1, 0};
		}
		S.Begin(T);
		for (int i = 0; i < 6; ++i)
		{
			SpawnPoint P = PointAt(i + 1, -2000, 400 * i);
			P.Archetypes = bBoss ? 1 : 3; // The boss has no place at all.
			S.D.Points().Add(P);
		}
		while (S.D.GetRound() < 4 && S.Time < 1500)
		{
			S.Run(0.1, [](const Event& E) { return E.Archetype == 0; });
			while (!S.Living.empty())
			{
				S.D.EnemyKilled(S.Living.begin()->first, 1, {}, S);
				S.Living.erase(S.Living.begin());
			}
		}
		std::printf("%s: round 4 after %.0f s\n", bBoss ? "boss without a place" : "class that never spawns", S.Time);
		EXPECT_EQ(S.D.GetRound(), 4);
	}

	// Nothing spawns at all: every round ends, and none counts.
	Stage S;
	S.Begin(Tuning());
	S.D.Points().Add(PointAt(1, -2000));
	S.Run(600, [](const Event&) { return false; });
	EXPECT(S.Count(EventType::RoundEnded) > 5);
	EXPECT_EQ(S.D.GetRound(), 1);
}

/** With every point in plain view and none far away, looking at them all must not keep enemies out. */
TEST(WatchingEverySpawnPointIsNoEscape)
{
	Stage S;
	S.Sight = [](const Vec3&) { return true; };
	S.Begin(Tuning());
	for (int i = 0; i < 6; ++i) S.D.Points().Add(PointAt(i + 1, 1500, 150 * i - 400));
	S.Run(44);
	EXPECT(S.Count(EventType::SpawnEnemy) > 0);
	EXPECT_EQ(S.Count(EventType::RoundEnded), 0);
}

/** Enemies that take their time at the only window block it. The rest must come later, not be forgotten. */
TEST(ACrowdedSpawnPointLosesNoEnemies)
{
	Stage S;
	Tuning T;
	T.Budget = {30, 0, 1, 1, 30, 0};
	T.SpawnInterval = {0.3, 0, 1, 1, 0.3, 0}; // As in round 40.
	S.Begin(T);
	S.D.Points().Add(PointAt(1, -2000));
	std::map<EnemyId, double> Since;
	while (S.D.GetRound() < 2 && S.Time < 3000)
	{
		// Bodies are 80 wide, so the third one does not fit.
		S.Run(0.1, [&](const Event& E)
		{
			const bool bFits = Since.size() < 2;
			if (bFits) Since[E.Enemy] = S.Time;
			return bFits;
		});
		for (auto It = Since.begin(); It != Since.end();)
		{
			S.D.ReportEnemyActivity(It->first);
			if (S.Time - It->second < 25) { ++It; continue; }
			S.D.EnemyKilled(It->first, 1, {}, S);
			It = Since.erase(It);
		}
		if (S.Count(EventType::RoundEnded)) break;
	}
	EXPECT_EQ(S.D.GetLedger().Killed, 30);
	EXPECT_EQ(S.D.GetLedger().Refunded, 0);
}

/** An enemy below the floor follows the player from there. It is close, it moves, and nobody can ever fight it. */
TEST(AnEnemyUnderTheFloorIsReplaced)
{
	Stage S;
	Tuning T;
	T.Budget = {1, 0, 1, 1, 1, 0};
	S.Begin(T);
	S.D.Points().Add(PointAt(1, -2000));
	while (S.Living.empty() && S.Time < 10) S.Run(0.1);
	const auto Haunt = [&](double Seconds)
	{
		const double Start = S.Time;
		while (S.Time < Start + Seconds && S.Count(EventType::RemoveEnemy) == 0)
		{
			S.D.SetEnemyPosition(S.Living.begin()->first, {500 * std::sin(S.Time), 0, -600});
			S.Run(0.5);
		}
	};
	Haunt(300); // While a path exists this is an ordinary chase, for as long as the player likes.
	EXPECT_EQ(S.Count(EventType::RemoveEnemy), 0);
	S.Path = [](const SpawnPoint& From, PlayerId) { return From.Position.Z < -500 ? -1.0 : 2000.0; };
	Haunt(300);
	EXPECT_EQ(S.Count(EventType::RemoveEnemy), 1);
}

/** Everybody is down for a while, so the enemies stand about. That is no reason to replace them. */
TEST(EnemiesMayWaitForARevive)
{
	Stage S;
	Tuning T;
	T.Budget = {5, 0, 1, 1, 5, 0};
	T.Flow.GameOverDelay = 60;
	S.Begin(T);
	S.D.Points().Add(PointAt(1, -2000));
	S.Run(14);
	EXPECT_EQ(S.Living.size(), 5u);
	for (const PlayerCondition Out : {PlayerCondition::Down, PlayerCondition::Absent})
	{
		for (const auto& [Id, At] : S.Living) S.D.ReportEnemyActivity(Id);
		S.D.SetPlayer(1, Out);
		S.Run(40);
		S.D.SetPlayer(1, PlayerCondition::Fighting);
		S.Look(1, 0);
		S.Run(10);
		EXPECT_EQ(S.Count(EventType::RemoveEnemy), 0);
	}
	S.Run(10);
	EXPECT(S.Count(EventType::RemoveEnemy) > 0); // From then on the usual patience applies.
}

/** The last kill and the last player's fall in one tick: the round was won, and the fallen may be respawned. */
TEST(TheLastKillCountsEvenWhenEverybodyFalls)
{
	for (const bool bLate : {false, true})
	{
		Stage S;
		Tuning T;
		T.Budget = {1, 0, 1, 1, 1, 0};
		S.Begin(T);
		S.D.Points().Add(PointAt(1, -2000));
		while (S.Living.empty() && S.Time < 10) S.Run(0.1);
		S.D.SetPlayer(1, PlayerCondition::Down);
		if (bLate) S.Run(2.9); // The next tick would end the match.
		EXPECT(S.D.EnemyKilled(S.Living.begin()->first, 1, {}, S));
		S.Run(0.1);
		EXPECT(S.D.GetPhase() == RoundPhase::Intermission);
		EXPECT(!S.D.WillRepeat());
		S.D.SetPlayer(1, PlayerCondition::Fighting);
		S.Run(13);
		EXPECT_EQ(S.D.GetRound(), 2);
	}
}

/** The last enemy chases somebody who disconnects. It must end up with the others, or wait for the player's return. */
TEST(TheLastEnemySurvivesItsPlayerLeaving)
{
	for (const bool bAlone : {false, true})
	{
		Stage S;
		Tuning T;
		T.Budget = {1, 0, 1, 1, 1, 0};
		S.Begin(T);
		if (!bAlone) { S.D.SetPlayer(2, PlayerCondition::Fighting); S.Look(2, 9000); }
		S.D.Points().Add(PointAt(1, -2000));
		while (S.Living.empty() && S.Time < 10) S.Run(0.1);
		const EnemyId Last = S.Living.begin()->first;
		S.D.SetPlayer(1, PlayerCondition::Absent);
		if (bAlone)
		{
			S.Run(50);
			EXPECT(S.D.GetPhase() == RoundPhase::Active);
			S.D.SetPlayer(1, PlayerCondition::Fighting);
			S.Look(1, 0);
			S.Run(5);
			EXPECT_EQ(S.D.GetPlayer(1).Enemies, 1);
		}
		else
		{
			double X = -2000;
			for (; X < 8800; X += 60) { S.D.SetEnemyPosition(Last, {X, 0, 0}); S.Run(0.5); }
			EXPECT_EQ(S.D.GetPlayer(2).Enemies, 1);
		}
		EXPECT_EQ(S.Count(EventType::RemoveEnemy), 0);
		EXPECT(S.D.EnemyKilled(Last, 2, {}, S));
		S.Run(0.1);
		EXPECT_EQ(S.Count(EventType::RoundEnded), 1);
	}
}

/** After loading a save or coming back, a player may need a while to choose a character. */
TEST(ArrivingPlayersHaveTimeToSpawn)
{
	Stage S;
	S.Begin(Tuning());
	S.D.Points().Add(PointAt(1, -2000));
	S.Run(5);
	std::vector<std::uint8_t> Bytes;
	S.D.Save(Bytes);
	EXPECT(S.D.Load(Bytes));
	S.D.ForgetWorld();
	S.D.SetPlayer(1, PlayerCondition::Dead);
	S.Run(30);
	EXPECT(S.D.GetPhase() == RoundPhase::Active);
	S.D.SetPlayer(1, PlayerCondition::Fighting);
	S.Run(1);
	S.D.SetPlayer(1, PlayerCondition::Spectating); // This time they really died, in a game that marks it like this.
	S.D.SetPlayer(1, PlayerCondition::Dead);
	S.Run(3.5);
	EXPECT(S.D.GetMatchEnd() == MatchEnd::Defeated);

	// The match started with the first player, while a friend was still choosing. That friend may carry on alone.
	Stage Two;
	Two.D.SetPlayer(2, PlayerCondition::Dead);
	Two.Begin(Tuning());
	Two.Run(5);
	Two.D.SetPlayer(1, PlayerCondition::Dead);
	Two.Run(30);
	EXPECT(Two.D.GetPhase() != RoundPhase::GameOver);

	Stage Idle;
	Idle.Begin(Tuning());
	Idle.Run(5);
	Idle.D.SetPlayer(1, PlayerCondition::Absent);
	Idle.D.SetPlayer(1, PlayerCondition::Dead);
	Idle.Run(61); // But not for ever.
	EXPECT(Idle.D.GetMatchEnd() == MatchEnd::Defeated);
}

/** The game says a player fights, but their body is gone. Living enemies must not wait for it. */
TEST(APlayerWithoutABodyDoesNotHoldTheRound)
{
	Stage S;
	Tuning T;
	T.Budget = {3, 0, 1, 1, 3, 0};
	S.Begin(T);
	S.D.Points().Add(PointAt(1, -2000));
	S.Run(8);
	EXPECT(S.Living.size() > 1);
	S.D.SetPlayer(1, PlayerCondition::Absent);
	S.D.SetPlayer(2, PlayerCondition::Fighting); // Never sends a view.
	S.Run(1200);
	EXPECT(S.Count(EventType::RoundEnded) > 0);
}

namespace
{
/** A building: 1200 points in 120 by 120 m, most of them in rooms and on floors with no way to the players. */
struct Building
{
	MatchSim Sim{3};

	Building(double Closed, int Players)
	{
		Tuning T;
		T.Pacing.bEnabled = false;
		T.Budget = {20000, 0, 1, 1, 20000, 0};
		T.SpawnInterval = {0.5, 0, 1, 1, 0.5, 0};
		Sim.D.Configure(T);
		Sim.Size = 12000;
		Sim.ShotsToKill = 1;
		Sim.AddPoints(1200);
		for (const auto& [Id, Point] : Sim.Points)
		{
			if (Sim.Random.Unit() < Closed) Sim.Unreachable.insert(Id);
		}
		for (int i = 0; i < Players; ++i) Sim.AddPlayer(1).bImmortal = true;
		Sim.D.Start(3);
	}
};
}

/** Searching for a way must neither come up empty nor cost much when most ways are closed. */
TEST(ClosedRoomsNeitherStarveNorCostMuch)
{
	double Open = 0;
	for (const double Closed : {0.0, 0.7, 0.95})
	{
		Building B(Closed, 4);
		std::uint64_t Worst = 0;
		for (int i = 0; i < 3000; ++i)
		{
			const std::uint64_t Before = B.Sim.PathQueries;
			B.Sim.Step(0.1);
			Worst = std::max(Worst, B.Sim.PathQueries - Before);
		}
		EXPECT(Worst <= std::uint64_t(B.Sim.D.GetTuning().Spawning.PathQueriesPerTick));
		std::printf("%.0f%% closed: %.2f spawns and %.1f path queries per second\n", 100 * Closed, B.Sim.Spawns / B.Sim.Time,
			B.Sim.PathQueries / B.Sim.Time);
		Open = std::max(Open, double(B.Sim.Spawns));
		EXPECT(B.Sim.Spawns > 0.9 * Open);
		EXPECT(B.Sim.PathQueries < 30 * B.Sim.Time);
		ExpectSound(B.Sim);
	}
}

/** One player on a roof nobody can reach. Looking for a way there must not use up the searches of the others. */
TEST(AHiddenPlayerDoesNotBlockTheSearchesOfOthers)
{
	double Rate[2] = {};
	for (const bool bHide : {false, true})
	{
		Building B(0, 4);
		SimPlayer& Hidden = B.Sim.Players[0];
		B.Sim.Island = bHide ? Hidden.Id : 0;
		Hidden.bHides = bHide;
		if (bHide) Hidden.Position = {6000, 6000, 900};
		int Others = 0;
		for (int i = 0; i < 3000; ++i) B.Sim.Step(0.1);
		for (int i = 1; i < 4; ++i) Others += B.Sim.D.GetPlayer(B.Sim.Players[i].Id).Spawned;
		Rate[bHide] = Others / B.Sim.Time;
		std::printf("%s: %.2f spawns per second for the others, %.1f path queries per second\n", bHide ? "hiding" : "fighting",
			Rate[bHide], B.Sim.PathQueries / B.Sim.Time);
		EXPECT(B.Sim.PathQueries < 30 * B.Sim.Time);
		if (bHide)
		{
			// Back on the ground they are found at once.
			EXPECT_EQ(B.Sim.D.GetPlayer(Hidden.Id).Spawned, 0);
			B.Sim.Island = 0;
			for (int i = 0; i < 30; ++i) B.Sim.Step(0.1);
			EXPECT(B.Sim.D.GetPlayer(Hidden.Id).Spawned > 0);
		}
	}
	EXPECT_NEAR(Rate[1], Rate[0], 0.05 * Rate[0]);
}
