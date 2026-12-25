#include "Core/Random.h"
#include "Arena.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>

using namespace arena;

namespace
{
/** Definitions with everything that several players can fight over. */
Definition Contested()
{
	Definition D = Classic();
	Offer(D, "gate", "3000", {Open("gate"), Set("power", 1)}).bShared = true;
	Offer(D, "vault", "1000 * round", {TeamGive("monkey")}).bShared = true;
	OfferDef& Rare = Offer(D, "last_one", "300", {Give("relic")});
	Rare.Stock = 3;
	Rare.bRestockEachRound = true;
	Offer(D, "single", "200", {Give("medal")}).LimitPerPlayer = 1;
	Offer(D, "gate_alone", "2500", {Open("gate"), Set("power", 1)});
	Item(D, "relic", "", 100);
	return D;
}
}

TEST(EveryRefusalHasItsReason)
{
	Definition D = Contested();
	Offer(D, "broken", "1 / (round - 1)", {Give("medal")});
	Offer(D, "trade", "10", {Take("relic", 2), Give("medal")});
	OfferDef& Slow = Offer(D, "slow", "1", {Add("trap", 1)});
	Slow.PlayerCooldown = 5;
	Slow.TeamCooldown = 1;
	Match M(D);
	const std::int32_t A = M.Join("a", 100'000), B = M.Join("b", 100);
	EXPECT_EQ(M.Buy(A, "perk_health"), Refusal::ConditionNotMet);
	EXPECT_EQ(M.Buy(B, "door_lobby"), Refusal::NotEnoughPoints);
	EXPECT_EQ(M.Buy(A, "door_lobby", 0, 749), Refusal::PriceChanged);
	EXPECT_EQ(M.Buy(A, "door_lobby", 0, 750), Refusal::None);
	EXPECT_EQ(M.Buy(A, "door_lobby"), Refusal::AlreadyOpen);
	EXPECT_EQ(M.Buy(A, "power_switch"), Refusal::None);
	EXPECT_EQ(M.Buy(A, "power_switch"), Refusal::NothingToGain);
	EXPECT_EQ(M.Buy(A, "upgrade"), Refusal::NothingHeld);
	EXPECT_EQ(M.Buy(A, "broken"), Refusal::PriceInvalid);
	EXPECT_EQ(M.Buy(A, "trade"), Refusal::MissingItem);
	EXPECT_EQ(M.Buy(A, "single"), Refusal::None);
	EXPECT_EQ(M.Buy(A, "single"), Refusal::PlayerLimit);
	for (int N = 0; N < 3; ++N)
	{
		EXPECT_EQ(M.Buy(A, "last_one"), Refusal::None);
	}
	EXPECT_EQ(M.Buy(A, "last_one"), Refusal::SoldOut);
	M.E.StartRound(2, 0);
	EXPECT_EQ(M.Buy(A, "last_one"), Refusal::None);
	EXPECT_EQ(M.Buy(A, "slow", 10), Refusal::None);
	EXPECT_EQ(M.Buy(A, "slow", 12), Refusal::CoolingDown);
	EXPECT_EQ(M.E.GetQuote(A, M.Offer("slow"), 12).ReadyAt, 15.0);
	EXPECT_EQ(M.Buy(B, "slow", 10.5), Refusal::None); // time never runs backwards: this is 12
	EXPECT_EQ(M.Buy(A, "slow", 15), Refusal::None);
	for (const char* Perk : {"perk_health", "perk_reload", "perk_speed", "perk_revive"})
	{
		EXPECT_EQ(M.Buy(A, Perk, 20), Refusal::None);
	}
	EXPECT_EQ(M.Buy(A, "perk_health", 20), Refusal::AlreadyOwned);
	EXPECT_EQ(M.Buy(A, "perk_carry", 20), Refusal::SlotsFull);
	EXPECT_EQ(M.E.Purchase(7, 0, 0, 0, 20).Why, Refusal::UnknownPlayer);
	EXPECT_EQ(M.E.Purchase(-1, 0, 0, 0, 20).Why, Refusal::UnknownPlayer);
	EXPECT_EQ(M.E.Purchase(A, 9999, 0, 0, 20).Why, Refusal::UnknownOffer);
	EXPECT_EQ(M.E.Purchase(A, 0, -5, 0, 20).Why, Refusal::BadRequest);
	EXPECT_EQ(M.E.Purchase(A, 0, INT64_MAX, 0, 20).Why, Refusal::BadRequest);
	EXPECT_EQ(M.E.Withdraw(A, M.Offer("gate"), 0, 20).Why, Refusal::NothingPaid);
	EXPECT_EQ(M.E.PickUp(A, 0, 0, std::nan("")).Why, Refusal::NothingThere);
	EXPECT(M.E.GetLedger().IsBalanced());
}

TEST(ARefusedPurchaseChangesNothingAtAll)
{
	Definition D = Classic();
	Offer(D, "bundle", "100", {Give("monkey"), Set("trap", 5), Open("door_lab"), Take("pistol"), Upgrade("weapon")});
	Match M(D);
	const std::int32_t A = M.Join("a", 5000);
	M.E.GiveItem(A, M.Item("smg"), 1, 0);
	const std::vector<std::uint8_t> Before = M.E.Save();
	Events Happened;
	M.E.TakeEvents(Happened);
	EXPECT_EQ(M.Buy(A, "bundle"), Refusal::MissingItem);
	EXPECT(M.E.Save() == Before);
	M.E.TakeEvents(Happened);
	EXPECT(Happened.empty());
	M.E.GiveItem(A, M.Item("pistol"), 1, 0);
	EXPECT_EQ(M.Buy(A, "bundle"), Refusal::None); // the pistol goes, so the smg is held and upgraded
	EXPECT_EQ(M.Level(A, "smg"), 2);
	EXPECT_EQ(M.Count(A, "pistol"), 0);
	EXPECT(M.IsOpen("door_lab"));
	EXPECT_EQ(M.Balance(A), 4900);
}

TEST(ARepeatedRequestIsAnsweredButNotCarriedOut)
{
	Match M(Classic());
	const std::int32_t A = M.Join("a", 10'000);
	const std::int32_t Box = M.Offer("box"), Wall = M.Offer("wall_carbine");
	const Outcome First = M.E.Purchase(A, Box, 0, 1, 0);
	EXPECT_EQ(First.Why, Refusal::None);
	EXPECT_EQ(M.Balance(A), 9050);
	for (double Now : {0.0, 1.0, 100.0})
	{
		const Outcome Again = M.E.Purchase(A, Box, 0, 1, Now);
		EXPECT(Again.bRepeated);
		EXPECT_EQ(Again.BoxItem, First.BoxItem); // no second roll
		EXPECT_EQ(Again.Purchase, First.Purchase);
		EXPECT_EQ(M.Balance(A), 9050);
	}
	EXPECT_EQ(M.E.Purchase(A, Wall, 0, 1, 100).Why, Refusal::RequestReused);
	EXPECT_EQ(M.E.Withdraw(A, Box, 1, 100).Why, Refusal::RequestReused);
	EXPECT(M.E.IsRepeat(A, 1) && !M.E.IsRepeat(A, 2) && !M.E.IsRepeat(A, 0));
	// A refusal is remembered too: the retry of a player who had no points must not go through later.
	M.E.TakePoints(A, 9050, "test", 100);
	EXPECT_EQ(M.E.Purchase(A, Wall, 0, 2, 100).Why, Refusal::NotEnoughPoints);
	M.E.GivePoints(A, 9000, "test", 100);
	EXPECT_EQ(M.E.Purchase(A, Wall, 0, 2, 100).Why, Refusal::NotEnoughPoints);
	EXPECT_EQ(M.E.Purchase(A, Wall, 0, 500, 100).Why, Refusal::None); // numbers may skip
	EXPECT_EQ(M.E.Purchase(A, Wall, 0, 437, 100).Why, Refusal::None); // and arrive late, but not too late
	EXPECT_EQ(M.E.Purchase(A, Wall, 0, 436, 100).Why, Refusal::StaleRequest);
	EXPECT_EQ(M.E.Purchase(A, Wall, 0, 2, 100).Why, Refusal::NotEnoughPoints); // this answer is still in memory
	EXPECT_EQ(M.E.Purchase(A, Wall, 0, 500 + Economy::MostAhead + 1, 100).Why, Refusal::BadRequest);
	EXPECT_EQ(M.E.Purchase(A, Wall, 0, 4'000'000'000u, 100).Why, Refusal::BadRequest);
	EXPECT_EQ(M.E.Purchase(A, Wall, 0, 501, 100).Why, Refusal::None);
	// What the game refused counts too, or its numbers would run away from the last one that was answered.
	for (std::uint32_t N = 502; N < 502 + 2 * Economy::MostAhead; ++N)
	{
		EXPECT_EQ(M.E.Refuse(A, N, Refusal::TooFar).Why, Refusal::TooFar);
	}
	EXPECT_EQ(M.E.Purchase(A, Wall, 0, 501 + 2 * Economy::MostAhead, 100).Why, Refusal::RequestReused);
	EXPECT_EQ(M.E.Purchase(A, Wall, 0, 502 + 2 * Economy::MostAhead, 100).Why, Refusal::None);
}

/**
 * Four players buy the same scarce things over a network that delays, reorders and repeats. A second
 * economy sees every request once. Both must end in exactly the same state.
 */
TEST(ABadNetworkChangesNothing)
{
	struct Packet { double At; std::int32_t Who; std::uint32_t Request; std::int32_t Kind; std::int32_t Index; Points Offered; };
	int Delivered = 0, Repeated = 0, Stale = 0, Accepted = 0;
	for (std::uint64_t Seed = 1; Seed <= std::uint64_t(12 * Heavy); ++Seed)
	{
		const Definition D = Contested();
		Match Real(D, Seed), Ideal(D, Seed);
		Random Dice{Seed * 77};
		std::vector<Packet> Packets;
		const char* const Wanted[] = {"gate", "gate", "vault", "last_one", "single", "gate_alone", "box", "wall_smg", "wall_rifle", "door_lobby", "perk_speed"};
		for (std::int32_t Who = 0; Who < 4; ++Who)
		{
			const std::string Key = "player" + std::to_string(Who);
			EXPECT_EQ(Real.Join(Key, 9000), Who);
			EXPECT_EQ(Ideal.Join(Key, 9000), Who);
			for (std::uint32_t Request = 1; Request <= 150; ++Request)
			{
				Packet P{Request * 0.4, Who, Request, std::int32_t(Dice.Below(8)), Real.Offer(Wanted[Dice.Below(std::size(Wanted))]), 0};
				P.Kind = P.Kind > 2 ? 0 : P.Kind;
				P.Index = P.Kind == 2 ? 0 : P.Index;
				P.Offered = P.Kind == 0 && Dice.Below(2) ? Points(Dice.Below(2000)) : 0;
				const double Sent = P.At;
				for (std::uint64_t Copies = 1 + Dice.Below(3); Copies > 0; --Copies)
				{
					P.At = Sent + double(Dice.Below(1000)) * (Dice.Below(20) == 0 ? 0.05 : 0.001);
					Packets.push_back(P);
				}
			}
		}
		std::stable_sort(Packets.begin(), Packets.end(), [](const Packet& A, const Packet& B) { return A.At < B.At; });
		std::map<std::pair<std::int32_t, std::uint32_t>, Outcome> Answers;
		const auto Send = [](Economy& E, const Packet& P)
		{
			return P.Kind == 0 ? E.Purchase(P.Who, P.Index, P.Offered, P.Request, P.At) :
				P.Kind == 1 ? E.Withdraw(P.Who, P.Index, P.Request, P.At) : E.PickUp(P.Who, 0, P.Request, P.At);
		};
		for (const Packet& P : Packets)
		{
			const Outcome Answer = Send(Real.E, P);
			++Delivered;
			const auto [Known, bNew] = Answers.try_emplace({P.Who, P.Request}, Answer);
			if (bNew)
			{
				const Outcome Expected = Send(Ideal.E, P);
				EXPECT_EQ(Answer.Why, Expected.Why);
				EXPECT_EQ(Answer.Paid, Expected.Paid);
				EXPECT_EQ(Answer.BoxItem, Expected.BoxItem);
				EXPECT(!Answer.bRepeated);
				Accepted += Answer.Why == Refusal::None;
			}
			else if (Answer.Why == Refusal::StaleRequest)
			{
				++Stale;
			}
			else
			{
				++Repeated;
				EXPECT(Answer.bRepeated);
				EXPECT_EQ(Answer.Why, Known->second.Why);
				EXPECT_EQ(Answer.Paid, Known->second.Paid);
				EXPECT_EQ(Answer.BoxItem, Known->second.BoxItem);
			}
		}
		Real.E.Advance(1000);
		Ideal.E.Advance(1000);
		EXPECT(Real.E.Save() == Ideal.E.Save());
		EXPECT(Real.E.GetLedger().IsBalanced());
	}
	std::printf("%d packets, %d repeats answered from memory, %d too old, %d requests carried out\n", Delivered, Repeated, Stale, Accepted);
	EXPECT(Repeated > 5000 * Heavy && Stale > 100 * Heavy && Accepted > 300 * Heavy);
}

TEST(SharedPurchasesReturnWhatIsNotUsed)
{
	Match M(Contested());
	const std::int32_t A = M.Join("a", 2000), B = M.Join("b", 2000), C = M.Join("c", 5000);
	const std::int32_t Gate = M.Offer("gate");
	EXPECT_EQ(M.Buy(A, "gate", 0, 1200), Refusal::None);
	EXPECT_EQ(M.Buy(B, "gate", 0, 900), Refusal::None);
	EXPECT(!M.IsOpen("gate"));
	EXPECT_EQ(M.E.GetQuote(C, Gate, 0).Remaining, 900);
	EXPECT_EQ(M.Buy(A, "gate", 0, 801), Refusal::NotEnoughPoints);
	EXPECT_EQ(M.E.Withdraw(A, Gate, 0, 0).Paid, 1200);
	EXPECT_EQ(M.Balance(A), 2000);
	EXPECT_EQ(M.Buy(A, "gate", 0, 100), Refusal::None);
	M.E.RemovePlayer(B, 1); // leaving returns the 900 to the player who is gone
	EXPECT_EQ(M.Balance(B), 2000);
	EXPECT_EQ(M.E.GetQuote(C, Gate, 1).Remaining, 2900);
	const Outcome Done = M.E.Purchase(C, Gate, 5000, 0, 1); // only the rest is charged
	EXPECT_EQ(Done.Paid, 2900);
	EXPECT(M.IsOpen("gate"));
	EXPECT_EQ(M.Balance(A), 1900);
	EXPECT_EQ(M.E.GetBuyer(A).Bought[std::size_t(Gate)], 1);
	EXPECT_EQ(M.E.GetBuyer(B).Bought[std::size_t(Gate)], 0);
	EXPECT_EQ(M.E.Refund(Done.Purchase, 1), 3000); // everyone who paid gets it back
	EXPECT_EQ(M.Balance(A), 2000);
	EXPECT_EQ(M.Balance(C), 5000);
	EXPECT_EQ(M.E.Refund(Done.Purchase, 1), 0);

	// The same door bought another way makes the shared offer pointless.
	Match N(Contested());
	const std::int32_t D = N.Join("d", 2000), E = N.Join("e", 5000);
	EXPECT_EQ(N.Buy(D, "gate", 0, 1500), Refusal::None);
	EXPECT_EQ(N.Buy(E, "gate_alone"), Refusal::None);
	EXPECT_EQ(N.Balance(D), 2000);

	// A price that falls below what was paid. The last one to pay gets the difference.
	EXPECT_EQ(N.E.GetState().Round, 1);
	N.E.StartRound(3, 0);
	EXPECT_EQ(N.Buy(D, "vault", 0, 1500), Refusal::None);
	EXPECT_EQ(N.Buy(E, "vault", 0, 1000), Refusal::None);
	N.E.StartRound(2, 0);
	EXPECT_EQ(N.E.GetQuote(E, N.Offer("vault"), 0).Remaining, 0);
	const Points Before = N.Balance(E);
	EXPECT_EQ(N.Buy(D, "vault"), Refusal::None);
	EXPECT_EQ(N.Balance(D), 500);
	EXPECT_EQ(N.Balance(E), Before + 500);
	EXPECT_EQ(N.Count(E, "monkey"), 1);
	EXPECT_EQ(N.E.GetLedger().Held(D) + N.E.GetLedger().Held(E), 0);
	EXPECT(N.E.GetLedger().IsBalanced() && M.E.GetLedger().IsBalanced());
}

/** Whatever makes a shared offer pointless returns the parts at once, not only another purchase. */
TEST(PointlessSharedPaymentsAreReturned)
{
	Definition D = Contested();
	Offer(D, "generator", "3000", {Set("power", 1)}).bShared = true;
	Offer(D, "disarm", "3000", {Set("trap", 0)}).bShared = true;
	Offer(D, "badge", "3000", {Give("badge")}).bShared = true;
	Offer(D, "team_ray", "9000", {Give("ray_gun")}).bShared = true;
	for (BoxEntryDef& E : D.Boxes[0].Entries)
	{
		E.Weight = E.Item == "ray_gun" ? 1 : 0;
	}
	std::find_if(D.Items.begin(), D.Items.end(), [](const ItemDef& I) { return I.Id == "ray_gun"; })->bRefill = false;
	Match M(D);
	const std::int32_t A = M.Join("a", 50'000), B = M.Join("b", 5000);
	const auto Variable = [&M](const char* Name) { return M.E.GetRules().Find(Reading::Variable, Name); };
	const auto Held = [&M](std::int32_t Who) { return M.E.GetLedger().Held(Who); };

	EXPECT_EQ(M.Buy(B, "generator", 0, 1000), Refusal::None);
	EXPECT(M.E.SetVariable(Variable("power"), 1, 1)); // the game turned it on by itself
	EXPECT_EQ(Held(B), 0);

	EXPECT_EQ(M.Buy(A, "trap_yard", 2), Refusal::None); // for 30 seconds
	EXPECT_EQ(M.Buy(B, "disarm", 3, 1000), Refusal::None);
	M.E.Advance(31);
	EXPECT_EQ(Held(B), 1000);
	M.E.Advance(32);
	EXPECT_EQ(Held(B), 0);

	EXPECT_EQ(M.Buy(A, "badge", 40, 1000), Refusal::None);
	EXPECT_EQ(M.Buy(B, "badge", 40, 1000), Refusal::None);
	EXPECT_EQ(M.E.GiveItem(A, M.Item("badge"), 1, 41), Refusal::None);
	EXPECT_EQ(Held(A), 1000); // it still helps the other one
	M.E.RemovePlayer(B, 42);
	EXPECT_EQ(Held(A) + Held(B), 0);

	EXPECT_EQ(M.Buy(A, "team_ray", 50, 1000), Refusal::None);
	EXPECT_EQ(M.Buy(A, "box", 50), Refusal::None);
	EXPECT_EQ(M.E.PickUp(A, 0, 0, 55).Why, Refusal::None);
	EXPECT_EQ(Held(A), 0);

	// Nothing sells it any more, which only the game knows.
	EXPECT_EQ(M.Buy(A, "disarm", 60, 1000), Refusal::NothingToGain);
	EXPECT_EQ(M.Buy(A, "gate", 60, 700), Refusal::None);
	EXPECT_EQ(M.Buy(B, "gate", 60, 300), Refusal::UnknownPlayer);
	const std::int32_t C = M.Join("c", 2000);
	EXPECT_EQ(M.Buy(C, "gate", 60, 300), Refusal::None);
	const Points Before = M.Balance(A);
	M.E.ReturnShared(M.Offer("vault"), 61);
	M.E.ReturnShared(-1, 61);
	EXPECT_EQ(Held(A) + Held(C), 1000);
	M.E.ReturnShared(M.Offer("gate"), 61);
	EXPECT_EQ(Held(A) + Held(C), 0);
	EXPECT_EQ(M.Balance(A), Before + 700);
	EXPECT_EQ(M.Balance(C), 2000);
	EXPECT(M.E.GetLedger().IsBalanced());
}

TEST(PointsAreConservedThroughRandomPlay)
{
	const auto Began = std::chrono::steady_clock::now();
	const int Operations = 200'000 * Heavy;
	Definition D = Contested();
	D.Settings.RememberedPlayers = 6;
	D.Settings.MostPoints = 20'000;
	Match M(D, 5);
	Economy& E = M.E;
	Random Dice{11};
	Points Expected = 0; // the sum of all balances, from what the calls and events say
	std::map<std::string, bool> Known;
	std::vector<std::uint64_t> Purchases(64);
	Events Happened;
	double Now = 0;
	std::int32_t Round = 1;
	const auto Sum = [&E]
	{
		Points Result = 0;
		for (std::size_t N = 0; N < E.NumPlayers(); ++N)
		{
			Result += E.GetLedger().Balance(std::int32_t(N));
		}
		return Result;
	};
	for (int N = 0; N < Operations; ++N)
	{
		Now += double(Dice.Below(100)) * 0.01;
		const std::int32_t Who = std::int32_t(Dice.Below(7)) - 1;
		const std::int32_t Index = std::int32_t(Dice.Below(E.GetRules().Offers.size() + 2)) - 1;
		switch (Dice.Below(12))
		{
		case 0:
		{
			const Points Before = Sum();
			E.AddPlayer("key" + std::to_string(Dice.Below(9)), Now); // more people than places
			Expected += Sum() - Before;
			break;
		}
		case 1: E.RemovePlayer(Who, Now); break;
		case 2:
		case 3:
		case 4:
		{
			const Outcome O = E.Purchase(Who, Index, Dice.Below(2) ? Points(Dice.Below(3000)) : 0, 0, Now);
			Expected -= O.Paid;
			if (O.Purchase)
			{
				Purchases[Dice.Below(64)] = O.Purchase;
			}
			break;
		}
		case 5: E.Withdraw(Who, Index, 0, Now); break;
		case 6: E.PickUp(Who, 0, 0, Now); break;
		case 7: Expected += E.Refund(Purchases[Dice.Below(64)], Now); break;
		case 8: Expected -= E.TakePoints(Who, Points(Dice.Below(500)) - 10, "penalty", Now); break;
		case 9: E.ReportHit(Who, 1 + Dice.Below(50), double(Dice.Below(5)), "", Now); break;
		case 10: E.ReportKill(Who, 1 + Dice.Below(50), Dice.Below(2) ? "headshot" : "", Now); break;
		case 11:
			if (Dice.Below(20) == 0)
			{
				E.StartRound(++Round % 40, Now);
				E.ForgetTarget(1 + Dice.Below(50));
			}
			Expected += E.GivePoints(Who, Points(Dice.Below(2000)) - 10, "gift", Now);
			break;
		}
		E.TakeEvents(Happened);
		for (const Event& What : Happened)
		{
			Expected += What.Kind == EventKind::Earned || What.Kind == EventKind::SharedReturned ? What.Amount : 0;
		}
		if (N % 50 == 0 || N + 1 == Operations)
		{
			REQUIRE(Sum() == Expected);
			REQUIRE(E.GetLedger().IsBalanced());
			for (std::int32_t P = 0; P < std::int32_t(E.NumPlayers()); ++P)
			{
				Points Set = 0;
				for (std::int32_t O = 0; O < std::int32_t(E.GetRules().Offers.size()); ++O)
				{
					for (const SharedPayment::Part& Part : E.GetShared(O).Parts)
					{
						Set += Part.Player == P ? Part.Paid : 0;
					}
				}
				REQUIRE(Set == E.GetLedger().Held(P));
				// The world stays legal too: slots, limits and reservations.
				const Buyer& B = E.GetBuyer(P);
				for (std::int32_t S = 0; S < std::int32_t(E.GetRules().Slots.size()); ++S)
				{
					int Used = 0;
					for (const std::int32_t I : E.GetRules().Slots[std::size_t(S)].Items)
					{
						Used += B.Items[std::size_t(I)].Count > 0;
					}
					REQUIRE(Used <= E.GetRules().Places(B, S));
				}
				for (std::size_t I = 0; I < B.Items.size(); ++I)
				{
					REQUIRE(B.Items[I].Count >= 0 && B.Items[I].Reserved >= 0 && B.Items[I].Count <= E.GetRules().Items[I].Most);
					REQUIRE((B.Items[I].Count > 0) == (B.Items[I].Level > 0));
				}
			}
		}
	}
	std::printf("%d random operations in %.0f ms, %lld points created and %lld spent or lost, balanced\n", Operations, Milliseconds(Began),
		(long long)E.GetLedger().Created(), (long long)E.GetLedger().Destroyed());
}

TEST(SlotsReplaceRefuseAndShrink)
{
	Match M(Classic());
	const std::int32_t A = M.Join("a", 100'000);
	M.E.SetVariable(M.E.GetRules().Find(Reading::Variable, "power"), 1, 0);
	M.E.GiveItem(A, M.Item("pistol"), 1, 0);
	EXPECT_EQ(M.Buy(A, "wall_carbine"), Refusal::None);
	EXPECT(M.E.SetHeld(A, M.Item("pistol")));
	EXPECT_EQ(M.Buy(A, "wall_smg"), Refusal::None); // two places: replaces the pistol, which is held
	EXPECT_EQ(M.Count(A, "pistol"), 0);
	EXPECT_EQ(M.Count(A, "carbine"), 1);
	EXPECT_EQ(M.E.GetQuote(A, M.Offer("wall_smg"), 0).Price, 600); // ammunition
	EXPECT_EQ(M.Buy(A, "perk_carry"), Refusal::None);
	EXPECT_EQ(M.Buy(A, "wall_rifle"), Refusal::None);
	EXPECT_EQ(M.Count(A, "carbine") + M.Count(A, "smg") + M.Count(A, "rifle"), 3);
	EXPECT_EQ(M.Buy(A, "upgrade"), Refusal::None);
	EXPECT_EQ(M.E.GetQuote(A, M.Offer("upgrade"), 0).Price, 15'000);
	EXPECT_EQ(M.Buy(A, "upgrade"), Refusal::None);
	EXPECT_EQ(M.Buy(A, "upgrade"), Refusal::FullyUpgraded);
	EXPECT_EQ(M.Level(A, "rifle"), 3);
	EXPECT_EQ(M.E.TakeItem(A, M.Item("carry"), 1, 0), Refusal::None); // losing the perk loses the third weapon
	EXPECT_EQ(M.Count(A, "rifle"), 0);
	EXPECT_EQ(M.Count(A, "carbine") + M.Count(A, "smg"), 2);
	EXPECT_EQ(M.E.GetBuyer(A).Held, M.Item("smg"));
	EXPECT(!M.E.SetHeld(A, M.Item("rifle")));
}

/** A new item can cost the place it needs. Nobody may pay for something they lose at the same moment. */
TEST(NobodyPaysForAnItemThatHasNoPlaceToStay)
{
	Definition D;
	D.Stats = {{"places", 1, 0, 5}, {"perk_places", 1, 0, 5}};
	Slot(D, "weapon", 1, true).PlacesStat = "places";
	Slot(D, "perk", 1, false).PlacesStat = "perk_places";
	Item(D, "holster_gun", "weapon").Modifiers = {{"places", Stacking::Add, 1, 0, ""}};
	Item(D, "belt_gun", "weapon").Modifiers = {{"perk_places", Stacking::Add, 1, 0, ""}};
	Item(D, "strong_arm", "perk").Modifiers = {{"places", Stacking::Add, 1, 0, ""}};
	Item(D, "calm", "perk");
	Item(D, "cannon", "weapon").Modifiers = {{"places", Stacking::Add, -1, 0, ""}};
	Item(D, "rifle", "weapon");
	Item(D, "shotgun", "weapon");
	for (const char* Name : {"rifle", "shotgun", "cannon"})
	{
		Offer(D, Name, "100", {Give(Name)});
	}
	const auto With = [&D](std::initializer_list<const char*> Names, const char* Hold)
	{
		Match M(D);
		M.Join("a", 1000);
		for (const char* Name : Names)
		{
			EXPECT_EQ(M.E.GiveItem(0, M.Item(Name), 1, 0), Refusal::None);
		}
		EXPECT(M.E.SetHeld(0, M.Item(Hold)));
		return M;
	};
	const auto IsRefused = [](Match& M, const char* Name)
	{
		const std::vector<std::uint8_t> Before = M.E.Save();
		EXPECT_EQ(M.E.GetQuote(0, M.Offer(Name), 0).Why, Refusal::SlotsFull);
		EXPECT_EQ(M.Buy(0, Name), Refusal::SlotsFull);
		EXPECT_EQ(M.E.GiveItem(0, M.Item(Name), 1, 0), Refusal::SlotsFull);
		EXPECT(M.E.Save() == Before);
	};
	Match Holster = With({"holster_gun", "rifle"}, "holster_gun");
	IsRefused(Holster, "shotgun"); // replaces what makes room for two
	EXPECT(Holster.E.SetHeld(0, Holster.Item("rifle")));
	EXPECT_EQ(Holster.Buy(0, "shotgun"), Refusal::None);
	EXPECT_EQ(Holster.Count(0, "shotgun") + Holster.Count(0, "holster_gun"), 2);

	Match Cannon = With({"rifle"}, "rifle");
	IsRefused(Cannon, "cannon"); // takes the only place away
	// The gun gives the place for the perk that gives the second place for a gun.
	Match Chain = With({"belt_gun", "calm", "strong_arm", "rifle"}, "belt_gun");
	IsRefused(Chain, "shotgun");
}

TEST(PlayersStartWithTheirItems)
{
	Definition D = Classic();
	D.Items[0].StartCount = 1;
	Match M(D);
	const std::int32_t A = M.Join("a", 100'000);
	EXPECT_EQ(M.Count(A, "pistol"), 1);
	EXPECT_EQ(M.E.GetBuyer(A).Held, M.Item("pistol"));
	EXPECT_EQ(M.Buy(A, "wall_carbine"), Refusal::None);
	EXPECT(M.E.SetHeld(A, M.Item("pistol")));
	EXPECT_EQ(M.Buy(A, "wall_shotgun"), Refusal::None);
	EXPECT_EQ(M.Count(A, "pistol"), 0);
	// A save must not bring the pistol back, and neither must more of the map.
	std::vector<std::string> Problems;
	Definition More;
	Offer(More, "late", "10", {Give("late")});
	EXPECT(M.E.Extend(More, Problems));
	EXPECT_EQ(M.Count(A, "pistol"), 0);
	const std::vector<std::uint8_t> Bytes = M.E.Save();
	EXPECT(M.E.Restore(Bytes, 1, Problems));
	EXPECT_EQ(M.Count(A, "pistol"), 0);
	EXPECT_EQ(M.Count(A, "shotgun"), 1);
	EXPECT_EQ(M.Count(M.Join("b", 0), "pistol"), 1);

	for (int N = 1; N < 3; ++N)
	{
		D.Items[std::size_t(N)].StartCount = 1; // three weapons, two places
	}
	Rules R;
	Problems.clear();
	EXPECT(!R.Compile(D, Problems));
	EXPECT_EQ(Problems.size(), 1u);
}

TEST(StatsDoNotDependOnTheOrderOfPurchases)
{
	Definition D;
	D.Stats = {{"damage", 100, 0, 5000}, {"speed", 1, 0.5, 2}};
	const auto Boost = [&D](const char* Id, Stacking How, double Value, double PerLevel = 0, const char* Exclusive = "")
	{
		ItemDef& I = Item(D, Id, "", 3);
		I.HighestLevel = 5;
		I.Modifiers = {{"damage", How, Value, PerLevel, Exclusive}};
	};
	Boost("add10", Stacking::Add, 10);
	Boost("add_weak", Stacking::Add, 20, 0, "scope");
	Boost("add_strong", Stacking::Add, 50, 0, "scope");
	Boost("percent25", Stacking::Percent, 25);
	Boost("percent_minus", Stacking::Percent, -5);
	Boost("double", Stacking::Multiply, 2, 1);
	Boost("set7", Stacking::Set, 7);
	Boost("set3", Stacking::Set, 3);
	Item(D, "boots").Modifiers = {{"speed", Stacking::Multiply, 100, 0, ""}};
	Match M(D);
	const std::int32_t A = M.Join("a", 0);
	EXPECT_EQ(M.E.GetRules().Stat(M.E.GetBuyer(A), M.Stat("damage")), 100);
	std::vector<const char*> Order = {"add10", "add10", "add_weak", "add_strong", "percent25", "percent_minus", "double"};
	Random Dice{4};
	for (int Try = 0; Try < 50; ++Try)
	{
		for (std::size_t N = Order.size(); N > 1; --N)
		{
			std::swap(Order[N - 1], Order[Dice.Below(N)]);
		}
		for (const char* Name : Order)
		{
			EXPECT_EQ(M.E.GiveItem(A, M.Item(Name), 1, 0), Refusal::None);
		}
		// (100 + 10 + 10 + 50) * (1 + 0.25 - 0.05) * 2. The weaker scope does not count.
		EXPECT_NEAR(M.E.GetRules().Stat(M.E.GetBuyer(A), M.Stat("damage")), 408, 1e-9);
		for (const char* Name : Order)
		{
			M.E.TakeItem(A, M.Item(Name), 1, 0);
		}
	}
	M.E.GiveItem(A, M.Item("add10"), 1, 0);
	M.E.GiveItem(A, M.Item("set3"), 1, 0);
	M.E.GiveItem(A, M.Item("set7"), 1, 0);
	M.E.GiveItem(A, M.Item("boots"), 1, 0);
	EXPECT_EQ(M.E.GetRules().Stat(M.E.GetBuyer(A), M.Stat("damage")), 7);
	EXPECT_EQ(M.E.GetRules().Stat(M.E.GetBuyer(A), M.Stat("speed")), 2); // the limit of the stat
}

TEST(TimedVariablesEndOnTime)
{
	Match M(Classic());
	const std::int32_t A = M.Join("a", 10'000);
	const std::int32_t Trap = M.E.GetRules().Find(Reading::Variable, "trap");
	M.E.SetVariable(M.E.GetRules().Find(Reading::Variable, "power"), 1, 0);
	EXPECT_EQ(M.Buy(A, "trap_yard", 100), Refusal::None);
	M.E.Advance(129.9);
	EXPECT_EQ(M.E.GetState().Variables[std::size_t(Trap)], 1);
	EXPECT_EQ(M.Buy(A, "trap_yard", 129.9), Refusal::CoolingDown);
	M.E.Advance(130);
	EXPECT_EQ(M.E.GetState().Variables[std::size_t(Trap)], 0);
	EXPECT_EQ(M.Buy(A, "trap_yard", 160), Refusal::None);
	EXPECT(!M.E.SetVariable(Trap, std::nan(""), 160));
	EXPECT(M.E.SetVariable(Trap, 1e300, 160)); // held to the limits of the variable
	EXPECT_EQ(M.E.GetState().Variables[std::size_t(Trap)], 1'000'000);
}

TEST(EarningCannotBeFarmed)
{
	Definition D = Classic();
	Earning(D, "revive", "100", Trigger::Manual).MinSeconds = 30;
	D.Settings.RememberedTargets = 64;
	Match M(D);
	const std::int32_t A = M.Join("a", 0), B = M.Join("b", 0), C = M.Join("c", 0);
	Economy& E = M.E;
	for (int N = 0; N < 500; ++N) // a weak weapon and a strong enemy
	{
		E.ReportHit(A, 1, 0.1, "", 1);
	}
	EXPECT_EQ(M.Balance(A), 100);
	E.ReportHit(B, 1, 30, "", 1);
	E.ReportHit(C, 1, 5, "", 1);
	EXPECT_EQ(E.ReportKill(A, 1, "headshot", 5), 100);
	EXPECT_EQ(E.ReportKill(A, 1, "headshot", 5), 0); // reported twice
	EXPECT_EQ(E.ReportKill(C, 1, "", 5), 0);         // or claimed by someone else
	EXPECT_EQ(E.ReportHit(A, 1, 5, "", 5), 0);       // or shot after death
	EXPECT_EQ(M.Balance(A), 200);
	EXPECT_EQ(M.Balance(B), 10 + 25); // helped
	EXPECT_EQ(M.Balance(C), 10);      // 5 of 85 damage is not enough
	E.ReportHit(B, 2, 50, "", 10);
	E.ReportKill(A, 2, "", 21); // too long ago for an assist
	EXPECT_EQ(M.Balance(B), 45);
	E.ReportHit(B, 3, 50, "", 21);
	E.ReportHit(C, 3, 50, "", 21);
	EXPECT_EQ(E.ReportKill(-1, 3, "", 22), 0); // a trap: only the helpers are paid
	EXPECT_EQ(M.Balance(B), 80);

	const std::int32_t Repair = E.GetRules().FindEarning("REPAIR"), Revive = E.GetRules().FindEarning("revive");
	Points Repaired = 0;
	for (int N = 0; N < 100; ++N)
	{
		Repaired += E.Earn(A, Repair, 0, 30);
	}
	EXPECT_EQ(Repaired, 100);
	E.StartRound(2, 30);
	EXPECT_EQ(E.Earn(A, Repair, 0, 30), 10);
	EXPECT_EQ(E.Earn(A, Revive, 0, 40), 100);
	EXPECT_EQ(E.Earn(A, Revive, 0, 69), 0);
	EXPECT_EQ(E.Earn(A, Revive, 0, 70), 100);

	const Points Before = M.Balance(A);
	for (const double Damage : {0.0, -5.0, std::nan(""), double(INFINITY)})
	{
		EXPECT_EQ(E.ReportHit(A, 9, Damage, "", 80), 0);
	}
	EXPECT_EQ(E.ReportHit(A, 0, 5, "", 80), 0);
	EXPECT_EQ(E.ReportHit(55, 9, 5, "", 80), 0);
	EXPECT_EQ(M.Balance(A), Before);
	EXPECT_EQ(E.ReportKill(A, 1, "", 80), 0); // still known to be dead
	for (std::uint64_t Id = 100; Id < 164; ++Id)
	{
		E.ReportHit(B, Id, 1, "", 80);
	}
	E.ForgetTarget(100);
	EXPECT_EQ(E.ReportKill(A, 100, "", 80), 60); // a pooled enemy that came back
}

TEST(PlayersComeBackToWhatTheyHad)
{
	Definition D = Classic();
	D.Settings.RememberedPlayers = 3;
	Match M(D);
	const std::int32_t A = M.Join("a", 5000), B = M.Join("b", 1000);
	EXPECT_EQ(M.Buy(A, "wall_carbine", 1), Refusal::None);
	const Outcome Bought = M.E.Purchase(A, M.Offer("door_lobby"), 0, 9, 1);
	M.E.RemovePlayer(A, 2);
	EXPECT_EQ(M.E.GetState().Players, 1);
	EXPECT_EQ(M.Buy(A, "wall_carbine", 3), Refusal::UnknownPlayer);
	EXPECT_EQ(M.E.GivePoints(A, 100, "test", 3), 0);
	EXPECT_EQ(M.E.AddPlayer("a", 4), A);
	EXPECT_EQ(M.E.AddPlayer("a", 4), A);
	EXPECT_EQ(M.E.GetState().Players, 2);
	EXPECT_EQ(M.Balance(A), 5000 - 600 - 750);
	EXPECT_EQ(M.Count(A, "carbine"), 1);
	EXPECT_EQ(M.E.LastRequest(A), 9u);
	EXPECT(M.E.Purchase(A, M.Offer("door_lobby"), 0, 9, 4).bRepeated); // still on the way when the connection broke

	EXPECT_EQ(M.Join("c", 0), 2);
	EXPECT_EQ(M.E.AddPlayer("d", 5), -1); // full, and everyone is here
	M.E.RemovePlayer(A, 6);
	M.E.RemovePlayer(B, 7);
	EXPECT_EQ(M.E.AddPlayer("d", 8), A); // whoever left first makes room
	EXPECT_EQ(M.Balance(A), 500);
	EXPECT_EQ(M.Count(A, "carbine"), 0);
	EXPECT_EQ(M.E.Refund(Bought.Purchase, 8), 0); // the points of the player before are not a gift
	EXPECT_EQ(M.E.AddPlayer("", 8), -1);
	EXPECT_EQ(M.E.AddPlayer(std::string(1000, 'x'), 8), -1);
	EXPECT(M.E.GetLedger().IsBalanced());
}

TEST(NobodyGetsWhatAForgottenPlayerHad)
{
	Definition D = Classic();
	D.Settings.RememberedPlayers = 3;
	Match M(D);
	const std::int32_t A = M.Join("a", 3000), Guest = M.Join("guest-1", 9000);
	EXPECT_EQ(M.Buy(Guest, "wall_carbine", 1), Refusal::None);
	EXPECT_EQ(M.Buy(A, "door_lobby", 1), Refusal::None);
	const Outcome Rolled = M.E.Purchase(Guest, M.Offer("box"), 0, 77, 1);
	EXPECT_EQ(Rolled.Why, Refusal::None);
	M.E.RemovePlayer(A, 2);
	M.E.RemovePlayer(Guest, 3, true);

	// The next stranger gets the free place before anyone who may come back loses theirs.
	const std::int32_t Next = M.E.AddPlayer("guest-2", 4);
	EXPECT_EQ(Next, Guest);
	EXPECT_EQ(M.Balance(Next), 500);
	EXPECT_EQ(M.Count(Next, "carbine"), 0);
	EXPECT_EQ(M.E.LastRequest(Next), 0u);
	EXPECT_EQ(M.E.Refund(Rolled.Purchase, 4), 0);
	EXPECT_EQ(M.E.PickUp(Next, 0, 0, 5.5).Why, Refusal::NothingThere);
	M.E.RemovePlayer(Next, 6, true);
	for (int N = 0; N < 20; ++N)
	{
		const std::int32_t Same = M.E.AddPlayer("guest-2", 7 + N);
		EXPECT_EQ(M.Balance(Same), 500); // the old key opens nothing
		M.E.GivePoints(Same, 1000, "test", 7 + N);
		M.E.RemovePlayer(Same, 7 + N, true);
	}
	EXPECT_EQ(M.E.NumPlayers(), std::size_t(2));

	std::vector<std::string> Notes;
	Match Later(D);
	EXPECT(Later.E.Restore(M.E.Save(), 0, Notes));
	EXPECT(Notes.empty());
	EXPECT_EQ(Later.E.NumPlayers(), std::size_t(1));
	EXPECT_EQ(Later.Balance(Later.E.AddPlayer("a", 0)), 2250);
	EXPECT_EQ(M.E.AddPlayer("a", 40), A);
	EXPECT_EQ(M.Balance(A), 2250);
	EXPECT(M.E.GetLedger().IsBalanced() && Later.E.GetLedger().IsBalanced());
}

TEST(TooManyRequestsAreSlowedDown)
{
	Match M(Classic());
	const std::int32_t A = M.Join("a", 0);
	int Allowed = 0;
	for (int N = 0; N < 1000; ++N)
	{
		Allowed += M.E.AllowRequest(A, N * 0.01); // 100 a second for 10 seconds
	}
	EXPECT(Allowed >= 58 && Allowed <= 60); // a burst of 10, then 5 a second
	EXPECT(!M.E.AllowRequest(5, 100));
	EXPECT(M.E.AllowRequest(A, 100));
}

TEST(DefinitionMistakesAreAllReported)
{
	Definition D = Classic();
	Offer(D, "door_lobby", "1", {Open("x")});
	Offer(D, "typo", "750 * raund", {Open("x")}).Condition = "owned(nothing)";
	Offer(D, "empty", "1", {});
	Offer(D, "half", "1", {Give("monkey", 0.5)});
	Offer(D, "slotless", "1", {Upgrade("wepon")});
	Offer(D, "boxless", "1", {RollBox("bax")});
	Offer(D, "unshareable", "1", {Take("monkey")}).bShared = true;
	Item(D, "bad", "nowhere").Modifiers = {{"nostat", Stacking::Add, std::nan(""), 0, ""}};
	Item(D, "", "");
	D.Boxes[0].Entries.push_back({"smg", -1, "", false});
	D.Boxes[0].MoveChance = 2;
	D.Settings.StartingPoints = -1;
	D.Doors.push_back({"half door", "spawn", "", false, false});
	Economy E;
	std::vector<std::string> Problems;
	EXPECT(!E.Configure(D, Problems));
	const auto Mentions = [&Problems](std::string_view Text)
	{
		return std::any_of(Problems.begin(), Problems.end(), [Text](const std::string& P) { return P.find(Text) != std::string::npos; });
	};
	for (const char* Text : {"offer 'door_lobby': is defined twice", "offer 'typo': Price: nothing is called 'raund' at character 7",
		"offer 'typo': Condition: nothing is called 'nothing' at character 7", "offer 'empty': has no effects", "offer 'half'", "offer 'slotless'",
		"offer 'boxless'", "offer 'unshareable'", "item 'bad': there is no slot", "item 'bad': there is no stat", "item 'bad': Value", "item ''",
		"box 'box': 'smg' is listed twice", "box 'box': Weight", "box 'box': MoveChance", "StartingPoints", "door 'half door'"})
	{
		if (!Mentions(Text))
		{
			coretest::Fail(__FILE__, __LINE__, std::string("nothing reported about ") + Text);
		}
	}
	EXPECT_EQ(E.AddPlayer("a", 0), 0); // still usable, with the rules it had before: none
}

TEST(NamesIgnoreCaseLikeUnreal)
{
	Definition D;
	Offer(D, "Wall Gun", "Owned('Ray Gun') ? 1 : 2", {Give("RAY GUN")});
	Match M(D);
	const std::int32_t A = M.Join("a", 100);
	EXPECT_EQ(M.Buy(A, "WALL GUN"), Refusal::None);
	EXPECT_EQ(M.E.GetQuote(A, M.Offer("wall gun"), 0).Price, 1);
	EXPECT_EQ(M.Count(A, "ray gun"), 1);
}

TEST(NamesCanBeAsLongAsUnrealMakesThem)
{
	Definition D;
	const std::string Id = std::string(150, 'x') + ".Door_12";
	Door(D, Id, "start", "end", "10");
	Match M(D);
	EXPECT_EQ(M.Buy(M.Join("a", 10), Id), Refusal::None);
	EXPECT(M.IsOpen(Id));
}

TEST(MoreOfTheMapCanBeAddedWhilePlaying)
{
	Match M(Classic());
	const std::int32_t A = M.Join("a", 50'000);
	EXPECT_EQ(M.Buy(A, "door_lobby", 1), Refusal::None);
	EXPECT_EQ(M.Buy(A, "wall_smg", 1), Refusal::None);
	EXPECT_EQ(M.E.Purchase(A, M.Offer("box"), 0, 3, 1).Why, Refusal::None);
	const std::int32_t Rolled = M.E.GetBox(0).Item;
	const Points Before = M.Balance(A);
	Definition More;
	Door(More, "door_annex", "lobby", "annex", "500 * team_bought(door_lobby)");
	Offer(More, "wall_annex", "100", {Give("annex_gun")}, {"annex"});
	std::vector<std::string> Problems;
	const std::string RolledName = M.E.GetRules().Source().Items[std::size_t(Rolled)].Id;
	EXPECT(M.E.Extend(More, Problems));
	EXPECT_EQ(M.Balance(A), Before);
	EXPECT(M.IsOpen("door_lobby"));
	EXPECT_EQ(M.Count(A, "smg"), 1);
	EXPECT(M.E.Purchase(A, M.Offer("box"), 0, 3, 1).bRepeated);
	EXPECT_EQ(M.E.PickUp(A, 0, 4, 6).Why, Refusal::None);
	EXPECT_EQ(M.Count(A, RolledName), 1);
	EXPECT_EQ(M.Buy(A, "door_annex", 6), Refusal::None);
	EXPECT(M.E.GetState().Reached[std::size_t(M.E.GetRules().Find(Reading::Reachable, "annex"))]);
	EXPECT(!M.E.Extend(More, Problems)); // twice is a mistake, and changes nothing
	EXPECT(!Problems.empty());
	EXPECT(M.IsOpen("door_annex"));
	EXPECT(M.E.GetLedger().IsBalanced());
}

/** A quote takes a shortcut that a purchase does not. */
TEST(AQuoteAlwaysPredictsThePurchase)
{
	Match M(Contested(), 3);
	Random Dice{21};
	double Now = 0;
	std::map<Refusal, int> Seen;
	for (int N = 0; N < 5; ++N)
	{
		M.Join("p" + std::to_string(N), 20'000);
	}
	for (int N = 0; N < 6000 * Heavy; ++N)
	{
		Now += double(Dice.Below(300)) * 0.01;
		const std::int32_t Who = std::int32_t(Dice.Below(5)), O = std::int32_t(Dice.Below(M.E.GetRules().Offers.size()));
		const Quote Q = M.E.GetQuote(Who, O, Now);
		const Outcome Result = M.E.Purchase(Who, O, 0, 0, Now);
		++Seen[Q.Why];
		EXPECT_EQ(Q.Price, Result.Price);
		EXPECT(Q.Why == Result.Why || (Result.Why == Refusal::NotEnoughPoints && M.E.GetRules().Source().Offers[std::size_t(O)].bShared));
		M.E.TakeItem(Who, std::int32_t(Dice.Below(M.E.GetRules().Items.size())), 1, Now);
		M.E.PickUp(Who, 0, 0, Now);
		M.E.GivePoints(Who, Points(Dice.Below(1500)), "test", Now);
		if (Dice.Below(100) == 0)
		{
			std::vector<std::string> Problems;
			EXPECT(M.E.Restore(Match(Contested()).E.Save(), Now, Problems)); // start over
			for (std::int32_t P = 0; P < 5; ++P)
			{
				M.E.GivePoints(P, 20'000, "test", Now);
			}
		}
	}
	EXPECT(Seen.size() >= 10);
}

TEST(QuotesForALargeMapAreCheap)
{
	Definition D = Classic();
	for (int N = 0; N < 300; ++N)
	{
		const std::string Id = std::to_string(N);
		Door(D, "extra_door_" + Id, "spawn", "extra_" + Id, "750 + 250 * round + 100 * team_count");
	}
	Match M(D);
	for (int N = 0; N < 8; ++N)
	{
		M.Join("p" + std::to_string(N), 5000);
	}
	const int Offers = int(M.E.GetRules().Offers.size()), Rounds = 5 * Heavy;
	const auto Began = std::chrono::steady_clock::now();
	Points Sum = 0;
	for (int Round = 0; Round < Rounds; ++Round)
	{
		for (int Who = 0; Who < 8; ++Who)
		{
			for (int O = 0; O < Offers; ++O)
			{
				Sum += M.E.GetQuote(Who, O, 0).Price;
			}
		}
	}
	EXPECT(Sum > 0);
	std::printf("quotes for 8 players and %d offers: %.2f ms\n", Offers, Milliseconds(Began) / Rounds);
}
