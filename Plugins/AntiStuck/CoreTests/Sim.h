// A 2.5D world for the tests: upright cylinders with a step height that slide along walls, walk
// up steps, fall and jump, as a character movement component does, and follow a path as Unreal's
// path following does. The navmesh is deliberately less exact than the world: it may assume a
// thinner body, a higher step, or not know about an obstacle at all.
#pragma once

#include "Core/Unsticker.h"

#include <algorithm>
#include <memory>
#include <queue>

namespace sim
{
using namespace reuse::antistuck;

struct Random
{
	std::uint64_t State;
	explicit Random(std::uint64_t Seed) : State(Seed * 0x9E3779B97F4A7C15ull + 1) {}
	std::uint32_t Next() { State ^= State << 13; State ^= State >> 7; State ^= State << 17; return static_cast<std::uint32_t>(State >> 32); }
	double In(double Low, double High) { return Low + (High - Low) * (Next() / 4294967296.0); }
	int Below(int N) { return static_cast<int>(Next() % static_cast<std::uint32_t>(N)); }
};

struct Box
{
	Vec Center;
	double HalfX, HalfY, Yaw, Bottom, Top;
	bool bNav = true;
	std::string Name = "Box";

	Vec Local(const Vec& P) const
	{
		const double C = std::cos(Yaw), S = std::sin(Yaw), X = P.X - Center.X, Y = P.Y - Center.Y;
		return {X * C + Y * S, -X * S + Y * C, P.Z};
	}
	Vec World(const Vec& V) const
	{
		const double C = std::cos(Yaw), S = std::sin(Yaw);
		return {V.X * C - V.Y * S, V.X * S + V.Y * C, 0};
	}
	double Distance(const Vec& P) const
	{
		const Vec L = Local(P);
		return std::hypot(std::max(0.0, std::fabs(L.X) - HalfX), std::max(0.0, std::fabs(L.Y) - HalfY));
	}
	bool Spans(double Low, double High) const { return Low < Top - 1e-3 && High > Bottom + 1e-3; }
};

/** First contact of a moving disc with a rectangle, as a fraction of the way; > 1 when there is none. */
inline double SweepDisc(const Box& B, const Vec& From, const Vec& Way, double Radius, Vec& Normal)
{
	const Vec P = B.Local(From), E = B.Local(From + Way), D = E - P;
	double Best = 2;
	Vec N;
	const auto Take = [&](double T, const Vec& Candidate)
	{
		if (T < Best && T >= -1e-9 && D.Dot2(Candidate) < -1e-12)
		{
			Best = std::max(0.0, T);
			N = Candidate;
		}
	};
	for (const double Sign : {1.0, -1.0})
	{
		if (std::fabs(D.X) > 1e-12)
		{
			const double T = (Sign * (B.HalfX + Radius) - P.X) / D.X;
			if (std::fabs(P.Y + D.Y * T) <= B.HalfY) { Take(T, {Sign, 0, 0}); }
		}
		if (std::fabs(D.Y) > 1e-12)
		{
			const double T = (Sign * (B.HalfY + Radius) - P.Y) / D.Y;
			if (std::fabs(P.X + D.X * T) <= B.HalfX) { Take(T, {0, Sign, 0}); }
		}
		for (const double Other : {1.0, -1.0})
		{
			const Vec C{Sign * B.HalfX, Other * B.HalfY, 0}, M = P - C;
			const double AA = D.Dot2(D), BB = M.Dot2(D), CC = M.Dot2(M) - Radius * Radius, Disc = BB * BB - AA * CC;
			if (AA > 1e-12 && Disc >= 0)
			{
				const double T = (-BB - std::sqrt(Disc)) / AA;
				Take(T, (M + D * T).Unit2());
			}
		}
	}
	// Already touching or slightly inside: only movement deeper into it is a contact.
	if (B.Distance(From) < Radius - 1e-6)
	{
		const Vec Q{std::clamp(P.X, -B.HalfX, B.HalfX), std::clamp(P.Y, -B.HalfY, B.HalfY), 0};
		Vec Out = Vec{P.X - Q.X, P.Y - Q.Y, 0}.Unit2();
		if (Out.Length2() < 0.5)
		{
			Out = B.HalfX - std::fabs(P.X) < B.HalfY - std::fabs(P.Y) ? Vec{P.X < 0 ? -1.0 : 1.0, 0, 0} : Vec{0, P.Y < 0 ? -1.0 : 1.0, 0};
		}
		if (D.Dot2(Out) < 0) { Best = 0; N = Out; }
	}
	Normal = B.World(N);
	return Best;
}

struct NavSettings
{
	double Radius = 34, Step = 45, Cell = 25;
};

struct Level
{
	std::vector<Box> Boxes;
	double MinX = -600, MaxX = 600, MinY = -400, MaxY = 400;
	NavSettings Nav;

