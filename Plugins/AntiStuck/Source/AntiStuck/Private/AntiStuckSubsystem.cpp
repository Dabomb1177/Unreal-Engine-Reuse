#include "AntiStuckSubsystem.h"

#include "Engine/World.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

DEFINE_LOG_CATEGORY_STATIC(LogAntiStuckReport, Log, All);

uint32 UAntiStuckSubsystem::Join()
{
	if (Members++ == 0)
	{
#if !UE_BUILD_SHIPPING
		bChanged = true; // A report without places says that nobody got stuck.
		GetWorld()->GetTimerManager().SetTimer(WriteTimer, this, &UAntiStuckSubsystem::WriteChanges, 10.f, true);
#endif
	}
	return Members;
}

int32 UAntiStuckSubsystem::GetSpent()
{
	if (SpentFrame != GFrameCounter)
	{
		SpentFrame = GFrameCounter;
		Spent = 0;
	}
	return Spent;
}

void UAntiStuckSubsystem::Spend(int32 Sweeps)
{
	Spent = GetSpent() + Sweeps;
}

bool UAntiStuckSubsystem::IsFirstOf(const UClass* Class, const TCHAR* Message)
{
	bool bKnown = false;
	Told.Add(Class->GetName() + Message, &bKnown);
	return !bKnown;
}

FString UAntiStuckSubsystem::WriteReport()
{
	const FString Map = UWorld::RemovePIEPrefix(GetWorld()->GetMapName());
	const FString Folder = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AntiStuck"));
	const FString File = FPaths::ConvertRelativePathToFull(FPaths::Combine(Folder, Map + TEXT(".json")));
	const std::string Json = Places.Report(TCHAR_TO_UTF8(*Map));
	bChanged = false;
	if (!FFileHelper::SaveStringToFile(FString(UTF8_TO_TCHAR(Json.c_str())), *File, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
	{
		UE_LOG(LogAntiStuckReport, Warning, TEXT("Could not write %s"), *File);
		return FString();
	}
	return File;
}

void UAntiStuckSubsystem::WriteChanges()
{
	if (bChanged)
	{
		WriteReport();
	}
}

void UAntiStuckSubsystem::Deinitialize()
{
#if !UE_BUILD_SHIPPING
	WriteChanges();
#endif
	Super::Deinitialize();
}

bool UAntiStuckSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}
