// Characters that follow ordinary paths, with and without help, in the places where they get stuck.
#include "Scenarios.h"
#include "coretest.h"

#include <chrono>

using namespace sim;

namespace
{
struct Outcome
{
	int Walkers = 0, Arrived = 0, Stuck = 0, GivenUp = 0, Queries = 0;
	double Seconds = 0;
	double Share() const { return double(Arrived) / Walkers; }
	double Mean() const { return Seconds / Walkers; }
};

/** Sanitizers make everything ten times slower, and look for other mistakes than wrong behaviour. */
#ifdef __SANITIZE_ADDRESS__
constexpr int Thinning = 2;
#else
constexpr int Thinning = 1;
#endif

Outcome RunAll(Builder Build, int Seeds, bool bHelped, double Dt = 1 / 30.0, double HelpEvery = 0.1, const Vec& Drift = {})
{
	Outcome Sum;
	for (int Seed = 0; Seed < std::max(Seeds / Thinning, 1); ++Seed)
	{
		Trial T;
		Random R(static_cast<std::uint64_t>(Seed));
		T.World.Config.bMayRelocate = false; // Only honest ways count.
		T.World.HelpEvery = HelpEvery;
		T.World.Drift = Drift;
		Build(T, R, bHelped);
		T.World.Run(T.Seconds, Dt);
		for (const Walker& W : T.World.Walkers)
		{
			++Sum.Walkers;
			Sum.Arrived += W.bArrived;
			Sum.Seconds += W.bArrived ? W.ArrivedAt : T.Seconds;
			Sum.Stuck += W.TimesStuck;
			Sum.GivenUp += W.TimesGivenUp;
		}
		Sum.Queries = std::max(Sum.Queries, T.World.MaxQueries);
	}
	return Sum;
}

/** A cage that the navmesh does not know, and that players can look into. */
void Cage(Crowd& World, double X, double Y, double Half)
{
	for (const double Side : {-1.0, 1.0})
	{
		World.Map.Add(X + Side * Half, Y, 5, Half, 130).bNav = false;
		World.Map.Add(X, Y + Side * Half, Half, 5, 130).bNav = false;
	}
}

int ActionsOf(const Walker& W)
{
	int Sum = 0;
	for (const int N : W.Used) { Sum += N; }
	return Sum;
}
}

TEST(HelpedCharactersArrive)
{
	struct Row { const char* Name; Builder Build; int Seeds; double Naive, Helped; };
	std::printf("%-20s %8s %18s %18s %6s\n", "", "walkers", "without help", "with AntiStuck", "stuck");
	for (const Row& R : {Row{"railing", Railing, 60, 0.4, 0.98}, Row{"low wall", LowWall, 60, 0.05, 0.98},
		Row{"stairs with railing", Stairs, 40, 0.4, 0.98}, Row{"ledge", HighStep, 30, 0.05, 0.98},
		Row{"gap too narrow", WrongGap, 25, 0.5, 0.95}, Row{"clutter", Clutter, 50, 0.9, 0.95},
		Row{"crowd at a door", CrowdDoor, 4, 0.1, 0.97}})
	{
		const Outcome Naive = RunAll(R.Build, R.Seeds, false), Helped = RunAll(R.Build, R.Seeds, true);
		std::printf("%-20s %8d %9.0f%% %6.1fs %9.0f%% %6.1fs %6d\n", R.Name, Naive.Walkers, 100 * Naive.Share(), Naive.Mean(),
			100 * Helped.Share(), Helped.Mean(), Helped.Stuck);
		EXPECT(Naive.Share() <= R.Naive);
		EXPECT(Helped.Share() >= R.Helped);
		EXPECT(Helped.Mean() < 0.6 * Naive.Mean());
		EXPECT(Helped.Queries < 400); // In a single update.
	}
}

TEST(ItWorksAtLowTickRatesToo)
{
	for (const Builder Build : {Railing, LowWall, Stairs, HighStep})
	{
		EXPECT(RunAll(Build, 15, true, 1 / 10.0, 0.5).Share() >= 0.93);
		EXPECT(RunAll(Build, 15, true, 1 / 120.0, 0).Share() >= 0.93);
	}
}

