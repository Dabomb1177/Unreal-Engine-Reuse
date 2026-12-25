#include "Core/UpdateScheduler.h"
#include "Random.h"
#include "coretest.h"

#include <algorithm>

using namespace reuse::crowdbudget;

namespace
{
constexpr float Rates[] = {1 / 30.f, 1 / 15.f, 0.15f, 0.4f};

std::vector<UpdateTimer> StartTogether(int Count, Random& R)
{
	std::vector<UpdateTimer> Timers(static_cast<std::size_t>(Count));
	for (UpdateTimer& Each : Timers)
	{
		Each.Active = true;
		Each.Cost = R.Chance(0.1) ? 3 : 1;
		Each.SetInterval(Rates[R.Int(4)], 0, 1 / 60.f, 0); // all in step at first
	}
	return Timers;
}
}

TEST(WorkIsSpreadEvenlyOverFrames)
{
	Random R(1);
	std::vector<UpdateTimer> Timers = StartTogether(400, R);
	UpdateScheduler Scheduler;
	const float Frame = 1 / 60.f;
	double Clock = 0, Worst = 0, SumSquared = 0, Total = 0, Expected = 0;
	const int Frames = 6000;
	for (int F = 0; F < Frames; ++F)
	{
		Clock += Frame;
		for (int Change = 0; Change < 3; ++Change)
		{
			Timers[static_cast<std::size_t>(R.Int(400))].SetInterval(Rates[R.Int(4)], Clock, Frame, static_cast<float>(R.Unit()));
		}
		double Share = 0, Done = 0;
		for (const UpdateTimer& Each : Timers)
		{
			Share += Each.Cost * Frame / Each.Interval;
		}
		Scheduler.Pick(Timers, Clock, Frame, 0);
		for (UpdateTimer& Each : Timers)
		{
			if (Each.Due)
			{
				Done += Each.Cost;
				Each.Ran(Clock, Clock);
			}
		}
		Worst = std::max(Worst, Done / Share);
		SumSquared += (Done / Share - 1) * (Done / Share - 1);
		Total += Done;
		Expected += Share;
	}
	const double Deviation = std::sqrt(SumSquared / Frames);
	std::printf("  work per frame: %.1f %% from its share on average, busiest frame %.2f times its share\n", 100 * Deviation, Worst);
	EXPECT(Worst < 1.1);
	EXPECT(Deviation < 0.02);
	EXPECT_NEAR(Total / Expected, 1, 0.01);
}

TEST(TimeStepsAddUpExactly)
{
	Random R(2);
	std::vector<UpdateTimer> Timers = StartTogether(60, R);
	std::vector<double> Sum(60);
	UpdateScheduler Scheduler;
	double Time = 0, Clock = 0;
	for (int F = 0; F < 20000; ++F)
	{
		const double Step = R.Chance(0.001) ? R.Range(0.5, 3) : R.Range(0.004, 0.05);
		Time += Step;
		Clock += std::min(Step, 0.1);
		if (R.Chance(0.2))
		{
			Timers[static_cast<std::size_t>(R.Int(60))].SetInterval(R.Chance(0.2) ? 0 : Rates[R.Int(4)], Clock, 0.027f, static_cast<float>(R.Unit()));
		}
		Scheduler.Pick(Timers, Clock, 0.027f, 0);
		for (std::size_t I = 0; I < Timers.size(); ++I)
		{
			if (Timers[I].Due && R.Chance(0.9))
			{
				const double Update = Timers[I].Ran(Time, Clock);
				EXPECT(Update > 0);
				Sum[I] += Update;
			}
		}
	}
	for (std::size_t I = 0; I < Timers.size(); ++I)
	{
		EXPECT_NEAR(Sum[I] + (Time - Timers[I].LastTime), Time, 1e-7);
	}
}

