#pragma once

#include "Core/MapSamples.h"

/** Precise measurements at a spot that turned out to matter. */
namespace reuse::mapdoctor
{
/** Free width through a point at body height, in the direction in which it is narrowest. */
double ClearWidth(const WorldProbe& World, const Vec& OnFloor, const Body& Who, Geometry Shapes);

struct Tightness
{
	/** Largest capsule radius that stands here at full height, and where. */
	double Radius = 0;
	Vec Where;
	/** Tallest capsule that stands here at full radius, or 0. */
	double Height = 0;
	std::int32_t Object = -1;
};
Tightness MeasureFit(const WorldProbe& World, const Vec& OnFloor, const Body& Who, double Cell);

/** Radius of the widest capsule that gets along a line of floor positions without a collision. */
double PassingRadius(const WorldProbe& World, const std::vector<Vec>& Line, const Body& Who);

/** The narrowest place along a line of floor positions, with ClearWidth. */
double NarrowestAlong(const WorldProbe& World, const std::vector<Vec>& Line, const Body& Who, Vec& Where);

/** The lowest ceiling above a line of floor positions, 1000 at most, and what it belongs to. */
double LowestAlong(const WorldProbe& World, const std::vector<Vec>& Line, std::int32_t& Object);

struct Steps
{
	/** Steps in the main direction, the highest of them, and the average distance between them. */
	int Count = 0;
	double Highest = 0;
	double Tread = 0;
	Vec HighestAt;
	/** What one steps up to there. */
	std::int32_t Object = -1;
};
/** Follows the floor along a line and counts sudden rises. */
Steps CountSteps(const WorldProbe& World, const std::vector<Vec>& Line, double MaxRise);

/** Whether a straight walk down stairs or a ramp leads from a floor position to a lower level nearby. */
bool WalksDown(const WorldProbe& World, const Vec& From, double Level, double MaxStep);

/** Whether nothing visible is between two points. */
bool CanSee(const WorldProbe& World, const Vec& From, const Vec& To);
}
