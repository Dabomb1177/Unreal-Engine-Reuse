#include "Core/Random.h"
#include "Arena.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

using namespace arena;

namespace
{
/** A box whose item is gone before the next roll, so a player can roll forever. */
Definition OnlyBox(std::int32_t LuckAfter, std::int32_t SureAfter)
{
	Definition D;
	BoxDef Box;
	Box.Id = "box";
	Box.Entries = {{"common", 50, "", false}, {"plain", 30, "", false}, {"good", 15, "", false}, {"rare", 4, "", true}, {"wonder", 1, "", true}};
	Box.LuckAfter = LuckAfter;
	Box.SureAfter = SureAfter;
	Box.SpinSeconds = 1;
	Box.OwnerSeconds = 1;
	Box.TeamSeconds = 0;
	D.Boxes.push_back(Box);
	Offer(D, "box", "10", {RollBox("box")});
	return D;
}
}

TEST(BoxOddsMatchWhatIsReported)
{
	const int Rolls = 100'000 * Heavy;
	for (const bool bPity : {false, true})
	{
		Match M(OnlyBox(bPity ? 10 : 0, bPity ? 25 : 0), 12345);
		const std::int32_t A = M.Join("a", HighestPoints / 2);
		// Every roll is compared with the odds that were reported just before it.
		std::vector<double> Expected(5), Variance(5), Seen(5);
		int Longest = 0, Dry = 0, Rare = 0;
		double Now = 0;
		for (int N = 0; N < Rolls; ++N)
		{
			M.E.Advance(Now += 10);
			const BoxOdds Odds = M.E.GetOdds(A, 0);
			for (std::size_t I = 0; I < 5; ++I)
			{
				Expected[I] += Odds.Entries[I].Chance;
				Variance[I] += Odds.Entries[I].Chance * (1 - Odds.Entries[I].Chance);
			}
			const std::int32_t Item = M.E.Purchase(A, 0, 0, 0, Now).BoxItem;
			REQUIRE(Item >= 0);
			++Seen[std::size_t(Item)];
			Dry = Item >= 3 ? 0 : Dry + 1;
			Rare += Item >= 3;
			Longest = std::max(Longest, Dry);
			if (N % 1000 == 0)
			{
				Events Ignored;
				M.E.TakeEvents(Ignored);
			}
		}
		double Worst = 0;
		for (std::size_t I = 0; I < 5; ++I)
		{
			Worst = std::max(Worst, std::fabs(Seen[I] - Expected[I]) / std::sqrt(Variance[I]));
		}
		M.E.Advance(Now + 10);
		const double Share = M.E.RareShare(A, 0);
		std::printf("%d rolls %s: at worst %.2f standard deviations off, rare %.4f of rolls, theory %.4f, longest run without %d\n", Rolls,
			bPity ? "with protection" : "plain", Worst, double(Rare) / Rolls, Share, Longest);
		EXPECT(Worst < 4.5);
		EXPECT_NEAR(double(Rare) / Rolls, Share, 4.5 * std::sqrt(Share / Rolls));
		if (bPity)
		{
			EXPECT(Longest == 25 || (Longest < 25 && Longest > 15));
			EXPECT(Share > 0.05);
		}
		else
		{
			EXPECT_NEAR(Share, 0.05, 1e-9);
			EXPECT(Longest > 80); // what the protection is for
		}
	}
}

