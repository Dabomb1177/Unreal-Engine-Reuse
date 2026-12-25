#pragma once

#include "Core/PlaceMemory.h"

namespace reuse::antistuck
{
struct Situation
{
	Vec Feet;
	/** Horizontal unit vector of where it wants to go. */
	Vec Heading;
	Motion State = Motion::Stuck;
	bool bWedgedInAir = false;
	bool bHasGoal = false;
	Vec Goal;
	bool bHasPath = false;
	Vec Target;
	/** Without a path, a route to the goal that starts at the feet. Empty when there is none. */
	std::vector<Vec> Route;
	double DistanceLeft = -1;
	/** Where it last walked well. */
	bool bHasAnchor = false;
	Vec Anchor;
	Body Size;
	/** Differs between characters, so that neighbours do not all do the same. */
	std::uint32_t Seed = 0;
	PlaceId Where;
};

/** Moves an imagined body through the World to find out what the real one could do. */
class Prober
{
public:
	Prober(World& InAround, const Situation& InWho, const Settings& InConfig)
		: Around(InAround), Who(InWho), Config(InConfig) {}

	/** Lift is how far the lower end of the body is raised, to pass over what is lower. */
	SweepHit Move(const Vec& From, const Vec& To, double Lift, double RadiusScale = 1);
	/** There is room for the body here, after a step up onto what is low. */
	bool Stands(const Vec& Feet);
	/** There is room for all of it, so that it can drop here and does not end up on an edge beside. */
	bool Lands(const Vec& Feet);
	/** Walk in a straight line as the character would, over steps and drops. */
	bool Walk(const Vec& From, const Vec& To, Vec& End);
	/** Move a path point aside to the closest place where the whole body fits. */
	bool Fit(Vec& Point, const Vec& Side);
	/** The same in any direction, up to 2 * Spacing away, and on whatever floor is there. */
	bool Settle(Vec& Point, double Spacing);
	/** The path ahead as points at equal distances, without the start. Never empty. */
	void PathPoints(double Distance, double Spacing, std::vector<Vec>& Points);

	/** Keeps clear of the floor it stands on. */
	static constexpr double FloorSkin = 2.5;

	World& Around;
	const Situation& Who;
	const Settings& Config;
	/** Other characters are obstacles too. */
	bool bCharacters = false;
	/** Cost of the questions asked so far, in sweeps. */
	int Sweeps = 0;
};
}
