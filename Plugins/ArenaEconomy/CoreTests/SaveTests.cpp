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
	EXPECT_EQ(Notes.size(), std::size_t(3));
	for (const char* Text : {"item 'smg'", "offer 'wall_smg'", "offer 'gate'"})
	{
		EXPECT(std::any_of(Notes.begin(), Notes.end(), [Text](const std::string& Note) { return Note.find(Text) != std::string::npos; }));
	}
	const std::int32_t A = N.E.AddPlayer("a", 0), B = N.E.AddPlayer("b", 0);
	EXPECT_EQ(N.Balance(A), 2500);
	EXPECT_EQ(N.Balance(B), 2500); // the shared offer is gone, so the 700 came back, up to the new limit
	EXPECT_EQ(N.Level(A, "rifle"), 2);
	EXPECT_EQ(N.Count(A, "health"), 1);
	EXPECT(N.E.GetLedger().IsBalanced());
}

namespace
{
/** A piece of the map that is loaded while playing. */
Definition Annex()
{
	Definition More;
	Door(More, "door_annex", "lobby", "annex", "500");
	Offer(More, "wall_annex", "100", {Give("annex_gun")}, {"annex"}).PlayerCooldown = 60;
	OfferDef& Rare = Offer(More, "relic", "100", {Give("relic")}, {"annex"});
	Rare.Stock = 5;
	Rare.LimitPerPlayer = 2;
	Item(More, "relic", "", 9);
	More.Variables = {Variable("annex_power")};
	Offer(More, "annex_switch", "0", {Set("annex_power", 1)});
	Offer(More, "annex_trap", "0", {Set("annex_trap", 1, 100)});
	BoxDef Box;
	Box.Id = "annex_box";
	Box.Entries = {{"annex_gun", 1, "", false}, {"annex_star", 0, "", true}};
	Box.Places = {{"one", ""}, {"two", ""}};
	Box.MoveAfter = 1;
	Box.MoveChance = 1;
	More.Boxes = {Box};
	Offer(More, "annex_box", "100", {RollBox("annex_box")});
	return More;
}
}