TEST(ItWorksOnAMovingPlatform)
{
	for (const Builder Build : {Railing, LowWall, Stairs})
	{
		const Outcome Riding = RunAll(Build, 15, true, 1 / 30.0, 0.1, {350, -120, 60});
		EXPECT(Riding.Stuck > 0);
		EXPECT(Riding.Share() >= 0.93);
	}
}

TEST(TheTenthAtTheSameRailingKnowsWhatToDo)
{
	double First = 0, Later = 0;
	int Known = 0;
	for (int Seed = 0; Seed < 12; ++Seed)
	{
		Crowd World;
		World.Config.bMayRelocate = false;
		World.Map.Fence();
		World.Map.Add(0, 0, 5, 180, 95).bNav = false;
		World.Map.BuildNav();
		Random R(static_cast<std::uint64_t>(Seed));
		const double Y = R.In(-60, 60);
		for (int I = 0; I < 10; ++I)
		{
			World.Add({-450, Y + R.In(-20, 20), 0}, {450, Y, 0}, true).StartAt = 7 * I;
		}
		World.Run(100);
		EXPECT_EQ(World.Arrived(), 10);
		EXPECT_EQ(World.Places.Num(), 1);
		First += World.Walkers[0].ArrivedAt;
		for (int I = 1; I < 10; ++I)
		{
			const Walker& W = World.Walkers[static_cast<std::size_t>(I)];
			Later += W.ArrivedAt / 9;
			Known += W.TimesStuck == 1 && ActionsOf(W) == 1;
		}
	}
	std::printf("same railing: the first needs %.2f s, the others %.2f s\n", First / 12, Later / 12);
	EXPECT(Later / 12 < First / 12 - 0.5);
	EXPECT(Known >= 100);
}

TEST(WhatFailedIsNotRepeated)
{
	// Everything except a detour fails here, but the first characters cannot know.
	Crowd World;
	World.Config.bMayRelocate = false;
	World.Map.MinY = -300;
	World.Map.MaxY = 1000;
	World.Map.Nav.Radius = 10;
	World.Map.Fence();
	World.Map.Add(0, -182, 15, 158, 300);
	World.Map.Add(0, 377, 15, 353, 300);
	World.Map.Add(0, 950, 15, 80, 300);
	World.Map.BuildNav();
	for (int I = 0; I < 8; ++I)
	{
		World.Add({-450, 20.0 * I - 70, 0}, {450, 0, 0}, true).StartAt = 15 * I;
	}
	World.Run(200);
	EXPECT_EQ(World.Arrived(), 8);
	EXPECT(World.Walkers.back().ArrivedAt < World.Walkers.front().ArrivedAt - 0.5);
	EXPECT(ActionsOf(World.Walkers.back()) == 1);
}

TEST(NobodyIsMovedInViewOfAPlayer)
{
	int Moved = 0, Watched = 0;
	for (int Seed = 0; Seed < 60 / Thinning; ++Seed)
	{
		Random R(static_cast<std::uint64_t>(Seed));
		Crowd World;
		World.Map.MinX = -1500;
		World.Map.MaxX = 1500;
		World.Map.MinY = -1500;
		World.Map.MaxY = 1500;
		World.Map.Nav.Cell = 50;
		World.Map.Fence();
		for (int I = 0; I < 6; ++I)
		{
			World.Map.Add(R.In(-1200, 1200), R.In(-1200, 1200), R.In(100, 300), 20, 300, R.In(0, 3));
		}
		Cage(World, 0, 0, 120);
		World.Map.BuildNav();
		World.Config.RelocatePlayerDistance = 300;
		World.Add({0, 0, 0}, {1300, 1300, 0}, true);
		const int NumPlayers = 1 + R.Below(4);
		for (int I = 0; I < NumPlayers; ++I)
		{
			World.Players.push_back({{R.In(-1400, 1400), R.In(-1400, 1400), 160}, {1, 0, 0}});
		}
		std::vector<double> Turn(World.Players.size());
		for (double& T : Turn) { T = R.In(-1.5, 1.5); }
		while (World.Time < 60 && World.Walkers[0].Teleports == 0)
		{
			for (std::size_t I = 0; I < Turn.size(); ++I)
			{
				const double A = Turn[I] * World.Time + double(I);
				World.Players[I].Forward = {std::cos(A), std::sin(A), 0};
			}
			Watched += World.PlayerSees(World.Walkers[0].Feet, World.Walkers[0].Size);
			World.Step(1 / 30.0);
		}
		EXPECT(!World.bTeleportSeen);
		Moved += World.Walkers[0].Teleports;
	}
	EXPECT(Watched > 1000 / Thinning);	// They did look at it, just not when it was moved.
	EXPECT(Moved > 40 / Thinning);
}

