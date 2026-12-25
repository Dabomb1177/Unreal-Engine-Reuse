// Builds a navmesh from the test world in the steps in which Recast does it in Unreal, with its flaws: coarse
// cells that count as full when something touches them, rounded heights, no floor beside ledges and on
// steep steps, hollow solids with navmesh inside, and large polygons that ignore bumps and steps.
#pragma once

#include "TestWorld.h"

#include <map>

namespace testworld
{
/** Unreal's defaults for a new project. */
struct RecastSettings
{
	double CellSize = 19, CellHeight = 10, TileSize = 1000;
	/** Ledge Slope Filter Mode "Recast" also drops floor where the steps on both sides add up to more than one step height. */
	bool bFilterSlopes = true;
};

class Recast
{
public:
	std::vector<NavPoly> Polys;

	Recast(const World& InFrom, const Body& Agent, const RecastSettings& InSettings) : From(InFrom), Settings(InSettings)
	{
		Climb = static_cast<int>(std::ceil(Agent.StepHeight / Settings.CellHeight - 1e-6));
		Tall = static_cast<int>(std::ceil(Agent.Height / Settings.CellHeight - 1e-6));
		Rasterize(Agent);
		Filter();
		Connect();
		Erode(2 * static_cast<int>(std::ceil(Agent.Radius / Settings.CellSize - 1e-6)));
		MakePolys();
	}

	/** The height of the detail mesh, which follows the floor. */
	double HeightAt(std::int32_t Poly, const Vec& P) const
	{
		const Vec At = From.ToLocal(P);
		double Best = At.Z, Gap = 1e30;
		// The point can be on the border of its cell.
		for (const double DX : {0.0, -0.5, 0.5})
		{
			for (const double DY : {0.0, -0.5, 0.5})
			{
				const int X = Cell(At.X + DX, X0), Y = Cell(At.Y + DY, Y0);
				if (X < 0 || Y < 0 || X >= Wide || Y >= Deep)
				{
					continue;
				}
				for (const int I : Columns[Index(X, Y)])
				{
					const Span& One = Spans[static_cast<std::size_t>(I)];
					if (One.Poly == Poly && std::fabs(One.Z - At.Z) < Gap)
					{
						Best = One.Z;
						Gap = std::fabs(One.Z - At.Z);
					}
				}
			}
		}
		return Best + From.Offset.Z;
	}

private:
	struct Span
	{
		int X, Y, Low, High; // rounded heights
		double Z;            // the true height of its top
		bool bWalkable;
		int Next[4] = {-1, -1, -1, -1};
		int Edge = 1 << 20, Poly = -1;
	};
	const World& From;
	RecastSettings Settings;
	int Climb = 0, Tall = 0, Wide = 0, Deep = 0;
	double X0 = 1e30, Y0 = 1e30;
	std::vector<Span> Spans;
	std::vector<std::vector<int>> Columns;
	static constexpr int DX4[4] = {1, 0, -1, 0}, DY4[4] = {0, 1, 0, -1};

	std::size_t Index(int X, int Y) const { return static_cast<std::size_t>(Y * Wide + X); }
	int Cell(double Value, double Origin) const { return static_cast<int>(std::floor((Value - Origin) / Settings.CellSize)); }

