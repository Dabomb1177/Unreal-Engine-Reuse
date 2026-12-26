// What real maps and real players do to a horde.
#include "Core/HordeNavSurface.h"
#include "Sim.h"

namespace
{
void RunFor(Sim& S, double Seconds)
{
	const double End = S.Now + Seconds;
	while (S.Now < End)
	{
		S.Tick();
	}
}
int Count(const Sim& S, AgentState State)
{
	return int(std::count_if(S.Walkers.begin(), S.Walkers.end(), [&](const Sim::Walker& W) { return W.Handle && S.H.State(W.Handle) == State; }));
}
/** The level is what bodies run into, the surface what the horde knows. */
void UseSurface(Sim& S, std::unique_ptr<Graph> Map)
{
	S.H.SetGraph(nullptr);
	S.H.SetGraph(std::move(Map));
}
Polygon Quad(float X0, float Y0, float X1, float Y1, std::vector<std::int32_t> Neighbors, float Z = 0)
{
	return {{{X0, Y0, Z}, {X1, Y0, Z}, {X1, Y1, Z}, {X0, Y1, Z}}, std::move(Neighbors)};
}

/** Two rooms and a door frame 20 cm deep. The surface keeps exactly 35 cm away from everything. */
Sim Doorway(float Width, int Crowd, std::uint32_t Seed, float Radius = 35)
{
	constexpr float Inset = 35;
	const float Low = 500 - Width / 2, High = 500 + Width / 2;
	Level L;
	L.Room(0, 0, 2400, 1000);
	L.WallY(0, 1000, 1190, {{Low, High}});
	L.WallY(0, 1000, 1210, {{Low, High}});
	L.Wall(1190, Low, 1210, Low);
	L.Wall(1190, High, 1210, High);
	Sim S(L);
	GraphConfig Config;
	Config.Inset = Inset;
	const std::vector<Polygon> Polygons{Quad(Inset, Inset, 1190 - Inset, 1000 - Inset, {1}),
		Quad(1190 - Inset, Low + Inset, 1210 + Inset, High - Inset, {2}), Quad(1210 + Inset, Inset, 2400 - Inset, 1000 - Inset, {})};
	UseSurface(S, Graph::Build(Polygons, Config));
	S.bRemoveArrived = true;
	S.AddPlayer({2100, 500, 0});
	Dice D(Seed);
	for (int I = 0; I < Crowd; ++I)
	{
		S.AddWalker({D.Real(50, 1050), D.Real(50, 950), 0}, Radius, D.Real(250, 350));
	}
	return S;
}
}

/** Door frames in real maps are 80 to 120 cm wide, zombies 70. They have to go one by one, but without pausing. */
TEST(NarrowDoorsKeepFlowing)
{
	for (const float Width : Slow ? std::vector<float>{90, 110} : std::vector<float>{80, 90, 100, 110, 120})
	{
		constexpr int Crowd = 40;
		const int Seeds = Slow ? 1 : 9;
		double Rate = 0, Lull = 0;
		for (int Seed = 1; Seed <= Seeds; ++Seed)
		{
			Sim S = Doorway(Width, Crowd, std::uint32_t(Seed * 17));
			S.Step = Seed % 3 == 0 ? 1.f / 15 : Seed % 3 == 1 ? 1.f / 30 : 1.f / 60;
			EXPECT(S.Run(60));
			Rate += Crowd / S.Now / Seeds;
			Lull = std::max(Lull, S.Lull);
		}
		std::printf("     %.0f cm: %.2f a second, longest pause %.1f s\n", Width, Rate, Lull);
		EXPECT(Rate > (Width < 85 ? 1.5 : 1.95));
		EXPECT(Lull < (Width < 85 ? 6 : 2.5));
	}
}

/** Unreal's template character is 84 cm wide and its navigation mesh made for 70. The surface left in a door of 90 to 100 cm looks too narrow for it, but is not. */
TEST(SlightlyWideAgentsUseEveryDoor)
{
	Sim S = Doorway(90, 10, 5, 42);
	EXPECT(S.Run(30));
	S.Print("84 cm wide through 90 cm");
	Sim Boss = Doorway(150, 1, 5, 85);
	RunFor(Boss, 2);
	EXPECT(Boss.H.State(Boss.Walkers[0].Handle) == AgentState::NoRoute);
}

