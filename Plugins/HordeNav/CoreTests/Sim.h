// Moves capsules the way a character movement component does: they accelerate, collide and slide.
#pragma once

#include "Core/HordeNavHorde.h"
#include "TestLevel.h"

#include <ctime>
#include <span>

struct Sim
{
	struct Walker
	{
		Id Handle = 0;
		Vec3 P;
		Vec2 V;
		float Radius = 35, Speed = 300;
		bool bArrived = false;
		float Flight = 0;
		/** Seconds since it last moved. */
		float Since = 0;
	};

	Level L;
	Horde H;
	std::vector<Walker> Walkers;
	std::vector<Id> Players;
	std::vector<Vec3> PlayerAt;
	double Now = 0;
	float Step = 1.f / 30;
	int Budget = 6000;
	/** Characters take time to change speed. Without, they move exactly as told. */
	float Acceleration = 2048;
	/** Take agents away once they get to a player, as if killed. */
	bool bRemoveArrived = false;
	float ArriveDistance = 160;
	/** Whether agents bump into each other and into players. */
	bool bBodies = true;
	/** Characters move this seldom, as when their tick rate is lowered. Zero: every tick. */
	float Interval = 0;
	/** Seconds a crossing takes. */
	float FlightTime = 1;
	float PlayerRadius = 35;
	/** Closest that an agent got to the middle of a player on its floor, beyond both radii. */
	float LeastToPlayer = 1e9f;

	/** Ticks in which someone touched a wall by itself, and because someone else was in the way. */
	int Scrapes = 0, Squeezes = 0, WalkerTicks = 0;
	/** Least distance to a wall beyond the radius that a move led to, before the wall stopped it. */
	float LeastGap = 1e9f;
	/** Longest time between two arrivals while more than ten are still on their way. */
	double Lull = 0, LastArrival = 0;
	/** Processor time in microseconds, so that a busy machine does not count. */
	std::vector<float> TickTimes;
	int Crossed = 0;

	explicit Sim(Level InLevel, HordeConfig Config = {}, float NavRadius = 35) : L(std::move(InLevel)), H(Config)
	{
		H.SetGraph(MakeGraph(L, NavRadius));
	}

	void AddPlayer(Vec3 P)
	{
		Players.push_back(H.AddGoal(P, PlayerRadius));
		PlayerAt.push_back(P);
	}
	void AddWalker(Vec3 P, float Radius = 35, float Speed = 300)
	{
		AgentSetup Setup;
		Setup.Position = P;
		Setup.Radius = Radius;
		Setup.MaxSpeed = Speed;
		Walker W;
		W.Handle = H.AddAgent(Setup);
		W.P = P;
		W.Radius = Radius;
		W.Speed = Speed;
		W.Since = Interval * float(Walkers.size() % 7) / 7;
		Walkers.push_back(W);
	}
	/** Fills a rectangle with agents in a loose grid. */
	void AddCrowd(int Count, float X0, float Y0, float X1, float Y1, float Z = 0, float Spacing = 80)
	{
		for (float Y = Y0; Y <= Y1; Y += Spacing)
		{
			for (float X = X0; X <= X1 && Count > 0; X += Spacing, --Count)
			{
				AddWalker({X, Y, Z});
			}
		}
		EXPECT_EQ(Count, 0);
	}

	float GroundAt(Vec3 P) const
	{
		float Best = 1e9f;
		for (const Level::Floor& F : L.Floors)
		{
			if (P.X >= F.X0 && P.X <= F.X1 && P.Y >= F.Y0 && P.Y <= F.Y1 && std::fabs(F.Height(P.X, P.Y) - P.Z) < std::fabs(Best - P.Z))
			{
				Best = F.Height(P.X, P.Y);
			}
		}
		return Best > 1e8f ? P.Z : Best;
	}

	void Collide(Walker& W, Vec2 Move)
	{
		bool bBumped = false;
		for (int Try = 0; Try < 3 && Move.LengthSq() > 1e-4f; ++Try)
		{
			float First = 1;
			Vec2 Normal;
			const auto Hit = [&](Vec3 Other, float R)
			{
				const Vec2 D = Other.Flat() - W.P.Flat();
				const float Near2 = R + 40 + Move.Length(), Into = Move.Dot(D);
				if (std::fabs(D.X) > Near2 || std::fabs(D.Y) > Near2 || std::fabs(Other.Z - W.P.Z) > 150 || Into <= 0)
				{
					return;
				}
				const float A = Move.LengthSq(), C = D.LengthSq() - R * R, Disc = Into * Into - A * C;
				const float T = Disc < 0 ? 1 : std::max(0.f, (Into - std::sqrt(Disc)) / A);
				if (T < First)
				{
					First = T;
					Normal = D.Unit();
				}
			};
			for (const Walker& O : bBodies ? std::span<const Walker>(Walkers) : std::span<const Walker>())
			{
				if (&O != &W && O.Handle && O.Flight <= 0)
				{
					Hit(O.P, O.Radius + W.Radius);
				}
			}
			for (const Vec3 P : bBodies ? std::span<const Vec3>(PlayerAt) : std::span<const Vec3>())
			{
				Hit(P, PlayerRadius + W.Radius);
			}
			W.P.X += Move.X * First;
			W.P.Y += Move.Y * First;
			Move = Move * (1 - First);
			if (First < 1)
			{
				bBumped = true;
				Move = Move - Normal * std::max(0.f, Move.Dot(Normal));
				W.V = W.V - Normal * std::max(0.f, W.V.Dot(Normal));
			}
		}
		// Before the wall pushes back, or this would only show that the simulation keeps them out.
		LeastGap = std::min(LeastGap, L.Gap(W.P) - W.Radius);
		bool bTouched = false;
		for (int Pass = 0; Pass < 3; ++Pass)
		{
			for (const Level::Solid& S : L.Walls)
			{
				if (!L.Stands(S, W.P.Z))
				{
					continue;
				}
				const Vec2 Q = S.A + (S.B - S.A) * NearestOnSegment(W.P.Flat(), S.A, S.B), Out = W.P.Flat() - Q;
				const float Gap = Out.Length() - W.Radius;
				if (Gap < 0)
				{
					bTouched = bTouched || Gap < -0.01f;
					const Vec2 N = Out.Unit();
					W.P.X -= N.X * Gap;
					W.P.Y -= N.Y * Gap;
					W.V = W.V - N * std::min(0.f, W.V.Dot(N));
				}
			}
		}
		++WalkerTicks;
		Scrapes += bTouched && !bBumped;
		Squeezes += bTouched && bBumped;
		W.P.Z = GroundAt(W.P);
	}

