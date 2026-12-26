// The map of the matches: six rooms, an upper storey over two of them, two stairs with railings, narrow doorways,
// five doors that players buy, and clutter that the navmesh does not know.
#pragma once

#include "../../Plugins/AntiStuck/CoreTests/Sim.h"
#include "Core/HordeNavHorde.h"

namespace together
{
namespace horde = reuse::hordenav;
using sim::Level;
using sim::Vec;

struct DoorPlace
{
	const char* Id;
	const char* From;
	const char* To;
	int Price;
	/** The feet of its two posts. */
	Vec A, B;
	/** Of Level::Boxes. */
	std::size_t Box = 0;
};

struct Spot
{
	Vec P;
	/** 0 is where the match starts, 1 the west room, 2 the east. */
	int Zone = 0;
};

struct Map
{
	static constexpr double Radius = 34, Storey = 300;

	Level Base;
	std::vector<DoorPlace> Doors;
	std::vector<Spot> Spawns, Posts;
	std::vector<horde::Polygon> Surface;

	Map()
	{
		Base.MinX = Base.MinY = 0;
		Base.MaxX = 3600;
		Base.MaxY = 2000;
		Base.Nav.Radius = Radius;
		Base.Fence();
		for (int I = 0; I < 4; ++I) { Base.Boxes[static_cast<std::size_t>(I)].Top = 600; }

		// Walls. Openings are 120 to 200 cm wide for bodies of 68 cm.
		WallX(1000, 0, 1200, {{500, 620}});
		WallX(1000, 1200, 2400, {{1700, 1840, true, true}});
		WallX(1000, 2400, 3600, {{2900, 3030}});
		WallY(1200, 0, 1000, {{440, 560}});
		WallY(1200, 1000, 2000, {{1400, 1520}});
		WallY(2400, 0, 1000, {{150, 270}, {440, 560, false, true}});
		WallY(2400, 1000, 2000, {{1300, 1420}});

		// The upper floor, open above the first stairs.
		const auto Slab = [&](double X0, double Y0, double X1, double Y1) { Rect(X0, Y0, X1, Y1, 280, Storey, "Floor"); };
		Slab(1200, 0, 2400, 1720);
		Slab(1200, 1720, 1400, 2000);
		Slab(1800, 1720, 2400, 2000);
		Slab(1400, 1880, 1800, 2000);
		Rect(1390, 1710, 1800, 1720, Storey, Storey + 100, "Parapet");
		Rect(1390, 1880, 1800, 1890, Storey, Storey + 100, "Parapet");
		Rect(1390, 1720, 1400, 1880, Storey, Storey + 100, "Parapet");

		Stairs(1400, 1, 1800, 70);
		Stairs(2850, -1, 500, 70);
		Rect(2400, 430, 2450, 570, 0, Storey, "Landing");
		for (const double Side : {425.0, 575.0}) { Rail(2425, Side, 25, Storey + 95); }

		const auto Door = [&](const char* Id, const char* To, int Price, Vec A, Vec B)
		{
			const Vec Middle = (A + B) * 0.5, Half = (B - A) * 0.5;
			sim::Box& Leaf = Base.Add(Middle.X, Middle.Y, std::max(5.0, Half.X), std::max(5.0, Half.Y), A.Z + 270, 0, A.Z);
			Leaf.bNav = false; // The part that moves does not affect navigation.
			Leaf.Name = Id;
			Doors.push_back({Id, "start", To, Price, A, B, Base.Boxes.size() - 1});
		};
		Door("west_front", "west", 750, {500, 1000, 0}, {620, 1000, 0});
		Door("west_side", "west", 900, {1200, 1400, 0}, {1200, 1520, 0});
		Door("east_front", "east", 1000, {2400, 150, 0}, {2400, 270, 0});
		Door("east_back", "east", 1250, {2400, 1300, 0}, {2400, 1420, 0});
		Door("east_stairs", "east", 1500, {2400, 440, 300}, {2400, 560, 300});

		for (const Spot& S : {Spot{{100, 100, 0}, 0}, Spot{{100, 900, 0}, 0}, Spot{{1100, 100, 0}, 0}, Spot{{1300, 900, 0}, 0}, Spot{{2300, 900, 0}, 0},
			Spot{{1300, 100, 0}, 0}, Spot{{1300, 1100, 0}, 0}, Spot{{2300, 1900, 0}, 0}, Spot{{2300, 1100, 0}, 0}, Spot{{1300, 100, 300}, 0},
			Spot{{2300, 100, 300}, 0}, Spot{{2300, 1900, 300}, 0}, Spot{{1300, 1900, 300}, 0}, Spot{{1300, 1100, 300}, 0},
			Spot{{100, 1100, 0}, 1}, Spot{{100, 1900, 0}, 1}, Spot{{1100, 1900, 0}, 1},
			Spot{{3500, 100, 0}, 2}, Spot{{3500, 900, 0}, 2}, Spot{{2500, 1900, 0}, 2}, Spot{{3500, 1900, 0}, 2}, Spot{{3500, 1100, 0}, 2}}) { Spawns.push_back(S); }
		for (const Spot& S : {Spot{{300, 500, 0}, 0}, Spot{{900, 800, 0}, 0}, Spot{{1500, 300, 0}, 0}, Spot{{2100, 700, 0}, 0}, Spot{{1500, 1400, 0}, 0},
			Spot{{2200, 1500, 0}, 0}, Spot{{1500, 400, 300}, 0}, Spot{{2200, 300, 300}, 0}, Spot{{2000, 1300, 300}, 0}, Spot{{1950, 1800, 300}, 0},
			Spot{{300, 1500, 0}, 1}, Spot{{900, 1700, 0}, 1}, Spot{{800, 1200, 0}, 1},
			Spot{{2700, 800, 0}, 2}, Spot{{3300, 400, 0}, 2}, Spot{{3200, 1500, 0}, 2}, Spot{{2700, 1700, 0}, 2}}) { Posts.push_back(S); }

		Base.IndexBoxes();
		Base.BuildNav();
		Base.FieldsKept = 48;
		Base.BuildLinks();
		Bake();
	}