/** A door that was closed when the navigation mesh was built, and opened later. */
TEST(CrowdsCrossBridgedDoors)
{
	const auto Opened = [](float Width)
	{
		Level Closed;
		Closed.Room(0, 0, 2400, 1000);
		Closed.Wall(1190, 0, 1190, 1000);
		Closed.Wall(1210, 0, 1210, 1000);
		Level Open = Doorway(Width, 0, 1).L;
		Sim S(Open);
		UseSurface(S, MakeGraph(Closed));
		return S;
	};
	for (const float Width : Slow ? std::vector<float>{90} : std::vector<float>{90, 120, 200})
	{
		Sim S = Opened(Width);
		S.bRemoveArrived = true;
		S.AddPlayer({2100, 500, 0});
		Dice D(3);
		for (int I = 0; I < 40; ++I)
		{
			S.AddWalker({D.Real(50, 1050), D.Real(50, 950), 0}, 35, D.Real(250, 350));
		}
		// The box of the door need not stand exactly on the floor.
		const Id Door = S.H.AddGate({{1200, 500 - Width / 2, -40}, {1200, 500 + Width / 2, -40}, 220, true, 0});
		EXPECT(S.H.IsGateConnected(Door));
		EXPECT(S.Run(60));
		S.Print(Width < 100 ? "door of 90 cm" : Width < 150 ? "door of 120 cm" : "door of 200 cm");
		EXPECT(S.Now < 28);
		EXPECT(S.Lull < 3);
		S.ExpectCleanWalls();
	}

	// Both ways at once, and shut while somebody is in it.
	Sim S = Opened(100);
	EXPECT(S.H.AddGate({{1200, 450, 0}, {1200, 550, 0}, 220, true, 0}));
	S.AddPlayer({2100, 500, 0});
	S.AddPlayer({300, 500, 0});
	S.AddCrowd(10, 700, 100, 1000, 900, 0, 150);
	S.AddCrowd(10, 1400, 100, 1700, 900, 0, 150);
	for (int I = 0; I < 20; ++I)
	{
		S.H.AssignGoal(S.Walkers[I].Handle, S.Players[I < 10 ? 0 : 1]);
	}
	const auto Across = [&]
	{
		int Number = 0;
		for (int I = 0; I < 20; ++I)
		{
			Number += (S.Walkers[I].P.X > 1300) == (I < 10);
		}
		return Number;
	};
	while (S.Now < 40 && Across() < 20)
	{
		S.Tick();
	}
	std::printf("     both ways: %d of 20 across after %.1f s\n", Across(), S.Now);
	EXPECT_EQ(Across(), 20);
	EXPECT(S.Now < 22);

	Sim T = Opened(100);
	const Id Trap = T.H.AddGate({{1200, 450, 0}, {1200, 550, 0}, 220, true, 0});
	T.AddPlayer({2100, 500, 0});
	T.AddWalker({900, 500, 0});
	while (T.Now < 10 && T.Walkers[0].P.X < 1160)
	{
		T.Tick();
	}
	EXPECT(T.H.UpdateGate(Trap, false));
	T.L.Wall(1200, 450, 1200, 550);
	RunFor(T, 2);
	EXPECT(T.Walkers[0].P.X < 1165);
	EXPECT(T.H.Velocity(T.Walkers[0].Handle).Length() < 20);
	T.H.UpdateGate(Trap, true);
	T.L.Walls.pop_back();
	EXPECT(T.Run(10));
}

namespace
{
/** A yard with a crate or a shed in the middle: walls to run into, and surface on top if that is large enough. */
Level Yard(float Half, float Height, bool bTop)
{
	Level L;
	L.Room(0, 0, 3000, 2000);
	for (const auto& [A, B] : {std::pair(Vec2{1, 1}, Vec2{1, -1}), std::pair(Vec2{1, -1}, Vec2{-1, -1}), std::pair(Vec2{-1, -1}, Vec2{-1, 1}), std::pair(Vec2{-1, 1}, Vec2{1, 1})})
	{
		// Ends below the top, or nobody could stand up there near the edge.
		L.Wall(1500 + A.X * Half, 1000 + A.Y * Half, 1500 + B.X * Half, 1000 + B.Y * Half, 0, Height);
	}
	if (bTop)
	{
		L.Flat(1500 - Half, 1000 - Half, 1500 + Half, 1000 + Half, Height);
	}
	return L;
}
}

/** Standing on something is the oldest way to cheat a horde. It must come as near as it can, attack who it reaches, and say so when it does not. */
TEST(NobodyIsSafeOnACrate)
{
	struct Case
	{
		const char* Name;
		float Half, Height;
		bool bTop, bReach;
	};
	for (const Case& C : {Case{"low crate without navigation mesh on it", 40, 90, false, true}, {"low crate with", 80, 90, true, true},
		{"container, player at its edge", 130, 250, true, false}, {"container without navigation mesh on it", 130, 250, false, false}})
	{
		Sim S(Yard(C.Half, C.Height, C.bTop));
		S.AddPlayer({1500 + std::max(0.f, C.Half - 40), 1000, C.Height});
		S.AddCrowd(12, 100, 100, 1000, 300);
		RunFor(S, 14);
		int Close = 0;
		for (const Sim::Walker& W : S.Walkers)
		{
			Close += (W.P.Flat() - S.PlayerAt[0].Flat()).Length() < 350 + C.Half;
		}
		std::printf("     %s: %d of 12 below, %d in reach, %d out of reach\n", C.Name, Close, Count(S, AgentState::InReach), Count(S, AgentState::OutOfReach));
		EXPECT(Close >= 11);
		EXPECT_EQ(Count(S, AgentState::NoRoute), 0);
		EXPECT(C.bReach ? Count(S, AgentState::InReach) >= (C.bTop ? 2 : 6) : Count(S, AgentState::InReach) == 0);
		EXPECT(C.bReach || Count(S, AgentState::OutOfReach) >= 2);
		EXPECT(C.bReach ? S.H.SafeFor(S.Players[0]) == 0 : S.H.SafeFor(S.Players[0]) > 4 && S.H.SafeFor(S.Players[0]) < 14);

		// Down again, everybody can get there.
		S.PlayerAt[0] = {2600, 400, 0};
		RunFor(S, 10);
		EXPECT(Count(S, AgentState::InReach) >= 5);
		EXPECT_EQ(Count(S, AgentState::OutOfReach), 0);
		EXPECT(S.H.SafeFor(S.Players[0]) == 0);
	}
	EXPECT(Horde().SafeFor(5) == 0);
}

