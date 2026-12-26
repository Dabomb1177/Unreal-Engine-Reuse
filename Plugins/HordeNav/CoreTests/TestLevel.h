// A small level made of floors and walls, and a stand-in for the navigation mesh generator.
#pragma once

#include "Core/HordeNavGraph.h"
#include "coretest.h"

#include <map>
#include <random>

using namespace reuse::hordenav;

#if defined(__SANITIZE_ADDRESS__)
inline constexpr bool Slow = true;
#else
inline constexpr bool Slow = false;
#endif

/** Uniform numbers that are the same with every standard library. */
struct Dice
{
	explicit Dice(std::uint32_t Seed) : Engine(Seed) {}
	float Real(float Low, float High) { return Low + (High - Low) * float(Engine() >> 8) / float(1 << 24); }
	int Int(int Low, int High) { return Low + int(Engine() % std::uint32_t(High - Low + 1)); }
	std::mt19937 Engine;
};

struct Level
{
	/** Axis-aligned. The height changes evenly along X or along Y. */
	struct Floor
	{
		float X0, Y0, X1, Y1, Z0, Z1;
		bool bAlongX;
		float Height(float X, float Y) const
		{
			return Z0 + (Z1 - Z0) * (bAlongX ? (X - X0) / (X1 - X0) : (Y - Y0) / (Y1 - Y0));
		}
	};
	struct Solid
	{
		Vec2 A, B;
		float Low, High;
	};
	std::vector<Floor> Floors;
	std::vector<Solid> Walls;

	void Flat(float X0, float Y0, float X1, float Y1, float Z = 0) { Floors.push_back({X0, Y0, X1, Y1, Z, Z, true}); }
	void RampX(float X0, float Y0, float X1, float Y1, float Z0, float Z1) { Floors.push_back({X0, Y0, X1, Y1, Z0, Z1, true}); }
	void RampY(float X0, float Y0, float X1, float Y1, float Z0, float Z1) { Floors.push_back({X0, Y0, X1, Y1, Z0, Z1, false}); }
	void Wall(float X0, float Y0, float X1, float Y1, float Low = 0, float High = 250) { Walls.push_back({{X0, Y0}, {X1, Y1}, Low, High}); }
	void Room(float X0, float Y0, float X1, float Y1, float Z = 0)
	{
		Flat(X0, Y0, X1, Y1, Z);
		Box(X0, Y0, X1, Y1, Z);
	}
	void Box(float X0, float Y0, float X1, float Y1, float Z = 0)
	{
		Wall(X0, Y0, X1, Y0, Z, Z + 250);
		Wall(X1, Y0, X1, Y1, Z, Z + 250);
		Wall(X1, Y1, X0, Y1, Z, Z + 250);
		Wall(X0, Y1, X0, Y0, Z, Z + 250);
	}
	/** A wall along X with openings, given as pairs of X values. */
	void WallX(float X0, float X1, float Y, std::vector<std::pair<float, float>> Openings, float Z = 0)
	{
		for (const auto& [From, To] : Openings)
		{
			Wall(X0, Y, From, Y, Z, Z + 250);
			X0 = To;
		}
		Wall(X0, Y, X1, Y, Z, Z + 250);
	}
	void WallY(float Y0, float Y1, float X, std::vector<std::pair<float, float>> Openings, float Z = 0)
	{
		for (const auto& [From, To] : Openings)
		{
			Wall(X, Y0, X, From, Z, Z + 250);
			Y0 = To;
		}
		Wall(X, Y0, X, Y1, Z, Z + 250);
	}

	bool Stands(const Solid& W, float Z) const { return W.Low < Z + 170 && W.High > Z + 25; }

	/** Distance from a body standing at P to the nearest wall. */
	float Gap(Vec3 P) const
	{
		float Best = 1e9f;
		for (const Solid& W : Walls)
		{
			if (Stands(W, P.Z))
			{
				Best = std::min(Best, (P.Flat() - W.A - (W.B - W.A) * NearestOnSegment(P.Flat(), W.A, W.B)).Length());
			}
		}
		return Best;
	}
};

/** Voxels kept a radius away from walls, merged into rectangles that know their neighbours, like a tiled navigation mesh. */
struct Baked
{
	static constexpr float Voxel = 10;
	struct Sheet
	{
		int W, H, X0, Y0;
		std::vector<int> Rect; // -1 where nobody can stand
	};
	std::vector<Sheet> Sheets;
	std::vector<Polygon> Polygons;
	const Level* Source;

	int At(std::size_t Floor, int X, int Y) const
	{
		const Sheet& S = Sheets[Floor];
		X -= S.X0;
		Y -= S.Y0;
		return X >= 0 && Y >= 0 && X < S.W && Y < S.H ? S.Rect[Y * S.W + X] : -1;
	}
	float Height(std::size_t Floor, int X, int Y) const { return Source->Floors[Floor].Height((float(X) + 0.5f) * Voxel, (float(Y) + 0.5f) * Voxel); }

	/** Calls Visit(floor, x, y) for each voxel that can be stepped to. */
	template <class F>
	void Around(std::size_t Floor, int X, int Y, F&& Visit) const
	{
		constexpr int Dx[] = {1, -1, 0, 0}, Dy[] = {0, 0, 1, -1};
		for (int D = 0; D < 4; ++D)
		{
			for (std::size_t Other = 0; Other < Sheets.size(); ++Other)
			{
				if (At(Other, X + Dx[D], Y + Dy[D]) >= 0 && std::fabs(Height(Other, X + Dx[D], Y + Dy[D]) - Height(Floor, X, Y)) < 40)
				{
					Visit(Other, X + Dx[D], Y + Dy[D]);
				}
			}
		}
	}

