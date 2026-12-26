#pragma once

#include "Core/HordeNavTypes.h"

#include <memory>
#include <span>

namespace reuse::hordenav
{
/** One convex piece of walkable surface, such as a navigation mesh polygon. Any winding. */
struct Polygon
{
	std::vector<Vec3> Points;
	/** Polygons that can be walked to from this one. Listing the pair on one side is enough. */
	std::vector<std::int32_t> Neighbors;
	/** Which polygon of the source it is a piece of, when that was cut up: see Surface. */
	std::int32_t Source = NoIndex;
};

struct GraphConfig
{
	float CellSize = 50;
	/** How far the polygons already keep from real walls: the radius the navigation mesh was built for. */
	float Inset = 0;
	/** Largest height difference between two polygons that touch. */
	float MaxStep = 60;
	/** Positions further apart in height than this are on different floors. */
	float FloorHeight = 120;
	/** Routes prefer to stay this far from walls. */
	float Comfort = 110;
	/** Extra cost, as a fraction, of walking right along a wall. */
	float WallAvoidance = 1.5f;
	float StairsCost = 1.3f;
};

/** A doorway that can close. A and B are the feet of its two posts. */
struct Gate
{
	Vec3 A, B;
	float Height = 220;
	bool Open = true;
	/** Extra cost of passing, as centimetres of walking. For a barricade that takes time to break. */
	float Penalty = 0;
};

/** A deliberate move between two places: a window, a vault, a drop off a ledge. */
struct Crossing
{
	Vec3 From, To;
	LinkKind Kind = LinkKind::Vault;
	bool TwoWay = false;
	bool Open = true;
	/** Extra cost, as centimetres of walking, on top of the distance. */
	float Penalty = 0;
	/** How many agents may be crossing at once. */
	std::int32_t MaxUsers = 1;
	/** Agents wider than this cannot use it. */
	float MaxRadius = 1000;
};

struct BuildStats
{
	std::int32_t PolygonsUsed = 0;
	/** Not finite, too thin, not convex or larger than the graph can cover. */
	std::int32_t PolygonsRejected = 0;
	/** On islands smaller than Graph::SmallestIsland. */
	std::int32_t PolygonsIgnored = 0;
	/** Neighbours in the source, and how many of them have no common edge. Those are not connected. */
	std::int32_t Pairs = 0, PairsWithoutEdge = 0;
	/** Of the polygons used, in square metres. */
	float Area = 0, LargestIsland = 0;
	std::int32_t Islands = 0;
};

/** Why this cannot be the surface of a level, or null when nothing speaks against it. */
const char* FindNonsense(const BuildStats& Stats);

/** Costs are integers, in sixteenths of a centimetre, so equal inputs give equal routes everywhere. */
inline constexpr float CostPerCm = 16;
inline constexpr std::uint32_t Unreachable = 0xFFFFFFFF;

struct Link
{
	std::int32_t To = NoIndex;
	/** Cost of following the link, and of following its twin. Unreachable while closed. */
	std::uint32_t Cost = Unreachable;
	std::uint32_t BackCost = Unreachable;
	/** The same link in the other direction. Crossings have none. */
	std::int32_t Twin = NoIndex;
	/** Centimetres to the nearest wall anywhere along the link. */
	std::uint16_t Clearance = 0;
	LinkKind Kind = LinkKind::Walk;
};

/** A one-way link outside the walkable surface: one direction of a crossing, or of a bridge through a gate. */
struct SpecialLink
{
	std::int32_t FromCell = NoIndex;
	Vec3 From, To;
	/** The crossing it belongs to, or NoIndex for a bridge. */
	std::int32_t Owner = NoIndex;
	std::int32_t NextFrom = NoIndex, NextTo = NoIndex;
	/** Bridges only: the width of the gate. */
	float Width = 0;
};

/**
 * The walkable surface as small cells joined by links, plus the walls around it.
 *
 * The cells keep every connection the polygons have, however narrow: a cell sits inside each piece
 * of surface that a grid square cuts out, and extra cells go round corners a straight link would clip.
 */
class Graph
{
public:
	static std::unique_ptr<Graph> Build(std::span<const Polygon> Polygons, const GraphConfig& Config, BuildStats* Stats = nullptr);

