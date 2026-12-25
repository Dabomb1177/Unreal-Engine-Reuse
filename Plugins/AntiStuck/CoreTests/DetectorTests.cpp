// The detector alone, fed with exactly known movements.
#include "Sim.h"
#include "coretest.h"

using namespace sim;

namespace
{
struct Feed
{
	Detector Watch;
	Sample Now;
	Contact Front;

	Feed()
	{
		Now.Desired = {300, 0, 0};
		Now.bHasGoal = Now.bHasPath = true;
		Now.Goal = {3000, 0, 0};
		Now.Remaining = 3000;
		Front.bKnown = true;
	}
	/** Moves it by a velocity of its own, and by what carries it. */
	Motion Go(double Dt, const Vec& Own, const Vec& Carrier = {})
	{
		Now.Time += Dt;
		Now.Carried = Carrier * Dt;
		Now.Feet = Now.Feet + (Own + Carrier) * Dt;
		if (Now.bHasPath) { Now.Remaining = (Now.Goal - Now.Feet).Length(); }
		return Watch.Update(Now, Watch.WantsContact() ? Front : Contact{});
	}
	/** Seconds until it is called stuck, or -1. */
	double UntilTrouble(double Limit, double Dt, const Vec& Own, const Vec& Carrier = {})
	{
		const double Start = Now.Time;
		while (Now.Time < Start + Limit)
		{
			const Motion State = Go(Dt, Own, Carrier);
			if (State >= Motion::Stuck) { return Now.Time - Start; }
		}
		return -1;
	}
};
}

TEST(AVerdictTakesTheSameTimeAtAnyRate)
{
	for (const double Dt : {1 / 240.0, 1 / 60.0, 1 / 30.0, 0.1, 0.2, 0.25})
	{
		Feed F;
		F.Front.bWorld = true;
		for (int I = 0; I * Dt < 2; ++I) { F.Go(Dt, {300, 0, 0}); }
		EXPECT_EQ(int(F.Watch.GetMotion()), int(Motion::Flowing));
		const double Time = F.UntilTrouble(10, Dt, {});
		EXPECT(Time >= 0.95 && Time <= 1.6);
	}
	// Longer frames count for a quarter of a second each, so a few hitches in a row prove nothing.
	Feed F;
	F.Front.bWorld = true;
	EXPECT(F.UntilTrouble(20, 1, {}) >= 4);
	Feed G;
	G.Front.bWorld = true;
	for (int I = 0; I < 60; ++I) { G.Go(1 / 60.0, {300, 0, 0}); }
	EXPECT(G.Go(5, {}) < Motion::Stuck);
	EXPECT(G.Go(5, {}) < Motion::Stuck);
}

TEST(WithoutAnObstacleItWaitsLonger)
{
	Feed F;
	const double Time = F.UntilTrouble(20, 1 / 30.0, {});
	EXPECT(Time > 2.9 && Time < 3.6);
}

TEST(AMovingPlatformIsNeitherProgressNorTrouble)
{
	Feed Idle;
	Idle.Now.Desired = {};
	EXPECT_EQ(Idle.UntilTrouble(20, 1 / 30.0, {}, {200, 50, 30}), -1.0);
	EXPECT_EQ(int(Idle.Watch.GetMotion()), int(Motion::Standing));

	// Walks against it, and stays where it is in the world.
	Feed Against;
	EXPECT_EQ(Against.UntilTrouble(20, 1 / 30.0, {300, 0, 0}, {-300, 0, 0}), -1.0);

	// Held up by something on the platform, although it moves through the world.
	Feed Blocked;
	Blocked.Front.bWorld = true;
	const double Time = Blocked.UntilTrouble(20, 1 / 30.0, {}, {0, 400, 100});
	EXPECT(Time > 0 && Time < 1.6);

	// On a turntable: it walks to the center from the edge.
	Feed Turning;
	Turning.Now.Feet = {900, 0, 0};
	Turning.Now.Goal = {};
	double Angle = 0, Distance = 900;
	while (Distance > 50)
	{
		const Vec Before = Turning.Now.Feet;
		Angle += 1.5 / 30;
		const Vec Carried = Vec{Distance * std::cos(Angle), Distance * std::sin(Angle), 0} - Before;
		Distance -= 100 / 30.0;
		Turning.Now.Desired = Before.Unit2() * -300;
		const Vec After{Distance * std::cos(Angle), Distance * std::sin(Angle), 0};
		EXPECT(Turning.Go(1 / 30.0, (After - Before - Carried) * 30, Carried * 30) < Motion::Stuck);
	}
}

