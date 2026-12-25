#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace reuse::crowdbudget
{
/** When one character was last updated in one channel, and when it has to be again. */
struct UpdateTimer
{
	double LastTime = 0;   // real time of the last update, so that time steps add up exactly
	double LastClock = 0;  // the same on the scheduling clock, which leaves out most of a hitch
	double PhaseStart = 0; // when the current interval counts as started, on the scheduling clock
	double Deadline = 0;   // on the scheduling clock
	float Interval = 0;    // seconds, 0 = every frame
	float Cost = 0;        // of one update
	bool Active = false;
	bool Protected = false; // once due, it may not be put off
	bool Urgent = false;    // asked for an update now
	bool Due = false;       // answer: update in this frame
	bool Must = false;      // answer: and do so even when the budget is used up

	/**
	 * Keeps the share of the interval that has passed. When many change their rate together they
	 * stay as evenly spread as they were. Spread (0..1, different for each call) spreads those that
	 * were updated in every frame or in the same frame.
	 */
	void SetInterval(float Seconds, double Clock, float Frame, float Spread);
	/** Returns the time step for the update. */
	double Ran(double Time, double Clock);
	/** Share of its interval that has passed. */
	float Urgency(double Clock) const { return Interval > 0 ? static_cast<float>((Clock - PhaseStart) / Interval) : 1; }
};

/**
 * Picks who is updated in each frame. Every frame does the same share of the work, the average that
 * the intervals ask for, and spends it on those who have waited longest compared with their interval.
 * That spreads updates evenly however they started and whatever rates they change to. Nobody waits
 * longer than LongestWait().
 */
class UpdateScheduler
{
public:
	/** Frame is the usual length of a frame. Extra changes this frame's share, for example 0.1 = a tenth more. */
	void Pick(std::span<UpdateTimer> Timers, double Clock, float Frame, float Extra);

	/** Longest time between two updates that are at least offered, on the scheduling clock. */
	static float LongestWait(float Interval);

private:
	static constexpr int Buckets = 128;
	static constexpr int BucketsPerInterval = 32;

	double Credit = 0; // work that this channel is behind or ahead
	std::vector<double> Waiting = std::vector<double>(Buckets);
};
}