/** The far side of something large, such as a staircase whose railing the player stands on, is not next to the player. Everybody walks round it. */
TEST(NobodyWaitsBehindSomethingLarge)
{
	for (const float Height : {120.f, 300.f})
	{
		// Two containers side by side, with a corner between them.
		Level L;
		L.Box(0, 0, 3000, 2000);
		L.Flat(0, 0, 3000, 925);
		L.Flat(0, 925, 1050, 1075);
		L.Flat(1600, 925, 3000, 1075);
		L.Flat(0, 1075, 1050, 1300);
		L.Flat(1300, 1075, 3000, 1300);
		L.Flat(0, 1300, 3000, 2000);
		L.Box(1050, 925, 1600, 1075);
		L.Box(1050, 1075, 1300, 1300);
		for (Level::Solid& W : L.Walls)
		{
			W.High = Height;
		}
		Sim S(L);
		S.AddPlayer({1110, 1000, Height});
		for (const Vec3 P : {Vec3{1336, 1111, 0}, Vec3{1450, 1130, 0}, Vec3{1380, 1250, 0}, Vec3{1680, 1000, 0}, Vec3{1500, 860, 0}})
		{
			S.AddWalker(P);
		}
		RunFor(S, 12);
		for (const Sim::Walker& W : S.Walkers)
		{
			EXPECT((W.P.Flat() - S.PlayerAt[0].Flat()).Length() < 330 && (W.P.Y < 1000 || W.P.X < 1050));
		}
		EXPECT(Count(S, Height < 150 ? AgentState::InReach : AgentState::OutOfReach) >= 1);
	}
}

/** Cars are 180 cm wide and trucks 250. In the middle of the roof is where players stand. */
TEST(NobodyIsSafeOnACar)
{
	struct Case
	{
		float Width, Height;
		int Least;
	};
	for (const Case& C : {Case{150, 140, 2}, {180, 140, 2}, {200, 140, 0}, {220, 140, 0}, {250, 140, 0}, {300, 140, 0}, {180, 250, 0}, {250, 250, 0}})
	{
		Level L;
		const float X0 = 1200, X1 = 1650, Y0 = 1000 - C.Width / 2, Y1 = 1000 + C.Width / 2;
		L.Box(0, 0, 3000, 2000);
		L.Flat(0, 0, 3000, Y0);
		L.Flat(0, Y0, X0, Y1);
		L.Flat(X1, Y0, 3000, Y1);
		L.Flat(0, Y1, 3000, 2000);
		L.Box(X0, Y0, X1, Y1);
		for (Level::Solid& W : L.Walls)
		{
			W.High = C.Height;
		}
		Sim S(L);
		S.AddPlayer({1425, 1000, C.Height});
		S.AddCrowd(12, 100, 100, 1000, 300);
		RunFor(S, 14);
		const int In = Count(S, AgentState::InReach), Below = Count(S, AgentState::OutOfReach);
		std::printf("     %.0f wide, %.0f high: %d in reach, %d out of reach, safe for %.1f s\n", C.Width, C.Height, In, Below, S.H.SafeFor(S.Players[0]));
		// Either they attack, or the game is told that nobody can.
		EXPECT(C.Least > 0 ? In >= C.Least : In > 0 || S.H.SafeFor(S.Players[0]) > 3);
		EXPECT(C.Height < 150 || In == 0);
	}
}

/** With real stairs to the top nobody waits below, though that is much nearer. */
TEST(StairsBeatWaitingBelow)
{
	Level L;
	L.Box(0, 0, 3000, 2000);
	L.Flat(0, 0, 3000, 600);
	L.Flat(0, 600, 1000, 1000);
	L.Flat(1600, 600, 3000, 800);
	L.Flat(2400, 800, 3000, 1000);
	L.Flat(0, 1000, 3000, 2000);
	L.Flat(1000, 600, 1600, 1000, 300);
	L.RampX(1600, 800, 2400, 1000, 300, 0);
	for (const float Y : {800.f, 1000.f})
	{
		L.Wall(1600, Y, 2400, Y, 0, 290);
	}
	L.Wall(1600, 600, 1600, 800, 0, 290);
	L.Wall(1000, 600, 1600, 600, 0, 290);
	L.Wall(1000, 1000, 1600, 1000, 0, 290);
	L.Wall(1000, 600, 1000, 1000, 0, 290);
	Sim S(L);
	S.AddPlayer({1300, 800, 300});
	S.AddCrowd(6, 200, 700, 400, 900);
	RunFor(S, 0.5);
	EXPECT_EQ(Count(S, AgentState::Travelling), 6);
	EXPECT(S.Run(25));
	EXPECT_EQ(Count(S, AgentState::OutOfReach), 0);
	S.Print("platform with stairs");
}

