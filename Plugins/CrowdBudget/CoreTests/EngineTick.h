#pragma once

#include "Core/TickLimiter.h"

/** What the engine does with the tick of one object. */
struct EngineTick
{
	float Interval = 0;
	bool bEnabled = true;
	// Details that are not documented. Nothing may depend on them.
	bool bCountsThisFrame = true;  // a wait that starts before the ticks of a frame includes this frame
	bool bActor = false; // has no function for the first wait, but turning it off and on ends a wait and loses the time

	bool bCooling = false;
	double Left = 0;
	double LastTick = -1;

	void Apply(const reuse::crowdbudget::TickChange& Change, double FrameSeconds)
	{
		Interval = Change.Interval;
		if (Change.First >= 0 && !bActor)
		{
			Wait(Change.First + (bCountsThisFrame ? 0 : FrameSeconds));
		}
		else if (Change.IsAtOnce())
		{
			bCooling = false;
			LastTick = -1;
		}
	}
	void Wait(double Seconds)
	{
		bCooling = true;
		Left = Seconds;
	}
	/** Returns the time step if it ticks in this frame, otherwise a number below 0. */
	double Run(double Now, double FrameSeconds)
	{
		if (!bEnabled)
		{
			LastTick = -1;
			bCooling = false;
			return -1;
		}
		Left -= FrameSeconds;
		if (bCooling && Left >= 0)
		{
			return -1;
		}
		const double Step = Interval > 0 && LastTick >= 0 ? Now - LastTick : FrameSeconds;
		LastTick = Interval > 0 ? Now : -1;
		Left = Interval + (bCooling ? Left : 0);
		bCooling = Interval > 0;
		return Step;
	}
};
