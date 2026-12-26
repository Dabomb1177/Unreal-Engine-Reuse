#pragma once

#include "Core/TacticalTypes.h"

#include <algorithm>
#include <array>
#include <deque>
#include <span>
#include <unordered_map>

namespace reuse::tacticalai
{
struct MapSettings
{
	double Spacing = 150.0;      // usual distance between neighbouring nodes
	double EyeHeight = 150.0;
	double CrouchHeight = 70.0;  // the highest point of a character who ducks
	double CoverReach = 130.0;   // a wall within this distance is cover
	double ChokeRadius = 900.0;  // how much of the surroundings a passage must divide to be a choke point
	double SightRange = 4000.0;
};

struct MapLink
{
	std::int32_t Slot = NoId;
	double Length = Infinite; // infinite where the link can only be walked the other way
};

struct MapNode
{
	Vec3 Position;
	std::array<MapLink, 10> Links;
	std::uint8_t LinkCount = 0;
	std::uint8_t LowCover = 0;  // one bit for each 45 degree sector: protects a character who ducks
	std::uint8_t HighCover = 0; // protects a standing character
	bool bCoverPending = false;
	bool bChokePending = false;
	bool bVantagePending = false;
	float Choke = 0.0f;   // 0 to 1: how much of the surroundings is cut off when this passage is held
	float Vantage = 0.0f; // 0 to 1: how much of the surroundings can be watched from here
	std::int32_t NextInColumn = NoId;
};

enum class Stance : std::uint8_t { Stand, Crouch };
enum class Seen : std::uint8_t { Unknown, Hidden, Visible };

struct Threat
{
	NodeId Node = NoId;
	Vec3 Position; // feet
	double Weight = 1.0;
};

/** A place to go to and how to get there. */
struct Place
{
	NodeId Node = NoId;
	NodeId Peek = NoId; // where to step to shoot; the same node when standing up is enough
	std::vector<NodeId> Route; // from the start to Node
	double Score = Infinite;
	double Travel = 0.0;       // route length in cm
	double Exposed = 0.0;      // the part of it a threat can see
	int LastHidden = -1;       // index in Route of the last node before the route comes into view for good
	int Guesses = 0;           // sight lines that were estimated because the trace budget ran out

	bool IsFound() const { return Node != NoId; }
};

/** Places from which a squad can bring all its guns to bear on one spot at the same time. */
struct Ambush
{
	NodeId Zone = NoId;
	std::vector<NodeId> Posts; // out of sight of the zone; best first
	double Score = 0.0;
	int Guesses = 0;
};

/** Limits for a search over places. */
struct PlaceQuery
{
	NodeId From = NoId;
	std::span<const Threat> Threats;   // the first is the one to fight
	std::span<const NodeId> Taken;     // places other agents have reserved
	double MinRange = 0.0;
	double BestRange = 1200.0;
	double MaxRange = 3000.0;
	double MaxTravel = 3000.0;
	double ExposureWeight = 2.0; // 2 means that walking 1 m in view is as bad as 3 m out of view
	Vec3 Rally;                  // where the others are
	double Cohesion = 0.0;       // what each cm away from them beyond a few metres costs
	double Spread = 0.0;         // how far the farthest of them has to come first
};

/**
 * Reads tactics out of a walkable graph: cover and its directions, choke points, vantage points and routes that
 * stay out of sight. The caller supplies the graph and answers line of sight. Changes are re-read piece by piece.
 */
class TacticalMap
{
public:
	explicit TacticalMap(const MapSettings& InSettings = {});

	/** Returns NoId for unusable positions or when the map is full. */
	NodeId AddNode(const Vec3& Position);
	bool RemoveNode(NodeId Id);
	/** Lengths below zero or infinite close that direction. Returns false when nothing could be linked. */
	bool Link(NodeId A, NodeId B, double LengthAB, double LengthBA);
	bool Unlink(NodeId A, NodeId B);
	bool IsLinked(NodeId A, NodeId B) const;

	const MapNode* Find(NodeId Id) const { return Nodes.Get(Id); }
	const Pool<MapNode>& All() const { return Nodes; }
	const MapSettings& GetSettings() const { return Settings; }
	NodeId Nearest(const Vec3& Position, double MaxDistance) const;
	/** The node in one grid column whose height is closest to Z, within Tolerance. */
	NodeId InColumn(int X, int Y, double Z, double Tolerance) const;
	int ColumnOf(double Coordinate) const { return int(std::lround(Coordinate / Settings.Spacing)); }

	/** Something that blocks sight moved here: a door, a wall, a barricade. Without this it is noticed after a while,
	 * with it within a few updates. */
	void MarkChanged(const Vec3& Center, double Radius);
	/** Reads some of what is new or changed. Call it regularly. */
	void Update(Tracer& Trace, int MaxNodes);
	/** Nodes visited by all searches so far, which is where the time goes. */
	std::int64_t NodesWalked() const { return Visits; }
	int Pending() const { return int(Changes.size() + CoverWork.size() + ChokeWork.size() + VantageWork.size()); }

	/** 0 to 1: how well obstacles right next to the node shield it from something at Position. */
	double CoverFrom(const MapNode& Node, const Vec3& Position) const;
	/** The strongest choke points within Radius, best first. */
	std::vector<NodeId> ChokePoints(const Vec3& Center, double Radius, int MaxCount) const;
	/** Whether someone standing at From sees To. Remembers answers; Unknown when there is no trace budget left. */
	Seen Sees(NodeId From, NodeId To, Stance Target, Tracer& Trace);

