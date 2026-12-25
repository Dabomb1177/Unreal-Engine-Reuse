#include "Core/Prober.h"

#include <algorithm>

namespace reuse::antistuck
{
namespace
{
/** Sweeps are made slightly smaller than the body, which touches walls and floor while it walks. */
constexpr double Skin = 1.5;
}

SweepHit Prober::Move(const Vec& From, const Vec& To, double Lift, double RadiusScale)
{
	++Sweeps;
	const double Base = std::max(Lift, FloorSkin), Radius = (Who.Size.Radius - Skin) * RadiusScale;
	// No capsule is lower than it is wide, not even the upper part of a crawling body.
	return Around.Sweep(From.Up(Base), To.Up(Base), Radius, std::max(Who.Size.Height - Base - Skin, 2 * Radius), bCharacters);
}

bool Prober::Stands(const Vec& Feet)
{
	return !Move(Feet, Feet, Who.Size.StepHeight).bHit;
}

bool Prober::Lands(const Vec& Feet)
{
	// On the steepest walkable slope, the round end of the body needs this much height. A little more
	// than its own width, because touching an edge by a hair is enough to stay on it.
	const double Radius = Who.Size.Radius;
	return !Move(Feet, Feet, 0.4 * Radius, (Radius + 2) / (Radius - Skin)).bHit;
}

bool Prober::Walk(const Vec& From, const Vec& To, Vec& End)
{
	const double Step = Who.Size.StepHeight, Radius = Who.Size.Radius;
	const Vec Flat{To.X - From.X, To.Y - From.Y, 0};
	const double Distance = Flat.Length2();
	const auto Floor = [&](const Vec& P, Vec& Found)
	{
		++Sweeps;
		return Around.FindFloor(P, Step + 1, Config.MaxDrop, Found);
	};

	// Level ground, most of the time: one sweep over the whole way.
	const SweepHit Whole = Move(From, From + Flat, Step);
	Vec Middle;
	if (Whole.bInside)
	{
		return false;
	}
	if (!Whole.bHit)
	{
		if (!Floor(From + Flat, End))
		{
			return false;
		}
		if (std::fabs(End.Z - From.Z) < 5)
		{
			return Distance < Radius || Floor(From + Flat * 0.5, Middle);
		}
	}
	else if (!Floor(From + Flat * Whole.Fraction, Middle) || Middle.Z < From.Z + 5)
	{
		return false; // Blocked, and not because the ground rises.
	}

	Vec At = From;
	bool bOnEdge = false;
	const int Pieces = std::max(1, static_cast<int>(std::ceil(Distance / (0.8 * Radius))));
	for (int I = 0; I < Pieces; ++I)
	{
		Vec Next;
		if (Move(At, At + Flat * (1.0 / Pieces), Step).bHit || !Floor(At + Flat * (1.0 / Pieces), Next))
		{
			return false;
		}
		// Past an edge the body still rests on it, until all of it has left.
		bOnEdge = Next.Z < At.Z - Step && !Stands(Next);
		At = bOnEdge ? Vec{Next.X, Next.Y, At.Z} : Next;
	}
	End = At;
	return !bOnEdge && Stands(End);
}

bool Prober::Fit(Vec& Point, const Vec& Side)
{
	const double Size = Who.Size.Radius / 5;
	for (int I = 0; I <= 14; ++I)
	{
		const Vec Q = Point + Side * (Size * ((I + 1) / 2) * (I % 2 ? 1 : -1));
		Vec Floor;
		++Sweeps;
		if (Around.FindFloor(Q, Who.Size.StepHeight + 1, Who.Size.StepHeight + 1, Floor) && Stands(Floor))
		{
			Point = Floor;
			return true;
		}
	}
	return false;
}

bool Prober::Settle(Vec& Point, double Spacing)
{
	static constexpr double Around8[8][2] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}, {0.7, 0.7}, {-0.7, 0.7}, {-0.7, -0.7}, {0.7, -0.7}};
	for (int I = 0; I <= 16; ++I)
	{
		const double* Way = Around8[(I + 7) % 8];
		const double Distance = I == 0 ? 0 : I <= 8 ? Spacing : 2 * Spacing;
		Vec Floor;
		++Sweeps;
		if (Around.FindFloor({Point.X + Way[0] * Distance, Point.Y + Way[1] * Distance, Point.Z}, Who.Size.StepHeight + 1,
			Config.MaxDrop, Floor) && Stands(Floor))
		{
			Point = Floor;
			return true;
		}
	}
	return false;
}

void Prober::PathPoints(double Distance, double Spacing, std::vector<Vec>& Points)
{
	std::vector<Vec> Raw;
	if (Who.bHasPath)
	{
		Around.PathAhead(Distance, Raw);
	}
	else
	{
		Raw = Who.Route;
	}
	if (Raw.size() < 2)
	{
		const double Ahead = Who.bHasGoal ? std::min(Distance, (Who.Goal - Who.Feet).Length2()) : Distance;
		Raw = {Who.Feet, Who.Feet + Who.Heading * Ahead};
	}
	Points.clear();
	double Left = Spacing;
	double Total = 0;
	for (std::size_t I = 1; I < Raw.size() && Total < Distance; ++I)
	{
		const Vec Leg = Raw[I] - Raw[I - 1];
		const double Length = Leg.Length2();
		double Done = 0;
		while (Length - Done > Left && Total < Distance)
		{
			Done += Left;
			Total += Left;
			Left = Spacing;
			Points.push_back(Raw[I - 1] + Leg * (Done / Length));
		}
		Left -= Length - Done;
		Total += Length - Done;
	}
	if (Points.empty() || (Points.back() - Raw.back()).Length2() > 0.4 * Spacing)
	{
		Points.push_back(Raw.back());
	}
}
}