	struct Surface { double Z; int Cell; };
	std::vector<std::vector<int>> CellSurfaces;
	std::vector<Surface> Surfaces;
	int NX = 0, NY = 0;

	Box& Add(double X, double Y, double HalfX, double HalfY, double Top, double Yaw = 0, double Bottom = 0)
	{
		Boxes.push_back({{X, Y, 0}, HalfX, HalfY, Yaw, Bottom, Top});
		return Boxes.back();
	}
	void Fence()
	{
		const double CX = 0.5 * (MinX + MaxX), CY = 0.5 * (MinY + MaxY), HX = 0.5 * (MaxX - MinX), HY = 0.5 * (MaxY - MinY);
		Add(CX, MinY - 20, HX + 40, 20, 400); Add(CX, MaxY + 20, HX + 40, 20, 400);
		Add(MinX - 20, CY, 20, HY + 40, 400); Add(MaxX + 20, CY, 20, HY + 40, 400);
	}

	bool FloorUnder(const Vec& P, double Up, double Down, Vec& Floor) const
	{
		double Best = 0;
		for (const Box& B : Boxes)
		{
			if (B.Distance(P) > 0) { continue; }
			if (P.Z + Up > B.Bottom && P.Z + Up < B.Top) { return false; }
			if (B.Top <= P.Z + Up) { Best = std::max(Best, B.Top); }
		}
		Floor = {P.X, P.Y, Best};
		return Best >= P.Z - Down;
	}
	bool Free(const Vec& P, double Radius, double Low, double High, bool bNavOnly = false) const
	{
		return std::none_of(Boxes.begin(), Boxes.end(), [&](const Box& B)
		{
			return (B.bNav || !bNavOnly) && B.Spans(Low, High) && B.Distance(P) < Radius;
		});
	}
	bool SightClear(const Vec& A, const Vec& B) const
	{
		for (const Box& O : Boxes)
		{
			const Vec P = O.Local(A), D = O.Local(B) - P;
			double T0 = 0, T1 = 1;
			const auto Clip = [&](double From, double Way, double Low, double High)
			{
				if (std::fabs(Way) < 1e-12) { if (From < Low || From > High) { T1 = -1; } return; }
				const double X = (Low - From) / Way, Y = (High - From) / Way;
				T0 = std::max(T0, std::min(X, Y)); T1 = std::min(T1, std::max(X, Y));
			};
			Clip(P.X, D.X, -O.HalfX, O.HalfX); Clip(P.Y, D.Y, -O.HalfY, O.HalfY); Clip(A.Z, B.Z - A.Z, O.Bottom, O.Top);
			if (T0 <= T1) { return false; }
		}
		return true;
	}