TEST(InTheAirOnlyHangingStillCounts)
{
	Feed F;
	F.Now.bGrounded = false;
	F.Front.bWorld = true;
	F.Go(1 / 30.0, {});
	for (int I = 0; I < 300; ++I)
	{
		EXPECT_EQ(int(F.Go(1 / 30.0, {0, 0, 400 - 980.0 * (I % 25) / 30})), int(Motion::Airborne));
	}
	const double Time = F.UntilTrouble(10, 1 / 30.0, {});
	EXPECT(Time > 1.4 && Time < 1.8);
	EXPECT(F.Watch.IsWedgedInAir());
	F.Now.bGrounded = true;
	EXPECT(F.Go(1 / 30.0, {}) < Motion::Stuck);
}

TEST(CirclingAndJitteringAreFound)
{
	for (const bool bPath : {true, false})
	{
		Feed Orbit;
		Orbit.Now.bHasPath = bPath;
		Orbit.Now.Goal = {};
		double Angle = 0;
		double Found = -1;
		for (int I = 0; I < 900 && Found < 0; ++I)
		{
			Angle += 3.0 / 30;
			Orbit.Now.Desired = Orbit.Now.Feet.Unit2() * -300;
			const Vec Next{90 * std::cos(Angle), 90 * std::sin(Angle), 0};
			const Motion State = Orbit.Go(1 / 30.0, I == 0 ? Vec{} : (Next - Orbit.Now.Feet) * 30);
			if (I == 0) { Orbit.Now.Feet = Next; }
			if (State >= Motion::Stuck)
			{
				EXPECT_EQ(int(State), int(Motion::Orbiting));
				Found = Orbit.Now.Time;
			}
		}
		EXPECT(Found > 1 && Found < 8);
	}
	Feed Shake;
	Shake.Front.bWorld = true;
	double Found = -1;
	for (int I = 0; I < 300 && Found < 0; ++I)
	{
		if (Shake.Go(1 / 30.0, {0, I % 4 < 2 ? 200.0 : -200.0, 0}) >= Motion::Stuck) { Found = Shake.Now.Time; }
	}
	EXPECT(Found > 0.9 && Found < 2);
	EXPECT_EQ(int(Shake.Watch.GetMotion()), int(Motion::Jittering));

	// Back and forth, and each time a little further round. That is not a circle.
	Feed Rattle;
	Rattle.Front.bWorld = true;
	Found = -1;
	for (int I = 0; I < 300 && Found < 0; ++I)
	{
		const double Way = I / 3 * 2.9;
		if (Rattle.Go(1 / 30.0, Vec{std::cos(Way), std::sin(Way), 0} * 200) >= Motion::Stuck) { Found = Rattle.Now.Time; }
	}
	EXPECT(Found > 0.9 && Found < 2);
	EXPECT_EQ(int(Rattle.Watch.GetMotion()), int(Motion::Jittering));
}

TEST(AQueueIsFineUntilItCannotMove)
{
	const auto Behind = [](int Depth, bool bParked, bool bFirst, double Limit)
	{
		Feed F;
		F.Front = {true, false, false, true, bParked, bFirst, Depth};
		const double Time = F.UntilTrouble(Limit, 1 / 30.0, {});
		EXPECT_EQ(int(F.Watch.GetMotion()), int(Time < 0 ? Motion::Queued : Motion::Jammed));
		EXPECT_EQ(F.Watch.QueueDepth(), Depth + 1);
		return Time;
	};
	EXPECT_EQ(Behind(0, false, false, 120), -1.0);
	EXPECT_EQ(Behind(20, false, false, 120), -1.0);
	EXPECT(Behind(200, false, false, 10) > 0.9);	// Only characters that wait in a circle count that far.
	EXPECT(Behind(0, true, false, 20) > 4.9);		// Behind someone who stands there for good.
	EXPECT(Behind(3, false, true, 20) > 0.9);		// All the others have a longer way to go.

	// Four that wait for each other in a circle find out that they do.
	Detector Ring[4];
	Sample S;
	S.Desired = {300, 0, 0};
	double Found = -1;
	for (int I = 0; I < 3000 && Found < 0; ++I)
	{
		S.Time += 1 / 30.0;
		for (int K = 0; K < 4; ++K)
		{
			const Contact Touch{true, false, false, true, false, false, Ring[(K + 1) % 4].QueueDepth()};
			if (Ring[K].Update(S, Ring[K].WantsContact() ? Touch : Contact{}) == Motion::Jammed) { Found = S.Time; }
		}
	}
	EXPECT(Found > 0.9 && Found < 5);
}