/** Balanced on the railing of a staircase, the steps are next to the player and the floor is far below. */
TEST(NobodyIsSafeOnARailing)
{
	for (const float X : {1700.f, 1900.f, 2100.f, 2250.f})
	{
		for (const float Y : {795.f, 1005.f})
		{
			Level L;
			L.Box(0, 0, 3000, 2000);
			L.Flat(0, 0, 3000, 800);
			L.Flat(0, 800, 1000, 1000);
			L.Flat(2400, 800, 3000, 1000);
			L.Flat(0, 1000, 3000, 2000);
			L.Flat(1000, 800, 1600, 1000, 300);
			L.RampX(1600, 800, 2400, 1000, 300, 0);
			for (const float Side : {800.f, 1000.f})
			{
				L.Wall(1000, Side, 2400, Side, 0, 290);
			}
			L.Wall(1000, 800, 1000, 1000, 0, 290);
			Sim S(L);
			S.AddPlayer({X, Y, 300 * (2400 - X) / 800 + 95});
			S.AddCrowd(6, 200, 300, 800, 700);
			RunFor(S, 14);
			EXPECT(Count(S, AgentState::InReach) >= 2);
			EXPECT_EQ(Count(S, AgentState::OutOfReach), 0);
		}
	}
}

TEST(JumpingChangesNothing)
{
	Sim S(Yard(40, 90, false));
	S.AddPlayer({700, 500, 0});
	S.AddCrowd(8, 100, 100, 500, 300);
	RunFor(S, 8);
	const int Before = Count(S, AgentState::InReach);
	EXPECT(Before >= 5);
	int Least = Before;
	for (int I = 0; I < 90; ++I)
	{
		const float T = std::fmod(float(I) / 30, 1.4f);
		S.PlayerAt[0].Z = 700 * T - 490 * T * T; // Unreal's template character jumps 250 cm high.
		S.Tick();
		Least = std::min(Least, Count(S, AgentState::InReach));
	}
	EXPECT(Least >= Before - 1);
	// On the roof of something the horde does not know at all, that is another matter.
	S.PlayerAt[0].Z = 230;
	RunFor(S, 3);
	EXPECT_EQ(Count(S, AgentState::InReach), 0);
	EXPECT(Count(S, AgentState::OutOfReach) >= 5);
}

/** On ground without navigation mesh, or before one was ever near. */
TEST(PlayersOffTheMeshAreStillHunted)
{
	Level L;
	L.Room(0, 0, 2000, 1000);
	Sim S(L);
	S.L.Walls.clear(); // Nothing is there: the mesh just ends.
	S.AddPlayer({3500, 500, 0});
	S.AddCrowd(6, 100, 300, 400, 500);
	RunFor(S, 10);
	EXPECT_EQ(Count(S, AgentState::InReach), 0);
	EXPECT(Count(S, AgentState::OutOfReach) >= 1);
	for (const Sim::Walker& W : S.Walkers)
	{
		EXPECT(W.P.X > 1500);
	}
	S.PlayerAt[0].X = 2010; // one step outside
	RunFor(S, 2);
	EXPECT(Count(S, AgentState::InReach) >= 2);
}

TEST(PlayersAreNeverWalkedInto)
{
	Sim S(Yard(40, 90, false));
	S.bBodies = false; // The horde alone has to keep them off.
	S.Acceleration = 0;
	S.AddPlayer({900, 500, 0});
	S.AddCrowd(30, 60, 60, 900, 260);
	RunFor(S, 12);
	std::printf("     least distance to the player beyond both radii %.1f cm\n", S.LeastToPlayer);
	EXPECT(S.LeastToPlayer > 0);
	EXPECT(Count(S, AgentState::InReach) >= 6);

	// Nor is one who stands in the way to somebody else, downed or not.
	Level L;
	L.Room(0, 0, 2600, 500);
	Sim T(L);
	T.bBodies = false;
	T.Acceleration = 0;
	T.AddPlayer({2400, 250, 0});
	T.AddPlayer({1300, 250, 0});
	T.H.SetGoal(T.Players[1], false, 0);
	T.AddCrowd(12, 100, 150, 500, 350, 0, 100);
	RunFor(T, 12);
	std::printf("     to one in the way %.1f cm\n", T.LeastToPlayer);
	EXPECT(T.LeastToPlayer > 0);
	EXPECT(Count(T, AgentState::InReach) >= 3);
}

/** Whoever goes down in a doorway must not be a cork in it. */
TEST(DownedPlayersDoNotHoldUpTheHorde)
{
	Level L;
	L.Room(0, 0, 2400, 1000);
	L.WallY(0, 1000, 1200, {{445, 555}});
	Sim S(L);
	S.AddPlayer({2100, 500, 0});
	S.AddPlayer({1200, 520, 0});
	S.H.SetGoal(S.Players[1], false, 0);
	S.AddCrowd(12, 300, 300, 700, 700);
	const auto Through = [&] { return std::count_if(S.Walkers.begin(), S.Walkers.end(), [](const Sim::Walker& W) { return W.P.X > 1240; }); };
	RunFor(S, 6);
	EXPECT_EQ(Through(), 0); // Solid, nobody gets past.
	EXPECT(S.H.SetSolid(S.Players[1], false));
	EXPECT(!S.H.SetSolid(0, false));
	S.bBodies = false;
	RunFor(S, 9);
	EXPECT_EQ(Through(), 12);
}