	Vec CellCenter(int C) const { return {MinX + (C % NX + 0.5) * Nav.Cell, MinY + (C / NX + 0.5) * Nav.Cell, 0}; }
	void BuildNav()
	{
		NX = static_cast<int>((MaxX - MinX) / Nav.Cell); NY = static_cast<int>((MaxY - MinY) / Nav.Cell);
		CellSurfaces.assign(static_cast<std::size_t>(NX * NY), {});
		Surfaces.clear();
		for (int C = 0; C < NX * NY; ++C)
		{
			const Vec P = CellCenter(C);
			std::vector<double> Tops{0};
			for (const Box& B : Boxes) { if (B.bNav && B.Distance(P) <= 0) { Tops.push_back(B.Top); } }
			for (const double Z : Tops)
			{
				if (Free(P, Nav.Radius, Z + Nav.Step, Z + 170, true) && Free(P, 0.1, Z + 1, Z + 170, true))
				{
					CellSurfaces[static_cast<std::size_t>(C)].push_back(static_cast<int>(Surfaces.size()));
					Surfaces.push_back({Z, C});
				}
			}
		}
	}
	Vec SurfacePoint(int S) const
	{
		Vec P = CellCenter(Surfaces[static_cast<std::size_t>(S)].Cell);
		P.Z = Surfaces[static_cast<std::size_t>(S)].Z;
		return P;
	}
	int CellAt(double X, double Y) const
	{
		const int I = static_cast<int>(std::floor((X - MinX) / Nav.Cell)), J = static_cast<int>(std::floor((Y - MinY) / Nav.Cell));
		return I < 0 || J < 0 || I >= NX || J >= NY ? -1 : J * NX + I;
	}
	int NearestSurface(const Vec& P, double Reach) const
	{
		const int R = static_cast<int>(std::ceil(Reach / Nav.Cell)) + 1;
		int Best = -1;
		double BestDistance = Reach + 0.71 * Nav.Cell;
		for (int J = -R; J <= R; ++J)
		{
			for (int I = -R; I <= R; ++I)
			{
				const int C = CellAt(P.X + I * Nav.Cell, P.Y + J * Nav.Cell);
				if (C < 0) { continue; }
				for (const int S : CellSurfaces[static_cast<std::size_t>(C)])
				{
					const Vec D = SurfacePoint(S) - P;
					if (std::fabs(D.Z) <= std::clamp(Reach, 60.0, 200.0) && D.Length2() + std::fabs(D.Z) < BestDistance)
					{
						BestDistance = D.Length2() + std::fabs(D.Z);
						Best = S;
					}
				}
			}
		}
		return Best;
	}
	bool NavLine(const Vec& A, const Vec& B) const
	{
		const int N = std::max(1, static_cast<int>((B - A).Length2() / 12));
		double Z = A.Z;
		for (int I = 0; I <= N; ++I)
		{
			const Vec P = A + (B - A) * (double(I) / N);
			const int C = CellAt(P.X, P.Y);
			if (C < 0) { return false; }
			bool bFound = false;
			for (const int S : CellSurfaces[static_cast<std::size_t>(C)])
			{
				const double T = Surfaces[static_cast<std::size_t>(S)].Z;
				if (!bFound && std::fabs(T - Z) <= Nav.Step) { Z = T; bFound = true; }
			}
			if (!bFound) { return false; }
		}
		return std::fabs(Z - B.Z) <= Nav.Step;
	}
	bool FindRoute(const Vec& From, const Vec& To, std::vector<Vec>& Points) const
	{
		Points.clear();
		const int Start = NearestSurface(From, 40), Goal = NearestSurface(To, 40);
		if (Start < 0 || Goal < 0) { return false; }
		struct Entry { double F; int S; bool operator<(const Entry& B) const { return F != B.F ? F > B.F : S > B.S; } };
		std::vector<double> Cost(Surfaces.size(), 1e18);
		std::vector<int> Parent(Surfaces.size(), -1);
		std::vector<bool> Done(Surfaces.size());
		std::priority_queue<Entry> Open;
		const Vec End = SurfacePoint(Goal);
		Cost[static_cast<std::size_t>(Start)] = 0;
		Open.push({0, Start});
		while (!Open.empty())
		{
			const int S = Open.top().S;
			Open.pop();
			if (Done[static_cast<std::size_t>(S)]) { continue; }
			Done[static_cast<std::size_t>(S)] = true;
			if (S == Goal) { break; }
			const Vec P = SurfacePoint(S);
			const int C = Surfaces[static_cast<std::size_t>(S)].Cell;
			for (int J = -1; J <= 1; ++J)
			{
				for (int I = -1; I <= 1; ++I)
				{
					if ((!I && !J) || C % NX + I < 0 || C % NX + I >= NX || C / NX + J < 0 || C / NX + J >= NY) { continue; }
					for (const int T : CellSurfaces[static_cast<std::size_t>(C + J * NX + I)])
					{
						const Vec Q = SurfacePoint(T);
						const double G = Cost[static_cast<std::size_t>(S)] + (Q - P).Length();
						if (std::fabs(Q.Z - P.Z) <= Nav.Step && G < Cost[static_cast<std::size_t>(T)] - 1e-9)
						{
							Cost[static_cast<std::size_t>(T)] = G;
							Parent[static_cast<std::size_t>(T)] = S;
							Open.push({G + (End - Q).Length2(), T});
						}
					}
				}
			}
		}
		if (Cost[static_cast<std::size_t>(Goal)] > 1e17) { return false; }
		std::vector<Vec> Cells;
		for (int S = Goal; S >= 0; S = Parent[static_cast<std::size_t>(S)]) { Cells.push_back(SurfacePoint(S)); }
		std::reverse(Cells.begin(), Cells.end());
		Points.push_back(From);
		for (std::size_t I = 0; I + 1 < Cells.size();)
		{
			std::size_t N = I + 1;
			while (N + 1 < Cells.size() && NavLine(Cells[I], Cells[N + 1])) { ++N; }
			Points.push_back(Cells[N]);
			I = N;
		}
		Points.push_back({To.X, To.Y, End.Z});
		return true;
	}
};

struct Walker
{
	Body Size;
	Vec Feet, Velocity, Spawn;
	bool bGrounded = true;
	double Acceleration = 2048;
	/** How much of the speed it asks for it really gets. */
	double Vigor = 1;

