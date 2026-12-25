#pragma once

#include "Core/MapDoctorCore.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace reuse::mapdoctor
{
inline Vec operator+(const Vec& A, const Vec& B) { return {A.X + B.X, A.Y + B.Y, A.Z + B.Z}; }
inline Vec operator-(const Vec& A, const Vec& B) { return {A.X - B.X, A.Y - B.Y, A.Z - B.Z}; }
inline Vec operator*(const Vec& A, double S) { return {A.X * S, A.Y * S, A.Z * S}; }
inline double Length2D(const Vec& A) { return std::hypot(A.X, A.Y); }
inline double Distance(const Vec& A, const Vec& B) { return std::hypot(A.X - B.X, A.Y - B.Y, A.Z - B.Z); }
bool IsUsable(const Vec& Point);

/** Gap left between a capsule and the floor it stands on, so touching is not overlapping. */
constexpr double Skin = 2;
/** A passage needs this much more than the capsule's diameter to be walked reliably. Capsules used to
 *  test for room are that much wider. */
constexpr double Margin = 4;
/** A change of height between neighbouring samples that is a step, not a slope. */
constexpr double SharpRise = 8;

/** Where a capsule comes to rest above a spot of floor. */
struct Footing
{
	bool bStands = false;
	double Feet = 0;
	/** Height of the point that carries it: the floor, or the edge of a step beside it. */
	double Contact = 0;
	/** What it rests on, or what prevents it. */
	std::int32_t Object = -1;
	/** That point is beside the centre, like the next step of a stair, rather than under it. */
	bool bOnEdge = false;
};
Footing FindFooting(const WorldProbe& World, const Vec& OnFloor, double Radius, double Height, double StepHeight,
	Geometry Shapes);

/** The floor nearest to a height, if one is within Tolerance. */
bool NearestFloor(const WorldProbe& World, double X, double Y, double Z, double Tolerance, Floor& Found);

enum class Fit : std::uint8_t
{
	Stands,
	TooHigh, // comes to rest on something higher than a step
	TooSteep,
	NoFloor,
	Blocked
};

/** One floor of one grid column. A property holds if it holds somewhere in the cell, so passages
 *  narrower than a cell are not lost between samples. */
struct Sample
{
	std::int32_t Column = 0;
	std::int32_t Poly = -1;
	std::int32_t Object = -1;
	float ShiftX = 0, ShiftY = 0;
	float Z = 0, Feet = 0, Contact = 0;
	float Slope = 0;
	/** Square centimetres of navmesh. */
	float NavArea = 0;
	Fit Body = Fit::NoFloor;
	/** To a player it looks as if one could walk here. */
	bool bSight = false;
	bool bHasJump = false;

	bool OnNav() const { return Poly >= 0; }
	bool Fits() const { return Body == Fit::Stands; }
	/** Rests on the edge of something beside it that is higher than a step. */
	bool IsPerched(double StepHeight) const { return Fits() && Contact - Z > StepHeight + 1; }
};

enum LinkFlag : std::uint8_t
{
	LinkNav = 1,
	LinkBody = 2, // in this direction
	LinkBodyBack = 4,
	LinkBodyBoth = LinkBody | LinkBodyBack,
	LinkSight = 8,
	LinkDiagonal = 16
};

struct Link
{
	std::int32_t To;
	std::uint8_t Flags;
	bool Has(std::uint8_t All) const { return (Flags & All) == All; }
};

/** A nav link such as a jump or a ladder. */
struct Jump
{
	std::int32_t From, To, Cost;
};

/** Costs of moving to a neighbouring cell; CostPerCell of them make one cell. */
constexpr std::int32_t CostStraight = 5, CostDiagonal = 7;

class MapSamples
{
public:
	/** Returns false, with the reason in Notes, when the map cannot be sampled. */
	bool Build(const WorldProbe& InWorld, const MapInput& InInput, const Settings& InOptions,
		std::vector<std::string>& Notes);

	std::int32_t Num() const { return static_cast<std::int32_t>(Samples.size()); }
	const Sample& operator[](std::int32_t Index) const { return Samples[static_cast<std::size_t>(Index)]; }
	Vec Position(std::int32_t Index) const;

	const Link* LinksBegin(std::int32_t Index) const { return Links.data() + LinkStart[static_cast<std::size_t>(Index)]; }
	const Link* LinksEnd(std::int32_t Index) const { return Links.data() + LinkStart[static_cast<std::size_t>(Index) + 1]; }
	/** Sorted by From, and the same jumps sorted by To. */
	std::vector<Jump> JumpsFrom, JumpsTo;

	/** The nearest sample within a horizontal and vertical distance that satisfies Accept, or -1. */
	template <class F> std::int32_t Nearest(const Vec& Point, double Horizontal, double Vertical, F Accept) const;

	/** Visits the samples of the four columns next to a sample. */
	template <class F> void ForNeighbors(std::int32_t Index, F Visit) const;
	/** The floor falls away on two opposite sides less than three quarters of the character's width apart, as on
	 *  top of a wall or a railing. One can balance there, but it is no way. */
	bool IsNarrowLedge(std::int32_t Index) const;
	/** Whether some other body fits, and where in the cell. */
	bool OtherFits(std::int32_t Index, const Body& Who, Vec& Where) const;

	double CostToCm(std::int32_t Cost) const { return Cost * Cell / CostStraight; }
	std::int32_t CmToCost(double Cm) const { return static_cast<std::int32_t>(std::min(Cm * CostStraight / Cell, 1e9)); }

	const WorldProbe* World = nullptr;
	const MapInput* Input = nullptr;
	/** Roomy is the character with the margin it needs. */
	Body Character, Roomy, NavAgent;
	double Cell = 25;
	/** Floors further apart than this are never neighbours. */
	double MaxRise = 100;

private:
	struct NavCell
	{
		std::int32_t Column, Poly;
		float X, Y, Z, Area;
	};
	bool RasterizeNav(std::vector<std::string>& Notes);
	bool SampleColumns(std::int32_t MaxSamples, std::vector<std::string>& Notes);
	void AddNavmesh(std::int32_t FirstSample, const NavCell* Begin, const NavCell* End);
	bool TryFit(Sample& Spot, double X, double Y, Geometry Shapes, const Body& Who) const;
	bool TryBetter(Sample& Spot, const Vec& Where, const Body& Who) const;
	void Widen();
	void Connect();
	void DropPerched();
	void ConnectJumps();
	bool PolysTouch(std::int32_t A, std::int32_t B, const Vec& Spot) const;
	std::uint8_t BodyFlags(const Sample& A, const Sample& B) const;
	bool IsStairEdge(const Sample& From, const Sample& To) const;
	template <class F> void ForColumn(std::int32_t Column, std::int32_t DX, std::int32_t DY, F Visit) const;
	Vec CellCenter(std::int32_t Column) const;
	Vec SpotOf(const Sample& Spot) const;

	double Reach = 400;
	std::int32_t MinX = 0, MinY = 0, Width = 0, Depth = 0;
	double Bottom = 0, Top = 0;
	std::vector<NavCell> NavCells;
	std::vector<std::uint8_t> Mask;
	std::vector<Sample> Samples;
	std::vector<std::int32_t> ColumnStart;
	std::vector<Link> Links;
	std::vector<std::int32_t> LinkStart;
};

/** Visits the samples of a neighbouring column. */
template <class F>
void MapSamples::ForColumn(std::int32_t Column, std::int32_t DX, std::int32_t DY, F Visit) const
{
	const std::int32_t X = Column % Width + DX, Y = Column / Width + DY;
	if (X < 0 || Y < 0 || X >= Width || Y >= Depth)
	{
		return;
	}
	const auto Other = static_cast<std::size_t>(Y * Width + X);
	for (std::int32_t I = ColumnStart[Other]; I < ColumnStart[Other + 1]; ++I)
	{
		Visit(I);
	}
}

template <class F>
void MapSamples::ForNeighbors(std::int32_t Index, F Visit) const
{
	const std::int32_t Column = (*this)[Index].Column;
	ForColumn(Column, 1, 0, Visit);
	ForColumn(Column, -1, 0, Visit);
	ForColumn(Column, 0, 1, Visit);
	ForColumn(Column, 0, -1, Visit);
}

template <class F>
std::int32_t MapSamples::Nearest(const Vec& Point, double Horizontal, double Vertical, F Accept) const
{
	const auto CellX = static_cast<std::int32_t>(std::floor(Point.X / Cell)) - MinX;
	const auto CellY = static_cast<std::int32_t>(std::floor(Point.Y / Cell)) - MinY;
	const auto Rings = static_cast<std::int32_t>(std::ceil(Horizontal / Cell));
	std::int32_t Best = -1;
	double BestScore = 0;
	for (std::int32_t Ring = 0; Ring <= Rings; ++Ring)
	{
		for (std::int32_t Y = CellY - Ring; Y <= CellY + Ring; ++Y)
		{
			const bool bEdge = Y == CellY - Ring || Y == CellY + Ring;
			for (std::int32_t X = CellX - Ring; X <= CellX + Ring; X += bEdge ? 1 : std::max(1, 2 * Ring))
			{
				if (X < 0 || Y < 0 || X >= Width || Y >= Depth)
				{
					continue;
				}
				const auto Column = static_cast<std::size_t>(Y) * static_cast<std::size_t>(Width) + static_cast<std::size_t>(X);
				for (std::int32_t I = ColumnStart[Column]; I < ColumnStart[Column + 1]; ++I)
				{
					const Vec Offset = Position(I) - Point;
					const double Score = Length2D(Offset) + std::fabs(Offset.Z);
					if (Length2D(Offset) <= Horizontal && std::fabs(Offset.Z) <= Vertical && (Best < 0 || Score < BestScore)
						&& Accept(I))
					{
						Best = I;
						BestScore = Score;
					}
				}
			}
		}
		// Nothing in a later ring can be closer.
		if (Best >= 0 && BestScore <= Ring * Cell)
		{
			break;
		}
	}
	return Best;
}
}
