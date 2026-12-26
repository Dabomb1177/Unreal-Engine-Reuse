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

/** What differs from the usual character. */
using Habit = void (*)(Walker&, int Seed);

Outcome RunAll(Builder Build, int Seeds, bool bHelped, double Dt = 1 / 30.0, double HelpEvery = 0.1, const Vec& Drift = {},
	Habit Change = nullptr)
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
		for (Walker& W : T.World.Walkers)
		{
			if (Change) { Change(W, Seed); }
		}
		T.World.Run(T.Seconds, Dt);
		EXPECT(T.World.MostSpent < 650); // In a single frame, however many are in trouble.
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
		Row{"up stairs", Stairs, 40, 0.4, 0.98}, Row{"down stairs", StairsDown, 40, 1, 0.98}, Row{"ledge", HighStep, 30, 0.05, 0.98},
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

TEST(ItWorksWhateverTheAIDoes)
{
	struct Mind { const char* Name; Habit Change; };
	const auto Naive = [](Builder B, Habit H) { return RunAll(B, 12, false, 1 / 30.0, 0.1, {}, H).Share(); };
	const auto Helped = [](Builder B, Habit H) { return RunAll(B, 12, true, 1 / 30.0, 0.1, {}, H).Share(); };
	for (const Mind& M : {Mind{"new request 4 times a second", [](Walker& W, int) { W.Mind = Brain::Timer; }},
		Mind{"new request every frame", [](Walker& W, int) { W.Mind = Brain::EveryFrame; }},
		Mind{"straight to the player", [](Walker& W, int) { W.Mind = Brain::Straight; }},
		Mind{"moved by a horde simulation", [](Walker& W, int) { W.Mind = Brain::Mover; }}})
	{
		double Least = 1;
		for (const Builder B : {Railing, LowWall, Stairs, StairsDown, HighStep, WrongGap, Clutter})
		{
			Least = std::min(Least, Helped(B, M.Change));
		}
		std::printf("%-30s at least %.0f%% arrive\n", M.Name, 100 * Least);
		EXPECT(Least >= 0.98);
		EXPECT(Naive(Railing, M.Change) <= 0.5 && Naive(LowWall, M.Change) == 0);
		EXPECT(RunAll(CrowdDoor, 2, true, 1 / 30.0, 0.1, {}, M.Change).Share() >= 0.95);
	}
	const Habit Straight = [](Walker& W, int) { W.Mind = Brain::Straight; };
	EXPECT(Naive(Building, Straight) == 0);
	EXPECT(Helped(Building, Straight) >= 0.98);
}

/** CrowdBudget and others let characters that matter less move ten times a second. */
TEST(ItWorksWhenMovementTicksRarely)
{
	int Arrived[2] = {}, Actions[2] = {}, Num = 0;
	double Seconds[2] = {};
	for (const Builder B : {Railing, LowWall, Stairs, StairsDown, HighStep, WrongGap})
	{
		for (int Seed = 0; Seed < 16 / Thinning; ++Seed, ++Num)
		{
			for (const bool bFull : {false, true})
			{
				Trial T;
				Random R(static_cast<std::uint64_t>(Seed));
				B(T, R, true);
				T.World.Config.bMayRelocate = false;
				T.World.MoveEvery = 0.1;
				T.World.bFullRateWhileFreed = bFull;
				T.World.Run(T.Seconds, 1 / 60.0);
				Arrived[bFull] += T.World.Arrived();
				Actions[bFull] += ActionsOf(T.World.Walkers[0]);
				Seconds[bFull] += T.World.Walkers[0].bArrived ? T.World.Walkers[0].ArrivedAt : T.Seconds;
			}
		}
	}
	std::printf("moving 10 times a second: %d of %d arrive in %.1f s with %d actions, and %d in %.1f s with %d when at full rate while being freed\n",
		Arrived[0], Num, Seconds[0] / Num, Actions[0], Arrived[1], Seconds[1] / Num, Actions[1]);
	EXPECT_EQ(Arrived[1], Num);
	EXPECT(Seconds[1] < Seconds[0] && Actions[1] < Actions[0]);
}