namespace
{
struct WindowRoom
{
	Sim S;
	Id Handle = 0;

	/** Outside to the left. Behind the window is a room, or only a niche. */
	explicit WindowRoom(bool bNiche) : S([&]
	{
		Level L;
		L.Room(0, 0, 2000, 1000);
		L.Wall(1000, 0, 1000, 1000);
		if (bNiche)
		{
			L.Wall(1000, 400, 1160, 400);
			L.Wall(1160, 400, 1160, 600);
			L.Wall(1160, 600, 1000, 600);
		}
		return L;
	}())
	{
		Crossing Way;
		Way.From = {940, 500, 0};
		Way.To = {1060, 500, 0};
		Way.Kind = LinkKind::Window;
		Handle = S.H.AddCrossing(Way);
	}
};
}

/** A player who stands right behind the window, before the crossing or in the middle of it. */
TEST(NobodyLandsOnAPlayer)
{
	{
		WindowRoom R(false);
		EXPECT(R.S.H.IsCrossingConnected(R.Handle));
		R.S.AddPlayer({1065, 505, 0});
		R.S.AddCrowd(4, 300, 400, 700, 500);
		int Overlaps = 0;
		for (int I = 0; I < 450; ++I)
		{
			R.S.Tick();
			for (const Sim::Walker& W : R.S.Walkers)
			{
				Overlaps += W.Flight <= 0 && W.P.X > 1000 && R.S.H.Overlaps(W.Handle) && (W.P.Flat() - R.S.PlayerAt[0].Flat()).Length() < 69;
			}
		}
		EXPECT_EQ(Overlaps, 0);
		EXPECT_EQ(R.S.Crossed, 4);
		EXPECT(Count(R.S, AgentState::InReach) >= 2);
	}
	{
		WindowRoom R(false);
		R.S.AddPlayer({1800, 500, 0});
		R.S.AddWalker({900, 500, 0});
		while (R.S.Now < 5 && R.S.Walkers[0].Flight <= 0)
		{
			R.S.Tick();
		}
		const Id Agent = R.S.Walkers[0].Handle;
		EXPECT(R.S.H.State(Agent) == AgentState::Crossing);
		EXPECT((R.S.H.Landing(Agent).Flat() - Vec2{1060, 500}).Length() < 1);
		R.S.PlayerAt[0] = {1060, 510, 0};
		R.S.Tick();
		EXPECT((R.S.H.Landing(Agent).Flat() - Vec2{1060, 510}).Length() > 70);
		EXPECT(R.S.H.Landing(Agent).X > 1030);
	}
	{
		// Nowhere else to land. Then the player is attacked through the window.
		WindowRoom R(true);
		R.S.AddPlayer({1065, 500, 0});
		R.S.AddCrowd(3, 300, 400, 500, 400);
		RunFor(R.S, 6);
		EXPECT_EQ(R.S.Crossed, 0);
		EXPECT_EQ(Count(R.S, AgentState::InReach), 1);
	}
}

/** Others who stay behind the window delay a crossing, but not for ever: two could be waiting for each other. */
TEST(WindowsDoNotDeadlock)
{
	Level L;
	L.Room(0, 0, 2000, 1000);
	L.Wall(1000, 0, 1000, 1000);
	L.Wall(1000, 445, 1600, 445);
	L.Wall(1000, 555, 1600, 555);
	Sim S(L);
	Crossing Way;
	Way.From = {940, 500, 0};
	Way.To = {1060, 500, 0};
	EXPECT(S.H.AddCrossing(Way));
	S.AddPlayer({1800, 500, 0});
	for (const float X : {1060.f, 1135.f, 1210.f})
	{
		S.AddWalker({X, 500, 0});
		S.H.HoldAgent(S.Walkers.back().Handle, true);
	}
	S.AddWalker({930, 500, 0});
	RunFor(S, 1.5);
	EXPECT_EQ(S.Crossed, 0);
	RunFor(S, 3);
	EXPECT_EQ(S.Crossed, 1);
	EXPECT(S.H.Overlaps(S.Walkers[3].Handle));
	EXPECT(!S.H.Overlaps(0));

	Sim P(L);
	P.AddPlayer({500, 500, 0});
	P.AddWalker({560, 500, 0});
	P.AddWalker({700, 500, 0});
	P.Tick();
	EXPECT(P.H.Overlaps(P.Walkers[0].Handle));
	EXPECT(!P.H.Overlaps(P.Walkers[1].Handle));
	P.H.MoveGoal(P.Players[0], {500, 500, 200}); // above it
	EXPECT(!P.H.Overlaps(P.Walkers[0].Handle));
}

