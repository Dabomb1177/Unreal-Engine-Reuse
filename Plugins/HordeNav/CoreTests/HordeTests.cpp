#include "Sim.h"

TEST(CornerIsTakenWithoutTouchingIt)
{
	Level L;
	L.Flat(0, 0, 1600, 300);
	L.Flat(1300, 300, 1600, 1600);
	L.Wall(0, 0, 1600, 0);
	L.Wall(1600, 0, 1600, 1600);
	L.Wall(0, 0, 0, 300);
	L.Wall(0, 300, 1300, 300);
	L.Wall(1300, 300, 1300, 1600);
	L.Wall(1300, 1600, 1600, 1600);
	Sim S(L);
	S.bRemoveArrived = true;
	S.AddPlayer({1450, 1500, 0});
	S.AddCrowd(24, 60, 60, 700, 240);
	EXPECT(S.Run(40));
	S.Print("L corner");
	S.ExpectCleanWalls();
}

TEST(OneDoorRoom)
{
	Level L;
	L.Room(0, 0, 1600, 1000);
	L.WallY(0, 1000, 800, {{450, 550}});
	Sim S(L);
	S.bRemoveArrived = true;
	S.AddPlayer({1400, 500, 0});
	S.AddCrowd(60, 60, 60, 700, 900);
	EXPECT(S.Run(60));
	S.Print("one door");
	EXPECT(S.Lull < 3);
	S.ExpectCleanWalls();
}

namespace
{
/** Two flights beside each other with a railing between them, a landing, and rooms at both ends. */
Level Switchback(float W = 145)
{
	Level L;
	const float B = W + 10, End = 2 * W + 10; // the second flight begins behind the railing
	L.Flat(-800, 0, 0, End, 0);                // below
	L.RampX(0, 0, 500, W, 0, 150);             // first flight
	L.Flat(500, 0, 505 + W, End, 150);         // landing
	L.RampX(0, B, 500, End, 300, 150);         // second flight
	L.Flat(-800, B, 0, End, 300);              // above
	L.Flat(-1600, B, -800, End + 600, 300);
	L.Wall(-800, 0, 505 + W, 0, 0, 600);
	L.Wall(505 + W, 0, 505 + W, End, 0, 600);
	L.Wall(505 + W, End, -800, End, 0, 600);
	L.Wall(-800, 0, -800, B, 0, 600);
	L.Wall(-800, B, -800, End, 0, 250);
	for (float X = 0; X < 500; X += 50) // the railing climbs with the stairs
	{
		L.Wall(X, W, X + 50, W, X * 0.3f, X * 0.3f + 110);
		L.Wall(X, B, X + 50, B, 300 - X * 0.3f - 15, 300 - X * 0.3f + 110);
	}
	L.Wall(0, W, 0, B, 0, 400);
	L.Wall(500, W, 500, B, 0, 400);
	L.Wall(-800, B, 0, B, 290, 400); // the edge above
	L.Wall(-800, End, -800, End + 600, 300, 550);
	L.Wall(-800, End + 600, -1600, End + 600, 300, 550);
	L.Wall(-1600, End + 600, -1600, B, 300, 550);
	L.Wall(-1600, B, -800, B, 300, 550);
	return L;
}
}

/** The flights are barely wide enough for two abreast, so everything depends on who ends up beside whom. */
TEST(SwitchbackStairsWithARailing)
{
	double Slowest = 0;
	for (std::uint32_t Seed = 0; Seed < (Slow ? 2u : 16u); ++Seed)
	{
		Dice D(Seed + 100);
		Sim S(Switchback());
		S.bRemoveArrived = true;
		S.AddPlayer({-1200, 600, 300});
		S.AddCrowd(27, -740, 60, -100, 240, 0);
		for (Sim::Walker& W : S.Walkers)
		{
			W.P.X += D.Real(-15, 15);
			W.P.Y += D.Real(-10, 10);
		}
		EXPECT(S.Run(24)); // 18 is usual
		S.ExpectCleanWalls();
		Slowest = std::max(Slowest, S.Now);
		if (Seed == 0)
		{
			S.Print("switchback");
		}
	}
	std::printf("     slowest of all starts %.1f s\n", Slowest);
}

