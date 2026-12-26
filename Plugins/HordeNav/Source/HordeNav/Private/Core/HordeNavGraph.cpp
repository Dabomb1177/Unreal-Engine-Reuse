#include "Core/HordeNavGraph.h"

#include <map>

namespace reuse::hordenav
{
namespace
{
/** Squared distance between two segments, and where along each it is reached. */
float SegmentGapSq(Vec2 A, Vec2 B, Vec2 C, Vec2 D, float& S, float& T)
{
	const Vec2 U = B - A, V = D - C, W = C - A;
	const float Det = U.Cross(V);
	if (std::fabs(Det) > 1e-6f)
	{
		S = W.Cross(V) / Det;
		T = W.Cross(U) / Det;
		if (S >= 0 && S <= 1 && T >= 0 && T <= 1)
		{
			return 0;
		}
	}
	float Best = 1e30f;
	const auto Try = [&](float Ts, float Tt)
	{
		const float Gap = (A + U * Ts - C - V * Tt).LengthSq();
		if (Gap < Best)
		{
			Best = Gap;
			S = Ts;
			T = Tt;
		}
	};
	Try(0, NearestOnSegment(A, C, D));
	Try(1, NearestOnSegment(B, C, D));
	Try(NearestOnSegment(C, A, B), 0);
	Try(NearestOnSegment(D, A, B), 1);
	return Best;
}

std::uint32_t ToCost(float Cm)
{
	return std::uint32_t(std::clamp(Cm * CostPerCm, 1.f, 6.4e7f));
}
}

void BucketGrid::Init(Vec2 Min, Vec2 Max, float WantedSize)
{
	constexpr float MaxBuckets = 4e6f;
	Low = Min;
	const Vec2 Extent{std::max(Max.X - Min.X, 0.f), std::max(Max.Y - Min.Y, 0.f)};
	Size = std::max(WantedSize, 1.f);
	while ((Extent.X / Size + 1) * (Extent.Y / Size + 1) > MaxBuckets)
	{
		Size *= 2;
	}
	Inverse = 1 / Size;
	Columns = std::int32_t(Extent.X * Inverse) + 1;
	Rows = std::int32_t(Extent.Y * Inverse) + 1;
}

/** Turns polygons into a graph. Lives for one call of Graph::Build. */
class GraphBuilder
{
public:
	GraphBuilder(std::span<const Polygon> InInput, Graph& InGraph, BuildStats& InStats)
		: Input(InInput), G(InGraph), Stats(InStats), Size(InGraph.Settings.CellSize)
	{
	}

	bool Run()
	{
		ReadPolygons();
		if (Polys.empty())
		{
			return false;
		}
		FindPortals();
		DropIslets();
		if (Stats.PolygonsUsed == 0)
		{
			return false;
		}
		BuildWalls();
		CutPieces();
		FindTouches();
		PlaceCells();
		JoinCells();
		MakeZones();
		MakeIslands();
		return true;
	}

private:
	struct Poly
	{
		std::int32_t First, Count;
		/** The grid squares its bounds cover, and where they start in PieceAt. */
		std::int32_t X0, Y0, W, H, FirstPiece;
	};
	struct Portal
	{
		std::int32_t P, Q;
		/** Along an edge of P, whose inside is on the left. */
		Vec2 A, B;
	};
	/** The part of one polygon inside one grid square. */
	struct Piece
	{
		std::int32_t Poly, X, Y;
		Vec2 Middle;
		float Area;
	};
	/** Two pieces meet around this point. */
	struct Touch
	{
		std::int32_t A, B;
		Vec3 At;
		float Length;
	};
	struct Covered
	{
		std::int32_t Edge;
		float From, To;
		bool operator<(const Covered& O) const { return Edge != O.Edge ? Edge < O.Edge : From < O.From; }
	};

	std::span<const Polygon> Input;
	Graph& G;
	BuildStats& Stats;
	const float Size;
	Vec2 Origin;

	std::vector<Vec3> Points;
	std::vector<Poly> Polys;
	/** Input index to index in Polys, or NoIndex when rejected. */
	std::vector<std::int32_t> Accepted;
	std::vector<std::int32_t> SourceOf;
	std::vector<Portal> Portals;
	std::vector<Covered> Covers;
	std::vector<Piece> Pieces;
	std::vector<std::int32_t> PieceAt, Group, PieceCell;
	std::vector<Touch> Touches;
	std::vector<std::pair<std::int32_t, std::int32_t>> Pairs;

	std::int32_t Square(float V, float Start) const { return std::int32_t(std::floor((V - Start) / Size)); }
	Vec3 Point(const Poly& P, std::int32_t I) const { return Points[P.First + (I >= P.Count ? I - P.Count : I)]; }

	void ReadPolygons()
	{
		Accepted.assign(Input.size(), NoIndex);
		Vec2 Min{1e30f, 1e30f};
		for (std::size_t I = 0; I < Input.size(); ++I)
		{
			const std::vector<Vec3>& Source = Input[I].Points;
			const std::int32_t First = std::int32_t(Points.size());
			bool bGood = Source.size() >= 3;
			float Area = 0;
			for (std::size_t K = 0; bGood && K < Source.size(); ++K)
			{
				const Vec3 A = Source[K], B = Source[(K + 1) % Source.size()];
				// Beyond ten kilometres a float no longer resolves a centimetre.
				bGood = A.IsFinite() && std::fabs(A.X) < 1e6f && std::fabs(A.Y) < 1e6f && std::fabs(A.Z) < 1e6f;
				Area += (A.Flat() - Source[0].Flat()).Cross(B.Flat() - Source[0].Flat());
			}
			bGood = bGood && std::fabs(Area) > 2;
			for (std::size_t K = 0; bGood && K < Source.size(); ++K)
			{
				Points.push_back(Source[Area > 0 ? K : Source.size() - 1 - K]);
			}
			const std::int32_t Count = std::int32_t(Points.size()) - First;
			for (std::int32_t K = 0; bGood && K < Count; ++K)
			{
				const Vec2 A = Points[First + K].Flat(), B = Points[First + (K + 1) % Count].Flat(), C = Points[First + (K + 2) % Count].Flat();
				bGood = (B - A).Cross(C - B) > -1e-2f * ((B - A).Length() + 1) * ((C - B).Length() + 1);
			}
			if (!bGood)
			{
				Points.resize(First);
				++Stats.PolygonsRejected;
				continue;
			}
			Accepted[I] = std::int32_t(Polys.size());
			SourceOf.push_back(Input[I].Source == NoIndex ? -2 - std::int32_t(I) : Input[I].Source);
			Polys.push_back({First, Count, 0, 0, 0, 0, 0});
			for (std::int32_t K = 0; K < Count; ++K)
			{
				Min.X = std::min(Min.X, Points[First + K].X);
				Min.Y = std::min(Min.Y, Points[First + K].Y);
			}
		}
		// Off the round numbers level designers use, so few edges run exactly along the grid.
		Origin = Min - Vec2{Size * 0.37f, Size * 0.41f};

		std::int64_t Squares = 0;
		for (std::size_t I = 0; I < Input.size(); ++I)
		{
			if (Accepted[I] == NoIndex)
			{
				continue;
			}
			Poly& P = Polys[Accepted[I]];
			Vec2 Lo{1e30f, 1e30f}, Hi{-1e30f, -1e30f};
			for (std::int32_t K = 0; K < P.Count; ++K)
			{
				const Vec3 V = Point(P, K);
				Lo = {std::min(Lo.X, V.X), std::min(Lo.Y, V.Y)};
				Hi = {std::max(Hi.X, V.X), std::max(Hi.Y, V.Y)};
			}
			P.X0 = Square(Lo.X, Origin.X);
			P.Y0 = Square(Lo.Y, Origin.Y);
			P.W = Square(Hi.X, Origin.X) - P.X0 + 1;
			P.H = Square(Hi.Y, Origin.Y) - P.Y0 + 1;
			P.FirstPiece = std::int32_t(Squares);
			if (Squares + std::int64_t(P.W) * P.H > 8'000'000)
			{
				P.Count = 0; // Too large to cover. It keeps its index but has no surface.
				P.W = P.H = 0;
				++Stats.PolygonsRejected;
				continue;
			}
			Squares += std::int64_t(P.W) * P.H;
			++Stats.PolygonsUsed;
		}
		PieceAt.assign(std::size_t(Squares), NoIndex);
	}

