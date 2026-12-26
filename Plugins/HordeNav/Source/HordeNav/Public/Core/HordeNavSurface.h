#pragma once

#include "Core/HordeNavGraph.h"

namespace reuse::hordenav
{
/**
 * Collects the polygons of a navigation mesh.
 *
 * Seen from above such polygons are exact, but their corners do not tell the height between them: one can
 * run from a floor to the top of a staircase, so that its middle hangs a metre and more above the floor.
 * Where the ground differs from the flat polygon, that is cut into pieces which follow it.
 */
class Surface
{
public:
	/** Pieces are this wide, and heights are asked for this far apart. */
	static constexpr float PieceSize = 100;
	/** Differences up to this many centimetres do not matter. */
	static constexpr float Tolerance = 12;

	/** Returns the number to name the polygon by in Join. HeightAt(point) gives the height of the ground at a point inside it. */
	template <class F>
	std::int32_t Add(std::vector<Vec3> Corners, F&& HeightAt)
	{
		const std::int32_t Source = std::int32_t(First.size());
		First.push_back(std::int32_t(Pieces.size()));
		if (!IsUsable(Corners) || IsFlat(Corners, HeightAt))
		{
			Pieces.push_back({std::move(Corners), {}, Source});
			return Source;
		}
		Cut(Corners, Source);
		for (std::size_t I = std::size_t(First.back()); I < Pieces.size(); ++I)
		{
			std::vector<Vec3>& Points = Pieces[I].Points;
			Vec2 Middle;
			for (const Vec3 P : Points)
			{
				Middle = Middle + P.Flat() * (1 / float(Points.size()));
			}
			for (Vec3& P : Points)
			{
				// Not exactly on the edge, where a rounding error away there is no ground.
				const Vec2 Inward = (Middle - P.Flat()).Unit();
				const float Height = HeightAt(Vec3{P.X + Inward.X, P.Y + Inward.Y, P.Z});
				P.Z = std::isfinite(Height) ? Height : P.Z;
			}
		}
		return Source;
	}
	std::int32_t Add(std::vector<Vec3> Corners)
	{
		return Add(std::move(Corners), [](Vec3 P) { return P.Z; });
	}

	/** The two polygons are neighbours. */
	void Join(std::int32_t A, std::int32_t B);
	std::int32_t Num() const { return std::int32_t(First.size()); }
	/** All pieces. The collection is empty afterwards. */
	std::vector<Polygon> Take();
	/** The same number for the same polygons, neighbours included, to see whether anything has changed. */
	static std::uint64_t Fingerprint(std::span<const Polygon> Polygons);

private:
	static bool IsUsable(const std::vector<Vec3>& Corners);
	/** The height of the polygon's own plane, or planes: a fan from the first corner. */
	static float PlaneHeight(const std::vector<Vec3>& Corners, Vec2 At);
	static bool Contains(const std::vector<Vec3>& Corners, Vec2 At);
	void Cut(const std::vector<Vec3>& Corners, std::int32_t Source);

	template <class F>
	static bool IsFlat(const std::vector<Vec3>& Corners, F&& HeightAt)
	{
		const auto Differs = [&](Vec2 At)
		{
			const float Plane = PlaneHeight(Corners, At);
			return std::fabs(HeightAt(Vec3{At.X, At.Y, Plane}) - Plane) > Tolerance;
		};
		Vec2 Low = Corners[0].Flat(), High = Low, Middle;
		for (std::size_t I = 0; I < Corners.size(); ++I)
		{
			const Vec2 P = Corners[I].Flat();
			Low = {std::min(Low.X, P.X), std::min(Low.Y, P.Y)};
			High = {std::max(High.X, P.X), std::max(High.Y, P.Y)};
			Middle = Middle + P * (1 / float(Corners.size()));
		}
		if (Differs(Middle))
		{
			return false;
		}
		for (std::size_t I = 0; I < Corners.size(); ++I)
		{
			const Vec2 A = Corners[I].Flat(), B = Corners[(I + 1) % Corners.size()].Flat(), Inward = (Middle - (A + B) * 0.5f).Unit();
			const int Parts = int((B - A).Length() / PieceSize) + 1;
			for (int K = 1; K <= Parts; ++K)
			{
				if (Differs(A + (B - A) * (float(K) / float(Parts + 1)) + Inward))
				{
					return false;
				}
			}
		}
		for (float X = Low.X + PieceSize / 2; X < High.X; X += PieceSize)
		{
			for (float Y = Low.Y + PieceSize / 2; Y < High.Y; Y += PieceSize)
			{
				if (Contains(Corners, {X, Y}) && Differs({X, Y}))
				{
					return false;
				}
			}
		}
		return true;
	}

	std::vector<Polygon> Pieces;
	/** Where the pieces of each polygon begin. */
	std::vector<std::int32_t> First;
	std::vector<std::pair<std::int32_t, std::int32_t>> Joined;
};
}