namespace
{
/** Two halls, one above the other, joined by a narrow staircase and one twice as wide. */
Level TwoStairs(bool bNarrow, bool bWide)
{
	Level L;
	std::vector<std::pair<float, float>> Openings;
	L.Flat(0, 0, 2000, 1000, 0);
	L.Flat(0, 1600, 2000, 2400, 300);
	const auto Stairs = [&](float X0, float X1)
	{
		L.RampY(X0, 1000, X1, 1600, 0, 300);
		L.Wall(X0, 1000, X0, 1600, 0, 600);
		L.Wall(X1, 1000, X1, 1600, 0, 600);
		Openings.emplace_back(X0, X1);
	};
	if (bNarrow)
	{
		Stairs(300, 430);
	}
	if (bWide)
	{
		Stairs(1500, 1760);
	}
	L.Wall(0, 0, 2000, 0, 0, 250);
	L.Wall(0, 0, 0, 1000, 0, 250);
	L.Wall(2000, 0, 2000, 1000, 0, 250);
	L.WallX(0, 2000, 1000, Openings, 0);
	L.WallX(0, 2000, 1600, Openings, 300);
	L.Wall(0, 1600, 0, 2400, 300, 550);
	L.Wall(2000, 1600, 2000, 2400, 300, 550);
	L.Wall(0, 2400, 2000, 2400, 300, 550);
	return L;
}

struct Split
{
	double Seconds = 0;
	int Narrow = 0, Wide = 0;
	/** How often agents changed their minds about which staircase to take, altogether and at most. */
	int Changes = 0, MostChanges = 0;
};

Split RunSplit(bool bNarrow, bool bWide, int Count, float Congestion, const char* Name, std::uint32_t Seed = 0)
{
	HordeConfig Config;
	Config.Congestion = Congestion;
	Sim S(TwoStairs(bNarrow, bWide), Config);
	S.bRemoveArrived = true;
	S.AddPlayer({700, 2200, 300});
	S.AddCrowd(Count, 100, 60, 1500, 940);
	Dice D(Seed);
	for (Sim::Walker& W : S.Walkers)
	{
		W.P.X += D.Real(-4, 4);
		W.P.Y += D.Real(-4, 4);
	}
	std::vector<int> Way(S.Walkers.size()), Heads(S.Walkers.size()), Changes(S.Walkers.size());
	Split R;
	while (S.Now < 200 && S.Arrived() < Count)
	{
		S.Tick();
		for (std::size_t I = 0; I < S.Walkers.size(); ++I)
		{
			const Sim::Walker& W = S.Walkers[I];
			if (W.P.Y > 1300 && Way[I] == 0)
			{
				Way[I] = W.P.X < 1000 ? 1 : 2;
				++(Way[I] == 1 ? R.Narrow : R.Wide);
			}
			if (W.Handle && W.P.Y < 900)
			{
				const float X = S.H.Heading(W.Handle).X - W.P.X;
				const int Head = X > 150 ? 2 : X < -150 ? 1 : 0;
				Changes[I] += Head && Heads[I] && Head != Heads[I];
				Heads[I] = Head ? Head : Heads[I];
			}
		}
	}
	EXPECT_EQ(S.Arrived(), Count);
	S.ExpectCleanWalls();
	R.Seconds = S.Now;
	for (const int C : Changes)
	{
		R.Changes += C;
		R.MostChanges = std::max(R.MostChanges, C);
	}
	S.Print(Name);
	std::printf("       narrow %d, wide %d, minds changed %d times, at most %d by one agent\n", R.Narrow, R.Wide, R.Changes, R.MostChanges);
	return R;
}

/** Crowds are chaotic: moving everyone by a few centimetres changes the time by some seconds. */
Split RunSplits(int Count, float Congestion, const char* Name)
{
	constexpr int Starts = Slow ? 1 : 3;
	Split Mean;
	for (std::uint32_t Seed = 0; Seed < Starts; ++Seed)
	{
		const Split One = RunSplit(true, true, Count, Congestion, Name, Seed);
		Mean.Seconds += One.Seconds / Starts;
		Mean.Narrow += One.Narrow;
		Mean.Wide += One.Wide;
		Mean.Changes += One.Changes;
	}
	return Mean;
}
}