	/** The map with clutter in other places for each seed: crates, barrels and low barriers, never right in a doorway. */
	Level Cluttered(sim::Random& R, int Count) const
	{
		Level M = Base;
		const auto Near = [](const Vec& A, double X, double Y, double Z, double Distance)
		{
			return std::fabs(A.Z - Z) < 200 && std::hypot(A.X - X, A.Y - Y) < Distance;
		};
		while (Count > 0)
		{
			const bool bUpstairs = R.Below(4) == 0;
			const double X = bUpstairs ? R.In(1260, 2340) : R.In(60, 3540), Y = R.In(60, 1940), Z = bUpstairs ? Storey : 0;
			const bool bStairs = (X > 1300 && X < 1950 && Y > 1650) || (X > 2380 && X < 2980 && Y > 360 && Y < 640);
			const bool bInWay = std::any_of(Doors.begin(), Doors.end(), [&](const DoorPlace& D) { return Near((D.A + D.B) * 0.5, X, Y, Z, 160); })
				|| std::any_of(Spawns.begin(), Spawns.end(), [&](const Spot& S) { return Near(S.P, X, Y, Z, 130); })
				|| std::any_of(Posts.begin(), Posts.end(), [&](const Spot& S) { return Near(S.P, X, Y, Z, 130); })
				|| Near({1200, 500, 0}, X, Y, Z, 160) || Near({1770, 1000, 0}, X, Y, Z, 160) || Near({2965, 1000, 0}, X, Y, Z, 160) || Near({1770, 1000, 300}, X, Y, Z, 160);
			if (bStairs || bInWay || !Base.Free({X, Y, Z}, 60, Z + 5, Z + 170)) { continue; }
			const bool bBarrier = R.Below(3) == 0;
			sim::Box& B = M.Add(X, Y, bBarrier ? 6 : R.In(18, 45), bBarrier ? R.In(50, 90) : R.In(18, 45), Z + R.In(55, 95), R.In(0, 3.14), Z);
			B.bNav = false;
			B.Name = bBarrier ? "Barrier" : "Crate";
			--Count;
		}
		M.IndexBoxes();
		return M;
	}

private:
	/** 220 cm high, on the ground floor, on the upper one, or on both. */
	struct Opening { double From, To; bool bGround = true, bUpper = false; };