/** Tick rates of distant characters are lowered. They then move in larger steps, 5 to 10 times a second. */
TEST(AgentsThatMoveSeldomGetThereToo)
{
	for (const float Interval : {0.05f, 0.1f, 0.2f})
	{
		Sim S = Doorway(120, 0, 1);
		S.Interval = Interval;
		Dice D(4);
		for (int I = 0; I < 30; ++I)
		{
			S.AddWalker({D.Real(50, 1050), D.Real(50, 950), 0}, 35, D.Real(250, 350));
		}
		EXPECT(S.Run(45));
		S.Print(Interval < 0.07f ? "20 moves a second" : Interval < 0.15f ? "10 moves a second" : "5 moves a second");
		EXPECT(S.Scrapes <= 2 + S.WalkerTicks / 500);
		EXPECT(S.LeastGap > -10); // Pushed by others, before the wall stopped them.
	}
	// And they come to rest.
	Sim S(Yard(40, 90, false));
	S.Interval = 0.2f;
	S.AddPlayer({900, 500, 0});
	S.AddCrowd(6, 100, 100, 600, 200);
	RunFor(S, 10);
	std::vector<Vec3> Was;
	for (const Sim::Walker& W : S.Walkers)
	{
		Was.push_back(W.P);
	}
	RunFor(S, 5);
	EXPECT_EQ(Count(S, AgentState::InReach), 6);
	for (std::size_t I = 0; I < Was.size(); ++I)
	{
		EXPECT((S.Walkers[I].P.Flat() - Was[I].Flat()).Length() < 15);
	}
}

namespace
{
/** Floor, a staircase of 300 cm and an upper floor, all 300 wide. */
Level StairHall()
{
	Level L;
	L.Flat(0, 0, 600, 300, 0);
	L.RampX(600, 0, 1000, 300, 0, 300);
	L.Flat(1000, 0, 1800, 300, 300);
	L.Wall(0, 0, 1800, 0, 0, 600);
	L.Wall(1800, 0, 1800, 300, 0, 600);
	L.Wall(1800, 300, 0, 300, 0, 600);
	L.Wall(0, 300, 0, 0, 0, 600);
	return L;
}
}

/** A navigation mesh describes all of this with one rectangle from the lower wall to the upper one, 150 cm above the ground at the foot of the stairs. */
TEST(SurfaceFollowsStairsInsideOnePolygon)
{
	const Level L = StairHall();
	const auto Ground = [&](Vec3 P)
	{
		for (const Level::Floor& F : L.Floors)
		{
			if (P.X <= F.X1)
			{
				return F.Height(P.X, P.Y);
			}
		}
		return 300.f;
	};
	const std::vector<Vec3> Corners{{35, 35, 0}, {1765, 35, 300}, {1765, 265, 300}, {35, 265, 0}};
	const auto Worst = [&](const Graph& G)
	{
		float Most = 0;
		for (int I = 0; I < G.CellCount(); ++I)
		{
			Most = std::max(Most, std::fabs(G.Position(I).Z - Ground(G.Position(I))));
		}
		return Most;
	};
	GraphConfig Config;
	Config.Inset = 35;
	Surface Raw, True;
	Raw.Add(Corners);
	int Asked = 0;
	True.Add(Corners, [&](Vec3 P) { ++Asked; return Ground(P); });
	const std::vector<Polygon> Flat = Raw.Take(), Pieces = True.Take();
	EXPECT_EQ(int(Flat.size()), 1);
	EXPECT(Pieces.size() > 20 && Pieces.size() < 80);
	BuildStats Stats;
	auto Wrong = Graph::Build(Flat, Config), Right = Graph::Build(Pieces, Config, &Stats);
	REQUIRE(Wrong && Right);
	std::printf("     furthest from the ground %.0f cm as one polygon, %.0f cm as %d pieces, %d heights asked\n", Worst(*Wrong), Worst(*Right), int(Pieces.size()), Asked);
	EXPECT(Worst(*Wrong) > 90);
	EXPECT(Worst(*Right) < 25);
	EXPECT_EQ(Stats.PolygonsRejected + Stats.PolygonsIgnored + Stats.PairsWithoutEdge, 0);
	EXPECT_EQ(Stats.Islands, 1);

	Sim S(L);
	UseSurface(S, std::move(Right));
	S.bRemoveArrived = true;
	S.AddPlayer({1700, 150, 300});
	S.AddCrowd(15, 60, 60, 400, 240);
	EXPECT(S.Run(25));
	S.Print("stairs in one polygon");
}