	void Tick()
	{
		Now += Step;
		for (std::size_t I = 0; I < Players.size(); ++I)
		{
			H.MoveGoal(Players[I], PlayerAt[I]);
		}
		for (const Walker& W : Walkers)
		{
			if (W.Handle)
			{
				H.MoveAgent(W.Handle, W.P, W.V);
				H.SetSpeed(W.Handle, W.Speed, Interval);
			}
		}
		const std::clock_t Start = std::clock();
		H.Tick(Step, Budget);
		TickTimes.push_back(float(std::clock() - Start) * 1e6f / float(CLOCKS_PER_SEC));
		for (const CrossingStart& C : H.Started())
		{
			for (Walker& W : Walkers)
			{
				if (W.Handle == C.Agent)
				{
					W.Flight = FlightTime;
				}
			}
		}
		for (Walker& W : Walkers)
		{
			if (!W.Handle)
			{
				continue;
			}
			if (W.Flight > 0)
			{
				W.Flight -= Step;
				if (W.Flight <= 0)
				{
					W.P = H.Landing(W.Handle);
					W.V = {};
					++Crossed;
					H.FinishCrossing(W.Handle);
				}
				continue;
			}
			W.Since += Step;
			if (W.Since < Interval)
			{
				continue;
			}
			const Vec2 Wish = H.Velocity(W.Handle), Change = Wish - W.V;
			const float Most = Acceleration * W.Since;
			W.V = Acceleration <= 0 || Change.Length() <= Most ? Wish : W.V + Change.Unit() * Most;
			Collide(W, W.V * W.Since);
			W.Since = 0;
			for (const Vec3 P : PlayerAt)
			{
				LeastToPlayer = std::abs(P.Z - W.P.Z) < 150 ? std::min(LeastToPlayer, (P.Flat() - W.P.Flat()).Length() - W.Radius - PlayerRadius) : LeastToPlayer;
				if (!W.bArrived && (P.Flat() - W.P.Flat()).Length() < ArriveDistance && std::fabs(P.Z - W.P.Z) < 100)
				{
					W.bArrived = true;
					Lull = std::max(Lull, LastArrival > 0 && int(Walkers.size()) - Arrived() > 10 ? Now - LastArrival : 0);
					LastArrival = Now;
					if (bRemoveArrived)
					{
						H.RemoveAgent(W.Handle);
						W.Handle = 0;
						break;
					}
				}
			}
		}
	}

	int Arrived() const
	{
		int Count = 0;
		for (const Walker& W : Walkers)
		{
			Count += W.bArrived;
		}
		return Count;
	}
	/** Runs until everyone has arrived. */
	bool Run(double Limit)
	{
		const double End = Now + Limit;
		while (Now < End && Arrived() < int(Walkers.size()))
		{
			Tick();
		}
		return Arrived() == int(Walkers.size());
	}
	/** Practically nobody walked along a wall touching it, and nobody ran into one: a few centimetres are momentum, and others pushing. */
	void ExpectCleanWalls() const
	{
		EXPECT(LeastGap > -4);
		EXPECT(Scrapes <= 1 + WalkerTicks / 2000);
	}
	/** Tick time that this share of ticks stays under. */
	float TickTime(double Share) const
	{
		std::vector<float> Sorted = TickTimes;
		std::sort(Sorted.begin(), Sorted.end());
		return Sorted.empty() ? 0 : Sorted[std::size_t(Share * double(Sorted.size() - 1))];
	}
	void Print(const char* Name) const
	{
		std::printf("     %s: %d of %d arrived in %.1f s, longest lull %.1f s, walls touched %d alone %d pushed, least gap %.1f cm, tick median %.0f us 99%% under %.0f us\n",
			Name, Arrived(), int(Walkers.size()), Now, Lull, Scrapes, Squeezes, LeastGap, TickTime(0.5), TickTime(0.99));
	}
};

/** Two rooms and two doors. The player is right behind the near one. */
inline Level TwoDoors(bool bFarDoor)
{
	Level L;
	L.Room(0, 0, 2400, 1200);
	L.WallY(0, 1200, 1200, bFarDoor ? std::vector<std::pair<float, float>>{{100, 260}, {900, 1060}} : std::vector<std::pair<float, float>>{{100, 260}});
	return L;
}