TEST(WithoutAWayOutItStaysCalm)
{
	Crowd World;
	World.Map.Fence();
	Cage(World, 0, 0, 150);
	World.Map.BuildNav();
	World.Players = {{{-300, 0, 1200}, {0.3, 0, -0.95}}}; // Never looks away, and is too far off to matter otherwise.
	World.Add({0, 0, 0}, {500, 0, 0}, true);
	World.Run(600);
	const Walker& W = World.Walkers[0];
	EXPECT(!World.bTeleportSeen);
	EXPECT_EQ(W.Teleports, 0);
	EXPECT(W.TimesGivenUp >= 5 && W.TimesGivenUp <= 20);
	EXPECT(ActionsOf(W) <= 60);
	EXPECT_EQ(int(W.Helper.GetCause()), int(Cause::Wall));
	EXPECT(W.Helper.HasGivenUp() && W.Helper.QueueDepth() > World.Config.MaxQueueDepth); // So nobody queues behind it.

	// As soon as nobody looks, it is out.
	World.Players[0].Forward = {-1, 0, 0};
	World.Run(100);
	EXPECT(W.bArrived);
	EXPECT(W.Teleports >= 1);
}

TEST(NobodyIsMovedCloseToAPlayer)
{
	for (const double Distance : {500.0, 1300.0})
	{
		Crowd World;
		World.Map.Fence();
		Cage(World, 0, 0, 150);
		World.Map.BuildNav();
		World.Players = {{{-Distance, 0, 160}, {-1, 0, 0}}}; // Looks the other way all the time.
		World.Add({0, 0, 0}, {500, 0, 0}, true);
		World.Run(60);
		EXPECT_EQ(World.Walkers[0].Teleports, Distance > World.Config.RelocatePlayerDistance ? 1 : 0);
	}
}

TEST(TwoBadPlacesDoNotSendItBackAndForthForever)
{
	// The navmesh believes in two openings in a wall. Both are closed.
	int MostActions = 0;
	for (const double Apart : {200.0, 250.0, 400.0})
	{
		for (int I = 0; I < 25; ++I)
		{
			const double From = 300 * (I / 5) - 600, To = 300 * (I % 5) - 600;
			for (const bool bHeld : {true, false})
			{
				Crowd World;
				World.Map.MinY = -700;
				World.Map.MaxY = 700;
				World.Map.Fence();
				const double Side = (650 - Apart) / 2;
				World.Map.Add(0, -700 + Side, 15, Side, 300);
				World.Map.Add(0, 0, 15, Apart - 50, 300);
				World.Map.Add(0, 700 - Side, 15, Side, 300);
				World.Map.Add(0, -Apart, 15, 50, 300).bNav = false;
				World.Map.Add(0, Apart, 15, 50, 300).bNav = false;
				World.Map.BuildNav();
				World.Config.bMayRelocate = !bHeld;
				Walker& W = World.Add({-300, From, 0}, {200, To, 0}, true);
				World.Run(bHeld ? 300 : 60);
				EXPECT_EQ(W.bArrived, !bHeld);
				if (bHeld)
				{
					EXPECT(W.TimesGivenUp >= 3);
					MostActions = std::max(MostActions, ActionsOf(W));
				}
			}
		}
	}
	EXPECT(MostActions <= 20);
	std::printf("two closed openings: at most %d actions in 300 s\n", MostActions);
}

