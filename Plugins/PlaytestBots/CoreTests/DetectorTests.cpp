#include "coretest.h"

#include "Core/Detectors.h"

#include <algorithm>
#include <map>

using namespace reuse::playtestbots;

namespace
{
constexpr double StepSeconds = 0.1;
AttentionWatch Attention; // Where the tracker reports to; not looked at here.

Observation Standing(const Vec3& Where, double Health = 1)
{
	Observation Seen;
	Seen.Position = Where;
	Seen.bAlive = true;
	Seen.Health = Health;
	return Seen;
}

Threat Hunter(std::uint32_t Id, const Vec3& Where, bool bHunting = true)
{
	Threat Enemy;
	Enemy.Id = Id;
	Enemy.Position = Where;
	Enemy.bHunting = bHunting;
	return Enemy;
}

/** Wedged at the origin unless the input is Escape. Returns the seconds until reported, or -1. */
double SecondsUntilStuck(const Action* Escape, bool bCrowded = false, bool bCanMove = true, double MaxSeconds = 60)
{
	StuckWatch Watch;
	Action Applied;
	Applied.MoveToward(0);
	Observation Seen = Standing({500, 500, 0});
	Seen.bCanMove = bCanMove;
	for (int Step = 0; Step * StepSeconds < MaxSeconds; ++Step)
	{
		if (Escape && Applied.Move == Escape->Move && Applied.Buttons == Escape->Buttons)
		{
			Seen.Position = Seen.Position + SectorDirection(int(std::lround(Escape->MoveYaw() / 45))) * 40;
		}
		if (Watch.Update(Seen, Applied, StepSeconds, bCrowded))
		{
			EXPECT(Distance(Watch.Location(), {500, 500, 0}) < 80);
			return Step * StepSeconds;
		}
		if (Watch.IsSuspicious()) { Applied = Watch.Test(); }
		else { Applied.Buttons = 0; }
	}
	return -1;
}
}

// ---------------------------------------------------------------- stuck and falling

TEST(StuckMeansEveryWayWasTried)
{
	const double Seconds = SecondsUntilStuck(nullptr);
	EXPECT(Seconds > 5 && Seconds < 12);
	// One free direction, by walking, jumping or crouching, and it is no wedge. Diagonals cannot be crept through crouched.
	for (int Sector = 0; Sector < Sectors; ++Sector)
	{
		for (const int Buttons : {0, int(ButtonJump), int(ButtonCrouch)})
		{
			if (Buttons == ButtonCrouch && Sector % 2) { continue; }
			Action Escape;
			Escape.MoveToward(Sector * 45);
			Escape.Buttons = std::uint8_t(Buttons);
			EXPECT_EQ(SecondsUntilStuck(&Escape), -1.0);
		}
	}
	EXPECT_EQ(SecondsUntilStuck(nullptr, true), -1.0);        // Held in place by a crowd.
	EXPECT_EQ(SecondsUntilStuck(nullptr, false, false), -1.0); // A cut scene.
	StuckWatch Idle;
	for (int Step = 0; Step < 3000; ++Step) { EXPECT(!Idle.Update(Standing({1, 1, 1}), {}, StepSeconds, false)); }
	EXPECT(!Idle.IsSuspicious());
}

