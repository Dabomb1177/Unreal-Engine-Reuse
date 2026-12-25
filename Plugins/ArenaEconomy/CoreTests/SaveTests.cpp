#include "Core/Random.h"
#include "Arena.h"

#include <algorithm>
#include <cmath>

using namespace arena;

namespace
{
/** A match in the middle of everything: open doors, a shared payment, a rolled box and cooldowns. */
Match Busy(const Definition& D)
{
	Match M(D, 42);
	const std::int32_t A = M.Join("a", 50'000, 10), B = M.Join("b", 3000, 10);
	for (const char* Name : {"door_lobby", "door_yard", "door_garage", "door_power", "power_switch", "perk_health", "wall_smg", "wall_rifle", "upgrade", "trap_yard"})
	{
		EXPECT_EQ(M.Buy(A, Name, 20), Refusal::None);
	}
	EXPECT_EQ(M.Buy(B, "gate", 21, 700), Refusal::None);
	EXPECT_EQ(M.E.Purchase(A, M.Offer("box"), 0, 5, 22).Why, Refusal::None);
	M.E.Earn(A, M.E.GetRules().FindEarning("repair"), 0, 22);
	M.E.StartRound(4, 22);
	M.E.Earn(B, M.E.GetRules().FindEarning("repair"), 0, 22);
	return M;
}

Definition WithGate()
{
	Definition D = Classic();
	Offer(D, "gate", "3000", {Open("gate")}).bShared = true;
	return D;
}
}

TEST(ASaveBringsEverythingBack)
{
	const Definition D = WithGate();
	Match M = Busy(D);
	const std::vector<std::uint8_t> Bytes = M.E.Save();
	const std::string Rolled = M.E.GetRules().Source().Items[std::size_t(M.E.GetBox(0).Item)].Id;

	Match N(D, 1);
	std::vector<std::string> Notes;
	const std::int32_t Stranger = N.Join("z", 777, 1000), B = N.Join("b", 5, 1000); // b is here already, a comes later
	EXPECT(N.E.Restore(Bytes, 1000, Notes));
	EXPECT(Notes.empty());
	EXPECT_EQ(N.E.GetState().Round, 4);
	EXPECT_EQ(N.Balance(Stranger), 500);
	EXPECT_EQ(N.Balance(B), 2310); // 3000, less 700 set aside, plus one repair
	EXPECT_EQ(N.E.GetLedger().Held(B), 700);
	const std::int32_t A = N.E.AddPlayer("a", 1000);
	EXPECT_EQ(N.Balance(A), M.Balance(0));
	EXPECT_EQ(N.E.LastRequest(A), 5u);
	EXPECT(N.IsOpen("door_power") && !N.IsOpen("door_cellar"));
	EXPECT_EQ(N.Count(A, "health") + N.Count(A, "smg") + N.Count(A, "rifle"), 3);
	EXPECT_EQ(N.Level(A, "rifle"), 2);
	EXPECT_EQ(N.E.GetBuyer(A).Held, N.Item("rifle"));
	EXPECT(N.E.GetState().Reached[std::size_t(N.E.GetRules().Find(Reading::Reachable, "power_room"))]);
	EXPECT_EQ(N.Buy(A, "trap_yard", 1057.9), Refusal::CoolingDown); // 58 s were left
	EXPECT_EQ(N.Buy(A, "gate", 1000), Refusal::None);
	EXPECT_EQ(N.Balance(B), 2310);
	EXPECT(N.E.GetLedger().IsBalanced());
	Match Again(D, 9);
	EXPECT(Again.E.Restore(Bytes, 0, Notes));
	EXPECT_EQ(Again.E.AddPlayer("a", 3.9), 0);
	EXPECT_EQ(Again.E.PickUp(0, 0, 0, 3.9).Why, Refusal::BoxNotReady);
	const Refusal Why = Again.E.PickUp(0, 0, 0, 4).Why;
	EXPECT(Why == Refusal::None);
	EXPECT(Again.Count(0, Rolled) >= 1);
}

TEST(TheSameSaveContinuesTheSameWay)
{
	const Definition D = WithGate();
	Match M = Busy(D);
	std::vector<std::string> Notes;
	Match One(D, 1), Two(D, 2); // other seeds: the state of the dice is part of the save
	EXPECT(One.E.Restore(M.E.Save(), 50, Notes) && Two.E.Restore(M.E.Save(), 5000, Notes));
	EXPECT(One.E.Save() == Two.E.Save());
	const std::int32_t A = One.E.AddPlayer("a", 50);
	EXPECT_EQ(Two.E.AddPlayer("a", 5000), A);
	for (int N = 1; N < 40; ++N)
	{
		const Outcome First = One.E.Purchase(A, One.Offer("box"), 0, 0, 50 + N * 20);
		const Outcome Second = Two.E.Purchase(A, Two.Offer("box"), 0, 0, 5000 + N * 20);
		EXPECT_EQ(First.BoxItem, Second.BoxItem);
		EXPECT_EQ(First.bBoxLeft, Second.bBoxLeft);
	}
	EXPECT(One.E.Save() == Two.E.Save());
}

TEST(ASaveSurvivesAChangedDefinition)
{
	Match M = Busy(WithGate());
	Definition D = WithGate();
	std::erase_if(D.Items, [](const ItemDef& I) { return I.Id == "smg"; });
	std::erase_if(D.Offers, [](const OfferDef& O) { return O.Id == "wall_smg" || O.Id == "gate"; });
	std::erase_if(D.Boxes[0].Entries, [](const BoxEntryDef& E) { return E.Item == "smg"; });
	std::reverse(D.Items.begin(), D.Items.end());
	std::reverse(D.Offers.begin(), D.Offers.end());
	D.Settings.MostPoints = 2500;
	Match N(D);
	std::vector<std::string> Notes;
	EXPECT(N.E.Restore(M.E.Save(), 0, Notes));
	EXPECT(Notes.size() >= 3);
	const std::int32_t A = N.E.AddPlayer("a", 0), B = N.E.AddPlayer("b", 0);
	EXPECT_EQ(N.Balance(A), 2500);
	EXPECT_EQ(N.Balance(B), 2500); // the shared offer is gone, so the 700 came back, up to the new limit
	EXPECT_EQ(N.Level(A, "rifle"), 2);
	EXPECT_EQ(N.Count(A, "health"), 1);
	EXPECT(N.E.GetLedger().IsBalanced());
}

TEST(DamagedSavesAreRefusedAndForgedOnesAreHarmless)
{
	const Definition D = WithGate();
	Match M = Busy(D);
	const std::vector<std::uint8_t> Good = M.E.Save();
	Random Dice{31};
	Match N(D);
	N.Join("a", 123);
	const std::vector<std::uint8_t> Before = N.E.Save();
	std::vector<std::string> Notes;
	for (std::size_t Size = 0; Size < Good.size(); Size += 1 + Good.size() / 200)
	{
		EXPECT(!N.E.Restore({Good.begin(), Good.begin() + std::ptrdiff_t(Size)}, 0, Notes));
	}
	for (int Try = 0; Try < 300; ++Try)
	{
		std::vector<std::uint8_t> Bad = Good;
		Bad[Dice.Below(Bad.size())] ^= std::uint8_t(1 + Dice.Below(255));
		EXPECT(!N.E.Restore(Bad, 0, Notes));
	}
	EXPECT(N.E.Save() == Before);

	// With a corrected checksum the contents are hostile. Whatever loads must still be a legal match.
	int Loaded = 0;
	for (int Try = 0; Try < 500 * Heavy; ++Try)
	{
		std::vector<std::uint8_t> Bad = Good;
		for (std::uint64_t Changes = 1 + Dice.Below(4); Changes > 0; --Changes)
		{
			Bad[8 + Dice.Below(Bad.size() - 16)] = Dice.Below(2) ? std::uint8_t(Dice.Below(256)) : 0xFF;
		}
		std::uint64_t Hash = 14695981039346656037ull;
		for (std::size_t At = 0; At + 8 < Bad.size(); ++At)
		{
			Hash = (Hash ^ Bad[At]) * 1099511628211ull;
		}
		for (std::size_t At = 0; At < 8; ++At)
		{
			Bad[Bad.size() - 8 + At] = std::uint8_t(Hash >> (8 * At));
		}
		Match F(D);
		Notes.clear();
		if (!F.E.Restore(Bad, 0, Notes))
		{
			continue;
		}
		++Loaded;
		REQUIRE(F.E.GetLedger().IsBalanced());
		const std::int32_t A = F.E.AddPlayer("a", 0);
		for (double Now = 0; Now < 100 && A >= 0; Now += 9)
		{
			F.E.Purchase(A, std::int32_t(Dice.Below(F.E.GetRules().Offers.size())), 0, 0, Now);
			F.E.PickUp(A, 0, 0, Now + 5);
			F.E.StartRound(2, Now);
		}
		REQUIRE(F.E.GetLedger().IsBalanced());
		for (std::int32_t P = 0; P < std::int32_t(F.E.NumPlayers()); ++P)
		{
			REQUIRE(F.Balance(P) >= 0 && F.Balance(P) <= HighestPoints);
			for (std::size_t I = 0; I < F.E.GetRules().Items.size(); ++I)
			{
				const Holding& H = F.E.GetBuyer(P).Items[I];
				REQUIRE(H.Count >= 0 && H.Count <= F.E.GetRules().Items[I].Most && H.Level <= F.E.GetRules().Source().Items[I].HighestLevel);
			}
		}
		F.E.Save();
	}
	EXPECT(Loaded > 200);
	std::printf("a save of %zu bytes; %d forged ones loaded and stayed legal\n", Good.size(), Loaded);
}