	void Rect(double X0, double Y0, double X1, double Y1, double Bottom, double Top, const char* Name)
	{
		Base.Add(0.5 * (X0 + X1), 0.5 * (Y0 + Y1), 0.5 * (X1 - X0), 0.5 * (Y1 - Y0), Top, 0, Bottom).Name = Name;
	}
	/** A wall 20 cm thick along X, with openings. */
	void WallX(double Y, double X0, double X1, std::initializer_list<Opening> Holes) { Wall(X0, X1, Holes, [&](double A, double B, double Low, double High) { Rect(A, Y - 10, B, Y + 10, Low, High, "Wall"); }); }
	void WallY(double X, double Y0, double Y1, std::initializer_list<Opening> Holes) { Wall(Y0, Y1, Holes, [&](double A, double B, double Low, double High) { Rect(X - 10, A, X + 10, B, Low, High, "Wall"); }); }
	template <class F>
	void Wall(double From, double To, std::initializer_list<Opening> Holes, F&& Put)
	{
		for (const Opening& H : Holes)
		{
			Put(From, H.From, 0, 600);
			if (!H.bGround) { Put(H.From, H.To, 0, 220); }
			Put(H.From, H.To, 220, H.bUpper ? Storey : 600);
			if (H.bUpper) { Put(H.From, H.To, Storey + 220, 600); }
			From = H.To;
		}
		Put(From, To, 0, 600);
	}
	void Rail(double X, double Y, double Half, double Top)
	{
		sim::Box& B = Base.Add(X, Y, Half, 5, Top, 0, Top - 110);
		B.bNav = false;
		B.Name = "StairRailing";
	}
	/** Sixteen steps up to the upper storey. The navmesh does not know the railings. */
	void Stairs(double X, int Way, double Y, double Half)
	{
		for (int I = 0; I < 16; ++I)
		{
			const double At = X + Way * (12.5 + 25 * I), Top = 18.75 * (I + 1);
			Rect(At - 12.5, Y - Half, At + 12.5, Y + Half, 0, Top, "Step");
			for (const double Side : {-1.0, 1.0}) { Rail(At, Y + Side * (Half + 5), 12.5, Top + 95); }
		}
	}