TEST(HordeSplitsAcrossStaircasesByThroughput)
{
	const int Count = Slow ? 80 : 180;
	const Split Narrow = RunSplit(true, false, Count, 1, "narrow only");
	const Split Wide = RunSplit(false, true, Count, 1, "wide only");
	const Split Blind = RunSplits(Count, 0, "both, shortest way");
	const Split Both = RunSplits(Count, 1, "both, congestion");
	const double NarrowRate = Count / Narrow.Seconds, WideRate = Count / Wide.Seconds;
	const double Ideal = Count / (NarrowRate + WideRate), Share = NarrowRate / (NarrowRate + WideRate), Got = double(Both.Narrow) / (Both.Narrow + Both.Wide);
	std::printf("     perfect split would take %.1f s with %.2f on the narrow one; got %.1f s with %.2f, and %.1f s the shortest way\n",
		Ideal, Share, Both.Seconds, Got, Blind.Seconds);
	EXPECT(Both.Seconds < Blind.Seconds * (Slow ? 0.9 : 0.75));
	EXPECT(Both.Seconds < Ideal * 1.35);
	EXPECT(std::fabs(Got - Share) < 0.15);
	EXPECT(Both.Changes < (Both.Narrow + Both.Wide) * 3 / 2);
}

TEST(DoorClosesInTheMiddleOfTheRush)
{
	const auto Shut = [](Sim& S, Id Door)
	{
		S.H.UpdateGate(Door, false);
		S.L.Wall(1200, 100, 1200, 260);
	};
	{
		Sim S(TwoDoors(true));
		S.bRemoveArrived = true;
		S.AddPlayer({2200, 180, 0});
		S.AddCrowd(40, 60, 60, 700, 500);
		const Id Door = S.H.AddGate({{1200, 100, 0}, {1200, 260, 0}, 220, true, 0});
		EXPECT(S.H.IsGateConnected(Door));
		while (S.Now < 5)
		{
			S.Tick();
		}
		const int Through = int(std::count_if(S.Walkers.begin(), S.Walkers.end(), [](const Sim::Walker& W) { return W.P.X > 1200; }));
		EXPECT(Through > 3 && Through < 37);
		Shut(S, Door);
		for (int I = 0; I < 30; ++I)
		{
			S.Tick();
		}
		const int Behind = int(std::count_if(S.Walkers.begin(), S.Walkers.end(), [](const Sim::Walker& W) { return W.P.X < 1200; }));
		int Turned = 0;
		for (const Sim::Walker& W : S.Walkers)
		{
			Turned += W.Handle && W.P.X < 1200 && S.H.Heading(W.Handle).Y > W.P.Y;
		}
		EXPECT(Turned >= Behind - 2);
		S.Scrapes = 0;
		S.LeastGap = 1e9f; // Some stood in the doorway.
		EXPECT(S.Run(60));
		S.ExpectCleanWalls();
		S.Print("door shut, another open");
	}
	{
		Sim S(TwoDoors(false));
		S.bRemoveArrived = true;
		S.AddPlayer({2200, 180, 0});
		S.AddCrowd(20, 60, 60, 700, 500);
		const Id Door = S.H.AddGate({{1200, 100, 0}, {1200, 260, 0}, 220, false, 0});
		S.L.Wall(1200, 100, 1200, 260);
		while (S.Now < 2)
		{
			S.Tick();
		}
		for (const Sim::Walker& W : S.Walkers)
		{
			EXPECT(S.H.State(W.Handle) == AgentState::NoRoute);
			EXPECT(S.H.Velocity(W.Handle).Length() < 1);
		}
		S.L.Walls.pop_back();
		S.H.UpdateGate(Door, true);
		EXPECT(S.Run(40));
		S.Print("only door opened again");
	}
}