TEST(ProtectionRaisesExactlyTheRareWeights)
{
	Match M(OnlyBox(3, 6), 8);
	const std::int32_t A = M.Join("a", 100'000);
	double Now = 0;
	std::set<int> Checked;
	int Dry = 0;
	for (int N = 0; N < 3000; ++N)
	{
		M.E.Advance(Now += 10);
		const BoxOdds Odds = M.E.GetOdds(A, 0);
		const std::uint64_t Luck = Dry < 3 ? 1 : std::uint64_t(Dry - 1);
		EXPECT_EQ(Odds.Entries[3].Weight, 4 * Luck);
		EXPECT_EQ(Odds.Entries[4].Weight, Luck);
		EXPECT_EQ(Odds.Entries[0].Weight, Dry >= 6 ? 0u : 50u);
		EXPECT_EQ(Odds.Total, Dry >= 6 ? 5 * Luck : 95 + 5 * Luck);
		Checked.insert(Dry);
		Dry = M.E.Purchase(A, 0, 0, 0, Now).BoxItem >= 3 ? 0 : Dry + 1;
	}
	EXPECT_EQ(Checked.size(), std::size_t(7));
}

TEST(TheBoxNeverOffersWhatThePlayerHasOrMayNotHave)
{
	Definition D = Classic();
	D.Items[7].MostPerTeam = 1; // the ray gun
	D.Boxes.push_back(D.Boxes[0]);
	D.Boxes[1].Id = "box2";
	D.Boxes[1].Entries[8].Condition = "round >= 5"; // the arc gun
	D.Boxes[0].MoveChance = D.Boxes[1].MoveChance = 0;
	Offer(D, "box2", "10", {RollBox("box2")});
	Match M(D, 3);
	Random Dice{5};
	std::int32_t P[3];
	for (int N = 0; N < 3; ++N)
	{
		P[N] = M.Join("p" + std::to_string(N), HighestPoints / 3);
	}
	double Now = 0;
	int Rolls = 0, RayGuns = 0;
	for (int N = 0; N < 5000 * Heavy; ++N)
	{
		Now += double(Dice.Below(8));
		const std::int32_t Who = P[Dice.Below(3)];
		if (Dice.Below(100) == 0)
		{
			M.E.TakeItem(Who, std::int32_t(Dice.Below(M.E.GetRules().Items.size())), 1, Now);
		}
		if (Dice.Below(3) > 0)
		{
			M.E.PickUp(Who, std::int32_t(Dice.Below(2)), 0, Now);
			continue;
		}
		M.E.Advance(Now); // items nobody took are gone before the roll
		const std::vector<Holding> Before = M.E.GetBuyer(Who).Items;
		const std::int32_t Item = M.E.Purchase(Who, M.Offer(Dice.Below(2) ? "box" : "box2"), 0, 0, Now).BoxItem;
		if (Item >= 0)
		{
			++Rolls;
			EXPECT(Before[std::size_t(Item)].Count + Before[std::size_t(Item)].Reserved < M.E.GetRules().Items[std::size_t(Item)].Most);
			EXPECT(M.E.GetBox(1).Item != M.Item("arc_gun"));
		}
		int Guns = 0;
		for (int Each = 0; Each < 3; ++Each)
		{
			const Holding& H = M.E.GetBuyer(P[Each]).Items[std::size_t(M.Item("ray_gun"))];
			Guns += H.Count + H.Reserved;
		}
		EXPECT(Guns <= 1);
		RayGuns += Guns;
	}
	EXPECT(Rolls > 500 && RayGuns > 100);

	// Nothing left to roll is a refusal, not a free roll or a lost price.
	Definition Few;
	BoxDef Box;
	Box.Id = "box";
	Box.Entries = {{"one", 1, "", false}, {"none", 0, "", false}};
	Few.Boxes.push_back(Box);
	Offer(Few, "box", "10", {RollBox("box")});
	Match F(Few);
	const std::int32_t A = F.Join("a", 100);
	EXPECT_EQ(F.Buy(A, "box", 0), Refusal::None);
	EXPECT_EQ(F.E.PickUp(A, 0, 0, 5).Why, Refusal::None);
	EXPECT_EQ(F.Buy(A, "box", 6), Refusal::BoxEmpty);
	EXPECT_EQ(F.Balance(A), 90);
}

TEST(OnlyTheBuyerThenTheTeamMayTakeTheItem)
{
	Definition D = Classic(); // spins 4 s, then 8 s for the buyer, then 4 s for everyone
	D.Boxes[0].MoveChance = 0;
	Match M(D);
	const std::int32_t A = M.Join("a", 10'000), B = M.Join("b", 10'000);
	const auto Roll = [&](double Now) { return M.E.Purchase(A, M.Offer("box"), 0, 0, Now).BoxItem; };
	std::int32_t Item = Roll(100);
	EXPECT_EQ(M.Buy(B, "box", 101), Refusal::BoxBusy);
	EXPECT_EQ(M.E.PickUp(A, 0, 0, 103.9).Why, Refusal::BoxNotReady);
	EXPECT_EQ(M.E.PickUp(B, 0, 0, 111.9).Why, Refusal::NotYours);
	EXPECT_EQ(M.E.PickUp(B, 0, 0, 112).BoxItem, Item);
	EXPECT_EQ(M.E.GetBuyer(B).Items[std::size_t(Item)].Count, 1);
	EXPECT_EQ(M.E.GetBuyer(A).Items[std::size_t(Item)].Reserved, 0);
	EXPECT_EQ(M.E.PickUp(A, 0, 0, 112).Why, Refusal::NothingThere);

	Item = Roll(200);
	EXPECT_EQ(M.E.PickUp(A, 0, 0, 215.99).Why, Refusal::None);
	Item = Roll(300);
	EXPECT_EQ(M.E.PickUp(A, 0, 0, 316).Why, Refusal::NothingThere); // too late, it is gone
	EXPECT_EQ(M.E.GetBox(0).Phase, BoxPhase::Ready);

	Item = Roll(400);
	M.E.RemovePlayer(A, 402); // nobody has to wait for a player who left
	EXPECT_EQ(M.E.PickUp(B, 0, 0, 403).Why, Refusal::BoxNotReady);
	const Refusal Why = M.E.PickUp(B, 0, 0, 404).Why;
	EXPECT(Why == Refusal::None || Why == Refusal::AlreadyOwned);
}

TEST(TheBoxMovesOnlyWhereItCanBeReached)
{
	Definition D = Classic();
	D.Boxes[0].MoveChance = 0.5;
	D.Boxes[0].MoveAfter = 3;
	Match M(D, 17);
	const std::int32_t A = M.Join("a", HighestPoints / 2);
	double Now = 0;
	for (int N = 0; N < 50; ++N)
	{
		EXPECT(!M.E.Purchase(A, M.Offer("box"), 0, 0, Now += 50).bBoxLeft); // the other places are locked
	}
	for (const char* Name : {"door_lobby", "door_yard", "door_garage"})
	{
		EXPECT_EQ(M.Buy(A, Name, Now), Refusal::None);
	}
	const double Chance = M.E.GetOdds(A, 0).MoveChance;
	EXPECT_EQ(Chance, 0.5);
	double Sum = 0;
	for (const BoxOdds::Entry& Entry : M.E.GetOdds(A, 0).Entries)
	{
		Sum += Entry.Chance;
	}
	EXPECT_NEAR(Sum + Chance, 1, 1e-12);
	std::map<std::int32_t, int> Places;
	int Moves = 0, Here = 0, Chances = 0;
	for (int N = 0; N < 4000; ++N)
	{
		Now += 50;
		const std::int32_t Place = M.E.GetBox(0).Place;
		const Points Before = M.Balance(A);
		const Outcome Result = M.E.Purchase(A, M.Offer("box"), 0, 0, Now);
		EXPECT_EQ(Result.Why, Refusal::None);
		Chances += Here >= 3 || Moves == 0;
		if (Result.bBoxLeft)
		{
			EXPECT(Here >= 3 || Moves == 0);
			EXPECT_EQ(M.Balance(A), Before);
			EXPECT_EQ(M.Buy(A, "box", Now + 9), Refusal::BoxMoving);
			M.E.Advance(Now + 10);
			EXPECT(M.E.GetBox(0).Place != Place);
			++Places[M.E.GetBox(0).Place];
			++Moves;
			Here = 0;
		}
		else
		{
			EXPECT_EQ(M.Balance(A), Before - 950);
			++Here;
		}
	}
	EXPECT_EQ(Places.size(), std::size_t(2)); // never the lab, which is still locked
	EXPECT_NEAR(double(Moves) / Chances, 0.5, 0.06);
	EXPECT(M.E.GetLedger().IsBalanced());
}
