#include "MapDoctorFiles.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/World.h"
#include "MapDoctorConvert.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
using FJsonValues = TArray<TSharedPtr<FJsonValue>>;

bool SaveText(const FString& File, const std::string& Text)
{
	const TArray<uint8> Bytes(reinterpret_cast<const uint8*>(Text.data()), static_cast<int32>(Text.size()));
	return FFileHelper::SaveArrayToFile(Bytes, *File);
}

TArray<FString> ReadTexts(const FJsonObject& From, const TCHAR* Field)
{
	TArray<FString> Texts;
	const FJsonValues* Values = nullptr;
	if (From.TryGetArrayField(Field, Values))
	{
		for (const TSharedPtr<FJsonValue>& Value : *Values)
		{
			Texts.Add(Value->AsString());
		}
	}
	return Texts;
}

FVector ReadVector(const FJsonObject& From, const TCHAR* Field)
{
	const FJsonValues* Values = nullptr;
	if (!From.TryGetArrayField(Field, Values) || Values->Num() != 3)
	{
		return FVector::ZeroVector;
	}
	return FVector((*Values)[0]->AsNumber(), (*Values)[1]->AsNumber(), (*Values)[2]->AsNumber());
}

FMapDoctorFinding ReadFinding(const FJsonObject& From)
{
	FMapDoctorFinding One;
	FString Severity, Status;
	double RouteShare = 0;
	From.TryGetStringField(TEXT("id"), One.Id);
	From.TryGetStringField(TEXT("cause"), One.Cause);
	From.TryGetStringField(TEXT("severity"), Severity);
	From.TryGetStringField(TEXT("status"), Status);
	From.TryGetStringField(TEXT("object"), One.Object);
	From.TryGetStringField(TEXT("fix"), One.Fix);
	From.TryGetBoolField(TEXT("whole_map"), One.bWholeMap);
	From.TryGetNumberField(TEXT("route_share"), RouteShare);
	From.TryGetNumberField(TEXT("walkers_stuck"), One.WalkersStuck);
	One.Severity = Severity == TEXT("critical") ? EMapDoctorSeverity::Critical : Severity == TEXT("major") ? EMapDoctorSeverity::Major : EMapDoctorSeverity::Minor;
	One.bNew = Status != TEXT("unchanged");
	One.RouteShare = static_cast<float>(RouteShare);
	One.Position = ReadVector(From, TEXT("position"));
	One.BoundsMin = ReadVector(From, TEXT("bounds_min"));
	One.BoundsMax = ReadVector(From, TEXT("bounds_max"));
	One.Evidence = ReadTexts(From, TEXT("evidence"));
	return One;
}
}

FString MapDoctor::MapNameOf(const UWorld& World)
{
	return UWorld::RemovePIEPrefix(FPackageName::ObjectPathToPackageName(World.GetPathName()));
}

FString MapDoctor::ReportFolder()
{
	return FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("MapDoctor"));
}

FString MapDoctor::FileNameOf(const FString& Map)
{
	FString Name = Map;
	Name.RemoveFromStart(TEXT("/Game/"));
	Name.RemoveFromStart(TEXT("/"));
	return Name.Replace(TEXT("/"), TEXT("_")) + TEXT(".json");
}

bool MapDoctor::SaveReport(const FString& File, const reuse::mapdoctor::Survey& Survey, const reuse::mapdoctor::ReportInfo& Info)
{
	return SaveText(File, reuse::mapdoctor::ToJson(Survey, Info))
		&& SaveText(FPaths::GetPath(File) / FPaths::GetBaseFilename(File) + TEXT(".md"), reuse::mapdoctor::ToMarkdown(Survey, Info));
}

bool MapDoctor::LoadReport(const FString& File, FMapDoctorReport& Report)
{
	Report = FMapDoctorReport();
	FString Text;
	TSharedPtr<FJsonObject> Root;
	const FJsonValues* Findings = nullptr;
	if (!FPaths::FileExists(File) || !FFileHelper::LoadFileToString(Text, *File))
	{
		return false;
	}
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid() || !Root->TryGetArrayField(TEXT("findings"), Findings))
	{
		UE_LOG(LogMapDoctor, Warning, TEXT("%s is not a report of this plugin and was ignored."), *File);
		return false;
	}
	Report.File = File;
	Root->TryGetStringField(TEXT("map"), Report.Map);
	Root->TryGetBoolField(TEXT("complete"), Report.bComplete);
	Root->TryGetBoolField(TEXT("passed"), Report.bPassed);
	Report.Notes = ReadTexts(*Root, TEXT("notes"));
	for (const TSharedPtr<FJsonValue>& Value : *Findings)
	{
		if (const TSharedPtr<FJsonObject> One = Value->AsObject())
		{
			Report.Findings.Add(ReadFinding(*One));
		}
	}
	return true;
}

std::vector<reuse::mapdoctor::KnownFinding> MapDoctor::KnownFindings(const FMapDoctorReport& Report)
{
	std::vector<reuse::mapdoctor::KnownFinding> Known;
	for (const FMapDoctorFinding& One : Report.Findings)
	{
		Known.push_back({ToCore(One.Id), ToCore(One.Cause), ToCore(One.Position), One.bWholeMap});
	}
	return Known;
}
