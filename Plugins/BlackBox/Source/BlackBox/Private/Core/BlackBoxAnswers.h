#pragma once

#include "Core/BlackBoxScan.h"

namespace reuse::blackbox
{
/** Turns one question into JSON. Each function writes the part of the answer that belongs to its verb. */
class Answerer
{
public:
	Answerer(Recording& InFrom, const Query& InAsked) : From(InFrom), Scan(InFrom), Asked(InAsked) {}
	/** Empty when there is a reason not to answer. */
	std::string Run(Recording* Other);
	const Problem& Reason() const { return Scan.Error; }

private:
	// BlackBoxAnswers.cpp
	void Info();
	void Types();
	void Entities();
	void Events();
	void Stats();
	void Trace();
	void WriteCauses(const FoundEvent& Of);
	void NoteLost(const Plan& Of);

	// BlackBoxExplain.cpp
	void Explain(const FoundEvent& Of);
	void Why();

	// BlackBoxPatterns.cpp
	void Outliers();
	void Changes();
	void Compare(Recording* Other);

	/** From when on the recording has events of this type, if there were any. */
	TimeUs CoveredFrom(const Recording& In, std::string_view TypeName) const;
	std::size_t Limit(std::size_t Default) const { return Asked.Events.Limit.value_or(Default); }

	Recording& From;
	Scanner Scan;
	const Query& Asked;
	Json Out;
	std::vector<std::string> Warnings;
};

std::string_view KindName(Kind K);
/** The smallest value that at least Percent of the total weight does not exceed. Sorts the samples. */
double Percentile(std::vector<std::pair<double, double>>& ValuesAndWeights, double Percent);
}
