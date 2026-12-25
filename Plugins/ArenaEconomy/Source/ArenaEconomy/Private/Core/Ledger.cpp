#include "Core/Ledger.h"

#include <algorithm>

namespace reuse::arenaeconomy
{
Ledger::Ledger(std::size_t AuditSize, Points InMostPoints)
	: Audit(std::max<std::size_t>(AuditSize, 1)), MostPoints(std::clamp<Points>(InMostPoints, 0, HighestPoints))
{
}

std::int32_t Ledger::Open()
{
	Accounts.push_back({});
	return std::int32_t(Accounts.size()) - 1;
}

void Ledger::SetMostPoints(Points Most)
{
	MostPoints = std::clamp<Points>(Most, 0, HighestPoints);
}

/** The only place that changes an account. */
std::uint64_t Ledger::Record(std::int32_t Account, Points Change, Points HeldChange, const Cause& For)
{
	Entry& E = Accounts[std::size_t(Account)];
	E.Balance += Change;
	E.Held += HeldChange;
	const Points Net = Change + HeldChange;
	(Net > 0 ? TotalCreated : TotalDestroyed) += Net > 0 ? Net : -Net;
	++Last;
	Audit[(Last - 1) % Audit.size()] = {Last, Account, For.Why, For.Source, For.Request, Change, HeldChange, E.Balance, 0, For.Time};
	return Last;
}

Points Ledger::Credit(std::int32_t Account, Points Amount, const Cause& For)
{
	if (!IsOpen(Account) || Amount <= 0)
	{
		return 0;
	}
	const Entry& E = Accounts[std::size_t(Account)];
	const Points Fits = std::min(Amount, std::max<Points>(MostPoints - E.Balance - E.Held, 0));
	if (Fits > 0)
	{
		Record(Account, Fits, 0, For);
	}
	return Fits;
}

std::uint64_t Ledger::Debit(std::int32_t Account, Points Amount, const Cause& For)
{
	return IsOpen(Account) && Amount >= 0 && Amount <= Balance(Account) ? Record(Account, -Amount, 0, For) : 0;
}

bool Ledger::Hold(std::int32_t Account, Points Amount, const Cause& For)
{
	return IsOpen(Account) && Amount > 0 && Amount <= Balance(Account) && Record(Account, -Amount, Amount, For) != 0;
}

bool Ledger::Release(std::int32_t Account, Points Amount, const Cause& For)
{
	return IsOpen(Account) && Amount > 0 && Amount <= Held(Account) && Record(Account, Amount, -Amount, For) != 0;
}

std::uint64_t Ledger::SpendHeld(std::int32_t Account, Points Amount, const Cause& For)
{
	return IsOpen(Account) && Amount > 0 && Amount <= Held(Account) ? Record(Account, 0, -Amount, For) : 0;
}

Points Ledger::Refund(std::uint64_t Purchase, Points Amount, double Time)
{
	const Transaction* Paid = Find(Purchase);
	if (!Paid || Paid->Why != Reason::Purchase || Amount <= 0)
	{
		return 0;
	}
	const Entry& E = Accounts[std::size_t(Paid->Account)];
	const Points Left = -(Paid->Change + Paid->HeldChange) - Paid->Refunded;
	const Points Given = std::min({Amount, Left, std::max<Points>(MostPoints - E.Balance - E.Held, 0)});
	if (Given <= 0 || Purchase <= E.Since)
	{
		return 0;
	}
	Audit[(Purchase - 1) % Audit.size()].Refunded += Given;
	Record(Paid->Account, Given, 0, {Reason::Refund, Paid->Source, Paid->Request, Time});
	return Given;
}

void Ledger::ForgetPurchases(std::int32_t Account)
{
	if (IsOpen(Account))
	{
		Accounts[std::size_t(Account)].Since = Last;
	}
}

void Ledger::Set(std::int32_t Account, Points NewBalance, Points NewHeld, const Cause& For)
{
	if (!IsOpen(Account))
	{
		return;
	}
	const Points Change = std::clamp<Points>(NewBalance, 0, HighestPoints) - Balance(Account);
	const Points HeldChange = std::clamp<Points>(NewHeld, 0, HighestPoints) - Held(Account);
	if (Change != 0 || HeldChange != 0)
	{
		Record(Account, Change, HeldChange, For);
	}
}

const Transaction* Ledger::Find(std::uint64_t Id) const
{
	if (Id == 0 || Id > Last)
	{
		return nullptr;
	}
	const Transaction& Found = Audit[(Id - 1) % Audit.size()];
	return Found.Id == Id ? &Found : nullptr;
}

std::int32_t Ledger::Source(std::string_view Name)
{
	const auto Found = std::find(Sources.begin(), Sources.end(), Name);
	if (Found == Sources.end())
	{
		Sources.emplace_back(Name);
		return std::int32_t(Sources.size()) - 1;
	}
	return std::int32_t(Found - Sources.begin());
}

std::string_view Ledger::SourceName(std::int32_t Index) const
{
	return Index >= 0 && std::size_t(Index) < Sources.size() ? std::string_view(Sources[std::size_t(Index)]) : std::string_view();
}

bool Ledger::IsBalanced() const
{
	Points Sum = 0;
	for (const Entry& E : Accounts)
	{
		if (E.Balance < 0 || E.Held < 0)
		{
			return false;
		}
		Sum += E.Balance + E.Held;
	}
	return Sum == TotalCreated - TotalDestroyed;
}
}