/** Exactly the velocity asked for, no collisions: steering alone has to keep every agent off the walls. */
TEST(SteeringAloneNeverEntersAWall)
{
	float Least = 1e9f;
	int Steps = 0, Arrived = 0, Reachable = 0;
	for (std::uint32_t Seed = 1; Seed <= (Slow ? 1u : 20u); ++Seed)
	{
		Dice D(Seed);
		const float NavRadius = D.Real(25, 45);
		Sim S(RandomRooms(D, 4, 3, 700), {}, NavRadius);
		S.Acceleration = 0;
		S.bBodies = false;
		S.ArriveDistance = 400;
		S.Step = Seed % 3 == 0 ? 1.f / 15 : Seed % 3 == 1 ? 1.f / 30 : 1.f / 60;
		const Graph& G = *S.H.Map();
		const auto Anywhere = [&] { return G.Position(D.Int(0, G.CellCount() - 1)); };
		S.AddPlayer(Anywhere());
		S.AddPlayer(Anywhere());
		for (int I = 0; I < 40; ++I)
		{
			S.AddWalker(Anywhere(), D.Real(NavRadius * 0.6f, NavRadius), D.Real(200, 700));
		}
		for (int I = 0; I < int(12 / S.Step); ++I, Steps += 40)
		{
			if (I % 200 == 199)
			{
				S.PlayerAt[D.Int(0, 1)] = Anywhere();
			}
			S.Tick();
		}
		Least = std::min(Least, S.LeastGap);
		for (const Sim::Walker& W : S.Walkers)
		{
			Reachable += S.H.State(W.Handle) != AgentState::NoRoute;
			Arrived += W.bArrived;
		}
	}
	std::printf("     %d steps, least distance to a wall beyond the radius %.2f cm, %d of %d reached a player\n", Steps, Least, Arrived, Reachable);
	EXPECT(Least > -0.05f);
	EXPECT(Arrived > Reachable * 9 / 10);
}

/** With nobody in its way an agent has no reason ever to stand still, however tight the passage. */
TEST(LoneAgentsNeverHesitate)
{
	double Longest = 0;
	int Trips = 0, Arrived = 0;
	for (std::uint32_t Seed = 1; Seed <= (Slow ? 1u : 12u); ++Seed)
	{
		Dice D(Seed + 700);
		Sim S(RandomRooms(D, 4, 3, 700));
		S.bBodies = false;
		S.Step = Seed % 3 == 0 ? 1.f / 15 : Seed % 3 == 1 ? 1.f / 30 : 1.f / 60;
		const Graph& G = *S.H.Map();
		const auto Anywhere = [&] { return G.Position(D.Int(0, G.CellCount() - 1)); };
		S.AddPlayer(Anywhere());
		for (int Trip = 0; Trip < 25; ++Trip)
		{
			S.PlayerAt[0] = Anywhere();
			S.Walkers.clear();
			S.AddWalker(Anywhere(), 35, D.Real(200, 400));
			Sim::Walker& W = S.Walkers[0];
			Vec3 At = W.P;
			double Since = S.Now;
			bool bRoute = true;
			for (const double End = S.Now + 25; S.Now < End && !W.bArrived;)
			{
				S.Tick();
				// Where no route leads it goes as near as it can, and says so once it is there.
				bRoute = S.H.State(W.Handle) != AgentState::NoRoute && S.H.State(W.Handle) != AgentState::OutOfReach;
				if (S.H.State(W.Handle) != AgentState::Travelling || (W.P.Flat() - At.Flat()).Length() > 20)
				{
					At = W.P;
					Since = S.Now;
				}
				Longest = std::max(Longest, S.Now - Since);
			}
			Trips += bRoute;
			Arrived += W.bArrived && bRoute;
			S.H.RemoveAgent(W.Handle);
		}
	}
	std::printf("     %d of %d trips completed, longest time to move 20 cm %.2f s\n", Arrived, Trips, Longest);
	EXPECT_EQ(Arrived, Trips);
	EXPECT(Longest < 1.5);
}

/** Wherever something throws an agent, it comes back to the surface without shooting past into the other wall. */
TEST(ThrownAgentsComeBack)
{
	Level L;
	L.Flat(0, 0, 1000, 130);
	L.Box(0, 0, 1000, 130); // a corridor in which agents have 60 cm to move sideways
	for (const float Step : {1.f / 60, 1.f / 15, 0.3f})
	{
		for (const float Y : {-60.f, -20.f, 5.f, 30.f, 100.f, 125.f, 150.f, 190.f})
		{
			Horde H;
			H.SetGraph(MakeGraph(L));
			H.AddGoal({900, 65, 0});
			AgentSetup Setup;
			Setup.Position = {200, Y, 0};
			Setup.MaxSpeed = 600;
			const Id Agent = H.AddAgent(Setup);
			Vec3 P = Setup.Position;
			bool bBack = false;
			for (float Time = 0; Time < 6 && P.X < 780; Time += Step)
			{
				H.MoveAgent(Agent, P, H.Velocity(Agent));
				H.Tick(Step, 100000);
				P = {P.X + H.Velocity(Agent).X * Step, P.Y + H.Velocity(Agent).Y * Step, 0};
				const bool bInside = P.Y > 34.9f && P.Y < 95.1f;
				EXPECT(bInside || !bBack);
				bBack = bBack || bInside;
			}
			EXPECT(bBack);
			EXPECT(P.X > 700);
		}
	}
}