	const GraphConfig& Config() const { return Settings; }
	std::int32_t CellCount() const { return std::int32_t(Positions.size()); }
	Vec3 Position(std::int32_t Cell) const { return Positions[Cell]; }
	/** Distance to the nearest wall, up to MaxClearance. */
	float Clearance(std::int32_t Cell) const { return Clearances[Cell]; }
	static constexpr float MaxClearance = 200;
	/** Surface not connected to at least this much, in square centimetres, does not count as surface. */
	static constexpr float SmallestIsland = 50 * 50;
	/** How far off the surface the nearest edge is sure to be the one that was crossed. Behind the wall, surface begins at twice the inset. */
	float EdgeTolerance() const { return std::max(2.5f, 0.95f * Settings.Inset); }

	/** The best cell to stand for a position, or NoIndex when none is that close. */
	std::int32_t Locate(Vec3 P, float MaxDistance, float MaxDown = 0) const;
	/** Cells of the same island are connected by walking, not counting whether gates are open, nor crossings and bridges. */
	std::int32_t Island(std::int32_t Cell) const { return Islands[Cell]; }
	/** The cell nearest to P on each of the nearest islands other than the one of Cell, at most this far to the side, up and down. */
	void LocateOnOtherIslands(Vec3 P, std::int32_t Cell, float Reach, float Up, float Down, std::span<std::int32_t> Found) const;
	/** P, moved toward the cell just far enough that no wall touches the line between them. */
	Vec3 PullInside(Vec3 P, std::int32_t Cell) const;

	/** Whether a circle of this radius can move straight from A to B. */
	bool ClearLine(Vec3 A, Vec3 B, float Radius) const;
	/** Whether a wall lies between A and B. */
	bool Blocked(Vec3 A, Vec3 B) const { return !ClearLine(A, B, 0); }
	/** How many walls and edges of the surface a line from A to B passes. */
	std::int32_t WallsBetween(Vec3 A, Vec3 B) const;
	/** Distance to the nearest wall, up to Reach. */
	float WallDistance(Vec3 P, float Reach) const;

	const std::vector<Link>& AllLinks() const { return Links; }
	const Link& GetLink(std::int32_t Index) const { return Links[Index]; }
	bool IsSpecial(std::int32_t Index) const { return Index >= SurfaceLinks; }
	const SpecialLink& Special(std::int32_t Index) const { return Specials[Index - SurfaceLinks]; }
	/** Length of the link in the units of costs. */
	std::uint32_t Length(std::int32_t Index) const { return Lengths[Index]; }
	/** Changes whenever the cost of any link does. */
	std::uint32_t Version() const { return CostVersion; }

	/** Calls Visit(link index) for every link that leaves the cell. */
	template <class F>
	void VisitFrom(std::int32_t Cell, F&& Visit) const
	{
		for (std::int32_t L = FirstLink[Cell]; L < FirstLink[Cell + 1]; ++L)
		{
			Visit(L);
		}
		for (std::int32_t S = SpecialFrom[Cell]; S != NoIndex; S = Specials[S].NextFrom)
		{
			Visit(SurfaceLinks + S);
		}
	}

	/** Calls Visit(cell it comes from, cost, clearance, kind, link index) for every link into the cell. */
	template <class F>
	void VisitTo(std::int32_t Cell, F&& Visit) const
	{
		for (std::int32_t L = FirstLink[Cell]; L < FirstLink[Cell + 1]; ++L)
		{
			const Link& Out = Links[L];
			Visit(Out.To, Out.BackCost, Out.Clearance, Out.Kind, Out.Twin);
		}
		for (std::int32_t S = SpecialTo[Cell]; S != NoIndex; S = Specials[S].NextTo)
		{
			const Link& Entry = Links[SurfaceLinks + S];
			Visit(Specials[S].FromCell, Entry.Cost, Entry.Clearance, Entry.Kind, SurfaceLinks + S);
		}
	}