TEST(ItWorksForOtherBodies)
{
	const Habit Braking = [](Walker& W, int) { W.AirBraking = 1500; W.Size.Gravity = 980 * 1.75; }; // The third person template.
	const Habit Sluggish = [](Walker& W, int Seed) { W.Acceleration = Seed % 2 ? 300 : 1000; };
	const Habit Paced = [](Walker& W, int Seed) { W.Size.Speed = std::array{100, 200, 450, 600}[static_cast<std::size_t>(Seed % 4)]; };
	const Habit Crawler = [](Walker& W, int) { W.Size.Radius = 40; W.Size.Height = 80; };
	const Habit Brute = [](Walker& W, int) { W.Size.Radius = 48; W.Size.Height = 220; };
	const Habit Child = [](Walker& W, int) { W.Size.Radius = 20; W.Size.Height = 100; W.Size.StepHeight = 30; };
	for (const Habit H : {Braking, Sluggish, Paced, Crawler, Brute, Child})
	{
		for (const Builder B : {Railing, LowWall, Stairs, HighStep})
		{
			EXPECT(RunAll(B, 12, true, 1 / 30.0, 0.1, {}, H).Share() >= 0.98);
		}
	}
	// Small ones interlock at a door, and block each other from the side.
	EXPECT(RunAll(CrowdDoor, 2, true, 1 / 30.0, 0.1, {}, Child).Share() >= 0.95);
}

TEST(ARoundRailingCannotBeStoodOn)
{
	for (const Builder Build : {Railing, LowWall})
	{
		for (int Seed = 0; Seed < 15; ++Seed)
		{
			Trial T;
			Random R(static_cast<std::uint64_t>(Seed));
			Build(T, R, true);
			for (Box& B : T.World.Map.Boxes) { B.bRound = !B.bNav; }
			T.World.Config.bMayRelocate = false;
			T.World.Run(T.Seconds);
			EXPECT_EQ(T.World.Arrived(), 1);
		}
	}
}

TEST(ItHopsOntoALedgeWithoutKnowingItsGoal)
{
	// The same as the test Reuse.AntiStuck.HopsWhenItBrakesInTheAir inside Unreal.
	for (const double Height : {70.0, 90.0, 105.0})
	{
		Crowd World;
		World.Map.Fence();
		World.Map.Add(400, 0, 250, 500, Height);
		World.Map.BuildNav();
		Walker& W = World.Add({0, 0, 0}, {5000, 0, 0}, true);
		W.Mind = Brain::Straight;
		W.bGoalIsPlayer = false;
		W.AirBraking = 1500;
		W.Size.Gravity = 980 * 1.75;
		while (World.Time < 10 && !(W.bGrounded && W.Feet.Z > Height - 5)) { World.Step(1 / 60.0); }
		EXPECT(World.Time < 8);
		EXPECT_EQ(int(W.Helper.GetAction()), int(Action::Hop));
	}
}

TEST(AfterAHopItStandsClearOfTheWall)
{
	// Coming down with the round end on the far edge, it would stay there: neither on the wall nor behind it.
	int Num = 0, Arrived = 0, OnEdge = 0;
	for (double Height = 52; Height < 105; Height += 5.5)
	{
		for (double Half = 4; Half < 40; Half += 3)
		{
			Crowd World;
			World.Map.Fence();
			World.Map.Add(0, 0, Half, 1100, Height, 0.15 * (Num % 3)).bNav = false;
			World.Map.BuildNav();
			World.Add({-300, 0, 0}, {600, 40, 0}, true);
			const Walker& W = World.Walkers[0];
			bool bWasInAir = false;
			while (World.Time < 20 && !W.bArrived)
			{
				World.Step(1 / 30.0);
				OnEdge += bWasInAir && W.bGrounded && W.Feet.Z > 6 && W.Feet.Z < Height - 6;
				bWasInAir = !W.bGrounded;
			}
			++Num;
			Arrived += W.bArrived;
		}
	}
	std::printf("hops over walls of all sizes   %d of %d arrive, %d come down on an edge\n", Arrived, Num, OnEdge);
	EXPECT_EQ(Arrived, Num);
	EXPECT_EQ(OnEdge, 0);
}