TEST(FallingOutIsToldFromJumpingAGap)
{
	const auto Fly = [](double Bottom, bool bLands, bool bDiesFalling)
	{
		FallWatch Watch;
		int Reports = 0;
		Observation Seen = Standing({100, 200, 1000});
		for (int I = 0; I < 5; ++I) { Reports += Watch.Update(Seen, StepSeconds); }
		Seen.bGrounded = false;
		double Speed = 450;
		for (int I = 0; I < 200; ++I)
		{
			Seen.Position.X += 40;
			Seen.Position.Z += Speed * StepSeconds;
			Speed -= 980 * StepSeconds;
			Seen.bFloorBelow = false;
			if (bLands && Seen.Position.Z <= Bottom)
			{
				Seen.Position.Z = Bottom;
				Seen.bGrounded = Seen.bFloorBelow = true;
			}
			if (bDiesFalling && I > 6) { Seen.bAlive = false; }
			if (Watch.Update(Seen, StepSeconds))
			{
				++Reports;
				EXPECT(Distance(Watch.LastGround(), {100, 200, 1000}) < 1);
			}
		}
		return Reports;
	};
	EXPECT_EQ(Fly(1000, true, false), 0);
	EXPECT_EQ(Fly(0, false, false), 1);
	EXPECT_EQ(Fly(0, false, true), 1);

	// A long drop onto a floor is not the end of the world, and neither is dying beside an abyss.
	FallWatch Watch;
	Observation Seen = Standing({0, 0, 9000});
	EXPECT(!Watch.Update(Seen, StepSeconds));
	Seen.bGrounded = false;
	for (int I = 0; I < 40; ++I) { Seen.Position.Z -= 200; EXPECT(!Watch.Update(Seen, StepSeconds)); }
	Seen.bGrounded = true;
	Seen.bFloorBelow = false;
	EXPECT(!Watch.Update(Seen, StepSeconds));
	Seen.bAlive = false;
	EXPECT(!Watch.Update(Seen, StepSeconds) && !Watch.Update(Seen, StepSeconds));
}

// ---------------------------------------------------------------- enemies

TEST(EnemiesThatStopOnTheWayAreReportedOnce)
{
	ThreatTracker Tracker;
	const Vec3 Player{0, 0, 0};
	std::map<int, int> Reports; // By the hundred metres of Y, one lane per enemy.
	for (int Step = 0; Step < 900; ++Step)
	{
		const double Time = Step * StepSeconds;
		const auto Walk = [&](double From, double To) { return std::max(To, From - 30.0 * Step); };
		Tracker.See(Hunter(1, {Walk(6000, 3000), 0, 0}), Player, Time);            // Stops halfway: broken.
		Tracker.See(Hunter(2, {Walk(6000, 3090), 0, 0}), Player, Time);            // Waits behind it: not its fault.
		Tracker.See(Hunter(3, {Walk(6000, 90), 0, 0}), Player, Time);              // Arrives.
		Tracker.See(Hunter(4, {5000, 10000, 0}), Player, Time);                    // A turret.
		Tracker.See(Hunter(5, {Walk(6000, 3000), 20000, 0}, false), Player, Time); // Stops, but hunts nobody.
		Tracker.See(Hunter(6, {4000 + 400 * std::sin(Time), 30000, 0}), Player, Time); // Paces up and down.
		Tracker.EndStep(Time, StepSeconds, Attention);
		for (const ThreatTracker::Halt& Each : Tracker.TakeHalted(Time, 20))
		{
			++Reports[int(Each.Position.Y / 10000)];
			EXPECT_NEAR(Each.Position.X, 3000, 1);
			EXPECT(Each.Seconds >= 20);
		}
	}
	EXPECT_EQ(Reports.size(), std::size_t(1));
	EXPECT_EQ(Reports[0], 1);
	Vec3 Where;
	EXPECT(!Tracker.Straggler(3, Where));
	EXPECT(Tracker.Straggler(6, Where));
	Tracker.EndStep(1000, StepSeconds, Attention);
	EXPECT(!Tracker.Straggler(6, Where)); // Not seen any more: gone.
}

