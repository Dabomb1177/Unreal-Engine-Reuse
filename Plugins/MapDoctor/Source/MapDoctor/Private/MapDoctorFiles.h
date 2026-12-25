#pragma once

#include "Core/MapDoctorCore.h"
#include "CoreMinimal.h"
#include "MapDoctorReport.h"

class UWorld;

namespace MapDoctor
{
/** "/Game/Maps/Barn", also in a play-in-editor session. */
FString MapNameOf(const UWorld& World);

/** Saved/MapDoctor of the project. */
FString ReportFolder();

/** "Maps_Barn.json" for "/Game/Maps/Barn". */
FString FileNameOf(const FString& Map);

/** Writes the JSON report and the Markdown summary next to it. */
bool SaveReport(const FString& File, const reuse::mapdoctor::Survey& Survey, const reuse::mapdoctor::ReportInfo& Info);

/** False when the file is missing or not a report. */
bool LoadReport(const FString& File, FMapDoctorReport& Report);

std::vector<reuse::mapdoctor::KnownFinding> KnownFindings(const FMapDoctorReport& Report);
}