/** Crowds through staircases, doors and rooms of any size, at any tick rate. Everyone has to get there. */
TEST(NobodyStaysStuck)
{
	int Runs = 0, Agents = 0;
	const auto Check = [&](Sim& S, float Step, const char* Kind, std::uint32_t Seed)
	{
		S.Step = Step;
		S.bRemoveArrived = true;
		++Runs;
		Agents += int(S.Walkers.size());
		const bool bAll = S.Run(120);
		if (!bAll)
		{
			std::printf("     %s, seed %u: %d of %d\n", Kind, Seed, S.Arrived(), int(S.Walkers.size()));
		}
		EXPECT(bAll);
	};
	for (std::uint32_t Seed = 1; Seed <= (Slow ? 2u : 15u); ++Seed)
	{
		Dice D(Seed * 31);
		const float Width = D.Real(105, 330), Radius = D.Real(28, 35);
		const float Step = Seed % 3 == 0 ? 1.f / 15 : Seed % 3 == 1 ? 1.f / 30 : 1.f / 60;
		{
			Sim S(Switchback(Width));
			S.AddPlayer({-1200, 2 * Width + 300, 300});
			for (int I = 0; I < 30; ++I)
			{
				S.AddWalker({D.Real(-740, -60), D.Real(45, 2 * Width - 40), 0}, Radius, D.Real(250, 350));
			}
			Check(S, Step, "stairs", Seed);
		}
		{
			Level L;
			L.Flat(0, 0, 2400, 1000);
			L.Box(0, 0, 2400, 1000);
			L.Wall(1200, 0, 1200, 500 - Width / 2);
			L.Wall(1200, 500 + Width / 2, 1200, 1000);
			Sim S(L);
			S.AddPlayer({2000, 500, 0});
			for (int I = 0; I < 40; ++I)
			{
				S.AddWalker({D.Real(50, 1100), D.Real(50, 950), 0}, Radius, D.Real(250, 350));
			}
			Check(S, Step, "door", Seed);
		}
	}
	// In the first ones crowds got wedged for good before agents learned to step back, to push
	// when that does not help, and to tell which side of a wall they are on.
	std::vector<std::uint32_t> Rooms{6258, 4718, 4648, 4532, 4093, 4295, 2177, 17, 6935, 105, 6545};
	for (std::uint32_t Seed = 1; Seed <= 5; ++Seed)
	{
		Rooms.push_back(Seed * 7);
	}
	Rooms.resize(Slow ? 2 : Rooms.size());
	for (const std::uint32_t Seed : Rooms)
	{
		Dice D(Seed + 9000);
		Sim S(RandomRooms(D, 4, 3, 700));
		const Graph& G = *S.H.Map();
		const std::int32_t Goal = D.Int(0, G.CellCount() - 1);
		S.AddPlayer(G.Position(Goal));
		FieldSet Reach(G);
		const std::int32_t Field = Reach.Add({});
		const FieldGoal Lead{Goal};
		Reach.SetGoals(Field, std::span(&Lead, 1));
		Reach.Update(1 << 30);
		while (S.Walkers.size() < 60)
		{
			const int Cell = D.Int(0, G.CellCount() - 1);
			if (Reach.Cost(Field, Cell) != Unreachable)
			{
				S.AddWalker(G.Position(Cell), 35, D.Real(250, 350));
			}
		}
		Check(S, Seed % 2 ? 1.f / 30 : 1.f / 15, "rooms", Seed);
	}
	std::printf("     %d crowds, %d agents, none left behind\n", Runs, Agents);
}