TEST(AHordeInTroubleHasABoundedPrice)
{
	// Rows of railings between a horde and the players, and one railing that nobody gets past.
	// There they also look for a place to be moved to, and players see most of them.
	for (const bool bWayOut : {true, false})
	{
		Crowd World;
		World.Config.bMayRelocate = !bWayOut;
		World.Map.MinX = World.Map.MinY = -1500;
		World.Map.MaxX = World.Map.MaxY = 1500;
		World.Map.Nav.Cell = 50;
		World.Map.Fence();
		for (int I = 0; I < 5; ++I) { World.Map.Add(200, -1200 + 600 * I, 5, bWayOut ? 250 : 300, bWayOut ? 95 : 250).bNav = false; }
		if (!bWayOut)
		{
			for (int I = 0; I < 4; ++I) { World.Players.push_back({1200, -900 + 600.0 * I, 165}); }
			for (int I = 0; I < 7; ++I) { World.Map.Add(700, -1200 + 400 * I, 10, 120, 300); }
		}
		World.Map.BuildNav();
		Random R(5);
		constexpr int Num = 150 / Thinning;
		for (int I = 0; I < Num; ++I)
		{
			World.Add({100 - 85.0 * (I / 25), -1200 + 96.0 * (I % 25) + R.In(-8, 8), 0}, {1300, R.In(-1200, 1200), 0}, true).Mind = static_cast<Brain>(I % 4);
		}
		World.Run(bWayOut ? 60 : 20);
		int GivenUp = 0;
		for (const Walker& W : World.Walkers) { GivenUp += W.TimesGivenUp; }
		std::printf("%d characters stuck at once: %d arrived, at most %d sweeps in a frame, %d for one character\n",
			Num, World.Arrived(), World.MostSpent, World.MaxQueries);
		EXPECT(World.MostSpent < 650);
		EXPECT(bWayOut ? World.Arrived() == Num && GivenUp <= Num / 50 : World.Arrived() == 0);
	}
}

