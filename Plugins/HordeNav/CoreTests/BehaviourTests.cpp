#include "Sim.h"

namespace
{
Level Hall(float Width, float Depth)
{
	Level L;
	L.Room(0, 0, Width, Depth);
	return L;
}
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
}

TEST(AgentsSurroundInsteadOfStacking)
{
	Sim S(Hall(2400, 2400));
	S.AddPlayer({1200, 1200, 0});
	S.AddCrowd(30, 100, 100, 700, 600);
	RunFor(S, 15);
	std::vector<float> Angles;
	float Closest = 1e9f, Fastest = 0;
	for (const Sim::Walker& W : S.Walkers)
	{
		const Vec2 Out = W.P.Flat() - Vec2{1200, 1200};
		if (S.H.State(W.Handle) == AgentState::InReach)
		{
			Angles.push_back(std::atan2(Out.Y, Out.X));
			Fastest = std::max(Fastest, W.V.Length());
		}
		for (const Sim::Walker& O : S.Walkers)
		{
			Closest = &O == &W ? Closest : std::min(Closest, (O.P.Flat() - W.P.Flat()).Length());
		}
	}
	EXPECT_EQ(int(Angles.size()), 8); // 110 cm away and 85 cm apart
	std::sort(Angles.begin(), Angles.end());
	float Widest = Angles.empty() ? 7 : Angles.front() + 6.2831853f - Angles.back();
	for (std::size_t I = 1; I < Angles.size(); ++I)
	{
		Widest = std::max(Widest, Angles[I] - Angles[I - 1]);
	}
	std::printf("     %d in the first ring, widest opening %.0f degrees, closest pair %.0f cm\n", int(Angles.size()), Widest * 57.3f, Closest);
	EXPECT(Widest < 1.2f);
	EXPECT(Closest > 69);
	EXPECT(Fastest < 30);
	EXPECT_EQ(Count(S, AgentState::InReach) + Count(S, AgentState::Engaging), 30);

	// One is held for an attack. It knows when the player has gone.
	const auto InReach = std::find_if(S.Walkers.begin(), S.Walkers.end(), [&](const Sim::Walker& W) { return S.H.State(W.Handle) == AgentState::InReach; });
	REQUIRE(InReach != S.Walkers.end());
	S.H.HoldAgent(InReach->Handle, true);
	S.PlayerAt[0] = {1230, 1200, 0};
	RunFor(S, 0.3);
	EXPECT(S.H.State(InReach->Handle) == AgentState::InReach);
	S.PlayerAt[0] = {1700, 1700, 0};
	RunFor(S, 0.3);
	EXPECT(S.H.State(InReach->Handle) != AgentState::InReach);
	EXPECT(S.H.Velocity(InReach->Handle).Length() == 0);
	S.H.HoldAgent(InReach->Handle, false);

	// The ring follows, and places inside walls are not handed out.
	S.PlayerAt[0] = {60, 60, 0};
	RunFor(S, 15);
	EXPECT(Count(S, AgentState::InReach) >= 2);
	EXPECT(S.LeastGap > -0.1f);
}

/** In a dead end too narrow for places around the player the first comes close and the others queue up, however long it takes. */
TEST(NoPlayerIsSafeInATightSpot)
{
	int Spots = 0, OnTop = 0;
	float Furthest = 0, Attacker = 0;
	for (const float Width : {100.f, 130.f, 170.f})
	{
		for (int Turn = 0; Turn < (Slow ? 2 : 12); ++Turn, ++Spots)
		{
			const float Angle = float(Turn) * 0.27f;
			const Vec2 Middle{1200, 1200}, Along{std::cos(Angle), std::sin(Angle)}, Side = Along.Left() * (Width / 2);
			const auto At = [&](float X) { return Vec3{Middle.X + Along.X * X, Middle.Y + Along.Y * X, 0}; };
			Level L;
			L.Room(0, 0, 2400, 2400);
			for (const Vec2 Off : {Side, Side * -1})
			{
				const Vec3 A = At(-600), B = At(600);
				L.Wall(A.X + Off.X, A.Y + Off.Y, B.X + Off.X, B.Y + Off.Y);
			}
			L.Wall(At(200).X + Side.X, At(200).Y + Side.Y, At(200).X - Side.X, At(200).Y - Side.Y);
			Sim S(L);
			S.AddPlayer(At(0));
			for (int I = 0; I < 6; ++I)
			{
				S.AddWalker(At(-1000 + 80 * float(I)));
			}
			RunFor(S, 10);
			std::vector<Vec3> Was;
			for (const Sim::Walker& W : S.Walkers)
			{
				Was.push_back(W.P);
			}
			RunFor(S, 20);
			EXPECT(Count(S, AgentState::InReach) >= 1);
			for (std::size_t I = 0; I < S.Walkers.size(); ++I)
			{
				// They may shuffle, but nobody leaves the queue, and nobody attacking is pushed away.
				const float Moved = (S.Walkers[I].P.Flat() - Was[I].Flat()).Length();
				Furthest = std::max(Furthest, Moved);
				OnTop += (S.Walkers[I].P.Flat() - Middle).Length() < 60;
				Attacker = std::max(Attacker, S.H.State(S.Walkers[I].Handle) == AgentState::InReach ? Moved : 0);
			}
		}
	}
	std::printf("     %d spots, attackers moved %.0f cm in 10 s, others up to %.0f, %d ran into the player\n", Spots, Attacker, Furthest, OnTop);
	EXPECT_EQ(OnTop, 0);
	EXPECT(Attacker < 20);
	EXPECT(Furthest < 150);
}

