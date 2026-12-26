#include "coretest.h"

#include "Core/TacticalSquad.h"

#include <algorithm>
#include <numeric>

using namespace reuse::tacticalai;

namespace
{
const Archetype& Rifle()
{
	static const Archetype Kind = Archetype::Soldier();
	return Kind;
}

/** Count healthy soldiers in a row, 20 m in front of a target. */
SquadView Facing(int Count)
{
	SquadView View;
	for (int I = 0; I < Count; ++I)
	{
		View.Members.push_back({I, {0.0, (I - Count / 2) * 200.0, 0.0}, 1.0, 1.0, true, false, false, I == 0, Role::None, 0, &Rifle()});
	}
	View.bTargetKnown = true;
	View.Target = {2000.0, 0.0, 0.0};
	View.Confidence = 1.0;
	View.TargetAge = 0.0;
	return View;
}

int CountOf(const SquadPlan& Plan, Role Task)
{
	return int(std::count_if(Plan.Assignments.begin(), Plan.Assignments.end(), [&](const Assignment& Each) { return Each.Task == Task; }));
}
}

TEST(AssignmentsCostAsLittleAsAnyPermutation)
{
	Random Dice(5);
	for (int Round = 0; Round < 300; ++Round)
	{
		const int Rows = 1 + Dice.Below(5);
		const int Columns = Rows + Dice.Below(7 - Rows);
		std::vector<double> Costs(std::size_t(Rows * Columns));
		for (double& Each : Costs) { Each = Dice.Range(-5.0, 20.0); }
		std::vector<int> Order(static_cast<std::size_t>(Columns));
		std::iota(Order.begin(), Order.end(), 0);
		double Best = Infinite;
		do
		{
			double Sum = 0.0;
			for (int R = 0; R < Rows; ++R) { Sum += Costs[std::size_t(R * Columns + Order[std::size_t(R)])]; }
			Best = std::min(Best, Sum);
		} while (std::next_permutation(Order.begin(), Order.end()));
		const std::vector<int> Match = SolveAssignment(Rows, Columns, Costs);
		REQUIRE(int(Match.size()) == Rows);
		double Sum = 0.0;
		for (int R = 0; R < Rows; ++R)
		{
			Sum += Costs[std::size_t(R * Columns + Match[std::size_t(R)])];
			EXPECT_EQ(std::count(Match.begin(), Match.end(), Match[std::size_t(R)]), 1);
		}
		EXPECT_NEAR(Sum, Best, 1.0e-6);
	}
	// Unusable numbers must neither hang it nor be chosen when there is another way.
	const std::vector<int> Match = SolveAssignment(2, 2, std::vector<double>{std::nan(""), 1.0, 1.0, Infinite});
	EXPECT(Match == (std::vector<int>{1, 0}));
	EXPECT(SolveAssignment(0, 0, {}).empty());
}

TEST(NeverMoreAttackersThanAllowedAndEverybodyGetsATurn)
{
	AttackTokens Tokens({2, 1, 3.0, 0.25});
	std::array<double, 8> Held{};
	for (int Step = 0; Step < 1200; ++Step)
	{
		const double Now = Step * 0.1;
		for (AgentId Who = 0; Who < 8; ++Who)
		{
			Tokens.Request(Who, 0, Who < 5 ? AttackKind::Ranged : AttackKind::Melee, Who == 0 ? 2.0 : 1.0, Now);
		}
		Tokens.Resolve(Now);
		EXPECT(Tokens.CountHeld(0, AttackKind::Ranged) <= 2);
		EXPECT(Tokens.CountHeld(0, AttackKind::Melee) <= 1);
		for (AgentId Who = 0; Who < 8; ++Who)
		{
			Held[std::size_t(Who)] += Tokens.Holds(Who, 0, Who < 5 ? AttackKind::Ranged : AttackKind::Melee) ? 0.1 : 0.0;
		}
	}
	// 120 s with 2 places for five guns and 1 for three blades; the eager one may get more, but nobody starves.
	for (const double Each : Held) { EXPECT(Each > 15.0); }
	// All places are in use nearly all the time.
	EXPECT(std::accumulate(Held.begin(), Held.end(), 0.0) > 0.95 * 360.0);
}

