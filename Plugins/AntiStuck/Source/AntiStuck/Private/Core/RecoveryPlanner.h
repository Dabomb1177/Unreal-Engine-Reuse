#pragma once

#include "Core/WaySearch.h"

#include <algorithm>
#include <memory>

namespace reuse::antistuck
{
struct Diagnosis
{
	Cause Why = Cause::Unexplained;
	bool bObstacle = false;
	/** From the feet to the top of the obstacle; 0 when it is too high to matter. */
	double Height = 0;
	/** Free distance to the obstacle. */
	double Gap = 0;
	/** Where it would stand after crossing a low obstacle, and whether that is on top of it. */
	bool bLanding = false;
	bool bOnTop = false;
	Vec Landing;
	double WidthLeft = 0;
	double WidthRight = 0;
	/** Two points that lead around a corner. */
	bool bOpening = false;
	Vec Opening[2];
	std::uint64_t Object = 0;
};

struct Plan
{
	/** A point of Way counts as reached at this distance. */
	static double ReachedWithin(double Radius) { return std::max(6.0, 0.15 * Radius); }

	Action What = Action::None;
	std::vector<Vec> Way;
	/** Step height to use on the way, 0 for the character's own. */
	double StepHeight = 0;
	bool bThroughCharacters = false;
	/** Leave the ground with this velocity after the first point of Way. */
	bool bLaunch = false;
	Vec Launch;
	double FlightTime = 0;
	/** Stand still for this long after the first point of Way. */
	double Hold = 0;
	double SpeedScale = 1;
	/** Part of a long route, of which only the beginning was tested. */
	bool bRoute = false;
	double TimeLimit = 0;
};

enum class Verdict : std::uint8_t { Impossible, Working, Ready };

/** Works out why a character is stuck and how each recovery action would go, by asking the World. */
class Planner : public Prober
{
public:
	Planner(World& InAround, const Situation& InWho, const Settings& InConfig, const PlaceMemory& InPlaces)
		: Prober(InAround, InWho, InConfig), Places(InPlaces) {}

	Diagnosis Diagnose();
	/**
	 * Round counts earlier attempts at the same action. After Verdict::Working, call it again with
	 * the same arguments in a later update; Search keeps what was done so far.
	 */
	Verdict Make(Action What, const Diagnosis& Found, int Round, std::unique_ptr<WaySearch>& Search, Plan& Result);
	/** Looks at some of the possible places. Next is where the following call goes on, and becomes 0 after the last one. */
	bool MakeRelocation(int& Next, Plan& Result);

	/** Actions worth trying for a cause, best first. Ends with None. */
	static const Action* Ladder(Cause Why);
	/** How often a detour may be tried. Each round looks elsewhere. */
	static constexpr int DetourRounds = 21;

private:
	void ProbeObstacle(Diagnosis& Found);
	void ProbeOpening(Diagnosis& Found);
	/** Can a player see a body here, now or a moment later? */
	bool IsSeen(const Vec& Feet);
	/** Nothing that is too high to climb, such as a closed door, stands on the way between two places. */
	bool IsOpenBetween(const std::vector<Vec>& Route);
	/** Of the characters that touch, the one with the shortest way left moves and the others make room. */
	bool GoesFirst();
	/** Can the real body walk this route? Moves its corners aside where necessary. */
	bool FitsThrough(std::vector<Vec>& Route);

	Verdict PlanSteer(Cause Why, double Reach, std::unique_ptr<WaySearch>& Search, Plan& Result);
	bool PlanStep(const Diagnosis& Found, Plan& Result);
	bool PlanHop(const Diagnosis& Found, Plan& Result);
	bool HopTo(const Diagnosis& Found, const Vec& From, const Vec& Landing, Plan& Result);
	bool PlanBackOff(Plan& Result);
	bool PlanDetour(int Round, Plan& Result);

	const PlaceMemory& Places;
};
}
