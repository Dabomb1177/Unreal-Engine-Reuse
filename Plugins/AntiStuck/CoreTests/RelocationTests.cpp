// Moving a character unseen: the last way out, and never a visible or a wrong one.
#include "Scenarios.h"
#include "coretest.h"

using namespace sim;

namespace
{
/** Four walls that the navmesh does not know, a little too high to hop over. */
void Cage(Crowd& World, double Half)
{
	for (const double Side : {-1.0, 1.0})
	{
		World.Map.Add(Side * Half, 0, 5, Half, 113).bNav = false;
		World.Map.Add(0, Side * Half, Half, 5, 113).bNav = false;
	}
}

void RemoveNavmesh(Level& M, double FromX, double ToX, double Half)
{
	for (auto& Cells : M.CellSurfaces)
	{
		std::erase_if(Cells, [&](int S)
		{
			const Vec P = M.SurfacePoint(S);
			return P.X > FromX && P.X < ToX && std::fabs(P.Y) < Half;
		});
	}
}
}

TEST(NobodyIsMovedInViewOfAPlayer)
{
	int Moved = 0, Watched = 0;
	for (int Seed = 0; Seed < 60 / Thinning; ++Seed)
	{
		Random R(static_cast<std::uint64_t>(Seed));
		Crowd World;
		World.Map.MinX = World.Map.MinY = -1500;
		World.Map.MaxX = World.Map.MaxY = 1500;
		World.Map.Nav.Cell = 50;
		World.Map.Fence();
		for (int I = 0; I < 14; ++I)
		{
			const double A = R.In(0, 6.28), Distance = R.In(250, 700);
			World.Map.Add(Distance * std::cos(A), Distance * std::sin(A), R.In(100, 300), 20, R.In(200, 300), R.In(0, 3));
		}
		Cage(World, 120);
		World.Map.BuildNav();
		World.Config.RelocatePlayerDistance = 300;
		World.Add({0, 0, 0}, {1300, 0, 0}, true);
		// Players run in circles through the level.
		struct Runner { Vec Middle; double Radius, Rate, Phase; };
		std::vector<Runner> Runners(static_cast<std::size_t>(1 + R.Below(4)));
		for (Runner& P : Runners) { P = {{R.In(-900, 900), R.In(-900, 900), 160}, R.In(100, 500), R.In(-1, 1), R.In(0, 6.28)}; }
		World.Players.resize(Runners.size());
		while (World.Time < 90 && World.Walkers[0].Teleports == 0)
		{
			for (std::size_t I = 0; I < Runners.size(); ++I)
			{
				const double A = Runners[I].Rate * World.Time + Runners[I].Phase;
				World.Players[I] = Runners[I].Middle + Vec{std::cos(A), std::sin(A), 0} * Runners[I].Radius;
			}
			Watched += World.PlayerSees(World.Walkers[0].Feet, World.Walkers[0].Size);
			World.Step(1 / 30.0);
		}
		EXPECT(!World.bTeleportSeen);
		EXPECT(!World.bTeleportInside);
		Moved += World.Walkers[0].Teleports;
	}
	std::printf("%d of %d were moved, after they had been in view for %d frames\n", Moved, 60 / Thinning, Watched);
	EXPECT(Watched > 1000 / Thinning);	// Players did see it, just not when it was moved.
	EXPECT(Moved > 20 / Thinning);
}

TEST(WithoutAWayOutItStaysCalm)
{
	Crowd World;
	World.Map.Fence();
	Cage(World, 150);
	World.Map.BuildNav();
	World.Players = {{-300, 0, 1200}}; // Watches from above, too far off to matter otherwise.
	World.Add({0, 0, 0}, {500, 0, 0}, true);
	World.Run(600);
	const Walker& W = World.Walkers[0];
	EXPECT(!World.bTeleportSeen);
	EXPECT_EQ(W.Teleports, 0);
	EXPECT(W.TimesGivenUp >= 5 && W.TimesGivenUp <= 20);
	int Actions = 0;
	for (const int N : W.Used) { Actions += N; }
	EXPECT(Actions <= 60);
	EXPECT(W.Helper.HasGivenUp() && W.Helper.QueueDepth() > World.Config.MaxQueueDepth); // So nobody queues behind it.

	// As soon as nobody looks, it is out.
	World.Players[0] = {-2000, 0, 100};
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
		Cage(World, 150);
		World.Map.BuildNav();
		World.Players = {{-Distance, 0, 160}};
		World.Map.Add(-Distance + 80, 0, 5, 300, 400).bNav = false; // Close to a wall, and sees nothing.
		World.Add({0, 0, 0}, {500, 0, 0}, true);
		World.Run(60);
		EXPECT(!World.bTeleportSeen);
		EXPECT_EQ(World.Walkers[0].Teleports, Distance > World.Config.RelocatePlayerDistance ? 1 : 0);
	}
}

