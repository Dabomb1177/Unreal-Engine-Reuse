#include "Core/UpdateScheduler.h"

#include <algorithm>

namespace reuse::crowdbudget
{
float UpdateScheduler::LongestWait(float Interval)
{
	return std::max(1.25f * Interval, 0.1f);
}

void UpdateTimer::SetInterval(float Seconds, double Clock, float Frame, float Spread)
{
	const float Passed = Interval > Frame ? std::clamp(Urgency(Clock) - Spread * Frame / Interval, 0.f, 1.f) : Spread;
	PhaseStart = Clock - Passed * Seconds;
	const bool bFaster = Seconds < Interval;
	Interval = Seconds;
	const double Wait = UpdateScheduler::LongestWait(Seconds);
	// Someone who gets faster may already have waited longer than the new interval, so count from now.
	Deadline = bFaster ? std::min(Deadline, Clock + Wait) : std::max(Deadline, LastClock + Wait);
}

double UpdateTimer::Ran(double Time, double Clock)
{
	const double Step = Time - LastTime;
	LastTime = Time;
	LastClock = PhaseStart = Clock;
	Deadline = Clock + UpdateScheduler::LongestWait(Interval);
	Due = Must = Urgent = false;
	return Step;
}

void UpdateScheduler::Pick(std::span<UpdateTimer> Timers, double Clock, float Frame, float Extra)
{
	const auto Bucket = [Clock](const UpdateTimer& Each) {
		return static_cast<int>(std::clamp(Each.Urgency(Clock) * BucketsPerInterval, 0.f, Buckets - 1.f));
	};
	std::fill(Waiting.begin(), Waiting.end(), 0.0);
	double Share = 0;
	double MostExpensive = 0;
	double Late = 0;
	for (UpdateTimer& Each : Timers)
	{
		if (Each.Due && Each.Interval > Frame)
		{
			Credit += Each.Cost; // offered in the last frame, but the host did not get to it
		}
		Each.Due = Each.Must = false;
		if (!Each.Active)
		{
			continue;
		}
		const bool bLate = Clock + Frame > Each.Deadline;
		if (Each.Interval <= Frame)
		{
			Each.Due = true;
			Each.Must = bLate || Each.Protected;
			continue;
		}
		Share += Each.Cost * Frame / Each.Interval;
		MostExpensive = std::max<double>(MostExpensive, Each.Cost);
		if (bLate || Each.Urgent)
		{
			Each.Due = true;
			Each.Must = bLate || Each.Protected;
			Late += Each.Cost;
		}
		else
		{
			Waiting[Bucket(Each)] += Each.Cost;
		}
	}
	// Neither a debt nor a surplus may grow until it causes a burst of its own.
	const double Room = std::clamp(Credit + Share, -MostExpensive, 2 * Share + MostExpensive) - Late;
	double Left = Room + Extra * Share;

	int Threshold = Buckets - 1;
	while (Threshold > 0 && Waiting[Threshold] <= Left)
	{
		Left -= Waiting[Threshold--];
	}
	double Spent = 0;
	for (UpdateTimer& Each : Timers)
	{
		if (!Each.Active || Each.Due)
		{
			continue;
		}
		const int B = Bucket(Each);
		if (B > Threshold || (B == Threshold && Left >= 0.5 * Each.Cost))
		{
			Each.Due = true;
			Each.Must = Each.Protected;
			Spent += Each.Cost;
			Left -= B == Threshold ? Each.Cost : 0;
		}
	}
	Credit = Room - Spent;
}
}
