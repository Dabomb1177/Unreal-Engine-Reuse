#include "Core/TickLimiter.h"
#include "EngineTick.h"
#include "Random.h"
#include "coretest.h"

#include <algorithm>

using namespace reuse::crowdbudget;

namespace
{
constexpr float Limits[] = {0, 0.05f, 0.1f, 0.15f, 0.5f};
}

TEST(LimitedTicksKeepTheirRateAndLoseNoTime)
{
	for (int Kind = 0; Kind < 8; ++Kind)
	{
		Random R(static_cast<std::uint64_t>(Kind) + 1);
		for (int Object = 0; Object < 60; ++Object)
		{
			EngineTick Tick;
			Tick.bCountsThisFrame = (Kind & 1) != 0;
			Tick.bActor = (Kind & 2) != 0;
			const bool bVaries = (Kind & 4) != 0;
			TickLimiter Limiter;
			const float Spread = static_cast<float>(R.Unit());
			double Now = 0, Given = 0, LastTick = 0, ChangedAt = 0, Longest = 0;
			float Limit = 0, Before = 0;
			int Ticks = 0;
			for (int F = 0; F < 6000; ++F)
			{
				const double Frame = bVaries ? R.Range(0.01, 0.03) : 1 / 60.0;
				Now += Frame;
				if (F % 300 == 0)
				{
					if (F > 0 && Limit > 0)
					{
						const double Expected = (Now - ChangedAt) / Limit;
						EXPECT_NEAR(Ticks, Expected, 0.07 * Expected + 2 + (Tick.bActor ? Before / Limit : 0));
					}
					Before = Limit;
					Limit = Limits[R.Int(5)];
					ChangedAt = Now;
					Ticks = 0;
				}
				TickChange Change;
				if (Limiter.Step(Now, static_cast<float>(Frame), true, Tick.Interval, Limit, Spread, Change))
				{
					Tick.Apply(Change, Frame);
					Given = Tick.bActor && Change.IsAtOnce() ? Now - Frame : Given; // the price of not waiting
				}
				const double Step = Tick.Run(Now, Frame);
				if (Step >= 0)
				{
					Given += Step;
					EXPECT_NEAR(Given, Now, 1e-4); // every tick covers all the time since the one before
					Longest = std::max(Longest, (Now - LastTick) / (std::max(Limit, Before) + Limit + 0.07));
					LastTick = Now;
					++Ticks;
				}
				if (Limit == 0)
				{
					// At once, or two frames later, but not after a wait of the old limit.
					const bool bAtOnce = Tick.bActor || Tick.bCountsThisFrame;
					EXPECT(bAtOnce ? LastTick == Now : Now - std::max(LastTick, ChangedAt) < 0.061);
					EXPECT(Tick.Interval == 0 || Now - ChangedAt < Before + 0.1); // exactly as it was
				}
			}
			EXPECT(Longest < 1);
			TickChange Change;
			if (Limiter.Release(Tick.Interval, Change))
			{
				Tick.Apply(Change, 0);
			}
			EXPECT_EQ(Tick.Interval, 0.f);
		}
	}
}

TEST(ObjectsThatPlanTheirOwnTicksAreLimitedToo)
{
	for (int Kind = 0; Kind < 4; ++Kind)
	{
		Random R(static_cast<std::uint64_t>(Kind) + 20);
		for (int Object = 0; Object < 60; ++Object)
		{
			EngineTick Tick;
			Tick.bCountsThisFrame = (Kind & 1) != 0;
			const bool bVaries = (Kind & 2) != 0;
			// Something wakes it again and again. If the engine started waits a frame later, this alone would stop it.
			const bool bEvents = Object % 3 == 0 && Tick.bCountsThisFrame;
			const bool bSometimesWaits = Object % 3 == 1;
			TickLimiter Limiter;
			const float Limit = Limits[1 + R.Int(4)];
			const float Spread = static_cast<float>(R.Unit());
			double Now = 0, LastTick = 0, Longest = 0, WantsAt = 0;
			int Ticks = 0;
			for (int F = 0; F < 3000; ++F)
			{
				const double Frame = bVaries ? R.Range(0.01, 0.03) : 1 / 60.0;
				Now += Frame;
				TickChange Change;
				if (Limiter.Step(Now, static_cast<float>(Frame), Tick.bEnabled, Tick.Interval, Limit, Spread, Change))
				{
					Tick.Apply(Change, Frame);
				}
				if (Tick.Run(Now, Frame) >= 0)
				{
					Longest = std::max(Longest, Now - std::max(LastTick, WantsAt));
					LastTick = Now;
					++Ticks;
					const double Wait = bSometimesWaits && R.Chance(0.3) ? R.Range(0, 2) : 0;
					Tick.bEnabled = Wait < 1.9; // or sleeps until it is woken
					WantsAt = Now + Wait;
					Tick.Interval = static_cast<float>(Wait);
					Tick.Wait(Wait);
				}
				if ((bEvents && R.Chance(0.3)) || (!Tick.bEnabled && R.Chance(0.02)))
				{
					WantsAt = Tick.bEnabled ? std::min(WantsAt, Now) : Now;
					Tick.bEnabled = true;
					Tick.Apply({0, 0}, Frame);
				}
			}
			EXPECT(Ticks * Limit < (bVaries ? 1.2 : 1.1) * Now + 2 * Limit);
			EXPECT(bSometimesWaits || Ticks * Limit > 0.8 * Now);
			EXPECT(Longest < 1.05 * Limit + 0.08); // never put off more than once
		}
	}
}