TEST(ItWaitsForItsTurn)
{
	for (const Brain Mind : {Brain::Tree, Brain::Timer, Brain::Straight})
	{
		Crowd World;
		World.Config.bMayRelocate = false;
		World.Map.Fence();
		World.Map.Add(0, 0, 5, 200, 95).bNav = false;
		World.Map.BuildNav();
		Walker& W = World.Add({-300, 0, 0}, {600, 40, 0}, true);
		W.Mind = Mind;
		// As long as others need all there is, it asks for nothing.
		World.Elsewhere = budget::Look;
		while (World.Time < 15) { World.Step(1 / 30.0); }
		EXPECT(!W.Helper.IsRecovering());
		EXPECT_EQ(World.MostSpent, budget::Look);
		// Waiting in the middle of it is no reason to give up.
		World.Elsewhere = 0;
		while (World.Time < 30 && !W.Helper.IsRecovering()) { World.Step(1 / 30.0); }
		EXPECT(W.Helper.IsRecovering());
		World.Elsewhere = budget::Look;
		while (World.Time < 70) { World.Step(1 / 30.0); }
		World.Elsewhere = 0;
		while (World.Time < 90 && !W.bArrived) { World.Step(1 / 30.0); }
		EXPECT(W.bArrived);
		EXPECT_EQ(W.TimesGivenUp, 0);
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
	double Knowing = 0, Forgetful = 0;
	int Known = 0;
	for (int Seed = 0; Seed < 12; ++Seed)
	{
		for (const bool bForgets : {false, true})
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
			for (int I = 1; I <= 10; ++I)
			{
				while (World.Time < 7 * I && World.Arrived() < 10) { World.Step(1 / 30.0); }
				if (!bForgets) { EXPECT_EQ(World.Places.Num(), 1); }
				else { World.Places = PlaceMemory(); }
			}
			EXPECT_EQ(World.Arrived(), 10);
			for (int I = 1; I < 10; ++I)
			{
				const Walker& W = World.Walkers[static_cast<std::size_t>(I)];
				(bForgets ? Forgetful : Knowing) += W.ArrivedAt / 9 / 12;
				Known += !bForgets && W.TimesStuck == 1 && ActionsOf(W) == 1;
			}
		}
	}
	std::printf("same railing: %.2f s without a memory of it, %.2f s with one\n", Forgetful, Knowing);
	EXPECT(Knowing < Forgetful - 0.5);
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

TEST(APauseDoesNotMakeItStartAgain)
{
	// Its behavior stops every few seconds and asks again. What has failed here must not be repeated then.
	for (const double Period : {1.9, 2.3, 3.1, 5.3})
	{
		Crowd World;
		World.Config.bMayRelocate = false;
		World.Map.Fence();
		for (const double Side : {-1.0, 1.0})
		{
			World.Map.Add(Side * 150, 0, 5, 150, 200).bNav = false;
			World.Map.Add(0, Side * 150, 150, 5, 200).bNav = false;
		}
		World.Map.BuildNav();
		Walker& W = World.Add({0, 0, 0}, {500, 0, 0}, true);
		while (World.Time < 300)
		{
			W.bWantsToMove = std::fmod(World.Time, Period) > 0.6;
			World.Step(1 / 30.0);
		}
		std::printf("pause every %.1f s: %d actions, given up %d times\n", Period, ActionsOf(W), W.TimesGivenUp);
		EXPECT(ActionsOf(W) <= 10);
	}
}

TEST(HeadingForAPlayerIsRecognized)
{
	const Vec Feet{100, 100, 0}, Player{1100, 100, 0};
	EXPECT(HeadsFor(Feet, {300, 0, 0}, Player));
	EXPECT(HeadsFor(Feet, {298, 26, 0}, Player));	// 5 degrees beside it.
	EXPECT(!HeadsFor(Feet, {290, 78, 0}, Player));	// 15 degrees beside it.
	EXPECT(!HeadsFor(Feet, {-300, 0, 0}, Player));
	EXPECT(!HeadsFor(Feet, {}, Player));
}

TEST(TwoBadPlacesDoNotSendItBackAndForthForever)
{
	// The navmesh believes in two openings in a wall. Both are closed: by doors, or by barricades that
	// are too high to climb. A character may appear beyond the second kind only.
	int MostActions = 0;
	for (const double Apart : {200.0, 250.0, 400.0})
	{
		for (int I = 0; I < 25; I += Thinning)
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
				World.Map.Add(0, -Apart, 15, 50, bHeld ? 300 : 113).bNav = false;
				World.Map.Add(0, Apart, 15, 50, bHeld ? 300 : 113).bNav = false;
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

TEST(AMoverThatKeepsItsGoalToItselfIsHelpedToo)
{
	// Behind a panel that the navmesh does not know, close to where it wants to go. No way leads to the origin of the
	// level, which is where a goal would be that nobody has set.
	for (const bool bTells : {true, false})
	{
		int Arrived = 0, Unreachable = 0;
		for (int Seed = 0; Seed < 12; ++Seed)
		{
			Random R(static_cast<std::uint64_t>(Seed));
			Crowd World;
			World.Config.bMayRelocate = false;
			World.Map.Fence();
			World.Map.Add(0, 0, 150, 150, 300);
			World.Map.Add(420, 0, 5, 45, 300).bNav = false;
			World.Map.BuildNav();
			Walker& W = World.Add({R.In(230, 310), R.In(-15, 15), 0}, {462, R.In(-5, 5), 0}, true);
			W.Mind = Brain::Mover;
			W.bTellsGoal = bTells;
			World.Run(30);
			Arrived += W.bArrived;
			Unreachable += W.Causes[static_cast<std::size_t>(Cause::GoalUnreachable)];
		}
		std::printf("mover that %s its goal: %d of 12 arrive, %d times called unreachable\n", bTells ? "tells" : "does not tell", Arrived, Unreachable);
		EXPECT_EQ(Arrived, 12);
		EXPECT_EQ(Unreachable, 0);
	}
}

TEST(AGoalThatCannotBeReachedIsNoReasonToAct)
{
	Crowd World;
	World.Map.Fence();
	World.Map.Add(200, 0, 20, 450, 300);
	World.Map.BuildNav();
	Walker& W = World.Add({-300, 0, 0}, {500, 0, 0}, true);
	W.Path = {W.Feet, {146, 0, 0}, {200, 0, 0}}; // A partial path, as Unreal gives one.
	const std::vector<Vec> Partial = W.Path;
	while (World.Time < 60)
	{
		if (!W.bMoving) // Path following gave up, and the behavior asks again.
		{
			W.Path = Partial;
			W.Index = 1;
			++W.PathId;
			W.Samples.clear();
			W.bMoving = true;
		}
		World.Step(1 / 30.0);
	}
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
	World.Walkers[0].bMoving = false;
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
	int FindEyes(Vec* Found, int) override { Found[0] = Point(); return R.Below(2); }
	bool SightClear(const Vec&, const Vec&) override { return R.Below(2) != 0; }
	std::string ObjectName(std::uint64_t) override { return R.Below(2) ? "\"\\\n" : ""; }
	bool MayLookNow() override { return R.Below(9) != 0; }
	bool MayPlanNow() override { return R.Below(3) != 0; }
};
}

TEST(ALyingWorldDoesNoHarm)
{
	Liar Around;
	Random R(9);
	PlaceMemory Places(20);
	int Commands[6] = {};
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