TEST(SafeSpotsNeedHelplessEnemies)
{
	struct Case { const char* Name; int Enemies; double Radius; double HurtEvery; bool bWaiting; double Pace; bool bSafe; };
	const Case Cases[] = {
		{"two enemies stand below", 2, 200, 0, false, 0, true},
		{"many stand around", 12, 300, 0, false, 0, true},
		{"only one enemy", 1, 200, 0, false, 0, false},
		{"they reach the player", 4, 60, 0, false, 0, false},
		{"something hurts the player", 4, 200, 6, false, 0, false},
		{"they stood there before the player came", 4, 200, 0, true, 0, false},
		{"they are still far away", 4, 1200, 0, false, 0, false},
		{"the player keeps moving", 4, 200, 0, false, 30, false}};
	for (const Case& Each : Cases)
	{
		ThreatTracker Tracker;
		SafeSpotWatch Watch;
		int Reports = 0;
		for (int Step = 0; Step < 600; ++Step)
		{
			const double Time = Step * StepSeconds;
			// The player comes at ten seconds, the enemies walk in by twenty unless they wait there already.
			Vec3 Player = Time < 10 ? Vec3{3000 - Step * 30.0, 0, 60} : Vec3{Each.Pace * (Step - 100), 0, 60};
			const double Health = Each.HurtEvery > 0 && std::fmod(Time, Each.HurtEvery) < 1 ? 0.8 : 1;
			for (int I = 0; I < Each.Enemies; ++I)
			{
				const double Angle = I * 2.4, Radius = Each.bWaiting ? Each.Radius : std::max(Each.Radius, 4000 - Step * 25.0);
				Tracker.See(Hunter(std::uint32_t(I), Vec3{std::cos(Angle), std::sin(Angle), 0} * Radius + Vec3{Each.Pace * std::max(0, Step - 100), 0, 0}), Player, Time);
			}
			if (Watch.Update(Standing(Player, Health), Tracker, Time, StepSeconds, 10, 2))
			{
				++Reports;
				EXPECT(Distance(Watch.Location(), {0, 0, 60}) < 1);
			}
			Tracker.EndStep(Time, StepSeconds, Attention);
		}
		if (Reports != int(Each.bSafe)) { std::printf("NOTE case: %s\n", Each.Name); }
		EXPECT_EQ(Reports, int(Each.bSafe));
	}
}

TEST(WhoEnemiesLeaveAloneIsToldFromLuck)
{
	// Two bots stand in reach of an enemy for so many seconds each. Harm hits the first that many times.
	const auto Fight = [](double First, double Second, int Harm)
	{
		AttentionWatch Watch;
		const Threat Enemy = Hunter(1, {50, 0, 0});
		const auto Stand = [&](int Bot, double Seconds, int Hits)
		{
			Observation Seen = Standing({});
			for (int Step = 0; Step < std::lround(Seconds / StepSeconds); ++Step)
			{
				Threat Near = Enemy;
				Near.bVisible = true;
				Seen.Threats = {&Near, 1};
				Seen.Health = Step % 2 && Step / 2 < Hits ? 0.5 : 1;
				Watch.Update(Bot, Seen, StepSeconds);
			}
		};
		Stand(0, First, Harm);
		Stand(1, Second, 0);
		return Watch;
	};
	EXPECT(Fight(6, 6, 0).AreAllIgnored());
	EXPECT(!Fight(4, 4, 0).AreAllIgnored()); // Too short to tell.
	EXPECT(!Fight(60, 60, 1).AreAllIgnored());
	EXPECT(Fight(60, 60, 5).Ignored() == std::vector<int>{1});
	EXPECT(Fight(60, 60, 4).Ignored().empty()); // The enemies hardly did anything yet.
	EXPECT(Fight(60, 9, 5).Ignored().empty());

	// Health that stays full while players die is not their health.
	AttentionWatch Watch = Fight(60, 0, 0);
	Watch.Killed(0);
	Watch.Killed(0);
	EXPECT(!Watch.IsHealthFrozen() && !Watch.AreAllIgnored());
	Watch.Killed(0);
	EXPECT(Watch.IsHealthFrozen());
	AttentionWatch Hurt = Fight(60, 0, 1);
	for (int I = 0; I < 3; ++I) { Hurt.Killed(0); }
	EXPECT(!Hurt.IsHealthFrozen());
}

