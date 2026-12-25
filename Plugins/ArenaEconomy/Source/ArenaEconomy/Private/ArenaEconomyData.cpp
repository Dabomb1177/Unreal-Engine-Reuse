#include "ArenaEconomyData.h"

#include "ArenaEconomyConvert.h"
#include "Core/Rules.h"

UArenaEconomyData::UArenaEconomyData()
{
	const auto Add = [this](const TCHAR* Id, const TCHAR* Amount, EArenaTrigger When) -> FArenaEarning&
	{
		FArenaEarning& Earning = Earnings.AddDefaulted_GetRef();
		Earning.Id = Id;
		Earning.Amount = Amount;
		Earning.When = When;
		return Earning;
	};
	Add(TEXT("hit"), TEXT("10"), EArenaTrigger::Hit).MostPerTarget = 10;
	Add(TEXT("headshot_kill"), TEXT("100"), EArenaTrigger::Kill).Tag = TEXT("headshot");
	Add(TEXT("kill"), TEXT("60"), EArenaTrigger::Kill);
	Add(TEXT("assist"), TEXT("25"), EArenaTrigger::Assist);
	Add(TEXT("repair"), TEXT("10"), EArenaTrigger::Manual).MostPointsPerRound = 100;
}

bool UArenaEconomyData::FindProblems(TArray<FString>& Problems) const
{
	reuse::arenaeconomy::Rules Rules;
	std::vector<std::string> Found;
	const bool bGood = Rules.Compile(ArenaEconomy::ToCore(*this), Found);
	Problems.Reset();
	for (const std::string& Problem : Found)
	{
		Problems.Add(ArenaEconomy::FromCore(Problem));
	}
	return bGood;
}

FString UArenaEconomyData::MakeReport(int32 Players, int32 Rounds) const
{
	return ArenaEconomy::MakeReport(ArenaEconomy::ToCore(*this), Players, Rounds);
}