TEST(NobodyWaitsLongerThanPromised)
{
	struct History
	{
		float Slowest = 0;   // interval since the last update
		double ChangedAt = 0;
	};
	int Broken = 0;
	double Closest = 0;
	for (std::uint64_t Seed = 0; Seed < 8; ++Seed)
	{
		Random R(Seed);
		std::vector<UpdateTimer> Timers = StartTogether(150, R);
		std::vector<History> Histories(150);
		for (std::size_t I = 0; I < Timers.size(); ++I)
		{
			Histories[I].Slowest = Timers[I].Interval;
		}
		UpdateScheduler Scheduler;
		double Clock = 0;
		float Frame = 1 / 60.f, Usual = Frame;
		for (int F = 0; F < 8000; ++F)
		{
			if (R.Chance(0.01))
			{
				Frame = static_cast<float>(R.Range(0.008, 0.06));
			}
			Usual += 0.1f * (Frame - Usual);
			Clock += Frame;
			// Often everyone changes at once, which is when a naive scheduler falls behind.
			const bool bAll = R.Chance(0.01);
			const float Rate = Rates[R.Int(4)];
			for (std::size_t I = 0; I < Timers.size(); ++I)
			{
				if (bAll || R.Chance(0.01))
				{
					Timers[I].SetInterval(bAll ? Rate : Rates[R.Int(4)], Clock, Usual, static_cast<float>(R.Unit()));
					Histories[I].Slowest = std::max(Histories[I].Slowest, Timers[I].Interval);
					Histories[I].ChangedAt = Clock;
				}
			}
			Scheduler.Pick(Timers, Clock, Usual, 0);
			for (std::size_t I = 0; I < Timers.size(); ++I)
			{
				UpdateTimer& Each = Timers[I];
				if (Each.Must || (Each.Due && R.Chance(0.7))) // the host may leave out what is optional
				{
					Closest = std::max(Closest, (Clock - Each.LastClock) / Each.Interval);
					Each.Ran(Clock, Clock);
					Histories[I].Slowest = Each.Interval;
				}
				const double Waited = Clock - Each.LastClock;
				const double Promised = UpdateScheduler::LongestWait(Each.Interval);
				const bool bSettled = Clock - Histories[I].ChangedAt > Promised;
				Broken += Waited > UpdateScheduler::LongestWait(Histories[I].Slowest) + 2 * Frame;
				Broken += bSettled && Waited > Promised + 2 * Frame;
			}
		}
	}
	EXPECT_EQ(Broken, 0);
	EXPECT(Closest > 1); // the limits were really put to the test
}

TEST(ChangingRateTogetherCausesNoBurst)
{
	const float Frame = 1 / 60.f;
	const float Changes[][2] = {{0.4f, 0.1f}, {0.1f, 0.4f}, {0, 0.4f}, {1 / 60.f, 0.15f}, {1 / 30.f, 0.4f}, {0.4f, 1 / 30.f}};
	for (const auto& Change : Changes)
	{
		Random R(3);
		std::vector<UpdateTimer> Timers(300);
		UpdateScheduler Scheduler;
		double Clock = 0, Worst = 0;
		for (UpdateTimer& Each : Timers)
		{
			Each.Active = true;
			Each.Cost = 1;
			Each.SetInterval(Change[0], 0, Frame, static_cast<float>(R.Unit()));
		}
		int Late = 0;
		for (int F = 0; F < 240; ++F)
		{
			Clock += Frame;
			for (std::size_t I = 0; I < Timers.size(); ++I)
			{
				// Half of them change together, the others keep a rate of their own.
				if (F == 60 && I % 2 == 0)
				{
					Timers[I].SetInterval(Change[1], Clock, Frame, static_cast<float>(R.Unit()));
				}
			}
			Scheduler.Pick(Timers, Clock, Frame, 0);
			double Share = 0, Done = 0;
			for (UpdateTimer& Each : Timers)
			{
				Share += std::min(1.f, Frame / std::max(Each.Interval, Frame));
				Done += Each.Due;
				Late += Each.Must;
				if (Each.Due)
				{
					Each.Ran(Clock, Clock);
				}
			}
			Worst = F >= 60 ? std::max(Worst, Done / Share) : Worst;
		}
		EXPECT(Worst < 1.05);
		EXPECT_EQ(Late, 0);
	}
}