TEST(ChangingLimitsNeverStopTheTicks)
{
	Random R(40);
	for (int Object = 0; Object < 100; ++Object)
	{
		EngineTick Tick;
		TickLimiter Limiter;
		const float Spread = static_cast<float>(R.Unit());
		const bool bPlansItself = Object % 2 == 0;
		double LastTick = 0, Longest = 0, Now = 0;
		for (int F = 0; F < 3000; ++F)
		{
			Now += 1 / 60.0;
			TickChange Change;
			if (Limiter.Step(Now, 1 / 60.f, true, Tick.Interval, Limits[R.Int(5)], Spread, Change)) // a new one every time
			{
				Tick.Apply(Change, 1 / 60.0);
			}
			if (Tick.Run(Now, 1 / 60.0) >= 0)
			{
				Longest = std::max(Longest, Now - LastTick);
				LastTick = Now;
				if (bPlansItself)
				{
					Tick.Interval = 0;
					Tick.Wait(0);
				}
			}
		}
		EXPECT(std::max(Longest, Now - LastTick) < 0.6);
	}
}

TEST(ObjectsSlowedDownTogetherTickApart)
{
	for (const bool bActor : {false, true})
	{
		constexpr int Count = 300;
		std::vector<EngineTick> Ticks(Count);
		std::vector<TickLimiter> Limiters(Count);
		int Most = 0;
		for (int F = 0; F < 1200; ++F)
		{
			const double Now = (F + 1) / 60.0;
			int Now60 = 0;
			for (int I = 0; I < Count; ++I)
			{
				Ticks[I].bActor = bActor;
				TickChange Change;
				const double Golden = I * 0.6180339887498949;
				if (Limiters[I].Step(Now, 1 / 60.f, true, Ticks[I].Interval, 0.1f, static_cast<float>(Golden - std::floor(Golden)), Change))
				{
					Ticks[I].Apply(Change, 1 / 60.0);
				}
				Now60 += Ticks[I].Run(Now, 1 / 60.0) >= 0;
			}
			// Without a first wait they start in step, and only their different intervals pull them apart.
			Most = F > (bActor ? 300 : 0) ? std::max(Most, Now60) : Most;
		}
		std::printf("  %s: at most %d of 300 in one frame, 50 are due on average\n", bActor ? "actors" : "components", Most);
		EXPECT(Most < (bActor ? 100 : 80));
	}
}

TEST(TheIntervalOfTheGameIsRespected)
{
	TickLimiter Limiter;
	TickChange Change;
	EXPECT(!Limiter.Step(1, 0.02f, true, 0.3f, 0.1f, 0.5f, Change)); // already slower than the limit
	EXPECT(!Limiter.Release(0.3f, Change));
	EXPECT(Limiter.Step(2, 0.02f, true, 0.01f, 0.1f, 0.5f, Change));
	EXPECT_NEAR(Change.Interval, 0.1, 0.006);
	EXPECT(!Limiter.Step(2.02, 0.02f, true, 0.4f, 0.1f, 0.5f, Change)); // the game made it slower meanwhile
	EXPECT(!Limiter.Release(0.4f, Change));
	EXPECT(Limiter.Step(3, 0.02f, true, 0.01f, 0.1f, 0.5f, Change));
	EXPECT(Limiter.Release(Change.Interval, Change));
	EXPECT_EQ(Change.Interval, 0.01f);
	EXPECT(!Limiter.Release(Change.Interval, Change)); // twice does no harm

	EXPECT(Limiter.Step(4, 0.02f, true, 0, 0.5f, 1, Change));
	EXPECT(Limiter.Step(4.02, 0.02f, true, Change.Interval, 0.5f, 1, Change));
	EXPECT(Change.First > 0.4f);
	Limiter.Hurry();
	EXPECT(Limiter.Step(4.04, 0.02f, true, Change.Interval, 0.5f, 1, Change));
	EXPECT(Change.First < 0.02f);
	EXPECT(!Limiter.Step(4.06, 0.02f, false, Change.Interval, 0.5f, 1, Change)); // turned off by the game

	for (const float Odd : {std::nanf(""), HUGE_VALF, -1.f, 1e30f})
	{
		TickLimiter Any;
		for (int F = 0; F < 100; ++F)
		{
			if (Any.Step(F / 50.0, 0.02f, true, Odd, F % 7 == 0 ? Odd : 0.1f, Odd, Change))
			{
				EXPECT(Change.Interval >= 0 && Change.Interval <= 1.1e6f && Change.First >= -1 && Change.First < 1e6f);
			}
		}
	}
}
