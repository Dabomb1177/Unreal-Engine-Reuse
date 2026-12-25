#include "Core/WaySearch.h"

#include <algorithm>

namespace reuse::antistuck
{
namespace
{
/** The search gives up after this many world queries. */
constexpr int MostQueries = 8000;
}

WaySearch::WaySearch(Prober& Probe, double Reach, std::vector<Vec> InAhead, double InSpacing, int InFirstGoal)
	: Origin(Probe.Who.Feet), Heading(Probe.Who.Heading), Radius(Probe.Who.Size.Radius), Spacing(1.25 * Radius),
	PathSpacing(InSpacing), Half(std::clamp(static_cast<int>(0.75 * Reach / Spacing), 2, 32)), Side(2 * Half + 1),
	PathBase(Side * Side), NumPath(static_cast<int>(InAhead.size())), FirstGoal(std::min(InFirstGoal, NumPath - 1)),
	Ahead(std::move(InAhead)), Usable(Ahead.size()), Nodes(static_cast<std::size_t>(PathBase + NumPath))
{
	Limit = Reach;
}

void WaySearch::Shift(const Vec& By)
{
	Origin = Origin + By;
	for (Vec& P : Ahead) { P = P + By; }
	for (Node& N : Nodes) { N.P = N.P + By; }
}

Vec WaySearch::Spot(int Index) const
{
	return Nodes[static_cast<std::size_t>(Index)].bPlaced ? Nodes[static_cast<std::size_t>(Index)].P : Index >= PathBase ? Ahead[static_cast<std::size_t>(Index - PathBase)]
		: Origin + Heading * ((Index / Side - Half) * Spacing) + Heading.Side() * ((Index % Side - Half) * Spacing);
}

bool WaySearch::Place(Prober& Probe, int Index, double Z)
{
	Node& N = Nodes[static_cast<std::size_t>(Index)];
	Vec P = Spot(Index);
	if (!N.bPlaced && Index < PathBase)
	{
		P.Z = Z;
		if (!Probe.Settle(P, 0.25 * Spacing))
		{
			N.bDone = true; // Solid here.
			return false;
		}
	}
	N.P = P;
	N.bPlaced = true;
	return true;
}

double WaySearch::LeftOver(int PathIndex) const
{
	// Slightly cheaper than walking, so that it hands back control early.
	return 0.95 * (NumPath - 1 - PathIndex) * PathSpacing;
}

double WaySearch::Estimate(const Vec& P) const
{
	double Best = 1e18;
	for (int I = FirstGoal; I < NumPath; ++I)
	{
		if (Usable[static_cast<std::size_t>(I)])
		{
			Best = std::min(Best, (Ahead[static_cast<std::size_t>(I)] - P).Length2() + LeftOver(I));
		}
	}
	return Best;
}

void WaySearch::Push(int From, int To)
{
	if (Nodes[static_cast<std::size_t>(To)].bDone)
	{
		return;
	}
	const Node& N = Nodes[static_cast<std::size_t>(From)];
	const Vec P = Spot(To);
	const double Cost = N.Cost + (P - N.P).Length2();
	const double Sum = Cost + Estimate(P);
	if (Sum <= Limit)
	{
		Open.push_back({Sum, Cost, To, From});
		std::push_heap(Open.begin(), Open.end());
	}
}

void WaySearch::Expand(int Index)
{
	if (Index < PathBase)
	{
		const int Row = Index / Side, Column = Index % Side;
		for (int R = std::max(0, Row - 1); R <= std::min(Side - 1, Row + 1); ++R)
		{
			for (int C = std::max(0, Column - 1); C <= std::min(Side - 1, Column + 1); ++C)
			{
				Push(Index, R * Side + C);
			}
		}
	}
	const Vec P = Nodes[static_cast<std::size_t>(Index)].P;
	for (int I = 0; I < NumPath; ++I)
	{
		if (Usable[static_cast<std::size_t>(I)] && (Ahead[static_cast<std::size_t>(I)] - P).Length2() < 2 * Spacing)
		{
			Push(Index, PathBase + I);
		}
	}
}

WaySearch::Outcome WaySearch::Advance(Prober& Probe, int Budget, std::vector<Vec>& Way)
{
	const int Before = Probe.Sweeps;
	const auto Spent = [&] { return Probe.Sweeps - Before; };
	for (; Fitted < NumPath && Spent() < Budget; ++Fitted)
	{
		const std::size_t I = static_cast<std::size_t>(Fitted);
		const Vec Along = (Ahead[I] - (Fitted > 0 ? Ahead[I - 1] : Origin)).Unit2();
		Usable[I] = Probe.Fit(Ahead[I], (Along.Length2() > 0 ? Along : Heading).Side());
		if (Fitted + 1 == NumPath)
		{
			const int Start = Half * Side + Half;
			Limit += Estimate(Origin);
			Nodes[static_cast<std::size_t>(Start)].P = Origin;
			Nodes[static_cast<std::size_t>(Start)].bPlaced = Nodes[static_cast<std::size_t>(Start)].bDone = true;
			Expand(Start);
		}
	}
	while (Fitted == NumPath && Spent() < Budget && Reached < 0)
	{
		if (Open.empty())
		{
			return Outcome::None;
		}
		std::pop_heap(Open.begin(), Open.end());
		const Entry E = Open.back();
		Open.pop_back();
		Node& N = Nodes[static_cast<std::size_t>(E.To)];
		const Vec Previous = Nodes[static_cast<std::size_t>(E.From)].P;
		if (N.bDone || !Place(Probe, E.To, Previous.Z))
		{
			continue;
		}
		const Vec Wanted = N.P;
		Vec End;
		if (!Probe.Walk(Previous, Wanted, End)
			|| (E.To >= PathBase && std::fabs(End.Z - Wanted.Z) > Probe.Who.Size.StepHeight))
		{
			continue;
		}
		N = {End, E.Cost, E.From, true, true};
		const int I = E.To - PathBase;
		if (I >= FirstGoal && (I + 1 >= NumPath || !Usable[static_cast<std::size_t>(I + 1)]
			|| Probe.Walk(End, Ahead[static_cast<std::size_t>(I + 1)], End)))
		{
			Reached = E.To; // From here the path itself is good again.
		}
		else
		{
			Expand(E.To);
		}
	}
	Total += Spent();
	if (Reached >= 0)
	{
		Trace(Probe, Way);
		return Way.empty() ? Outcome::None : Outcome::Found;
	}
	return Total > MostQueries ? Outcome::None : Outcome::Working;
}

void WaySearch::Trace(Prober& Probe, std::vector<Vec>& Way)
{
	std::vector<Vec> All;
	for (int I = Reached; I >= 0; I = Nodes[static_cast<std::size_t>(I)].Parent)
	{
		All.push_back(Nodes[static_cast<std::size_t>(I)].P);
	}
	std::reverse(All.begin(), All.end());
	Way.clear();
	for (std::size_t I = 0; I + 1 < All.size();)
	{
		std::size_t Next = std::min(All.size() - 1, I + 12);
		Vec Unused;
		while (Next > I + 1 && !Probe.Walk(All[I], All[Next], Unused))
		{
			--Next;
		}
		Way.push_back(All[Next]);
		I = Next;
	}
}
}