	Baked(const Level& L, float NavRadius) : Source(&L)
	{
		const float Radius = NavRadius + Voxel * 0.71f; // So that all of a voxel, not only its middle, is clear.
		for (const Level::Floor& F : L.Floors)
		{
			Sheet S{int((F.X1 - F.X0) / Voxel), int((F.Y1 - F.Y0) / Voxel), int(std::floor(F.X0 / Voxel)), int(std::floor(F.Y0 / Voxel)), {}};
			S.Rect.assign(std::size_t(S.W) * S.H, -2);
			for (const Level::Solid& W : L.Walls)
			{
				const int Xa = std::max(0, int((std::min(W.A.X, W.B.X) - Radius) / Voxel) - S.X0 - 1), Xb = std::min(S.W - 1, int((std::max(W.A.X, W.B.X) + Radius) / Voxel) - S.X0 + 1);
				const int Ya = std::max(0, int((std::min(W.A.Y, W.B.Y) - Radius) / Voxel) - S.Y0 - 1), Yb = std::min(S.H - 1, int((std::max(W.A.Y, W.B.Y) + Radius) / Voxel) - S.Y0 + 1);
				for (int Y = Ya; Y <= Yb; ++Y)
				{
					for (int X = Xa; X <= Xb; ++X)
					{
						const Vec2 P{(float(X + S.X0) + 0.5f) * Voxel, (float(Y + S.Y0) + 0.5f) * Voxel};
						if (L.Stands(W, F.Height(P.X, P.Y)) && (P - W.A - (W.B - W.A) * NearestOnSegment(P, W.A, W.B)).Length() < Radius)
						{
							S.Rect[Y * S.W + X] = -1;
						}
					}
				}
			}
			Sheets.push_back(std::move(S));
		}
		for (std::size_t Floor = 0; Floor < Sheets.size(); ++Floor)
		{
			Merge(Floor);
		}
		for (std::size_t Floor = 0; Floor < Sheets.size(); ++Floor)
		{
			const Sheet& S = Sheets[Floor];
			for (int Y = S.Y0; Y < S.Y0 + S.H; ++Y)
			{
				for (int X = S.X0; X < S.X0 + S.W; ++X)
				{
					const int Own = At(Floor, X, Y);
					if (Own < 0)
					{
						continue;
					}
					Around(Floor, X, Y, [&](std::size_t Other, int Nx, int Ny)
					{
						const int Theirs = At(Other, Nx, Ny);
						std::vector<int>& Known = Polygons[Own].Neighbors;
						if (Theirs != Own && std::find(Known.begin(), Known.end(), Theirs) == Known.end())
						{
							Known.push_back(Theirs);
						}
					});
				}
			}
		}
	}

private:
	void Merge(std::size_t Floor)
	{
		constexpr int Longest = 64;
		Sheet& S = Sheets[Floor];
		const Level::Floor& F = Source->Floors[Floor];
		for (int Y = 0; Y < S.H; ++Y)
		{
			for (int X = 0; X < S.W; ++X)
			{
				if (S.Rect[Y * S.W + X] != -2)
				{
					continue;
				}
				const int Own = int(Polygons.size());
				int W = 0, H = 0;
				while (X + W < S.W && W < Longest && S.Rect[Y * S.W + X + W] == -2)
				{
					++W;
				}
				for (bool bWhole = true; bWhole && Y + H < S.H && H < Longest;)
				{
					for (int I = 0; I < W; ++I)
					{
						bWhole = bWhole && S.Rect[(Y + H) * S.W + X + I] == -2;
					}
					for (int I = 0; bWhole && I < W; ++I)
					{
						S.Rect[(Y + H) * S.W + X + I] = Own;
					}
					H += bWhole;
				}
				const float Xa = float(X + S.X0) * Voxel, Xb = Xa + float(W) * Voxel, Ya = float(Y + S.Y0) * Voxel, Yb = Ya + float(H) * Voxel;
				Polygon P;
				for (const Vec2 C : {Vec2{Xa, Ya}, Vec2{Xb, Ya}, Vec2{Xb, Yb}, Vec2{Xa, Yb}})
				{
					P.Points.push_back({C.X, C.Y, F.Height(C.X, C.Y)});
				}
				Polygons.push_back(std::move(P));
			}
		}
	}
};

inline std::unique_ptr<Graph> MakeGraph(const Level& L, float Radius = 35, float CellSize = 50)
{
	GraphConfig Config;
	Config.CellSize = CellSize;
	Config.Inset = Radius;
	return Graph::Build(Baked(L, Radius).Polygons, Config);
}

/** Rooms in a grid with a random door, or none, in every wall between them, and loose walls inside. */
inline Level RandomRooms(Dice& D, int Across, int Down, float Size)
{
	Level L;
	const float W = float(Across) * Size, H = float(Down) * Size;
	L.Flat(0, 0, W, H);
	L.Box(0, 0, W, H);
	const auto Doors = [&](int Count)
	{
		std::vector<std::pair<float, float>> Openings;
		for (int I = 0; I < Count; ++I)
		{
			if (D.Int(0, 4) > 0)
			{
				const float Width = D.Real(80, 260), At = float(I) * Size + D.Real(20, Size - Width - 20);
				Openings.emplace_back(At, At + Width);
			}
		}
		return Openings;
	};
	for (int I = 1; I < Down; ++I)
	{
		L.WallX(0, W, float(I) * Size, Doors(Across));
	}
	for (int I = 1; I < Across; ++I)
	{
		L.WallY(0, H, float(I) * Size, Doors(Down));
	}
	for (int I = 0; I < Across * Down; ++I)
	{
		const float X = D.Real(0, W), Y = D.Real(0, H);
		L.Wall(X, Y, X + D.Real(-250, 250), Y + D.Real(-250, 250));
	}
	return L;
}
