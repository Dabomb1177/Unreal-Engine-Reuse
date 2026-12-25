#include "Core/HitGeometry.h"

#include <limits>
#include <utility>

namespace reuse::hitrewind
{
bool IntersectCapsule(const Vec3& Origin, const Vec3& Direction, double Length, const Capsule& Shape,
	double& OutEnter, double& OutExit)
{
	constexpr double Infinity = std::numeric_limits<double>::infinity();
	const Vec3& A = Shape.Line.A;
	const Vec3& B = Shape.Line.B;
	const double RadiusSquared = Shape.Radius * Shape.Radius;

	// Solve from the point of the ray nearest to the shape: long shots would lose precision otherwise.
	const double Shift = Dot((A + B) * 0.5 - Origin, Direction);
	const Vec3 Start = Origin + Direction * Shift;

	// A capsule is convex, so its interval is the union of those of its two spheres and its cylinder.
	double Enter = Infinity;
	double Exit = -Infinity;
	const auto AddSphere = [&](const Vec3& Centre)
	{
		const Vec3 M = Start - Centre;
		const double Half = Dot(M, Direction);
		const double Root = Half * Half - Dot(M, M) + RadiusSquared;
		if (Root >= 0)
		{
			const double Reach = std::sqrt(Root);
			Enter = std::min(Enter, -Half - Reach);
			Exit = std::max(Exit, -Half + Reach);
		}
	};
	AddSphere(A);

	const Vec3 Axis = B - A;
	const double AxisSquared = Dot(Axis, Axis);
	if (AxisSquared > 1e-12)
	{
		AddSphere(B);
		const Vec3 M = Start - A;
		const double Along = Dot(M, Axis);
		const double Slope = Dot(Direction, Axis);
		double Low = -Infinity;
		double High = Infinity;

		// Inside the endless cylinder.
		const double Qa = AxisSquared - Slope * Slope;
		const double Qb = AxisSquared * Dot(M, Direction) - Slope * Along;
		const double Qc = AxisSquared * (Dot(M, M) - RadiusSquared) - Along * Along;
		if (Qa > 1e-12 * AxisSquared)
		{
			const double Root = Qb * Qb - Qa * Qc;
			const double Reach = Root >= 0 ? std::sqrt(Root) : -Infinity;
			Low = (-Qb - Reach) / Qa;
			High = (-Qb + Reach) / Qa;
		}
		else if (Qc > 0)
		{
			High = -Infinity;
		}

		// Between the planes through its two ends.
		if (std::fabs(Slope) > 1e-12)
		{
			const double First = -Along / Slope;
			const double Second = (AxisSquared - Along) / Slope;
			Low = std::max(Low, std::min(First, Second));
			High = std::min(High, std::max(First, Second));
		}
		else if (Along < 0 || Along > AxisSquared)
		{
			High = -Infinity;
		}
		if (Low <= High)
		{
			Enter = std::min(Enter, Low);
			Exit = std::max(Exit, High);
		}
	}

	OutEnter = std::max(Enter + Shift, 0.0);
	OutExit = std::min(Exit + Shift, Length);
	return OutEnter <= OutExit;
}

Vec3 ClosestOnSegment(const Segment& Line, const Vec3& Point)
{
	const Vec3 Axis = Line.B - Line.A;
	const double AxisSquared = Dot(Axis, Axis);
	const double T = AxisSquared > 1e-12 ? Dot(Point - Line.A, Axis) / AxisSquared : 0.0;
	return Line.A + Axis * std::clamp(T, 0.0, 1.0);
}

double SegmentDistance(const Segment& First, const Segment& Second)
{
	const Vec3 U = First.B - First.A;
	const Vec3 V = Second.B - Second.A;
	const Vec3 W = First.A - Second.A;
	const double UU = Dot(U, U), VV = Dot(V, V), UV = Dot(U, V), UW = Dot(U, W), VW = Dot(V, W);
	const double Denominator = UU * VV - UV * UV;

	// Best point of the first line, then the best point of the second for it, then the first again.
	// Clamping in this order reaches the optimum because the distance is convex.
	const double S = Denominator > 1e-9 * UU * VV ? std::clamp((UV * VW - VV * UW) / Denominator, 0.0, 1.0) : 0.0;
	const Vec3 OnSecond = ClosestOnSegment(Second, First.A + U * S);
	const Vec3 OnFirst = ClosestOnSegment(First, OnSecond);
	return DistanceBetween(OnFirst, ClosestOnSegment(Second, OnFirst));
}

bool SweepCapsules(const MovingCapsule& First, const MovingCapsule& Second, double& OutTime)
{
	// Conservative advancement: no pair of points can approach faster than the fastest pair of ends,
	// so moving on by gap / speed can never pass a contact. The smallest step bounds the work when two
	// capsules slide along each other. When both ends are fast it is half a centimetre, or a bullet would
	// step over a body.
	const Vec3 A0 = First.End.A - First.Start.A, A1 = First.End.B - First.Start.B;
	const Vec3 B0 = Second.End.A - Second.Start.A, B1 = Second.End.B - Second.Start.B;
	const auto [Slowest, Speed] = std::minmax({LengthOf(A0 - B0), LengthOf(A0 - B1), LengthOf(A1 - B0), LengthOf(A1 - B1)});
	const double SmallestStep = std::min(1.0 / 256, 0.5 / std::max(Slowest, 1.0));
	const double Reach = First.Radius + Second.Radius;

	for (double T = 0;;)
	{
		const double Gap = SegmentDistance(First.At(T), Second.At(T)) - Reach;
		if (Gap <= 0)
		{
			OutTime = T;
			return true;
		}
		if (T >= 1 || !(Gap <= Speed * (1 - T)))
		{
			return false;
		}
		T = std::min(T + std::max(Gap / Speed, SmallestStep), 1.0);
	}
}
}
