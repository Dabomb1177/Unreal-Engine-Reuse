#include "Core/Allocator.h"
#include "Random.h"
#include "coretest.h"

#include <algorithm>
#include <limits>

using namespace reuse::crowdbudget;

namespace
{
struct Problem
{
	std::vector<Candidate> Characters;
	std::vector<float> Cost;
	std::vector<float> Quality;
	double Budget = 0;
};

/** Costs in any order, so that some levels are useless; quality always falls. */
Problem MakeProblem(Random& R, int Characters)
{
	Problem P;
	const int Levels = 2 + R.Int(MaxLevels - 1);
	float Quality = 1;
	for (int L = 0; L < Levels; ++L)
	{
		P.Cost.push_back(static_cast<float>(R.Scale(0.02, 1)));
		P.Quality.push_back(Quality);
		Quality *= static_cast<float>(R.Range(0.3, 0.99));
	}
	if (R.Chance(0.7))
	{
		std::sort(P.Cost.rbegin(), P.Cost.rend());
	}
	double Least = 0, Most = 0;
	for (int I = 0; I < Characters; ++I)
	{
		Candidate Each;
		Each.Value = static_cast<float>(R.Scale(0.01, 1));
		Each.Weight = R.Chance(0.2) ? static_cast<float>(R.Scale(0.3, 4)) : 1;
		Each.Worst = static_cast<std::uint8_t>(R.Chance(0.2) ? R.Int(Levels) : Levels - 1);
		Each.Best = static_cast<std::uint8_t>(R.Chance(0.2) ? R.Int(Levels) : 0);
		Each.Current = static_cast<std::uint8_t>(R.Int(Levels));
		P.Characters.push_back(Each);
		Least += Each.Weight * *std::min_element(P.Cost.begin(), P.Cost.end());
		Most += Each.Weight * *std::max_element(P.Cost.begin(), P.Cost.end());
	}
	P.Budget = R.Range(Least, Most);
	return P;
}

double ValueOf(const Problem& P)
{
	double Sum = 0;
	for (const Candidate& Each : P.Characters)
	{
		Sum += double(Each.Value) * P.Quality[Each.Chosen];
	}
	return Sum;
}

double CostOf(const Problem& P)
{
	double Sum = 0;
	for (const Candidate& Each : P.Characters)
	{
		Sum += double(Each.Weight) * P.Cost[Each.Chosen];
	}
	return Sum;
}

/** The best value possible: keeps every combination that no other beats in both cost and value. */
double ExactValue(const Problem& P)
{
	struct Mix { double Cost, Value; };
	std::vector<Mix> Mixes{{0, 0}}, Next;
	for (const Candidate& Each : P.Characters)
	{
		Next.clear();
		for (const Mix& M : Mixes)
		{
			for (int L = std::min(Each.Best, Each.Worst); L <= Each.Worst; ++L)
			{
				Next.push_back({M.Cost + double(Each.Weight) * P.Cost[L], M.Value + double(Each.Value) * P.Quality[L]});
			}
		}
		std::sort(Next.begin(), Next.end(), [](const Mix& A, const Mix& B) {
			return A.Cost != B.Cost ? A.Cost < B.Cost : A.Value > B.Value;
		});
		Mixes.clear();
		for (const Mix& M : Next)
		{
			if (M.Cost <= P.Budget && (Mixes.empty() || M.Value > Mixes.back().Value))
			{
				Mixes.push_back(M);
			}
		}
	}
	return Mixes.empty() ? -1 : Mixes.back().Value;
}
}

TEST(ExpensiveStepsDoNotLeaveTheBudgetToTheUnimportant)
{
	// The best step of the important one, straight to level 0, costs a little more than there is.
	const float Cost[] = {0.404f, 0.306f, 0.123f, 0.023f};
	const float Quality[] = {1, 0.515f, 0.161f, 0.053f};
	for (const bool bImportantFirst : {true, false})
	{
		Candidate Both[2];
		Candidate& Important = Both[bImportantFirst ? 0 : 1];
		Candidate& Other = Both[bImportantFirst ? 1 : 0];
		Important.Value = 0.666f;
		Other.Value = 0.015f;
		Other.Best = 1;
		Important.Worst = Other.Worst = Important.Current = Other.Current = 3;
		Allocator Solver;
		const Allocation Result = Solver.Solve(Both, Cost, Quality, 0.381);
		EXPECT_EQ(int(Important.Chosen), 1);
		EXPECT_EQ(int(Other.Chosen), 3);
		EXPECT_NEAR(Result.Cost, 0.329, 1e-6);
	}
}

TEST(AllocationIsCloseToTheExactBest)
{
	for (const int Characters : {4, 8, 16})
	{
		Random R(static_cast<std::uint64_t>(Characters));
		Allocator Solver;
		double SumGap = 0, WorstGap = 0;
		int Solved = 0;
		for (int Round = 0; Round < 250; ++Round)
		{
			Problem P = MakeProblem(R, Characters);
			const Allocation Result = Solver.Solve(P.Characters, P.Cost, P.Quality, P.Budget);
			const double Best = ExactValue(P);
			if (Best < 0 || Result.Overcommitted)
			{
				// Only bounds that cannot be met within the budget may lead here.
				EXPECT(Result.Overcommitted);
				continue;
			}
			EXPECT_NEAR(Result.Cost, CostOf(P), 1e-4 * P.Budget);
			EXPECT(CostOf(P) <= P.Budget * (1 + 1e-6));
			const double Gap = (Best - ValueOf(P)) / Best;
			EXPECT(Gap > -1e-6);
			const double LargestValue = std::max_element(P.Characters.begin(), P.Characters.end(),
				[](const Candidate& A, const Candidate& B) { return A.Value < B.Value; })->Value;
			EXPECT(Best - ValueOf(P) <= LargestValue); // less than one upgrade of one character
			SumGap += Gap;
			WorstGap = std::max(WorstGap, Gap);
			++Solved;
		}
		std::printf("  %2d characters, %d problems: value below the exact best by %.2f %% on average, %.1f %% at worst\n",
			Characters, Solved, 100 * SumGap / Solved, 100 * WorstGap);
		EXPECT(Solved > 150);
		EXPECT(SumGap / Solved < 0.002);
		EXPECT(WorstGap < 0.35);
	}
}