TEST(NobodyIsMovedPastAClosedDoor)
{
	// The navmesh goes through every door, as it does when doors do not affect navigation.
	for (int Seed = 0; Seed < 20; ++Seed)
	{
		Random R(static_cast<std::uint64_t>(Seed));
		Crowd World;
		World.Map.Fence();
		const double Half = R.In(150, 350), Door = R.In(120, 300);
		World.Map.Add(-Half, 0, 10, Half, 300);
		for (const double Side : {-1.0, 1.0})
		{
			World.Map.Add(0, Side * Half, Half, 10, 300);
			World.Map.Add(Half, Side * 0.5 * (Half + 60), 10, 0.5 * (Half - 60), 300);
		}
		World.Map.Add(Half, 0, 5, 60, Door).bNav = false;
		World.Map.BuildNav();
		Walker& W = World.Add({R.In(-60, 60), R.In(-60, 60), 0}, {550, R.In(-200, 200), 0}, true);
		W.Mind = static_cast<Brain>(Seed % 4);
		World.Run(60);
		EXPECT_EQ(W.Teleports, 0);
		EXPECT(W.TimesGivenUp > 0 && std::fabs(W.Feet.X) < Half && std::fabs(W.Feet.Y) < Half);
		World.Map.Boxes.pop_back(); // Somebody opens it.
		World.Run(70);
		EXPECT(W.bArrived);
	}
}

TEST(OffTheNavmeshItIsOnlyMovedBackToWhereItCameFrom)
{
	// It was thrown into a pit without navmesh, between where it walked and a closed area.
	for (const bool bHasWalked : {true, false})
	{
		Crowd World;
		World.Map.Fence();
		World.Map.Add(-150, 0, 10, 450, 200);
		World.Map.Add(150, 0, 10, 450, 300);
		for (const double Side : {-1.0, 1.0}) { World.Map.Add(0, Side * 150, 150, 10, 200); }
		World.Map.BuildNav();
		RemoveNavmesh(World.Map, -160, 160, 160);
		Walker& W = World.Add({bHasWalked ? -500.0 : 0.0, 0, 0}, {-500, 300, 0}, true);
		if (bHasWalked)
		{
			World.Run(0.6);
			EXPECT(!W.bArrived);
			W.Feet = {0, 0, 2};
			W.bMoving = false;
		}
		while (World.Time < 90 && !W.bArrived)
		{
			World.Step(1 / 30.0);
			EXPECT(W.Feet.X < 150);
		}
		EXPECT_EQ(W.bArrived, bHasWalked);
		EXPECT_EQ(W.Teleports, bHasWalked ? 1 : 0);
		EXPECT(!World.bTeleportInside);
	}
}

TEST(TheNewPlaceIsReallyFree)
{
	// Low crates that the navmesh does not know lie all over the place. A walking body steps onto them,
	// but one that appears must not appear in them.
	int Moved = 0;
	for (int Seed = 0; Seed < 40; ++Seed)
	{
		Random R(static_cast<std::uint64_t>(Seed));
		Crowd World;
		World.Map.Fence();
		Cage(World, 100);
		for (int I = 0; I < 40; ++I)
		{
			World.Map.Add(R.In(180, 500) * (I % 2 ? 1 : -1), R.In(-350, 350), R.In(10, 40), R.In(10, 40), R.In(10, 44)).bNav = false;
		}
		World.Map.BuildNav();
		World.Add({0, 0, 0}, {550, 0, 0}, true);
		World.Run(40);
		EXPECT(!World.bTeleportInside);
		Moved += World.Walkers[0].Teleports;
	}
	EXPECT(Moved >= 30);
}