/** Around a player who stands still agents find their places and stay there, without trembling, at any tick rate. */
TEST(AgentsComeToRest)
{
	for (const float Step : {1.f / 60, 1.f / 15, 0.3f})
	{
		Level L;
		L.Room(0, 0, 1500, 1500);
		Horde H;
		H.SetGraph(MakeGraph(L));
		H.AddGoal({750, 750, 0});
		std::vector<Id> Crowd;
		std::vector<Vec3> At;
		for (int I = 0; I < 6; ++I)
		{
			AgentSetup Setup;
			Setup.Position = {150 + 200.f * float(I), 200, 0};
			Setup.MaxSpeed = 500;
			Crowd.push_back(H.AddAgent(Setup));
			At.push_back(Setup.Position);
		}
		const auto Run = [&](float Seconds)
		{
			float Fastest = 0;
			for (float Time = 0; Time < Seconds; Time += Step)
			{
				for (std::size_t I = 0; I < Crowd.size(); ++I)
				{
					H.MoveAgent(Crowd[I], At[I], H.Velocity(Crowd[I]));
				}
				H.Tick(Step, 100000);
				for (std::size_t I = 0; I < Crowd.size(); ++I)
				{
					const Vec2 V = H.Velocity(Crowd[I]);
					At[I] = {At[I].X + V.X * Step, At[I].Y + V.Y * Step, 0};
					Fastest = std::max(Fastest, V.Length());
				}
			}
			return Fastest;
		};
		Run(12);
		EXPECT(Run(3) < 5);
		for (const Id Agent : Crowd)
		{
			EXPECT(H.State(Agent) == AgentState::InReach);
		}
	}
}

TEST(OpposingCrowdsPassEachOther)
{
	Level L;
	L.Flat(0, 0, 2600, 1000);
	L.Box(0, 0, 2600, 1000);
	L.Wall(900, 0, 900, 350); // a passage 300 wide and 800 long
	L.Wall(900, 350, 1700, 350);
	L.Wall(1700, 350, 1700, 0);
	L.Wall(900, 1000, 900, 650);
	L.Wall(900, 650, 1700, 650);
	L.Wall(1700, 650, 1700, 1000);
	Sim S(L);
	S.bRemoveArrived = true;
	S.ArriveDistance = 200;
	S.AddPlayer({200, 500, 0});
	S.AddPlayer({2400, 500, 0});
	const int Each = Slow ? 12 : 20;
	S.AddCrowd(Each, 100, 100, 700, 900, 0, 130);
	S.AddCrowd(Each, 1900, 100, 2500, 900, 0, 130);
	for (int I = 0; I < Each * 2; ++I)
	{
		EXPECT(S.H.AssignGoal(S.Walkers[I].Handle, S.Players[I < Each ? 1 : 0]));
	}
	// Standing next to the other goal does not count.
	S.bRemoveArrived = false;
	const auto Home = [&]
	{
		int Count = 0;
		for (int I = 0; I < Each * 2; ++I)
		{
			Sim::Walker& W = S.Walkers[I];
			const Vec2 To = S.PlayerAt[I < Each ? 1 : 0].Flat();
			if (W.Handle && (W.P.Flat() - To).Length() < 200)
			{
				S.H.RemoveAgent(W.Handle);
				W.Handle = 0;
			}
			Count += W.Handle == 0;
		}
		return Count;
	};
	while (S.Now < 90 && Home() < Each * 2)
	{
		S.Tick();
	}
	std::printf("     %d of %d on the other side after %.1f s, walls touched %d alone %d pushed\n", Home(), Each * 2, S.Now, S.Scrapes, S.Squeezes);
	S.ExpectCleanWalls();
	EXPECT_EQ(Home(), Each * 2);
}

TEST(BigAgentsTakeTheWideWay)
{
	Sim S([]
	{
		Level L;
		L.Room(0, 0, 2000, 1200);
		L.WallY(0, 1200, 1000, {{150, 250}, {900, 1120}});
		return L;
	}());
	S.AddPlayer({1800, 200, 0});
	S.AddWalker({200, 200, 0}, 35);
	S.AddWalker({200, 400, 0}, 85, 200);
	bool bWide[2]{};
	while (S.Now < 25)
	{
		S.Tick();
		for (int I = 0; I < 2; ++I)
		{
			bWide[I] = bWide[I] || (std::fabs(S.Walkers[I].P.X - 1000) < 20 && S.Walkers[I].P.Y > 600);
		}
	}
	EXPECT(!bWide[0]);
	EXPECT(bWide[1]);
	EXPECT_EQ(S.Arrived(), 2);
	S.ExpectCleanWalls();
}

