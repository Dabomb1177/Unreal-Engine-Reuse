#pragma once

#include "Core/MapSamples.h"

namespace reuse::mapdoctor
{
class Groups
{
public:
	explicit Groups(std::int32_t Count) : Parent(static_cast<std::size_t>(Count))
	{
		for (std::int32_t I = 0; I < Count; ++I)
		{
			Parent[static_cast<std::size_t>(I)] = I;
		}
	}
	std::int32_t Find(std::int32_t I)
	{
		while (Parent[static_cast<std::size_t>(I)] != I)
		{
			auto& Up = Parent[static_cast<std::size_t>(I)];
			Up = Parent[static_cast<std::size_t>(Up)];
			I = Up;
		}
		return I;
	}
	/** Returns whether they were apart. The lower index stays the root, so results are repeatable. */
	bool Join(std::int32_t A, std::int32_t B)
	{
		A = Find(A);
		B = Find(B);
		Parent[static_cast<std::size_t>(std::max(A, B))] = std::min(A, B);
		return A != B;
	}

private:
	std::vector<std::int32_t> Parent;
};

/** Distances from a set of seeds over the samples. Can be reused; a search only pays for what it visits. */
class Search
{
public:
	explicit Search(const MapSamples& InMap) : Map(InMap), Marks(static_cast<std::size_t>(InMap.Num())) {}

	enum class Jumps { None, Forward, Backward };

	/** MayUse(From, Link) decides which links are followed. Stop(Index) ends the search when it returns true. */
	template <class M, class S>
	void Run(const std::vector<std::int32_t>& Seeds, std::int32_t Limit, Jumps How, M MayUse, S Stop);

	bool Reached(std::int32_t I) const { return At(I).Run == Current; }
	std::int32_t Cost(std::int32_t I) const { return At(I).Cost; }
	/** The seed this was reached from, and the previous sample on the way, itself at a seed. */
	std::int32_t Source(std::int32_t I) const { return At(I).Source; }
	std::int32_t Previous(std::int32_t I) const { return At(I).Previous; }
	/** Everything reached, nearest first. */
	const std::vector<std::int32_t>& Order() const { return Visited; }

private:
	struct Mark
	{
		std::int32_t Run = 0, Cost = 0, Source = -1, Previous = -1;
		bool bDone = false;
	};
	const Mark& At(std::int32_t I) const { return Marks[static_cast<std::size_t>(I)]; }

	const MapSamples& Map;
	std::vector<Mark> Marks;
	std::vector<std::int32_t> Visited;
	/** One list per cost, used in a circle: no step costs more than the longest jump. */
	std::vector<std::vector<std::int32_t>> Buckets = std::vector<std::vector<std::int32_t>>(1001);
	std::int32_t Current = 0;
};

template <class M, class S>
void Search::Run(const std::vector<std::int32_t>& Seeds, std::int32_t Limit, Jumps How, M MayUse, S Stop)
{
	++Current;
	Visited.clear();
	std::size_t Waiting = 0;
	const auto Offer = [&](std::int32_t To, std::int32_t Cost, std::int32_t Source, std::int32_t Previous) {
		Mark& One = Marks[static_cast<std::size_t>(To)];
		if (Cost > Limit || (One.Run == Current && One.Cost <= Cost))
		{
			return;
		}
		One = {Current, Cost, Source, Previous, false};
		Buckets[static_cast<std::size_t>(Cost) % Buckets.size()].push_back(To);
		++Waiting;
	};
	for (const std::int32_t Seed : Seeds)
	{
		Offer(Seed, 0, Seed, Seed);
	}
	bool bStopped = false;
	for (std::int32_t Cost = 0; Waiting > 0; ++Cost)
	{
		std::vector<std::int32_t>& Bucket = Buckets[static_cast<std::size_t>(Cost) % Buckets.size()];
		for (std::size_t N = 0; N < Bucket.size(); ++N)
		{
			const std::int32_t I = Bucket[N];
			Mark& Here = Marks[static_cast<std::size_t>(I)];
			if (Here.bDone || Here.Cost != Cost || bStopped)
			{
				continue;
			}
			Here.bDone = true;
			Visited.push_back(I);
			if (Stop(I))
			{
				bStopped = true;
				continue;
			}
			const std::int32_t Source = Here.Source;
			for (const Link* L = Map.LinksBegin(I); L != Map.LinksEnd(I); ++L)
			{
				if (MayUse(I, *L))
				{
					Offer(L->To, Cost + (L->Has(LinkDiagonal) ? CostDiagonal : CostStraight), Source, I);
				}
			}
			if (How != Jumps::None && Map[I].bHasJump)
			{
				const bool bForward = How == Jumps::Forward;
				const std::vector<Jump>& All = bForward ? Map.JumpsFrom : Map.JumpsTo;
				auto One = std::lower_bound(All.begin(), All.end(), I, [bForward](const Jump& J, std::int32_t Index) {
					return (bForward ? J.From : J.To) < Index;
				});
				for (; One != All.end() && (bForward ? One->From : One->To) == I; ++One)
				{
					Offer(bForward ? One->To : One->From, Cost + One->Cost, Source, I);
				}
			}
		}
		Waiting -= Bucket.size();
		Bucket.clear();
	}
}

/** Two parts of the map that one view of the floor joins and another keeps apart. */
struct Crossing
{
	struct Meeting
	{
		std::int32_t U, V; // well-known ground on either side
		std::int32_t A, B; // where the two sides meet
		std::int32_t Cost;
	};
	std::vector<Meeting> Meetings;
	/** The meeting nearest to the middle, and the way across from its U to its V. */
	Meeting Middle{};
	std::vector<std::int32_t> Path;
};
}