	Vec Goal;
	double Acceptance = 45;
	std::vector<Vec> Path;
	std::size_t Index = 1;
	std::uint64_t PathId = 1;
	double NextRepath = 0;
	bool bWantsToMove = true, bArrived = false;
	double ArrivedAt = 0, StartAt = 0;

	bool bHelped = false;
	Unsticker Helper;
	Command Order;
	double NextHelp = 0;
	int TimesStuck = 0, TimesFreed = 0, TimesGivenUp = 0, Teleports = 0;
	std::array<int, static_cast<std::size_t>(Action::Count)> Used{};
	std::array<int, static_cast<std::size_t>(Cause::Count)> Causes{};
	std::array<int, 10> Motions{};
	double LastSeen = 0;
};

struct Crowd;

struct View final : World
{
	Crowd* All = nullptr;
	std::size_t Self = 0;
	int Queries = 0, Routes = 0;

	SweepHit Sweep(const Vec& From, const Vec& To, double Radius, double Height, bool bCharacters) override;
	bool FindFloor(const Vec& Feet, double Up, double Down, Vec& Floor) override;
	int FindNeighbours(const Vec& Feet, double Reach, Neighbour* Found, int Max) override;
	bool HasNav() override { return true; }
	bool NearestNav(const Vec& Feet, double Reach, Vec& Point) override;
	bool FindRoute(const Vec& From, const Vec& To, std::vector<Vec>& Points) override;
	void PathAhead(double Distance, std::vector<Vec>& Points) override;
	int FindViewers(Viewer* Found, int Max) override;
	bool SightClear(const Vec& From, const Vec& To) override;
	std::string ObjectName(std::uint64_t Object) override;
	bool MayPlanNow() override;
};

struct Crowd
{
	Level Map;
	std::vector<Walker> Walkers;
	std::vector<Viewer> Players;
	PlaceMemory Places;
	Settings Config;
	double Time = 0, RepathEvery = 3;
	double HelpEvery = 0.1;
	int PlansLeft = 0, MaxQueries = 0, MaxRoutes = 0;
	bool bTeleportSeen = false;
	/** Whoever arrives stays there as an obstacle, like a zombie that attacks. */
	bool bArrivedStay = false;
	/** Velocity of the platform on which this whole level rides. Only the code under test sees it. */
	Vec Drift;
	Vec Ride() const { return Drift * Time; }