TEST(HordeUsesTheWidthOfARoom)
{
	const auto Spread = [](float Lanes)
	{
		HordeConfig Config;
		Config.LaneSpread = Lanes;
		Sim S(Hall(5000, 1000), Config);
		S.AddPlayer({4700, 500, 0});
		for (int I = 0; I < 40; ++I)
		{
			S.AddWalker({100.f + 80 * float(I % 2), 460.f + 80 * float(I / 2 % 2), 0});
		}
		S.bBodies = false; // They start inside each other.
		std::vector<float> Side;
		std::vector<bool> bCounted(40);
		while (S.Now < 25)
		{
			S.Tick();
			for (int I = 0; I < 40; ++I)
			{
				if (!bCounted[I] && S.Walkers[I].P.X > 2500)
				{
					bCounted[I] = true;
					Side.push_back(S.Walkers[I].P.Y);
				}
			}
		}
		EXPECT_EQ(int(Side.size()), 40);
		float Mean = 0, Square = 0;
		for (const float Y : Side)
		{
			Mean += Y / 40;
		}
		for (const float Y : Side)
		{
			Square += (Y - Mean) * (Y - Mean) / 40;
		}
		return std::sqrt(Square);
	};
	const float File = Spread(0), Lanes = Spread(150);
	std::printf("     spread across the room: %.0f cm without lanes, %.0f cm with\n", File, Lanes);
	EXPECT(Lanes > 70);
	EXPECT(Lanes > File * 1.3f);
}

TEST(PlayersAreSharedOutAndAgentsKeepTheirs)
{
	Sim S(Hall(4000, 2000));
	S.AddPlayer({3700, 200, 0});
	S.AddPlayer({3700, 700, 0});
	S.AddPlayer({3700, 1300, 0});
	S.AddPlayer({3700, 1800, 0});
	S.AddCrowd(80, 60, 60, 860, 700); // all closer to the first two
	std::vector<Id> Had(80);
	int Switches = 0;
	for (int I = 0; I < 300; ++I)
	{
		S.Tick();
		for (int K = 0; K < 80; ++K)
		{
			const Id Goal = S.H.GoalOf(S.Walkers[K].Handle);
			Switches += Had[K] && Goal != Had[K];
			Had[K] = Goal;
		}
	}
	int Least = 80, Most = 0;
	for (const Id P : S.Players)
	{
		Least = std::min(Least, S.H.Pursuers(P));
		Most = std::max(Most, S.H.Pursuers(P));
	}
	std::printf("     80 agents, 4 players: %d to %d each, %d switches in 10 s\n", Least, Most, Switches);
	EXPECT(Least >= 7);
	EXPECT(Most <= 32);
	EXPECT(Switches <= 20);

	EXPECT(S.H.SetGoal(S.Players[0], false, 0)); // downed
	RunFor(S, 1);
	EXPECT_EQ(S.H.Pursuers(S.Players[0]), 0);
	EXPECT(S.H.SetGoal(S.Players[3], true, 20000)); // throws a decoy
	RunFor(S, 4);
	EXPECT_EQ(S.H.Pursuers(S.Players[3]), 80);
	EXPECT(S.H.AssignGoal(S.Walkers[7].Handle, S.Players[1]));
	RunFor(S, 4);
	EXPECT_EQ(S.H.GoalOf(S.Walkers[7].Handle), S.Players[1]);
	S.H.SetGoal(S.Players[1], false, 0);
	RunFor(S, 1);
	EXPECT_EQ(S.H.GoalOf(S.Walkers[7].Handle), S.Players[3]); // rather than none
	S.H.SetGoal(S.Players[1], true, 0);
	EXPECT(S.H.RemoveGoal(S.Players[3]));
	S.Players.pop_back();
	S.PlayerAt.pop_back();
	RunFor(S, 1);
	EXPECT_EQ(S.H.Pursuers(S.Players[1]) + S.H.Pursuers(S.Players[2]), 80);
	for (const Id P : S.Players)
	{
		S.H.SetGoal(P, false, 0);
	}
	RunFor(S, 3);
	EXPECT_EQ(S.H.Pursuers(S.Players[1]) + S.H.Pursuers(S.Players[2]), 0);
	float Sum = 0;
	for (const Sim::Walker& W : S.Walkers)
	{
		Sum += S.H.Velocity(W.Handle).Length();
	}
	EXPECT(Sum / 80 < 5); // making room for each other at most
}

