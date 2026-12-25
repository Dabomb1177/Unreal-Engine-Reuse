#include "Core/Statistics.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace reuse::playtestbots
{
namespace
{
double LogChoose(double N, double K) { return std::lgamma(N + 1) - std::lgamma(K + 1) - std::lgamma(N - K + 1); }
}

double BinomialTail(int Hits, int Tries, double Chance)
{
	if (Hits <= 0) { return 1; }
	if (Hits > Tries || !(Chance > 0)) { return 0; }
	if (Chance >= 1) { return 1; }
	double Sum = 0;
	for (int K = Hits; K <= Tries; ++K)
	{
		const double Term = std::exp(LogChoose(Tries, K) + K * std::log(Chance) + (Tries - K) * std::log1p(-Chance));
		Sum += Term;
		if (K > Tries * Chance && Term < Sum * 1e-12) { break; }
	}
	return std::min(Sum, 1.0);
}

double PoissonTail(int Hits, double Expected)
{
	if (Hits <= 0) { return 1; }
	if (!(Expected > 0)) { return 0; }
	if (Expected > 1e9) { return 1; }
	const auto Exactly = [&](int K) { return std::exp(K * std::log(Expected) - Expected - std::lgamma(K + 1.0)); };
	double Sum = 0;
	if (Expected > Hits)
	{
		for (int K = 0; K < Hits; ++K) { Sum += Exactly(K); }
		return std::clamp(1 - Sum, 0.0, 1.0);
	}
	for (int K = Hits;; ++K)
	{
		const double Term = Exactly(K);
		Sum += Term;
		if (K > Expected && Term <= Sum * 1e-12) { break; }
	}
	return std::min(Sum, 1.0);
}

double VariedPoissonTail(int Hits, double Expected, double Variation)
{
	if (!(Variation > 1e-6)) { return PoissonTail(Hits, Expected); }
	if (Hits <= 0) { return 1; }
	if (!(Expected > 0)) { return 0; }
	const double Shape = 1 / Variation, Success = Shape / (Shape + Expected);
	double Below = 0; // Negative binomial.
	for (int K = 0; K < Hits; ++K)
	{
		Below += std::exp(std::lgamma(K + Shape) - std::lgamma(Shape) - std::lgamma(K + 1.0) + Shape * std::log(Success) + K * std::log1p(-Success));
	}
	return std::clamp(1 - Below, 1e-15, 1.0);
}

double FisherMore(int HitsA, int RunsA, int HitsB, int RunsB)
{
	const int Hits = HitsA + HitsB;
	double Sum = 0;
	for (int K = std::max(HitsB, 0); K <= std::min(Hits, RunsB); ++K)
	{
		if (Hits - K <= RunsA)
		{
			Sum += std::exp(LogChoose(RunsB, K) + LogChoose(RunsA, Hits - K) - LogChoose(RunsA + RunsB, Hits));
		}
	}
	return std::min(Sum, 1.0);
}

double RankedHigher(std::span<const double> A, std::span<const double> B)
{
	const int N = int(A.size()), M = int(B.size());
	if (N == 0 || M == 0)
	{
		return 1;
	}
	// Twice the number of pairs in which B is higher; a tie counts half.
	long Wins = 0;
	for (const double X : A)
	{
		for (const double Y : B)
		{
			Wins += Y > X ? 2 : Y == X ? 1 : 0;
		}
	}
	if (N * M > 400)
	{
		const double Mean = double(N) * M / 2, Deviation = std::sqrt(double(N) * M * (N + M + 1) / 12);
		return NormalTail((double(Wins) / 2 - 0.5 - Mean) / Deviation);
	}
	// Exact: count the orderings with U wins, building up one value at a time. Ties round against significance.
	const int U = int(Wins / 2);
	std::vector<std::vector<double>> Ways(std::size_t(M) + 1, std::vector<double>(std::size_t(N * M) + 1, 0.0));
	for (auto& Row : Ways) { Row[0] = 1; }
	for (int I = 1; I <= N; ++I)
	{
		for (int J = 1; J <= M; ++J)
		{
			// Ways[J] holds I-1 values of A so far: either the largest value is from B (I wins) or from A.
			for (int W = N * M; W >= 0; --W)
			{
				Ways[std::size_t(J)][std::size_t(W)] += W >= I ? Ways[std::size_t(J) - 1][std::size_t(W - I)] : 0;
			}
		}
	}
	const std::vector<double>& Final = Ways[std::size_t(M)];
	return std::accumulate(Final.begin() + U, Final.end(), 0.0) / std::accumulate(Final.begin(), Final.end(), 0.0);
}

double NormalTail(double Z) { return 0.5 * std::erfc(Z / 1.4142135623730951); }

void AdjustForMany(std::vector<double>& Chances)
{
	std::vector<std::size_t> Order(Chances.size());
	std::iota(Order.begin(), Order.end(), std::size_t(0));
	std::stable_sort(Order.begin(), Order.end(), [&](std::size_t A, std::size_t B) { return Chances[A] < Chances[B]; });
	double Highest = 0;
	for (std::size_t I = 0; I < Order.size(); ++I)
	{
		Highest = std::max(Highest, std::min(1.0, Chances[Order[I]] * double(Order.size() - I)));
		Chances[Order[I]] = Highest;
	}
}

double Median(std::vector<double> Values)
{
	if (Values.empty())
	{
		return 0;
	}
	const auto Middle = Values.begin() + std::ptrdiff_t(Values.size() / 2);
	std::nth_element(Values.begin(), Middle, Values.end());
	const double Upper = *Middle;
	return Values.size() % 2 ? Upper : (Upper + *std::max_element(Values.begin(), Middle)) / 2;
}
}