	void Rasterize(const Body& Agent)
	{
		double X1 = -1e30, Y1 = -1e30;
		for (const Solid& One : From.Solids)
		{
			X0 = std::min(X0, One.LowX());
			Y0 = std::min(Y0, One.LowY());
			X1 = std::max(X1, One.HighX());
			Y1 = std::max(Y1, One.HighY());
		}
		const double Size = Settings.CellSize;
		// The grid is fixed to the world and not to the walls.
		X0 = std::floor(X0 / Size) * Size;
		Y0 = std::floor(Y0 / Size) * Size;
		Wide = Cell(X1, X0) + 1;
		Deep = Cell(Y1, Y0) + 1;
		std::vector<std::vector<Span>> Raw(static_cast<std::size_t>(Wide * Deep));
		const auto Add = [&](int X, int Y, double Low, double High, bool bWalkable) {
			Raw[Index(X, Y)].push_back({X, Y, static_cast<int>(std::floor(Low / Settings.CellHeight)), static_cast<int>(std::ceil(High / Settings.CellHeight - 1e-6)), High, bWalkable});
		};
		for (const Solid& S : From.Solids)
		{
			if (!S.bNav)
			{
				continue;
			}
			for (const Facet& F : S.Facets)
			{
				const auto [Left, Right] = std::minmax({F.A.X, F.B.X, F.C.X});
				const auto [Near, Far] = std::minmax({F.A.Y, F.B.Y, F.C.Y});
				for (int Y = Cell(Near, Y0); Y <= Cell(Far, Y0); ++Y)
				{
					for (int X = Cell(Left, X0); X <= Cell(Right, X0); ++X)
					{
						double Low = 1e30, High = -1e30;
						for (int N = 0; N < 25; ++N)
						{
							const double PX = X0 + (X + 0.25 * (N % 5)) * Size, PY = Y0 + (Y + 0.25 * (N / 5)) * Size;
							if (F.Covers(PX, PY))
							{
								Low = std::min(Low, F.Height(PX, PY));
								High = std::max(High, F.Height(PX, PY));
							}
						}
						if (Low <= High)
						{
							Add(X, Y, Low, High, S.bNavFloor && F.Slope() <= Agent.MaxSlopeDegrees);
						}
					}
				}
			}
			if (!S.Facets.empty())
			{
				continue;
			}
			for (int Y = Cell(S.LowY(), Y0); Y <= Cell(S.HighY(), Y0); ++Y)
			{
				for (int X = Cell(S.LowX(), X0); X <= Cell(S.HighX(), X0); ++X)
				{
					double High = -1e30;
					int Inside = 0;
					for (int N = 0; N < 25; ++N)
					{
						const Vec P = S.Turned(X0 + (X + 0.25 * (N % 5)) * Size, Y0 + (Y + 0.25 * (N / 5)) * Size);
						if (S.Covers(P.X, P.Y))
						{
							++Inside;
							High = std::max(High, S.Top(P.X, P.Y));
						}
					}
					// Something thinner than the points are apart.
					if (!Inside && !Touches(S, X, Y))
					{
						continue;
					}
					High = Inside ? High : S.TopLow;
					const bool bWalkable = S.bNavFloor && S.Slope() <= Agent.MaxSlopeDegrees;
					bool bDeep = Inside == 25;
					for (int N = 0; N < 4; ++N)
					{
						const Vec P = S.Turned(X0 + (X + N % 2) * Size + (N % 2 ? 1 : -1), Y0 + (Y + N / 2) * Size + (N / 2 ? 1 : -1));
						bDeep &= S.Covers(P.X, P.Y);
					}
					if (bDeep && High - S.Z0 > 2 * Settings.CellHeight)
					{
						// Only the faces of a mesh are drawn into the cells, so it is hollow.
						Add(X, Y, S.Z0, S.Z0, false);
						Add(X, Y, High - 1, High, bWalkable);
					}
					else
					{
						Add(X, Y, S.Z0, High, bWalkable);
					}
				}
			}
		}
		Columns.assign(Raw.size(), {});
		for (std::size_t C = 0; C < Raw.size(); ++C)
		{
			std::stable_sort(Raw[C].begin(), Raw[C].end(), [](const Span& A, const Span& B) { return A.Low < B.Low; });
			std::vector<Span> Merged;
			for (const Span& One : Raw[C])
			{
				if (Merged.empty() || One.Low > Merged.back().High)
				{
					Merged.push_back(One);
					continue;
				}
				Span& Last = Merged.back();
				const int Difference = One.High - Last.High;
				Last.bWalkable = std::abs(Difference) <= Climb ? Last.bWalkable || One.bWalkable : Difference > 0 ? One.bWalkable : Last.bWalkable;
				Last.High = std::max(Last.High, One.High);
				Last.Z = std::max(Last.Z, One.Z);
			}
			for (const Span& One : Merged)
			{
				Columns[C].push_back(static_cast<int>(Spans.size()));
				Spans.push_back(One);
			}
		}
	}

	bool Touches(const Solid& S, int X, int Y) const
	{
		const double Size = Settings.CellSize, CX = X0 + (X + 0.5) * Size, CY = Y0 + (Y + 0.5) * Size;
		const Vec P = S.Turned(CX, CY);
		const double Half = Size / 2 * (std::fabs(std::cos(S.Yaw)) + std::fabs(std::sin(S.Yaw)));
		return std::fabs(CX - (S.X0 + S.X1) / 2) <= S.ReachX() + Size / 2 && std::fabs(CY - (S.Y0 + S.Y1) / 2) <= S.ReachY() + Size / 2
			&& P.X >= S.X0 - Half && P.X <= S.X1 + Half && P.Y >= S.Y0 - Half && P.Y <= S.Y1 + Half;
	}