namespace
{
/** Outside to the left, a house to the right, a window between them and a door far away. */
Level WindowHouse()
{
	Level L;
	L.Room(0, 0, 2000, 3000);
	L.WallY(0, 3000, 1000, {{2700, 2900}});
	return L;
}
constexpr Vec3 Outside{940, 400, 0}, Inside{1060, 400, 0};
}

TEST(WindowsLetAgentsThroughOneAtATime)
{
	Sim S(WindowHouse());
	S.bRemoveArrived = true;
	S.AddPlayer({1700, 400, 0});
	Crossing Window;
	Window.From = Outside;
	Window.To = Inside;
	Window.Kind = LinkKind::Window;
	Window.MaxUsers = 1;
	Window.TwoWay = false;
	Window.Open = false; // boarded up
	const Id Handle = S.H.AddCrossing(Window);
	EXPECT(S.H.IsCrossingConnected(Handle));
	S.AddCrowd(8, 100, 200, 420, 360);
	RunFor(S, 1);
	for (const Sim::Walker& W : S.Walkers)
	{
		EXPECT(S.H.Heading(W.Handle).Y > 600);
	}
	EXPECT(S.H.UpdateCrossing(Handle, true));
	int Together = 0;
	while (S.Now < 40 && S.Arrived() < 8)
	{
		S.Tick();
		for (const CrossingStart& C : S.H.Started())
		{
			EXPECT(C.Crossing == Handle && C.Kind == LinkKind::Window);
			EXPECT((C.To.Flat() - Inside.Flat()).Length() < 1);
			EXPECT((C.From.Flat() - Outside.Flat()).Length() < 31);
		}
		Together = std::max(Together, Count(S, AgentState::Crossing));
	}
	EXPECT_EQ(S.Arrived(), 8);
	EXPECT_EQ(S.Crossed, 8);
	EXPECT_EQ(Together, 1);
	S.Print("window");
}

TEST(CrossingsOnlyWorkForThoseWhoCan)
{
	Sim S(WindowHouse());
	S.AddPlayer({300, 400, 0});
	Crossing Drop;
	Drop.From = Outside;
	Drop.To = Inside;
	Drop.Kind = LinkKind::Drop;
	Drop.TwoWay = false;
	const Id Handle = S.H.AddCrossing(Drop);
	S.AddWalker({1500, 400, 0}); // on the wrong side of a one-way drop
	RunFor(S, 1);
	EXPECT(S.H.Heading(S.Walkers[0].Handle).Y > 600);

	S.H.RemoveCrossing(Handle);
	Drop.TwoWay = true;
	Drop.MaxRadius = 50;
	EXPECT(S.H.AddCrossing(Drop));
	EXPECT(S.H.AddCrossing(Drop));
	AgentSetup Other;
	Other.Position = {1500, 600, 0};
	Other.Kinds = LinkKinds(AllKinds & ~KindBit(LinkKind::Drop));
	const Id Clumsy = S.H.AddAgent(Other);
	Other.Kinds = AllKinds;
	Other.Radius = 60;
	const Id Fat = S.H.AddAgent(Other);
	RunFor(S, 1);
	EXPECT(S.H.Heading(S.Walkers[0].Handle).Y < 600);
	EXPECT(S.H.Heading(Clumsy).Y > 600);
	EXPECT(S.H.Heading(Fat).Y > 600);

	// Even one the whole surface was made for can be too wide for a window.
	Sim T(WindowHouse());
	T.AddPlayer({300, 400, 0});
	Drop.MaxRadius = 30;
	T.H.AddCrossing(Drop);
	T.AddWalker({1500, 400, 0}, 35);
	T.AddWalker({1500, 600, 0}, 28);
	RunFor(T, 1);
	EXPECT(T.H.Heading(T.Walkers[0].Handle).Y > 600);
	EXPECT(T.H.Heading(T.Walkers[1].Handle).Y < 600);
}

