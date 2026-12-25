#pragma once

#include "Core/HitMath.h"

namespace reuse::hitrewind
{
/**
 * Exact test of the ray Origin + t * Direction, 0 <= t <= Length, against a capsule. Direction has
 * length 1. Enter is 0 when the ray starts inside. To sweep a sphere, add its radius to the capsule.
 */
bool IntersectCapsule(const Vec3& Origin, const Vec3& Direction, double Length, const Capsule& Shape,
	double& OutEnter, double& OutExit);

Vec3 ClosestOnSegment(const Segment& Line, const Vec3& Point);
double SegmentDistance(const Segment& First, const Segment& Second);

/** A capsule whose two ends each move in a straight line while t goes from 0 to 1. */
struct MovingCapsule
{
	Segment Start, End;
	double Radius = 0;

	Segment At(double T) const { return {Mix(Start.A, End.A, T), Mix(Start.B, End.B, T)}; }
};

/** First moment at which two moving capsules touch, to within 1/256 of the step and half a centimetre. */
bool SweepCapsules(const MovingCapsule& First, const MovingCapsule& Second, double& OutTime);
}
