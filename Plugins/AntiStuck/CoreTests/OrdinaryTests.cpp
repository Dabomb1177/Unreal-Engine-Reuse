// Everyday behaviour in which a character is slow, still, pushed or moving in circles, and is NOT
// stuck. A single false alarm fails these tests.
#include "Scenarios.h"
#include "coretest.h"

using namespace sim;

namespace
{
double WatchedSeconds = 0;

void ExpectCalm(const Crowd& World, const char* What, int Seed)
{
	for (const Walker& W : World.Walkers)
	{
		WatchedSeconds += World.Time;
		if (W.TimesStuck > 0)
		{
			std::string Text = std::string(What) + ", seed " + std::to_string(Seed) + ": a character was called stuck, cause";
			for (std::size_t I = 0; I < W.Causes.size(); ++I)
			{
				if (W.Causes[I] > 0) { Text += std::string(" ") + NameOf(static_cast<Cause>(I)); }
			}
			coretest::Fail(__FILE__, __LINE__, Text);
			return;
		}
	}
}

/** A level whose navmesh is right. */
void Honest(Level& M, Random& R, int Boxes)
{
	M.Fence();
	for (int I = 0; I < Boxes; ++I)
	{
		M.Add(R.In(-350, 350), R.In(-280, 280), R.In(20, 70), R.In(20, 70), 300, R.In(0, 3.14));
	}
	M.Nav.Radius = 48;
	M.BuildNav();
}

Vec Somewhere(const Level& M, Random& R)
{
	return M.SurfacePoint(R.Below(static_cast<int>(M.Surfaces.size())));
}

/** Frame times as they really are: mostly even, sometimes terrible. */
double FrameTime(Random& R, double Usual)
{
	const int Luck = R.Below(200);
	return Luck == 0 ? R.In(0.5, 2) : Luck < 10 ? R.In(1, 4) * Usual : Usual;
}
}

TEST(WalkingAroundAtAnyTickRate)
{
	for (int Seed = 0; Seed < 120 / Thinning; ++Seed)
	{
		Random R(static_cast<std::uint64_t>(Seed));
		Crowd World;
		Honest(World.Map, R, 5);
		World.HelpEvery = std::array{0.0, 0.1, 0.2, 0.5}[static_cast<std::size_t>(Seed % 4)];
		World.MoveEvery = Seed % 3 ? 0 : 0.1;
		const double Usual = std::array{1 / 120.0, 1 / 60.0, 1 / 30.0, 1 / 10.0, 1 / 3.0}[static_cast<std::size_t>(Seed % 5)];
		Body Size;
		Size.Speed = R.In(40, 700);
		const Vec Start = Somewhere(World.Map, R);
		World.Add(Start, Start, true, Size).Acceptance = std::max(45.0, Size.Speed * Usual); // Or it would overshoot for ever.
		World.Walkers[0].Mind = std::array{Brain::Tree, Brain::Timer, Brain::EveryFrame, Brain::Mover}[static_cast<std::size_t>(Seed / 2 % 4)];
		World.Walkers[0].Acceleration = Seed % 7 ? 2048 : 300;
		while (World.Time < 40)
		{
			World.Step(FrameTime(R, Usual));
			Walker& W = World.Walkers[0];
			if (W.bArrived || R.Below(400) == 0)
			{
				W.bArrived = false; // Arrived, or changed its mind half way.
				W.Goal = Somewhere(World.Map, R);
				W.NextRepath = 0;
			}
			W.bWantsToMove = R.Below(300) == 0 ? !W.bWantsToMove : W.bWantsToMove || R.Below(60) == 0;
		}
		ExpectCalm(World, "walking around", Seed);
	}
}

TEST(SlidingAlongALongWallIsProgress)
{
	for (int Seed = 0; Seed < 40; ++Seed)
	{
		Random R(static_cast<std::uint64_t>(Seed));
		Crowd World;
		World.Map.MaxX = 1400;
		World.Map.Nav.Radius = 1;
		Box& Wall = World.Map.Add(400, 0, 500, 10, 300);
		Wall.bNav = false;
		World.Map.BuildNav();
		World.RepathEvery = 1e9;
		// Where the wall ends, the path presses against it at up to 78 degrees.
		const double Angle = R.In(20, 78) * 0.01745;
		Walker& W = World.Add({-90, R.In(-80, -45), 0}, {1300, 100, 0}, true);
		W.Path = {W.Feet, {920 + 600 * std::cos(Angle), 600 * std::sin(Angle), 0}};
		W.bMoving = true;
		while (World.Time < 25 && W.Feet.X < 900)
		{
			World.Step(1 / 30.0);
		}
		EXPECT(W.Feet.X >= 900);
		ExpectCalm(World, "sliding along a wall", Seed);
	}
}