	int Ceiling(const std::vector<int>& Column, std::size_t K) const
	{
		return K + 1 < Column.size() ? Spans[static_cast<std::size_t>(Column[K + 1])].Low : 1 << 20;
	}

	void Filter()
	{
		// Low obstacles on walkable floor can be stepped on.
		for (const std::vector<int>& Column : Columns)
		{
			for (std::size_t K = 1; K < Column.size(); ++K)
			{
				Span& One = Spans[static_cast<std::size_t>(Column[K])];
				const Span& Below = Spans[static_cast<std::size_t>(Column[K - 1])];
				One.bWalkable |= Below.bWalkable && One.High - Below.High <= Climb;
			}
		}
		// Floor beside a drop is no floor, and neither is floor between a step down and a step up that are too much together.
		std::vector<int> Drop;
		for (int Y = 0; Y < Deep; ++Y)
		{
			for (int X = 0; X < Wide; ++X)
			{
				const std::vector<int>& Column = Columns[Index(X, Y)];
				for (std::size_t K = 0; K < Column.size(); ++K)
				{
					const Span& One = Spans[static_cast<std::size_t>(Column[K])];
					const int Top = Ceiling(Column, K);
					int Lowest = 1 << 20, Least = One.High, Most = One.High;
					for (int D = 0; D < 4; ++D)
					{
						const int NX = X + DX4[D], NY = Y + DY4[D];
						if (NX < 0 || NY < 0 || NX >= Wide || NY >= Deep)
						{
							Lowest = -(1 << 20);
							continue;
						}
						const std::vector<int>& Beside = Columns[Index(NX, NY)];
						const int First = Beside.empty() ? 1 << 20 : Spans[static_cast<std::size_t>(Beside[0])].Low;
						if (std::min(Top, First) - std::max(One.High, One.High - Climb - 1) > Tall)
						{
							Lowest = std::min(Lowest, -Climb - 1);
						}
						for (std::size_t N = 0; N < Beside.size(); ++N)
						{
							const Span& Other = Spans[static_cast<std::size_t>(Beside[N])];
							if (std::min(Top, Ceiling(Beside, N)) - std::max(One.High, Other.High) > Tall)
							{
								Lowest = std::min(Lowest, Other.High - One.High);
								if (std::abs(Other.High - One.High) <= Climb)
								{
									Least = std::min(Least, Other.High);
									Most = std::max(Most, Other.High);
								}
							}
						}
					}
					if (Lowest < -Climb || (Settings.bFilterSlopes && Most - Least > Climb))
					{
						Drop.push_back(Column[K]);
					}
				}
			}
		}
		for (const int I : Drop)
		{
			Spans[static_cast<std::size_t>(I)].bWalkable = false;
		}
		for (const std::vector<int>& Column : Columns)
		{
			for (std::size_t K = 0; K < Column.size(); ++K)
			{
				Span& One = Spans[static_cast<std::size_t>(Column[K])];
				One.bWalkable &= Ceiling(Column, K) - One.High >= Tall;
			}
		}
	}

	void Connect()
	{
		for (std::size_t C = 0; C < Columns.size(); ++C)
		{
			for (std::size_t K = 0; K < Columns[C].size(); ++K)
			{
				Span& One = Spans[static_cast<std::size_t>(Columns[C][K])];
				for (int D = 0; D < 4; ++D)
				{
					const int NX = One.X + DX4[D], NY = One.Y + DY4[D];
					if (NX < 0 || NY < 0 || NX >= Wide || NY >= Deep)
					{
						continue;
					}
					const std::vector<int>& Beside = Columns[Index(NX, NY)];
					for (std::size_t N = 0; N < Beside.size(); ++N)
					{
						const Span& Other = Spans[static_cast<std::size_t>(Beside[N])];
						if (One.bWalkable && Other.bWalkable && std::abs(Other.High - One.High) <= Climb
							&& std::min(Ceiling(Columns[C], K), Ceiling(Beside, N)) - std::max(One.High, Other.High) >= Tall)
						{
							One.Next[D] = Beside[N];
						}
					}
				}
			}
		}
	}

