// The places where the real problem happens. Every builder varies with the seed.
#pragma once

#include "Sim.h"

namespace sim
{
/** Sanitizers make everything ten times slower, and look for other mistakes than wrong behaviour. */
#if defined(__SANITIZE_ADDRESS__)
constexpr int Thinning = 2;
#else
constexpr int Thinning = 1;
#endif

struct Trial
{
	Crowd World;
	double Seconds = 40;
};
using Builder = void (*)(Trial&, Random&, bool bHelped);

/** Clutter with gaps that only the thinner body the navmesh was built for fits through. */
inline void Clutter(Trial& T, Random& R, bool bHelped)
{
	Level& M = T.World.Map;
	const Vec From{-520, R.In(-250, 250), 0}, To{520, R.In(-250, 250), 0};
	std::vector<Vec> Route;
	do
	{
		M = {};
		M.Fence();
		for (int I = 0; I < 16; ++I)
		{
			M.Add(R.In(-400, 400), R.In(-380, 380), R.In(10, 90), R.In(10, 60), 300, R.In(0, 3.14));
		}
		M.Nav.Radius = 40;
		M.BuildNav();
	}
	while (!M.FindRoute(From, To, Route)); // The real body can get there.
	M.Nav.Radius = 14;
	M.BuildNav();
	T.World.Add(From, To, bHelped);
	T.Seconds = 60;
}

/** A railing that the navmesh does not know, open at its ends. */
inline void Railing(Trial& T, Random& R, bool bHelped)
{
	Level& M = T.World.Map;
	M.Fence();
	const double Half = R.In(100, 260), Y = R.In(-120, 120);
	Box& Rail = M.Add(R.In(-100, 100), Y, 5, Half, R.In(80, 105), R.In(-0.6, 0.6));
	Rail.bNav = false;
	Rail.Name = "Railing";
	M.BuildNav();
	T.World.Add({-450, Y + R.In(-60, 60), 0}, {450, Y + R.In(-60, 60), 0}, bHelped);
}

/** A low wall from side to side that the navmesh does not know. */
inline void LowWall(Trial& T, Random& R, bool bHelped)
{
	Level& M = T.World.Map;
	M.Fence();
	Box& Wall = M.Add(R.In(-100, 100), 0, R.In(5, 25), 500, R.In(55, 102), R.In(-0.3, 0.3));
	Wall.bNav = false;
	Wall.Name = "LowWall";
	M.BuildNav();
	T.World.Add({-450, R.In(-300, 300), 0}, {450, R.In(-300, 300), 0}, bHelped);
}

/** Steps up to a platform with a railing along both sides; the path cuts through the railing. */
inline void AddStairs(Level& M, double Rise, int Steps, double Half, double RailTop)
{
	for (int I = 0; I < Steps; ++I)
	{
		M.Add(15 + 30 * I, 0, 15, Half, Rise * (I + 1));
	}
	const double Length = 15.0 * Steps, Top = Rise * Steps;
	M.Add(30 * Steps + 200, 0, 200, 400, Top);
	for (const double Side : {-1.0, 1.0})
	{
		for (int I = 0; I < Steps; I += 2)
		{
			Box& Rail = M.Add(30 + 30 * I, Side * (Half + 5), 30, 5, Rise * (I + 1) + RailTop);
			Rail.bNav = false;
			Rail.Name = "StairRailing";
		}
		// The space beside the stairs is closed to paths further up, as it is under real stairs.
		M.Add(Length + 60, Side * (Half + 70), Length - 60, 50, 400);
	}
}
inline void Stairs(Trial& T, Random& R, bool bHelped)
{
	Level& M = T.World.Map;
	M.Nav.Radius = R.In(10, 30);
	M.MaxX = 900;
	M.Fence();
	AddStairs(M, R.In(16, 19), 10, R.In(60, 110), 95);
	M.BuildNav();
	const double Side = R.Below(2) ? 1 : -1;
	T.World.Add({R.In(-350, -20), Side * R.In(180, 350), 0}, {600, R.In(-200, 200), 180}, bHelped);
}

/** The same way down, from the platform to a place beside the stairs. */
inline void StairsDown(Trial& T, Random& R, bool bHelped)
{
	Stairs(T, R, bHelped);
	Walker& W = T.World.Walkers[0];
	W.Feet = {R.In(400, 600), R.In(-200, 200), T.World.Map.Boxes[13].Top + Crowd::Hover};
	W.Goal = W.Spawn;
}

/** A building that is open towards the character. The navmesh is right, and the goal is behind it. */
inline void Building(Trial& T, Random& R, bool bHelped)
{
	Level& M = T.World.Map;
	M.MinX = M.MinY = -1000;
	M.MaxX = M.MaxY = 1000;
	M.Fence();
	const double Half = R.In(300, 600), Deep = R.In(200, 400);
	M.Add(100, 0, 20, Half, 300);
	for (const double Side : {-1.0, 1.0}) { M.Add(100 - Deep, Side * Half, Deep, 20, 300); }
	M.Nav.Radius = 40;
	M.BuildNav();
	T.World.Add({-900, R.In(-200, 200), 0}, {700, R.In(-200, 200), 0}, bHelped);
	T.Seconds = 60;
}

/** The navmesh allows a higher step than the character can take. */
inline void HighStep(Trial& T, Random& R, bool bHelped)
{
	Level& M = T.World.Map;
	M.Nav.Step = 70;
	M.Fence();
	M.Add(350, 0, 250, 450, R.In(47, 64));
	M.BuildNav();
	T.World.Add({-450, R.In(-300, 300), 0}, {450, R.In(-300, 300), 60}, bHelped);
}

/** The path leads through a gap that the body does not fit in; there is another way far to the side. */
inline void WrongGap(Trial& T, Random& R, bool bHelped)
{
	Level& M = T.World.Map;
	M.Nav.Radius = 12;
	M.MinY = -300;
	M.MaxY = 1100;
	M.Fence();
	const double Gap = R.In(22, 30), Door = R.In(700, 900);
	M.Add(0, 0.5 * (-340 - Gap), 15, 0.5 * (340 - Gap), 300);
	M.Add(0, 0.5 * (Gap + Door - 70), 15, 0.5 * (Door - 70 - Gap), 300);
	M.Add(0, 0.5 * (Door + 70 + 1140), 15, 0.5 * (1140 - Door - 70), 300);
	M.BuildNav();
	T.World.Add({-450, R.In(-200, 200), 0}, {450, R.In(-200, 200), 0}, bHelped);
	T.Seconds = 60;
}

/** Many at once: a door, with a low barrier behind it that paths ignore. */
inline void CrowdDoor(Trial& T, Random& R, bool bHelped)
{
	Level& M = T.World.Map;
	M.Nav.Radius = 20;
	M.Fence();
	const double Half = R.In(55, 75);
	M.Add(0, 0.5 * (-440 - Half), 15, 0.5 * (440 - Half), 300);
	M.Add(0, 0.5 * (440 + Half), 15, 0.5 * (440 - Half), 300);
	Box& Barrier = M.Add(220, R.In(-40, 40), 6, R.In(100, 160), 90);
	Barrier.bNav = false;
	Barrier.Name = "Barrier";
	M.BuildNav();
	for (int I = 0; I < 30; ++I)
	{
		T.World.Add({-540 + 75.0 * (I % 6), -300 + 120.0 * (I / 6) + R.In(-15, 15), 0}, {520, R.In(-60, 60), 0}, bHelped).Acceptance = 70;
	}
	T.Seconds = 60;
}
}