	Walker& Add(const Vec& Feet, const Vec& Goal, bool bHelped, const Body& Size = {})
	{
		Walker W;
		W.Feet = W.Spawn = Feet;
		W.Goal = Goal;
		W.Size = Size;
		W.bHelped = bHelped;
		W.Helper = Unsticker(static_cast<std::uint32_t>(Walkers.size() * 7919 + 13), Config);
		W.NextHelp = 0.013 * static_cast<double>(Walkers.size() % 8);
		W.NextRepath = 0;
		Walkers.push_back(std::move(W));
		return Walkers.back();
	}

	double SweepAll(std::size_t Self, const Vec& From, const Vec& Way, double Radius, double Low, double High, bool bCharacters,
		Vec& Normal, int& HitBox) const
	{
		double Best = 2;
		HitBox = -1;
		for (std::size_t I = 0; I < Map.Boxes.size(); ++I)
		{
			Vec N;
			if (!Map.Boxes[I].Spans(Low, High)) { continue; }
			const double T = SweepDisc(Map.Boxes[I], From, Way, Radius, N);
			if (T <= 1 && T < Best) { Best = T; Normal = N; HitBox = static_cast<int>(I); }
		}
		for (std::size_t I = 0; bCharacters && I < Walkers.size(); ++I)
		{
			const Walker& W = Walkers[I];
			if (I == Self || (W.bArrived && !bArrivedStay) || W.Feet.Z >= High || W.Feet.Z + W.Size.Height <= Low) { continue; }
			const Vec M = From - W.Feet;
			const double R = Radius + W.Size.Radius, A = Way.Dot2(Way), B = M.Dot2(Way), C = M.Dot2(M) - R * R;
			if (B >= 0 || A < 1e-12 || B * B - A * C < 0) { continue; }
			const double T = C <= 0 ? 0 : (-B - std::sqrt(B * B - A * C)) / A;
			if (T <= 1 && T < Best) { Best = T; Normal = (M + Way * T).Unit2(); HitBox = -2; }
		}
		return Best;
	}

	/** The floor that carries the body: a cylinder stands on the highest thing under any part of it. */
	double Support(const Walker& W, double Highest) const
	{
		double Best = 0;
		for (const Box& B : Map.Boxes)
		{
			if (B.Top <= Highest + 0.5 && B.Distance(W.Feet) < W.Size.Radius - 1) { Best = std::max(Best, B.Top); }
		}
		return Best;
	}

	void MoveOne(std::size_t Self, Vec Wish, bool bFollowInAir, bool bThrough, double StepHeight, double Dt)
	{
		Walker& W = Walkers[Self];
		if (W.bGrounded)
		{
			Vec Change = Wish - W.Velocity;
			Change.Z = 0;
			const double Limit = W.Acceleration * Dt;
			if (Change.Length2() > Limit) { Change = Change.Unit2() * Limit; }
			W.Velocity = {W.Velocity.X + Change.X, W.Velocity.Y + Change.Y, 0};
		}
		else
		{
			if (bFollowInAir && Wish.Length2() > 1) { W.Velocity.X = Wish.X; W.Velocity.Y = Wish.Y; }
			W.Velocity.Z -= W.Size.Gravity * Dt;
		}

		const Vec Start = W.Feet;
		Vec Rest{W.Velocity.X * Dt, W.Velocity.Y * Dt, 0}, LastNormal;
		for (int I = 0; I < 5 && Rest.Length2() > 1e-4; ++I)
		{
			Vec Normal;
			int Hit;
			const double T = SweepAll(Self, W.Feet, Rest, W.Size.Radius, W.Feet.Z + 0.1, W.Feet.Z + W.Size.Height, !bThrough, Normal, Hit);
			const double Length = Rest.Length2();
			const double Go = std::min(1.0, std::max(0.0, T - 0.02 / Length));
			W.Feet = W.Feet + Rest * Go;
			if (T > 1) { break; }
			Rest = Rest * (1 - Go);
			if (W.bGrounded && Hit >= 0)
			{
				const double Top = Map.Boxes[static_cast<std::size_t>(Hit)].Top;
				if (Top - W.Feet.Z <= StepHeight && Map.Free(W.Feet, W.Size.Radius - 0.1, Top + 0.1, Top + W.Size.Height))
				{
					W.Feet.Z = Top;
					continue;
				}
			}
			Rest = Rest - Normal * Rest.Dot2(Normal);
			if (LastNormal.Length2() > 0.5 && Rest.Dot2(LastNormal) < -1e-6) { break; }
			LastNormal = Normal;
		}
		if (W.bGrounded)
		{
			const double Floor = Support(W, W.Feet.Z);
			if (W.Feet.Z - Floor <= StepHeight) { W.Feet.Z = Floor; }
			else { W.bGrounded = false; }
			W.Velocity = {(W.Feet.X - Start.X) / Dt, (W.Feet.Y - Start.Y) / Dt, 0};
		}
		else
		{
			W.Velocity.X = (W.Feet.X - Start.X) / Dt;
			W.Velocity.Y = (W.Feet.Y - Start.Y) / Dt;
			const double Next = W.Feet.Z + W.Velocity.Z * Dt;
			const double Floor = Support(W, W.Feet.Z);
			if (W.Velocity.Z > 0)
			{
				if (Map.Free(W.Feet, W.Size.Radius - 1, W.Feet.Z + 1, Next + W.Size.Height)) { W.Feet.Z = Next; }
				else { W.Velocity.Z = 0; }
			}
			else if (Next <= Floor) { W.Feet.Z = Floor; W.bGrounded = true; W.Velocity.Z = 0; }
			else { W.Feet.Z = Next; }
		}
	}