TEST(CrossingsSurviveEverythingThatCanGoWrong)
{
	HordeConfig Config;
	Config.CrossingTimeout = 3;
	Horde H(Config);
	const Level L = WindowHouse();
	H.SetGraph(MakeGraph(L));
	H.AddGoal({1700, 400, 0});
	Crossing Window;
	Window.From = Outside;
	Window.To = Inside;
	Window.MaxUsers = 1;
	const Id Handle = H.AddCrossing(Window);
	const auto Begin = [&]
	{
		AgentSetup Setup;
		Setup.Position = Outside;
		const Id Agent = H.AddAgent(Setup);
		int Ticks = 0;
		while (H.State(Agent) != AgentState::Crossing && ++Ticks < 60)
		{
			H.Tick(0.033f, 6000);
		}
		EXPECT(Ticks < 60);
		return Agent;
	};
	Id Agent = Begin();
	EXPECT(H.Velocity(Agent).Length() == 0);
	EXPECT(H.RemoveAgent(Agent)); // killed half way: the window is free again
	EXPECT(!H.FinishCrossing(Agent));

	Agent = Begin();
	EXPECT(H.FinishCrossing(Agent));
	EXPECT(!H.FinishCrossing(Agent));
	H.RemoveAgent(Agent);

	Agent = Begin(); // nobody ever finishes it
	int Again = 0;
	for (int I = 0; I < 100; ++I)
	{
		H.Tick(0.033f, 6000);
		Again += int(H.Started().size());
	}
	EXPECT_EQ(Again, 1); // given up after 3 s, then tried again
	H.RemoveAgent(Agent);

	Agent = Begin(); // the window disappears
	EXPECT(H.RemoveCrossing(Handle));
	EXPECT(H.FinishCrossing(Agent));
	H.MoveAgent(Agent, Outside, {});
	for (int I = 0; I < 10; ++I)
	{
		H.Tick(0.033f, 6000);
	}
	EXPECT(H.State(Agent) == AgentState::Travelling);
	EXPECT(H.Heading(Agent).Y > 600);

	H.AddCrossing(Window);
	H.RemoveAgent(Agent);
	Agent = Begin(); // the whole level is replaced
	H.SetGraph(MakeGraph(L));
	for (int I = 0; I < 30; ++I)
	{
		H.Tick(0.033f, 6000);
	}
	EXPECT(!H.IsChangingGraph());
	EXPECT(H.State(Agent) == AgentState::Crossing);
	H.MoveAgent(Agent, Inside, {});
	EXPECT(H.FinishCrossing(Agent));
	H.Tick(0.033f, 6000);
	H.Tick(0.033f, 6000);
	EXPECT(H.Heading(Agent).X > Inside.X);
}

TEST(HeldAgentsStandAndOthersGoRound)
{
	Sim S(Hall(2000, 600));
	S.bRemoveArrived = true;
	S.AddPlayer({1900, 300, 0});
	S.AddWalker({900, 300, 0});
	S.H.HoldAgent(S.Walkers[0].Handle, true); // stunned
	S.AddCrowd(12, 60, 200, 300, 500);
	while (S.Now < 25 && S.Arrived() < 12)
	{
		S.Tick();
	}
	EXPECT_EQ(S.Arrived(), 12);
	EXPECT((S.Walkers[0].P.Flat() - Vec2{900, 300}).Length() < 1);
	S.H.HoldAgent(S.Walkers[0].Handle, false);
	EXPECT(S.Run(10));
}

