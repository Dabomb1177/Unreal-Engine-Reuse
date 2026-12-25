#pragma once

#include "Core/Prober.h"

namespace reuse::antistuck
{
/**
 * Finds a way past an obstacle for the real body: A* over a small lattice and over the path ahead,
 * which is first moved aside to where the body fits. A step is only tested when the search reaches
 * it. The work is spread over several calls, so that no frame pays for all of it.
 */
class WaySearch
{
public:
	enum class Outcome : std::uint8_t { Working, Found, None };

	/** Reach is the longest extra walk that is acceptable. FirstGoal is the first path point to end at. */
	WaySearch(Prober& Probe, double Reach, std::vector<Vec> InAhead, double InSpacing, int InFirstGoal);
	Outcome Advance(Prober& Probe, int Budget, std::vector<Vec>& Way);

	/** The ground on which it searches has moved. */
	void Shift(const Vec& By);
	const Vec& Start() const { return Origin; }
	/** After success: how far along the path ahead the found way ends. */
	double Rejoined() const { return (Reached - PathBase + 1) * PathSpacing; }

private:
	struct Node
	{
		Vec P;
		double Cost = 0;
		int Parent = -1;
		bool bPlaced = false;
		bool bDone = false;
	};
	struct Entry
	{
		double Total, Cost;
		int To, From;
		bool operator<(const Entry& B) const { return Total != B.Total ? Total > B.Total : To > B.To; }
	};

	/** Where a node is, or where the lattice would have it. */
	Vec Spot(int Index) const;
	/** Move a node to where the body fits. */
	bool Place(Prober& Probe, int Index, double Z);
	double Estimate(const Vec& P) const;
	double LeftOver(int PathIndex) const;
	void Push(int From, int To);
	void Expand(int Index);
	void Trace(Prober& Probe, std::vector<Vec>& Way);

	Vec Origin, Heading;
	double Radius, Spacing, PathSpacing, Limit = 0;
	int Half, Side, PathBase, NumPath, FirstGoal;
	int Fitted = 0, Reached = -1, Total = 0;
	std::vector<Vec> Ahead;
	std::vector<bool> Usable;
	std::vector<Node> Nodes;
	std::vector<Entry> Open;
};
}
