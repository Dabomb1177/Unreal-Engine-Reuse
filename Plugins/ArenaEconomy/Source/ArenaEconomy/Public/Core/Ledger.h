#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

/**
 * Who has how many points and why. Points enter and leave only through transactions, so at any time
 * Created() - Destroyed() equals everything players have plus everything they set aside.
 */
namespace reuse::arenaeconomy
{
using Points = std::int64_t;

/** No balance, price or single change is ever larger. It fits an int32, which is what Unreal shows. */
inline constexpr Points HighestPoints = 1'000'000'000;

enum class Reason : std::uint8_t
{
	Granted, Earned, Purchase,
	Contribution, // set aside for a shared purchase
	Withdrawal,   // taken back from a shared purchase
	Refund,
	Removed, Restored,
};

struct Transaction
{
	std::uint64_t Id = 0;
	std::int32_t Account = -1;
	Reason Why = Reason::Granted;
	std::int32_t Source = -1; // see SourceName
	std::uint32_t Request = 0; // the client request that caused it, or 0
	Points Change = 0;        // to the balance
	Points HeldChange = 0;    // to the points set aside
	Points Balance = 0;       // afterwards
	Points Refunded = 0;      // of this purchase, so far
	double Time = 0;
};

/** What a transaction is for, passed along with every change. */
struct Cause
{
	Reason Why = Reason::Granted;
	std::int32_t Source = -1;
	std::uint32_t Request = 0;
	double Time = 0;
};

class Ledger
{
public:
	/** Remembers the last AuditSize transactions. Balances never depend on them. */
	explicit Ledger(std::size_t AuditSize = 2048, Points InMostPoints = HighestPoints);

	/** Accounts are numbered from 0 and never go away. */
	std::int32_t Open();
	void SetMostPoints(Points Most);

	Points Balance(std::int32_t Account) const { return IsOpen(Account) ? Accounts[std::size_t(Account)].Balance : 0; }
	Points Held(std::int32_t Account) const { return IsOpen(Account) ? Accounts[std::size_t(Account)].Held : 0; }

	/** Adds what fits under the limit and returns it. Points set aside count, so they can always come back. */
	Points Credit(std::int32_t Account, Points Amount, const Cause& For);

	/** Takes exactly Amount or nothing. Returns the transaction, or 0. An amount of 0 is a valid purchase. */
	std::uint64_t Debit(std::int32_t Account, Points Amount, const Cause& For);

	/** Moves points between the balance and what is set aside, or spends what was set aside. */
	bool Hold(std::int32_t Account, Points Amount, const Cause& For);
	bool Release(std::int32_t Account, Points Amount, const Cause& For);
	std::uint64_t SpendHeld(std::int32_t Account, Points Amount, const Cause& For);

	/**
	 * Gives back up to Amount of a purchase, and never more than was paid for it in total. Returns what
	 * was given back. A purchase that left the audit trail can no longer be refunded.
	 */
	Points Refund(std::uint64_t Purchase, Points Amount, double Time);

	/** Overwrites an account when a save is restored or a player is forgotten. Recorded like any other change. */
	void Set(std::int32_t Account, Points NewBalance, Points NewHeld, const Cause& For);
	/** Purchases made so far can no longer be refunded: the account now belongs to someone or something else. */
	void ForgetPurchases(std::int32_t Account);

	/** Null when the transaction is too old or never existed. */
	const Transaction* Find(std::uint64_t Id) const;
	std::uint64_t LastId() const { return Last; }
	std::size_t AuditCapacity() const { return Audit.size(); }

	std::int32_t Source(std::string_view Name);
	std::string_view SourceName(std::int32_t Source) const;

	Points Created() const { return TotalCreated; }
	Points Destroyed() const { return TotalDestroyed; }
	/** True unless there is a bug: nothing appeared or vanished without a transaction. */
	bool IsBalanced() const;

private:
	struct Entry { Points Balance = 0; Points Held = 0; std::uint64_t Since = 0; };

	bool IsOpen(std::int32_t Account) const { return Account >= 0 && std::size_t(Account) < Accounts.size(); }
	std::uint64_t Record(std::int32_t Account, Points Change, Points HeldChange, const Cause& For);

	std::vector<Entry> Accounts;
	std::vector<Transaction> Audit;
	std::vector<std::string> Sources;
	std::uint64_t Last = 0;
	Points MostPoints;
	Points TotalCreated = 0;
	Points TotalDestroyed = 0;
};
}