	void FindPortals()
	{
		std::vector<std::pair<std::int32_t, std::int32_t>> Wanted;
		for (std::size_t I = 0; I < Input.size(); ++I)
		{
			for (const std::int32_t N : Input[I].Neighbors)
			{
				if (Accepted[I] != NoIndex && N >= 0 && N < std::int32_t(Input.size()) && Accepted[N] != NoIndex && Accepted[N] != Accepted[I])
				{
					Wanted.emplace_back(std::minmax(Accepted[I], Accepted[N]));
				}
			}
		}
		std::sort(Wanted.begin(), Wanted.end());
		Wanted.erase(std::unique(Wanted.begin(), Wanted.end()), Wanted.end());

		constexpr float Tolerance = 3;
		std::map<std::pair<std::int32_t, std::int32_t>, bool> Sources;
		for (const auto& [PIndex, QIndex] : Wanted)
		{
			const Poly& P = Polys[PIndex];
			const Poly& Q = Polys[QIndex];
			bool bFound = false;
			for (std::int32_t I = 0; I < P.Count; ++I)
			{
				const Vec3 A = Point(P, I), B = Point(P, I + 1);
				const float Length = (B.Flat() - A.Flat()).Length();
				const Vec2 U = (B.Flat() - A.Flat()).Unit();
				for (std::int32_t K = 0; K < Q.Count && Length > 0.1f; ++K)
				{
					const Vec3 C = Point(Q, K), D = Point(Q, K + 1);
					const Vec2 V = D.Flat() - C.Flat();
					const float VLength = V.Length();
					// The two polygons lie on opposite sides, so their edges run opposite ways.
					if (VLength < 0.1f || U.Dot(V) > -0.9f * VLength || std::fabs(U.Cross(C.Flat() - A.Flat())) > Tolerance
						|| std::fabs(U.Cross(D.Flat() - A.Flat())) > Tolerance)
					{
						continue;
					}
					const float Tc = U.Dot(C.Flat() - A.Flat()), Td = U.Dot(D.Flat() - A.Flat());
					const float From = std::max(0.f, Td), To = std::min(Length, Tc);
					if (To - From < 0.5f)
					{
						continue;
					}
					const float Mid = (From + To) / 2;
					const float Zp = A.Z + (B.Z - A.Z) * Mid / Length;
					const float Zq = C.Z + (D.Z - C.Z) * std::clamp((Tc - Mid) / (Tc - Td), 0.f, 1.f);
					if (std::fabs(Zp - Zq) > G.Settings.MaxStep)
					{
						continue;
					}
					bFound = true;
					Portals.push_back({PIndex, QIndex, A.Flat() + U * From, A.Flat() + U * To});
					Covers.push_back({P.First + I, From, To});
					Covers.push_back({Q.First + K, std::clamp(Tc - To, 0.f, VLength), std::clamp(Tc - From, 0.f, VLength)});
				}
			}
			// Pieces of two polygons are all listed as neighbours, though few of them touch.
			const std::int32_t PSource = SourceOf[PIndex], QSource = SourceOf[QIndex];
			if (PSource != QSource)
			{
				bool& bTouch = Sources[{std::min(PSource, QSource), std::max(PSource, QSource)}];
				bTouch = bTouch || bFound;
			}
		}
		for (const auto& [Pair, bTouch] : Sources)
		{
			++Stats.Pairs;
			Stats.PairsWithoutEdge += !bTouch;
		}
		std::sort(Covers.begin(), Covers.end());
	}

	/** Navigation meshes have scraps on crates and in corners. An agent pushed onto one would belong to it and never leave. */
	void DropIslets()
	{
		std::vector<std::int32_t> Leader(Polys.size());
		for (std::size_t I = 0; I < Leader.size(); ++I)
		{
			Leader[I] = std::int32_t(I);
		}
		const auto Root = [&](std::int32_t I)
		{
			while (Leader[I] != I)
			{
				I = Leader[I] = Leader[Leader[I]];
			}
			return I;
		};
		for (const Portal& D : Portals)
		{
			Leader[Root(D.P)] = Root(D.Q);
		}
		std::vector<float> Areas(Polys.size(), 0.f);
		for (std::size_t I = 0; I < Polys.size(); ++I)
		{
			const Poly& P = Polys[I];
			for (std::int32_t K = 2; K < P.Count; ++K)
			{
				const Vec2 A = Point(P, 0).Flat();
				Areas[Root(std::int32_t(I))] += (Point(P, K - 1).Flat() - A).Cross(Point(P, K).Flat() - A) / 2;
			}
		}
		const auto IsIslet = [&](std::int32_t I) { return Areas[Root(I)] < Graph::SmallestIsland; };
		for (std::size_t I = 0; I < Polys.size(); ++I)
		{
			if (Leader[I] == std::int32_t(I) && !IsIslet(std::int32_t(I)))
			{
				++Stats.Islands;
				Stats.Area += Areas[I] / 1e4f;
				Stats.LargestIsland = std::max(Stats.LargestIsland, Areas[I] / 1e4f);
			}
		}
		std::erase_if(Portals, [&](const Portal& D) { return IsIslet(D.P); });
		for (std::size_t I = 0; I < Polys.size(); ++I)
		{
			if (Polys[I].Count > 0 && IsIslet(std::int32_t(I)))
			{
				Polys[I].Count = 0;
				--Stats.PolygonsUsed;
				++Stats.PolygonsIgnored;
			}
		}
	}

	/** Every stretch of polygon edge without a neighbour is a wall. */
	void BuildWalls()
	{
		std::size_t Next = 0;
		Vec2 Hi{-1e30f, -1e30f};
		for (const Poly& P : Polys)
		{
			for (std::int32_t I = 0; I < P.Count; ++I)
			{
				const Vec3 A = Point(P, I), B = Point(P, I + 1);
				Hi = {std::max(Hi.X, A.X), std::max(Hi.Y, A.Y)};
				const float Length = (B.Flat() - A.Flat()).Length();
				const auto AddWall = [&](float From, float To)
				{
					if (To - From > 1)
					{
						G.Walls.push_back({Mix(A, B, From / Length), Mix(A, B, To / Length), G.Settings.Inset, true});
					}
				};
				float Done = 0;
				while (Next < Covers.size() && Covers[Next].Edge < P.First + I)
				{
					++Next;
				}
				for (; Next < Covers.size() && Covers[Next].Edge == P.First + I; ++Next)
				{
					AddWall(Done, Covers[Next].From);
					Done = std::max(Done, Covers[Next].To);
				}
				AddWall(Done, Length);
			}
		}
		JoinWalls();
		G.Low = Origin;
		G.CellGrid.Init(Origin, Hi, Size);
		G.WallGrid.Init(Origin, Hi, 2 * Size);
		FillWallGrid();
	}