	double Remaining(const Walker& W) const
	{
		double Sum = 0;
		Vec At = W.Feet;
		for (std::size_t I = W.Index; I < W.Path.size(); ++I) { Sum += (W.Path[I] - At).Length(); At = W.Path[I]; }
		return Sum;
	}

	void Repath(Walker& W)
	{
		std::vector<Vec> New;
		W.NextRepath = Time + RepathEvery;
		if (Map.FindRoute(W.Feet, W.Goal, New)) { W.Path = std::move(New); }
		else { W.Path.clear(); }
		W.Index = 1;
		++W.PathId;
	}

	/** What path following asks for now. */
	Vec Follow(Walker& W)
	{
		if (!W.bWantsToMove || W.bArrived) { return {}; }
		if (Time >= W.NextRepath) { Repath(W); }
		while (W.Index < W.Path.size())
		{
			const Vec To = W.Path[W.Index] - W.Feet, Leg = W.Path[W.Index] - W.Path[W.Index - 1];
			const bool bLast = W.Index + 1 == W.Path.size();
			if (!bLast && std::fabs(To.Z) < 100 && (To.Length2() < 5 || To.Dot2(Leg) < 0)) { ++W.Index; continue; }
			return To.Unit2() * W.Size.Speed;
		}
		return {};
	}

	void Step(double Dt)
	{
		Time += Dt;
		PlansLeft = 2;
		for (std::size_t I = 0; I < Walkers.size(); ++I)
		{
			Walker& W = Walkers[I];
			if (W.bArrived && W.bHelped && (bArrivedStay || Time < W.StartAt + W.ArrivedAt + 0.6)) { Help(I, {}); }
			if (W.bArrived || Time < W.StartAt) { continue; }
			if ((W.Goal - W.Feet).Length2() < W.Acceptance && std::fabs(W.Goal.Z - W.Feet.Z) < 100)
			{
				W.bArrived = true;
				W.ArrivedAt = Time - W.StartAt;
				continue;
			}
			const Vec Desired = Follow(W);
			if (W.bHelped && (Time >= W.NextHelp || W.Helper.IsRecovering())) { Help(I, Desired); }

			const double Step = W.Order.StepHeight > 0 ? W.Order.StepHeight : W.Size.StepHeight;
			using Kind = Command::Kind;
			const Vec Wish = (W.Order.What == Kind::Steer ? W.Order.Velocity : W.Order.What == Kind::Follow ? Desired : Vec{}) * W.Vigor;
			if (W.Order.What == Kind::Launch) { W.Velocity = W.Order.Velocity; W.bGrounded = false; W.Order.What = Kind::Hold; }
			for (double Left = std::min(Dt, 0.4); Left > 1e-9; Left -= 0.05)
			{
				MoveOne(I, Wish, W.Order.What == Kind::Follow, W.Order.bThroughCharacters, Step, std::min(Left, 0.05));
			}
		}
	}