	/** Cover against the threats from which the first threat can still be shot at. */
	Place FindCover(const PlaceQuery& Query, Tracer& Trace);
	/** Any place that sees the first threat within range. */
	Place FindAttack(const PlaceQuery& Query, Tracer& Trace);
	/**
	 * A place that sees the first threat from well to the side of Axis (the direction from the threat to where it
	 * expects us), reached out of sight. Side 1 is clockwise seen from above, -1 is counter-clockwise, 0 is either.
	 */
	Place FindFlank(const PlaceQuery& Query, const Vec3& Axis, int Side, Tracer& Trace);
	/** Away from all threats and out of their sight. */
	Place FindRetreat(const PlaceQuery& Query, Tracer& Trace);
	/** Overlooks the first threat, or simply a lot of ground when there is none. */
	Place FindVantage(const PlaceQuery& Query, Tracer& Trace);
	/** Around the first threat at BestRange, spread away from the places others have taken. */
	Place FindRing(const PlaceQuery& Query, Tracer& Trace);
	Place FindRoute(const PlaceQuery& Query, NodeId To, Tracer& Trace);
	/** Where to wait with Count guns for the first threat on its way to Query.From. */
	Ambush FindAmbush(const PlaceQuery& Query, int Count, Tracer& Trace);
	/** The node to step to in order to see Threat from cover at Node; NoId when there is none. */
	NodeId PeekFrom(NodeId Node, NodeId Threat, Tracer& Trace, int& Guesses);

	/** Visits nodes in order of walking distance. Cost(slot, link) must be at least zero; Visit(slot, cost) stops by returning true. */
	template <class CostFn, class VisitFn>
	void Flood(NodeId Start, double MaxCost, CostFn&& Cost, VisitFn&& Visit) const
	{
		if (!Nodes.Get(Start))
		{
			return;
		}
		Costs.Begin(Nodes.Slots());
		Heap.clear();
		Costs.Set(Pool<MapNode>::SlotOf(Start), {0.0, NoId});
		Heap.push_back({0.0, Pool<MapNode>::SlotOf(Start)});
		const auto Later = [](const HeapItem& A, const HeapItem& B)
		{ return A.Cost != B.Cost ? A.Cost > B.Cost : A.Slot > B.Slot; };
		while (!Heap.empty())
		{
			std::pop_heap(Heap.begin(), Heap.end(), Later);
			const HeapItem Item = Heap.back();
			Heap.pop_back();
			if (Item.Cost > Costs[Item.Slot].Cost)
			{
				continue; // a cheaper way was found after this was queued
			}
			++Visits;
			if (Visit(Item.Slot, Item.Cost))
			{
				return;
			}
			const MapNode& Node = *Nodes.At(Item.Slot);
			for (int I = 0; I < Node.LinkCount; ++I)
			{
				const double Next = Item.Cost + Cost(Item.Slot, Node.Links[I]);
				const int To = Node.Links[I].Slot;
				if (Next <= MaxCost && (!Costs.Has(To) || Next < Costs[To].Cost))
				{
					Costs.Set(To, {Next, Item.Slot});
					Heap.push_back({Next, To});
					std::push_heap(Heap.begin(), Heap.end(), Later);
				}
			}
		}
	}

private:
	struct Reached { double Cost; std::int32_t From; };
	struct HeapItem { double Cost; std::int32_t Slot; };
	struct SightEntry { std::uint64_t Key = 0; std::uint8_t Answer = 0; };
	struct Change { Vec3 Center; double Reach; std::size_t Checked; };

	template <class ScoreFn>
	Place FindPlace(const PlaceQuery& Query, Tracer& Trace, ScoreFn&& Score);
	/** Like Sees, but guesses from nearby cover when the answer is not known yet. */
	bool Shows(NodeId From, NodeId To, Stance Target, Tracer& Trace, int& Guesses);
	/** How much of someone who fights from a node the threats get to see: a third over low cover, everything elsewhere. */
	double Risk(NodeId Where, std::span<const Threat> Threats, Tracer& Trace, int& Guesses);
	void ForgetChanged();
	void ReadCover(MapNode& Node, Tracer& Trace);
	void ReadChoke(NodeId Id);
	void ReadVantage(NodeId Id, Tracer& Trace);
	void QueueCover(int Slot);
	void QueueChokesAround(const Vec3& Position);
	template <class Fn> void ForEachWithin(const Vec3& Center, double Radius, Fn&& Do) const;
	static std::int64_t ColumnKey(int X, int Y) { return (std::int64_t(X) << 32) ^ std::int64_t(std::uint32_t(Y)); }
	bool IsNearTaken(const PlaceQuery& Query, const Vec3& Position) const;
	static double Straying(const PlaceQuery& Query, const Vec3& Position);

	MapSettings Settings;
	Pool<MapNode> Nodes;
	std::unordered_map<std::int64_t, std::int32_t> Columns; // the first node of each grid column
	std::deque<NodeId> CoverWork;
	std::deque<NodeId> ChokeWork;
	int ChokesSettled = 0; // nodes not in ChokeWork
	std::deque<NodeId> VantageWork;
	std::vector<SightEntry> Sights;
	std::vector<Change> Changes; // remembered answers near these places are still to be thrown away
	std::size_t NextForgotten = 0;
	int NextChecked = 0;
	std::uint32_t SightVictim = 0;

	// Working memory for searches, kept so that they do not allocate.
	mutable MarkSet<Reached> Costs;
	mutable std::vector<HeapItem> Heap;
	mutable std::int64_t Visits = 0;
	MarkSet<double> Exposure;
	MarkSet<std::int32_t> Part;
	std::vector<std::int32_t> Ball;
	std::vector<std::int32_t> Stack;
};
}
