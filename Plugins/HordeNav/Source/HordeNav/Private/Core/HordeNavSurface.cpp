#include "Core/HordeNavSurface.h"

#include <map>

namespace reuse::hordenav
{
namespace
{
/** Pieces further apart than this from above have no common edge. */
constexpr float Touching = 5;
/** A polygon larger than this many pieces a side is left as it is. */
constexpr float MostPieces = 200;

struct Extent
{
	Vec2 Low{1e30f, 1e30f}, High{-1e30f, -1e30f};

	explicit Extent(const std::vector<Vec3>& Points)
	{
		for (const Vec3 P : Points)
		{
			Low = {std::min(Low.X, P.X), std::min(Low.Y, P.Y)};
			High = {std::max(High.X, P.X), std::max(High.Y, P.Y)};
		}
	}
	bool Touches(const Extent& O) const
	{
		return Low.X < O.High.X + Touching && O.Low.X < High.X + Touching && Low.Y < O.High.Y + Touching && O.Low.Y < High.Y + Touching;
	}
};

/** The part of a convex outline where Value(point) is not above 0. */
template <class F>
std::vector<Vec3> Clip(const std::vector<Vec3>& Shape, F&& Value)
{
	std::vector<Vec3> Result;
	for (std::size_t I = 0; I < Shape.size(); ++I)
	{
		const Vec3 A = Shape[I], B = Shape[(I + 1) % Shape.size()];
		const float Da = Value(A), Db = Value(B);
		if (Da <= 0)
		{
			Result.push_back(A);
		}
		if ((Da < 0 && Db > 0) || (Da > 0 && Db < 0))
		{
			Result.push_back(Mix(A, B, Da / (Da - Db)));
		}
	}
	return Result;
}
}

bool Surface::IsUsable(const std::vector<Vec3>& Corners)
{
	if (Corners.size() < 3 || !std::all_of(Corners.begin(), Corners.end(), [](Vec3 P) { return P.IsFinite(); }))
	{
		return false;
	}
	const Extent E(Corners);
	return std::max(E.High.X - E.Low.X, E.High.Y - E.Low.Y) < MostPieces * PieceSize;
}

float Surface::PlaneHeight(const std::vector<Vec3>& Corners, Vec2 At)
{
	const Vec3 A = Corners[0];
	float Result = A.Z, Best = -1e30f;
	for (std::size_t I = 1; I + 1 < Corners.size(); ++I)
	{
		const Vec3 B = Corners[I], C = Corners[I + 1];
		const Vec2 U = B.Flat() - A.Flat(), V = C.Flat() - A.Flat(), W = At - A.Flat();
		const float Det = U.Cross(V);
		if (std::fabs(Det) > 1e-3f)
		{
			const float S = W.Cross(V) / Det, T = U.Cross(W) / Det, Inside = std::min({S, T, 1 - S - T});
			if (Inside > Best)
			{
				Best = Inside;
				Result = A.Z + S * (B.Z - A.Z) + T * (C.Z - A.Z);
			}
		}
	}
	return Result;
}

bool Surface::Contains(const std::vector<Vec3>& Corners, Vec2 At)
{
	bool bLeft = false, bRight = false;
	for (std::size_t I = 0; I < Corners.size(); ++I)
	{
		const Vec2 A = Corners[I].Flat(), B = Corners[(I + 1) % Corners.size()].Flat();
		const float Side = (B - A).Cross(At - A);
		bLeft = bLeft || Side > 0;
		bRight = bRight || Side < 0;
	}
	return !(bLeft && bRight);
}

void Surface::Cut(const std::vector<Vec3>& Corners, std::int32_t Source)
{
	const Extent E(Corners);
	std::map<std::pair<int, int>, std::int32_t> At;
	for (int X = 0; E.Low.X + float(X) * PieceSize < E.High.X; ++X)
	{
		const float Xa = E.Low.X + float(X) * PieceSize, Xb = Xa + PieceSize;
		const std::vector<Vec3> Strip = Clip(Clip(Corners, [&](Vec3 P) { return Xa - P.X; }), [&](Vec3 P) { return P.X - Xb; });
		for (int Y = 0; E.Low.Y + float(Y) * PieceSize < E.High.Y; ++Y)
		{
			const float Ya = E.Low.Y + float(Y) * PieceSize, Yb = Ya + PieceSize;
			std::vector<Vec3> Piece = Clip(Clip(Strip, [&](Vec3 P) { return Ya - P.Y; }), [&](Vec3 P) { return P.Y - Yb; });
			float Area = 0;
			for (std::size_t I = 2; I < Piece.size(); ++I)
			{
				Area += (Piece[I - 1].Flat() - Piece[0].Flat()).Cross(Piece[I].Flat() - Piece[0].Flat());
			}
			if (std::fabs(Area) < 4)
			{
				continue; // A sliver where the outline only just enters the square.
			}
			const std::int32_t Index = std::int32_t(Pieces.size());
			Pieces.push_back({std::move(Piece), {}, Source});
			At[{X, Y}] = Index;
			for (const std::pair<int, int> Before : {std::pair(X - 1, Y), std::pair(X, Y - 1)})
			{
				if (const auto Found = At.find(Before); Found != At.end())
				{
					Pieces[std::size_t(Index)].Neighbors.push_back(Found->second);
				}
			}
		}
	}
}

void Surface::Join(std::int32_t A, std::int32_t B)
{
	if (A != B && A >= 0 && B >= 0 && A < Num() && B < Num())
	{
		Joined.emplace_back(std::min(A, B), std::max(A, B));
	}
}

std::vector<Polygon> Surface::Take()
{
	std::sort(Joined.begin(), Joined.end());
	Joined.erase(std::unique(Joined.begin(), Joined.end()), Joined.end());
	First.push_back(std::int32_t(Pieces.size()));
	for (const auto& [A, B] : Joined)
	{
		const bool bWhole = First[A + 1] - First[A] == 1 && First[B + 1] - First[B] == 1;
		for (std::int32_t I = First[A]; I < First[A + 1]; ++I)
		{
			const Extent Mine(Pieces[I].Points);
			for (std::int32_t K = First[B]; K < First[B + 1]; ++K)
			{
				if (bWhole || Mine.Touches(Extent(Pieces[K].Points)))
				{
					Pieces[I].Neighbors.push_back(K);
				}
			}
		}
	}
	std::vector<Polygon> Result;
	Result.swap(Pieces);
	First.clear();
	Joined.clear();
	return Result;
}

std::uint64_t Surface::Fingerprint(std::span<const Polygon> Polygons)
{
	std::uint64_t Hash = 14695981039346656037u;
	const auto Add = [&Hash](std::int64_t Value) { Hash = (Hash ^ std::uint64_t(Value)) * 1099511628211u; };
	const auto Whole = [](float V) { return std::isfinite(V) ? std::int64_t(std::lround(std::clamp(V, -1e9f, 1e9f))) : 0; };
	Add(std::int64_t(Polygons.size()));
	for (const Polygon& P : Polygons)
	{
		Add(std::int64_t(P.Points.size()));
		for (const Vec3 V : P.Points)
		{
			Add(Whole(V.X));
			Add(Whole(V.Y));
			Add(Whole(V.Z));
		}
		for (const std::int32_t N : P.Neighbors)
		{
			Add(N);
		}
	}
	return Hash;
}
}