TEST(HostileThreatsAreIgnored)
{
	ThreatTracker Tracker;
	SafeSpotWatch Watch;
	const double Bad = std::nan(""), Huge = 1e300;
	Rng Random(3);
	for (int Step = 0; Step < 300; ++Step)
	{
		const double Values[] = {Bad, Huge, -Huge, 0, 50};
		const auto Any = [&] { return Values[Random.Below(5)]; };
		for (int I = 0; I < 20; ++I)
		{
			Threat Enemy = Hunter(std::uint32_t(Random.Below(5)), {Any(), Any(), Any()});
			Enemy.Reach = Any();
			Tracker.See(Enemy, {Any(), Any(), Any()}, Step * StepSeconds);
		}
		Watch.Update(Standing({Any(), Any(), Any()}, Any()), Tracker, Step * StepSeconds, StepSeconds, 10, 2);
		for (const ThreatTracker::Halt& Each : Tracker.TakeHalted(Step * StepSeconds, 5)) { EXPECT(IsSane(Each.Position)); }
		Tracker.EndStep(Step * StepSeconds, StepSeconds, Attention);
	}
}

// ---------------------------------------------------------------- progress

TEST(SoftLocksWaitLongerInSlowGames)
{
	const auto Locked = [](double RoundSeconds, double StopAt, bool bPlaying, double Until)
	{
		ProgressWatch Watch;
		int Reports = 0;
		for (double Time = 0; Time < Until; Time += 1)
		{
			Reports += Watch.Update(std::floor(std::min(Time, StopAt) / RoundSeconds), bPlaying, 1, 180);
		}
		return Reports;
	};
	EXPECT_EQ(Locked(10, 1e9, true, 3000), 0);
	EXPECT_EQ(Locked(10, 500, true, 670), 0);
	EXPECT_EQ(Locked(10, 500, true, 3000), 1);
	EXPECT_EQ(Locked(120, 1200, true, 1500), 0); // Two-minute rounds: five minutes without progress may be normal,
	EXPECT_EQ(Locked(120, 1200, true, 1800), 1); // more than eight are not.
	EXPECT_EQ(Locked(10, 500, false, 3000), 0);  // Everybody is dead or in a menu.
	ProgressWatch Watch;
	for (int I = 0; I < 1000; ++I) { EXPECT(!Watch.Update(I % 2 ? std::nan("") : -1, true, 1, 180)); }
}

// ---------------------------------------------------------------- fights

TEST(SuddenDamageNeedsAWarning)
{
	const auto Burst = [](double WarnedSeconds, std::vector<double> Healths, bool bDies)
	{
		FightStats Stats;
		bool bUnfair = false;
		for (int I = 0; I < 50; ++I) { bUnfair |= Stats.Update(0, Standing({0, 0, 0}), 1, true, (50 - I) * StepSeconds <= WarnedSeconds, StepSeconds); }
		for (const double Health : Healths) { bUnfair |= Stats.Update(0, Standing({0, 0, 0}, Health), 1, true, WarnedSeconds > 0, StepSeconds); }
		if (bDies) { Observation Dead; bUnfair |= Stats.Update(0, Dead, 1, false, false, StepSeconds); }
		return bUnfair;
	};
	EXPECT(Burst(0, {0.1}, false));
	EXPECT(Burst(0.3, {1.0}, true));
	EXPECT(!Burst(3, {0.1}, true));                                  // An enemy was close for three seconds.
	EXPECT(!Burst(0, {0.9, 0.8, 0.7, 0.6, 0.5, 0.4, 0.3, 0.2}, true)); // Hurt over time.
	EXPECT(!Burst(0, {0.4}, false));
	FightStats Moved;
	for (int I = 0; I < 50; ++I) { Moved.Update(0, Standing({0, 0, 0}), 1, true, false, StepSeconds); }
	Moved.Forget(0);
	EXPECT(!Moved.Update(0, {}, 1, false, false, StepSeconds));
	EXPECT_EQ(Moved.Deaths(), 0);
}