TEST(TokensOfTheDeadAndTheSilentAreFreed)
{
	AttackTokens Tokens({1, 1, 100.0, 0.25});
	Tokens.Request(1, 7, AttackKind::Ranged, 1.0, 0.0);
	Tokens.Request(2, 7, AttackKind::Ranged, 1.0, 0.1);
	Tokens.Resolve(0.1);
	EXPECT(Tokens.Holds(1, 7, AttackKind::Ranged) && !Tokens.Holds(2, 7, AttackKind::Ranged));
	Tokens.Release(1);
	Tokens.Request(2, 7, AttackKind::Ranged, 1.0, 0.2);
	Tokens.Resolve(0.2);
	EXPECT(!Tokens.Holds(1, 7, AttackKind::Ranged) && Tokens.Holds(2, 7, AttackKind::Ranged));
	Tokens.Request(3, 7, AttackKind::Ranged, 1.0, 5.0); // 2 has not asked again for almost five seconds
	Tokens.Resolve(5.0);
	EXPECT(Tokens.Holds(3, 7, AttackKind::Ranged) && !Tokens.Holds(2, 7, AttackKind::Ranged));
	EXPECT(!Tokens.Holds(3, 8, AttackKind::Ranged));
	EXPECT(!Tokens.Holds(3, 7, AttackKind::Melee));
	AttackTokens Free({0, 0, 3.0, 0.25});
	EXPECT(Free.Holds(1, 7, AttackKind::Ranged)); // no limit
}

TEST(TheTacticFitsTheEnemy)
{
	SquadView Rushed = Facing(5);
	Rushed.Enemies = 5;
	Rushed.Coming = 1.0;
	EXPECT_EQ(int(PlanSquad(Rushed, Tactic::None, 0.0).Choice), int(Tactic::Hold));

	SquadView DugIn = Facing(5);
	DugIn.Enemies = 3;
	DugIn.TargetStill = 20.0;
	DugIn.Shelter = 1.0;
	DugIn.Coming = 0.0;
	const SquadPlan Assault = PlanSquad(DugIn, Tactic::Hold, 5.0);
	EXPECT_EQ(int(Assault.Choice), int(Tactic::Assault));
	EXPECT(CountOf(Assault, Role::Flank) >= 1);
	EXPECT_EQ(CountOf(Assault, Role::Suppress), 1); // keeps their heads down while the others go around
	EXPECT_EQ(CountOf(Assault, Role::Hold), 0);
	DugIn.SinceGo = 0.5;
	const SquadPlan Launched = PlanSquad(DugIn, Tactic::Assault, 5.0);
	EXPECT_EQ(int(Launched.Choice), int(Tactic::Assault));
	EXPECT(CountOf(Launched, Role::Suppress) >= 1);
	EXPECT(Assault.Assignments[0].Task != Role::Flank); // the leader stays where orders can be given

	DugIn.SinceGo = 15.0; // the flankers have struck and it still stands
	EXPECT_EQ(int(PlanSquad(DugIn, Tactic::Assault, 20.0).Choice), int(Tactic::Push));
	EXPECT(CountOf(PlanSquad(DugIn, Tactic::Assault, 20.0), Role::Rush) >= 2);

	SquadView Outnumbered = DugIn; // two against five: time spent on getting around them only helps them
	Outnumbered.Enemies = 2;
	Outnumbered.SinceGo = 0.0;
	EXPECT_EQ(int(PlanSquad(Outnumbered, Tactic::Hold, 5.0).Choice), int(Tactic::Push));

	SquadView Loose = DugIn; // whoever is on the way to the side of the enemy when the others push gets there first
	Loose.SinceGo = 1.0;
	Loose.Enemies = 2;
	Loose.Members[2].Current = Loose.Members[3].Current = Role::Flank;
	Loose.Members[2].CurrentSide = Loose.Members[3].CurrentSide = 1;
	const SquadPlan Push = PlanSquad(Loose, Tactic::Push, 5.0);
	EXPECT_EQ(int(Push.Choice), int(Tactic::Push));
	EXPECT(Push.Assignments[2].Task == Role::Flank && Push.Assignments[3].Task == Role::Flank);

	SquadView Beaten = Facing(2);
	Beaten.Enemies = 4;
	Beaten.Losses = 4;
	for (MemberView& Each : Beaten.Members) { Each.Health = 0.4; Each.Morale = 0.1; }
	EXPECT_EQ(int(PlanSquad(Beaten, Tactic::Hold, 10.0).Choice), int(Tactic::Fallback));

	SquadView Lost = Facing(4);
	Lost.bTargetKnown = false;
	EXPECT_EQ(int(PlanSquad(Lost, Tactic::Assault, 10.0).Choice), int(Tactic::Search));
	EXPECT(PlanSquad(SquadView(), Tactic::Hold, 1.0).Assignments.empty());
}

