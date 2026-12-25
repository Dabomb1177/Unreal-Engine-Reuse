#include "Core/Random.h"
#include "Arena.h"

#include <map>

using namespace arena;

TEST(LedgerNeverCreatesOrLosesPoints)
{
	// Every change is also written to the audit trail, so replaying the trail must give the same balances.
	const int Operations = 300'000 * Heavy;
	Ledger L(std::size_t(Operations) + 100, 5000);
	Random Dice{3};
	for (int N = 0; N < 8; ++N)
	{
		L.Open();
	}
	std::map<std::uint64_t, Points> Refundable;
	const Points Strange[] = {0, -1, 1, 5000, 5001, HighestPoints, INT64_MAX, INT64_MIN};
	for (int N = 0; N < Operations; ++N)
	{
		const std::int32_t Who = std::int32_t(Dice.Below(10)) - 1; // also accounts that do not exist
		const Points Amount = Dice.Below(50) == 0 ? Strange[Dice.Below(8)] : Points(Dice.Below(900));
		const Points Before = L.Balance(Who), HeldBefore = L.Held(Who);
		const Cause For{Reason::Purchase, 0, 0, 0};
		switch (Dice.Below(7))
		{
		case 0:
		case 1:
		{
			const Points Got = L.Credit(Who, Amount, {Reason::Earned, 0, 0, 0});
			EXPECT(L.Balance(Who) == Before + Got && Got >= 0 && L.Balance(Who) + L.Held(Who) <= 5000);
			break;
		}
		case 2:
		{
			const std::uint64_t Id = L.Debit(Who, Amount, For);
			EXPECT_EQ(L.Balance(Who), Id ? Before - Amount : Before);
			EXPECT_EQ(Id != 0, Who >= 0 && Who < 8 && Amount >= 0 && Amount <= Before);
			if (Id && Refundable.size() < 1000)
			{
				Refundable[Id] = Amount;
			}
			break;
		}
		case 3:
		{
			const bool bDone = L.Hold(Who, Amount, For);
			EXPECT_EQ(L.Balance(Who), bDone ? Before - Amount : Before);
			break;
		}
		case 4:
		{
			const bool bDone = L.Release(Who, Amount, For);
			EXPECT_EQ(L.Balance(Who), bDone ? Before + Amount : Before);
			break;
		}
		case 5:
		{
			const bool bDone = L.SpendHeld(Who, Amount, For);
			EXPECT_EQ(L.Held(Who), bDone ? HeldBefore - Amount : HeldBefore);
			break;
		}
		case 6:
			if (!Refundable.empty())
			{
				const auto Chosen = std::next(Refundable.begin(), std::ptrdiff_t(Dice.Below(std::min<std::size_t>(Refundable.size(), 20))));
				Chosen->second -= L.Refund(Chosen->first, Amount, 0);
				EXPECT(Chosen->second >= 0);
				if (Chosen->second == 0)
				{
					EXPECT_EQ(L.Refund(Chosen->first, HighestPoints, 0), 0);
					Refundable.erase(Chosen);
				}
			}
			break;
		}
	}
	EXPECT(L.IsBalanced());
	std::map<std::int32_t, std::pair<Points, Points>> Replayed;
	for (std::uint64_t Id = 1; Id <= L.LastId(); ++Id)
	{
		const Transaction* T = L.Find(Id);
		REQUIRE(T);
		Replayed[T->Account].first += T->Change;
		Replayed[T->Account].second += T->HeldChange;
		EXPECT_EQ(Replayed[T->Account].first, T->Balance);
	}
	for (std::int32_t Who = 0; Who < 8; ++Who)
	{
		EXPECT_EQ(Replayed[Who].first, L.Balance(Who));
		EXPECT_EQ(Replayed[Who].second, L.Held(Who));
	}
	std::printf("%d ledger operations, %llu transactions, %lld points created, balanced\n", Operations, (unsigned long long)L.LastId(), (long long)L.Created());
}

TEST(TheAuditTrailIsBoundedAndForgetsRefunds)
{
	Ledger L(16);
	const std::int32_t Who = L.Open();
	L.Credit(Who, 1000, {});
	const std::uint64_t Old = L.Debit(Who, 100, {Reason::Purchase, 0, 0, 0});
	EXPECT_EQ(L.Refund(Old, 40, 0), 40);
	EXPECT_EQ(L.Refund(Old, 400, 0), 60);
	EXPECT_EQ(L.Refund(Old, 1, 0), 0);
	const std::uint64_t Lost = L.Debit(Who, 100, {Reason::Purchase, 0, 0, 0});
	for (int N = 0; N < 16; ++N)
	{
		L.Credit(Who, 1, {});
	}
	EXPECT(!L.Find(Lost));
	EXPECT_EQ(L.Refund(Lost, 100, 0), 0);
	EXPECT_EQ(L.Refund(12345, 100, 0), 0);
	EXPECT_EQ(L.Refund(0, 100, 0), 0);
	EXPECT_EQ(L.AuditCapacity(), std::size_t(16));
	EXPECT(L.IsBalanced());
}