	/** Merges walls that run on in a straight line, and notes which ends stick out into the surface. */
	void JoinWalls()
	{
		const std::int32_t Count = std::int32_t(G.Walls.size());
		std::vector<std::int32_t> Order(Count), After(Count, NoIndex);
		std::vector<std::uint8_t> Continues(Count, 0);
		for (std::int32_t I = 0; I < Count; ++I)
		{
			Order[I] = I;
		}
		std::sort(Order.begin(), Order.end(), [&](std::int32_t L, std::int32_t R)
		{
			const Vec3 A = G.Walls[L].A, B = G.Walls[R].A;
			return A.X != B.X ? A.X < B.X : A.Y != B.Y ? A.Y < B.Y : L < R;
		});
		constexpr float Same = 1;
		for (std::int32_t I = 0; I < Count; ++I)
		{
			Graph::Wall& W = G.Walls[I];
			std::int32_t Found = NoIndex, Matches = 0;
			auto At = std::lower_bound(Order.begin(), Order.end(), W.B.X - Same, [&](std::int32_t K, float X) { return G.Walls[K].A.X < X; });
			for (; At != Order.end() && G.Walls[*At].A.X <= W.B.X + Same; ++At)
			{
				if (std::fabs(G.Walls[*At].A.Y - W.B.Y) <= Same && std::fabs(G.Walls[*At].A.Z - W.B.Z) <= G.Settings.MaxStep)
				{
					Found = *At;
					++Matches;
				}
			}
			if (Matches != 1 || Found == I)
			{
				continue; // A loose end, or surfaces that touch in one point. Treating it as a corner is always safe.
			}
			Graph::Wall& N = G.Walls[Found];
			const Vec2 U = (W.B.Flat() - W.A.Flat()).Unit(), V = (N.B.Flat() - N.A.Flat()).Unit();
			if (U.Cross(V) > -0.01f && (U.Cross(V) > 0.01f || U.Dot(V) > 0))
			{
				W.bCornerB = N.bCornerA = false;
				if (U.Cross(V) < 0.01f && std::fabs(W.B.Z - N.A.Z) < 1)
				{
					After[I] = Found;
					Continues[Found] = 1;
				}
			}
		}
		constexpr float Longest = 400;
		std::vector<Graph::Wall> Joined;
		std::vector<std::uint8_t> Done(Count, 0);
		for (const bool bLoops : {false, true})
		{
			for (std::int32_t I = 0; I < Count; ++I)
			{
				if (Done[I] || (Continues[I] && !bLoops))
				{
					continue;
				}
				Graph::Wall W = G.Walls[I];
				Done[I] = 1;
				for (std::int32_t N = After[I]; N != NoIndex && !Done[N]; N = After[N])
				{
					const Graph::Wall& Next = G.Walls[N];
					Done[N] = 1;
					const float T = NearestOnSegment(W.B.Flat(), W.A.Flat(), Next.B.Flat());
					// Straight in height as well, as far as anyone standing beside it could tell.
					if ((Next.B.Flat() - W.A.Flat()).Length() > Longest || std::fabs(Mix(W.A, Next.B, T).Z - W.B.Z) > 5)
					{
						Joined.push_back(W);
						W = Next;
					}
					else
					{
						W.B = Next.B;
						W.bCornerB = Next.bCornerB;
					}
				}
				Joined.push_back(W);
			}
		}
		G.Walls = std::move(Joined);
	}

	void FillWallGrid()
	{
		const BucketGrid& Grid = G.WallGrid;
		G.WallStart.assign(Grid.Num() + 1, 0);
		for (const bool bCount : {true, false})
		{
			for (std::size_t I = 0; I < G.Walls.size(); ++I)
			{
				const Vec3 A = G.Walls[I].A, B = G.Walls[I].B;
				for (std::int32_t R = Grid.Row(std::min(A.Y, B.Y)); R <= Grid.Row(std::max(A.Y, B.Y)); ++R)
				{
					for (std::int32_t C = Grid.Column(std::min(A.X, B.X)); C <= Grid.Column(std::max(A.X, B.X)); ++C)
					{
						if (bCount)
						{
							++G.WallStart[Grid.Index(C, R)];
						}
						else
						{
							G.WallItems[--G.WallStart[Grid.Index(C, R)]] = std::int32_t(I);
						}
					}
				}
			}
			if (bCount)
			{
				for (std::int32_t I = 1; I <= Grid.Num(); ++I)
				{
					G.WallStart[I] += G.WallStart[I - 1];
				}
				G.WallItems.resize(G.WallStart.back());
			}
		}
	}

	void CutPieces()
	{
		std::vector<Vec2> Shape, Cut;
		const auto Clip = [&](Vec2 Normal, float Limit)
		{
			Cut.clear();
			for (std::size_t I = 0; I < Shape.size(); ++I)
			{
				const Vec2 A = Shape[I], B = Shape[I + 1 < Shape.size() ? I + 1 : 0];
				const float Da = A.Dot(Normal) - Limit, Db = B.Dot(Normal) - Limit;
				if (Da <= 0)
				{
					Cut.push_back(A);
				}
				if ((Da < 0 && Db > 0) || (Da > 0 && Db < 0))
				{
					Cut.push_back(A + (B - A) * (Da / (Da - Db)));
				}
			}
			Shape.swap(Cut);
		};
		for (std::size_t Index = 0; Index < Polys.size(); ++Index)
		{
			const Poly& P = Polys[Index];
			for (std::int32_t Y = 0; Y < P.H; ++Y)
			{
				for (std::int32_t X = 0; X < P.W; ++X)
				{
					// Relative to the square's corner, where floats are precise.
					const Vec2 Corner = Origin + Vec2{float(P.X0 + X) * Size, float(P.Y0 + Y) * Size};
					Shape.clear();
					for (std::int32_t K = 0; K < P.Count; ++K)
					{
						Shape.push_back(Point(P, K).Flat() - Corner);
					}
					Clip({-1, 0}, 0);
					Clip({1, 0}, Size);
					Clip({0, -1}, 0);
					Clip({0, 1}, Size);
					float Area = 0;
					Vec2 Sum;
					for (std::size_t K = 1; K + 1 < Shape.size(); ++K)
					{
						const float Twice = (Shape[K] - Shape[0]).Cross(Shape[K + 1] - Shape[0]);
						Area += Twice / 2;
						Sum = Sum + (Shape[0] + Shape[K] + Shape[K + 1]) * (Twice / 6);
					}
					if (Area > 0.05f)
					{
						PieceAt[P.FirstPiece + Y * P.W + X] = std::int32_t(Pieces.size());
						Pieces.push_back({std::int32_t(Index), P.X0 + X, P.Y0 + Y, Corner + Sum * (1 / Area), Area});
					}
				}
			}
		}
	}

	std::int32_t FindPiece(std::int32_t PolyIndex, std::int32_t X, std::int32_t Y) const
	{
		const Poly& P = Polys[PolyIndex];
		X -= P.X0;
		Y -= P.Y0;
		return X >= 0 && Y >= 0 && X < P.W && Y < P.H ? PieceAt[P.FirstPiece + Y * P.W + X] : NoIndex;
	}

	/** The piece of the polygon at, or failing that next to, a point on its edge. */
	std::int32_t PieceBeside(std::int32_t PolyIndex, Vec2 At) const
	{
		const std::int32_t X = Square(At.X, Origin.X), Y = Square(At.Y, Origin.Y);
		std::int32_t Found = FindPiece(PolyIndex, X, Y);
		float Best = 1e30f;
		for (std::int32_t I = 0; Found == NoIndex && I < 9; ++I)
		{
			const std::int32_t Other = FindPiece(PolyIndex, X + I % 3 - 1, Y + I / 3 - 1);
			if (Other != NoIndex && (Pieces[Other].Middle - At).LengthSq() < Best)
			{
				Best = (Pieces[Other].Middle - At).LengthSq();
				Found = Other;
			}
		}
		return Found;
	}

	float HeightAt(const Poly& P, Vec2 At) const
	{
		const Vec3 A = Point(P, 0);
		float Result = A.Z, Worst = -1e30f;
		for (std::int32_t I = 1; I + 1 < P.Count; ++I)
		{
			const Vec3 B = Point(P, I), C = Point(P, I + 1);
			const Vec2 U = B.Flat() - A.Flat(), V = C.Flat() - A.Flat(), W = At - A.Flat();
			const float Det = U.Cross(V);
			if (Det < 1e-3f)
			{
				continue;
			}
			const float S = W.Cross(V) / Det, T = U.Cross(W) / Det;
			const float Inside = std::min({S, T, 1 - S - T});
			if (Inside > Worst)
			{
				Worst = Inside;
				Result = A.Z + S * (B.Z - A.Z) + T * (C.Z - A.Z);
			}
		}
		return Result;
	}

	bool Contains(const Poly& P, Vec2 At) const
	{
		for (std::int32_t I = 0; I < P.Count; ++I)
		{
			const Vec2 A = Point(P, I).Flat(), B = Point(P, I + 1).Flat();
			if ((B - A).Cross(At - A) < 0)
			{
				return false;
			}
		}
		return P.Count > 0;
	}