TEST(AGoalThatCannotBeReachedIsNoReasonToAct)
{
	Crowd World;
	World.Map.Fence();
	World.Map.Add(200, 0, 20, 450, 300);
	World.Map.BuildNav();
	Walker& W = World.Add({-300, 0, 0}, {500, 0, 0}, true);
	W.Path = {W.Feet, {146, 0, 0}, {200, 0, 0}}; // A partial path, as Unreal gives one.
	W.NextRepath = 1e9;
	World.Run(60);
	EXPECT(W.TimesStuck >= 1);
	EXPECT_EQ(W.Causes[static_cast<std::size_t>(Cause::GoalUnreachable)], W.TimesStuck);
	EXPECT_EQ(ActionsOf(W), 0);
	EXPECT_EQ(W.TimesGivenUp > 0, true);
}

TEST(ItReturnsToTheNavmesh)
{
	// It was thrown onto a ledge without navmesh. No path starts there, so nothing asks it to move.
	Crowd World;
	World.Map.Fence();
	Box& Ledge = World.Map.Add(0, 0, 150, 150, 40);
	Ledge.bNav = true;
	World.Map.BuildNav();
	for (auto& Cells : World.Map.CellSurfaces)
	{
		std::erase_if(Cells, [&](int S) { return World.Map.Surfaces[static_cast<std::size_t>(S)].Z > 10; });
	}
	World.Add({30, 20, 40}, {500, 0, 0}, true);
	World.Run(30);
	EXPECT_EQ(World.Stuck(), 0); // It has never walked. Perhaps it belongs there.

	World.Walkers[0].Feet = {-300, 0, 0};
	World.Run(2);
	World.Walkers[0].Feet = {30, 20, 40};
	World.Walkers[0].Path.clear();
	World.Run(30);
	EXPECT_EQ(World.Arrived(), 1);
	EXPECT_EQ(World.Walkers[0].Causes[static_cast<std::size_t>(Cause::OffNavmesh)], 1);
}

TEST(ItComesFreeWhenItHangsInTheAir)
{
	Crowd World;
	World.Map.Fence();
	World.Map.BuildNav();
	Walker& W = World.Add({0, 0, 30}, {500, 0, 0}, true);
	bool bLaunched = false;
	while (World.Time < 20 && !W.bArrived)
	{
		if (!bLaunched) { W.Feet = {0, 0, 30}; W.Velocity = {}; W.bGrounded = false; }
		World.Step(1 / 30.0);
		bLaunched |= W.Velocity.Length() > 150 && W.Velocity.Z > 0;
	}
	EXPECT(bLaunched && W.bArrived);
	EXPECT_EQ(W.Causes[static_cast<std::size_t>(Cause::Embedded)], 1);
}

TEST(TheSameSeedGivesTheSameResult)
{
	const auto Final = []
	{
		Trial T;
		Random R(3);
		CrowdDoor(T, R, true);
		T.World.Run(12);
		std::vector<double> All;
		for (const Walker& W : T.World.Walkers) { All.insert(All.end(), {W.Feet.X, W.Feet.Y, W.Feet.Z, double(W.TimesStuck)}); }
		return std::pair(All, T.World.Places.Report("Map"));
	};
	const auto A = Final();
	EXPECT(A == Final());
}

namespace
{
/** Answers at random, as a world does in which everything moves and streams in and out. */
struct Liar final : World
{
	Random R{77};
	double Any() { const int K = R.Below(12); return K == 0 ? std::nan("") : K == 1 ? 1e12 : R.In(-300, 300); }
	Vec Point() { return {Any(), Any(), Any()}; }
	void Points(std::vector<Vec>& P) { P.clear(); for (int I = R.Below(6); I > 0; --I) { P.push_back(Point()); } }