TEST(DeadlyPlacesStandOutFromLuck)
{
	// Levels whose zones differ as real ones do, with and without one place where players last seven seconds.
	constexpr int Levels = 300;
	const auto Play = [](std::uint64_t Seed, bool bPlanted, int& Right)
	{
		Rng Random(Seed);
		FightStats Stats;
		for (int Zone = 0; Zone < 25; ++Zone)
		{
			const double Rate = 0.012 * std::exp(0.4 * Random.Normal()) * (bPlanted && Zone == 7 ? 12 : 1);
			const Vec3 Middle{Zone * 1000 + 500.0, 500, 0};
			const int Seconds = 120 + Random.Below(480);
			for (int I = 0; I < Seconds; ++I)
			{
				Stats.Update(0, Standing(Middle), 1, true, true, 1);
				if (Random.Unit() < Rate) { Stats.Update(0, {}, 1, false, false, 1); }
			}
		}
		const std::vector<FightStats::Outlier> Found = Stats.DeadlyZones();
		Right = 0;
		for (const FightStats::Outlier& Each : Found) { Right += Distance(Each.Where, {7500, 500, 0}) < 100; }
		return int(Found.size());
	};
	int FalseAlarms = 0, Detected = 0, Right = 0;
	for (std::uint64_t Seed = 1; Seed <= Levels; ++Seed)
	{
		FalseAlarms += Play(Seed, false, Right) > 0;
		Play(Seed + 10000, true, Right);
		Detected += Right;
	}
	std::printf("NOTE deadly areas: false alarms in %d of %d uneven levels, planted one found in %d of %d\n", FalseAlarms, Levels, Detected, Levels);
	EXPECT(FalseAlarms <= Levels / 100);
	EXPECT(Detected >= Levels * 0.72); // Reports say that about one in four goes unnoticed.
}

TEST(ADifficultySpikeIsNoSteadyClimb)
{
	const auto Spikes = [](std::uint64_t Seed, int Spike)
	{
		Rng Random(Seed);
		FightStats Stats;
		for (int Stage = 1; Stage <= 20; ++Stage)
		{
			const double Rate = Stage == Spike ? 0.12 : 0.004 * Stage / 5;
			for (int I = 0; I < 120; ++I)
			{
				Stats.Update(0, Standing({Random.Range(0, 5000), 0, 0}), Stage, true, true, 1);
				if (Random.Unit() < Rate) { Stats.Update(0, {}, Stage, false, false, 1); }
			}
		}
		const auto Found = Stats.DeadlyStages();
		return Found.empty() ? 0 : Found.size() == 1 ? Found[0].Stage : -1;
	};
	int FalseAlarms = 0, Detected = 0;
	for (std::uint64_t Seed = 1; Seed <= 300; ++Seed)
	{
		FalseAlarms += Spikes(Seed, 0) != 0;
		Detected += Spikes(Seed, 6) == 6;
	}
	std::printf("NOTE difficulty: false alarms in %d of 300 steady climbs, spike found in %d of 300\n", FalseAlarms, Detected);
	EXPECT(FalseAlarms <= 3);
	EXPECT(Detected >= 300 * 0.72); // As above.
}

// ---------------------------------------------------------------- performance

