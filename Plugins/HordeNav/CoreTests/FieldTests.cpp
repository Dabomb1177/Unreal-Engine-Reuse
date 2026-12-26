#include "Core/HordeNavFields.h"
#include "TestLevel.h"

#include <chrono>
#include <set>

namespace
{
/** The answer, computed the slow and obvious way. */
std::vector<std::uint32_t> Reference(const Graph& G, const FieldSpec& Spec, const std::vector<FieldGoal>& Goals)
{
	std::vector<std::uint32_t> Costs(G.CellCount(), Unreachable);
	std::set<std::pair<std::uint32_t, int>> Open;
	for (const FieldGoal& Goal : Goals)
	{
		Costs[Goal.Cell] = std::min(Costs[Goal.Cell], Goal.Cost);
		Open.insert({Costs[Goal.Cell], Goal.Cell});
	}
	std::vector<std::vector<std::pair<int, std::uint32_t>>> Into(G.CellCount());
	for (int Cell = 0; Cell < G.CellCount(); ++Cell)
	{
		G.VisitFrom(Cell, [&](int L)
		{
			const Link& Out = G.GetLink(L);
			if (Out.Cost != Unreachable && float(Out.Clearance) >= (G.IsSpecial(L) ? Spec.Body : Spec.Radius) && (Spec.Kinds & KindBit(Out.Kind)))
			{
				Into[Out.To].push_back({Cell, Out.Cost});
			}
		});
	}
	while (!Open.empty())
	{
		const auto [Cost, Cell] = *Open.begin();
		Open.erase(Open.begin());
		for (const auto& [From, LinkCost] : Into[Cell])
		{
			if (Cost + LinkCost < Costs[From])
			{
				Open.erase({Costs[From], From});
				Costs[From] = Cost + LinkCost;
				Open.insert({Costs[From], From});
			}
		}
	}
	return Costs;
}

struct World
{
	std::unique_ptr<Graph> G;
	int Gates = 0, Crossings = 0;
};

World RandomWorld(Dice& D)
{
	Level L = RandomRooms(D, 4, 3, 500);
	World W{MakeGraph(L)};
	for (int I = 0; W.G && I < 8; ++I)
	{
		const float X = D.Real(50, 1950), Y = D.Real(50, 1450);
		W.Gates += D.Int(0, 1) ? W.G->AttachGate(W.Gates, {{X, Y, 0}, {X + D.Real(-300, 300), Y + D.Real(-300, 300), 0}}) : 0;
		Crossing C;
		C.From = {D.Real(0, 2000), D.Real(0, 1500), 0};
		C.To = {D.Real(0, 2000), D.Real(0, 1500), 0};
		C.Kind = I % 2 ? LinkKind::Window : LinkKind::Drop;
		C.TwoWay = D.Int(0, 1);
		C.MaxRadius = D.Real(20, 80);
		W.Crossings += W.G->AttachCrossing(W.Crossings, C);
	}
	return W;
}

void Disturb(World& W, Dice& D)
{
	switch (D.Int(0, 2))
	{
	case 0:
		if (W.Gates)
		{
			W.G->UpdateGate(D.Int(0, W.Gates - 1), D.Int(0, 1), D.Int(0, 1) ? D.Real(0, 2000) : 0);
		}
		break;
	case 1:
		if (W.Crossings)
		{
			W.G->UpdateCrossing(D.Int(0, W.Crossings - 1), D.Int(0, 1), D.Real(0, 500));
		}
		break;
	default:
		W.G->SetPace(D.Int(0, W.G->ZoneCount() - 1), D.Real(1, 20));
	}
}

void Lead(FieldSet& Fields, int F, int Cell)
{
	const FieldGoal Goal{Cell};
	Fields.SetGoals(F, std::span(&Goal, 1));
}

/** Often with places of last resort: far more expensive than any route, or no more than one. */
std::vector<FieldGoal> RandomGoals(const Graph& G, Dice& D)
{
	std::vector<FieldGoal> Goals(D.Int(1, 4));
	for (FieldGoal& Goal : Goals)
	{
		Goal = {D.Int(0, G.CellCount() - 1), D.Int(0, 1) ? 0u : D.Int(0, 1) ? 100000000u : std::uint32_t(D.Int(1, 30000))};
	}
	return Goals;
}
}

