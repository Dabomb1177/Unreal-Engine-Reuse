#pragma once

#include <span>
#include <vector>

/** Exact tests where samples are few, so that a handful of runs never proves more than it can. */
namespace reuse::playtestbots
{
/** Chance of at least Hits successes in Tries independent tries. */
double BinomialTail(int Hits, int Tries, double Chance);
/** Chance of at least Hits events when Expected are expected. */
double PoissonTail(int Hits, double Expected);
/** The same when the expectation itself varies from place to place by a factor whose variance is Variation. */
double VariedPoissonTail(int Hits, double Expected, double Variation);
/** Fisher's exact test: chance that group B has at least this many hits if both groups are alike. */
double FisherMore(int HitsA, int RunsA, int HitsB, int RunsB);
/** Mann-Whitney: chance that the values of B rank this high or higher if both groups are alike. */
double RankedHigher(std::span<const double> A, std::span<const double> B);
/** Chance that a normally distributed value lies above Z. */
double NormalTail(double Z);
/** Adjusts chances for having tested many things at once (Holm), in place. */
void AdjustForMany(std::vector<double>& Chances);
/** Middle value; 0 for an empty list. */
double Median(std::vector<double> Values);
}