	/** The stretch of a grid line inside a polygon. */
	bool CutLine(const Poly& P, bool bVertical, float Value, float& From, float& To) const
	{
		From = 1e30f;
		To = -1e30f;
		for (std::int32_t I = 0; I < P.Count; ++I)
		{
			const Vec2 A = Point(P, I).Flat(), B = Point(P, I + 1).Flat();
			const float Da = (bVertical ? A.X : A.Y) - Value, Db = (bVertical ? B.X : B.Y) - Value;
			if ((Da > 0 && Db > 0) || (Da < 0 && Db < 0))
			{
				continue;
			}
			const float T = Da == Db ? 0.f : Da / (Da - Db);
			const float V = bVertical ? A.Y + (B.Y - A.Y) * T : A.X + (B.X - A.X) * T;
			From = std::min(From, V);
			To = std::max(To, V);
		}
		return To > From;
	}

	void AddTouch(std::int32_t A, std::int32_t B, Vec2 At, float Length)
	{
		if (A != NoIndex && B != NoIndex)
		{
			Touches.push_back({A, B, {At.X, At.Y, HeightAt(Polys[Pieces[A].Poly], At)}, Length});
		}
	}

	void FindTouches()
	{
		constexpr float Least = 0.1f;
		for (std::size_t Index = 0; Index < Polys.size(); ++Index)
		{
			const Poly& P = Polys[Index];
			for (const bool bVertical : {true, false})
			{
				for (std::int32_t I = 1; I < (bVertical ? P.W : P.H); ++I)
				{
					const std::int32_t Line = (bVertical ? P.X0 : P.Y0) + I;
					const float Value = (bVertical ? Origin.X : Origin.Y) + float(Line) * Size;
					const float Start = bVertical ? Origin.Y : Origin.X;
					float From, To;
					if (!CutLine(P, bVertical, Value, From, To))
					{
						continue;
					}
					for (std::int32_t K = Square(From, Start); K <= Square(To, Start); ++K)
					{
						const float A = std::max(From, Start + float(K) * Size), B = std::min(To, Start + float(K + 1) * Size);
						if (B - A > Least)
						{
							const float M = (A + B) / 2;
							const std::int32_t PolyIndex = std::int32_t(Index);
							if (bVertical)
							{
								AddTouch(FindPiece(PolyIndex, Line - 1, K), FindPiece(PolyIndex, Line, K), {Value, M}, B - A);
							}
							else
							{
								AddTouch(FindPiece(PolyIndex, K, Line - 1), FindPiece(PolyIndex, K, Line), {M, Value}, B - A);
							}
						}
					}
				}
			}
		}
		std::vector<float> Cuts;
		for (const Portal& D : Portals)
		{
			const Vec2 Along = D.B - D.A;
			const float Length = Along.Length();
			Cuts.assign({0.f, 1.f});
			const auto CutAt = [&](float A, float B, float Start)
			{
				for (std::int32_t K = Square(std::min(A, B), Start) + 1; Start + float(K) * Size < std::max(A, B); ++K)
				{
					Cuts.push_back((Start + float(K) * Size - A) / (B - A));
				}
			};
			CutAt(D.A.X, D.B.X, Origin.X);
			CutAt(D.A.Y, D.B.Y, Origin.Y);
			std::sort(Cuts.begin(), Cuts.end());
			for (std::size_t I = 0; I + 1 < Cuts.size(); ++I)
			{
				const float Part = (Cuts[I + 1] - Cuts[I]) * Length;
				if (Part > Least)
				{
					const Vec2 At = D.A + Along * ((Cuts[I] + Cuts[I + 1]) / 2);
					const Vec2 Aside = Along.Unit().Left() * 0.05f;
					AddTouch(PieceBeside(D.P, At + Aside), PieceBeside(D.Q, At - Aside), At, Part);
				}
			}
		}
	}

	std::int32_t Root(std::int32_t I)
	{
		while (Group[I] != I)
		{
			I = Group[I] = Group[Group[I]];
		}
		return I;
	}

	std::int32_t AddCell(Vec3 At)
	{
		G.Positions.push_back(At);
		return std::int32_t(G.Positions.size()) - 1;
	}

	Vec3 OnPoly(std::int32_t PolyIndex, Vec2 At) const { return {At.X, At.Y, HeightAt(Polys[PolyIndex], At)}; }

	/** One cell for each connected patch in a square, or several when one cannot see every way out. */
	void PlaceCells()
	{
		const std::int32_t Count = std::int32_t(Pieces.size());
		Group.resize(Count);
		for (std::int32_t I = 0; I < Count; ++I)
		{
			Group[I] = I;
		}
		for (const Touch& T : Touches)
		{
			if (Pieces[T.A].X == Pieces[T.B].X && Pieces[T.A].Y == Pieces[T.B].Y)
			{
				const std::int32_t A = Root(T.A), B = Root(T.B);
				Group[std::max(A, B)] = std::min(A, B);
			}
		}
		std::vector<std::int32_t> Order(Count), FirstTouch(Count + 1, 0), TouchItems(Touches.size() * 2);
		for (std::int32_t I = 0; I < Count; ++I)
		{
			Order[I] = I;
			Group[I] = Root(I);
		}
		std::stable_sort(Order.begin(), Order.end(), [&](std::int32_t A, std::int32_t B) { return Group[A] < Group[B]; });
		for (const Touch& T : Touches)
		{
			++FirstTouch[T.A];
			++FirstTouch[T.B];
		}
		for (std::int32_t I = 1; I <= Count; ++I)
		{
			FirstTouch[I] += FirstTouch[I - 1];
		}
		for (std::size_t I = 0; I < Touches.size(); ++I)
		{
			TouchItems[--FirstTouch[Touches[I].A]] = std::int32_t(I);
			TouchItems[--FirstTouch[Touches[I].B]] = std::int32_t(I);
		}

		PieceCell.assign(Count, NoIndex);
		for (std::int32_t Begin = 0, End = 0; Begin < Count; Begin = End)
		{
			while (End < Count && Group[Order[End]] == Group[Order[Begin]])
			{
				++End;
			}
			const std::span<const std::int32_t> Members(Order.data() + Begin, std::size_t(End - Begin));
			const auto PolyAt = [&](Vec2 At)
			{
				for (const std::int32_t M : Members)
				{
					if (Contains(Polys[Pieces[M].Poly], At))
					{
						return Pieces[M].Poly;
					}
				}
				return NoIndex;
			};
			const auto SeesAll = [&](Vec3 At)
			{
				for (const std::int32_t M : Members)
				{
					for (std::int32_t I = FirstTouch[M]; I < FirstTouch[M + 1]; ++I)
					{
						if (G.Blocked(At, Touches[TouchItems[I]].At))
						{
							return false;
						}
					}
				}
				return true;
			};

			std::int32_t Largest = Members[0];
			Vec2 Sum;
			float Area = 0;
			for (const std::int32_t M : Members)
			{
				Largest = Pieces[M].Area > Pieces[Largest].Area ? M : Largest;
				Sum = Sum + Pieces[M].Middle * Pieces[M].Area;
				Area += Pieces[M].Area;
			}
			Vec2 Middle = Sum * (1 / Area);
			std::int32_t Under = PolyAt(Middle);
			if (Under == NoIndex)
			{
				Middle = Pieces[Largest].Middle;
				Under = Pieces[Largest].Poly;
			}
			const Vec3 Plain = OnPoly(Under, Middle), Roomier = MoveFromWalls(Plain, Pieces[Largest], PolyAt);
			if (SeesAll(Roomier) || (Members.size() == 1) || SeesAll(Plain))
			{
				const std::int32_t Cell = AddCell(SeesAll(Roomier) ? Roomier : Plain);
				for (const std::int32_t M : Members)
				{
					PieceCell[M] = Cell;
				}
				continue;
			}
			for (const std::int32_t M : Members)
			{
				PieceCell[M] = AddCell(OnPoly(Pieces[M].Poly, Pieces[M].Middle));
			}
		}
	}

