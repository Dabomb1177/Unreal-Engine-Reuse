// A 2.5D world for the tests. Capsules move among boxes by the rules of UCharacterMovementComponent:
// at most one attempt to step up and two slides per step of at most 0.05 s; a step up needs a walkable
// top no higher than the step height above the floor, and room; the round lower end sinks at edges
// and perches on them. They follow paths by the rules of UPathFollowingComponent, which gives up when
// a character stays within 10 cm for 5 s, and they are driven by several kinds of AI. The navmesh is
// deliberately less exact than the world: it may assume a thinner body, a higher step, or not know
// about an obstacle at all.
#pragma once

#include "Core/Unsticker.h"

#include <algorithm>
#include <memory>
#include <queue>
#include <utility>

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
	/** Round on top like a handrail: it carries nobody. */
	bool bRound = false;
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
	/** How far from this box the axis of a capsule must stay. Its round ends come closer to an edge. */
	double Reach(double Low, double Radius, double Height) const
	{
		if (!Spans(Low, Low + Height)) { return 0; }
		const double Off = std::max({0.0, Low + Radius - Top, Bottom - (Low + Height - Radius)});
		return std::sqrt(std::max(0.0, Radius * Radius - Off * Off));
	}
	/** Where the lower end of a capsule comes to rest on this box; far below when it misses it. */
	double Rest(const Vec& P, double Radius) const
	{
		const double D = Distance(P);
		return D < Radius ? Top - Radius + std::sqrt(Radius * Radius - D * D) : -1e9;
	}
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

	/** For large levels, which boxes are close to each place. Empty: all of them are looked at. */
	static constexpr double IndexCell = 200, IndexReach = 200;
	std::vector<std::vector<int>> BoxIndex;
	int IndexColumns = 0;

	/** Changes no result, only the time it takes. Call it when all boxes are there; they may only move up and down later. */
	void IndexBoxes()
	{
		IndexColumns = static_cast<int>((MaxX - MinX) / IndexCell) + 3;
		const int Rows = static_cast<int>((MaxY - MinY) / IndexCell) + 3;
		BoxIndex.assign(static_cast<std::size_t>(IndexColumns * Rows), {});
		for (int C = 0; C < IndexColumns * Rows; ++C)
		{
			const Vec Middle{MinX + (C % IndexColumns - 0.5) * IndexCell, MinY + (C / IndexColumns - 0.5) * IndexCell, 0};
			for (std::size_t I = 0; I < Boxes.size(); ++I)
			{
				if (Boxes[I].Distance(Middle) <= IndexReach + 0.71 * IndexCell) { BoxIndex[static_cast<std::size_t>(C)].push_back(static_cast<int>(I)); }
			}
		}
	}
	/** Calls Visit(index) in ascending order for at least the boxes within Reach of P. */
	template <class F>
	void VisitBoxes(const Vec& P, double Reach, F&& Visit) const
	{
		const int X = static_cast<int>(std::floor((P.X - MinX) / IndexCell)) + 1, Y = static_cast<int>(std::floor((P.Y - MinY) / IndexCell)) + 1;
		const int C = X >= 0 && X < IndexColumns && Y >= 0 ? Y * IndexColumns + X : -1;
		if (Reach > IndexReach || C < 0 || C >= static_cast<int>(BoxIndex.size()))
		{
			for (std::size_t I = 0; I < Boxes.size(); ++I) { Visit(I); }
			return;
		}
		for (const int I : BoxIndex[static_cast<std::size_t>(C)]) { Visit(static_cast<std::size_t>(I)); }
	}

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
		bool bRound = false, bInside = false;
		VisitBoxes(P, 0, [&](std::size_t I)
		{
			const Box& B = Boxes[I];
			if (B.Distance(P) > 0) { return; }
			bInside |= P.Z + Up > B.Bottom && P.Z + Up < B.Top;
			if (B.Top <= P.Z + Up && B.Top > Best) { Best = B.Top; bRound = B.bRound; }
		});
		if (bInside) { return false; }
		Floor = {P.X, P.Y, Best};
		return Best >= P.Z - Down && !bRound;
	}
	bool Free(const Vec& P, double Radius, double Low, double High, bool bNavOnly = false) const
	{
		bool bFree = true;
		VisitBoxes(P, Radius, [&](std::size_t I)
		{
			const Box& B = Boxes[I];
			bFree = bFree && !((B.bNav || !bNavOnly) && B.Spans(Low, High) && B.Distance(P) < Radius);
		});
		return bFree;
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

	/**
	 * For matches in which hundreds of routes a second lead to a few goals: how many distance fields to keep, 0 for a
	 * search per route. Closed cells cannot be walked on, for a navmesh that a door has cut. Call BuildLinks first.
	 */
	struct Field
	{
		int Goal = -1;
		std::uint64_t Used = 0;
		std::vector<float> Cost;
		std::vector<int> Next;
	};
	int FieldsKept = 0;
	std::vector<char> Closed;
	std::vector<int> FirstLink, Links;
	std::vector<float> LinkLengths;
	mutable std::vector<Field> Fields;
	mutable std::uint64_t FieldClock = 0;

	void BuildLinks()
	{
		FirstLink.assign(1, 0);
		Links.clear();
		LinkLengths.clear();
		Fields.clear();
		Closed.assign(Surfaces.size(), 0);
		for (std::size_t S = 0; S < Surfaces.size(); ++S)
		{
			const int C = Surfaces[S].Cell;
			for (int J = -1; J <= 1; ++J)
			{
				for (int I = -1; I <= 1; ++I)
				{
					if ((!I && !J) || C % NX + I < 0 || C % NX + I >= NX || C / NX + J < 0 || C / NX + J >= NY) { continue; }
					for (const int T : CellSurfaces[static_cast<std::size_t>(C + J * NX + I)])
					{
						const double Rise = Surfaces[static_cast<std::size_t>(T)].Z - Surfaces[S].Z;
						if (std::fabs(Rise) > Nav.Step) { continue; }
						Links.push_back(T);
						LinkLengths.push_back(static_cast<float>(std::hypot(std::hypot(I, J) * Nav.Cell, Rise)));
					}
				}
			}
			FirstLink.push_back(static_cast<int>(Links.size()));
		}
	}
	/** The way from everywhere to one place. */
	const Field& FieldTo(int Goal) const
	{
		++FieldClock;
		for (Field& F : Fields) { if (F.Goal == Goal) { F.Used = FieldClock; return F; } }
		if (static_cast<int>(Fields.size()) < FieldsKept) { Fields.emplace_back(); }
		Field& F = *std::min_element(Fields.begin(), Fields.end(), [](const Field& A, const Field& B) { return A.Used < B.Used; });
		F.Goal = Goal;
		F.Used = FieldClock;
		F.Cost.assign(Surfaces.size(), 1e9f);
		F.Next.assign(Surfaces.size(), -1);
		using Entry = std::pair<float, int>;
		std::priority_queue<Entry, std::vector<Entry>, std::greater<>> Open;
		F.Cost[static_cast<std::size_t>(Goal)] = 0;
		Open.push({0.f, Goal});
		while (!Open.empty())
		{
			const auto [At, S] = Open.top();
			Open.pop();
			if (At > F.Cost[static_cast<std::size_t>(S)]) { continue; }
			for (int L = FirstLink[static_cast<std::size_t>(S)]; L < FirstLink[static_cast<std::size_t>(S) + 1]; ++L)
			{
				const std::size_t T = static_cast<std::size_t>(Links[static_cast<std::size_t>(L)]);
				const float Cost = At + LinkLengths[static_cast<std::size_t>(L)];
				if (Closed[T] || Cost >= F.Cost[T]) { continue; }
				F.Cost[T] = Cost;
				F.Next[T] = S;
				Open.push({Cost, static_cast<int>(T)});
			}
		}
		return F;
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
			VisitBoxes(P, 0, [&](std::size_t I)
			{
				const Box& B = Boxes[I];
				if (B.bNav && !B.bRound && B.Distance(P) <= 0) { Tops.push_back(B.Top); }
			});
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
	/** The closest one inside a box, as the engine projects a point to the navmesh. */
	int NearestSurface(const Vec& P, double Reach, double Vertical) const
	{
		const int R = static_cast<int>(std::ceil(Reach / Nav.Cell)) + 1;
		int Best = -1;
		double BestDistance = 1e18;
		for (int J = -R; J <= R; ++J)
		{
			for (int I = -R; I <= R; ++I)
			{
				const int C = CellAt(P.X + I * Nav.Cell, P.Y + J * Nav.Cell);
				if (C < 0) { continue; }
				for (const int S : CellSurfaces[static_cast<std::size_t>(C)])
				{
					const Vec D = SurfacePoint(S) - P;
					if (std::fabs(D.Z) <= Vertical && D.Length2() < Reach + 0.71 * Nav.Cell && D.Length() < BestDistance)
					{
						BestDistance = D.Length();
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
		// The engine's default extent for the ends of a path.
		const int Start = NearestSurface(From, 50, 250), Goal = NearestSurface(To, 50, 250);
		if (Start < 0 || Goal < 0) { return false; }
		if (FieldsKept > 0)
		{
			const Field& F = FieldTo(Goal);
			if (F.Cost[static_cast<std::size_t>(Start)] >= 1e9f) { return false; }
			std::vector<Vec> Cells;
			for (int S = Start; S >= 0; S = F.Next[static_cast<std::size_t>(S)]) { Cells.push_back(SurfacePoint(S)); }
			PullTight(From, To, Cells, Points);
			return true;
		}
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
		PullTight(From, To, Cells, Points);
		return true;
	}
	void PullTight(const Vec& From, const Vec& To, const std::vector<Vec>& Cells, std::vector<Vec>& Points) const
	{
		Points.push_back(From);
		for (std::size_t I = 0; I + 1 < Cells.size();)
		{
			std::size_t N = I + 1;
			while (N + 1 < Cells.size() && NavLine(Cells[I], Cells[N + 1])) { ++N; }
			Points.push_back(Cells[N]);
			I = N;
		}
		Points.push_back({To.X, To.Y, Cells.back().Z});
	}
};

/** How the game makes a character walk to its goal. */
enum class Brain
{
	Tree,		// one request; when path following gives up or finds no path, wait a little and ask again
	Timer,		// a new request every quarter of a second
	EveryFrame,	// a new request every frame
	Straight,	// no request at all: movement input straight towards the goal
	Mover,		// something else steers it, like HordeNav, and says with GetWantedMove what it wants
};

/** What a mover answers. */
struct Asked
{
	bool bWants = false;
	Vec Velocity, Next;
	double Remaining = 0;
};

struct Walker
{
	Body Size;
	/** The lowest point of the capsule, which hovers a little above the floor, as in Unreal. */
	Vec Feet, Velocity, Spawn;
	bool bGrounded = true;
	double FloorTop = 0;
	double Acceleration = 2048, Friction = 8, AirBraking = 0;
	/** How much of the speed it asks for it really gets. */
	double Vigor = 1;

	Vec Goal;
	double Acceptance = 45;
	Brain Mind = Brain::Tree;
	bool bGoalIsPlayer = true;
	/** How long its behavior waits after a failed request. */
	double Rethink = 0.5;
	/** A request is being followed. */
	bool bMoving = false;
	double AskAt = 0;
	std::vector<Vec> Path;
	std::size_t Index = 1;
	std::uint64_t PathId = 1;
	double NextRepath = 1e18;
	/** For Brain::Mover. bOwnMover: the simulation answers for it. Path is then only what AntiStuck looks up when it is slow. */
	Asked Answer;
	bool bTellsGoal = true; // A mover that also has GetTarget.
	bool bOwnMover = true, bLent = false;
	double NextRoute = 0;
	std::vector<Vec> Field;
	std::vector<Vec> Samples;
	double NextSample = 0;
	int TimesBlocked = 0;

	bool bWantsToMove = true, bArrived = false;
	/** Time since its last movement. */
	double Owed = 0;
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

/** What the movement component is asked for: a velocity by path following, or an input direction. */
struct Wish
{
	Vec V;
	bool bInput = false;
};

struct Crowd;

struct View final : World
{
	Crowd* All = nullptr;
	std::size_t Self = 0;
	int Queries = 0;

	SweepHit Sweep(const Vec& From, const Vec& To, double Radius, double Height, bool bCharacters) override;
	bool FindFloor(const Vec& Feet, double Up, double Down, Vec& Floor) override;
	int FindNeighbours(const Vec& Feet, double Reach, Neighbour* Found, int Max) override;
	bool HasNav() override { return true; }
	bool NearestNav(const Vec& Feet, double Reach, Vec& Point) override;
	bool FindRoute(const Vec& From, const Vec& To, std::vector<Vec>& Points) override;
	void PathAhead(double Distance, std::vector<Vec>& Points) override;
	int FindEyes(Vec* Found, int Max) override;
	bool SightClear(const Vec& From, const Vec& To) override;
	std::string ObjectName(std::uint64_t Object) override;
	bool MayLookNow() override;
	bool MayPlanNow() override;
	void Count(int Cost);
};

struct Crowd
{
	Level Map;
	std::vector<Walker> Walkers;
	/** The eyes of players. */
	std::vector<Vec> Players;
	PlaceMemory Places;
	Settings Config;
	double Time = 0;
	/** Paths follow a goal that moves. */
	double RepathEvery = 1e18;
	double HelpEvery = 0.1;
	/** Something like CrowdBudget lets characters move only this often, in larger steps, except while they are being freed. */
	double MoveEvery = 0;
	bool bFullRateWhileFreed = true;
	/** World queries, counted in sweeps: in this step, in the worst step, and the most for one character at once. */
	int Spent = 0, MostSpent = 0, MaxQueries = 0;
	/** What characters that are not simulated here spend in every step. */
	int Elsewhere = 0;
	bool bTeleportSeen = false, bTeleportInside = false;
	/** Whoever arrives stays there as an obstacle, like a zombie that attacks. */
	bool bArrivedStay = false;
	/** Velocity of the platform on which this whole level rides. Only the code under test sees it. */
	Vec Drift;
	Vec Ride() const { return Drift * Time; }

	/** For large crowds, who is close to each place. Empty: everybody is looked at. */
	static constexpr double CrowdCell = 200, CrowdReach = 250;
	std::vector<std::vector<int>> WalkerIndex;
	int CrowdColumns = 0;
	/** Changes no result, only the time it takes, as long as nobody has moved further than 100 cm since. */
	void IndexWalkers()
	{
		CrowdColumns = static_cast<int>((Map.MaxX - Map.MinX) / CrowdCell) + 3;
		const int Rows = static_cast<int>((Map.MaxY - Map.MinY) / CrowdCell) + 3;
		WalkerIndex.resize(static_cast<std::size_t>(CrowdColumns * Rows));
		for (std::vector<int>& Cell : WalkerIndex) { Cell.clear(); }
		const auto Clip = [](double V, int Num) { return std::clamp(static_cast<int>(std::floor(V / CrowdCell)) + 1, 0, Num - 1); };
		for (std::size_t I = 0; I < Walkers.size(); ++I)
		{
			const Vec P = Walkers[I].Feet - Vec{Map.MinX, Map.MinY, 0};
			for (int Y = Clip(P.Y - CrowdReach, Rows); Y <= Clip(P.Y + CrowdReach, Rows); ++Y)
			{
				for (int X = Clip(P.X - CrowdReach, CrowdColumns); X <= Clip(P.X + CrowdReach, CrowdColumns); ++X)
				{
					WalkerIndex[static_cast<std::size_t>(Y * CrowdColumns + X)].push_back(static_cast<int>(I));
				}
			}
		}
	}
	/** Calls Visit(index) in ascending order for at least the walkers whose middle is within Reach of P. */
	template <class F>
	void VisitWalkers(const Vec& P, double Reach, F&& Visit) const
	{
		const int X = static_cast<int>(std::floor((P.X - Map.MinX) / CrowdCell)) + 1, Y = static_cast<int>(std::floor((P.Y - Map.MinY) / CrowdCell)) + 1;
		const int C = X >= 0 && X < CrowdColumns && Y >= 0 ? Y * CrowdColumns + X : -1;
		if (Reach > CrowdReach - 100 || C < 0 || C >= static_cast<int>(WalkerIndex.size()))
		{
			for (std::size_t I = 0; I < Walkers.size(); ++I) { Visit(I); }
			return;
		}
		for (const int I : WalkerIndex[static_cast<std::size_t>(C)]) { Visit(static_cast<std::size_t>(I)); }
	}

	static constexpr double Hover = 2.15, EdgeTolerance = 0.15;

	Walker& Add(const Vec& Feet, const Vec& Goal, bool bHelped, const Body& Size = {})
	{
		Walker W;
		W.Feet = W.Spawn = Feet.Up(Hover);
		W.Goal = Goal;
		W.Size = Size;
		W.bHelped = bHelped;
		W.Helper = Unsticker(static_cast<std::uint32_t>(Walkers.size() * 7919 + 13), Config);
		W.NextHelp = 0.013 * static_cast<double>(Walkers.size() % 8);
		W.FloorTop = Feet.Z;
		Walkers.push_back(std::move(W));
		return Walkers.back();
	}

	/** First contact of a capsule whose lowest point starts at From. */
	double SweepAll(std::size_t Self, const Vec& From, const Vec& Way, double Radius, double Height, bool bCharacters,
		Vec& Normal, int& HitBox) const
	{
		double Best = 2;
		HitBox = -1;
		const double Length = Way.Length2();
		Map.VisitBoxes(From, Radius + Length, [&](std::size_t I)
		{
			Vec N;
			const double Reach = Map.Boxes[I].Reach(From.Z, Radius, Height);
			if (Reach <= 0) { return; }
			const double T = SweepDisc(Map.Boxes[I], From, Way, Reach, N);
			if (T <= 1 && T < Best) { Best = T; Normal = N; HitBox = static_cast<int>(I); }
		});
		if (!bCharacters) { return Best; }
		VisitWalkers(From, 2 * Radius + Length + 15, [&](std::size_t I) // Nobody is more than 15 cm wider than another.
		{
			const Walker& W = Walkers[I];
			if (I == Self || (W.bArrived && !bArrivedStay) || W.Feet.Z >= From.Z + Height || W.Feet.Z + W.Size.Height <= From.Z) { return; }
			const Vec M = From - W.Feet;
			const double R = Radius + W.Size.Radius, A = Way.Dot2(Way), B = M.Dot2(Way), C = M.Dot2(M) - R * R;
			if (B >= 0 || A < 1e-12 || B * B - A * C < 0) { return; }
			const double T = C <= 0 ? 0 : (-B - std::sqrt(B * B - A * C)) / A;
			if (T <= 1 && T < Best) { Best = T; Normal = (M + Way * T).Unit2(); HitBox = -2; }
		});
		return Best;
	}

	/** SafeMoveUpdatedComponent: as far as it goes, and a hair less. */
	double Slip(std::size_t Self, Vec& Feet, const Vec& Way, bool bThrough, Vec& Normal, int& HitBox) const
	{
		const double Length = Way.Length2();
		HitBox = -1;
		if (Length < 1e-6) { return 1; }
		const Walker& W = Walkers[Self];
		const double T = SweepAll(Self, Feet, Way, W.Size.Radius, W.Size.Height, !bThrough, Normal, HitBox);
		if (T > 1) { Feet = Feet + Way; return 1; }
		const double Go = std::max(0.0, T - 0.1 / Length);
		Feet = Feet + Way * Go;
		return Go;
	}

	/** SlideAlongSurface: along the first surface, then once more along a second one. */
	double Slide(std::size_t Self, Vec& Feet, const Vec& Way, const Vec& Normal, bool bThrough) const
	{
		Vec Along = Way - Normal * Way.Dot2(Normal), Second;
		if (Along.Dot2(Way) <= 0) { return 0; }
		int Hit;
		double Done = Slip(Self, Feet, Along, bThrough, Second, Hit);
		if (Hit != -1 && Normal.Dot2(Second) > 0) // In a sharper corner the way out is up or down.
		{
			const Vec Rest = Along * (1 - Done);
			const Vec Next = Rest - Second * Rest.Dot2(Second);
			if (Next.Length2() > 1e-4 && Next.Dot2(Way) > 0)
			{
				Vec Unused;
				Done += (1 - Done) * Slip(Self, Feet, Next, bThrough, Unused, Hit);
			}
		}
		return Done;
	}

	/** UCharacterMovementComponent::StepUp. Nothing happens unless the whole of it succeeds. */
	bool StepUp(std::size_t Self, const Vec& Way, const Box& Riser, double StepHeight, bool bThrough)
	{
		Walker& W = Walkers[Self];
		const double Radius = W.Size.Radius, Low = W.Feet.Z;
		const double Contact = std::min(Riser.Top, Low + W.Size.Height);
		if (StepHeight <= 0 || Contact <= Low - Hover || Riser.Bottom > Low + W.Size.Height - Radius) { return false; }
		double Up = std::max(0.0, StepHeight - Hover);
		Map.VisitBoxes(W.Feet, Radius, [&](std::size_t I)
		{
			const Box& B = Map.Boxes[I];
			if (B.Bottom >= Low + W.Size.Height - 1e-3 && B.Distance(W.Feet) < Radius) { Up = std::min(Up, B.Bottom - Low - W.Size.Height); }
		});
		Vec Feet = W.Feet.Up(Up), Normal;
		int Hit;
		const double Forward = Slip(Self, Feet, Way, bThrough, Normal, Hit);
		if (Hit != -1 && Slide(Self, Feet, Way * (1 - Forward), Normal, bThrough) <= 0 && Forward <= 0) { return false; }

		double Rest = 0, Top = 0, Off = 0;
		bool bRound = false, bInside = false;
		Map.VisitBoxes(Feet, Radius, [&](std::size_t I)
		{
			const Box& B = Map.Boxes[I];
			const double R = B.Rest(Feet, Radius);
			if (bInside || B.Bottom >= Feet.Z + W.Size.Height || R <= Rest) { return; }
			bInside = R > Feet.Z + 0.01;
			Rest = R; Top = B.Top; Off = B.Distance(Feet); bRound = B.bRound;
		});
		if (bInside) { return false; }
		if (Rest >= Feet.Z - StepHeight - 4.8)
		{
			// Measured from the floor, or from the capsule when it touches a vertical face.
			const bool bVertical = Riser.Reach(Low, Radius, W.Size.Height) >= Radius - EdgeTolerance;
			if (Top - (bVertical ? Low - Hover : W.FloorTop) > StepHeight || (bRound && Rest > Low) || Off >= Radius - EdgeTolerance)
			{
				return false;
			}
			W.Feet = {Feet.X, Feet.Y, Rest + Hover};
		}
		else { W.Feet = {Feet.X, Feet.Y, Feet.Z - StepHeight - 4.8}; }
		return true;
	}

	/** FindFloor. A capsule is carried by whatever is under any part of it, also right at an edge. */
	double Support(const Walker& W, double& Top, bool& bRound) const
	{
		double Best = Top = 0;
		bRound = false;
		Map.VisitBoxes(W.Feet, W.Size.Radius, [&](std::size_t I)
		{
			const Box& B = Map.Boxes[I];
			const double R = B.Rest(W.Feet, W.Size.Radius - EdgeTolerance);
			if (R > Best && R <= W.Feet.Z + 0.5) { Best = R; Top = B.Top; bRound = B.bRound; }
		});
		return Best;
	}

	/** CalcVelocity on the ground. */
	static void Accelerate(Walker& W, const Wish& Want, double Dt)
	{
		const double Speed = W.Velocity.Length2(), Turn = std::min(1.0, Dt * W.Friction);
		const Vec Way = Want.V.Unit2();
		const double Asked = std::min(Want.V.Length2(), W.Size.Speed) * W.Vigor;
		Vec V{W.Velocity.X, W.Velocity.Y, 0};
		if (Asked < 0.01)
		{
			const double Slower = std::max(0.0, Speed - Dt * (2 * W.Friction * Speed + 2048));
			W.Velocity = V.Unit2() * Slower;
			return;
		}
		if (Speed >= 1.01 * Asked && !Want.bInput) { W.Velocity = Way * Asked; return; } // It slows down at once.
		V = V - (V - Way * Speed) * Turn;
		Vec Change = Way * (Want.bInput ? 1e9 : Asked) - V;
		if (Change.Length2() > W.Acceleration * Dt) { Change = Change.Unit2() * (W.Acceleration * Dt); }
		V = V + Change;
		W.Velocity = V.Length2() > Asked ? V.Unit2() * Asked : V;
	}

	void MoveOne(std::size_t Self, const Wish& Want, bool bThrough, double StepHeight, double Dt)
	{
		Walker& W = Walkers[Self];
		const Vec Start = W.Feet;
		Vec Normal;
		int Hit;
		if (W.bGrounded)
		{
			Accelerate(W, Want, Dt);
			const Vec Way{W.Velocity.X * Dt, W.Velocity.Y * Dt, 0};
			const double T = Slip(Self, W.Feet, Way, bThrough, Normal, Hit);
			if (Hit != -1)
			{
				const Vec Rest = Way * (1 - T);
				if (Hit < 0 || !StepUp(Self, Rest, Map.Boxes[static_cast<std::size_t>(Hit)], StepHeight, bThrough))
				{
					Slide(Self, W.Feet, Rest, Normal, bThrough);
				}
			}
			W.Velocity = {(W.Feet.X - Start.X) / Dt, (W.Feet.Y - Start.Y) / Dt, 0};
			bool bRound;
			const double Floor = Support(W, W.FloorTop, bRound);
			if (!bRound && W.Feet.Z - Floor <= StepHeight + 2.4) { W.Feet.Z = Floor + Hover; }
			else { W.bGrounded = false; }
			return;
		}

		// PhysFalling. Path following has no say here.
		const double Rise = W.Velocity.Z;
		W.Velocity.Z -= W.Size.Gravity * Dt;
		if (W.AirBraking > 0)
		{
			const double Speed = W.Velocity.Length2();
			const Vec V = W.Velocity.Unit2() * std::max(0.0, Speed - W.AirBraking * Dt);
			W.Velocity.X = V.X; W.Velocity.Y = V.Y;
		}
		const Vec Way{W.Velocity.X * Dt, W.Velocity.Y * Dt, 0};
		const double T = Slip(Self, W.Feet, Way, bThrough, Normal, Hit);
		if (Hit != -1) { Slide(Self, W.Feet, Way * (1 - T), Normal, bThrough); }
		W.Velocity.X = (W.Feet.X - Start.X) / Dt;
		W.Velocity.Y = (W.Feet.Y - Start.Y) / Dt;
		double Down = 0.5 * (Rise + W.Velocity.Z) * Dt;
		if (Down > 0)
		{
			Map.VisitBoxes(W.Feet, W.Size.Radius, [&](std::size_t I)
			{
				const Box& B = Map.Boxes[I];
				if (B.Bottom >= W.Feet.Z + W.Size.Height - 1e-3 && B.Distance(W.Feet) < W.Size.Radius
					&& B.Bottom - W.Feet.Z - W.Size.Height < Down)
				{
					Down = B.Bottom - W.Feet.Z - W.Size.Height;
					W.Velocity.Z = 0;
				}
			});
			W.Feet.Z += Down;
			return;
		}
		bool bRound;
		const double Floor = Support(W, W.FloorTop, bRound);
		if (W.Feet.Z + Down > Floor + Hover) { W.Feet.Z += Down; return; }
		W.Velocity.Z = 0;
		if (!bRound) { W.Feet.Z = Floor + Hover; W.bGrounded = true; return; }
		// It cannot stand here, and slides off to the closest side.
		for (const Box& B : Map.Boxes)
		{
			if (!B.bRound || B.Rest(W.Feet, W.Size.Radius) < Floor - 0.01) { continue; }
			const Vec L = B.Local(W.Feet);
			const Vec Off = B.World(B.HalfX < B.HalfY ? Vec{L.X < 0 ? -1.0 : 1.0, 0, 0} : Vec{0, L.Y < 0 ? -1.0 : 1.0, 0}) * (200 * Dt);
			W.Feet.Z = std::max(W.Feet.Z, Floor);
			Slip(Self, W.Feet, Off, bThrough, Normal, Hit);
		}
	}

	double Remaining(const Walker& W) const
	{
		double Sum = 0;
		Vec At = W.Feet;
		for (std::size_t I = W.Index; I < W.Path.size(); ++I) { Sum += (W.Path[I] - At).Length(); At = W.Path[I]; }
		return Sum;
	}

	/** MoveToActor: whatever was going on ends, and a new path is found. */
	void Ask(Walker& W)
	{
		W.Samples.clear();
		W.NextSample = Time;
		W.bMoving = true;
		Repath(W);
	}
	/** The path of the present request is updated in place. */
	void Repath(Walker& W)
	{
		std::vector<Vec> New;
		W.NextRepath = Time + RepathEvery;
		if (Map.FindRoute(W.Feet, W.Goal, New)) { W.Path = std::move(New); }
		else { Stop(W, W.Rethink); }
		W.Index = 1;
		++W.PathId;
	}
	void Stop(Walker& W, double Pause) { W.bMoving = false; W.Path.clear(); W.AskAt = Time + Pause; }

	/** UpdateBlockDetection and IsBlocked. */
	void NoticeBlock(Walker& W)
	{
		if (Time < W.NextSample) { return; }
		W.NextSample = Time + 0.5;
		W.Samples.push_back(W.Feet);
		if (W.Samples.size() > 10) { W.Samples.erase(W.Samples.begin()); }
		Vec Middle;
		for (const Vec& P : W.Samples) { Middle = Middle + P * (1.0 / static_cast<double>(W.Samples.size())); }
		if (W.Samples.size() == 10 && std::all_of(W.Samples.begin(), W.Samples.end(), [&](const Vec& P) { return (P - Middle).Length() <= 10; }))
		{
			++W.TimesBlocked;
			Stop(W, W.Rethink);
		}
	}

	/**
	 * A mover of its own: it steers along the navmesh as if by a field, never gives up, and waits behind those who are
	 * closer to the goal. A simulation with a real one fills in Answer itself.
	 */
	Wish FollowMover(Walker& W, double Dt)
	{
		if (W.bOwnMover)
		{
			std::vector<Vec> Way;
			W.Answer = {};
			if (Time >= W.AskAt)
			{
				W.AskAt = Time + 0.25;
				if (Map.FindRoute(W.Feet, W.Goal, Way)) { W.Field = std::move(Way); }
			}
			while (W.Field.size() > 2 && (W.Field[1] - W.Feet).Length2() < W.Size.Radius) { W.Field.erase(W.Field.begin()); }
			if (W.Field.size() < 2) { return {}; }
			W.Answer.Next = W.Field[1];
			const double Gap = (W.Field[1] - W.Feet).Length2();
			W.Answer.Velocity = (W.Field[1] - W.Feet).Unit2() * (W.Field.size() > 2 ? W.Size.Speed : std::min(W.Size.Speed, Gap / std::max(0.2, Dt)));
			W.Answer.Remaining = (W.Field[1] - W.Feet).Length();
			for (std::size_t I = 2; I < W.Field.size(); ++I) { W.Answer.Remaining += (W.Field[I] - W.Field[I - 1]).Length(); }
			const auto Waits = [&](const Walker& B)
			{
				const Vec To = B.Feet - W.Feet;
				return &B != &W && !B.bLent && (!B.bArrived || bArrivedStay) && std::fabs(To.Z) < 100
					&& To.Length2() < W.Size.Radius + B.Size.Radius + 6 && To.Unit2().Dot2(W.Answer.Velocity.Unit2()) > 0.7
					&& (B.bArrived || B.Answer.Remaining < W.Answer.Remaining);
			};
			W.Answer.bWants = W.Answer.Velocity.Length2() > 0.2 * W.Size.Speed && std::none_of(Walkers.begin(), Walkers.end(), Waits);
		}
		return {W.Answer.bWants ? W.Answer.Velocity : Vec{}};
	}

	/** What the game and path following ask for now. */
	Wish Follow(Walker& W, double Dt)
	{
		if (!W.bWantsToMove || W.bArrived) { W.bMoving = false; W.AskAt = 0; W.Answer = {}; return {}; }
		if (W.Mind == Brain::Mover) { return FollowMover(W, Dt); }
		if (W.Mind == Brain::Straight)
		{
			return {(W.Goal - W.Feet).Unit2() * W.Size.Speed, true};
		}
		if (W.Mind != Brain::Tree && Time >= W.AskAt)
		{
			W.AskAt = Time + (W.Mind == Brain::Timer ? 0.25 : 0.0);
			const double Next = W.AskAt;
			Ask(W);
			W.AskAt = Next;
		}
		else if (!W.bMoving && Time >= W.AskAt) { Ask(W); }
		if (W.bMoving && Time >= W.NextRepath) { Repath(W); }
		while (W.bMoving && W.Index < W.Path.size())
		{
			const Vec To = W.Path[W.Index] - W.Feet, Leg = W.Path[W.Index] - W.Path[W.Index - 1];
			const bool bLast = W.Index + 1 == W.Path.size();
			const double Past = To.Dot2(Leg) + To.Z * Leg.Z;
			if (!bLast && (Past < 0 || (To.Length2() < 0.05 * W.Size.Radius && std::fabs(To.Z) < 0.55 * W.Size.Height))) { ++W.Index; continue; }
			NoticeBlock(W);
			return W.bMoving ? Wish{bLast ? To * (1 / Dt) : To.Unit2() * W.Size.Speed} : Wish{};
		}
		return {};
	}

	void Step(double Dt)
	{
		Time += Dt;
		MostSpent = std::max(MostSpent, Spent);
		Spent = Elsewhere;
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
			const Wish Desired = Follow(W, Dt);
			if (W.bHelped && (Time >= W.NextHelp || W.Helper.IsRecovering())) { Help(I, W.Mind == Brain::Mover ? Desired.V : Desired.V.Unit2() * W.Size.Speed); }

			W.Owed += Dt;
			if (W.Owed < MoveEvery - 1e-9 && !(bFullRateWhileFreed && W.Helper.IsRecovering())) { continue; }
			const double Step = W.Order.StepHeight > 0 ? W.Order.StepHeight : W.Size.StepHeight;
			using Kind = Command::Kind;
			const Wish Want = W.Order.What == Kind::Steer ? Wish{W.Order.Velocity, W.Mind == Brain::Straight} : W.Order.What == Kind::Follow ? Desired : Wish{};
			if (W.Order.What == Kind::Launch) { W.Velocity = W.Order.Velocity; W.bGrounded = false; W.Order.What = Kind::Fly; }
			for (double Left = std::min(std::exchange(W.Owed, 0), 0.4); Left > 1e-9; Left -= 0.05)
			{
				if (W.Order.What == Kind::Fly && !W.bGrounded) { W.Velocity.X = W.Order.Velocity.X; W.Velocity.Y = W.Order.Velocity.Y; }
				MoveOne(I, Want, W.Order.bThroughCharacters, Step, std::min(Left, 0.05));
			}
		}
	}

	Sample Observe(Walker& W, const Vec& Desired) const
	{
		Sample S;
		S.Time = Time;
		S.Feet = W.Feet + Ride();
		S.Desired = Desired;
		S.Carried = Drift * (Time - W.LastSeen);
		W.LastSeen = Time;
		S.bGrounded = W.bGrounded;
		S.bHasPath = W.bMoving && W.Index < W.Path.size();
		// Nobody tells the goal of a character without a path, but it may head for a player.
		S.bHasGoal = S.bHasPath || (W.Mind == Brain::Straight && W.bGoalIsPlayer && HeadsFor(W.Feet, Desired, W.Goal));
		S.Goal = W.Goal + Ride();
		if (S.bHasPath)
		{
			S.Remaining = Remaining(W);
			S.PathId = W.PathId;
			S.Target = W.Path[W.Index] + Ride();
		}
		if (W.Mind == Brain::Mover)
		{
			S.bHasPath = W.Answer.bWants;
			S.bHasGoal = W.Answer.bWants && W.bTellsGoal;
			S.Goal = S.bHasGoal ? S.Goal : Vec{};
			S.Remaining = W.Answer.Remaining;
			S.PathId = 1;
			S.Target = W.Answer.Next + Ride();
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
		if (W.Mind == Brain::Mover)
		{
			// As the component does it: only for a slow one, and once a second.
			const bool bGetsOn = W.Helper.IsWatching() && W.Velocity.Length2() > 0.5 * W.Size.Speed;
			if (bGetsOn || !W.Answer.bWants) { W.Path.clear(); }
			else if (Time >= W.NextRoute && Around.MayLookNow())
			{
				W.NextRoute = Time + 1;
				Around.Count(budget::Route);
				if (!Map.FindRoute(W.Answer.Next, W.Goal, W.Path)) { W.Path.clear(); }
			}
		}
		W.Order = W.Helper.Update(Observe(W, Desired), W.Size, Around, Places);
		MaxQueries = std::max(MaxQueries, Around.Queries);
		++W.Motions[static_cast<std::size_t>(W.Helper.GetMotion())];
		if (W.Order.bBecameStuck) { ++W.TimesStuck; ++W.Causes[static_cast<std::size_t>(W.Helper.GetCause())]; }
		if (W.Order.bStartedAction) { ++W.Used[static_cast<std::size_t>(W.Helper.GetAction())]; }
		W.TimesFreed += W.Order.bFreed;
		W.TimesGivenUp += W.Order.bGaveUp;
		if (W.Order.What == Command::Kind::Teleport)
		{
			++W.Teleports;
			bTeleportSeen |= PlayerSees(W.Feet, W.Size) || PlayerSees(W.Order.Destination - Ride(), W.Size);
			W.Feet = (W.Order.Destination - Ride()).Up(Hover);
			for (const Box& B : Map.Boxes)
			{
				bTeleportInside |= B.Distance(W.Feet) < B.Reach(W.Feet.Z, W.Size.Radius, W.Size.Height) - 1.6; // The probes are that much slimmer.
			}
			W.Velocity = {};
			W.Order.What = Command::Kind::Hold;
		}
		if (W.Order.bRepath && W.bMoving) { Repath(W); }
		W.bLent = W.Order.What != Command::Kind::Follow || W.Helper.IsRecovering();
	}

	/** Independent of the code under test, and denser. */
	bool PlayerSees(const Vec& Feet, const Body& Size) const
	{
		for (const Vec& Eye : Players)
		{
			for (int K = 0; K <= 8; ++K)
			{
				const Vec P = Feet.Up(5 + (Size.Height - 10) * K / 8), Side = (P - Eye).Unit2().Side() * (0.8 * Size.Radius);
				if (Map.SightClear(Eye, P) || Map.SightClear(Eye, P + Side) || Map.SightClear(Eye, P - Side)) { return true; }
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

inline void View::Count(int Cost) { Queries += Cost; All->Spent += Cost; }
inline SweepHit View::Sweep(const Vec& WorldFrom, const Vec& WorldTo, double Radius, double Height, bool bCharacters)
{
	Count(1);
	const Vec From = WorldFrom - All->Ride(), Way = WorldTo - WorldFrom;
	SweepHit Inside;
	All->Map.VisitBoxes(From, Radius, [&](std::size_t I)
	{
		if (!Inside.bHit && All->Map.Boxes[I].Distance(From) < All->Map.Boxes[I].Reach(From.Z, Radius, Height) - 0.01) { Inside = {true, true, 0, {}, I + 1}; }
	});
	if (Inside.bHit) { return Inside; }
	Vec Normal;
	int Hit;
	const double T = All->SweepAll(Self, From, Way, Radius, Height, bCharacters, Normal, Hit);
	if (Hit == -1) { return {}; }
	if (Hit == -2) { return {true, false, T, Normal, 0}; }
	const Box& B = All->Map.Boxes[static_cast<std::size_t>(Hit)];
	const double Flat = B.Reach(From.Z, Radius, Height) / Radius;
	const double Up = std::sqrt(std::max(0.0, 1 - Flat * Flat)) * (From.Z + Radius > B.Top ? 1 : -1);
	return {true, false, T, Normal * Flat + Vec{0, 0, Up}, static_cast<std::uint64_t>(Hit) + 1};
}
inline bool View::FindFloor(const Vec& Feet, double Up, double Down, Vec& Floor)
{
	Count(1);
	const bool bFound = All->Map.FloorUnder(Feet - All->Ride(), Up, Down, Floor);
	Floor = Floor + All->Ride();
	return bFound;
}
inline int View::FindNeighbours(const Vec& WorldFeet, double Reach, Neighbour* Found, int Max)
{
	Count(1);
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
		const bool bStands = Me.Mind == Brain::Mover ? W.Velocity.Length2() < 5 && (!W.bHelped || W.Helper.GetMotion() == Motion::Standing)
			: (!W.bWantsToMove || W.bArrived) && (W.Goal - Me.Goal).Length() > 300;
		Found[Num++].bParked = bStands && (W.Feet - Me.Goal).Length() > 300;
	}
	return Num;
}
inline bool View::NearestNav(const Vec& Feet, double Reach, Vec& Point)
{
	Count(1);
	const int S = All->Map.NearestSurface(Feet - All->Ride(), Reach, std::clamp(Reach, 60.0, 200.0));
	if (S >= 0) { Point = All->Map.SurfacePoint(S) + All->Ride(); }
	return S >= 0;
}
inline bool View::FindRoute(const Vec& From, const Vec& To, std::vector<Vec>& Points)
{
	Count(budget::Route);
	const bool bFound = All->Map.FindRoute(From - All->Ride(), To - All->Ride(), Points);
	for (Vec& P : Points) { P = P + All->Ride(); }
	return bFound;
}
inline void View::PathAhead(double Distance, std::vector<Vec>& Points)
{
	const Walker& W = All->Walkers[Self];
	Points = {W.Feet + All->Ride()};
	if (W.Mind == Brain::Mover)
	{
		if (!W.Answer.bWants) { return; }
		Points.push_back(W.Answer.Next + All->Ride());
		for (std::size_t I = 1; I < W.Path.size() && Distance > 0; ++I)
		{
			Points.push_back(W.Path[I] + All->Ride());
			Distance -= (Points.back() - Points[Points.size() - 2]).Length2();
		}
		return;
	}
	for (std::size_t I = W.Index; W.bMoving && I < W.Path.size() && Distance > 0; ++I)
	{
		const Vec P = W.Path[I] + All->Ride();
		Distance -= (P - Points.back()).Length2();
		Points.push_back(P);
	}
}
inline int View::FindEyes(Vec* Found, int Max)
{
	const int Num = std::min(Max, static_cast<int>(All->Players.size()));
	for (int I = 0; I < Num; ++I) { Found[I] = All->Players[static_cast<std::size_t>(I)] + All->Ride(); }
	return Num;
}
inline bool View::SightClear(const Vec& From, const Vec& To) { Count(1); return All->Map.SightClear(From - All->Ride(), To - All->Ride()); }
inline std::string View::ObjectName(std::uint64_t Object) { return All->Map.Boxes[static_cast<std::size_t>(Object - 1)].Name; }
inline bool View::MayLookNow() { return All->Spent < budget::Look; }
inline bool View::MayPlanNow() { return All->Spent < budget::Plan; }
}