TEST(WaitingAroundAPlayer)
{
	for (int Seed = 0; Seed < 16; ++Seed)
	{
		Random R(static_cast<std::uint64_t>(Seed));
		Crowd World;
		World.bArrivedStay = true;
		World.RepathEvery = 1;
		Honest(World.Map, R, 0);
		const Vec Player{R.In(-200, 200), R.In(-100, 100), 0};
		for (int I = 0; I < 28; ++I)
		{
			Walker& W = World.Add({-560 + 80.0 * (I % 14), (I < 14 ? -350 : 350) + R.In(-20, 20), 0}, Player, true);
			W.Acceptance = 105;
			W.Mind = static_cast<Brain>(Seed % 5);
		}
		World.Run(30);
		ExpectCalm(World, "waiting around a player", Seed);
	}
}

TEST(QueueingInACorridor)
{
	for (int Seed = 0; Seed < 10; ++Seed)
	{
		Random R(static_cast<std::uint64_t>(Seed));
		Crowd World;
		World.bArrivedStay = true;
		World.Map.MinY = -48;
		World.Map.MaxY = 48;
		World.Map.MaxX = 1200;
		World.Map.Nav.Radius = 20;
		World.Map.Fence();
		World.Map.BuildNav();
		for (int I = 0; I < 14; ++I)
		{
			World.Add({-520 + 75.0 * I, R.In(-5, 5), 0}, {Seed % 2 ? 1150.0 : 700.0, 0, 0}, true);
		}
		World.Walkers.back().Size.Speed = Seed % 3 ? 45 : 300; // A slow one leads.
		World.Run(45);
		ExpectCalm(World, "queueing in a corridor", Seed);
	}
}

TEST(ChasingAPlayerWhoRunsInCircles)
{
	for (int Seed = 0; Seed < 16; ++Seed)
	{
		Random R(static_cast<std::uint64_t>(Seed));
		Crowd World;
		Honest(World.Map, R, 0);
		World.RepathEvery = R.In(0.1, 0.5);
		const double Radius = R.In(120, 300), Speed = R.In(300, 420) / Radius;
		for (int I = 0; I < 14; ++I)
		{
			Walker& W = World.Add({-550 + 78.0 * I, R.In(-350, -300), 0}, {}, true);
			W.Acceptance = 60;
			W.Mind = static_cast<Brain>(Seed % 5);
		}
		while (World.Time < 30)
		{
			for (Walker& W : World.Walkers)
			{
				W.Goal = {Radius * std::cos(Speed * World.Time), Radius * std::sin(Speed * World.Time), 0};
				W.bArrived = false;
			}
			World.Step(1 / 30.0);
		}
		ExpectCalm(World, "chasing in circles", Seed);
	}
}

TEST(BeingThrownPushedAndHeld)
{
	for (int Seed = 0; Seed < 40; ++Seed)
	{
		Random R(static_cast<std::uint64_t>(Seed));
		Crowd World;
		Honest(World.Map, R, Seed % 4);
		World.Config.bReturnToNavmesh = false; // Some land where no path starts, and then need just that.
		World.Add(Somewhere(World.Map, R), Somewhere(World.Map, R), true);
		double NextHit = 1, HeldUntil = 0;
		Vec Push;
		while (World.Time < 40)
		{
			Walker& W = World.Walkers[0];
			if (W.bArrived)
			{
				W.bArrived = false;
				W.Goal = Somewhere(World.Map, R);
				W.NextRepath = 0;
			}
			if (World.Time > NextHit)
			{
				NextHit = World.Time + R.In(0.7, 2);
				const double A = R.In(0, 6.28);
				if (Seed % 3 == 0) { W.Velocity = {600 * std::cos(A), 600 * std::sin(A), R.In(150, 700)}; W.bGrounded = false; }
				else { HeldUntil = World.Time + R.In(0.2, 0.55); Push = Seed % 3 == 1 ? Vec{250 * std::cos(A), 250 * std::sin(A), 0} : Vec{}; }
			}
			// A flinch or a shove: for a moment the character does not do what it is asked to.
			// Its path starts anew afterwards, for the old one may now lie behind a wall.
			const Vec Before = W.Feet;
			if (World.Time < HeldUntil || !W.bGrounded) { W.NextRepath = std::max(HeldUntil, World.Time + 0.01); }
			World.Step(1 / 30.0);
			if (World.Time < HeldUntil && W.bGrounded)
			{
				const Vec To = Before + Push * (1 / 30.0);
				W.Feet = World.Map.Free(To, W.Size.Radius + 5, 1, 100) ? Vec{To.X, To.Y, W.Feet.Z} : Before;
			}
		}
		ExpectCalm(World, "thrown, pushed and held", Seed);
	}
}