	/** In narrow places, the roomiest point of the square: it tells how wide the way through is. */
	template <class F>
	Vec3 MoveFromWalls(Vec3 Plain, const Piece& In, F&& PolyAt) const
	{
		const float Reach = Size + G.Settings.Inset;
		const float Now = G.WallDistance(Plain, Reach);
		if (Now >= G.Settings.Inset + Size / 2)
		{
			return Plain;
		}
		Vec3 Best = Plain;
		float BestScore = Now;
		const Vec2 Corner = Origin + Vec2{float(In.X) * Size, float(In.Y) * Size};
		for (std::int32_t I = 0; I < 49; ++I)
		{
			const Vec2 At = Corner + Vec2{float(I % 7) + 0.5f, float(I / 7) + 0.5f} * (Size / 7);
			const std::int32_t Under = PolyAt(At);
			if (Under == NoIndex)
			{
				continue;
			}
			const Vec3 Candidate = OnPoly(Under, At);
			const float Score = G.WallDistance(Candidate, Reach) - 0.1f * (At - Plain.Flat()).Length();
			if (Score > BestScore)
			{
				Best = Candidate;
				BestScore = Score;
			}
		}
		return Best;
	}

	void JoinCells()
	{
		// Forced links keep every connection between pieces; the rest only make routes straighter.
		struct Join
		{
			std::int32_t A, B, Touch;
		};
		std::vector<Join> Joins;
		for (std::size_t I = 0; I < Touches.size(); ++I)
		{
			const auto [A, B] = std::minmax(PieceCell[Touches[I].A], PieceCell[Touches[I].B]);
			if (A != B)
			{
				Joins.push_back({A, B, std::int32_t(I)});
			}
		}
		std::sort(Joins.begin(), Joins.end(), [&](const Join& L, const Join& R)
		{
			return L.A != R.A ? L.A < R.A : L.B != R.B ? L.B < R.B : Touches[L.Touch].Length > Touches[R.Touch].Length;
		});
		for (std::size_t I = 0; I < Joins.size(); ++I)
		{
			const auto [A, B, T] = Joins[I];
			if (I > 0 && Joins[I - 1].A == A && Joins[I - 1].B == B)
			{
				continue;
			}
			if (G.Blocked(G.Positions[A], G.Positions[B]))
			{
				const std::int32_t Corner = AddCell(Touches[T].At);
				Pairs.emplace_back(A, Corner);
				Pairs.emplace_back(B, Corner);
			}
			else
			{
				Pairs.emplace_back(A, B);
			}
		}

		FillCellGrid();
		const std::int32_t Count = G.CellCount();
		const BucketGrid& Grid = G.CellGrid;
		struct Candidate
		{
			float Distance;
			std::int32_t Cell;
			bool operator<(const Candidate& O) const { return Distance != O.Distance ? Distance < O.Distance : Cell < O.Cell; }
		};
		std::vector<Candidate> Close;
		for (std::int32_t Cell = 0; Cell < Count; ++Cell)
		{
			const Vec3 P = G.Positions[Cell];
			Close.clear();
			for (std::int32_t R = Grid.Row(P.Y - Size); R <= Grid.Row(P.Y + Size); ++R)
			{
				for (std::int32_t C = Grid.Column(P.X - Size); C <= Grid.Column(P.X + Size); ++C)
				{
					for (std::int32_t I = G.CellStart[Grid.Index(C, R)]; I < G.CellStart[Grid.Index(C, R) + 1]; ++I)
					{
						const std::int32_t Other = G.CellItems[I];
						const Vec3 Q = G.Positions[Other];
						const float Distance = (Q.Flat() - P.Flat()).Length();
						if (Other != Cell && Distance < 2 * Size && std::fabs(Q.Z - P.Z) < 1.5f * Distance + 5 && Close.size() < 256)
						{
							Close.push_back({Distance, Other});
						}
					}
				}
			}
			constexpr std::size_t MostLinks = 12;
			const std::size_t Kept = std::min(Close.size(), MostLinks);
			std::partial_sort(Close.begin(), Close.begin() + std::ptrdiff_t(Kept), Close.end());
			for (std::size_t I = 0; I < Kept; ++I)
			{
				if (!G.Blocked(P, G.Positions[Close[I].Cell]))
				{
					Pairs.emplace_back(std::minmax(Cell, Close[I].Cell));
				}
			}
		}
		std::sort(Pairs.begin(), Pairs.end());
		Pairs.erase(std::unique(Pairs.begin(), Pairs.end()), Pairs.end());
		MakeLinks();
	}

	void FillCellGrid()
	{
		const BucketGrid& Grid = G.CellGrid;
		G.CellStart.assign(Grid.Num() + 1, 0);
		G.CellItems.resize(G.Positions.size());
		for (const Vec3 P : G.Positions)
		{
			++G.CellStart[Grid.Index(Grid.Column(P.X), Grid.Row(P.Y))];
		}
		for (std::int32_t I = 1; I <= Grid.Num(); ++I)
		{
			G.CellStart[I] += G.CellStart[I - 1];
		}
		for (std::size_t I = G.Positions.size(); I-- > 0;)
		{
			const Vec3 P = G.Positions[I];
			G.CellItems[--G.CellStart[Grid.Index(Grid.Column(P.X), Grid.Row(P.Y))]] = std::int32_t(I);
		}
	}

	void MakeLinks()
	{
		const std::int32_t Count = G.CellCount();
		G.FirstLink.assign(Count + 1, 0);
		for (const auto& [A, B] : Pairs)
		{
			++G.FirstLink[A];
			++G.FirstLink[B];
		}
		for (std::int32_t I = 1; I <= Count; ++I)
		{
			G.FirstLink[I] += G.FirstLink[I - 1];
		}
		G.SurfaceLinks = G.FirstLink[Count];
		G.Links.resize(G.SurfaceLinks);
		G.BaseCost.resize(G.SurfaceLinks);
		G.Lengths.resize(G.SurfaceLinks);
		const GraphConfig& Config = G.Settings;
		for (const auto& [A, B] : Pairs)
		{
			const Vec3 P = G.Positions[A], Q = G.Positions[B];
			const float Flat = (Q.Flat() - P.Flat()).Length(), Rise = std::fabs(Q.Z - P.Z);
			const bool bStairs = Rise > 0.25f * Flat;
			const float Room = G.LineClearance(P, Q);
			const float Tight = 1 - std::min(Room / Config.Comfort, 1.f);
			const float Length = std::sqrt(Flat * Flat + Rise * Rise);
			const std::uint32_t Base = ToCost(Length * (1 + Config.WallAvoidance * Tight * Tight)
				* (bStairs ? Config.StairsCost : 1.f));
			const std::int32_t La = --G.FirstLink[A], Lb = --G.FirstLink[B];
			const Link Common{NoIndex, Base, Base, NoIndex, std::uint16_t(Room), bStairs ? LinkKind::Stairs : LinkKind::Walk};
			G.Links[La] = G.Links[Lb] = Common;
			G.Links[La].To = B;
			G.Links[La].Twin = Lb;
			G.Links[Lb].To = A;
			G.Links[Lb].Twin = La;
			G.BaseCost[La] = G.BaseCost[Lb] = Base;
			G.Lengths[La] = G.Lengths[Lb] = ToCost(Length);
		}
		G.ExtraCost.assign(G.SurfaceLinks, 0);
		G.ShutCount.assign(G.SurfaceLinks, 0);
		G.SpecialFrom.assign(Count, NoIndex);
		G.SpecialTo.assign(Count, NoIndex);
		G.Clearances.resize(Count);
		for (std::int32_t I = 0; I < Count; ++I)
		{
			G.Clearances[I] = G.WallDistance(G.Positions[I], Graph::MaxClearance);
		}
	}

	void MakeZones()
	{
		const std::int32_t Count = G.CellCount();
		const auto Key = [&](std::int32_t Cell)
		{
			const Vec3 P = G.Positions[Cell];
			return std::pair(Square(P.X, Origin.X) / 4, Square(P.Y, Origin.Y) / 4);
		};
		G.Zones.assign(Count, NoIndex);
		G.ZoneCells.reserve(Count);
		for (std::int32_t Seed = 0; Seed < Count; ++Seed)
		{
			if (G.Zones[Seed] != NoIndex)
			{
				continue;
			}
			const std::int32_t Zone = std::int32_t(G.ZoneStart.size());
			G.ZoneStart.push_back(std::int32_t(G.ZoneCells.size()));
			G.Zones[Seed] = Zone;
			G.ZoneCells.push_back(Seed);
			for (std::size_t I = std::size_t(G.ZoneStart.back()); I < G.ZoneCells.size(); ++I)
			{
				const std::int32_t Cell = G.ZoneCells[I];
				for (std::int32_t L = G.FirstLink[Cell]; L < G.FirstLink[Cell + 1]; ++L)
				{
					const std::int32_t To = G.Links[L].To;
					if (G.Zones[To] == NoIndex && Key(To) == Key(Seed))
					{
						G.Zones[To] = Zone;
						G.ZoneCells.push_back(To);
					}
				}
			}
		}
		G.Paces.assign(G.ZoneStart.size(), 1.f);
		G.ZoneStart.push_back(std::int32_t(G.ZoneCells.size()));
	}

