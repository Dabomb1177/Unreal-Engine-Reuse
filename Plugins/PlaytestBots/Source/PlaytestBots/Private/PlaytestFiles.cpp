#include "PlaytestFiles.h"

#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "PlaytestBotsLog.h"
#include "PlaytestSettings.h"

#include <algorithm>
#include <map>

using namespace reuse::playtestbots;

namespace
{
constexpr int32 MostRuns = 1000;
constexpr double AbandonedSeconds = 60.; // A running playtest rewrites its file every ten seconds.

/** Whether somebody is still playing this run, so that it is no crash. */
bool IsUnderWay(const RunRecord& Run, const FString& File, bool bOwnIsOver)
{
	if (Run.bFinished || IFileManager::Get().GetFileAgeSeconds(*File) > AbandonedSeconds)
	{
		return false;
	}
	const FString Owner = PlaytestBots::ToUnreal(Run.Process);
	if (Owner == PlaytestBots::ProcessName())
	{
		return !bOwnIsOver;
	}
	FString Computer, Process;
	const bool bHere = Owner.Split(TEXT(":"), &Computer, &Process) && Computer == FPlatformProcess::ComputerName();
	return !bHere || FPlatformProcess::IsApplicationRunning(uint32(FCString::Atoi64(*Process)));
}

/** All runs in Folder. Leaves out those another process is in the middle of. */
std::vector<RunRecord> ReadRuns(const FString& Folder, bool bOwnIsOver)
{
	TArray<FString> Names;
	IFileManager::Get().FindFiles(Names, *(Folder / TEXT("*.run")), true, false);
	Names.Sort(); // They begin with the date.
	std::vector<RunRecord> Runs;
	for (int32 Index = FMath::Max(Names.Num() - MostRuns, 0); Index < Names.Num(); ++Index)
	{
		const FString File = Folder / Names[Index];
		TArray<uint8> Bytes;
		RunRecord Run;
		if (!FFileHelper::LoadFileToArray(Bytes, *File) || !ReadRun(std::string_view(reinterpret_cast<const char*>(Bytes.GetData()), std::size_t(Bytes.Num())), Run))
		{
			UE_LOG(LogPlaytestBots, Warning, TEXT("%s is not a playtest run or is damaged."), *File);
			continue;
		}
		if (!IsUnderWay(Run, File, bOwnIsOver))
		{
			Runs.push_back(std::move(Run));
		}
	}
	return Runs;
}

std::vector<std::string> AcceptedIds()
{
	std::vector<std::string> Ids;
	for (const FString& Id : GetDefault<UPlaytestSettings>()->AcceptedProblems)
	{
		Ids.push_back(PlaytestBots::ToCore(Id));
	}
	return Ids;
}

/** Run is one of Past. */
void WriteReport(const FString& Folder, const RunRecord& Run, const History& Past, PlaytestBots::FResults& Results)
{
	ReportOptions Report;
	Report.SeriousSeverity = GetDefault<UPlaytestSettings>()->SeriousSeverity;
	const FString Base = Folder / PlaytestBots::ToUnreal(Run.Map);
	const bool bJson = PlaytestBots::WriteText(Base + TEXT(".json"), WriteJson(Run, Past, Report));
	const bool bMarkdown = PlaytestBots::WriteText(Base + TEXT(".md"), WriteMarkdown(Run, Past, Report));
	Results.Worst = std::max(Results.Worst, bJson && bMarkdown ? Judge(Run, Past, Report) : Verdict::NoResult);
	Results.Serious += CountSerious(Run, Past, Report);
	Results.Reports.AddUnique(Base + TEXT(".md"));
}
}

FString PlaytestBots::ProcessName()
{
	return FString::Printf(TEXT("%s:%u"), FPlatformProcess::ComputerName(), FPlatformProcess::GetCurrentProcessId());
}

bool PlaytestBots::WriteText(const FString& File, const std::string& Text)
{
	const TArray<uint8> Bytes(reinterpret_cast<const uint8*>(Text.data()), int32(Text.size()));
	const FString Temporary = FString::Printf(TEXT("%s.%u.tmp"), *File, FPlatformProcess::GetCurrentProcessId());
	IFileManager& Files = IFileManager::Get();
	Files.MakeDirectory(*FPaths::GetPath(File), true);
	const bool bWritten = FFileHelper::SaveArrayToFile(Bytes, *Temporary) && Files.Move(*File, *Temporary, true);
	UE_CLOG(!bWritten, LogPlaytestBots, Error, TEXT("Cannot write %s."), *File);
	return bWritten;
}

void PlaytestBots::ReportRun(const FString& Folder, const FString& RunFile, const RunRecord& Run, FResults& Results)
{
	WriteText(RunFile, WriteRun(Run));
	std::vector<RunRecord> Runs = ReadRuns(Folder / TEXT("Runs"), false);
	if (std::none_of(Runs.begin(), Runs.end(), [&](const RunRecord& Each) { return IsSameRun(Each, Run); }))
	{
		Runs.push_back(Run); // The disk is full or read-only. The result of this run still counts.
	}
	const History Past(std::move(Runs), AcceptedIds());
	const RunRecord& Known = *Past.FindRun(Run);
	WriteText(RunFile, WriteRun(Known)); // Now with ids, so that they last when older runs are deleted.
	WriteReport(Folder, Known, Past, Results);
}

void PlaytestBots::ReportLatestRuns(const FString& Folder, bool bOwnIsOver, FResults& Results)
{
	const History Past(ReadRuns(Folder / TEXT("Runs"), bOwnIsOver), AcceptedIds());
	std::map<std::string, const RunRecord*> Latest;
	for (const RunRecord& Run : Past.Runs())
	{
		Latest[Run.Map] = &Run;
	}
	for (const auto& [Map, Run] : Latest)
	{
		WriteReport(Folder, *Run, Past, Results);
	}
}

void PlaytestBots::WriteResult(const FString& Folder, Verdict Result, const FString& Message, const FResults& Results)
{
	std::vector<std::string> Reports;
	for (const FString& Each : Results.Reports)
	{
		Reports.push_back(ToCore(Each));
	}
	WriteText(Folder / TEXT("Result.json"), WriteOutcome(Result, ToCore(Message), Results.Serious, Reports));
}