	Sample Observe(Walker& W, const Vec& Desired) const
	{
		Sample S;
		S.Time = Time;
		S.Feet = (W.Feet + Ride()).Up(2.2); // Unreal keeps characters this far above the floor.
		S.Desired = Desired;
		S.Carried = Drift * (Time - W.LastSeen);
		W.LastSeen = Time;
		S.bGrounded = W.bGrounded;
		S.bHasGoal = true;
		S.Goal = W.Goal + Ride();
		S.bHasPath = W.Index < W.Path.size();
		if (S.bHasPath)
		{
			S.Remaining = Remaining(W);
			S.PathId = W.PathId;
			S.Target = W.Path[W.Index] + Ride();
		}
		return S;
	}

	void Help(std::size_t I, const Vec& Desired)
	{
		Walker& W = Walkers[I];
		W.NextHelp = Time + HelpEvery;
		View Around;
		Around.All = this;
		Around.Self = I;
		W.Order = W.Helper.Update(Observe(W, Desired), W.Size, Around, Places);
		MaxQueries = std::max(MaxQueries, Around.Queries);
		MaxRoutes = std::max(MaxRoutes, Around.Routes);
		++W.Motions[static_cast<std::size_t>(W.Helper.GetMotion())];
		if (W.Order.bBecameStuck) { ++W.TimesStuck; ++W.Causes[static_cast<std::size_t>(W.Helper.GetCause())]; }
		if (W.Order.bStartedAction) { ++W.Used[static_cast<std::size_t>(W.Helper.GetAction())]; }
		W.TimesFreed += W.Order.bFreed;
		W.TimesGivenUp += W.Order.bGaveUp;
		if (W.Order.What == Command::Kind::Teleport)
		{
			++W.Teleports;
			bTeleportSeen |= PlayerSees(W.Feet, W.Size) || PlayerSees(W.Order.Destination - Ride(), W.Size);
			W.Feet = W.Order.Destination - Ride();
			W.Velocity = {};
			W.Order.What = Command::Kind::Hold;
		}
		if (W.Order.bRepath) { Repath(W); }
	}

	/** Independent of the code under test, and denser. */
	bool PlayerSees(const Vec& Feet, const Body& Size) const
	{
		for (const Viewer& V : Players)
		{
			for (int K = 0; K <= 8; ++K)
			{
				const Vec P = Feet.Up(5 + (Size.Height - 10) * K / 8), D = P - V.Eye;
				const double Facing = (D.Dot2(V.Forward) + D.Z * V.Forward.Z) / std::max(1.0, D.Length());
				if (Facing > std::cos(55 * 0.01745) && Map.SightClear(V.Eye, P)) { return true; }
			}
		}
		return false;
	}