TEST(SurfaceKeepsNeighboursTogether)
{
	// A floor, a ramp that bulges, and a floor again. Only the middle one has to be cut.
	const auto Bulge = [](Vec3 P) { return 60 * std::sin((P.X - 500) / 500 * 3.14159f); };
	Surface All;
	const std::int32_t A = All.Add({{0, 0, 0}, {500, 0, 0}, {500, 400, 0}, {0, 400, 0}}, [](Vec3 P) { return P.Z; });
	const std::int32_t B = All.Add({{500, 0, 0}, {1000, 0, 0}, {1000, 400, 0}, {500, 400, 0}}, Bulge);
	const std::int32_t C = All.Add({{1000, 400, 0}, {1000, 0, 0}, {1500, 0, 0}, {1500, 400, 0}}, [](Vec3 P) { return P.Z; });
	All.Join(A, B);
	All.Join(B, A);
	All.Join(C, B);
	All.Join(C, 99);
	All.Join(-1, A);
	const std::vector<Polygon> Pieces = All.Take();
	EXPECT_EQ(int(Pieces.size()), 1 + 20 + 1);
	EXPECT_EQ(All.Num(), 0);
	BuildStats Stats;
	const auto G = Graph::Build(Pieces, {}, &Stats);
	REQUIRE(G);
	EXPECT_EQ(Stats.Islands, 1);
	EXPECT_EQ(Stats.Pairs, 2);
	EXPECT_EQ(Stats.PairsWithoutEdge, 0);
	EXPECT_NEAR(Stats.Area, 60, 0.5);
	EXPECT(!FindNonsense(Stats));
	EXPECT_EQ(G->Island(G->Locate({20, 200, 0}, 100)), G->Island(G->Locate({1480, 200, 0}, 100)));
	EXPECT_NEAR(G->Position(G->Locate({750, 200, 60}, 100)).Z, 60, 15);

	// Broken input is passed on for the graph to reject.
	Surface Bad;
	Bad.Add({{0, 0, 0}, {NAN, 0, 0}, {1, 1, 0}}, Bulge);
	Bad.Add({{0, 0, 0}}, Bulge);
	Bad.Add({{0, 0, 0}, {1e6f, 0, 0}, {1e6f, 1e6f, 0}}, Bulge);
	Bad.Add({{0, 0, 0}, {300, 0, 0}, {300, 300, 0}, {0, 300, 0}}, [](Vec3) { return NAN; });
	const std::vector<Polygon> Out = Bad.Take();
	for (std::size_t I = 1; I < Out.size(); ++I)
	{
		for (const Vec3 P : Out[I].Points)
		{
			EXPECT(P.IsFinite());
		}
	}
}

/** What a reader would hand over if a call into the engine did not do what it was thought to do. */
TEST(NonsenseIsNoticed)
{
	const auto Judge = [](const std::vector<Polygon>& Polygons)
	{
		BuildStats Stats;
		Graph::Build(Polygons, {}, &Stats);
		return FindNonsense(Stats);
	};
	Level L;
	L.Room(0, 0, 2000, 2000);
	L.WallX(0, 2000, 1000, {{300, 500}});
	const std::vector<Polygon> Good = Baked(L, 35).Polygons;
	EXPECT(Good.size() > 8);
	EXPECT(!Judge(Good));
	EXPECT(Judge({}));
	std::vector<Polygon> Bad = Good;
	for (Polygon& P : Bad)
	{
		P.Points.resize(2); // only the edges
	}
	EXPECT(Judge(Bad));
	Bad = Good;
	for (std::size_t I = 0; I < Bad.size(); ++I)
	{
		Bad[I].Points = Good[(I * 5 + 3) % Good.size()].Points; // neighbours of another polygon
	}
	EXPECT(Judge(Bad));
	Bad.clear();
	for (int X = 0; X < 6; ++X)
	{
		for (int Y = 0; Y < 6; ++Y)
		{
			Bad.push_back(Quad(float(X) * 200, float(Y) * 200, float(X + 1) * 200, float(Y + 1) * 200, {}));
		}
	}
	EXPECT(Judge(Bad)); // no neighbours at all
	EXPECT(Judge({Quad(0, 0, 20, 20, {})}));
	for (Polygon& P : Bad)
	{
		std::swap(P.Points[1], P.Points[2]); // corners out of order
	}
	EXPECT(Judge(Bad));
	Bad = Good;
	for (std::size_t I = 0; I < Good.size() / 2; ++I)
	{
		Bad.push_back({{{0, 0, 0}, {NAN, 0, 0}, {0, 100, 0}}, {}});
	}
	EXPECT(Judge(Bad)); // every third one is broken
	EXPECT(!Judge({Quad(0, 0, 1000, 1000, {})})); // one large hall is no nonsense
}

namespace
{
/** A staircase made of real steps, each a floor of its own, between two floors. Railings and walls stand beside or on it. */
struct Staircase
{
	const char* Name;
	float Rise, Run, Width;
	int Steps;
	/** A thin railing along the middle, which starts and ends somewhere on the stairs. */
	bool bMiddle;
	/** The sides are open, with railings that begin two steps late. */
	bool bOpenSides;
};

Level Build(const Staircase& C)
{
	Level L;
	const float Length = C.Run * float(C.Steps), Top = C.Rise * float(C.Steps + 1), Low = 600 - C.Width / 2, High = 600 + C.Width / 2;
	L.Flat(0, 0, 800, 1200, 0);
	for (int I = 0; I < C.Steps; ++I)
	{
		L.Flat(800 + C.Run * float(I), Low, 800 + C.Run * float(I + 1), High, C.Rise * float(I + 1));
	}
	L.Flat(800 + Length, 0, 1600 + Length, 1200, Top);
	const float End = 800 + Length;
	L.Wall(0, 0, 0, 1200, 0, 250);
	L.Wall(0, 0, 800, 0, 0, 250);
	L.Wall(0, 1200, 800, 1200, 0, 250);
	for (const float Side : {Low, High})
	{
		L.Wall(800, Side, 800, Side == Low ? 0.f : 1200.f, 0, Top - 1);
		L.Wall(End, Side, End, Side == Low ? 0.f : 1200.f, Top, Top + 110);
		for (int I = C.bOpenSides ? 2 : 0; I < C.Steps; ++I)
		{
			const float X = 800 + C.Run * float(I), Z = C.Rise * float(I + 1);
			L.Wall(X, Side, X + C.Run, Side, Z, Z + 110);
		}
	}
	for (int I = 2; C.bMiddle && I < C.Steps - 1; ++I)
	{
		const float X = 800 + C.Run * float(I), Z = C.Rise * float(I + 1);
		L.Wall(X, 600, X + C.Run, 600, Z, Z + 110);
	}
	L.Wall(End, 0, End + 800, 0, Top, Top + 250);
	L.Wall(End, 1200, End + 800, 1200, Top, Top + 250);
	L.Wall(End + 800, 0, End + 800, 1200, Top, Top + 250);
	return L;
}
}