TEST(SomebodyRescuesTheDownedAndNobodyIsGivenARoleTheyCannotFill)
{
	SquadView View = Facing(4);
	View.Members[3].bDowned = true;
	const SquadPlan Plan = PlanSquad(View, Tactic::None, 0.0);
	EXPECT_EQ(CountOf(Plan, Role::Rescue), 1);
	EXPECT_EQ(Plan.Assignments.size(), std::size_t(3));

	const Archetype Brute = Archetype::Brute();
	SquadView Melee = Facing(4);
	for (MemberView& Each : Melee.Members) { Each.Kind = &Brute; Each.bHasGun = false; Each.bHasMelee = true; }
	const SquadPlan Charge = PlanSquad(Melee, Tactic::None, 0.0);
	EXPECT_EQ(int(Charge.Choice), int(Tactic::Push));
	EXPECT_EQ(CountOf(Charge, Role::Suppress), 0);
	EXPECT(CountOf(Charge, Role::Rush) >= 2);
}

TEST(RolesAndTacticsDoNotFlickerWhenTheSituationWobbles)
{
	Random Dice(11);
	SquadView View = Facing(6);
	View.Enemies = 2;
	View.TargetStill = 10.0;
	View.Shelter = 0.8;
	Tactic Current = Tactic::None;
	double Since = 0.0;
	int TacticChanges = 0;
	int RoleChanges = 0;
	for (int Step = 0; Step < 120; ++Step)
	{
		// Everybody shuffles about, health readings wobble, and the squad keeps being asked.
		for (MemberView& Each : View.Members)
		{
			Each.Position = Each.Position + Vec3{Dice.Range(-60.0, 60.0), Dice.Range(-60.0, 60.0), 0.0};
			Each.Health = Dice.Range(0.85, 1.0);
		}
		View.Shelter = Dice.Range(0.6, 1.0);
		View.Coming = Dice.Range(0.0, 0.4);
		const SquadPlan Plan = PlanSquad(View, Current, Step - Since);
		if (Plan.Choice != Current)
		{
			Current = Plan.Choice;
			Since = Step;
			++TacticChanges;
		}
		for (std::size_t I = 0; I < View.Members.size(); ++I)
		{
			RoleChanges += View.Members[I].Current != Plan.Assignments[I].Task;
			View.Members[I].Current = Plan.Assignments[I].Task;
			View.Members[I].CurrentSide = Plan.Assignments[I].Side;
		}
	}
	EXPECT_EQ(TacticChanges, 1);
	EXPECT(RoleChanges <= 8); // six to begin with
}