TEST(OnlyWalkingUnaskedForLongIsReported)
{
	Crowd World;
	World.Map.BuildNav();
	Walker& W = World.Add({-500, 0, 0}, {-500, 0, 0}, true);
	W.bWantsToMove = false;
	const auto Go = [&](double Seconds, const Vec& Velocity, double Dt)
	{
		double Most = 0;
		for (double T = 0; T < Seconds; T += Dt)
		{
			World.Time += Dt;
			W.Feet = W.Feet + Velocity * Dt;
			World.Help(0, {});
			Most = std::max(Most, W.Helper.MovedUnasked());
		}
		return Most;
	};
	for (const double Dt : {1 / 60.0, 0.1})
	{
		EXPECT(Go(6, {150, 0, 0}, Dt) > 5); // Something nobody told it about makes it walk.
		EXPECT(Go(6, {}, Dt) < 0.2);
		for (int I = 0; I < 5; ++I) { EXPECT(Go(0.6, {400, 0, 0}, Dt) < 1 && Go(0.3, {}, Dt) < 1); } // It is pushed about.
		World.Drift = {200, 0, 0};
		EXPECT(Go(6, {}, Dt) < 0.2); // It stands on a platform.
		World.Drift = {};
		W.LastSeen = World.Time;
		W.Helper.Reset();
	}
	W.bWantsToMove = true;
	W.Goal = {500, 0, 0};
	World.Run(10);
	EXPECT(W.Helper.MovedUnasked() == 0);
}

TEST(FarSlowerThanItsNominalSpeed)
{
	// Walk cycles with root motion move at their own speed, whatever the movement component says.
	for (int Seed = 0; Seed < 20; ++Seed)
	{
		Random R(static_cast<std::uint64_t>(Seed));
		Crowd World;
		Honest(World.Map, R, 3);
		Body Size;
		Size.Speed = 600;
		World.Add(Somewhere(World.Map, R), Somewhere(World.Map, R), true, Size).Vigor = R.In(0.05, 0.2);
		World.Run(60);
		ExpectCalm(World, "slower than its nominal speed", Seed);
	}
}

TEST(ClimbingGoodStairsTogether)
{
	for (int Seed = 0; Seed < 8; ++Seed)
	{
		Random R(static_cast<std::uint64_t>(Seed));
		Crowd World;
		World.Map.MaxX = 900;
		World.Map.Fence();
		AddStairs(World.Map, 17, 10, 130, 95);
		for (Box& B : World.Map.Boxes) { B.bNav = true; }
		World.Map.Nav.Radius = 40;
		World.Map.BuildNav();
		for (int I = 0; I < 8; ++I)
		{
			World.Add({-400 + 80.0 * (I % 4), -60 + 120.0 * (I / 4), 0}, {620, R.In(-250, 250), 170}, true);
		}
		World.Run(30);
		EXPECT_EQ(World.Arrived(), 8);
		ExpectCalm(World, "climbing stairs", Seed);
	}
}

TEST(TurningBackWhenARouteCloses)
{
	// Half way it learns that it must go back the way it came: no net movement, and no trouble.
	for (int Seed = 0; Seed < 20; ++Seed)
	{
		Random R(static_cast<std::uint64_t>(Seed));
		Crowd World;
		World.RepathEvery = 1e9;
		World.Map.Fence();
		World.Map.BuildNav();
		World.Add({-500, 0, 0}, {500, 0, 0}, true);
		const double Period = R.In(1.5, 2.7);
		while (World.Time < 25)
		{
			Walker& W = World.Walkers[0];
			if (static_cast<int>(World.Time / Period) % 2 != (W.Goal.X > 0 ? 0 : 1))
			{
				W.Goal.X = -W.Goal.X;
				Vec Around = W.Goal;
				Around.Y = 300;
				W.Path = {W.Feet, W.Goal, Around, {0, 300, 0}};
				W.Index = 1;
				++W.PathId;
				W.bArrived = false;
			}
			World.Step(1 / 30.0);
		}
		ExpectCalm(World, "turning back", Seed);
	}
	std::printf("no false alarm in %.0f minutes of ordinary behaviour\n", WatchedSeconds / 60);
}
