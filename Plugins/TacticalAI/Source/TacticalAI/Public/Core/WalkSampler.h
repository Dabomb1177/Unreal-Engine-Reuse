#pragma once

#include "Core/TacticalMap.h"

namespace reuse::tacticalai
{
/** What the sampler asks about walkable ground, for example a navigation mesh. */
class GroundQuery
{
public:
	/** The walkable point closest to Near, at most Radius away on each horizontal axis and Height vertically. */
	virtual bool Project(const Vec3& Near, double Radius, double Height, Vec3& Found) = 0;
	/** Walking distance from A to B, or below zero when there is no way of about that length. */
	virtual double WalkDistance(const Vec3& A, const Vec3& B) = 0;

protected:
	~GroundQuery() = default;
};

struct SamplerSettings
{
	double Radius = 5000.0;   // ground farther than this from every seed is forgotten
	double MaxRise = 180.0;   // height difference between neighbours, enough for stairs and steep ramps
	int MaxNodes = 8000;
	double FloorGap = 80.0;   // surfaces in one column closer than this are the same floor
};

/**
 * Keeps a TacticalMap in step with walkable ground around moving seeds, a few queries at a time. It spreads from
 * the seeds like water, so it follows stairs and finds every floor, and it revisits what it knows, so doors that
 * open and floors that vanish show up without anyone reporting them.
 */
class WalkSampler
{
public:
	explicit WalkSampler(const SamplerSettings& InSettings = {});

	void SetSeeds(std::vector<Vec3> Positions) { Seeds = std::move(Positions); }
	/** Asks at most about Budget questions. */
	void Update(TacticalMap& Map, GroundQuery& Ground, int Budget);
	/** True while ground in reach of a seed has not been visited yet. */
	bool IsSpreading() const { return !Fresh.empty(); }

private:
	struct Mark { NodeId Id = NoId; std::uint64_t VisitedAt = 0; };

	NodeId PlaceNode(TacticalMap& Map, GroundQuery& Ground, int X, int Y, double Z);
	void Visit(TacticalMap& Map, GroundQuery& Ground, NodeId Id);
	void Connect(TacticalMap& Map, GroundQuery& Ground, NodeId A, NodeId B);
	bool IsWanted(const Vec3& Position) const;
	Mark& MarkOf(NodeId Id);

	SamplerSettings Settings;
	std::vector<Vec3> Seeds;
	std::deque<NodeId> Fresh;
	std::vector<Mark> Marks; // for each slot of the map
	std::uint64_t Visits = 0;
	int NextSlot = 0;
	int NextSeed = 0;
	int Asked = 0;
};
}