	SweepHit Sweep(const Vec&, const Vec&, double, double, bool) override
	{
		const double A = R.In(0, 6.28);
		return {R.Below(2) == 0, R.Below(9) == 0, R.In(0, 1), {std::cos(A), std::sin(A), 0}, R.Next() % 3};
	}
	bool FindFloor(const Vec& P, double, double, Vec& F) override { F = R.Below(20) ? P : Point(); return R.Below(4) != 0; }
	int FindNeighbours(const Vec&, double, Neighbour* Found, int Max) override
	{
		const int Num = R.Below(Max + 1);
		for (int I = 0; I < Num; ++I) { Found[I] = {Point(), R.In(1, 100), R.Below(1000), Any(), R.Below(2) == 0}; }
		return Num;
	}
	bool HasNav() override { return R.Below(5) != 0; }
	bool NearestNav(const Vec&, double, Vec& P) override { P = Point(); return R.Below(2) != 0; }
	bool FindRoute(const Vec&, const Vec&, std::vector<Vec>& P) override { Points(P); return R.Below(2) != 0; }
	void PathAhead(double, std::vector<Vec>& P) override { Points(P); }
	int FindViewers(Viewer* Found, int) override { Found[0] = {Point(), {1, 0, 0}}; return R.Below(2); }
	bool SightClear(const Vec&, const Vec&) override { return R.Below(2) != 0; }
	std::string ObjectName(std::uint64_t) override { return R.Below(2) ? "\"\\\n" : ""; }
};
}

TEST(ALyingWorldDoesNoHarm)
{
	Liar Around;
	Random R(9);
	PlaceMemory Places(20);
	int Commands[5] = {};
	for (int Run = 0; Run < 60; ++Run)
	{
		Unsticker Helper(static_cast<std::uint32_t>(Run));
		Sample S;
		S.bHasGoal = S.bHasPath = true;
		S.Goal = {1000, 0, 0};
		Body Size;
		for (int I = 0; I < 3000; ++I)
		{
			S.Time += R.Below(50) ? 1 / 30.0 : R.In(-1, 5);
			S.Feet = R.Below(300) ? S.Feet : Vec{R.In(-300, 300), R.In(-300, 300), 0};
			S.Desired = {R.Below(100) ? 300.0 : 0.0, R.Below(500) ? 0.0 : std::nan(""), 0};
			S.bGrounded = R.Below(30) != 0;
			S.Remaining = R.In(0, 1000);
			S.Target = {R.In(-300, 300), 0, 0};
			Size.Speed = R.Below(100) ? 300 : -1;
			const Command C = Helper.Update(S, Size, Around, Places);
			++Commands[static_cast<int>(C.What)];
			EXPECT(C.Velocity.IsFinite() && C.Velocity.Length() < 3000 && C.StepHeight >= 0 && C.StepHeight < 200);
			EXPECT(C.What != Command::Kind::Teleport || C.Destination.IsFinite());
			if (R.Below(5000) == 0) { Helper.Reset(); }
		}
	}
	EXPECT(Places.Num() <= 20);
	EXPECT(Commands[static_cast<int>(Command::Kind::Steer)] > 0 && Commands[static_cast<int>(Command::Kind::Teleport)] > 0);
}

TEST(WatchingAHordeIsCheap)
{
	using Clock = std::chrono::steady_clock;
	Crowd World;
	World.Map.MinX = World.Map.MinY = -3000;
	World.Map.MaxX = World.Map.MaxY = 3000;
	std::vector<std::unique_ptr<Unsticker>> Horde;
	constexpr int Num = 1000, Rounds = 200;
	for (int I = 0; I < Num; ++I) { Horde.push_back(std::make_unique<Unsticker>(I)); }
	World.Add({}, {}, true);
	View Around;
	Around.All = &World;
	Sample S;
	S.Desired = {300, 0, 0};
	S.bHasGoal = S.bHasPath = true;
	const auto Start = Clock::now();
	for (int R = 0; R < Rounds; ++R)
	{
		S.Time += 0.1;
		S.Feet.X += 30;
		S.Remaining = 1e5 - S.Feet.X;
		for (auto& Helper : Horde) { Helper->Update(S, {}, Around, World.Places); }
	}
	const double Micros = std::chrono::duration<double, std::micro>(Clock::now() - Start).count();
	std::printf("a healthy character costs %.2f us per update and no world queries\n", Micros / (Num * Rounds));
	EXPECT_EQ(Around.Queries, 0);
	EXPECT(Micros / (Num * Rounds) < 20);
}
