#pragma once

namespace reuse::crowdbudget
{
/** What to set on the tick of an object. */
struct TickChange
{
	float Interval = 0; // seconds between ticks from now on
	float First = -1;   // seconds until the next tick, below 0: as already planned

	bool IsAtOnce() const { return First >= 0 && First < 1e-3f; }
};

/**
 * Makes an object that the engine ticks do so less often, only by setting its tick interval. The engine
 * keeps running it, with the exact time since its last tick, and nothing stops when Step is not called
 * any more. It works for objects that leave their interval alone, and for those that choose it anew after
 * every tick and when an event wakes them, such as behavior trees: they never tick more often than
 * the limit, and their own longer waits stay.
 */
class TickLimiter
{
public:
	/**
	 * Call it once per frame before the engine ticks. Frame is the length of this frame, Found the interval
	 * that the object has now, Limit the shortest one allowed, 0 for none. Spread (0..1, different for
	 * each object) keeps those that are slowed down together from ticking together. Returns true
	 * when Out has to be applied.
	 */
	bool Step(double Now, float Frame, bool bTickEnabled, float Found, float Limit, float Spread, TickChange& Out);

	/** Ends the limit. Returns true when Out has to be applied to leave the object as it was. */
	bool Release(float Found, TickChange& Out);

	/** Lets one tick come at once, unless the object itself wants to wait. */
	void Hurry() { bHurry = true; }

private:
	bool Write(TickChange& Out, float Interval, float First);

	float Limit = 0;
	float Own = 0;      // interval that the object or the game wants
	float Written = -1; // interval set here and not replaced since, below 0: none
	double NextAt = 0;  // when the next tick is planned
	bool bDue = false;  // that tick was let go, and has probably happened
	bool bStarting = false;
	bool bPlansItself = false; // it replaces what is set here
	bool bAsleep = false;
	bool bHurry = false;
};
}
