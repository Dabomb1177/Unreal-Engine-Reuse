#include "Core/Allocator.h"

#include <algorithm>
#include <bit>

namespace reuse::crowdbudget
{
namespace
{
// A bucket is the exponent and the first bits of a float: buckets are in order and about 4 % wide.
constexpr int BucketShift = 19;
constexpr int BucketCount = 1 << 12;
constexpr std::uint32_t EnoughNearLimit = 64;
constexpr int MostExchanges = 32; // per call; only a handful of characters gains from them

int BucketOf(float Efficiency)
{
	return static_cast<int>(std::bit_cast<std::uint32_t>(Efficiency) >> BucketShift);
}
}

void Allocator::Ladder::Build(std::span<const float> Cost, std::span<const float> Quality, int Best, int Worst)
{
	int At = Best;
	for (int L = Best + 1; L <= Worst; ++L)
	{
		At = Cost[L] < Cost[At] ? L : At;
	}
	Level[0] = static_cast<std::uint8_t>(At);
	Count = 1;
	while (At > Best)
	{
		int Next = Best;
		float Rate = -1;
		for (int L = At - 1; L >= Best; --L)
		{
			const float Each = (Quality[L] - Quality[At]) / std::max(Cost[L] - Cost[At], 1e-9f);
			if (Each >= Rate)
			{
				Rate = Each;
				Next = L;
			}
		}
		StepCost[Count - 1] = std::max(Cost[Next] - Cost[At], 0.f);
		// Rounding must not make a later step look better than the one before it.
		StepRate[Count - 1] = Count > 1 ? std::min(Rate, StepRate[Count - 2]) : Rate;
		Level[Count++] = static_cast<std::uint8_t>(Next);
		At = Next;
	}
}

Allocation Allocator::Solve(std::span<Candidate> Characters, std::span<const float> FrameCost,
	std::span<const float> Quality, double Budget)
{
	const int Levels = static_cast<int>(FrameCost.size());
	for (int Best = 0; Best < Levels; ++Best)
	{
		for (int Worst = Best; Worst < Levels; ++Worst)
		{
			Ladders[Best][Worst].Build(FrameCost, Quality, Best, Worst);
		}
	}
	const auto EfficiencyOf = [](const Candidate& Each, const Ladder& On, int Step) {
		const bool bHas = On.Level[Step + 1] >= Each.Current;
		return Each.Value / Each.Weight * On.StepRate[Step] * (bHas ? Each.Keep : 1.f);
	};

	Allocation Result;
	BucketCost.resize(BucketCount);
	BucketSize.resize(BucketCount);
	Rung.assign(Characters.size(), 0);
	int Lowest = BucketCount;
	int Highest = -1;
	for (Candidate& Each : Characters)
	{
		Each.Value = static_cast<float>(Bounded(Each.Value, 1e-6, 1e6));
		Each.Weight = static_cast<float>(Bounded(Each.Weight, 1e-3, 1e3));
		Each.Keep = static_cast<float>(Bounded(Each.Keep, 1, 1e3));
		Each.Worst = static_cast<std::uint8_t>(std::min<int>(Each.Worst, Levels - 1));
		Each.Best = std::min(Each.Best, Each.Worst);
		const Ladder& On = LadderOf(Each);
		Result.Cost += double(Each.Weight) * FrameCost[On.Level[0]];
		for (int Step = 0; Step + 1 < On.Count; ++Step)
		{
			const int B = BucketOf(EfficiencyOf(Each, On, Step));
			BucketCost[B] += double(Each.Weight) * On.StepCost[Step];
			++BucketSize[B];
			Lowest = std::min(Lowest, B);
			Highest = std::max(Highest, B);
		}
	}
	Result.Overcommitted = Result.Cost > Budget;

	// Whole buckets fit down to the limit. The upgrades on both sides of it are looked at one by one.
	int Limit = Highest;
	double Spent = Result.Cost;
	while (Limit >= Lowest && Spent + BucketCost[Limit] <= Budget)
	{
		Spent += BucketCost[Limit--];
	}
	int First = Limit;
	int Last = Limit;
	for (std::uint32_t Found = 0; First < Highest && Found < EnoughNearLimit; Found += BucketSize[First])
	{
		++First;
	}
	for (std::uint32_t Found = 0; Last > Lowest && Found < EnoughNearLimit; Found += BucketSize[Last])
	{
		--Last;
	}
	if (Highest >= 0)
	{
		std::fill(BucketCost.begin() + Lowest, BucketCost.begin() + Highest + 1, 0.0);
		std::fill(BucketSize.begin() + Lowest, BucketSize.begin() + Highest + 1, 0u);
	}

	NearLimit.clear();
	for (std::size_t I = 0; I < Characters.size() && !Result.Overcommitted; ++I)
	{
		const Ladder& On = LadderOf(Characters[I]);
		for (int Step = 0; Step + 1 < On.Count; ++Step)
		{
			const float Efficiency = EfficiencyOf(Characters[I], On, Step);
			const float Extra = Characters[I].Weight * On.StepCost[Step];
			const int B = BucketOf(Efficiency);
			if (B < Last)
			{
				break;
			}
			if (B > First)
			{
				++Rung[I];
				Result.Cost += Extra;
			}
			else
			{
				NearLimit.push_back({Efficiency, Extra, Efficiency * Extra, static_cast<std::uint32_t>(I), static_cast<std::uint8_t>(Step), 0});
			}
		}
	}
	std::sort(NearLimit.begin(), NearLimit.end(), [](const Upgrade& A, const Upgrade& B) {
		return A.Efficiency != B.Efficiency ? A.Efficiency > B.Efficiency
			: A.Character != B.Character ? A.Character < B.Character : A.Step < B.Step;
	});
	for (std::size_t I = 0; I < Characters.size(); ++I)
	{
		Characters[I].Chosen = LadderOf(Characters[I]).Level[Rung[I]];
	}
	Taken.clear();
	int Exchanges = 0;
	for (Upgrade Next : NearLimit)
	{
		Candidate& Each = Characters[Next.Character];
		const int From = LadderOf(Each).Level[Next.Step];
		int To = LadderOf(Each).Level[Next.Step + 1];
		if (Each.Chosen != From)
		{
			continue; // the step before this one was not taken
		}
		// When the step is too expensive, a level in between comes before the upgrades of less important
		// characters.
		while (To < From && Result.Cost + Next.Cost > Budget
			&& (++Exchanges > MostExchanges || !MakeRoom(Next, Characters, Result.Cost, Budget)))
		{
			++To;
			Next.Cost = Each.Weight * (FrameCost[To] - FrameCost[From]);
			Next.Gain = Each.Value * (Quality[To] - Quality[From]) * (To >= Each.Current ? Each.Keep : 1.f);
		}
		if (To < From)
		{
			Next.Before = Each.Chosen;
			Each.Chosen = static_cast<std::uint8_t>(To);
			Result.Cost += Next.Cost;
			Taken.push_back(Next);
		}
	}
	return Result;
}

bool Allocator::MakeRoom(const Upgrade& For, std::span<Candidate> Characters, double& Cost, double Budget)
{
	// Upgrades of one character were taken in order, so from the back its last one comes first.
	double Freed = 0;
	double Lost = 0;
	std::size_t From = Taken.size();
	while (Cost - Freed + For.Cost > Budget && Lost < For.Gain && From > 0)
	{
		const Upgrade& Each = Taken[--From];
		if (Each.Character != For.Character)
		{
			Freed += Each.Cost;
			Lost += Each.Gain;
		}
	}
	if (Cost - Freed + For.Cost > Budget || Lost >= For.Gain)
	{
		return false;
	}
	Cost -= Freed;
	std::size_t Kept = From;
	for (std::size_t I = Taken.size(); I-- > From;)
	{
		if (Taken[I].Character != For.Character)
		{
			Characters[Taken[I].Character].Chosen = Taken[I].Before;
		}
	}
	for (std::size_t I = From; I < Taken.size(); ++I)
	{
		if (Taken[I].Character == For.Character)
		{
			Taken[Kept++] = Taken[I];
		}
	}
	Taken.resize(Kept);
	return true;
}
}