	void Run(double Seconds, double Dt = 1.0 / 30)
	{
		const double End = Time + Seconds;
		while (Time < End && std::any_of(Walkers.begin(), Walkers.end(), [this](const Walker& W)
			{ return !W.bArrived || (W.bHelped && Time < W.StartAt + W.ArrivedAt + 0.6); })) { Step(Dt); }
	}
	int Arrived() const
	{
		return static_cast<int>(std::count_if(Walkers.begin(), Walkers.end(), [](const Walker& W) { return W.bArrived; }));
	}
	int Stuck() const
	{
		int N = 0;
		for (const Walker& W : Walkers) { N += W.TimesStuck; }
		return N;
	}
};

/**
 * Unreal sweeps a capsule. Its ends are round, so it comes closer to what only its ends can touch
 * than the upright cylinder that walks here does.
 */
inline SweepHit View::Sweep(const Vec& WorldFrom, const Vec& WorldTo, double Radius, double Height, bool bCharacters)
{
	++Queries;
	const Vec From = WorldFrom - All->Ride(), Way = WorldTo - WorldFrom;
	SweepHit Hit;
	double Best = 2;
	for (std::size_t I = 0; I < All->Map.Boxes.size(); ++I)
	{
		const Box& B = All->Map.Boxes[I];
		if (!B.Spans(From.Z, From.Z + Height)) { continue; }
		const double Above = From.Z + Radius - B.Top, Below = B.Bottom - (From.Z + Height - Radius);
		const double Off = std::max({0.0, Above, Below});
		const double Reach = std::sqrt(std::max(0.0, Radius * Radius - Off * Off));
		if (B.Distance(From) < Reach - 0.01)
		{
			return {true, true, 0, {}, I + 1};
		}
		Vec Normal;
		const double T = SweepDisc(B, From, Way, Reach, Normal);
		if (T <= 1 && T < Best)
		{
			Best = T;
			Hit = {true, false, T, Normal * (Reach / Radius) + Vec{0, 0, (Above > Below ? Off : -Off) / Radius}, I + 1};
		}
	}
	if (bCharacters)
	{
		Vec Normal;
		int Index;
		const double T = All->SweepAll(Self, From, Way, Radius, From.Z, From.Z + Height, true, Normal, Index);
		if (Index == -2 && T < Best) { Hit = {true, false, T, Normal, 0}; }
	}
	return Hit;
}
inline bool View::FindFloor(const Vec& Feet, double Up, double Down, Vec& Floor)
{
	++Queries;
	const bool bFound = All->Map.FloorUnder(Feet - All->Ride(), Up, Down, Floor);
	Floor = Floor + All->Ride();
	return bFound;
}
inline int View::FindNeighbours(const Vec& WorldFeet, double Reach, Neighbour* Found, int Max)
{
	++Queries;
	int Num = 0;
	const Vec Feet = WorldFeet - All->Ride();
	const Walker& Me = All->Walkers[Self];
	for (std::size_t I = 0; I < All->Walkers.size() && Num < Max; ++I)
	{
		const Walker& W = All->Walkers[I];
		if (I == Self || (W.bArrived && !All->bArrivedStay) || (W.Feet - Feet).Length2() > Me.Size.Radius + W.Size.Radius + Reach
			|| std::fabs(W.Feet.Z - Feet.Z) > W.Size.Height) { continue; }
		Found[Num].Feet = W.Feet + All->Ride();
		Found[Num].Radius = W.Size.Radius;
		Found[Num].QueueDepth = W.bHelped ? W.Helper.QueueDepth() : 0;
		Found[Num].DistanceLeft = W.bHelped ? W.Helper.DistanceLeft() : -1;
		Found[Num++].bParked = (!W.bWantsToMove || W.bArrived) && (W.Goal - Me.Goal).Length() > 300 && (W.Feet - Me.Goal).Length() > 300;
	}
	return Num;
}
inline bool View::NearestNav(const Vec& Feet, double Reach, Vec& Point)
{
	const int S = All->Map.NearestSurface(Feet - All->Ride(), Reach);
	if (S >= 0) { Point = All->Map.SurfacePoint(S) + All->Ride(); }
	return S >= 0;
}
inline bool View::FindRoute(const Vec& From, const Vec& To, std::vector<Vec>& Points)
{
	++Routes;
	const bool bFound = All->Map.FindRoute(From - All->Ride(), To - All->Ride(), Points);
	for (Vec& P : Points) { P = P + All->Ride(); }
	return bFound;
}
inline void View::PathAhead(double Distance, std::vector<Vec>& Points)
{
	const Walker& W = All->Walkers[Self];
	Points = {W.Feet + All->Ride()};
	for (std::size_t I = W.Index; I < W.Path.size() && Distance > 0; ++I)
	{
		const Vec P = W.Path[I] + All->Ride();
		Distance -= (P - Points.back()).Length2();
		Points.push_back(P);
	}
}
inline int View::FindViewers(Viewer* Found, int Max)
{
	const int Num = std::min(Max, static_cast<int>(All->Players.size()));
	std::copy_n(All->Players.begin(), Num, Found);
	return Num;
}
inline bool View::SightClear(const Vec& From, const Vec& To) { return All->Map.SightClear(From, To); }
inline std::string View::ObjectName(std::uint64_t Object) { return All->Map.Boxes[static_cast<std::size_t>(Object - 1)].Name; }
inline bool View::MayPlanNow() { return All->PlansLeft-- > 0; }
}
