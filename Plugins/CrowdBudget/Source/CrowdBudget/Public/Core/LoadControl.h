#pragma once

#include "Core/CrowdConfig.h"

namespace reuse::crowdbudget
{
/** Rises with its input at once. Forgets a single spike quickly and a lasting rise slowly. */
class PeakHold
{
public:
	/** Release: seconds to forget most of a lasting rise. */
	explicit PeakHold(float Start = 0, float InRelease = 3) : Fast(Start), Slow(Start), Release(InRelease) {}
	float Update(float Value, float Seconds);
	float Get() const { return Fast > Slow ? Fast : Slow; }

private:
	float Fast;
	float Slow;
	float Release;
};

/**
 * Learns what an update really costs at every level of a Timed channel, relative to the configured
 * guess. One wild measurement moves it little; a lasting change is followed within a few samples.
 * Levels without measurements of their own follow the others.
 */
class LevelCosts
{
public:
	void Add(int Level, float Ratio);
	void Forget(float Seconds);
	float Ratio(int Level) const;

private:
	struct Estimate
	{
		float Ratio = 1;
		float Spread = 0.5f; // usual distance between a sample and the estimate
		float Samples = 0;
		int FarInARow = 0;
	};
	std::array<Estimate, MaxLevels> Levels;
};

/**
 * Learns the cost of work that can only be seen in the total time of a frame, such as animation
 * that the engine runs on its own. The manager reacts to a slow frame by doing less, so comparing
 * time with work would find that less work takes longer. The scheduler therefore adds and removes a
 * little work at random, and only what follows those random signs counts here.
 */
class SharedCost
{
public:
	/**
	 * Expected is the time the work of this frame should have taken according to the configuration.
	 * Sign is 1 when the scheduler added work at random, -1 when it left some out.
	 */
	void Add(float Expected, float Sign, float FrameMs);
	float Ratio() const;

private:
	float MeanExpected = 0;
	float MeanMs = 0;
	float Spread = 0;
	double MsMoved = 0;       // measured time that followed the signs
	double ExpectedMoved = 0; // expected time that did
	bool bStarted = false;
};
}