/** What another plugin sees that frees characters caught on something the navigation mesh does not know. */
TEST(WantedMoveTellsStuckFromWaiting)
{
	Sim S(Hall(2000, 600));
	S.AddPlayer({1900, 300, 0});
	S.AddWalker({300, 300, 0});
	const Id Agent = S.Walkers[0].Handle;
	Vec2 Velocity;
	Vec3 Next;
	float Remaining = 0;
	EXPECT(!S.H.WantedMove(Agent, Velocity, Next, Remaining)); // no route yet
	RunFor(S, 1);
	EXPECT(S.H.WantedMove(Agent, Velocity, Next, Remaining));
	EXPECT(Velocity.X > 280);
	EXPECT(Next.X > S.Walkers[0].P.X + 100);
	EXPECT_NEAR(Remaining, 1900 - S.Walkers[0].P.X, 60);

	// It runs into something that is not on the map. That is not waiting, however long it takes.
	const Vec3 Caught = S.Walkers[0].P;
	for (int I = 0; I < 90; ++I)
	{
		S.Tick();
		S.Walkers[0].P = Caught;
		S.Walkers[0].V = {};
	}
	EXPECT(S.H.WantedMove(Agent, Velocity, Next, Remaining));
	// Someone moves it aside. It still says where it wants to go, nobody runs into it, and it is not sent through windows.
	S.H.LendAgent(Agent, true);
	S.AddCrowd(6, 60, 240, 200, 400);
	for (int I = 0; I < 60; ++I)
	{
		S.Tick();
		S.Walkers[0].P = {Caught.X, Caught.Y - 2 * float(std::min(I, 40)), 0};
		S.Walkers[0].V = {0, I < 40 ? -60.f : 0};
		EXPECT(S.H.WantedMove(Agent, Velocity, Next, Remaining));
	}
	EXPECT(S.H.GoalOf(Agent) == S.Players[0]);
	// Not even with somebody right in front of it: whoever moves it knows what to do about that.
	S.AddWalker({S.Walkers[0].P.X + 72, S.Walkers[0].P.Y, 0});
	S.H.HoldAgent(S.Walkers.back().Handle, true);
	for (int I = 0; I < 30; ++I)
	{
		S.Tick();
		S.Walkers[0].V = {};
		EXPECT(S.H.WantedMove(Agent, Velocity, Next, Remaining) && Velocity.Length() > 50 && Velocity.X > 0);
	}
	S.H.RemoveAgent(S.Walkers.back().Handle);
	S.Walkers.pop_back();
	S.H.LendAgent(Agent, false);
	RunFor(S, 9);
	EXPECT(S.H.State(Agent) == AgentState::InReach || S.H.State(Agent) == AgentState::Engaging);

	// Those with a place want nothing more, nor do those that are held, or the end of a queue.
	for (const Sim::Walker& W : S.Walkers)
	{
		EXPECT(S.H.State(W.Handle) != AgentState::InReach || !S.H.WantedMove(W.Handle, Velocity, Next, Remaining));
	}
	Sim Q(TwoDoors(false));
	Q.AddPlayer({2200, 180, 0});
	Q.AddCrowd(12, 700, 100, 1000, 340);
	const Id Plug = Q.H.AddAgent({{1200, 180, 0}, 80, 0}); // stands in the only door
	Sim::Walker Fat;
	Fat.Handle = Plug;
	Fat.P = {1200, 180, 0};
	Fat.Radius = 80;
	Fat.Speed = 0;
	Q.Walkers.push_back(Fat);
	Q.H.HoldAgent(Plug, true);
	RunFor(Q, 12);
	int Pushing = 0;
	for (const Sim::Walker& W : Q.Walkers)
	{
		Pushing += Q.H.WantedMove(W.Handle, Velocity, Next, Remaining);
	}
	EXPECT(Pushing <= 1);
	Q.H.HoldAgent(Q.Walkers[0].Handle, true);
	Q.Walkers.pop_back();
	Q.H.RemoveAgent(Plug);
	RunFor(Q, 0.5);
	EXPECT(!Q.H.WantedMove(Q.Walkers[0].Handle, Velocity, Next, Remaining));
	EXPECT(Remaining >= 0); // It waits, that is all.
	EXPECT(!Q.H.WantedMove(0, Velocity, Next, Remaining));
	EXPECT(Remaining < 0);
	EXPECT(!Q.H.LendAgent(0, true));

	// Shut in, there is nothing to wait for.
	Sim N(TwoDoors(false));
	N.AddPlayer({2200, 180, 0});
	N.AddWalker({400, 600, 0});
	const Id Door = N.H.AddGate({{1200, 100, 0}, {1200, 260, 0}, 220, true, 0});
	RunFor(N, 1);
	EXPECT(N.H.WantedMove(N.Walkers[0].Handle, Velocity, Next, Remaining) && Remaining > 500);
	N.H.UpdateGate(Door, false);
	RunFor(N, 1);
	EXPECT(!N.H.WantedMove(N.Walkers[0].Handle, Velocity, Next, Remaining) && Remaining < 0);
	N.H.HoldAgent(N.Walkers[0].Handle, true);
	EXPECT(!N.H.WantedMove(N.Walkers[0].Handle, Velocity, Next, Remaining) && Remaining >= 0);

	// Whoever moves it now is not to be surprised by a jump through a window.
	Sim W(WindowHouse());
	W.AddPlayer({1700, 400, 0});
	Crossing Window;
	Window.From = Outside;
	Window.To = Inside;
	W.H.AddCrossing(Window);
	W.AddWalker(Outside);
	W.H.LendAgent(W.Walkers[0].Handle, true);
	W.Acceleration = 1;
	RunFor(W, 2);
	EXPECT_EQ(W.Crossed, 0);
	EXPECT(W.H.State(W.Walkers[0].Handle) == AgentState::Travelling);
	W.H.LendAgent(W.Walkers[0].Handle, false);
	RunFor(W, 2);
	EXPECT_EQ(W.Crossed, 1);
}