	void MakeIslands()
	{
		G.Islands.assign(G.CellCount(), NoIndex);
		std::vector<std::int32_t> Open;
		std::int32_t Island = 0;
		for (std::int32_t First = 0; First < G.CellCount(); ++First)
		{
			if (G.Islands[First] != NoIndex)
			{
				continue;
			}
			Open.assign(1, First);
			G.Islands[First] = Island;
			while (!Open.empty())
			{
				const std::int32_t Cell = Open.back();
				Open.pop_back();
				for (std::int32_t L = G.FirstLink[Cell]; L < G.FirstLink[Cell + 1]; ++L)
				{
					const std::int32_t To = G.Links[L].To;
					if (G.Islands[To] == NoIndex)
					{
						G.Islands[To] = Island;
						Open.push_back(To);
					}
				}
			}
			++Island;
		}
	}
};

const char* FindNonsense(const BuildStats& Stats)
{
	const std::int32_t Usable = Stats.PolygonsUsed + Stats.PolygonsIgnored;
	if (Usable + Stats.PolygonsRejected == 0)
	{
		return "it has no polygons";
	}
	if (Stats.PolygonsUsed == 0 || Stats.Area < 1)
	{
		return "it has no area worth walking on";
	}
	if (Stats.PolygonsRejected > Usable / 4)
	{
		return "many of its polygons have no sensible shape";
	}
	if (Stats.Pairs == 0 && Usable > 20)
	{
		return "no polygon has a neighbour";
	}
	if (Stats.PairsWithoutEdge > 4 + Stats.Pairs / 4)
	{
		return "many neighbours do not touch each other";
	}
	return nullptr;
}

std::unique_ptr<Graph> Graph::Build(std::span<const Polygon> Polygons, const GraphConfig& Wanted, BuildStats* OutStats)
{
	const auto Sane = [](float V, float Low, float High, float Default) { return std::isfinite(V) ? std::clamp(V, Low, High) : Default; };
	std::unique_ptr<Graph> Result(new Graph);
	const GraphConfig Default;
	GraphConfig& Config = Result->Settings;
	Config.CellSize = Sane(Wanted.CellSize, 10, 400, Default.CellSize);
	Config.Inset = Sane(Wanted.Inset, 0, 500, Default.Inset);
	Config.MaxStep = Sane(Wanted.MaxStep, 1, 200, Default.MaxStep);
	Config.FloorHeight = Sane(Wanted.FloorHeight, 20, 1000, Default.FloorHeight);
	Config.Comfort = Sane(Wanted.Comfort, 1, MaxClearance, Default.Comfort);
	Config.WallAvoidance = Sane(Wanted.WallAvoidance, 0, 20, Default.WallAvoidance);
	Config.StairsCost = Sane(Wanted.StairsCost, 0.1f, 20, Default.StairsCost);

	BuildStats Stats;
	const bool bBuilt = GraphBuilder(Polygons, *Result, Stats).Run();
	if (OutStats)
	{
		*OutStats = Stats;
	}
	return bBuilt && Result->CellCount() > 0 ? std::move(Result) : nullptr;
}

std::int32_t Graph::Locate(Vec3 P, float MaxDistance, float MaxDown) const
{
	if (!P.IsFinite() || !std::isfinite(MaxDistance))
	{
		return NoIndex;
	}
	struct Candidate
	{
		float Score;
		std::int32_t Cell;
	};
	constexpr std::int32_t Most = 48;
	Candidate Found[Most];
	const float Size = CellGrid.BucketSize();
	const std::int32_t Column = CellGrid.Column(P.X), Row = CellGrid.Row(P.Y);
	const float Up = Settings.MaxStep + 20, Down = std::max(MaxDown, Settings.FloorHeight);
	const std::int32_t LastRing = std::clamp(std::int32_t(MaxDistance / Size) + 1, 1, 64);
	for (std::int32_t Ring = 1; Ring <= LastRing; ++Ring)
	{
		std::int32_t Count = 0;
		for (std::int32_t R = std::max(Row - Ring, 0); R <= std::min(Row + Ring, CellGrid.RowCount() - 1); ++R)
		{
			for (std::int32_t C = std::max(Column - Ring, 0); C <= std::min(Column + Ring, CellGrid.ColumnCount() - 1); ++C)
			{
				const std::int32_t Bucket = CellGrid.Index(C, R);
				for (std::int32_t I = CellStart[Bucket]; I < CellStart[Bucket + 1] && Count < Most; ++I)
				{
					const Vec3 Q = Positions[CellItems[I]];
					const float Dz = Q.Z - P.Z, Flat = (Q.Flat() - P.Flat()).LengthSq();
					if (Dz <= Up && Dz >= -Down && Flat <= MaxDistance * MaxDistance)
					{
						Found[Count++] = {Flat + Dz * Dz, CellItems[I]};
					}
				}
			}
		}
		if (Count == 0)
		{
			continue;
		}
		std::sort(Found, Found + Count, [](const Candidate& A, const Candidate& B) { return A.Score != B.Score ? A.Score < B.Score : A.Cell < B.Cell; });
		for (std::int32_t I = 0; I < std::min(Count, 16); ++I)
		{
			// Walls as far below as that would not count.
			const Vec3 Q = Positions[Found[I].Cell];
			if (std::fabs(Q.Z - P.Z) < Settings.FloorHeight && !Blocked(P, Q))
			{
				return Found[I].Cell;
			}
		}
		// P is outside the surface, if only by a rounding error, or high above. Take the cell it has the shortest way in to.
		std::int32_t Best = Found[0].Cell;
		float Least = 1e30f;
		for (std::int32_t I = 0; I < std::min(Count, 16); ++I)
		{
			const float Dz = Positions[Found[I].Cell].Z - P.Z;
			const float Off = (PullInside(P, Found[I].Cell).Flat() - P.Flat()).LengthSq() + Dz * Dz;
			if (Off < Least)
			{
				Least = Off;
				Best = Found[I].Cell;
			}
		}
		return Best;
	}
	return NoIndex;
}

void Graph::LocateOnOtherIslands(Vec3 P, std::int32_t Cell, float Reach, float Up, float Down, std::span<std::int32_t> Found) const
{
	constexpr std::size_t Most = 8;
	float Scores[Most];
	Found = Found.first(std::min(Found.size(), Most));
	std::fill(Found.begin(), Found.end(), NoIndex);
	std::fill(Scores, Scores + Most, 1e30f);
	if (Found.empty() || !P.IsFinite())
	{
		return;
	}
	for (std::int32_t R = CellGrid.Row(P.Y - Reach); R <= CellGrid.Row(P.Y + Reach); ++R)
	{
		for (std::int32_t C = CellGrid.Column(P.X - Reach); C <= CellGrid.Column(P.X + Reach); ++C)
		{
			for (std::int32_t I = CellStart[CellGrid.Index(C, R)]; I < CellStart[CellGrid.Index(C, R) + 1]; ++I)
			{
				const std::int32_t Other = CellItems[I];
				const Vec3 Q = Positions[Other];
				const float Dz = Q.Z - P.Z, Flat = (Q.Flat() - P.Flat()).LengthSq(), Score = Flat + Dz * Dz;
				if ((Cell != NoIndex && Islands[Other] == Islands[Cell]) || Dz > Up || Dz < -Down || Flat > Reach * Reach)
				{
					continue;
				}
				// One entry an island: its own if it has one, else the worst.
				std::size_t At = 0;
				for (std::size_t K = 0; K < Found.size(); ++K)
				{
					if (Found[K] != NoIndex && Islands[Found[K]] == Islands[Other])
					{
						At = K;
						break;
					}
					At = Scores[K] > Scores[At] ? K : At;
				}
				if (Score < Scores[At])
				{
					Scores[At] = Score;
					Found[At] = Other;
				}
			}
		}
	}
}

Vec3 Graph::PullInside(Vec3 P, std::int32_t Cell) const
{
	const Vec3 Q = Positions[Cell];
	float Last = -1;
	AnyWall(P.Flat(), Q.Flat(), 0, [&](const Wall& W)
	{
		float S, T;
		if (SegmentGapSq(P.Flat(), Q.Flat(), W.A.Flat(), W.B.Flat(), S, T) == 0
			&& std::fabs(Mix(P, Q, S).Z - Mix(W.A, W.B, T).Z) < Settings.FloorHeight)
		{
			Last = std::max(Last, S);
		}
		return false;
	});
	if (Last < 0)
	{
		return P;
	}
	return Mix(P, Q, std::min(1.f, Last + 1 / std::max((Q.Flat() - P.Flat()).Length(), 1.f)));
}

bool Graph::ClearLine(Vec3 A, Vec3 B, float Radius) const
{
	return !AnyWall(A.Flat(), B.Flat(), Radius, [&](const Wall& W)
	{
		const float Gap = std::max(Radius - W.Pad, 0.f);
		float S = 0, T = 0;
		const float DistanceSq = SegmentGapSq(A.Flat(), B.Flat(), W.A.Flat(), W.B.Flat(), S, T);
		if (DistanceSq > 0 && DistanceSq >= Gap * Gap)
		{
			return false;
		}
		const float Dz = Mix(A, B, S).Z - Mix(W.A, W.B, T).Z;
		return std::fabs(Dz) < Settings.FloorHeight;
	});
}

std::int32_t Graph::WallsBetween(Vec3 A, Vec3 B) const
{
	// Walls can turn up more than once, and two that meet on the line are one.
	std::int32_t Count = 0;
	float Before[8];
	AnyWall(A.Flat(), B.Flat(), 0, [&](const Wall& W)
	{
		float S = 0, T = 0;
		if (SegmentGapSq(A.Flat(), B.Flat(), W.A.Flat(), W.B.Flat(), S, T) == 0 && std::fabs(Mix(A, B, S).Z - Mix(W.A, W.B, T).Z) < Settings.FloorHeight
			&& std::none_of(Before, Before + Count, [S](float Other) { return std::fabs(Other - S) < 1e-3f; }))
		{
			Before[Count++] = S;
		}
		return Count == 8;
	});
	return Count;
}

float Graph::WallDistance(Vec3 P, float Reach) const
{
	float Best = Reach;
	AnyWall(P.Flat(), P.Flat(), Reach, [&](const Wall& W)
	{
		const Vec3 Q = Mix(W.A, W.B, NearestOnSegment(P.Flat(), W.A.Flat(), W.B.Flat()));
		const float Distance = (Q.Flat() - P.Flat()).Length() + W.Pad;
		if (Distance < Best && std::fabs(Q.Z - P.Z) < Settings.FloorHeight)
		{
			Best = Distance;
		}
		return false;
	});
	return Best;
}

float Graph::LineClearance(Vec3 A, Vec3 B) const
{
	float Best = MaxClearance;
	AnyWall(A.Flat(), B.Flat(), MaxClearance, [&](const Wall& W)
	{
		float S, T;
		const float Distance = std::sqrt(SegmentGapSq(A.Flat(), B.Flat(), W.A.Flat(), W.B.Flat(), S, T)) + W.Pad;
		if (Distance < Best && std::fabs(Mix(A, B, S).Z - Mix(W.A, W.B, T).Z) < Settings.FloorHeight)
		{
			Best = Distance;
		}
		return false;
	});
	return Best;
}

void Graph::RefreshCost(std::int32_t Index)
{
	Link& L = Links[Index];
	std::uint32_t Cost = Unreachable;
	if (ShutCount[Index] == 0)
	{
		const std::int32_t From = IsSpecial(Index) ? Special(Index).FromCell : Links[L.Twin].To;
		Cost = std::uint32_t(std::min(double(BaseCost[Index]) * Paces[Zones[From]] + ExtraCost[Index], 2e9));
	}
	if (L.Cost != Cost)
	{
		L.Cost = Cost;
		if (L.Twin != NoIndex)
		{
			Links[L.Twin].BackCost = Cost;
		}
		++CostVersion;
	}
}

void Graph::SetPace(std::int32_t Zone, float Pace)
{
	Paces[Zone] = std::isfinite(Pace) ? std::clamp(Pace, 1.f, 100.f) : 1.f;
	for (std::int32_t I = ZoneStart[Zone]; I < ZoneStart[Zone + 1]; ++I)
	{
		VisitFrom(ZoneCells[I], [&](std::int32_t L) { RefreshCost(L); });
	}
}

std::int32_t Graph::AddSpecial(Vec3 From, Vec3 To, LinkKind Kind, std::int32_t Owner, float Penalty, bool bOpen, float MaxRadius)
{
	const std::int32_t FromCell = Locate(From, 150), ToCell = Locate(To, 150, 250);
	if (FromCell == NoIndex || ToCell == NoIndex || FromCell == ToCell)
	{
		return NoIndex;
	}
	// Slots are never reused, because fields keep link indices.
	const std::int32_t S = std::int32_t(Specials.size());
	Specials.emplace_back();
	Links.emplace_back();
	BaseCost.push_back(0);
	Lengths.push_back(0);
	ExtraCost.push_back(0);
	ShutCount.push_back(0);
	const std::int32_t Index = SurfaceLinks + S;
	Specials[S] = {FromCell, PullInside(From, FromCell), To, Owner, SpecialFrom[FromCell], SpecialTo[ToCell], 0};
	SpecialFrom[FromCell] = SpecialTo[ToCell] = S;
	Links[Index] = {ToCell, Unreachable, Unreachable, NoIndex, std::uint16_t(std::clamp(MaxRadius, 0.f, 60000.f)), Kind};
	const Vec2 Flat = To.Flat() - From.Flat();
	BaseCost[Index] = Lengths[Index] = ToCost(std::sqrt(Flat.LengthSq() + (To.Z - From.Z) * (To.Z - From.Z)));
	SetSpecial(Index, bOpen, Penalty);
	return Index;
}

void Graph::SetSpecial(std::int32_t Index, bool bOpen, float Penalty)
{
	if (Index != NoIndex)
	{
		ShutCount[Index] = !bOpen;
		ExtraCost[Index] = std::isfinite(Penalty) && Penalty > 0 ? ToCost(Penalty) : 0;
		RefreshCost(Index);
	}
}

void Graph::RemoveSpecial(std::int32_t& Index)
{
	if (Index == NoIndex)
	{
		return;
	}
	const std::int32_t S = Index - SurfaceLinks;
	SetSpecial(Index, false, 0);
	const auto Unlink = [&](std::int32_t& Head, std::int32_t SpecialLink::*Next)
	{
		std::int32_t* At = &Head;
		while (*At != S)
		{
			At = &(Specials[*At].*Next);
		}
		*At = Specials[S].*Next;
	};
	Unlink(SpecialFrom[Specials[S].FromCell], &SpecialLink::NextFrom);
	Unlink(SpecialTo[Links[Index].To], &SpecialLink::NextTo);
	Index = NoIndex;
}

void Graph::RebuildGateWalls()
{
	GateHeads.assign(WallGrid.Num(), NoIndex);
	GateNodes.clear();
	for (std::size_t I = 0; I < Gates.size(); ++I)
	{
		if (!Gates[I].bUsed)
		{
			continue;
		}
		const Vec3 A = GateWalls[I].A, B = GateWalls[I].B;
		for (std::int32_t R = WallGrid.Row(std::min(A.Y, B.Y)); R <= WallGrid.Row(std::max(A.Y, B.Y)); ++R)
		{
			for (std::int32_t C = WallGrid.Column(std::min(A.X, B.X)); C <= WallGrid.Column(std::max(A.X, B.X)); ++C)
			{
				std::int32_t& Head = GateHeads[WallGrid.Index(C, R)];
				GateNodes.push_back({std::int32_t(I), Head});
				Head = std::int32_t(GateNodes.size()) - 1;
			}
		}
	}
}

bool Graph::AttachGate(std::int32_t Slot, const Gate& Shape)
{
	const float Width = (Shape.B.Flat() - Shape.A.Flat()).Length();
	if (Slot < 0 || !Shape.A.IsFinite() || !Shape.B.IsFinite() || !(Width > 1) || Width > 5000)
	{
		return false;
	}
	if (Slot >= std::int32_t(Gates.size()))
	{
		Gates.resize(Slot + 1);
		GateWalls.resize(Slot + 1);
	}
	DetachGate(Slot);
	GateRecord& Record = Gates[Slot];
	Record.Shape = Shape;
	Record.bUsed = true;
	GateWalls[Slot] = {Shape.A, Shape.B};
	GateWalls[Slot].bActive = false;

	const float Floor = std::min(Shape.A.Z, Shape.B.Z);
	const float Size = Settings.CellSize * 2;
	const Vec2 A = Shape.A.Flat(), B = Shape.B.Flat();
	double Height = 0;
	for (std::int32_t R = CellGrid.Row(std::min(A.Y, B.Y) - Size); R <= CellGrid.Row(std::max(A.Y, B.Y) + Size); ++R)
	{
		for (std::int32_t C = CellGrid.Column(std::min(A.X, B.X) - Size); C <= CellGrid.Column(std::max(A.X, B.X) + Size); ++C)
		{
			for (std::int32_t I = CellStart[CellGrid.Index(C, R)]; I < CellStart[CellGrid.Index(C, R) + 1]; ++I)
			{
				const std::int32_t Cell = CellItems[I];
				for (std::int32_t L = FirstLink[Cell]; L < FirstLink[Cell + 1]; ++L)
				{
					float S, T;
					const Vec3 P = Positions[Cell], Q = Positions[Links[L].To];
					// By side, so that a cell exactly in the doorway does not count as passing it twice.
					const bool bCrosses = ((B - A).Cross(P.Flat() - A) > 0) != ((B - A).Cross(Q.Flat() - A) > 0)
						&& SegmentGapSq(P.Flat(), Q.Flat(), A, B, S, T) == 0;
					const float Z = bCrosses ? Mix(P, Q, S).Z - Floor : 0;
					if (bCrosses && Z > -Settings.MaxStep && Z < std::max(Shape.Height, 50.f))
					{
						Record.Links.push_back(L);
						Height += Mix(P, Q, S).Z;
					}
				}
			}
		}
	}
	if (Record.Links.empty())
	{
		BridgeGate(Record);
	}
	else
	{
		GateWalls[Slot].A.Z = GateWalls[Slot].B.Z = float(Height / double(Record.Links.size()));
	}
	RebuildGateWalls();
	Record.Shape.Open = true;
	Record.Shape.Penalty = 0;
	UpdateGate(Slot, Shape.Open, Shape.Penalty);
	return !Record.Links.empty() || Record.Bridges[0] != NoIndex;
}

/** The doorway is not walkable surface, usually because the closed door cut it. Agents then walk straight across, through its middle. */
void Graph::BridgeGate(GateRecord& Record)
{
	const Gate& Shape = Record.Shape;
	const Vec3 Middle = Mix(Shape.A, Shape.B, 0.5f);
	const Vec2 Across = (Shape.B.Flat() - Shape.A.Flat()).Unit().Left();
	const float Width = (Shape.B.Flat() - Shape.A.Flat()).Length();
	Vec3 Ends[2];
	for (const std::int32_t Side : {0, 1})
	{
		const Vec2 Way = Across * (Side ? -1.f : 1.f);
		float Least = Width / 4;
		bool bFound = false;
		for (float Away = 10; Away <= 200 && Least > 1; Away += 10)
		{
			// The gate need not begin exactly at the floor.
			const Vec2 At = Middle.Flat() + Way * Away;
			const float Above = std::max(Shape.Height, 50.f) / 2;
			const std::int32_t Cell = Locate({At.X, At.Y, Middle.Z + Above}, 100, Above + Settings.MaxStep);
			if (Cell == NoIndex)
			{
				continue;
			}
			// Right in front of the gate if there is surface, else as near to that as it comes.
			const Vec3 On = PullInside({At.X, At.Y, Positions[Cell].Z}, Cell);
			const float Aside = std::fabs((On.Flat() - Middle.Flat()).Cross(Way));
			if ((On.Flat() - Middle.Flat()).Dot(Way) > 0 && Aside < Least)
			{
				Least = Aside;
				Ends[Side] = On;
				bFound = true;
			}
		}
		if (!bFound)
		{
			return;
		}
	}
	for (const std::int32_t Side : {0, 1})
	{
		Record.Bridges[Side] = AddSpecial(Ends[Side], Ends[1 - Side], LinkKind::Bridge, NoIndex, 0, true, Width / 2);
	}
	for (const std::int32_t Bridge : Record.Bridges)
	{
		if (Bridge != NoIndex)
		{
			Specials[Bridge - SurfaceLinks].Width = Width;
		}
	}
}

void Graph::UpdateGate(std::int32_t Slot, bool bOpen, float Penalty)
{
	if (Slot < 0 || Slot >= std::int32_t(Gates.size()) || !Gates[Slot].bUsed)
	{
		return;
	}
	GateRecord& Record = Gates[Slot];
	const auto Extra = [](float Cm) { return std::isfinite(Cm) && Cm > 0 ? ToCost(Cm) : 0; };
	const std::uint32_t Before = Extra(Record.Shape.Penalty), After = Extra(Penalty);
	for (const std::int32_t L : Record.Links)
	{
		// Counted, because two gates may cover the same link.
		ShutCount[L] = std::uint16_t(ShutCount[L] + int(Record.Shape.Open) - int(bOpen));
		ExtraCost[L] = ExtraCost[L] - Before + After;
		RefreshCost(L);
	}
	SetSpecial(Record.Bridges[0], bOpen, Penalty);
	SetSpecial(Record.Bridges[1], bOpen, Penalty);
	Record.Shape.Open = bOpen;
	Record.Shape.Penalty = Penalty;
	GateWalls[Slot].bActive = !bOpen;
}

void Graph::DetachGate(std::int32_t Slot)
{
	if (Slot < 0 || Slot >= std::int32_t(Gates.size()) || !Gates[Slot].bUsed)
	{
		return;
	}
	UpdateGate(Slot, true, 0);
	RemoveSpecial(Gates[Slot].Bridges[0]);
	RemoveSpecial(Gates[Slot].Bridges[1]);
	Gates[Slot] = {};
	RebuildGateWalls();
}

bool Graph::AttachCrossing(std::int32_t Slot, const Crossing& Shape)
{
	if (Slot < 0 || !Shape.From.IsFinite() || !Shape.To.IsFinite() || !std::isfinite(Shape.MaxRadius))
	{
		return false;
	}
	if (Slot >= std::int32_t(Crossings.size()))
	{
		Crossings.resize(Slot + 1);
	}
	DetachCrossing(Slot);
	CrossingRecord& Record = Crossings[Slot];
	Record.Shape = Shape;
	Record.bUsed = true;
	Record.Ways[0] = AddSpecial(Shape.From, Shape.To, Shape.Kind, Slot, Shape.Penalty, Shape.Open, Shape.MaxRadius);
	if (Shape.TwoWay && Record.Ways[0] != NoIndex)
	{
		Record.Ways[1] = AddSpecial(Shape.To, Shape.From, Shape.Kind, Slot, Shape.Penalty, Shape.Open, Shape.MaxRadius);
	}
	return Record.Ways[0] != NoIndex;
}

void Graph::UpdateCrossing(std::int32_t Slot, bool bOpen, float Penalty)
{
	if (Slot >= 0 && Slot < std::int32_t(Crossings.size()))
	{
		SetSpecial(Crossings[Slot].Ways[0], bOpen, Penalty);
		SetSpecial(Crossings[Slot].Ways[1], bOpen, Penalty);
	}
}

void Graph::DetachCrossing(std::int32_t Slot)
{
	if (Slot >= 0 && Slot < std::int32_t(Crossings.size()))
	{
		RemoveSpecial(Crossings[Slot].Ways[0]);
		RemoveSpecial(Crossings[Slot].Ways[1]);
		Crossings[Slot] = {};
	}
}
}
