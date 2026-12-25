#pragma once

#include "Core/History.h"
#include "CoreMinimal.h"

namespace PlaytestBots
{
inline FString ToUnreal(const std::string& Text) { return FString(UTF8_TO_TCHAR(Text.c_str())); }
inline std::string ToCore(const FString& Text) { return std::string(TCHAR_TO_UTF8(*Text)); }

/** Replaces the file at once, so that a crash leaves either the old or the new content. */
bool WriteText(const FString& File, const std::string& Text);

/** Stores a finished run and writes Folder/<Map>.json and .md about it, with what the other runs in Folder/Runs add. Returns the number of serious problems. */
int32 ReportRun(const FString& Folder, const FString& RunFile, const reuse::playtestbots::RunRecord& Run, FString& ReportFile);
/** Writes the reports about the latest run of every map again. */
int32 ReportLatestRuns(const FString& Folder, FString& ReportFile);
}