TEST(TheStateOfThingsThatAreLoadedLaterIsKept)
{
	std::vector<std::string> Problems;
	Match M(Classic());
	const std::int32_t A = M.Join("a", 10'000);
	EXPECT(M.E.Extend(Annex(), Problems));
	const std::int32_t Box = M.E.GetRules().FindBox("annex_box");
	EXPECT_EQ(M.Buy(A, "annex_box", 0), Refusal::None);
	M.E.Advance(50); // nobody took the item
	EXPECT(M.E.Purchase(A, M.Offer("annex_box"), 0, 0, 50).bBoxLeft);
	M.E.Advance(100);
	EXPECT_EQ(M.E.GetBox(Box).Place, 1);
	for (const char* Name : {"door_lobby", "door_annex", "wall_annex", "relic", "relic", "annex_switch", "annex_trap"})
	{
		EXPECT_EQ(M.Buy(A, Name, 100), Refusal::None);
	}
	EXPECT_EQ(M.E.GetBuyer(A).Held, -1);
	EXPECT_EQ(M.Buy(A, "wall_annex", 110), Refusal::CoolingDown);

	// The save is loaded before that piece of the map is there, and saved again in between.
	Match Later(Classic());
	EXPECT(Later.E.Restore(M.E.Save(), 1000, Problems));
	Later.E.Advance(1020);
	Match N(Classic());
	EXPECT(N.E.Restore(Later.E.Save(), 0, Problems));
	EXPECT_EQ(N.E.AddPlayer("a", 0), A);
	EXPECT_EQ(N.Balance(A), M.Balance(A));
	N.E.Advance(10);
	Problems.clear();
	EXPECT(N.E.Extend(Annex(), Problems));
	EXPECT(N.IsOpen("door_annex"));
	EXPECT(N.E.GetState().Reached[std::size_t(N.E.GetRules().Find(Reading::Reachable, "annex"))]);
	EXPECT_EQ(N.Count(A, "relic"), 2);
	EXPECT_EQ(N.Count(A, "annex_gun"), 1);
	EXPECT_EQ(N.Buy(A, "relic", 10), Refusal::PlayerLimit);
	EXPECT_EQ(N.E.GetState().Stock[std::size_t(N.Offer("relic"))], 3);
	EXPECT_EQ(N.Buy(A, "annex_switch", 10), Refusal::NothingToGain);
	EXPECT_EQ(N.E.GetBox(N.E.GetRules().FindBox("annex_box")).Place, 1);
	// 50 of the 60 and 90 of the 100 seconds were left, and 30 have passed since.
	EXPECT_NEAR(N.E.GetQuote(A, N.Offer("wall_annex"), 10).ReadyAt, 30, 1e-6);
	const std::size_t Trap = std::size_t(N.E.GetRules().Find(Reading::Variable, "annex_trap"));
	N.E.Advance(69);
	EXPECT_EQ(N.E.GetState().Variables[Trap], 1);
	N.E.Advance(71);
	EXPECT_EQ(N.E.GetState().Variables[Trap], 0);

	// Someone new who gets the place of the player who left gets none of it.
	Definition Small = Classic();
	Small.Settings.RememberedPlayers = 1;
	Match One(Small);
	EXPECT(One.E.Restore(M.E.Save(), 0, Problems));
	EXPECT_EQ(One.E.AddPlayer("z", 1), 0);
	EXPECT(One.E.Extend(Annex(), Problems));
	EXPECT_EQ(One.Count(0, "relic"), 0);
	EXPECT_EQ(One.Buy(0, "relic", 1), Refusal::None);
	EXPECT(One.IsOpen("door_annex"));
}

TEST(WhatWasSoldStaysSoldWhenTheStockChanges)
{
	Definition D;
	OfferDef& Rare = Offer(D, "rare", "0", {Give("rare")});
	Rare.Stock = 3;
	Item(D, "rare", "", 100);
	Match M(D);
	const std::int32_t A = M.Join("a", 0);
	const auto CanBuy = [&](std::int32_t Stock)
	{
		D.Offers[0].Stock = Stock;
		Match N(D);
		std::vector<std::string> Problems;
		EXPECT(N.E.Restore(M.E.Save(), 0, Problems));
		EXPECT(M.E.Configure(D, Problems));
		EXPECT_EQ(N.E.GetState().Stock[0], M.E.GetState().Stock[0]);
		int Sold = 0;
		for (N.E.AddPlayer("a", 0); Sold < 50 && N.Buy(0, "rare") == Refusal::None; ++Sold)
		{
		}
		return Sold;
	};
	EXPECT_EQ(M.Buy(A, "rare") == Refusal::None && M.Buy(A, "rare") == Refusal::None, true);
	EXPECT_EQ(CanBuy(3), 1);
	EXPECT_EQ(CanBuy(5), 3);
	EXPECT_EQ(CanBuy(1), 0);
	EXPECT_EQ(CanBuy(0), 50); // unlimited
	EXPECT_EQ(CanBuy(6), 4);
}

TEST(LoadingDoesNotDecideWhoIsForgottenFirst)
{
	Definition D = Classic();
	D.Settings.RememberedPlayers = 3;
	Match M(D);
	M.Join("a", 1000);
	M.Join("b", 2000);
	M.E.RemovePlayer(1, 100); // left just now
	const std::vector<std::uint8_t> Bytes = M.E.Save();
	M.Join("c", 3000, 101);
	M.E.RemovePlayer(2, 102);
	std::vector<std::string> Notes;
	EXPECT(M.E.Restore(Bytes, 200, Notes));
	EXPECT_EQ(M.E.AddPlayer("d", 201), 2); // c is not in the save, so nothing of theirs is lost
	EXPECT_EQ(M.Balance(M.E.AddPlayer("b", 202)), 2000);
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