	/**
	 * Calls Visit(direction, distance, whether it is a corner) for everything a circle at P could hit within
	 * Step centimetres: walls, and the edge of the surface once its middle gets there. Moving no further than
	 * the distance minus the radius along each direction hits nothing.
	 *
	 * Walls that begin further along are left out, so sliding along one never catches on the next.
	 *
	 * MaxOff is how far P may be off the surface, where crowds push agents all the time. The nearest edge then
	 * says which way is back, and its distance is less than the radius by as much as P is off.
	 */
	template <class F>
	void VisitObstacles(Vec3 P, float Radius, float Step, float MaxOff, F&& Visit) const
	{
		float Off = std::min(MaxOff, EdgeTolerance());
		Vec2 Away;
		AnyWall(P.Flat(), P.Flat(), std::max(Radius + Step, Off), [&](const Wall& W)
		{
			const Vec2 A = W.A.Flat(), B = W.B.Flat();
			const float T = NearestOnSegment(P.Flat(), A, B);
			const Vec3 Q = Mix(W.A, W.B, T);
			const Vec2 D = Q.Flat() - P.Flat();
			const float Distance = D.Length();
			if (std::fabs(Q.Z - P.Z) >= Settings.FloorHeight)
			{
				return false;
			}
			const Vec2 Outside = (B - A).Unit().Left() * -1.f;
			const float ToLine = (A - P.Flat()).Dot(Outside), Pad = std::min(W.Pad, Radius);
			const bool bEnd = T <= 0 || T >= 1, bCorner = bEnd && (T <= 0 ? W.bCornerA : W.bCornerB);
			if (W.bEdge && MaxOff > 0 && ToLine < 0 && !bCorner)
			{
				if (Distance < Off)
				{
					Off = Distance;
					Away = Distance > 0.05f ? D * (-1 / Distance) : Outside;
				}
				return false;
			}
			if (Distance + Pad >= Radius + Step)
			{
				return false;
			}
			if (!W.bEdge)
			{
				Visit(Distance < 1 ? Outside : D * (1 / Distance), Distance + Pad, false);
			}
			else if (ToLine >= -1 && bCorner)
			{
				if (Distance > 0.05f)
				{
					Visit(D * (1 / Distance), Distance + Pad, true);
				}
			}
			else if (ToLine >= -1 && (!bEnd || Distance + Pad < Radius + Step / 3))
			{
				Visit(Outside, ToLine + Pad, false);
			}
			return false;
		});
		if (Away.LengthSq() > 0)
		{
			Visit(Away, std::min(Settings.Inset, Radius) - Off, false);
		}
	}

	/** Gates and crossings are identified by slots the caller chooses. */
	bool AttachGate(std::int32_t Slot, const Gate& Shape);
	void UpdateGate(std::int32_t Slot, bool bOpen, float Penalty);
	void DetachGate(std::int32_t Slot);
	/** False when either end is not close to walkable surface; the crossing is then unusable. */
	bool AttachCrossing(std::int32_t Slot, const Crossing& Shape);
	void UpdateCrossing(std::int32_t Slot, bool bOpen, float Penalty);
	void DetachCrossing(std::int32_t Slot);

	/** Zones are patches of connected cells about two metres wide, on which congestion is measured. */
	std::int32_t ZoneCount() const { return std::int32_t(Paces.size()); }
	std::int32_t Zone(std::int32_t Cell) const { return Zones[Cell]; }
	/** How many times longer than normal walking through the zone takes. */
	void SetPace(std::int32_t Zone, float Pace);
	float Pace(std::int32_t Zone) const { return Paces[Zone]; }

private:
	friend class GraphBuilder;

	struct Wall
	{
		Vec3 A, B;
		/** The real wall is this much further away than the segment. */
		float Pad = 0;
		/** An edge of the surface, which lies to the left going from A to B. */
		bool bEdge = false;
		/** Whether the surface goes round the end, instead of being closed off by the next wall. */
		bool bCornerA = true, bCornerB = true;
		bool bActive = true;
	};
	struct WallNode
	{
		std::int32_t Wall, Next;
	};
	struct GateRecord
	{
		Gate Shape;
		bool bUsed = false;
		std::vector<std::int32_t> Links;
		std::int32_t Bridges[2] = {NoIndex, NoIndex};
	};
	struct CrossingRecord
	{
		Crossing Shape;
		bool bUsed = false;
		std::int32_t Ways[2] = {NoIndex, NoIndex};
	};