TEST(ShortGapsInTheRequestHideNothing)
{
	// Many behaviour trees ask again every few moments, with a frame of nothing in between.
	Feed F;
	F.Front.bWorld = true;
	double Found = -1;
	for (int I = 0; I < 300 && Found < 0; ++I)
	{
		F.Now.Desired = {I % 10 < 2 ? 0.0 : 300.0, 0, 0};
		if (F.Go(1 / 30.0, {}) >= Motion::Stuck) { Found = F.Now.Time; }
	}
	EXPECT(Found > 0.9 && Found < 2);

	// But an attack every second is not a stuck character.
	Feed G;
	G.Front.bWorld = true;
	for (int I = 0; I < 900; ++I)
	{
		G.Now.Desired = {I % 30 < 14 ? 300.0 : 0.0, 0, 0};
		EXPECT(G.Go(1 / 30.0, {}) < Motion::Stuck);
	}
}

TEST(AppearingSomewhereElseStartsAgain)
{
	Feed F;
	F.Front.bWorld = true;
	for (int I = 0; I < 400; ++I)
	{
		if (I % 24 == 0) { F.Now.Feet = F.Now.Feet + Vec{1500, 0, 0}; }
		EXPECT(F.Go(1 / 30.0, {}) < Motion::Stuck);
	}
}

TEST(SenselessInputIsHarmless)
{
	const double Bad[] = {std::nan(""), HUGE_VAL, -HUGE_VAL, 1e300, -1e12, 0, 1e-300, 1};
	Random R(5);
	const auto Any = [&] { return Bad[R.Below(8)]; };
	Detector Watch;
	for (int I = 0; I < 200000; ++I)
	{
		Sample S;
		S.Time = R.Below(3) ? I / 30.0 : Any();
		if (R.Below(3) == 0) { S.Feet = {Any(), Any(), Any()}; }
		if (R.Below(3) == 0) { S.Goal = {Any(), Any(), Any()}; }
		if (R.Below(3) == 0) { S.Carried = {Any(), 0, Any()}; }
		S.Desired = R.Below(2) ? Vec{300, 0, 0} : Vec{Any(), Any(), Any()};
		S.Remaining = Any();
		S.bGrounded = R.Below(4) != 0;
		S.bHasGoal = R.Below(2);
		S.bHasPath = R.Below(2);
		const int State = static_cast<int>(Watch.Update(S, {R.Below(2) == 0, true, false, R.Below(2) == 0, false, false, R.Below(2) ? -5 : 2147483647}));
		EXPECT(State >= 0 && State <= static_cast<int>(Motion::Jammed));
	}
	// Afterwards it works as before.
	Feed F;
	F.Watch = Watch;
	F.Now.Time = 1e7;
	F.Front.bWorld = true;
	const double Time = F.UntilTrouble(10, 1 / 30.0, {});
	EXPECT(Time > 0.9 && Time < 2);

	Settings Wild;
	Wild.ConfirmTime = std::nan("");
	Wild.KnownPlaceConfirmTime = -5;
	Wild.MaxLocalWalk = 1e30;
	Wild.MaxQueueDepth = -1;
	const Settings Good = Wild.Sanitized();
	EXPECT_EQ(Good.ConfirmTime, 1.0);
	EXPECT(Good.KnownPlaceConfirmTime > 0 && Good.MaxLocalWalk <= 1500 && Good.MaxQueueDepth > 0);
}