/** Also those that are nearer to their goal, for whom any other agent would make way. */
TEST(OthersGoRoundLentAgents)
{
	Sim S(Hall(3000, 600));
	S.AddPlayer({200, 300, 0});
	S.AddPlayer({2900, 300, 0});
	S.AddWalker({700, 300, 0});
	const Id Lent = S.Walkers[0].Handle;
	S.H.AssignGoal(Lent, S.Players[1]);
	S.H.LendAgent(Lent, true);
	S.AddCrowd(14, 900, 100, 1400, 500);
	for (std::size_t I = 1; I < S.Walkers.size(); ++I)
	{
		S.H.AssignGoal(S.Walkers[I].Handle, S.Players[0]);
	}
	float Least = 1e9f;
	while (S.Now < 4)
	{
		S.Tick();
		S.Walkers[0].P = {700, 300, 0};
		S.Walkers[0].V = {};
		for (std::size_t I = 1; I < S.Walkers.size(); ++I)
		{
			Least = std::min(Least, (S.Walkers[I].P.Flat() - Vec2{700, 300}).Length() - 70);
		}
	}
	std::printf("     least distance %.1f cm\n", Least);
	EXPECT(Least > 4);
	for (std::size_t I = 1; I < S.Walkers.size(); ++I)
	{
		EXPECT(S.Walkers[I].P.X < 650);
	}
}

TEST(OneSharedFieldLeadsToTheNearestPlayer)
{
	HordeConfig Config;
	Config.bSharedField = true;
	Sim S(Hall(3000, 1000), Config);
	S.AddPlayer({200, 500, 0});
	S.AddPlayer({2800, 500, 0});
	S.AddCrowd(6, 700, 300, 900, 500);
	S.AddCrowd(6, 2000, 300, 2200, 500);
	RunFor(S, 1);
	for (int I = 0; I < 12; ++I)
	{
		EXPECT_EQ(S.H.GoalOf(S.Walkers[I].Handle), S.Players[I < 6 ? 0 : 1]);
	}
	EXPECT(S.Run(12));
	S.H.SetGoal(S.Players[0], false, 0);
	RunFor(S, 1);
	EXPECT_EQ(S.H.Pursuers(S.Players[1]), 12);
}

TEST(ANewGraphTakesOverWithoutAPause)
{
	Sim S(TwoDoors(false));
	S.bRemoveArrived = true;
	S.AddPlayer({2200, 180, 0});
	const Id Door = S.H.AddGate({{1200, 100, 0}, {1200, 260, 0}, 220, true, 0});
	S.AddCrowd(40, 60, 60, 700, 500);
	RunFor(S, 3);
	S.L = TwoDoors(true); // a wall was blown up: there is another way now
	S.H.SetGraph(MakeGraph(S.L));
	EXPECT(S.H.IsChangingGraph());
	S.Budget = 300;
	int Ticks = 0;
	while (S.H.IsChangingGraph() && Ticks < 60)
	{
		S.Tick();
		++Ticks;
		EXPECT(Count(S, AgentState::Idle) + Count(S, AgentState::NoRoute) == 0);
	}
	EXPECT(Ticks > 1 && Ticks < 60);
	S.H.UpdateGate(Door, false); // still attached
	S.L.Wall(1200, 100, 1200, 260);
	EXPECT(S.H.IsGateConnected(Door));
	EXPECT(S.Run(60));
	std::printf("     new graph took over after %d ticks at 300 units\n", Ticks);

	S.AddWalker({200, 200, 0});
	S.H.SetGraph(nullptr);
	S.Tick();
	EXPECT(S.H.Velocity(S.Walkers.back().Handle).Length() == 0);
	S.H.SetGraph(MakeGraph(S.L));
	EXPECT(S.Run(30));
}

TEST(SameInputGivesTheSameHorde)
{
	const auto Trace = []
	{
		Sim S(TwoDoors(true));
		S.AddPlayer({2200, 180, 0});
		S.AddPlayer({2200, 1000, 0});
		S.AddCrowd(40, 60, 60, 700, 500);
		const Id Door = S.H.AddGate({{1200, 100, 0}, {1200, 260, 0}, 220, true, 0});
		std::vector<float> Result;
		for (int I = 0; I < 400; ++I)
		{
			S.PlayerAt[0].Y += 1;
			S.H.UpdateGate(Door, I / 100 % 2 == 0);
			S.Tick();
			for (const Sim::Walker& W : S.Walkers)
			{
				Result.push_back(W.P.X);
				Result.push_back(W.P.Y);
			}
		}
		return Result;
	};
	EXPECT(Trace() == Trace());
}

