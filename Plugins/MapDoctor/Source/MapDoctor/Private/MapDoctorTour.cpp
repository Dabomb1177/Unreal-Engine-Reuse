#include "MapDoctorTour.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "Kismet/GameplayStatics.h"
#include "MapDoctorConvert.h"
#include "MapDoctorFiles.h"
#include "MapDoctorSettings.h"
#include "MapDoctorSubsystem.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
/** Every map in a folder such as "/Game/Maps", and below it. */
TArray<FString> FindMaps(const FString& Folder)
{
	TArray<FString> Files, Maps;
	FString Root = Folder, Directory;
	Root.RemoveFromEnd(TEXT("/"));
	if (FPackageName::TryConvertLongPackageNameToFilename(Root + TEXT("/"), Directory))
	{
		IFileManager::Get().FindFilesRecursive(Files, *Directory, TEXT("*.umap"), true, false);
	}
	for (const FString& File : Files)
	{
		FString Name;
		if (FPackageName::TryConvertFilenameToLongPackageName(File, Name))
		{
			Maps.Add(Name);
		}
	}
	Maps.Sort();
	return Maps;
}
}

bool UMapDoctorTour::ShouldCreateSubsystem(UObject* Outer) const
{
	FString Choice;
	return FParse::Param(FCommandLine::Get(), TEXT("MapDoctor")) || FParse::Value(FCommandLine::Get(), TEXT("-MapDoctor="), Choice);
}

void UMapDoctorTour::MapStarted(UMapDoctorSubsystem& Doctor)
{
	const FString Map = MapDoctor::MapNameOf(*Doctor.GetWorld());
	if (Current == INDEX_NONE)
	{
		// Steps of a fixed length make walkers repeatable, and the game does not wait between them.
		FApp::SetFixedDeltaTime(1.0 / 30.0);
		FApp::SetUseFixedTimeStep(true);
		FString Choice;
		FParse::Value(FCommandLine::Get(), TEXT("-MapDoctor="), Choice);
		if (!Choice.IsEmpty())
		{
			TArray<FString> Names;
			Choice.ParseIntoArray(Names, TEXT("+"));
			for (const FString& Name : Names)
			{
				const FString Path = Name == TEXT("All") ? GetDefault<UMapDoctorSettings>()->MapFolder : Name;
				const TArray<FString> Found = FPackageName::DoesPackageExist(Path) ? TArray<FString>{Path} : FindMaps(Path);
				for (const FString& One : Found)
				{
					Visits.Add({One});
				}
				if (Found.IsEmpty())
				{
					Visits.Add({Path, TEXT("There is no such map, and no map in a folder of this name.")});
				}
			}
			Next();
			return;
		}
		Visits.Add({Map});
		Current = 0;
		SaveIndex();
	}
	if (!Visits.IsValidIndex(Current))
	{
		return;
	}
	if (Map != Visits[Current].Map)
	{
		Visits[Current].Problem = FString::Printf(TEXT("The game went to %s instead: the map did not open, or the game's rules left it."), *Map);
		Next();
		return;
	}
	Doctor.OnFinished.AddDynamic(this, &UMapDoctorTour::MapFinished);
	if (!Doctor.StartRun())
	{
		Visits[Current].Problem = TEXT("The run did not start. The log says why.");
		Next();
	}
}

void UMapDoctorTour::MapFinished(const FMapDoctorReport& Report)
{
	FVisit& Visit = Visits[Current];
	Visit.bPassed = Report.bPassed;
	Visit.Findings = Report.Findings.Num();
	if (Report.File.IsEmpty())
	{
		Visit.Problem = TEXT("The report could not be written.");
	}
	else if (!Report.bComplete)
	{
		Visit.Problem = FString::Join(Report.Notes, TEXT(" "));
	}
	Next();
}

/** Opens the next map that exists, or ends the game after the last one. */
void UMapDoctorTour::Next()
{
	do
	{
		if (Visits.IsValidIndex(Current))
		{
			Visits[Current].bDone = true;
			if (!Visits[Current].Problem.IsEmpty())
			{
				UE_LOG(LogMapDoctor, Error, TEXT("%s: %s"), *Visits[Current].Map, *Visits[Current].Problem);
			}
		}
		++Current;
	} while (Visits.IsValidIndex(Current) && !Visits[Current].Problem.IsEmpty());
	SaveIndex();
	if (Visits.IsValidIndex(Current))
	{
		UGameplayStatics::OpenLevel(GetGameInstance(), FName(*Visits[Current].Map), true, GetDefault<UMapDoctorSettings>()->TravelOptions);
		return;
	}
	const bool bPassed = !Visits.IsEmpty() && !Visits.ContainsByPredicate([](const FVisit& One) { return !One.bPassed; });
	UE_LOG(LogMapDoctor, Display, TEXT("%d maps examined, %s: %s"), Visits.Num(), bPassed ? TEXT("all passed") : TEXT("not all passed"),
		*(MapDoctor::ReportFolder() / TEXT("index.json")));
	FPlatformMisc::RequestExitWithStatus(false, bPassed ? 0 : 1);
}

/** Saved after every map, so a crash on one of them does not lose the others and shows which it was. */
void UMapDoctorTour::SaveIndex() const
{
	TArray<TSharedPtr<FJsonValue>> Maps;
	bool bPassed = !Visits.IsEmpty();
	for (int32 Index = 0; Index < Visits.Num(); ++Index)
	{
		const FVisit& Visit = Visits[Index];
		const TCHAR* Result = !Visit.bDone ? (Index == Current ? TEXT("started") : TEXT("waiting"))
			: !Visit.Problem.IsEmpty() ? TEXT("not-examined") : Visit.bPassed ? TEXT("passed") : TEXT("failed");
		const TSharedRef<FJsonObject> One = MakeShared<FJsonObject>();
		One->SetStringField(TEXT("map"), Visit.Map);
		One->SetStringField(TEXT("result"), Result);
		One->SetStringField(TEXT("problem"), Visit.Problem);
		One->SetNumberField(TEXT("findings"), Visit.Findings);
		One->SetStringField(TEXT("report"), MapDoctor::FileNameOf(Visit.Map));
		Maps.Add(MakeShared<FJsonValueObject>(One));
		bPassed &= Visit.bPassed;
	}
	const TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetBoolField(TEXT("complete"), Current >= Visits.Num());
	Root->SetBoolField(TEXT("passed"), bPassed && Current >= Visits.Num());
	Root->SetArrayField(TEXT("maps"), Maps);
	FString Text;
	FJsonSerializer::Serialize(Root, TJsonWriterFactory<>::Create(&Text));
	const FString File = MapDoctor::ReportFolder() / TEXT("index.json");
	if (!FFileHelper::SaveStringToFile(Text, *File, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
	{
		UE_LOG(LogMapDoctor, Error, TEXT("Could not write %s."), *File);
	}
}