	/** What a navmesh generator makes of it: rectangles that know their neighbours, a radius away from walls and ledges. */
	void Bake()
	{
		Level Fine = Base;
		Fine.Nav.Cell = 12.5;
		Fine.Nav.Radius = Radius + 0.71 * 12.5; // So that all of a cell is clear, not only its middle.
		Fine.BuildNav();
		const auto SurfaceAt = [&](int C, double Z)
		{
			for (const int S : C < 0 ? std::vector<int>() : Fine.CellSurfaces[static_cast<std::size_t>(C)])
			{
				if (std::fabs(Fine.Surfaces[static_cast<std::size_t>(S)].Z - Z) <= Fine.Nav.Step) { return S; }
			}
			return -1;
		};
		// Ledges.
		const auto HasFloor = [&](double X, double Y, double Z)
		{
			bool bFound = Z < 60;
			Base.VisitBoxes({X, Y, Z}, 0, [&](std::size_t I)
			{
				const sim::Box& B = Base.Boxes[I];
				bFound |= B.bNav && std::fabs(B.Top - Z) < 60 && B.Distance({X, Y, Z}) <= 0;
			});
			return bFound || !Base.Free({X, Y, Z}, 1, Z + 45, Z + 170, true); // It keeps away from walls already.
		};
		std::vector<char> Keeps(Fine.Surfaces.size(), 1);
		for (std::size_t S = 0; S < Fine.Surfaces.size(); ++S)
		{
			const Vec P = Fine.SurfacePoint(static_cast<int>(S));
			for (int I = 0; I < 8 && Keeps[S]; ++I)
			{
				const double A = 0.785398 * I;
				Keeps[S] = HasFloor(P.X + Radius * std::cos(A), P.Y + Radius * std::sin(A), P.Z);
			}
		}
		// Only what can be walked to from the start, so not the tops of walls.
		std::vector<int> Island{SurfaceAt(Fine.CellAt(300, 500), 0)};
		std::vector<char> Reached(Fine.Surfaces.size());
		Reached[static_cast<std::size_t>(Island[0])] = 1;
		const auto Around = [&](int S, auto&& Visit)
		{
			const int C = Fine.Surfaces[static_cast<std::size_t>(S)].Cell, X = C % Fine.NX, Y = C / Fine.NX;
			for (const auto& [Dx, Dy] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}})
			{
				if (X + Dx < 0 || X + Dx >= Fine.NX || Y + Dy < 0 || Y + Dy >= Fine.NY) { continue; }
				const int T = SurfaceAt(C + Dx + Dy * Fine.NX, Fine.Surfaces[static_cast<std::size_t>(S)].Z);
				if (T >= 0 && Keeps[static_cast<std::size_t>(T)]) { Visit(T, C + Dx + Dy * Fine.NX); }
			}
		};
		for (std::size_t I = 0; I < Island.size(); ++I)
		{
			Around(Island[I], [&](int T, int) { if (!Reached[static_cast<std::size_t>(T)]) { Reached[static_cast<std::size_t>(T)] = 1; Island.push_back(T); } });
		}
		// Rectangles of one height.
		std::vector<int> PieceOf(Fine.Surfaces.size(), -1);
		std::sort(Island.begin(), Island.end());
		for (const int First : Island)
		{
			if (PieceOf[static_cast<std::size_t>(First)] >= 0) { continue; }
			const double Z = Fine.Surfaces[static_cast<std::size_t>(First)].Z;
			const int C = Fine.Surfaces[static_cast<std::size_t>(First)].Cell, X = C % Fine.NX, Y = C / Fine.NX, Own = static_cast<int>(Surface.size());
			const auto Fits = [&](int Cx, int Cy)
			{
				const int S = Cx < Fine.NX && Cy < Fine.NY ? SurfaceAt(Cy * Fine.NX + Cx, Z) : -1;
				return S >= 0 && Reached[static_cast<std::size_t>(S)] && PieceOf[static_cast<std::size_t>(S)] < 0
					&& std::fabs(Fine.Surfaces[static_cast<std::size_t>(S)].Z - Z) < 0.1 ? S : -1;
			};
			constexpr int Longest = 48;
			int W = 0, H = 0;
			while (W < Longest && Fits(X + W, Y) >= 0) { ++W; }
			for (bool bWhole = true; bWhole && H < Longest;)
			{
				for (int I = 0; I < W; ++I) { bWhole = bWhole && Fits(X + I, Y + H) >= 0; }
				for (int I = 0; bWhole && I < W; ++I) { PieceOf[static_cast<std::size_t>(Fits(X + I, Y + H))] = Own; }
				H += bWhole;
			}
			const float X0 = static_cast<float>(X * 12.5), Y0 = static_cast<float>(Y * 12.5), X1 = X0 + static_cast<float>(W * 12.5), Y1 = Y0 + static_cast<float>(H * 12.5), Zf = static_cast<float>(Z);
			Surface.push_back({{{X0, Y0, Zf}, {X1, Y0, Zf}, {X1, Y1, Zf}, {X0, Y1, Zf}}, {}});
		}
		for (const int S : Island)
		{
			std::vector<std::int32_t>& Known = Surface[static_cast<std::size_t>(PieceOf[static_cast<std::size_t>(S)])].Neighbors;
			Around(S, [&](int T, int)
			{
				const std::int32_t Other = PieceOf[static_cast<std::size_t>(T)];
				if (Other >= 0 && Other != PieceOf[static_cast<std::size_t>(S)] && std::find(Known.begin(), Known.end(), Other) == Known.end()) { Known.push_back(Other); }
			});
		}
	}

public:
	std::unique_ptr<horde::Graph> MakeGraph(horde::BuildStats* Stats = nullptr) const
	{
		horde::GraphConfig Config;
		Config.Inset = static_cast<float>(Radius);
		return horde::Graph::Build(Surface, Config, Stats);
	}
};
}
