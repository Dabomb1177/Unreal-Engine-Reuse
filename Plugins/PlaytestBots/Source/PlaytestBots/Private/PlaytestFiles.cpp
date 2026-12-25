#include "PlaytestFiles.h"

#include "HAL/FileManager.h"
#include "Misc/DateTime.h"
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

/** All runs in Folder. Leaves out those another process is in the middle of. */
std::vector<RunRecord> ReadRuns(const FString& Folder)
{
	IFileManager& Files = IFileManager::Get();
	TArray<FString> Names;
	Files.FindFiles(Names, *(Folder / TEXT("*.run")), true, false);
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
		if (Run.bFinished || (FDateTime::UtcNow() - Files.GetTimeStamp(*File)).GetTotalSeconds() > AbandonedSeconds)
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
int32 WriteReport(const FString& Folder, const RunRecord& Run, const History& Past, FString& ReportFile)
{
	ReportOptions Report;
	Report.SeriousSeverity = GetDefault<UPlaytestSettings>()->SeriousSeverity;
	const FString Base = Folder / PlaytestBots::ToUnreal(Run.Map);
	ReportFile = Base + TEXT(".md");
	PlaytestBots::WriteText(Base + TEXT(".json"), WriteJson(Run, Past, Report));
	PlaytestBots::WriteText(ReportFile, WriteMarkdown(Run, Past, Report));
	return CountSerious(Run, Past, Report);
}
}

bool PlaytestBots::WriteText(const FString& File, const std::string& Text)
{
	const TArray<uint8> Bytes(reinterpret_cast<const uint8*>(Text.data()), int32(Text.size()));
	const FString Temporary = File + TEXT(".tmp");
	IFileManager& Files = IFileManager::Get();
	Files.MakeDirectory(*FPaths::GetPath(File), true);
	const bool bWritten = FFileHelper::SaveArrayToFile(Bytes, *Temporary) && Files.Move(*File, *Temporary, true);
	UE_CLOG(!bWritten, LogPlaytestBots, Error, TEXT("Cannot write %s."), *File);
	return bWritten;
}

int32 PlaytestBots::ReportRun(const FString& Folder, const FString& RunFile, const RunRecord& Run, FString& ReportFile)
{
	WriteText(RunFile, WriteRun(Run));
	std::vector<RunRecord> Runs = ReadRuns(Folder / TEXT("Runs"));
	if (std::none_of(Runs.begin(), Runs.end(), [&](const RunRecord& Each) { return Each.StartedAt == Run.StartedAt && Each.Seed == Run.Seed && Each.Map == Run.Map; }))
	{
		Runs.push_back(Run); // The disk is full or read-only. The result of this run still counts.
	}
	const History Past(std::move(Runs), AcceptedIds());
	const RunRecord& Known = *Past.FindRun(Run);
	WriteText(RunFile, WriteRun(Known)); // Now with ids, so that they last when older runs are deleted.
	return WriteReport(Folder, Known, Past, ReportFile);
}

int32 PlaytestBots::ReportLatestRuns(const FString& Folder, FString& ReportFile)
{
	const History Past(ReadRuns(Folder / TEXT("Runs")), AcceptedIds());
	std::map<std::string, const RunRecord*> Latest;
	for (const RunRecord& Run : Past.Runs())
	{
		Latest[Run.Map] = &Run;
	}
	int32 Serious = 0;
	for (const auto& [Map, Run] : Latest)
	{
		Serious += WriteReport(Folder, *Run, Past, ReportFile);
	}
	return Serious;
}