	void Erode(int Keep)
	{
		std::vector<int> Open;
		for (std::size_t I = 0; I < Spans.size(); ++I)
		{
			Span& One = Spans[I];
			if (!One.bWalkable || std::any_of(One.Next, One.Next + 4, [](int N) { return N < 0; }))
			{
				One.Edge = 0;
				Open.push_back(static_cast<int>(I));
			}
		}
		for (std::size_t Next = 0; Next < Open.size(); ++Next)
		{
			const Span Here = Spans[static_cast<std::size_t>(Open[Next])];
			const auto Offer = [&](int To, int Edge) {
				if (To >= 0 && Spans[static_cast<std::size_t>(To)].Edge > Edge)
				{
					Spans[static_cast<std::size_t>(To)].Edge = Edge;
					Open.push_back(To);
				}
			};
			for (int D = 0; D < 4; ++D)
			{
				Offer(Here.Next[D], Here.Edge + 2);
				if (Here.Next[D] >= 0)
				{
					Offer(Spans[static_cast<std::size_t>(Here.Next[D])].Next[(D + 1) % 4], Here.Edge + 3);
				}
			}
		}
		for (Span& One : Spans)
		{
			One.bWalkable &= One.Edge >= Keep;
		}
	}

	/** Rectangles within a tile, across bumps and steps. */
	void MakePolys()
	{
		const int TileCells = std::max(1, static_cast<int>(Settings.TileSize / Settings.CellSize));
		const auto Usable = [&](int I) { return I >= 0 && Spans[static_cast<std::size_t>(I)].bWalkable && Spans[static_cast<std::size_t>(I)].Poly < 0; };
		for (std::size_t I = 0; I < Spans.size(); ++I)
		{
			if (!Usable(static_cast<int>(I)))
			{
				continue;
			}
			std::vector<int> Row{static_cast<int>(I)};
			std::vector<std::vector<int>> Rows;
			const int TileX = Spans[I].X / TileCells, TileY = Spans[I].Y / TileCells;
			for (int Next = Spans[I].Next[0]; Usable(Next) && Spans[static_cast<std::size_t>(Next)].X / TileCells == TileX; Next = Spans[static_cast<std::size_t>(Next)].Next[0])
			{
				Row.push_back(Next);
			}
			while (true)
			{
				Rows.push_back(Row);
				std::vector<int> Up;
				for (const int J : Row)
				{
					Up.push_back(Spans[static_cast<std::size_t>(J)].Next[1]);
				}
				bool bWhole = std::all_of(Up.begin(), Up.end(), [&](int J) { return Usable(J) && Spans[static_cast<std::size_t>(J)].Y / TileCells == TileY; });
				for (std::size_t N = 0; bWhole && N + 1 < Up.size(); ++N)
				{
					bWhole = Spans[static_cast<std::size_t>(Up[N])].Next[0] == Up[N + 1];
				}
				if (!bWhole)
				{
					break;
				}
				Row = Up;
			}
			NavPoly One;
			for (const std::vector<int>& Cells : Rows)
			{
				for (const int J : Cells)
				{
					Spans[static_cast<std::size_t>(J)].Poly = static_cast<int>(Polys.size());
				}
			}
			const double Size = Settings.CellSize, A = X0 + Spans[I].X * Size, B = Y0 + Spans[I].Y * Size;
			const double C = A + static_cast<double>(Rows[0].size()) * Size, D = B + static_cast<double>(Rows.size()) * Size;
			const auto Height = [&](int J) { return Spans[static_cast<std::size_t>(J)].High * Settings.CellHeight; };
			for (const Vec& P : {Vec{A, B, Height(Rows.front().front())}, Vec{C, B, Height(Rows.front().back())}, Vec{C, D, Height(Rows.back().back())}, Vec{A, D, Height(Rows.back().front())}})
			{
				One.Corners.push_back(From.ToWorld(P));
			}
			Polys.push_back(One);
		}
		for (const Span& One : Spans)
		{
			for (int D = 0; D < 4 && One.Poly >= 0; ++D)
			{
				const int Other = One.Next[D] < 0 ? -1 : Spans[static_cast<std::size_t>(One.Next[D])].Poly;
				std::vector<std::int32_t>& All = Polys[static_cast<std::size_t>(One.Poly)].Neighbors;
				if (Other >= 0 && Other != One.Poly && std::find(All.begin(), All.end(), Other) == All.end())
				{
					All.push_back(Other);
				}
			}
		}
	}
};
}