	Graph() = default;

	/** Tests the walls that may lie within Reach of A-B until one passes. May repeat a wall. */
	template <class F>
	bool AnyWall(Vec2 A, Vec2 B, float Reach, F&& Test) const
	{
		const Vec2 D = B - A;
		const std::int32_t LastRow = WallGrid.Row(std::max(A.Y, B.Y) + Reach);
		for (std::int32_t R = WallGrid.Row(std::min(A.Y, B.Y) - Reach); R <= LastRow; ++R)
		{
			float T0 = 0, T1 = 1;
			if (std::fabs(D.Y) > 1e-3f)
			{
				const float Bottom = Low.Y + float(R) * WallGrid.BucketSize() - Reach;
				const float Ta = (Bottom - A.Y) / D.Y;
				const float Tb = (Bottom + WallGrid.BucketSize() + 2 * Reach - A.Y) / D.Y;
				T0 = std::max(T0, std::min(Ta, Tb));
				T1 = std::min(T1, std::max(Ta, Tb));
				if (T0 > T1)
				{
					continue;
				}
			}
			const float Xa = A.X + D.X * T0, Xb = A.X + D.X * T1;
			const std::int32_t LastColumn = WallGrid.Column(std::max(Xa, Xb) + Reach);
			for (std::int32_t C = WallGrid.Column(std::min(Xa, Xb) - Reach); C <= LastColumn; ++C)
			{
				const std::int32_t Bucket = WallGrid.Index(C, R);
				for (std::int32_t I = WallStart[Bucket]; I < WallStart[Bucket + 1]; ++I)
				{
					if (Test(Walls[WallItems[I]]))
					{
						return true;
					}
				}
				for (std::int32_t N = GateHeads.empty() ? NoIndex : GateHeads[Bucket]; N != NoIndex; N = GateNodes[N].Next)
				{
					const Wall& W = GateWalls[GateNodes[N].Wall];
					if (W.bActive && Test(W))
					{
						return true;
					}
				}
			}
		}
		return false;
	}

	float LineClearance(Vec3 A, Vec3 B) const;
	void RefreshCost(std::int32_t LinkIndex);
	std::int32_t AddSpecial(Vec3 From, Vec3 To, LinkKind Kind, std::int32_t CrossingSlot, float Penalty, bool bOpen, float MaxRadius);
	void SetSpecial(std::int32_t Index, bool bOpen, float Penalty);
	void RemoveSpecial(std::int32_t& Index);
	void BridgeGate(GateRecord& Record);
	void RebuildGateWalls();

	GraphConfig Settings;
	Vec2 Low;

	std::vector<Vec3> Positions;
	std::vector<float> Clearances;
	std::vector<std::int32_t> Zones, Islands;
	BucketGrid CellGrid;
	std::vector<std::int32_t> CellStart, CellItems;

	/** Surface links ordered by the cell they leave, then special links. */
	std::vector<Link> Links;
	std::vector<std::int32_t> FirstLink;
	std::vector<std::uint32_t> Lengths, BaseCost, ExtraCost;
	std::vector<std::uint16_t> ShutCount;
	std::int32_t SurfaceLinks = 0;
	std::vector<SpecialLink> Specials;
	std::vector<std::int32_t> SpecialFrom, SpecialTo;

	std::vector<Wall> Walls, GateWalls;
	BucketGrid WallGrid;
	std::vector<std::int32_t> WallStart, WallItems, GateHeads;
	std::vector<WallNode> GateNodes;

	std::vector<GateRecord> Gates;
	std::vector<CrossingRecord> Crossings;

	std::vector<float> Paces;
	std::vector<std::int32_t> ZoneStart, ZoneCells;
	std::uint32_t CostVersion = 1;
};
}