TEST(NonsenseIsRefusedAndHarmless)
{
	const float Nan = std::nanf(""), Inf = INFINITY;
	HordeConfig Bad;
	Bad.LookAhead = Nan;
	Bad.WallMargin = -5;
	Bad.LaneSpread = Inf;
	Bad.PlaceSpacing = 0;
	Bad.SurroundDistance = -100;
	Bad.Rings = 1 << 30;
	Bad.Congestion = Nan;
	Bad.CongestionMemory = 0;
	Bad.CrossingTimeout = -1;
	Horde H(Bad);
	H.Tick(0.1f, 1000); // no graph yet
	EXPECT(H.AddGoal({Nan, 0, 0}) == 0);
	AgentSetup Setup;
	Setup.Position = {0, Inf, 0};
	EXPECT(H.AddAgent(Setup) == 0);
	Setup.Position = {200, 200, 0};
	for (const float Radius : {0.f, -3.f, Nan, Inf})
	{
		Setup.Radius = Radius;
		EXPECT(H.AddAgent(Setup) == 0);
	}
	Setup.Radius = 35;
	Setup.MaxSpeed = Nan;
	EXPECT(H.AddAgent(Setup) == 0);
	Setup.MaxSpeed = -100;
	const Id Slug = H.AddAgent(Setup);
	Setup.MaxSpeed = 300;
	const Id Agent = H.AddAgent(Setup), Twin = H.AddAgent(Setup);
	Setup.Position = {1e30f, -1e30f, 1e30f};
	const Id Lost = H.AddAgent(Setup);
	const Id Goal = H.AddGoal({1700, 400, 0}), FarGoal = H.AddGoal({-1e30f, 1e30f, 0});
	EXPECT(Slug && Agent && Twin && Lost && Goal && FarGoal);
	H.AddGate({{Nan, 0, 0}, {0, 0, 0}, 100, true, 0});
	H.AddGate({{100, 100, 0}, {100, 100, 0}, -5, false, Nan});
	Crossing Broken;
	Broken.From = {Nan, 0, 0};
	Broken.To = {Inf, 0, 0};
	Broken.MaxUsers = -4;
	Broken.Penalty = -1e30f;
	const Id Way = H.AddCrossing(Broken);
	EXPECT(!H.IsCrossingConnected(Way));
	H.SetGraph(Graph::Build({}, {}));
	H.Tick(0.1f, 1000);
	H.SetGraph(MakeGraph(WindowHouse()));
	for (const float Dt : {0.f, -1.f, Nan, Inf, 1e9f, 1e-9f})
	{
		H.Tick(Dt, 1000);
	}
	H.Tick(0.1f, -5);
	H.Tick(0.1f, 0);
	for (int I = 0; I < 50; ++I)
	{
		H.Tick(0.1f, 1 << 30);
	}
	EXPECT(H.State(Agent) == AgentState::Travelling);
	EXPECT(H.Velocity(Agent).Length() > 0);
	EXPECT(H.Velocity(Agent).Dot(H.Velocity(Twin)) < H.Velocity(Agent).Length() * 299); // not on top of each other for ever
	EXPECT(H.Velocity(Slug).Length() == 0);
	EXPECT(H.Velocity(Lost).Length() == 0);
	EXPECT(!H.MoveAgent(Agent, {Nan, 0, 0}, {}));
	EXPECT(H.MoveAgent(Agent, {300, 300, 0}, {Nan, Inf}));
	EXPECT(!H.SetSpeed(Agent, Nan));
	H.Tick(0.1f, 1000);
	EXPECT(std::isfinite(H.Velocity(Agent).X) && std::isfinite(H.Velocity(Agent).Y));

	for (const Id Stale : {Id(0), Id(~0u), Id(0x7fff0000u), Id(Agent + 0x10000)})
	{
		EXPECT(!H.MoveAgent(Stale, {}, {}) && !H.RemoveAgent(Stale) && !H.HoldAgent(Stale, true) && !H.FinishCrossing(Stale));
		EXPECT(!H.AssignGoal(Stale, Goal) && !H.AssignGoal(Agent, Stale ? Stale : Id(77)));
		EXPECT(!H.MoveGoal(Stale, {}) && !H.RemoveGoal(Stale) && !H.SetGoal(Stale, true, 0));
		EXPECT(!H.UpdateGate(Stale, true) && !H.RemoveGate(Stale) && !H.UpdateCrossing(Stale, true) && !H.RemoveCrossing(Stale));
		EXPECT(H.State(Stale) == AgentState::Idle && H.GoalOf(Stale) == 0 && H.Remaining(Stale) == 0);
	}
	EXPECT(H.RemoveAgent(Agent));
	EXPECT(!H.RemoveAgent(Agent));
	Setup.Position = {200, 200, 0};
	EXPECT(H.AddAgent(Setup) != Agent); // same slot, other handle
}