TEST(StairsOfAllKindsWithRailings)
{
	for (const Staircase& C : {Staircase{"cellar stairs, 100 cm wide", 25, 30, 100, 12, false, false}, {"house, 120 cm", 18, 30, 120, 16, false, false},
		{"open, railings begin late", 20, 30, 150, 15, false, true}, {"public, railing in the middle", 15, 30, 320, 20, true, false},
		{"steps as high as allowed", 35, 40, 160, 8, false, false}})
	{
		Sim S(Build(C));
		S.bRemoveArrived = true;
		const float End = 800 + C.Run * float(C.Steps), Top = C.Rise * float(C.Steps + 1);
		S.AddPlayer({End + 600, 250, Top});
		S.AddCrowd(24, 100, 300, 500, 700);
		EXPECT(S.Run(40));
		S.Print(C.Name);
		S.ExpectCleanWalls();
		EXPECT(S.Lull < 2.5);
		if (Slow)
		{
			continue;
		}

		// And down again.
		S.PlayerAt[0] = {150, 900, 0};
		S.Walkers.clear();
		S.Now = S.LastArrival = 0;
		S.AddCrowd(24, End + 200, 300, End + 600, 700, Top);
		EXPECT(S.Run(40));
		S.ExpectCleanWalls();
	}
}

/** Four storeys exactly above each other. The one a player is on counts, not the one that looks closest from above. */
TEST(StoreysAboveEachOther)
{
	constexpr float Storey = 280;
	Level L;
	for (int Floor = 0; Floor < 4; ++Floor)
	{
		const float Z = float(Floor) * Storey;
		L.Flat(0, 0, 1600, 800, Z);
		L.Flat(0, 800, 200, 1000, Z);
		L.Flat(1400, 800, 1600, 1000, Z);
		L.Box(0, 0, 1600, 1000, Z);
		L.Wall(200, 800, 1400, 800, Z, Z + 250);
		if (Floor < 3)
		{
			L.RampX(200, 800, 1400, 1000, Z, Z + Storey); // all flights in the same shaft
		}
	}
	Sim S(L);
	for (int Floor = 0; Floor < 4; ++Floor)
	{
		S.AddPlayer({800, 400, float(Floor) * Storey});
		S.AddCrowd(6, 100, 100, 500, 200, float(Floor) * Storey);
	}
	RunFor(S, 1);
	for (int I = 0; I < 24; ++I)
	{
		EXPECT_EQ(S.H.GoalOf(S.Walkers[I].Handle), S.Players[I / 6]);
	}
	// Everyone to the top.
	for (int Floor = 0; Floor < 3; ++Floor)
	{
		S.H.SetGoal(S.Players[Floor], false, 0);
		S.PlayerAt[Floor] = {60, 60, float(Floor) * Storey};
	}
	S.bRemoveArrived = true;
	for (Sim::Walker& W : S.Walkers)
	{
		W.bArrived = false;
	}
	EXPECT(S.Run(45));
	S.Print("four storeys");
	for (const Sim::Walker& W : S.Walkers)
	{
		EXPECT_NEAR(W.P.Z, 3 * Storey, 1);
	}
}

/** A player's place in the books is reused by the next one, who is somewhere else. */
TEST(NewGoalsForgetTheOldOnes)
{
	Level L;
	L.Room(0, 0, 3000, 1000);
	Sim S(L);
	S.AddWalker({1500, 500, 0});
	const Id First = S.H.AddGoal({2800, 500, 0});
	for (int I = 0; I < 20; ++I)
	{
		S.Tick();
	}
	EXPECT(S.H.Velocity(S.Walkers[0].Handle).X > 100);
	S.H.RemoveGoal(First);
	const Id Second = S.H.AddGoal({9e5f, 9e5f, 0}); // nowhere near
	for (int I = 0; I < 40; ++I)
	{
		S.Tick();
	}
	EXPECT(S.H.GoalOf(S.Walkers[0].Handle) == 0);
	EXPECT(S.H.State(S.Walkers[0].Handle) == AgentState::NoRoute);
	EXPECT(Second != 0);
}