namespace
{
/** Ground floor with a front hall and back rooms, an upper floor above the back rooms, two staircases, a window and a ledge. */
Level House()
{
	Level L;
	L.Flat(0, 0, 4000, 1000);
	L.Flat(500, 1000, 3300, 1600);
	L.Flat(0, 1600, 4000, 3000);
	L.Flat(0, 1600, 4000, 3000, 300);
	L.RampY(300, 1000, 440, 1600, 0, 300);
	L.RampY(3400, 1000, 3660, 1600, 0, 300);
	for (const float X : {300.f, 440.f, 3400.f, 3660.f})
	{
		L.Wall(X, 1000, X, 1600, 0, 600);
	}
	L.Box(0, 0, 4000, 3000);
	L.Wall(500, 1000, 500, 1600);
	L.Wall(3300, 1000, 3300, 1600);
	L.WallX(0, 4000, 1000, {{300, 440}, {900, 1100}, {2500, 2700}, {3400, 3660}});
	L.WallX(0, 4000, 1600, {{1300, 1500}, {2900, 3020}});
	L.WallY(0, 1000, 2000, {{100, 350}, {600, 850}});
	L.WallY(1600, 3000, 2000, {{2200, 2400}});
	L.Box(0, 1600, 4000, 3000, 300);
	L.Walls.erase(L.Walls.end() - 4); // the front wall upstairs has holes for the stairs
	L.WallX(0, 4000, 1600, {{300, 440}, {3400, 3660}}, 300);
	L.WallY(1600, 3000, 2000, {{1700, 1900}, {2600, 2800}}, 300);
	return L;
}

struct HouseRun
{
	Sim S{House()};
	double Longest = 0;

	HouseRun(int Count)
	{
		S.bRemoveArrived = true;
		for (const Vec3 P : {Vec3{600, 2600, 300}, Vec3{3000, 2000, 300}, Vec3{1000, 2300, 0}, Vec3{3400, 2700, 0}})
		{
			S.AddPlayer(P);
		}
		S.AddCrowd(Count, 60, 50, 3950, 950, 0, Count > 400 ? 76.f : 100.f);
	}
	/** The players run in circles. */
	void Tick()
	{
		const Vec2 Middle[] = {{800, 2500}, {2900, 2300}, {1000, 2300}, {3200, 2300}};
		for (int I = 0; I < 4; ++I)
		{
			const float Angle = float(S.Now) * (I % 2 ? -0.6f : 0.6f) + float(I);
			S.PlayerAt[I].X = Middle[I].X + std::cos(Angle) * 400;
			S.PlayerAt[I].Y = Middle[I].Y + std::sin(Angle) * 400;
		}
		S.Tick();
	}
};
}

TEST(ThreeHundredAgentsChaseFourPlayersThroughAHouse)
{
	const int Count = Slow ? 100 : 300;
	HouseRun R(Count);
	while (R.S.Now < 120 && R.S.Arrived() < Count)
	{
		R.Tick();
	}
	R.S.Print("house");
	EXPECT_EQ(R.S.Arrived(), Count);
	EXPECT(R.S.Lull < 4);
	R.S.ExpectCleanWalls();
	EXPECT(Slow || R.S.TickTime(0.99) < 4000);
}

TEST(CostPerAgentStaysSmall)
{
	float First = 0;
	for (const int Count : {75, 150, 300, 600})
	{
		if (Slow && Count > 150)
		{
			break;
		}
		HouseRun R(Count);
		R.S.bRemoveArrived = false;
		for (int I = 0; I < (Slow ? 100 : 300); ++I)
		{
			R.Tick();
		}
		std::printf("     %d agents, 4 moving players, %d cells: tick median %.0f us, 99%% under %.0f us\n",
			Count, R.S.H.Map()->CellCount(), R.S.TickTime(0.5), R.S.TickTime(0.99));
		First = Count == 75 ? R.S.TickTime(0.5) : First;
		EXPECT(R.S.TickTime(0.5) < std::max(First, 100.f) * float(Count) / 75 * 2);
	}
}
