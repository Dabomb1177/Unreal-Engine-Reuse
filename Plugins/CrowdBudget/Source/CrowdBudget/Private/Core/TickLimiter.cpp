#include "Core/TickLimiter.h"

#include "Core/CrowdConfig.h"

#include <algorithm>
#include <utility>

namespace reuse::crowdbudget
{
// So short that it means every frame. With an interval above 0 the engine passes the time since the last
// tick, with 0 that of one frame, and the rest would be lost.
static constexpr float EveryFrame = 1e-4f;

bool TickLimiter::Write(TickChange& Out, float Interval, float First)
{
	Written = Interval;
	Out = {Interval, First};
	return true;
}

bool TickLimiter::Step(double Now, float Frame, bool bTickEnabled, float Found, float NewLimit, float Spread, TickChange& Out)
{
	if (!bTickEnabled)
	{
		bAsleep = true;
		return false;
	}
	const bool bWoke = std::exchange(bAsleep, false);
	const bool bTheirs = Found != Written;
	if (bTheirs)
	{
		bPlansItself |= Written >= 0;
		Own = static_cast<float>(Bounded(Found, 0, 1e6));
		Written = -1;
	}
	Spread = static_cast<float>(Bounded(Spread, 0, 1));
	// Slightly different intervals pull apart what ticks in the same frame for whatever reason.
	NewLimit = static_cast<float>(Bounded(NewLimit, 0, 1e3)) * (0.95f + 0.1f * Spread);
	// A tick is planned for the frame closest to its time. The engine may think a little later than that.
	const auto Wait = [&] { return std::max(static_cast<float>(NextAt - Now) + 0.6f * Frame, EveryFrame); };

	if (NewLimit != Limit)
	{
		const float OldLimit = std::exchange(Limit, NewLimit);
		const bool bWasLimited = !bTheirs;
		const double LastTick = bDue ? NextAt : NextAt - OldLimit;
		bDue = false;
		if (Own >= Limit)
		{
			NextAt = Now + OldLimit + Frame; // until then it has caught up
			return bWasLimited && Write(Out, std::max(Own, EveryFrame), EveryFrame);
		}
		NextAt = bWoke ? Now : Now + Spread * Limit;
		if (!bWasLimited)
		{
			// It ticks once more, so that the engine starts to count the time, and then waits.
			bStarting = true;
			NextAt += bWoke ? 0 : Frame;
			return Write(Out, Limit, -1);
		}
		// Changing again and again must not put off the next tick forever.
		NextAt = std::max(Now, std::min(NextAt, LastTick + Limit));
		return Write(Out, Limit, Wait());
	}
	const bool bWaits = std::exchange(bStarting, false);
	if (Own >= Limit)
	{
		bDue = bHurry = false;
		if (bTheirs || Now < NextAt)
		{
			return false;
		}
		Out = {Own, -1};
		return std::exchange(Written, -1.f) != Own;
	}
	if (std::exchange(bHurry, false))
	{
		NextAt = Now;
		bDue = false;
		return Write(Out, Limit, EveryFrame);
	}
	const bool bNow = Now + 0.5 * Frame >= NextAt;
	if (!bDue && bNow)
	{
		bDue = true;
		NextAt = std::max(NextAt, Now - Frame);
		// Now, and not up to a frame later, so that it is known what happened when it changes next.
		return (bPlansItself || bWaits) && Write(Out, Limit, EveryFrame);
	}
	if (bTheirs)
	{
		// The object has chosen its interval again. Either it has just ticked, or something woke it too early.
		NextAt += std::exchange(bDue, false) ? Limit : 0;
		return Write(Out, Limit, Wait());
	}
	if (Now >= NextAt + Limit)
	{
		NextAt += Limit; // it leaves its interval alone, so the engine goes on by itself
	}
	return bWaits && Write(Out, Limit, Wait());
}

bool TickLimiter::Release(float Found, TickChange& Out)
{
	const bool bOurs = Written >= 0 && Found == Written;
	Out = {Own, EveryFrame};
	*this = {};
	return bOurs;
}
}
