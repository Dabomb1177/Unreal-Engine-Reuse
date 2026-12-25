#pragma once

#include "Core/History.h"
#include "CoreMinimal.h"

namespace PlaytestBots
{
inline FString ToUnreal(const std::string& Text) { return FString(UTF8_TO_TCHAR(Text.c_str())); }
inline std::string ToCore(const FString& Text) { return std::string(TCHAR_TO_UTF8(*Text)); }

/** What a playtest came to, over all the levels it covered. */
struct FResults
{
	reuse::playtestbots::Verdict Worst = reuse::playtestbots::Verdict::Passed;
	int32 Serious = 0;
	TArray<FString> Reports; // One .md file for each level.

	reuse::playtestbots::Verdict Get() const { return Reports.IsEmpty() ? reuse::playtestbots::Verdict::NoResult : Worst; }
};

/** Replaces the file at once, so that a crash leaves either the old or the new content. */
bool WriteText(const FString& File, const std::string& Text);
/** This computer and process. */
FString ProcessName();

/** Stores a finished run and writes Folder/<Map>.json and .md about it, with what the other runs in Folder/Runs add. */
void ReportRun(const FString& Folder, const FString& RunFile, const reuse::playtestbots::RunRecord& Run, FResults& Results);
/** Writes the reports about the latest run of every map again. bOwnIsOver: this process is about to end, so what it was playing counts as broken off. */
void ReportLatestRuns(const FString& Folder, bool bOwnIsOver, FResults& Results);
/** Writes Folder/Result.json. */
void WriteResult(const FString& Folder, reuse::playtestbots::Verdict Result, const FString& Message, const FResults& Results);
}
