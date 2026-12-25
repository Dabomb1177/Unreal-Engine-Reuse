#include "Core/LoadControl.h"
#include "Random.h"
#include "Sim.h"
#include "coretest.h"

using namespace reuse::crowdbudget;

namespace
{
double Noisy(Random& R, double Value, double Noise)
{
	return Value * std::exp(Noise * R.Normal() - Noise * Noise / 2);
}
}

TEST(CostsAreLearnedDespiteOutliers)
{
	for (const double Real : {0.1, 1.0, 10.0})
	{
		Random R(7);
		LevelCosts Costs;
		int Needed = -1;
		double Off = 0;
		for (int I = 0; I < 2000; ++I)
		{
			const bool bOutlier = R.Chance(0.02);
			Costs.Add(0, static_cast<float>(Noisy(R, Real * (bOutlier ? 40 : 1), 0.3)));
			const double Error = std::fabs(Costs.Ratio(0) / Real - 1);
			Needed = Needed < 0 && Error < 0.25 ? I + 1 : Needed;
			Off += I >= 1000 ? Costs.Ratio(0) / Real - 1 : 0;
		}
		std::printf("  real cost %.1f of the guess: within 25 %% after %d samples, then %.1f %% off on average\n",
			Real, Needed, Off / 10);
		EXPECT(Needed <= 40);
		EXPECT_NEAR(Off / 1000, 0, 0.1);
	}
}

TEST(LevelsWithoutSamplesFollowTheOthers)
{
	LevelCosts Costs;
	for (int I = 0; I < 100; ++I)
	{
		Costs.Add(1, 4);
	}
	EXPECT_NEAR(Costs.Ratio(1), 4, 0.1);
	EXPECT_NEAR(Costs.Ratio(3), 4, 0.2);
	for (int I = 0; I < 100; ++I)
	{
		Costs.Add(3, 2);
	}
	EXPECT_NEAR(Costs.Ratio(3), 2, 0.15);
	EXPECT_NEAR(Costs.Ratio(1), 4, 0.15);
}

TEST(HiddenCostIsFoundInTheFrameTime)
{
	for (const double Real : {0.2, 1.0, 6.0})
	{
		Random R(11);
		SharedCost Shared;
		for (int F = 0; F < 2400; ++F)
		{
			// Every four seconds something else gets slow, and the manager reacts with less work.
			const bool bSlow = F / 240 % 2 == 1;
			const float Sign = R.Chance(0.5) ? 1.f : -1.f;
			const double Work = (bSlow ? 1 : 2) * (1 + 0.15 * Sign);
			const double Hitch = R.Chance(0.005) ? 50 : 0;
			Shared.Add(static_cast<float>(Work), Sign,
				static_cast<float>((bSlow ? 9 : 5) + Real * Work + 0.3 * R.Normal() + Hitch));
		}
		std::printf("  real cost %.1f of the guess, learned %.2f\n", Real, Shared.Ratio());
		EXPECT_NEAR(Shared.Ratio(), Real, 0.15 * Real + 0.15);
	}
}

TEST(SpikesLeaveQuicklyAndLastingLoadSlowly)
{
	PeakHold Spike(4), Lasting(4);
	const float Frame = 1 / 60.f;
	EXPECT_EQ(Spike.Update(12, Frame), 12.f);
	float SpikeAfterHalfSecond = 0;
	for (int F = 0; F < 120; ++F)
	{
		Lasting.Update(12, Frame);
		Spike.Update(4, Frame);
		SpikeAfterHalfSecond = F == 30 ? Spike.Get() : SpikeAfterHalfSecond;
	}
	EXPECT(SpikeAfterHalfSecond < 6.5f);
	float Before = Lasting.Get();
	for (int F = 0; F < 30; ++F)
	{
		const float Now = Lasting.Update(4, Frame);
		EXPECT(Now <= Before);
		Before = Now;
	}
	EXPECT(Before > 9);
}