/** Everything is added, changed and removed at random while the horde runs. */
TEST(RandomUseKeepsTheBooksStraight)
{
	for (std::uint32_t Seed = 1; Seed <= (Slow ? 1u : 6u); ++Seed)
	{
		Dice D(Seed * 77);
		const Level L = RandomRooms(D, 3, 3, 600);
		Horde H;
		H.SetGraph(MakeGraph(L));
		std::vector<Id> Agents, Goals, Gates, Ways;
		const auto Anywhere = [&] { return Vec3{D.Real(-100, 1900), D.Real(-100, 1900), D.Real(-50, 50)}; };
		const auto Any = [&](const std::vector<Id>& From) { return From.empty() ? Id(5) : From[D.Int(0, int(From.size()) - 1)]; };
		const auto Drop = [&](std::vector<Id>& From, Id Handle) { From.erase(std::remove(From.begin(), From.end(), Handle), From.end()); };
		for (int Step = 0; Step < 700; ++Step)
		{
			AgentSetup Setup;
			Setup.Position = Anywhere();
			Setup.Radius = D.Real(20, 80);
			Setup.Kinds = LinkKinds(D.Int(0, 255));
			Crossing Way;
			Way.From = Anywhere();
			Way.To = Anywhere();
			Way.Kind = LinkKind(D.Int(int(LinkKind::Drop), int(LinkKind::Window)));
			switch (D.Int(0, 15))
			{
			case 0: case 1: case 2: Agents.push_back(H.AddAgent(Setup)); break;
			case 3: { const Id Gone = Any(Agents); H.RemoveAgent(Gone); Drop(Agents, Gone); break; }
			case 4: if (Goals.size() < 6) { Goals.push_back(H.AddGoal(Anywhere())); } break;
			case 5: if (D.Int(0, 3) == 0) { const Id Gone = Any(Goals); H.RemoveGoal(Gone); Drop(Goals, Gone); } break;
			case 6: H.SetGoal(Any(Goals), D.Int(0, 3) > 0, D.Real(-500, 500)); break;
			case 7: Gates.push_back(H.AddGate({Anywhere(), Anywhere(), 200, D.Int(0, 1) == 0, D.Real(0, 500)})); break;
			case 8: H.UpdateGate(Any(Gates), D.Int(0, 1) == 0); break;
			case 9: { const Id Gone = Any(Gates); H.RemoveGate(Gone); Drop(Gates, Gone); break; }
			case 10: Ways.push_back(H.AddCrossing(Way)); break;
			case 11: H.UpdateCrossing(Any(Ways), D.Int(0, 1) == 0); break;
			case 12: { const Id Gone = Any(Ways); H.RemoveCrossing(Gone); Drop(Ways, Gone); break; }
			case 13: H.HoldAgent(Any(Agents), D.Int(0, 1) == 0); break;
			case 14: H.AssignGoal(Any(Agents), D.Int(0, 1) ? Any(Goals) : 0); break;
			default: if (D.Int(0, 20) == 0) { H.SetGraph(MakeGraph(L)); } break;
			}
			for (const Id Goal : Goals)
			{
				H.MoveGoal(Goal, Anywhere());
			}
			H.Tick(D.Real(0.005f, 0.1f), D.Int(0, 3000));
			for (const CrossingStart& C : H.Started())
			{
				if (D.Int(0, 1))
				{
					H.MoveAgent(C.Agent, C.To, {});
					H.FinishCrossing(C.Agent);
				}
			}
			int Chasing = 0, Chased = 0;
			for (const Id Agent : Agents)
			{
				const Vec2 V = H.Velocity(Agent);
				EXPECT(std::isfinite(V.X) && std::isfinite(V.Y) && V.Length() < 300.5f);
				Chasing += H.GoalOf(Agent) != 0;
			}
			for (const Id Goal : Goals)
			{
				Chased += H.Pursuers(Goal);
			}
			EXPECT_EQ(Chasing, Chased);
			EXPECT_EQ(H.AgentCount(), int(Agents.size()));
		}
	}
}