TEST(SlowPlacesNeedSeveralVisits)
{
	Rng Random(1);
	FrameStats Stats;
	double Time = 0;
	const auto Stay = [&](const Vec3& Where, double Ms, double Freeze)
	{
		for (int I = 0; I < 900; ++I)
		{
			Time += 1 / 60.0;
			Stats.Add(Where, I == 300 && Freeze > 0 ? Freeze : I == 301 && Freeze > 0 ? Freeze : Ms * (1 + 0.1 * Random.Normal()), Time);
		}
	};
	for (int Round = 0; Round < 6; ++Round)
	{
		for (int Zone = 0; Zone < 20; ++Zone)
		{
			const bool bLoading = Round == 0;                // Shaders compile everywhere on the first visit.
			const bool bCollector = (Zone + Round * 7) % 20 == 3; // Garbage collection strikes wherever the player is.
			const bool bFreezes = Zone == 11;                // Something is loaded here every time.
			const bool bOnceSlow = Zone == 5 && Round == 2;  // A single bad moment.
			Stay({-9500.0 + Zone * 1000, 500, 0}, Zone == 14 ? 45 : bOnceSlow ? 80 : 11, bLoading || bCollector || bFreezes ? 250 : 0);
		}
	}
	const auto Slow = Stats.SlowZones(33.4), Freezing = Stats.HitchZones();
	REQUIRE(Slow.size() == 1);
	EXPECT_NEAR(Slow[0].Where.X, 4500, 1);
	EXPECT_NEAR(Slow[0].Milliseconds, 45, 2);
	REQUIRE(Freezing.size() == 1);
	EXPECT_NEAR(Freezing[0].Where.X, 1500, 1);
	EXPECT_EQ(Freezing[0].Frozen, 5); // The first visit does not count, and two frozen frames in a row are one freeze.
	EXPECT_EQ(Freezing[0].Visits, 6);
	EXPECT_NEAR(Stats.Quantile(0.5), 11, 0.6);
	for (const FrameStats::ZoneTime& Each : Stats.ZoneTimes()) { EXPECT_NEAR(FrameStats::ZoneCentre(Each.Zone).Y, 500, 1); }

	FrameStats Empty;
	Empty.Add({0, 0, 0}, std::nan(""), 1);
	Empty.Add({std::nan(""), 0, 0}, 10, 1);
	Empty.Add({0, 0, 0}, -5, 1);
	EXPECT_EQ(Empty.Frames(), std::uint64_t(0));
	EXPECT(Empty.SlowZones(33).empty() && Empty.HitchZones().empty() && Empty.Quantile(0.5) == 0);
}

TEST(OnlySteadyGrowthIsALeak)
{
	const auto Leak = [](double Hours, auto Megabytes)
	{
		MemoryWatch Watch;
		for (double Time = 0; Time < Hours * 3600; Time += 5) { Watch.Add(Megabytes(Time / 3600), Time); }
		return Watch.LeakPerHour();
	};
	int FalseAlarms = 0;
	for (std::uint64_t Seed = 1; Seed <= 40; ++Seed)
	{
		Rng Random(Seed);
		const double Hours = Random.Range(0.5, 8), Period = Random.Range(0.01, 0.03);
		const auto Healthy = [&](double T) { return 3000 + 800 * (1 - std::exp(-T * 20)) + 300 * std::fmod(T, Period) / Period + 10 * Random.Normal(); };
		FalseAlarms += Leak(Hours, Healthy) > 0;
		FalseAlarms += Leak(Hours, [&](double T) { return Healthy(T) + (T > Hours * 0.6 ? 900 : 0); }) > 0; // Another part of the level is loaded.
		FalseAlarms += Leak(Hours, [&](double T) { return Healthy(T) + 600 * std::min(T / Hours, 0.5); }) > 0; // A cache fills up to its limit.
		const double Rate = 250 / Hours;
		EXPECT_NEAR(Leak(Hours, [&](double T) { return Healthy(T) + Rate * T; }) / Rate, 1, 0.45);
	}
	EXPECT_EQ(FalseAlarms, 0);
	EXPECT_EQ(Leak(0.1, [](double T) { return 1000 + 10000 * T; }), 0.0); // Six minutes say nothing.
	EXPECT_EQ(Leak(1, [](double) { return std::nan(""); }), 0.0);
}