/** Repairs, whatever changed and however the work was sliced, give exactly what computing from nothing gives. */
TEST(RepairedFieldsEqualFreshOnes)
{
	int Compared = 0, Wrong = 0;
	for (int Seed = 0; Seed < (Slow ? 4 : 16); ++Seed)
	{
		Dice D(Seed + 100);
		World W = RandomWorld(D);
		REQUIRE(W.G);
		const Graph& G = *W.G;
		const FieldSpec Specs[] = {{}, {60, 40, LinkKinds(AllKinds & ~KindBit(LinkKind::Window))}};
		FieldSet Fields(G);
		std::vector<FieldGoal> Goals[2];
		for (const FieldSpec& Spec : Specs)
		{
			Fields.Add(Spec);
		}
		for (int Round = 0; Round < 12; ++Round)
		{
			for (int F = 0; F < 2; ++F)
			{
				if (Round == 0 || D.Int(0, 1))
				{
					Goals[F] = D.Int(0, 9) ? RandomGoals(G, D) : std::vector<FieldGoal>{};
				}
				// Arriving somewhere can cost exactly what going on from there does.
				if (Round > 0 && !Goals[F].empty() && D.Int(0, 2) == 0)
				{
					const int Cell = D.Int(0, G.CellCount() - 1);
					if (Fields.Cost(F, Cell) != Unreachable)
					{
						Goals[F].push_back({Cell, Fields.Cost(F, Cell)});
					}
				}
				// Often a step to the next cell, as a walking player would make.
				if (!Goals[F].empty() && D.Int(0, 1))
				{
					G.VisitFrom(Goals[F][0].Cell, [&](int L) { Goals[F][0].Cell = D.Int(0, 2) ? Goals[F][0].Cell : G.GetLink(L).To; });
				}
				Fields.SetGoals(F, Goals[F]);
			}
			for (int I = D.Int(0, 6); I > 0; --I)
			{
				Disturb(W, D);
				Fields.Update(D.Int(1, 300)); // Leaves repairs half done while more things change.
			}
			while (!Fields.IsCurrent())
			{
				Fields.Update(D.Int(1, 5000));
			}
			EXPECT_EQ(Fields.Update(100), 0);
			for (int F = 0; F < 2; ++F)
			{
				const std::vector<std::uint32_t> Expected = Reference(G, Specs[F], Goals[F]);
				for (int Cell = 0; Cell < G.CellCount(); ++Cell)
				{
					++Compared;
					Wrong += Fields.Cost(F, Cell) != Expected[Cell];
					const int L = Fields.NextLink(F, Cell);
					const bool bGoal = std::find(Goals[F].begin(), Goals[F].end(), FieldGoal{Cell, Expected[Cell]}) != Goals[F].end();
					Wrong += L == NoIndex ? !bGoal && Expected[Cell] != Unreachable : bGoal && Expected[Cell] == 0;
					Wrong += L != NoIndex && Expected[G.GetLink(L).To] + G.GetLink(L).Cost != Expected[Cell];
					Wrong += Fields.Length(F, Cell) != (L != NoIndex ? Fields.Length(F, G.GetLink(L).To) + G.Length(L) : bGoal ? 0 : Unreachable);
				}
			}
		}
	}
	EXPECT_EQ(Wrong, 0);
	std::printf("     %d costs compared\n", Compared);
}

/** While the goal keeps moving and repairs never quite finish, following the field still catches it. */
TEST(HalfRepairedFieldsNeverLeadInCircles)
{
	long long Longest = 0;
	for (int Seed = 0; Seed < (Slow ? 4 : 16); ++Seed)
	{
		Dice D(Seed + 500);
		Level L = RandomRooms(D, 4, 3, 500);
		const std::unique_ptr<Graph> G = MakeGraph(L);
		REQUIRE(G);
		FieldSet Fields(*G);
		const int F = Fields.Add({});
		std::vector<FieldGoal> Goal{{D.Int(0, G->CellCount() - 1)}};
		Fields.SetGoals(F, Goal);
		while (!Fields.IsCurrent())
		{
			Fields.Update(1000);
		}
		for (int Round = 0; Round < 30; ++Round)
		{
			// The goal strays somewhere it can walk to.
			for (int I = D.Int(1, 40); I > 0; --I)
			{
				std::vector<int> Ways;
				G->VisitFrom(Goal[0].Cell, [&](int Index) { Ways.push_back(G->GetLink(Index).To); });
				Goal[0].Cell = Ways.empty() ? Goal[0].Cell : Ways[D.Int(0, int(Ways.size()) - 1)];
			}
			Fields.SetGoals(F, Goal);
			const std::vector<std::uint32_t> Reach = Reference(*G, {}, Goal);
			int Walker = D.Int(0, G->CellCount() - 1);
			if (Reach[Walker] == Unreachable)
			{
				continue;
			}
			// One step for every few units of work: the repair overtakes the walker somewhere on the way.
			const int Work = D.Int(1, 60);
			long long Steps = 0;
			for (; Walker != Goal[0].Cell && Steps < 5000; ++Steps)
			{
				const int Next = Fields.NextLink(F, Walker);
				Walker = Next == NoIndex ? Walker : G->GetLink(Next).To; // It may wait at the old goal.
				Fields.Update(Work);
			}
			EXPECT_EQ(Walker, Goal[0].Cell);
			Longest = std::max(Longest, Steps);
			Fields.Update(D.Int(0, 3000));
		}
	}
	std::printf("     longest chase %lld steps\n", Longest);
}

