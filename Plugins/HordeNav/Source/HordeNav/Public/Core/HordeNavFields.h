#pragma once

#include "Core/HordeNavGraph.h"

namespace reuse::hordenav
{
/** Who a field is for: agents of one size and ability. */
struct FieldSpec
{
	/** Room it needs on the surface, and the size of its body, which counts for gates and crossings. */
	float Radius = 0, Body = 0;
	LinkKinds Kinds = AllKinds;
	bool operator==(const FieldSpec&) const = default;
};

/** A cell that a field leads to. Arriving there may have a cost, which makes it a last resort. */
struct FieldGoal
{
	std::int32_t Cell = NoIndex;
	std::uint32_t Cost = 0;
	bool operator==(const FieldGoal&) const = default;
};

/**
 * Flow fields: for every cell, the cost to the cheapest of a field's goals and the link to follow.
 *
 * When goals move or costs change a field is repaired in a second copy, a bounded amount of work per
 * call, while the first copy stays in use. The repair keeps every part of the old field that still
 * leads to a goal and recomputes the rest. Cells it has already finished are used at once.
 *
 * Following a field always ends at a goal it had: costs strictly fall along the way, and moving from the
 * old copy to the new one happens at most once per repair.
 */
class FieldSet
{
public:
	explicit FieldSet(const Graph& InGraph) : G(&InGraph) {}

	std::int32_t Add(const FieldSpec& Spec);
	/** The slot may be handed out again by Add. */
	void Remove(std::int32_t Index);
	/** Where to lead to. An unchanged list costs nothing. */
	void SetGoals(std::int32_t Index, std::span<const FieldGoal> Goals);

	/** Does up to Budget units of work and returns how much it did. One unit is about one cell. */
	std::int32_t Update(std::int32_t Budget);
	/** Whether nothing is left to do. */
	bool IsCurrent() const;
	/** Whether the field has been completed at least once. */
	bool IsReady(std::int32_t Index) const { return Fields[Index].bReady; }

	/** Unreachable when no route is known. */
	std::uint32_t Cost(std::int32_t Index, std::int32_t Cell) const { return View(Index, Cell).Costs[Cell]; }
	/** The length of that route, in the units of costs. */
	std::uint32_t Length(std::int32_t Index, std::int32_t Cell) const { return View(Index, Cell).Lengths[Cell]; }
	/** NoIndex at a goal and where there is no route. The link may have closed since: compare its cost. */
	std::int32_t NextLink(std::int32_t Index, std::int32_t Cell) const { return View(Index, Cell).Next[Cell]; }
	std::int32_t CompletedRepairs() const { return Repairs; }

private:
	struct Layer
	{
		std::vector<std::uint32_t> Costs, Lengths;
		std::vector<std::int32_t> Next;
		std::vector<FieldGoal> Goals;
	};
	struct Field
	{
		FieldSpec Spec;
		Layer Front;
		std::vector<FieldGoal> Wanted;
		std::uint32_t GraphVersion = 0;
		std::uint32_t LastRepair = 0;
		bool bUsed = false, bReady = false;
	};
	enum class Phase : std::uint8_t
	{
		Idle,
		Copy,
		Classify,
		Reseed,
		Expand
	};
	enum Mark : std::uint8_t
	{
		Unknown,
		Keep,
		Broken
	};

	bool IsDirty(const Field& F) const { return F.bUsed && (!F.bReady || F.GraphVersion != G->Version() || F.Wanted != F.Front.Goals); }
	static bool Allows(const FieldSpec& Spec, float Clearance, LinkKind Kind)
	{
		return Clearance >= (Kind > LinkKind::Stairs ? Spec.Body : Spec.Radius) && (Spec.Kinds & KindBit(Kind));
	}

	const Layer& View(std::int32_t Index, std::int32_t Cell) const
	{
		const bool bFinished = Index == Current && bOldGoalsDone && Marks[Cell] == Keep && Back.Costs[Cell] <= Reached;
		return bFinished ? Back : Fields[Index].Front;
	}

	bool Begin();
	std::int32_t Copy(std::int32_t Budget);
	std::int32_t Classify(std::int32_t Budget);
	std::int32_t Reseed(std::int32_t Budget);
	std::int32_t Expand(std::int32_t Budget);
	void CheckOldGoals();
	void Improve(std::int32_t Cell, std::uint32_t Cost, std::int32_t Via, std::int32_t To);

	const Graph* G;
	std::vector<Field> Fields;

	/** The repair in progress. */
	std::int32_t Current = NoIndex;
	Phase Step = Phase::Idle;
	Layer Back;
	std::vector<std::uint8_t> Marks;
	std::vector<std::uint64_t> Heap;
	std::int32_t Cursor = 0;
	std::uint32_t Base = 0, BaseLength = 0, Reached = 0;
	bool bOldGoalsDone = false;
	std::int32_t Repairs = 0;
	std::uint32_t Sequence = 0;
};
}
