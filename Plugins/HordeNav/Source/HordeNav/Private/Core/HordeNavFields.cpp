#include "Core/HordeNavFields.h"

#include <functional>

namespace reuse::hordenav
{
std::int32_t FieldSet::Add(const FieldSpec& Spec)
{
	std::int32_t Index = 0;
	while (Index < std::int32_t(Fields.size()) && Fields[Index].bUsed)
	{
		++Index;
	}
	if (Index == std::int32_t(Fields.size()))
	{
		Fields.emplace_back();
	}
	Field& F = Fields[Index];
	F.Spec = Spec;
	F.Wanted.clear();
	F.Front.Goals.clear();
	F.Front.Costs.assign(G->CellCount(), Unreachable);
	F.Front.Lengths.assign(G->CellCount(), Unreachable);
	F.Front.Next.assign(G->CellCount(), NoIndex);
	F.LastRepair = 0;
	F.bUsed = true;
	F.bReady = false;
	return Index;
}

void FieldSet::Remove(std::int32_t Index)
{
	Fields[Index] = {};
	if (Index == Current)
	{
		Current = NoIndex;
		Step = Phase::Idle;
	}
}

void FieldSet::SetGoals(std::int32_t Index, std::span<const FieldGoal> Goals)
{
	std::vector<FieldGoal>& Wanted = Fields[Index].Wanted;
	if (!std::equal(Goals.begin(), Goals.end(), Wanted.begin(), Wanted.end()))
	{
		Wanted.assign(Goals.begin(), Goals.end());
	}
}

bool FieldSet::IsCurrent() const
{
	return Step == Phase::Idle && std::none_of(Fields.begin(), Fields.end(), [&](const Field& F) { return IsDirty(F); });
}

std::int32_t FieldSet::Update(std::int32_t Budget)
{
	std::int32_t Spent = 0;
	while (Spent < Budget)
	{
		const std::int32_t Left = Budget - Spent;
		switch (Step)
		{
		case Phase::Idle:
			if (!Begin())
			{
				return Spent;
			}
			++Spent;
			break;
		case Phase::Copy:
			Spent += Copy(Left);
			break;
		case Phase::Classify:
			Spent += Classify(Left);
			break;
		case Phase::Reseed:
			Spent += Reseed(Left);
			break;
		case Phase::Expand:
			Spent += Expand(Left);
			break;
		}
	}
	return Spent;
}

/** Starts on the field that has waited longest. */
bool FieldSet::Begin()
{
	Current = NoIndex;
	for (std::size_t I = 0; I < Fields.size(); ++I)
	{
		if (IsDirty(Fields[I]) && (Current == NoIndex || Fields[I].LastRepair < Fields[Current].LastRepair))
		{
			Current = std::int32_t(I);
		}
	}
	if (Current == NoIndex)
	{
		return false;
	}
	Field& F = Fields[Current];
	F.LastRepair = ++Sequence;
	F.GraphVersion = G->Version(); // Changes made during the repair make the field dirty again.
	Back.Goals = F.Wanted;
	Back.Costs.resize(G->CellCount());
	Back.Lengths.resize(G->CellCount());
	Back.Next.resize(G->CellCount());
	Marks.assign(G->CellCount(), Unknown);
	Heap.clear();
	Reached = 0;
	bOldGoalsDone = false;

	// A new goal is worth what it cost before, so the part of the field that already runs through it is still exact.
	Base = Unreachable;
	BaseLength = 0;
	for (const FieldGoal& Goal : Back.Goals)
	{
		if (F.Front.Next[Goal.Cell] == NoIndex && F.Front.Costs[Goal.Cell] == Goal.Cost)
		{
			Base = BaseLength = 0; // It was a goal already, so everything that leads to it is exact as it is.
			break;
		}
		if (Goal.Cost == 0 && F.Front.Costs[Goal.Cell] < Base)
		{
			Base = F.Front.Costs[Goal.Cell];
			BaseLength = F.Front.Lengths[Goal.Cell];
		}
	}
	Cursor = 0;
	Step = Phase::Copy;
	return true;
}

std::int32_t FieldSet::Copy(std::int32_t Budget)
{
	constexpr std::int32_t CellsPerUnit = 64;
	const Layer& Front = Fields[Current].Front;
	const std::int32_t Count = G->CellCount();
	const std::int32_t End = std::min<std::int64_t>(Count, Cursor + std::int64_t(Budget) * CellsPerUnit);
	const std::int32_t Units = (End - Cursor) / CellsPerUnit + 1;
	for (; Cursor < End; ++Cursor)
	{
		const std::uint32_t Cost = Front.Costs[Cursor];
		const bool bBehind = Cost != Unreachable && Cost >= Base;
		Back.Costs[Cursor] = bBehind ? Cost - Base : Unreachable;
		Back.Lengths[Cursor] = Front.Lengths[Cursor] - BaseLength; // Meaningless where the route is not kept.
		Back.Next[Cursor] = bBehind ? Front.Next[Cursor] : NoIndex;
		if (!bBehind)
		{
			Marks[Cursor] = Broken;
		}
	}
	if (Cursor == Count)
	{
		for (const FieldGoal& Goal : Back.Goals)
		{
			// Where another goal is cheaper than arriving here, this is a cell like any other.
			const std::uint32_t Cost = Back.Costs[Goal.Cell];
			const bool bSame = Cost == Goal.Cost && Back.Lengths[Goal.Cell] == 0;
			Marks[Goal.Cell] = bSame ? Keep : Cost >= Goal.Cost ? Broken : Marks[Goal.Cell];
		}
		Cursor = 0;
		Step = Phase::Classify;
	}
	return Units;
}

/** Keeps the cells whose old route is still intact, open, no dearer than it was and ends at a goal. */
std::int32_t FieldSet::Classify(std::int32_t Budget)
{
	constexpr std::int32_t StepsPerUnit = 8;
	const FieldSpec& Spec = Fields[Current].Spec;
	const std::int32_t Count = G->CellCount();
	std::int64_t Left = std::int64_t(Budget) * StepsPerUnit;
	for (; Cursor < Count && Left > 0; ++Cursor)
	{
		std::int32_t Cell = Cursor;
		while (Marks[Cell] == Unknown)
		{
			--Left;
			const std::int32_t L = Back.Next[Cell];
			if (L == NoIndex)
			{
				Marks[Cell] = Broken;
				break;
			}
			const Link& Out = G->GetLink(L);
			// Costs fall along every kept link, so this walk cannot go round in circles.
			if (Out.Cost == Unreachable || !Allows(Spec, Out.Clearance, Out.Kind) || Back.Costs[Out.To] >= Back.Costs[Cell]
				|| Out.Cost > Back.Costs[Cell] - Back.Costs[Out.To])
			{
				Marks[Cell] = Broken;
				break;
			}
			Cell = Out.To;
		}
		const std::uint8_t Result = Marks[Cell];
		for (Cell = Cursor; Marks[Cell] == Unknown; Cell = G->GetLink(Back.Next[Cell]).To)
		{
			--Left;
			Marks[Cell] = Result;
		}
		--Left;
	}
	if (Cursor == Count)
	{
		Cursor = 0;
		Step = Phase::Reseed;
	}
	return Budget - std::int32_t(std::max<std::int64_t>(Left, 0) / StepsPerUnit);
}

/** Queues every cell that a neighbour can now serve better than its old route, or that had none. */
std::int32_t FieldSet::Reseed(std::int32_t Budget)
{
	constexpr std::int32_t CellsPerUnit = 4;
	const FieldSpec& Spec = Fields[Current].Spec;
	if (Cursor == 0)
	{
		for (const FieldGoal& Goal : Back.Goals)
		{
			if (Marks[Goal.Cell] != Keep || Back.Costs[Goal.Cell] > Goal.Cost)
			{
				Improve(Goal.Cell, Goal.Cost, NoIndex, NoIndex);
			}
			else if (Back.Costs[Goal.Cell] == Goal.Cost)
			{
				Back.Next[Goal.Cell] = NoIndex;
			}
		}
	}
	const std::int32_t Count = G->CellCount();
	const std::int32_t End = std::min<std::int64_t>(Count, Cursor + std::int64_t(Budget) * CellsPerUnit);
	const std::int32_t Units = (End - Cursor) / CellsPerUnit + 1;
	for (; Cursor < End; ++Cursor)
	{
		const std::uint32_t Now = Marks[Cursor] == Keep ? Back.Costs[Cursor] : Unreachable;
		std::uint32_t Best = Now;
		std::int32_t BestLink = NoIndex;
		G->VisitFrom(Cursor, [&](std::int32_t L)
		{
			const Link& Out = G->GetLink(L);
			if (Out.Cost != Unreachable && Marks[Out.To] == Keep && Allows(Spec, Out.Clearance, Out.Kind))
			{
				const std::uint64_t Cost = std::uint64_t(Back.Costs[Out.To]) + Out.Cost;
				if (Cost < Best)
				{
					Best = std::uint32_t(Cost);
					BestLink = L;
				}
			}
		});
		if (BestLink != NoIndex)
		{
			Improve(Cursor, Best, BestLink, G->GetLink(BestLink).To);
		}
	}
	if (Cursor == Count)
	{
		Cursor = 0;
		Step = Phase::Expand;
	}
	return Units;
}

/** Dijkstra outward from the queued cells, cheapest first. */
std::int32_t FieldSet::Expand(std::int32_t Budget)
{
	const FieldSpec& Spec = Fields[Current].Spec;
	std::int32_t Spent = 0;
	while (!Heap.empty() && Spent < Budget)
	{
		std::pop_heap(Heap.begin(), Heap.end(), std::greater<>());
		const std::uint32_t Cost = std::uint32_t(Heap.back() >> 32);
		const std::int32_t Cell = std::int32_t(Heap.back() & 0xFFFFFFFF);
		Heap.pop_back();
		Reached = Cost;
		if (Cost != Back.Costs[Cell])
		{
			continue;
		}
		++Spent;
		G->VisitTo(Cell, [&](std::int32_t From, std::uint32_t LinkCost, float Clearance, LinkKind Kind, std::int32_t L)
		{
			if (LinkCost == Unreachable || !Allows(Spec, Clearance, Kind))
			{
				return;
			}
			const std::uint64_t Total = std::uint64_t(Cost) + LinkCost;
			if (Total < (Marks[From] == Keep ? Back.Costs[From] : Unreachable))
			{
				Improve(From, std::uint32_t(Total), L, Cell);
			}
		});
	}
	if (!Heap.empty())
	{
		CheckOldGoals();
		return Spent;
	}
	for (std::size_t I = 0; I < Marks.size(); ++I)
	{
		if (Marks[I] != Keep)
		{
			Back.Costs[I] = Back.Lengths[I] = Unreachable;
			Back.Next[I] = NoIndex;
		}
	}
	Field& F = Fields[Current];
	std::swap(F.Front, Back);
	F.bReady = true;
	Current = NoIndex;
	Step = Phase::Idle;
	++Repairs;
	return Spent + 1;
}

/** An agent on the old copy may walk all the way to an old goal, so the new copy must know the way from there. */
void FieldSet::CheckOldGoals()
{
	const Field& F = Fields[Current];
	bOldGoalsDone = !F.bReady || std::all_of(F.Front.Goals.begin(), F.Front.Goals.end(), [&](const FieldGoal& Goal)
	{
		return Marks[Goal.Cell] == Keep && Back.Costs[Goal.Cell] <= Reached;
	});
}

void FieldSet::Improve(std::int32_t Cell, std::uint32_t Cost, std::int32_t Via, std::int32_t To)
{
	Marks[Cell] = Keep;
	Back.Costs[Cell] = Cost;
	Back.Next[Cell] = Via;
	Back.Lengths[Cell] = Via == NoIndex ? 0 : Back.Lengths[To] + G->Length(Via);
	Heap.push_back(std::uint64_t(Cost) << 32 | std::uint32_t(Cell));
	std::push_heap(Heap.begin(), Heap.end(), std::greater<>());
}
}