/** However far a repair has got, the whole field leads to the old goal or the whole field leads to the new one. */
TEST(HalfRepairedFieldsLeadToOneGoal)
{
	int Views = 0, Mixed = 0, Old = 0;
	for (int Seed = 0; Seed < (Slow ? 3 : 12); ++Seed)
	{
		Dice D(Seed + 900);
		const Level L = RandomRooms(D, 4, 3, 500);
		const std::unique_ptr<Graph> G = MakeGraph(L);
		REQUIRE(G);
		FieldSet Fields(*G);
		const int F = Fields.Add({});
		int Goal = D.Int(0, G->CellCount() - 1);
		Lead(Fields, F, Goal);
		Fields.Update(1 << 30);
		for (int Round = 0; Round < 6; ++Round)
		{
			const int Before = Goal;
			std::vector<int> From;
			for (int Try = 0; Try < 200; ++Try)
			{
				const int Cell = D.Int(0, G->CellCount() - 1);
				if (Fields.Cost(F, Cell) != Unreachable)
				{
					From.push_back(Cell);
				}
			}
			Goal = From.empty() ? Goal : From.back();
			Lead(Fields, F, Goal);
			while (!Fields.IsCurrent())
			{
				Fields.Update(D.Int(1, 400));
				int ToOld = 0, ToNew = 0;
				for (std::size_t I = 0; I < From.size() && I < 40; ++I)
				{
					int Cell = From[I];
					for (int Next; (Next = Fields.NextLink(F, Cell)) != NoIndex;)
					{
						Cell = G->GetLink(Next).To;
					}
					ToOld += Cell == Before;
					ToNew += Cell == Goal;
				}
				++Views;
				Old += ToOld > 0;
				Mixed += Before != Goal && ToOld > 0 && ToNew > 0;
			}
		}
	}
	std::printf("     %d half repaired fields, %d still led to the old goal\n", Views, Old);
	EXPECT_EQ(Mixed, 0);
	EXPECT(Old > 0 && Old < Views);
}

TEST(RepairStaysInBudgetAndReusesWork)
{
	Dice D(7);
	const Level L = RandomRooms(D, 8, 6, 700);
	const std::unique_ptr<Graph> G = MakeGraph(L);
	REQUIRE(G);
	FieldSet Fields(*G);
	const int F = Fields.Add({});
	const std::vector<FieldGoal> Goal{{G->Locate({350, 350, 0}, 300)}};
	Fields.SetGoals(F, Goal);
	const auto Finish = [&]
	{
		int Total = 0;
		while (!Fields.IsCurrent())
		{
			const int Spent = Fields.Update(500);
			EXPECT(Spent <= 500 + 4);
			Total += Spent;
		}
		return Total;
	};
	const auto Start = std::chrono::steady_clock::now();
	const int Fresh = Finish();
	const double Us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - Start).count();
	EXPECT(Fresh > G->CellCount());

	// Slower going in one distant patch touches little of the field.
	G->SetPace(G->Zone(G->Locate({5200, 3800, 0}, 300)), 5);
	const int Distant = Finish();
	EXPECT(Distant > 0 && Distant < Fresh * 2 / 3);
	Fields.SetGoals(F, Goal);
	EXPECT(Fields.IsCurrent());
	std::printf("     %d cells, %d links: fresh field %d units in %.0f us, distant change %d units\n", G->CellCount(), int(G->AllLinks().size()), Fresh, Us, Distant);
}
